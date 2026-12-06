"""Prepare and run static analysis against the open QNX deployment build."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
import re
import subprocess
import sys
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "installer"))
from make_payload import built_files  # noqa: E402

TRIPLE = "i486-pc-nto-qnx6.5.0"
TOOLCHAIN = ROOT / "build/qnx-open"
CLANG_CHECKS = "-*,clang-analyzer-core.*,clang-analyzer-cplusplus.*,clang-analyzer-unix.Malloc"
TARGET_DEFINES = ["-D__QNX__=1", "-D__QNXNTO__=1", "-D__unix__=1", "-D__unix=1", "-Di386=1",
                  "-D__i386__=1", "-D__i486__=1"]


def host_path(path):
    for container, host in (("/repo", ROOT), ("/opt/qnx-open", TOOLCHAIN)):
        if path == container:
            return host
        if path.startswith(container + "/"):
            return host / path[len(container) + 1:]
    raise ValueError(f"No host mapping for target path: {path}")


def frontend_flags(arguments, sources):
    """Keep actual compiler inputs, dropping only output and linker arguments."""
    retained = []
    args = iter(arguments)
    for arg in args:
        if arg in ("-o", "-MF", "-MT", "-MQ", "-L", "-l", "-Xlinker"):
            next(args)
        elif arg in ("-I", "-isystem", "-iquote", "-include", "-imacros"):
            value = next(args)
            retained.extend((arg, str(host_path(value)) if value.startswith("/") else value))
        elif arg.startswith("-I/"):
            retained.append("-I" + str(host_path(arg[2:])))
        elif arg in sources or arg.endswith((".o", ".a", ".so", ".so.4")) and not arg.startswith("-"):
            continue
        elif arg in ("-c", "-shared", "-nodefaultlibs", "-nostdlib", "-MD", "-MMD", "-MP") or arg.startswith(
            ("-Wl,", "-l", "-L")
        ):
            continue
        elif arg.startswith("-"):
            retained.append(arg)
        else:
            raise ValueError(f"Unrecognized target compiler argument: {arg}")
    return retained


def target_flags(cpp, cxx_headers=None):
    target = TOOLCHAIN / TRIPLE
    cxx = cxx_headers or target / "include/c++/4.4.2"
    gcc = TOOLCHAIN / "lib/gcc" / TRIPLE / "4.4.2"
    flags = ["--target=i486-pc-nto-qnx6.5.0", "-march=i486", "-nostdinc", *TARGET_DEFINES]
    if cpp:
        flags.extend(["-nostdinc++", "-isystem", str(cxx), "-isystem", str(cxx / TRIPLE),
                      "-isystem", str(cxx / "backward")])
    return flags + ["-isystem", str(gcc / "include"), "-isystem", str(gcc / "include-fixed"),
                    "-isystem", str(target / "sysroot/usr/include")]


def entries_for(record, cxx_headers=None):
    directory = host_path(record["directory"])
    flags = frontend_flags(record["arguments"], record["sources"])
    for source in record["sources"]:
        path = (host_path(source) if source.startswith("/") else directory / source).resolve()
        if not path.is_file():
            raise ValueError(f"Target compiler source no longer exists: {path}")
        cpp = path.suffix != ".c"
        default = [] if any(flag.startswith("-std=") for flag in flags) else [
            "-std=gnu++98" if cpp else "-std=gnu89"
        ]
        yield {"directory": str(directory), "file": str(path),
               "arguments": ["clang++" if cpp else "clang", *target_flags(cpp, cxx_headers), *default, *flags,
                             "-c", str(path)]}


def sdp_branch_for(entry, build):
    """Analyze the SDP-only source paths using declaration-only open headers."""
    relative = Path(entry["file"]).relative_to(build / "work")
    if relative.as_posix() not in ("src/idrive/aa_entry_plugin.cpp", "src/android_auto/nbt_decode_runner.cpp"):
        return None
    arguments = entry["arguments"][:]
    arguments.remove("-DNBT_OPEN_TOOLCHAIN")
    includes = ["-isystem", str(ROOT / "toolchain/analysis-headers")]
    if relative.name == "aa_entry_plugin.cpp":
        arguments.remove("-D_QNX_SOURCE")
        includes += ["-I", str(Path(entry["file"]).parent)]
    return {**entry, "arguments": [*arguments[:-2], *includes, *arguments[-2:]]}


def payload_programs(build):
    return {path.name for path, *_ in built_files(build, build)
            if path.parent == build / "programs"}


def archive_members(link_map):
    return set(re.findall(r"(\S+\.a)\(([^()\s]+)\)", link_map))


def startup_objects(link_map):
    return {(obj, Path(obj).name)
            for obj in re.findall(r"^LOAD (/opt/qnx-open/\S+/crt[^/\s]*\.o)$", link_map, re.MULTILINE)}


def runtime_entries(members, reports):
    """Resolve archive members to the QNX compiler's preprocessed runtime inputs."""
    records = {}
    for path in (TOOLCHAIN / "runtime-compile-records").glob("*.json"):
        record = json.loads(path.read_text())
        argv = record["arguments"]
        if "-c" not in argv or "-o" not in argv:
            continue
        output = Path(argv[argv.index("-o") + 1])
        directory = Path(record["directory"])
        archive = "libstdc++.a" if directory.is_relative_to("/work/src/b-libstdcxx") else "libgcc.a"
        records.setdefault((archive, output.name), []).append(record)

    entries, assembly, gaps = [], [], []
    for archive, member in sorted(members):
        library = Path(archive).name
        name = f"{library}({member})" if library.endswith(".a") else library
        if library == member and member in ("crt1.o", "crti.o", "crtn.o"):
            assembly.append(name)
            continue
        if name == "libqnxopen.a(popen.o)":
            source = "toolchain/runtime/popen.c"
            entries.extend(entries_for({"directory": "/repo", "arguments": ["-O2", "-Wall", "-c", source],
                                        "sources": [source]}))
            continue
        matches = records.get((library if library.endswith(".a") else "libgcc.a", member), [])
        if len(matches) != 1:
            gaps.append(f"Expected one runtime compile for {name}; found {len(matches)}")
            continue
        record, = matches
        if all(source.endswith((".S", ".s")) for source in record["sources"]):
            assembly.append(name)
            continue
        preprocessed = record["preprocessed"]
        if not preprocessed or not (source := host_path(preprocessed)).is_file():
            gaps.append(f"Missing preprocessed QNX runtime source for {name}")
            continue
        cpp = source.suffix == ".cpp"
        std = next((arg for arg in record["arguments"] if arg.startswith("-std=")),
                   "-std=gnu++98" if cpp else "-std=gnu89")
        flags = [arg for arg in record["arguments"] if arg in
                 ("-fexceptions", "-fno-exceptions", "-frtti", "-fno-rtti", "-fgnu89-inline")]
        destination = reports / "runtime" / source.name
        destination.parent.mkdir(exist_ok=True)
        # Clang has equivalent word modes on i486, but not GCC's target-specific aliases.
        source_text = source.read_text(errors="surrogateescape")
        for old, new in (("__libgcc_cmp_return__", "__SI__"), ("__libgcc_shift_count__", "__SI__"),
                         ("&__not_bool_type : false", "&__not_bool_type : 0"),
                         ("__cxa_call_terminate", "__nbt_analysis_cxa_call_terminate"),
                         ("__nbt_analysis_cxa_call_terminate (void*)",
                          "__nbt_analysis_cxa_call_terminate (_Unwind_Exception*)")):
            source_text = source_text.replace(old, new)
        if cpp:
            source_text = "namespace std { class type_info; }\nstruct _Unwind_Exception;\n" + source_text
        destination.write_text(source_text, errors="surrogateescape")
        source = destination
        entries.append({"directory": str(source.parent), "file": str(source),
                        "arguments": ["clang++" if cpp else "clang", "--target=i486-pc-nto-qnx6.5.0",
                                      std, *flags, "-fheinous-gnu-extensions",
                                      "-x", "c++-cpp-output" if cpp else "cpp-output",
                                      "-c", str(source)]})
    return entries, assembly, gaps


