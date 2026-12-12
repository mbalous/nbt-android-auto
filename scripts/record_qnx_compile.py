"""Record successful compiler invocations inside the Python 3.4 toolchain container."""
import json
import os
import subprocess
import sys
import uuid


def main():
    compiler, argv = sys.argv[1], sys.argv[2:]
    record_dir = os.environ["NBT_COMPILE_RECORDS"]
    subprocess.check_call([compiler] + argv)
    sources = [arg for arg in argv if not arg.startswith("-") and
               arg.endswith((".c", ".cpp", ".cc", ".cxx", ".C", ".S", ".s"))]
    if sources:
        with open(os.path.join(record_dir, uuid.uuid4().hex + ".json"), "w") as stream:
            json.dump({"directory": os.getcwd(), "arguments": argv, "sources": sources}, stream)


if __name__ == "__main__":
    main()
