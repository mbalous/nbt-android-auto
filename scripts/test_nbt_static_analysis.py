import unittest
from pathlib import Path
from unittest.mock import patch

from nbt_static_analysis import ROOT, frontend_flags, payload_programs, shellcheck


class StaticAnalysisTests(unittest.TestCase):
    def test_compile_and_link_command_retains_target_frontend_flags(self):
        self.assertEqual(frontend_flags(
            ["-std=gnu++0x", "-D_QNX_SOURCE", "-I/repo/src", "-include", "/repo/config.h",
             "one.cpp", "two.cpp", "core.o", "-lsocket", "-Wl,-z,defs", "-o", "out/decode_runner"],
            ["one.cpp", "two.cpp"],
        ), ["-std=gnu++0x", "-D_QNX_SOURCE", "-I" + str(ROOT / "src"), "-include", str(ROOT / "config.h")])

    def test_unmapped_frontend_path_is_an_error(self):
        with self.assertRaisesRegex(ValueError, "No host mapping"):
            frontend_flags(["-I/private-sdk"], [])

    def test_payload_programs_include_reset_and_hmi_plugin_but_not_shell(self):
        programs = payload_programs(Path("staged"))
        self.assertIn("nbt_reset", programs)
        self.assertIn("libNbtAndroidAuto.so", programs)
        self.assertNotIn("boot.sh", programs)

    @patch("nbt_static_analysis.subprocess.call", return_value=1)
    def test_shellcheck_uses_deployed_scripts_and_preserves_failure(self, run):
        self.assertEqual(shellcheck(), 1)
        run.assert_called_once_with(["shellcheck", "scripts/nbt-aa-boot.sh", "scripts/nbt-aa-restart.sh",
                                    "scripts/nbt-aa-incident.sh"], cwd=ROOT)
