"""Prepare and run static analysis against the open QNX deployment build."""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "installer"))
from make_payload import built_files  # noqa: E402

TRIPLE = "i486-pc-nto-qnx6.5.0"
TOOLCHAIN = ROOT / "build/qnx-open"
CLANG_CHECKS = "-*,clang-analyzer-core.*,clang-analyzer-cplusplus.*,clang-analyzer-unix.Malloc"
TARGET_DEFINES = ["-D__QNX__=1", "-D__QNXNTO__=1", "-D__unix__=1", "-D__unix=1", "-Di386=1"]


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


def target_flags(cpp):
    target = TOOLCHAIN / TRIPLE
    cxx = target / "include/c++/4.4.2"
    gcc = TOOLCHAIN / "lib/gcc" / TRIPLE / "4.4.2"
    flags = ["--target=i486-pc-nto-qnx6.5.0", "-nostdinc", *TARGET_DEFINES]
    if cpp:
        flags.extend(["-nostdinc++", "-isystem", str(cxx), "-isystem", str(cxx / TRIPLE),
                      "-isystem", str(cxx / "backward")])
    return flags + ["-isystem", str(gcc / "include"), "-isystem", str(gcc / "include-fixed"),
                    "-isystem", str(target / "sysroot/usr/include")]


def entries_for(record):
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
               "arguments": ["clang++" if cpp else "clang", *target_flags(cpp), *default, *flags,
                             "-c", str(path)]}


def payload_programs(build):
    return {path.name for path, *_ in built_files(build, build)
            if path.parent == build / "programs"}


def archive_members(link_map):
    return set(re.findall(r"(\S+\.a)\(([^()\s]+)\)", link_map))


def prepare(build, reports):
    records = [json.loads(path.read_text()) for path in sorted((build / "work/compile-records").glob("*.json"))]
    if not records:
        raise ValueError("No QNX compile records; build with --record-compiles")
    expected = payload_programs(build)
    linked = {}
    toolchain_members = set()
    project_members = set()
    compiled_objects = set()
    database = {}
    for record in records:
        argv = record["arguments"]
        output = Path(argv[argv.index("-o") + 1]).name if "-o" in argv else None
        if record["link_map"] and output in expected:
            members = archive_members(host_path(record["link_map"]).read_text(errors="replace"))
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
        for entry in entries_for(record):
            key = (entry["directory"], tuple(entry["arguments"]))
            database[key] = entry

    gaps = [f"No recorded link for payload program {name}" for name in sorted(expected - linked.keys())]
    gaps.extend(f"No recorded compile for {Path(archive).name}({member})"
                for archive, member in sorted(project_members) if member not in compiled_objects)
    # libqnxopen.a contains one project source. Its compile flags are defined in build-sysroot.sh.
    if any(archive.endswith("/libqnxopen.a") and member == "popen.o" for archive, member in toolchain_members):
        source = "toolchain/runtime/popen.c"
        entry, = entries_for({"directory": "/repo", "arguments": ["-O2", "-Wall", "-c", source],
                              "sources": [source]})
        database[(entry["directory"], tuple(entry["arguments"]))] = entry
    gaps.extend(f"Open runtime archive not captured: {Path(archive).name}({member})"
                for archive, member in sorted(toolchain_members)
                if not (archive.endswith("/libqnxopen.a") and member == "popen.o"))
    gaps.extend([
        "SDP decoder configuration requires proprietary devctl.h",
        "SDP HMI plugin configuration requires proprietary spawn.h and target C++ headers",
    ])
    entries = sorted(database.values(), key=lambda entry: (entry["file"], entry["arguments"]))
    (reports / "compile_commands.json").write_text(json.dumps(entries, indent=2) + "\n")
    (reports / "coverage.json").write_text(json.dumps({
        "payload_programs": linked, "compile_configurations": len(entries),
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
    return subprocess.call(["shellcheck", *files], cwd=ROOT)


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
                                "--project=" + str(reports / "compile_commands.json")])
    entries = json.loads((reports / "compile_commands.json").read_text())
    status = 0
    # clang-tidy normally sees all commands for a file when using -p; invoke it once per source.
    for source in sorted({entry["file"] for entry in entries}):
        result = subprocess.call(["clang-tidy-18", "-p", str(reports), "--checks=" + CLANG_CHECKS,
                                  "--warnings-as-errors=clang-analyzer-*", source])
        status = max(status, 1 if result else 0)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
