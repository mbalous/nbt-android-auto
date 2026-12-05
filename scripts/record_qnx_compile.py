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
               arg.endswith((".c", ".cpp", ".cc", ".cxx", ".C"))]
    if sources:
        with open(record + ".json", "w") as stream:
            json.dump({"directory": os.getcwd(), "compiler": compiler, "arguments": argv,
                       "sources": sources, "link_map": link_map}, stream)


if __name__ == "__main__":
    main()
