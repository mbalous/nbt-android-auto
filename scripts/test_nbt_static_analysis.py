import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from nbt_static_analysis import entries_for, frontend_flags, host_path


class StaticAnalysisTests(unittest.TestCase):
    def test_compile_and_link_command_retains_frontend_flags(self):
        with patch("nbt_static_analysis.ROOT", Path("/checkout")):
            self.assertEqual(frontend_flags(
                ["-std=gnu++0x", "-D_QNX_SOURCE", "-I/repo/src", "-include", "/repo/config.h",
                 "one.cpp", "two.cpp", "core.o", "-lsocket", "-Wl,-z,defs", "-o", "out/decode_runner"],
                ["one.cpp", "two.cpp"],
            ), ["-std=gnu++0x", "-D_QNX_SOURCE", "-I/checkout/src", "-include", "/checkout/config.h"])
            with self.assertRaisesRegex(ValueError, "No host mapping"):
                host_path("/unexpected/include")

    def test_splits_project_and_staged_core_but_excludes_dependencies(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            work = root / "build/open-ci/work"
            for name in ("src/main.c", "reference/core.cpp", "mbedtls/library.c", "toolchain/hmi-stubs/stub.c"):
                path = work / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            sources = ["src/main.c", "reference/core.cpp", "mbedtls/library.c", "toolchain/hmi-stubs/stub.c"]
            record = {"directory": "/repo/build/open-ci/work", "arguments": [*sources, "-o", "out/app"],
                      "sources": sources}
            with patch("nbt_static_analysis.ROOT", root):
                entries = list(entries_for(record, root / "build/open-ci", root / "headers"))
            self.assertEqual([Path(entry["file"]).name for entry in entries], ["main.c", "core.cpp"])
            for entry in entries:
                self.assertEqual(entry["arguments"][-2:], ["-c", entry["file"]])
                self.assertIn("--target=i486-pc-nto-qnx6.5.0", entry["arguments"])


if __name__ == "__main__":
    unittest.main()
