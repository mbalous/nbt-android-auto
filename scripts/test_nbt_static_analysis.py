import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from nbt_static_analysis import (ROOT, archive_members, frontend_flags, host_path, payload_programs,
                                 runtime_entries, sdp_branch_for, shellcheck)


class StaticAnalysisTests(unittest.TestCase):
    def test_compile_and_link_command_retains_target_frontend_flags(self):
        self.assertEqual(frontend_flags(
            ["-std=gnu++0x", "-D_QNX_SOURCE", "-I/repo/src", "-include", "/repo/config.h",
             "one.cpp", "two.cpp", "core.o", "-lsocket", "-Wl,-z,defs", "-o", "out/decode_runner"],
            ["one.cpp", "two.cpp"],
        ), ["-std=gnu++0x", "-D_QNX_SOURCE", "-I" + str(ROOT / "src"), "-include", str(ROOT / "config.h")])

    def test_unmapped_frontend_path_is_an_error(self):
        self.assertEqual(host_path("/repo"), ROOT)
        with self.assertRaisesRegex(ValueError, "No host mapping"):
            frontend_flags(["-I/private-sdk"], [])

    def test_payload_programs_include_reset_and_hmi_plugin_but_not_shell(self):
        programs = payload_programs(Path("staged"))
        self.assertIn("nbt_reset", programs)
        self.assertIn("libNbtAndroidAuto.so", programs)
        self.assertNotIn("boot.sh", programs)

    def test_link_map_lists_only_contributing_archive_members(self):
        self.assertEqual(archive_members(
            "Archive member included because of file (symbol)\n"
            "/repo/staged/libcrypto.a(cipher.o) client.o (cipher)\n"
            "LOAD /repo/staged/libwithout-used-members.a\n"
            "    0x1000 /repo/staged/libcrypto.a(cipher.o)\n"
            "    0x2000 /opt/qnx-open/lib/libstdc++.a(new_op.o)\n"
        ), {("/repo/staged/libcrypto.a", "cipher.o"), ("/opt/qnx-open/lib/libstdc++.a", "new_op.o")})

    def test_sdp_variant_changes_only_the_open_specific_build_settings(self):
        build = ROOT / "build/staged"
        file = build / "work/src/android_auto/nbt_decode_runner.cpp"
        entry = {"directory": str(file.parent), "file": str(file),
                 "arguments": ["clang++", "-D_QNX_SOURCE", "-DNBT_OPEN_TOOLCHAIN", "-c", str(file)]}
        variant = sdp_branch_for(entry, build)
        self.assertIn("-DNBT_OPEN_TOOLCHAIN", entry["arguments"])
        self.assertNotIn("-DNBT_OPEN_TOOLCHAIN", variant["arguments"])
        self.assertIn("-D_QNX_SOURCE", variant["arguments"])
        self.assertEqual(variant["arguments"][-2:], ["-c", str(file)])

    def test_runtime_uses_linked_objects_and_reports_missing_records(self):
        with tempfile.TemporaryDirectory() as temp:
            toolchain = Path(temp)
            records = toolchain / "runtime-compile-records"
            records.mkdir()
            source = records / "captured.c"
            source.write_text("int answer(void) { return 42; }\n")
            (records / "capture.json").write_text(json.dumps({
                "directory": "/work/src/b-gcc/libgcc",
                "sources": ["libgcc2.c"],
                "arguments": ["-c", "libgcc2.c", "-o", "linked.o", "-fgnu89-inline"],
                "preprocessed": "/opt/qnx-open/runtime-compile-records/captured.c",
            }))
            with patch("nbt_static_analysis.TOOLCHAIN", toolchain):
                entries, assembly, gaps = runtime_entries({
                    ("/opt/qnx-open/lib/libgcc.a", "linked.o"),
                    ("/opt/qnx-open/lib/libgcc.a", "missing.o"),
                }, toolchain)
            self.assertEqual([Path(entry["file"]).name for entry in entries], [source.name])
            self.assertIn("-fgnu89-inline", entries[0]["arguments"])
            self.assertEqual(assembly, [])
            self.assertEqual(gaps, ["Expected one runtime compile for libgcc.a(missing.o); found 0"])

    @patch("nbt_static_analysis.subprocess.call", return_value=1)
    def test_shellcheck_uses_deployed_scripts_and_preserves_failure(self, run):
        self.assertEqual(shellcheck(), 1)
        run.assert_called_once_with(["shellcheck", "--severity=warning", "scripts/nbt-aa-boot.sh", "scripts/nbt-aa-restart.sh",
                                    "scripts/nbt-aa-incident.sh"], cwd=ROOT)
