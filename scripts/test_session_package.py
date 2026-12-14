"""Check the session executable's path from build output to installation and launch."""
import importlib.util
import io
import json
import contextlib
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

import build_all
import framework_api

ROOT = Path(__file__).resolve().parents[1]


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


sys.path.insert(0, str(ROOT / "installer"))
import nbt_aa_installer as installer
payload = load_module("make_payload", "installer/make_payload.py")


class SessionPackageTests(unittest.TestCase):
    def setUp(self):
        baseline = framework_api.declarations()["accepted_hmi_imports"]
        self.review = {
            "profile": "original-nbt-direct-capture",
            "profile_sha256": framework_api.digest(framework_api.PROFILE),
            "declarations_sha256": framework_api.digest(framework_api.DECLARATIONS),
            "imports": baseline,
            "unreviewed": {provider: [] for provider in baseline},
        }
        for module in (build_all, payload):
            patcher = mock.patch.object(module, "review_plugin", return_value=self.review)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_hmi_resources_normalize_bom_and_crlf(self):
        source = ROOT / "src/idrive"
        with tempfile.TemporaryDirectory() as directory:
            fixture = Path(directory)
            script = fixture / "make_aa_entry_resources.py"
            script.write_bytes((source / script.name).read_bytes())
            output = fixture / "output"
            expected = {}
            for name in ("NbtAndroidAuto.xml", "NbtAndroidAuto.manifest"):
                expected[name] = (source / name).read_bytes().replace(b"\r\n", b"\n").removeprefix(b"\xef\xbb\xbf")
                (fixture / name).write_bytes(b"\xef\xbb\xbf" + expected[name].replace(b"\n", b"\r\n"))
            subprocess.run([sys.executable, str(script), str(output)], check=True)
            for name, data in expected.items():
                self.assertEqual((output / name).read_bytes(), data)

    def test_settings_entry_does_not_use_the_projection_target(self):
        app = ET.parse(ROOT / "src/idrive/NbtAndroidAuto.xml").find("pluginApp")
        entry_id = app.find("entryButton").get("action")
        entry = app.find(f"actions/hmiAction[@id='{entry_id}']")
        self.assertEqual(entry.get("target"), "10")
        self.assertIsNone(entry.get("targetModel"))
        button = app.find("hmiStates/hmiState[@id='10']/components/button[@text='Open Android Auto']")
        self.assertIsNotNone(button)
        action = app.find(f"actions/hmiAction[@id='{button.get('action')}']")
        target_model = app.find(f"models/raIntModel[@id='{action.get('targetModel')}']")
        self.assertEqual(target_model.get("value"), "10")

    def test_first_session_setting_uses_native_checkbox_action(self):
        app = ET.parse(ROOT / "src/idrive/NbtAndroidAuto.xml").find("pluginApp")
        controls = app.find("hmiStates/hmiState[@id='10']/components")
        checkbox = controls.find("checkbox[@text='Show first session']")
        self.assertIsNotNone(checkbox)
        self.assertIsNotNone(app.find(f"models/raBoolModel[@id='{checkbox.get('model')}']"))
        self.assertIsNotNone(app.find(f"models/textIdModel[@id='{checkbox.get('textModel')}']"))
        self.assertIsNotNone(app.find(f"actions/raAction[@id='{checkbox.get('action')}']"))
        self.assertIsNone(app.find(f"actions/hmiAction[@id='{checkbox.get('action')}']"))

    def test_exit_focus_events_target_native_main_menu(self):
        root = ET.parse(ROOT / "src/idrive/NbtAndroidAuto.xml").getroot()
        model = root.find(".//raIntModel[@id='96']")
        self.assertIsNotNone(model)
        self.assertEqual((model.get("modelType"), model.get("value")), ("NativeStateID", "1"))
        for event_id in range(720, 730):
            events = root.findall(".//focusEvent[@id='%d']" % event_id)
            self.assertEqual(len(events), 1)
            self.assertEqual(events[0].get("targetModel"), "96")
            self.assertEqual(sum(node.get("id") == str(event_id) for node in root.iter()
                                 if node.tag != "property"), 1)

    def test_build_package_and_runtime_use_same_executable(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            built, pem_dir, out = root / "build", root / "pems", root / "payload"
            for source, _, _, _ in payload.built_files(built, pem_dir):
                if source.is_relative_to(root):
                    source.parent.mkdir(parents=True, exist_ok=True)
                    source.write_bytes(b"fixture")

            (built / "programs/libAppFramework.A.so").write_bytes(b"link-only-stub")
            (built / "programs/nbt_a2i_beep").write_bytes(b"diagnostic")
            build_all.write_provenance(built, "qnx-sdp", "real", "test-build")
            with mock.patch.object(payload, "OUT", out), mock.patch(
                    "sys.argv", ["make_payload.py", "test", "--built", str(built), "--pem-dir", str(pem_dir)]):
                payload.main()

            manifest = json.loads((out / "manifest.json").read_text())
            self.assertFalse(any(path.name == "libAppFramework.A.so" for path in out.rglob("*")))
            self.assertFalse(any(path.name == "nbt_a2i_beep" for path in out.rglob("*")))
            self.assertEqual(manifest["build_provenance"]["hmi_link"], "real")
            maps = [item["target"] for item in manifest["files"] if item["source"].endswith(".map")]
            self.assertEqual(maps, [])
            session = next(item for item in manifest["files"] if item["source"] == "rt/nbt_android_auto")
            executable = Path(session["source"]).name
            self.assertEqual(session["target"], installer.RT_DIR + "/" + executable)
            self.assertEqual((out / session["source"]).read_bytes(), b"fixture")
            self.assertEqual(build_all.PROGRAMS[executable], "rt")

            build_script = (ROOT / "scripts/build-qnx.sh").read_text()
            self.assertRegex(build_script, r"-o \$OUT/" + re.escape(executable) + r"\b")
            boot = (out / "rt/boot.sh").read_text()
            copy_list = re.search(r"for f in (.+); do", boot).group(1).split()
            self.assertIn(executable, copy_list)
            service = (ROOT / "src/android_auto/nbt_native_service.c").read_text()
            self.assertIn('{"./' + executable + '"', service)
            for option in ("--connect-wired", "--capture-video"):
                self.assertIn('"' + option + '"', service)

            class Nbt:
                def __init__(self):
                    self.files = {installer.RT_DIR + "/previous-session": b"existing"}
                    self.commands = []

                def put(self, data, target, mode):
                    self.files[target] = data

                def run(self, command, **kwargs):
                    self.commands.append(command)
                    return 0, b"", b""

            nbt = Nbt()
            with mock.patch.object(installer, "payload_dir", return_value=out), mock.patch.object(
                    installer, "preflight"), mock.patch.object(installer, "validate_test_root"):
                installer.install(nbt, lambda _: None)
            self.assertEqual(nbt.files[session["target"]], b"fixture")
            self.assertEqual(nbt.files[installer.RT_DIR + "/previous-session"], b"existing")
            restart_cmd = "'%s/restart.sh'" % installer.RT_DIR
            self.assertNotIn(restart_cmd, nbt.commands)

            nbt_restart = Nbt()
            with mock.patch.object(installer, "payload_dir", return_value=out), mock.patch.object(
                    installer, "preflight"), mock.patch.object(installer, "validate_test_root"):
                installer.install(nbt_restart, lambda _: None, restart=True)
            self.assertIn(restart_cmd, nbt_restart.commands)

    def test_latest_build_selects_newest_completed_qnx_build(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "qnx-build-20261120T100000" / "programs").mkdir(parents=True)
            (root / "qnx-build-20261120T110000" / "programs").mkdir(parents=True)
            (root / "qnx-build-20261120T120000").mkdir(parents=True)  # incomplete (no programs/)
            self.assertEqual(payload.latest_build(root), root / "qnx-build-20261120T110000")
            with self.assertRaises(SystemExit):
                payload.latest_build(root / "empty")

    def package_fixture(self, root, toolchain="qnx-sdp", mode="stubs", experimental=False):
        built, pem_dir, out = root / "build", root / "pems", root / "payload"
        for source, _, _, _ in payload.built_files(built, pem_dir):
            if source.is_relative_to(root):
                source.parent.mkdir(parents=True, exist_ok=True)
                source.write_bytes(b"fixture")
        build_all.write_provenance(built, toolchain, mode, "test-build")
        arguments = ["make_payload.py", "test", "--built", str(built), "--pem-dir", str(pem_dir)]
        if experimental:
            arguments.append("--allow-experimental-framework-api")
        with mock.patch.object(payload, "OUT", out), mock.patch("sys.argv", arguments):
            payload.main()
        return built, pem_dir, out

    def test_packaging_rejects_missing_invalid_or_changed_metadata_before_removing_output(self):
        for bad in ("missing", "unknown", "changed"):
            with self.subTest(bad=bad), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                built, pem_dir, out = self.package_fixture(root)
                marker = out / "keep"
                marker.write_text("existing output")
                metadata = built / "build-provenance.json"
                if bad == "missing":
                    metadata.unlink()
                elif bad == "unknown":
                    record = json.loads(metadata.read_text())
                    record["schema"] = 1
                    metadata.write_text(json.dumps(record))
                else:
                    (built / "programs" / "libNbtAndroidAuto.so").write_bytes(b"changed")
                with mock.patch.object(payload, "OUT", out), mock.patch(
                        "sys.argv", ["make_payload.py", "test", "--built", str(built), "--pem-dir", str(pem_dir)]):
                    with self.assertRaisesRegex(SystemExit, "Cannot package build"):
                        payload.main()
                self.assertEqual(marker.read_text(), "existing output")

    def test_vehicle_install_reaches_connection_and_install(self):
        with tempfile.TemporaryDirectory() as directory:
            _, _, out = self.package_fixture(Path(directory), "qnx-sdp", "real")
            args = SimpleNamespace(cli="install", allow_qnx_hmi_stubs=False,
                                   allow_experimental_framework_api=False, root="", gateway="",
                                   key="test-key", host="test-host", port=22, user="root",
                                   known_hosts=None, force=False, restart=False)
            with mock.patch.object(installer, "payload_dir", return_value=out), \
                    mock.patch.object(installer, "Nbt") as connect, \
                    mock.patch.object(installer, "install") as install:
                installer.run_cli(args)
                connect.assert_called_once()
                install.assert_called_once()
                self.assertEqual(install.call_args.args[2], "")
                connect.return_value.close.assert_called_once()
            for root in ("/", "//", "/test/..", "relative", "/tmp/bad'path", "/var/opt/hmi/data/rw"):
                with self.subTest(root=root), self.assertRaises(installer.InstallError):
                    installer.validate_test_root(root)
            installer.validate_test_root("/tmp/nbt-test")
            installer.validate_test_root("")

    def test_manifest_rejects_incomplete_unsafe_or_inconsistent_payloads(self):
        for change in ("missing", "duplicate", "extra", "target", "mode", "size", "empty",
                       "digest", "version", "symlink"):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as directory:
                _, _, out = self.package_fixture(Path(directory), "qnx-sdp", "real")
                path = out / "manifest.json"
                record = json.loads(path.read_text())
                entry = record["files"][0]
                if change == "missing":
                    record["files"].pop()
                elif change == "duplicate":
                    record["files"].append(dict(entry))
                elif change == "extra":
                    record["files"].append(dict(entry, source="../outside"))
                elif change == "target":
                    entry["target"] = "/etc/unsafe"
                elif change == "mode":
                    entry["mode"] = "777"
                elif change == "size":
                    entry["size"] += 1
                elif change == "empty":
                    entry["size"] = 0
                elif change == "digest":
                    entry["sha256"] = "not-a-digest"
                elif change == "version":
                    record["version"] = "bad'; echo unsafe"
                else:
                    source = out / entry["source"]
                    source.unlink()
                    source.symlink_to(out / record["files"][1]["source"])
                path.write_text(json.dumps(record))
                with mock.patch.object(installer, "payload_dir", return_value=out), \
                        self.assertRaises(installer.InstallError):
                    installer.load_manifest()

    def test_stub_install_requires_opt_in_before_connect_or_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            _, _, out = self.package_fixture(Path(directory))
            nbt = mock.Mock()
            with mock.patch.object(installer, "payload_dir", return_value=out), \
                    mock.patch.object(installer, "Nbt") as connect:
                with self.assertRaisesRegex(installer.InstallError, "requires --allow-qnx-hmi-stubs"):
                    installer.run_cli(SimpleNamespace(cli="install", allow_qnx_hmi_stubs=False,
                                                      allow_experimental_framework_api=False))
                connect.assert_not_called()
                with self.assertRaises(installer.InstallError):
                    installer.install(nbt, lambda _: None, root="/test", force=True, restart=True)
                nbt.run.assert_not_called()
                nbt.put.assert_not_called()
                manifest = installer.load_manifest()
                confirm = mock.Mock(return_value=False)
                self.assertFalse(installer.confirm_gui_install(manifest, confirm))
                confirm.assert_called_once()
                self.assertTrue(installer.confirm_gui_install(manifest, lambda _: True))
                with mock.patch.object(installer, "preflight"):
                    nbt.run.return_value = (0, b"", b"")
                    installer.install(nbt, lambda _: None, root="/test", allow_qnx_hmi_stubs=True)
                self.assertTrue(nbt.put.called)
                args = SimpleNamespace(cli="install", allow_qnx_hmi_stubs=True, key="key", host="unused", port=22,
                                       user="test", known_hosts=None, root="/test", force=False, restart=False,
                                       gateway="", allow_experimental_framework_api=False)
                with mock.patch.object(installer, "paramiko", object()), mock.patch.object(installer, "install") as install:
                    installer.run_cli(args)
                    self.assertTrue(install.call_args.kwargs["allow_qnx_hmi_stubs"])
            self.assertFalse(any(path.name in ("libAppFramework.A.so", "libCoreFramework.A.so")
                                 for path in out.rglob("*")))

    def test_manifest_provenance_validation_and_other_install_modes(self):
        for toolchain, mode in (("qnx-sdp", "real"), ("open-experimental", "stubs"),
                                ("open-experimental", "real")):
            with self.subTest(toolchain=toolchain), tempfile.TemporaryDirectory() as directory:
                _, _, out = self.package_fixture(Path(directory), toolchain, mode)
                with mock.patch.object(installer, "payload_dir", return_value=out):
                    manifest = installer.load_manifest()
                    installer.check_install_allowed(manifest)
                    confirm = mock.Mock()
                    self.assertTrue(installer.confirm_gui_install(manifest, confirm))
                    confirm.assert_not_called()
                    path = out / "manifest.json"
                    record = json.loads(path.read_text())
                    del record["build_provenance"]
                    path.write_text(json.dumps(record))
                    with self.assertRaises(installer.InstallError):
                        installer.load_manifest()

        for bad in ("null", "unknown", "mismatch", "missing-mode"):
            with self.subTest(bad=bad), tempfile.TemporaryDirectory() as directory:
                _, _, out = self.package_fixture(Path(directory))
                path = out / "manifest.json"
                record = json.loads(path.read_text())
                if bad == "null":
                    record["build_provenance"] = None
                elif bad == "unknown":
                    record["build_provenance"]["toolchain"] = "unknown"
                elif bad == "mismatch":
                    record["build_provenance"]["plugin_sha256"] = "0" * 64
                else:
                    record["build_provenance"]["hmi_link"] = "missing"
                path.write_text(json.dumps(record))
                with mock.patch.object(installer, "payload_dir", return_value=out), \
                        self.assertRaises(installer.InstallError):
                    installer.load_manifest()

    def test_unreviewed_api_gate_requires_independent_package_and_install_opt_ins(self):
        provider = "libAppFramework.A.so"
        self.review["unreviewed"][provider] = [self.review["imports"][provider][0]]
        for toolchain, mode in (("qnx-sdp", "real"), ("open-experimental", "stubs"),
                                ("open-experimental", "real"), ("qnx-sdp", "stubs")):
            with self.subTest(toolchain=toolchain, mode=mode), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                built, pem_dir, out = self.package_fixture(root, toolchain, mode, experimental=True)
                marker = out / "keep"
                marker.write_text("existing output")
                with mock.patch.object(payload, "OUT", out), mock.patch(
                        "sys.argv", ["make_payload.py", "test", "--built", str(built),
                                     "--pem-dir", str(pem_dir)]):
                    with self.assertRaisesRegex(SystemExit, "allow-experimental-framework-api"):
                        payload.main()
                self.assertEqual(marker.read_text(), "existing output")
                with mock.patch.object(installer, "payload_dir", return_value=out):
                    manifest = installer.load_manifest()
                    with mock.patch.object(installer, "Nbt") as connect:
                        with self.assertRaises(installer.InstallError):
                            installer.run_cli(SimpleNamespace(
                                cli="install", allow_qnx_hmi_stubs=True,
                                allow_experimental_framework_api=False))
                        connect.assert_not_called()
                    nbt = mock.Mock()
                    with self.assertRaises(installer.InstallError):
                        installer.install(nbt, lambda _: None, allow_qnx_hmi_stubs=True, force=True)
                    nbt.put.assert_not_called()
                    nbt.run.assert_not_called()
                    self.assertFalse(installer.confirm_gui_install(manifest, lambda _: False))
                    if mode == "stubs" and toolchain == "qnx-sdp":
                        answers = iter([True, False])
                        self.assertFalse(installer.confirm_gui_install(manifest, lambda _: next(answers)))
                        with self.assertRaisesRegex(installer.InstallError, "allow-qnx-hmi-stubs"):
                            installer.check_install_allowed(manifest, allow_experimental_framework_api=True)
                    self.assertTrue(installer.confirm_gui_install(manifest, lambda _: True))
                    installer.check_install_allowed(manifest, True, True)
                    with mock.patch.object(installer, "preflight"):
                        nbt.run.return_value = (0, b"", b"")
                        installer.install(nbt, lambda _: None, root="/test", allow_qnx_hmi_stubs=True,
                                          allow_experimental_framework_api=True)
                    self.assertTrue(nbt.put.called)

    def test_packaging_rejects_stale_review_and_installer_rejects_malformed_review(self):
        with tempfile.TemporaryDirectory() as directory:
            built, pem_dir, out = self.package_fixture(Path(directory), "qnx-sdp", "real")
            metadata = built / "build-provenance.json"
            original = json.loads(metadata.read_text())
            for change in ("missing", "digest", "symbols", "unreviewed"):
                altered = json.loads(json.dumps(original))
                if change == "missing":
                    del altered["api_review"]
                elif change == "digest":
                    altered["api_review"]["declarations_sha256"] = "0" * 64
                elif change == "symbols":
                    altered["api_review"]["imports"]["libAppFramework.A.so"].append("new_symbol")
                else:
                    altered["api_review"]["unreviewed"]["libAppFramework.A.so"] = ["not_imported"]
                metadata.write_text(json.dumps(altered))
                with mock.patch.object(payload, "OUT", out), mock.patch(
                        "sys.argv", ["make_payload.py", "test", "--built", str(built),
                                     "--pem-dir", str(pem_dir)]):
                    with self.subTest(change=change), self.assertRaises(SystemExit):
                        payload.main()
            for review in (None, {}, dict(self.review, declarations_sha256="bad")):
                with self.subTest(review=review), self.assertRaises(installer.InstallError):
                    installer.validate_provenance(dict(original, api_review=review), b"fixture")


class GatewayInstallerTests(unittest.TestCase):
    def test_gateway_search_uses_enet_and_rejects_multiple_replies(self):
        route, probe = mock.MagicMock(), mock.MagicMock()
        route.getsockname.return_value = ("169.254.2.1", 0)
        route.getpeername.return_value = ("169.254.199.99", 9)
        packet = b"\x00" * 6 + b"DIAGADR BMWVIN"
        for replies, expected in (
            ([(packet, ("169.254.199.99", 6811)), (b"unrelated", ("169.254.2.2", 6811)),
              (packet, ("169.254.2.3", 6811))], "169.254.2.3"),
            ([(packet, ("169.254.2.3", 6811)), (packet, ("169.254.2.4", 6811))], None),
        ):
            probe.recvfrom.side_effect = [*replies, socket.timeout()]
            with mock.patch.object(installer.socket, "socket", side_effect=[route, probe]):
                route.__enter__.return_value = route
                probe.__enter__.return_value = probe
                if expected:
                    self.assertEqual(installer.discover_gateway("nbt"), expected)
                else:
                    with self.assertRaisesRegex(installer.InstallError, "Multiple gateways"):
                        installer.discover_gateway("nbt")
            probe.bind.assert_called_with(("169.254.2.1", 0))
            self.assertEqual(probe.sendto.call_args.args[1], ("169.254.255.255", 6811))

    def test_gateway_precedence_and_test_root(self):
        nbt = mock.Mock()
        nbt.run.return_value = (0, b"169.254.10.20\n", b"")
        log = mock.Mock()
        with mock.patch.object(installer, "discover_gateway", return_value="169.254.10.30") as discover:
            self.assertEqual(installer.select_gateway(nbt, log, "", "169.254.10.5", "nbt"),
                             ("169.254.10.5", True))
            nbt.run.assert_not_called()
            self.assertEqual(installer.select_gateway(nbt, log, "", "", "nbt"), ("169.254.10.20", False))
            discover.assert_not_called()
            nbt.run.return_value = (0, b"invalid\n", b"")
            self.assertEqual(installer.select_gateway(nbt, log, "/test", "", "nbt"), ("", False))
            discover.assert_not_called()
            self.assertEqual(installer.select_gateway(nbt, log, "", "", "nbt"), ("169.254.10.30", True))
            discover.assert_called_once_with("nbt")
            discover.return_value = ""
            self.assertEqual(installer.select_gateway(nbt, log, "", "", "nbt"), ("", False))
        with self.assertRaises(installer.InstallError):
            installer.gateway_address("169.254.10.5; reboot")

    def test_refresh_replaces_saved_address_without_triggering_reset(self):
        nbt, log = mock.Mock(), mock.Mock()
        with mock.patch.object(installer, "discover_gateway", return_value="169.254.10.30") as discover:
            self.assertEqual(installer.refresh_gateway(nbt, log, "nbt"), "169.254.10.30")
        discover.assert_called_once_with("nbt")
        nbt.put.assert_called_once_with(b"169.254.10.30\n", installer.RT_DIR + "/gateway", "600")
        nbt.run.assert_not_called()

    def test_refresh_preserves_saved_address_on_ambiguous_or_missing_gateway(self):
        for result, message in [("", "saved address was not changed"),
                                (installer.InstallError("Multiple gateways answered"), "Multiple gateways")]:
            with self.subTest(message=message):
                nbt = mock.Mock()
                with mock.patch.object(installer, "discover_gateway",
                                       side_effect=[result]) as discover:
                    with self.assertRaisesRegex(installer.InstallError, "test root"):
                        installer.refresh_gateway(nbt, mock.Mock(), "nbt", root="/test")
                    discover.assert_not_called()
                    with self.assertRaisesRegex(installer.InstallError, message):
                        installer.refresh_gateway(nbt, mock.Mock(), "nbt")
                nbt.put.assert_not_called()
                nbt.run.assert_not_called()

    def test_reset_refused_unconfirmed_or_accepted_without_retry(self):
        for result, message in [(0, None), (1, "communication failed"), (2, "refused"),
                                (3, "unconfirmed"), (-1, "unconfirmed"),
                                (EOFError(), "unconfirmed")]:
            with self.subTest(result=result):
                nbt = mock.Mock()
                nbt.run.side_effect = [(0, b"", b""), result if isinstance(result, Exception)
                                       else (result, b"", b"")]
                if message:
                    with self.assertRaisesRegex(installer.InstallError, message):
                        installer.restart_nbt(nbt, mock.Mock(), gateway="169.254.10.5")
                else:
                    installer.restart_nbt(nbt, mock.Mock(), gateway="169.254.10.5")
                self.assertEqual(nbt.run.call_count, 2)
                self.assertIn("/nbt_reset' '169.254.10.5'", nbt.run.call_args.args[0])
        nbt = mock.Mock()
        with self.assertRaisesRegex(installer.InstallError, "test root"):
            installer.restart_nbt(nbt, mock.Mock(), root="/test")
        nbt.run.assert_not_called()

    def test_zip_contains_versions_and_old_clock_warning(self):
        nbt = mock.Mock()

        def run(command, **kwargs):
            if command.startswith("sloginfo "):
                return 0, b"Application Version: NBT-test\n", b""
            if command.startswith("date "):
                return 0, b"2000-01-01 01:02:03 UTC\n", b""
            return 1, b"", b"unavailable"

        nbt.run.side_effect = run
        with tempfile.TemporaryDirectory() as directory:
            zip_path = Path(directory) / "logs.zip"
            installer.save_logs(nbt, mock.Mock(), zip_path)
            with installer.zipfile.ZipFile(zip_path) as archive:
                report = archive.read("versions.txt").decode()
        self.assertIn("NBT software: NBT-test", report)
        self.assertIn("HMI version: unavailable", report)
        self.assertIn("head-unit clock is before 2020", report)


class EnetRestartTests(unittest.TestCase):
    REQUEST = mock.call(bytes.fromhex("00 00 00 04 00 01 F4 63 11 01"))

    @staticmethod
    def frame(control, payload=b""):
        return struct.pack(">IH", len(payload), control) + payload

    def run_exchange(self, frames, error=None):
        source = io.BytesIO(frames)
        sock, log = mock.MagicMock(), mock.Mock()
        sock.recv.side_effect = lambda size: source.read(min(size, 2))
        with mock.patch.object(installer, "enet_route", return_value=("169.254.10.1", "169.254.10.2")), \
                mock.patch.object(installer, "discover_on_enet", return_value="169.254.10.3") as discover, \
                mock.patch.object(installer.socket, "create_connection", return_value=sock) as connect, \
                mock.patch.object(installer.time, "sleep"):
            if error is None:
                installer.restart_nbt_enet("nbt", log)
                log.assert_called_with("NBT accepted the diagnostic reset.")
            else:
                with self.assertRaisesRegex(installer.InstallError, error):
                    installer.restart_nbt_enet("nbt", log)
            self.assertEqual(discover.call_args.args[:2], ("169.254.10.1", "169.254.10.2"))
            self.assertEqual(connect.call_args.args, (("169.254.10.3", 6801),))
            self.assertEqual(connect.call_args.kwargs["source_address"], ("169.254.10.1", 0))
        return sock.sendall.call_args_list

    def test_fragmented_frames_alive_check_and_pending_without_resend(self):
        frames = (self.frame(2, b"\x63\xf4\x51\x01") + self.frame(0x12)
                  + self.frame(1, b"\x63\xf4\x7f\x11\x78") + self.frame(1, b"\x63\xf4\x51\x01"))
        self.assertEqual(self.run_exchange(frames), [
            self.REQUEST, mock.call(bytes.fromhex("00 00 00 02 00 13 00 F4"))])

    def test_only_matching_busy_reply_can_trigger_a_retry(self):
        frames = (self.frame(1, b"\x64\xf4\x51\x01") + self.frame(1, b"\x63\xf5\x7f\x11\x21")
                  + self.frame(1, b"\x63\xf4\x7f\x11\x21") * 3)
        self.assertEqual(self.run_exchange(frames, "refused"), [self.REQUEST] * 3)

    def test_disconnect_and_invalid_frame_do_not_retry(self):
        for frames in (b"", struct.pack(">IH", 257, 1),
                       self.frame(1, b"\x63\xf4\x7f\x11\x78") + self.frame(1, b"\x63\xf4\x7f\x11\x21")):
            with self.subTest(frames=frames):
                self.assertEqual(self.run_exchange(frames, "unconfirmed"), [self.REQUEST])

    def test_no_tcp_reset_without_a_unique_gateway(self):
        with mock.patch.object(installer, "enet_route", return_value=("169.254.10.1", "169.254.10.2")), \
                mock.patch.object(installer, "discover_on_enet",
                                  side_effect=["", installer.InstallError("Multiple gateways")]), \
                mock.patch.object(installer.socket, "create_connection") as connect:
            for message in ("No gateway", "Multiple gateways"):
                with self.assertRaisesRegex(installer.InstallError, message):
                    installer.restart_nbt_enet("nbt", mock.Mock())
            connect.assert_not_called()

    def test_cli_requires_confirmation_but_not_ssh(self):
        args = SimpleNamespace(cli="restart-enet", root="", gateway="", host="nbt", confirm_enet_restart=False)
        with mock.patch.object(installer, "paramiko", None), mock.patch.object(installer, "Nbt") as ssh, \
                mock.patch.object(installer, "restart_nbt_enet") as reset:
            with self.assertRaisesRegex(installer.InstallError, "confirm-enet-restart"):
                installer.run_cli(args)
            reset.assert_not_called()
            args.confirm_enet_restart = True
            installer.run_cli(args)
            reset.assert_called_once_with("nbt", print)
            ssh.assert_not_called()


@unittest.skipIf(installer.paramiko is None, "Paramiko is required for SSH tests")
class InstallerHostKeyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server_key = installer.paramiko.ECDSAKey.generate()
        cls.other_key = installer.paramiko.ECDSAKey.generate()

    @contextlib.contextmanager
    def server(self):
        paramiko = installer.paramiko
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        listener.settimeout(10)
        stop = threading.Event()

        class Server(paramiko.ServerInterface):
            def __init__(self):
                self.auth_attempts = 0

            def check_auth_password(self, username, password):
                self.auth_attempts += 1
                return paramiko.AUTH_SUCCESSFUL

        server = Server()

        def serve():
            transport = None
            try:
                connection, _ = listener.accept()
                transport = paramiko.Transport(connection)
                transport.add_server_key(self.server_key)
                transport.start_server(server=server)
                stop.wait(10)
            except (OSError, EOFError, paramiko.SSHException):
                pass
            finally:
                if transport:
                    transport.close()
                listener.close()

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        try:
            yield listener.getsockname()[1], server
        finally:
            stop.set()
            thread.join(12)
            self.assertFalse(thread.is_alive())

    def known_hosts(self, directory, port, key):
        path = Path(directory) / "known_hosts"
        path.write_text("[127.0.0.1]:%d %s %s\n" % (port, key.get_name(), key.get_base64()))
        return path

    def test_pinned_host_connects(self):
        with tempfile.TemporaryDirectory() as directory, self.server() as (port, server):
            path = self.known_hosts(directory, port, self.server_key)
            nbt = installer.Nbt("127.0.0.1", port, "test", password="test", log=lambda _: None, known_hosts=path)
            nbt.close()
            self.assertEqual(server.auth_attempts, 1)

    def test_unknown_and_changed_host_keys_fail_before_authentication(self):
        for changed in (False, True):
            with self.subTest(changed=changed), tempfile.TemporaryDirectory() as directory, self.server() as (port, server):
                path = Path(directory) / "known_hosts"
                if changed:
                    self.known_hosts(directory, port, self.other_key)
                else:
                    path.write_text("")
                with self.assertRaises(installer.InstallError):
                    installer.Nbt("127.0.0.1", port, "test", password="test", log=lambda _: None,
                                  known_hosts=path)
                self.assertEqual(server.auth_attempts, 0)

    def test_missing_known_hosts_fails_without_connecting(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
                installer.paramiko.SSHClient, "connect") as connect:
            missing = Path(directory) / "missing"
            with self.assertRaisesRegex(installer.InstallError, "known-hosts"):
                installer.Nbt("127.0.0.1", 22, "test", known_hosts=missing)
            connect.assert_not_called()

    def test_default_still_accepts_unknown_key(self):
        with self.server() as (port, server):
            nbt = installer.Nbt("127.0.0.1", port, "test", password="test", log=lambda _: None)
            nbt.close()
            self.assertEqual(server.auth_attempts, 1)


if __name__ == "__main__":
    unittest.main()
