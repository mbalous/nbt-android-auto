"""Record successful compiler invocations inside the Python 3.4 toolchain container."""
import json
import os
import subprocess
import sys
import uuid


def main():
    compiler, argv = sys.argv[1], sys.argv[2:]
    record_dir = os.environ["NBT_COMPILE_RECORDS"]
    record = os.path.join(record_dir, uuid.uuid4().hex)
    link_map = None
    flags = []
    if "-o" in argv and not any(flag in argv for flag in ("-c", "-E", "-S")):
        output = argv[argv.index("-o") + 1]
        if os.path.basename(os.path.dirname(output)) == "out":
            link_map = record + ".map"
            flags = ["-Wl,-Map," + link_map]
    subprocess.check_call([compiler] + argv + flags)
    sources = [arg for arg in argv if not arg.startswith("-") and
               arg.endswith((".c", ".cpp", ".cc", ".cxx", ".C", ".S", ".s"))]
    if sources:
        preprocessed = None
        if os.environ.get("NBT_RUNTIME_CAPTURE") and "-c" in argv and "-o" in argv:
            output_index = argv.index("-o") + 1
            if not any(os.path.basename(source).startswith("conftest") for source in sources):
                if len(sources) != 1:
                    raise ValueError("Runtime compile must have exactly one source: " + repr(argv))
                if not sources[0].endswith((".s", ".S")):
                    preprocessed = record + (".c" if sources[0].endswith(".c") else ".cpp")
                    preprocess = argv[:]
                    preprocess[output_index] = preprocessed
                    preprocess[preprocess.index("-c")] = "-E"
                    # Strip dependency output options so preprocessing cannot replace build-generated files.
                    clean = []
                    args = iter(preprocess)
                    for arg in args:
                        if arg in ("-MF", "-MT", "-MQ"):
                            next(args)
                        elif arg not in ("-MD", "-MMD", "-MP"):
                            clean.append(arg)
                    subprocess.check_call([compiler] + clean)
        with open(record + ".json", "w") as stream:
            json.dump({"directory": os.getcwd(), "compiler": compiler, "arguments": argv,
                       "sources": sources, "link_map": link_map, "preprocessed": preprocessed}, stream)


if __name__ == "__main__":
    main()
