"""Prepare static analysis inputs from an open QNX build."""
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "installer"))
from make_payload import built_files  # noqa: E402

TRIPLE = "i486-pc-nto-qnx6.5.0"
TOOLCHAIN = ROOT / "build/qnx-open"


def host_path(path):
    for container, host in (("/repo", ROOT), ("/opt/qnx-open", TOOLCHAIN)):
        if path == container:
            return host
        if path.startswith(container + "/"):
            return host / path[len(container) + 1:]
    raise ValueError(f"No host mapping for target path: {path}")


def frontend_flags(arguments, sources):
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


def entries_for(record, build, cxx_headers):
    directory = host_path(record["directory"])
    roots = (build / "work/src", build / "work/reference")
    sources = []
    for source in record["sources"]:
        path = (host_path(source) if source.startswith("/") else directory / source).resolve()
        if any(path.is_relative_to(root) for root in roots):
            if not path.is_file():
                raise ValueError(f"Target compiler source no longer exists: {path}")
            sources.append(path)
    if not sources:
        return
    flags = frontend_flags(record["arguments"], record["sources"])
    target = TOOLCHAIN / TRIPLE
    gcc = TOOLCHAIN / "lib/gcc" / TRIPLE / "4.4.2"
    common = ["--target=i486-pc-nto-qnx6.5.0", "-march=i486", "-nostdinc",
              "-D__QNX__=1", "-D__QNXNTO__=1", "-D__unix__=1", "-D__unix=1",
              "-Di386=1", "-D__i386__=1", "-D__i486__=1"]
    for path in sources:
        cpp = path.suffix != ".c"
        includes = (["-nostdinc++", "-isystem", str(cxx_headers), "-isystem", str(cxx_headers / TRIPLE),
                     "-isystem", str(cxx_headers / "backward")] if cpp else [])
        includes += ["-isystem", str(gcc / "include"), "-isystem", str(gcc / "include-fixed"),
                     "-isystem", str(target / "sysroot/usr/include")]
        default = [] if any(flag.startswith("-std=") for flag in flags) else [
            "-std=gnu++98" if cpp else "-std=gnu89"
        ]
        yield {"directory": str(directory), "file": str(path),
               "arguments": ["clang++" if cpp else "clang", *common, *includes, *default, *flags, "-c", str(path)]}


def clang_compatible_headers(build):
    """Adapt an analysis-only copy of libstdc++ 4.4 for modern Clang."""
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
    entries = [entry for record in records for entry in entries_for(record, build, headers)]
    unique = {(entry["directory"], tuple(entry["arguments"])): entry for entry in entries}
    entries = sorted(unique.values(), key=lambda entry: (entry["file"], entry["arguments"]))
    if not entries:
        raise ValueError("No project or staged Android Auto core compile records")
    reports.mkdir(parents=True, exist_ok=True)
    (reports / "compile_commands.json").write_text(json.dumps(entries, indent=2) + "\n")
    cppcheck = [{**entry, "arguments": [entry["arguments"][0], "-D__CHAR_BIT__=8", "-D__INT_MAX__=2147483647",
                                       *("-I" if flag == "-isystem" else flag for flag in entry["arguments"][1:])]}
                for entry in entries]
    (reports / "cppcheck").mkdir(exist_ok=True)
    (reports / "cppcheck/compile_commands.json").write_text(json.dumps(cppcheck, indent=2) + "\n")
    print(f"Prepared {len(entries)} open-build compile configurations (not an exact payload coverage report)")


def shellcheck():
    files = [str(path.relative_to(ROOT)) for path, *_ in built_files(Path("build"), Path("build"))
             if path.suffix == ".sh"]
    if not files:
        raise ValueError("No deployed shell scripts found")
    return subprocess.call(["shellcheck", "--severity=warning", *files], cwd=ROOT)


if __name__ == "__main__":
    if sys.argv[1:] == ["prepare"]:
        prepare(ROOT / "build/open-ci", ROOT / "build/nbt-analysis")
    elif sys.argv[1:] == ["shellcheck"]:
        sys.exit(shellcheck())
    else:
        raise SystemExit("Usage: nbt_static_analysis.py {prepare|shellcheck}")