def clang_compatible_headers(build):
    """Adapt only the analysis copy of libstdc++ 4.4's pre-standard C++0x declarations."""
    headers = build / "analysis-cxx-headers"
    shutil.copytree(TOOLCHAIN / TRIPLE / "include/c++/4.4.2", headers, symlinks=True, dirs_exist_ok=True)
    replacements = {
        "bits/move.h": [
            ("forward(typename std::identity<_Tp>::type&& __t)\n    { return __t; }",
             "forward(typename std::remove_reference<_Tp>::type& __t)\n    { return static_cast<_Tp&&>(__t); }"
             "\n\n  template<typename _Tp>\n    inline _Tp&&"
             "\n    forward(typename std::remove_reference<_Tp>::type&& __t)"
             "\n    { return static_cast<_Tp&&>(__t); }"),
            ("move(_Tp&& __t)\n    { return __t; }",
             "move(_Tp&& __t)\n    { return static_cast<typename std::remove_reference<_Tp>::type&&>(__t); }"),
        ],
        "bits/stl_vector.h": [("swap(vector&& __x)\n#else\n      swap(vector& __x)\n#endif",
                              "swap(vector&& __x) { swap(__x); }\n      void\n#endif\n      swap(vector& __x)")],
        "bits/stl_iterator.h": [("operator*() const\n      { return *_M_current; }",
                                 "operator*() const\n      { return static_cast<reference>(*_M_current); }")],
        "bits/stl_pair.h": [("pair(pair&& __p)", "pair(const pair&) = default;\n\n      pair(pair&& __p)")],
        "exception_ptr.h": [("namespace std \n{", "namespace std \n{\n  class type_info;")],
    }
    for file, edits in replacements.items():
        path = headers / file
        text = path.read_text()
        for old, new in edits:
            if old not in text:
                raise ValueError(f"Expected libstdc++ compatibility edit not found: {file}: {old}")
            text = text.replace(old, new)
        path.write_text(text)
    return headers


