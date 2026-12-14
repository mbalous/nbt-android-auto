"""Exercise diagnostic tools without the QNX SDK or a head unit."""
from contextlib import contextmanager
import errno
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

import nbt_pull_logs
import nbt_pull_phone_logs

SOURCE = Path(__file__).resolve().parents[1] / "src"


class ResetToolTests(unittest.TestCase):
    REQUEST = bytes.fromhex("00 00 00 04 00 01 F4 63 11 01")

    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        work = Path(directory.name)
        cls.helper = work / "nbt_reset"
        fixture = work / "fixture.c"
        fixture.write_text(
            r'''
#include <stdlib.h>
#define main installed_main
#include "nbt_reset.c"
#undef main

static unsigned short test_port;
static int fake_gateway(const struct sockaddr_in *gw, int64_t deadline)
{
    struct sockaddr_in peer = *gw;
    peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    peer.sin_port = htons(test_port);
    return connect_gateway(&peer, deadline);
}

int main(int argc, char **argv)
{
    if (argc == 2) return installed_main(argc, argv);
    test_port = (unsigned short)atoi(argv[1]);
    return run_reset(argc - 2, argv + 2, atoi(argv[2]), fake_gateway);
}
''', encoding="ascii")
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=gnu99", "-Wall", "-Wextra", "-Werror",
             "-I", str(SOURCE / "idrive/reboot"), str(fixture), "-o", str(cls.helper)],
            check=True,
        )

    @contextmanager
    def gateway(self, *args, budget=4000):
        for attempt in range(3):
            try:
                listener = socket.create_server(("127.0.0.1", 0))
                break
            except OSError as exc:
                if exc.errno != errno.EADDRINUSE or attempt == 2:
                    raise
        with listener:
            listener.settimeout(4)
            cmd = [self.helper, str(listener.getsockname()[1]), str(budget), *args, "169.254.10.5"]
            with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
                try:
                    peer, _ = listener.accept()
                    with peer:
                        peer.settimeout(4)
                        yield proc, peer
                finally:
                    if proc.poll() is None:
                        proc.kill()

    @staticmethod
    def frame(control, body=b""):
        return struct.pack(">IH", len(body), control) + body

    @classmethod
    def reply(cls, uds, addresses=b"\x63\xf4"):
        return cls.frame(1, addresses + uds)

    def expect_request(self, peer, request=REQUEST):
        received = bytearray()
        while len(received) < len(request):
            chunk = peer.recv(len(request) - len(received))
            if not chunk:
                break
            received.extend(chunk)
        self.assertEqual(received, request)

    def expect_result(self, proc, code, message):
        out, err = proc.communicate(timeout=4)
        self.assertEqual(proc.returncode, code, (out, err))
        self.assertIn(message, out + err)

    def test_fragmented_replies_ack_alive_and_pending(self):
        with self.gateway() as (proc, peer):
            self.expect_request(peer)
            peer.sendall(self.frame(2, self.REQUEST[6:]) + self.frame(0x12))
            self.expect_request(peer, self.frame(0x13, b"\x00\xf4"))
            peer.sendall(self.reply(b"\x7f\x11\x78"))
            accepted = self.reply(b"\x51\x01")
            for part in (accepted[:2], accepted[2:7], accepted[7:]):
                peer.sendall(part)
                time.sleep(0.01)
            self.assertEqual(peer.recv(1), b"")
            self.expect_result(proc, 0, "reset accepted")

    def test_only_matching_diagnosis_replies_count(self):
        with self.gateway() as (proc, peer):
            self.expect_request(peer)
            peer.sendall(self.frame(2, b"\x63\xf4\x51\x01")
                         + self.reply(b"\x51\x01", b"\x64\xf4")
                         + self.reply(b"\x7f\x11\x21", b"\x63\xf5")
                         + self.reply(b"\x7f\x22\x21")
                         + self.reply(b"\x7f\x11\x22"))
            self.assertEqual(peer.recv(1), b"")
            self.expect_result(proc, 2, "reset refused: 7F 11 22")

    def test_busy_retries_are_bounded(self):
        with self.gateway(budget=6000) as (proc, peer):
            for _ in range(3):
                self.expect_request(peer)
                peer.sendall(self.reply(b"\x7f\x11\x21"))
            self.assertEqual(peer.recv(1), b"")
            self.expect_result(proc, 2, "reset refused: 7F 11 21")

    def test_ambiguous_results_do_not_retry(self):
        cases = (
            (struct.pack(">IH", 257, 1), "invalid HSFZ frame"),
            (self.frame(0x40), "HSFZ server error"),
            (self.reply(b"\x7f\x11\x78") + self.reply(b"\x7f\x11\x21"), "busy reply after response pending"),
            (b"", "reset unconfirmed"),
        )
        for data, message in cases:
            with self.subTest(message=message), self.gateway() as (proc, peer):
                self.expect_request(peer)
                if data:
                    peer.sendall(data)
                else:
                    peer.shutdown(socket.SHUT_WR)
                self.assertEqual(peer.recv(1), b"")
                self.expect_result(proc, 3, message)

    def test_pending_does_not_extend_overall_deadline(self):
        with self.gateway(budget=600) as (proc, peer):
            self.expect_request(peer)
            peer.sendall(self.reply(b"\x7f\x11\x78") * 16)
            self.assertEqual(peer.recv(1), b"")
            self.expect_result(proc, 3, "reset unconfirmed")

    def test_connect_only_and_production_loopback_rejection(self):
        with self.gateway("-n") as (proc, peer):
            self.assertEqual(peer.recv(1), b"")
            self.expect_result(proc, 0, "no reset sent")
        result = subprocess.run([self.helper, "127.0.0.1"], capture_output=True, text=True, timeout=2)
        self.assertEqual(result.returncode, 1)
        self.assertIn("non-loopback", result.stderr)