def prepare(build, reports):
    records = [json.loads(path.read_text()) for path in sorted((build / "work/compile-records").glob("*.json"))]
    if not records:
        raise ValueError("No QNX compile records; build with --record-compiles")
    headers = clang_compatible_headers(build)
    expected = payload_programs(build)
    linked = {}
    toolchain_members = set()
    project_members = set()
    compiled_objects = set()
    sdp_branches = []
    database = {}
    for record in records:
        argv = record["arguments"]
        output = Path(argv[argv.index("-o") + 1]).name if "-o" in argv else None
        if record["link_map"] and output in expected:
            link_map = host_path(record["link_map"]).read_text(errors="replace")
            members = archive_members(link_map)
            toolchain_members.update(startup_objects(link_map))
            linked[output] = {"sources": record["sources"],
                              "archive_members": sorted(f"{Path(archive).name}({member})"
                                                        for archive, member in members)}
            for archive, member in members:
                collection = toolchain_members if archive.startswith("/opt/qnx-open/") else project_members
                collection.add((archive, member))
        elif record["link_map"] or "toolchain/hmi-stubs/" in " ".join(record["sources"]):
            continue
        if "-c" in argv:
            compiled_objects.update([output] if output else
                                    [Path(source).with_suffix(".o").name for source in record["sources"]])
        for entry in entries_for(record, headers):
            key = (entry["directory"], tuple(entry["arguments"]))
            database[key] = entry
            branch = sdp_branch_for(entry, build)
            if branch:
                database[(branch["directory"], tuple(branch["arguments"]))] = branch
                sdp_branches.append(Path(branch["file"]).name)

    gaps = [f"No recorded link for payload program {name}" for name in sorted(expected - linked.keys())]
    gaps.extend(f"No recorded compile for {Path(archive).name}({member})"
                for archive, member in sorted(project_members) if member not in compiled_objects)
    runtime, assembly, runtime_gaps = runtime_entries(toolchain_members, reports)
    for entry in runtime:
        database[(entry["directory"], tuple(entry["arguments"]))] = entry
    gaps.extend(runtime_gaps)
    entries = sorted(database.values(), key=lambda entry: (entry["file"], entry["arguments"]))
    (reports / "compile_commands.json").write_text(json.dumps(entries, indent=2) + "\n")
    cppcheck = [{**entry, "arguments": [entry["arguments"][0], "-D__CHAR_BIT__=8", "-D__INT_MAX__=2147483647",
                                       *("-I" if flag == "-isystem" else flag for flag in entry["arguments"][1:])]}
                for entry in entries]
    (reports / "cppcheck").mkdir(exist_ok=True)
    (reports / "cppcheck/compile_commands.json").write_text(json.dumps(cppcheck, indent=2) + "\n")
    (reports / "coverage.json").write_text(json.dumps({
        "payload_programs": linked, "compile_configurations": len(entries),
        "non_c_cpp_runtime_members": assembly,
        "sdp_branches_using_open_declarations": sorted(sdp_branches),
        "unavailable_inputs": ["Proprietary SDP headers/runtime and preinstalled BMW libraries"],
        "uncovered": gaps,
    }, indent=2, sort_keys=True) + "\n")
    print(f"Recorded {len(entries)} compile configurations; {len(gaps)} coverage gaps")
    for gap in gaps:
        print(f"Coverage gap: {gap}")
    return 0


def shellcheck():
    files = [str(path.relative_to(ROOT)) for path, *_ in built_files(Path("build"), Path("build"))
             if path.suffix == ".sh"]
    if not files:
        raise ValueError("No deployed shell scripts found")
    return subprocess.call(["shellcheck", "--severity=warning", *files], cwd=ROOT)


def clang_tidy(reports):
    entries = json.loads((reports / "compile_commands.json").read_text())

    def analyze(source):
        return subprocess.run(["clang-tidy-18", "-p", str(reports), "--config={}", "--checks=" + CLANG_CHECKS,
                               "--header-filter=.*/work/(src|reference|mbedtls-[^/]+)/.*",
                               "--warnings-as-errors=clang-analyzer-*", source],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")

    status = 0
    with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as workers:
        for result in workers.map(analyze, sorted({entry["file"] for entry in entries})):
            print(result.stdout, end="", flush=True)
            status |= int(result.returncode != 0)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["prepare", "clang-tidy", "cppcheck", "shellcheck", "coverage"])
    parser.add_argument("--build", type=Path, default=ROOT / "build/open-analysis")
    parser.add_argument("--reports", type=Path, default=ROOT / "build/nbt-analysis")
    args = parser.parse_args()
    if args.mode == "shellcheck":
        return shellcheck()
    reports = args.reports.resolve()
    if args.mode == "prepare":
        reports.mkdir(parents=True, exist_ok=True)
        return prepare(args.build.resolve(), reports)
    if args.mode == "coverage":
        return int(bool(json.loads((reports / "coverage.json").read_text())["uncovered"]))
    if args.mode == "cppcheck":
        return subprocess.call(["cppcheck", "--enable=warning", "--platform=unix32", "--error-exitcode=1",
                                "--project=" + str(reports / "cppcheck/compile_commands.json")])
    return clang_tidy(reports)


if __name__ == "__main__":
    raise SystemExit(main())