class DiagnosticToolTests(unittest.TestCase):
    def test_nbt_watcher_tracks_owned_session_without_printf(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            package, ram = work / "package", work / "ram"
            (package / "logs").mkdir(parents=True)
            (package / "extended-log-history").touch()
            (ram / "nbt-aa-native").mkdir(parents=True)
            script = work / "boot.sh"
            script.write_text((SOURCE.parent / "scripts/nbt-aa-boot.sh").read_text()
                              .replace("/var/opt/hmi/data/rw/NbtAndroidAutoRT", str(package))
                              .replace("/fs/ram3", str(ram)))
            driver = r'''
script=$1
fixture_status=$2/nbt-aa-native/status.txt
set -- --watch "$$"
iteration=0
printf() { echo 'unexpected printf' >&2; exit 99; }
sloginfo() { :; }
sleep() {
    iteration=$((iteration + 1))
    case "$iteration" in
        1) echo "pid=$$
state=running
session=7" > "$fixture_status" ;;
        2) echo "pid=$$
state=draining
session=7" > "$fixture_status" ;;
        *) kill -TERM "$$" ;;
    esac
}
echo "pid=1
state=running
session=99" > "$fixture_status"
. "$script"
'''
            result = subprocess.run(["sh", "-c", driver, "watch-test", str(script), str(ram)],
                                    capture_output=True, text=True, check=True, timeout=10)
            self.assertNotIn("unexpected printf", result.stderr)
            states = (package / "logs/states.txt").read_text()
            self.assertIn("state=running session=7", states)
            self.assertIn("state=draining session=7", states)
            self.assertNotIn("session=99", states)
            context = (package / "logs/usb-events.txt").read_text()
            self.assertRegex(context, r"phase=start session=\d+-7")
            self.assertRegex(context, r"phase=end session=\d+-7")
            history, = (package / "history").glob("run-*.txt")
            self.assertIn("watch ended", history.read_text())

    def test_loader_guards(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            compiler = os.environ.get("CXX", "c++")
            for name in ("android_auto/tls_capabilities.cpp", "idrive/check_plugin.cpp"):
                executable = work / Path(name).stem
                subprocess.run([compiler, "-std=gnu++0x", "-Wall", "-Wextra",
                                str(SOURCE / name), "-ldl", "-o", str(executable)], check=True)
            result = subprocess.run([work / "tls_capabilities", work / "missing.so"],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 4)
            self.assertIn("SSL_LOAD_FAILED", result.stderr)
            result = subprocess.run([work / "check_plugin"], timeout=5)
            self.assertEqual(result.returncode, 2)


class LogSummaryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dest = Path(temp.name) / "pull"
        out = patch.object(nbt_pull_logs, "OUT", Path(temp.name))
        out.start()
        self.addCleanup(out.stop)

    def write(self, name, content):
        path = self.dest / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def test_missing_and_empty_event_logs_are_distinguished(self):
        self.dest.mkdir()
        self.assertIn("event-based session counts unavailable", nbt_pull_logs.summary(self.dest))
        self.assertIn("boot log unavailable", nbt_pull_logs.summary(self.dest))
        events = "car/var/opt/hmi/data/rw/NbtAndroidAutoRT/events.log"
        self.write(events, "")
        text = nbt_pull_logs.summary(self.dest)
        self.assertIn("0 sessions started, 0 ended", text)
        self.assertNotIn("event-based session counts unavailable", text)

    def test_remote_event_read_failure_is_not_reported_as_zero(self):
        self.write("car/var/opt/hmi/data/rw/NbtAndroidAutoRT/events.log", "")
        self.write("live/events-status.txt", "events.log=unreadable\nevents.log.1=missing\n")
        text = nbt_pull_logs.summary(self.dest)
        self.assertIn("event-based session counts unavailable (unreadable: events.log)", text)
        self.assertNotIn("0 sessions started", text)

    def test_session_records_are_shown_without_double_counting_errors(self):
        record = "car/var/opt/hmi/data/rw/NbtAndroidAutoRT/session-summaries/one.txt"
        self.write(record, "session=1-2 time=2026-11-25 14:42:37 uptime_ms=123\n"
                   "outcome=capture ended\nAA_USB_IN_FAILED actual_valid=0\n")
        text = nbt_pull_logs.summary(self.dest)
        self.assertIn("session-summaries/one.txt", text)
        self.assertIn("AA_USB_IN_FAILED actual_valid=0", text)
        self.assertNotIn("1x USB transfer failed", text)

    def test_running_capture_is_separate_from_old_usb_failures_and_system_warnings(self):
        ram = "car/fs/ram3/"
        self.write(ram + "nbt-aa-state", "state=running\nphone=1\nsession=1\n")
        self.write(ram + "nbt-aa-native/capture-1.log", "AA_VIDEO_CAPTURE_BEGIN\nAA_STALL no video frame\n")
        self.write(ram + "nbt-aa-native/capture-4.log", "AA_USB_IN_FAILED rc=0 status=02000005 bytes=0\n")
        self.write("live/sloginfo.txt", "EHCI - Error on Control Transfer ( abc ) - Retrying transfer(count 1)\n"
                   "EHCI - Error on Control Transfer ( abc )\n"
                   "screen: win_post_ref: couldn't allocate display handle for window 11\n")

        text = nbt_pull_logs.summary(self.dest)
        _, active, system, other = text.split("\n## ")[-4:]
        self.assertIn("capture-1.log", active)
        self.assertIn("1x video stall", active)
        self.assertNotIn("USB transfer failed", active)
        self.assertIn("1x EHCI transfer error", system)
        self.assertIn("1x display-handle warning", system)
        self.assertIn("1x USB transfer failed", other)
        self.assertIn("capture-4.log", other)
        self.assertNotIn("video stall", other)
        self.assertEqual(nbt_pull_logs.summary(self.dest), text)

    def test_running_state_does_not_make_an_already_ended_capture_active(self):
        ram = "car/fs/ram3/"
        self.write(ram + "nbt-aa-state", "state=running\nphone=1\nsession=1\n")
        self.write(ram + "nbt-aa-native/capture-1.log", "AA_VIDEO_CAPTURE_BEGIN\n"
                   "AA_USB_IN_FAILED rc=0 status=02000005 bytes=0\nAA_VIDEO_CAPTURE_END\n")

        _, active, _, other = nbt_pull_logs.summary(self.dest).split("\n## ")[-4:]
        self.assertIn("no matching in-progress capture", active)
        self.assertNotIn("USB transfer failed", active)
        self.assertIn("1x USB transfer failed", other)

    def test_capture_already_shutting_down_is_not_active(self):
        ram = "car/fs/ram3/"
        self.write(ram + "nbt-aa-state", "state=running\nphone=1\nsession=1\n")
        self.write(ram + "nbt-aa-native/capture-1.log", "AA_VIDEO_CAPTURE_BEGIN\n"
                   "AA_LIVE_WRITER_FAILED errno=32 uptime_ms=1234\n"
                   "AA_VIDEO_CAPTURE_STOP reason=session_inactive local_shutdown=capture_error uptime_ms=1334\n")

        _, active, _, other = nbt_pull_logs.summary(self.dest).split("\n## ")[-4:]
        self.assertIn("no matching in-progress capture", active)
        self.assertIn("1x video FIFO writer failed", other)


class PhoneLogTests(unittest.TestCase):
    def test_saves_read_only_snapshot_and_clock_bracket(self):
        serial = "192.0.2.1:12345"
        payload = b"1700000000.001  100  100 I UsbDeviceManager: accessory mode\n"
        with tempfile.TemporaryDirectory() as work, patch.object(nbt_pull_phone_logs, "OUT", Path(work)), patch.object(
            nbt_pull_phone_logs.subprocess, "run",
            side_effect=[subprocess.CompletedProcess([], 0, stdout=data, stderr=b"")
                         for data in (b"device\r\n", b"1700000000.123456789\r\n", payload,
                                      b"USB_STATE=DISCONNECTED\n")],
        ) as adb, patch.object(nbt_pull_phone_logs.time, "time_ns", side_effect=[1700000000000000000, 1700000000200000000]):
            folder, warnings = nbt_pull_phone_logs.pull("adb", serial)
            self.assertEqual(warnings, [])
            self.assertEqual(list(Path(work).iterdir()), [folder])
            self.assertEqual((folder / "logcat.txt").read_bytes(), payload)
            self.assertEqual((folder / "usb-service.txt").read_bytes(), b"USB_STATE=DISCONNECTED\n")
            self.assertEqual(json.loads((folder / "clock.json").read_text()), {
                "phone_epoch_seconds": 1700000000,
                "phone_epoch_ns": 1700000000123456789,
                "phone_clock_resolution_ns": 1,
                "host_epoch_ns_before": 1700000000000000000,
                "host_epoch_ns_after": 1700000000200000000,
            })
            if os.name == "posix":
                self.assertEqual(folder.stat().st_mode & 0o777, 0o700)
                self.assertEqual((folder / "logcat.txt").stat().st_mode & 0o777, 0o600)
            self.assertEqual([call.args[0][:3] for call in adb.call_args_list], [["adb", "-s", serial]] * 4)
            self.assertEqual(adb.call_args_list[2].args[0][3:], [
                "logcat", "-d", "-t", "5000", "-b", "main", "-b", "system", "-b", "events", "-v", "epoch",
            ])
            self.assertEqual(adb.call_args.args[0][3:], ["shell", "dumpsys", "usb"])

    def test_saves_logcat_when_usb_history_is_unavailable(self):
        serial = "192.0.2.1:12345"
        with tempfile.TemporaryDirectory() as work, patch.object(nbt_pull_phone_logs, "OUT", Path(work)), patch.object(
            nbt_pull_phone_logs.subprocess, "run",
            side_effect=[subprocess.CompletedProcess([], 0, stdout=data, stderr=b"")
                         for data in (b"device\n", b"1700000000.%N\n", b"log data\n")]
            + [subprocess.CompletedProcess([], 1, stdout=b"", stderr=b"USB service unavailable")],
        ):
            folder, (warning,) = nbt_pull_phone_logs.pull("adb", serial)
            self.assertIn("USB service unavailable", warning)
            self.assertEqual((folder / "logcat.txt").read_bytes(), b"log data\n")
            self.assertIn(warning, (folder / "usb-service-error.txt").read_text())
            clock = json.loads((folder / "clock.json").read_text())
            self.assertEqual(clock["phone_clock_resolution_ns"], 1000000000)

    def test_watch_preserves_filtered_events_after_the_general_snapshot(self):
        serial = "192.0.2.1:12345"
        event = b"1700000000.001  100  100 I UsbDeviceManager: USB_STATE=DISCONNECTED\n"
        with tempfile.TemporaryDirectory() as work, patch.object(nbt_pull_phone_logs, "OUT", Path(work)), patch.object(
            nbt_pull_phone_logs.subprocess, "run",
            side_effect=[subprocess.CompletedProcess([], 0, stdout=data, stderr=b"")
                         for data in (b"device\n", b"1700000000.%N\n", b"log data\n", b"USB history\n")]
            + [subprocess.TimeoutExpired("adb", 600, output=event)],
        ) as adb:
            folder, warnings = nbt_pull_phone_logs.pull("adb", serial, watch_seconds=600)
            self.assertEqual(warnings, [])
            self.assertEqual((folder / "usb-events.txt").read_bytes(), event)
            self.assertEqual((folder / "logcat.txt").read_bytes(), b"log data\n")
            command = adb.call_args.args[0]
            self.assertEqual(command[:4], ["adb", "-s", serial, "logcat"])
            self.assertNotIn("-d", command)
            self.assertIn("*:S", command)
            self.assertIn("UsbDeviceManager:V", command)
            self.assertEqual(adb.call_args.kwargs["timeout"], 600)

    def test_watch_preserves_partial_events_and_warns_when_adb_disconnects(self):
        with tempfile.TemporaryDirectory() as work, patch.object(nbt_pull_phone_logs, "OUT", Path(work)), patch.object(
            nbt_pull_phone_logs.subprocess, "run",
            side_effect=[subprocess.CompletedProcess([], 0, stdout=data, stderr=b"")
                         for data in (b"device\n", b"1700000000.%N\n", b"log data\n", b"USB history\n")]
            + [subprocess.CompletedProcess([], 1, stdout=b"partial watch\n", stderr=b"device offline")],
        ):
            folder, (warning,) = nbt_pull_phone_logs.pull("adb", "192.0.2.1:12345", watch_seconds=600)
            self.assertIn("ended before 600 seconds: device offline", warning)
            self.assertEqual((folder / "usb-events.txt").read_bytes(), b"partial watch\n")
            self.assertIn(warning, (folder / "usb-events-error.txt").read_text())

    def test_offline_phone_does_not_create_snapshot(self):
        with tempfile.TemporaryDirectory() as work, patch.object(nbt_pull_phone_logs, "OUT", Path(work)), patch.object(
            nbt_pull_phone_logs.subprocess, "run",
            return_value=subprocess.CompletedProcess([], 1, stdout=b"", stderr=b"device offline"),
        ) as adb:
            with self.assertRaisesRegex(RuntimeError, "device offline"):
                nbt_pull_phone_logs.pull("adb", "192.0.2.1:12345")
            adb.assert_called_once()
            self.assertEqual(list(Path(work).iterdir()), [])
