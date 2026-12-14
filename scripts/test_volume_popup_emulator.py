#!/usr/bin/env python3
"""Exercise real nbt_knob over emulator MOST and verify an independent popup window."""
import argparse
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[1]
FRAME_SIZE = (1280, 480)
STAGES = range(1, 10)
KNOB = ROOT / "src/android_auto/knob"
INPUTS = {
    "report-only": (None, 5),
    "wheel-up": ("wheel-up", 10),
    "dashboard-up": ("dashboard-up", 30),
    "maximum": ("dashboard-up", 40),
    "hidden": ("wheel-down", 20),
    "minimum": ("wheel-down", 0),
    "disabled": ("dashboard-up", 10),
}
CONTROLS = {
    "wheel-up": (0x02, 0x401, bytes.fromhex("00 00 02 01")),
    "wheel-down": (0x02, 0x401, bytes.fromhex("00 00 01 01")),
    "dashboard-up": (0x0C, 0xC01, bytes.fromhex("02 01")),
}
GUEST_SETUP = """#!/boot/bin/sh
set -e
/boot/bin/mkdir -p /var/tmp/aa-popup-ram3/nbt-aa-native /var/opt/hmi/data/rw/NbtAndroidAutoRT
/boot/bin/ln -sP /var/tmp/aa-popup-ram3 /fs/ram3
: > /var/opt/hmi/data/rw/NbtAndroidAutoRT/aa-volume-overlay
NBT_DSI_LIB=/boot/lib/libsys_dsi_colibry.so.3 NBT_PROMPT_CONN=0 /boot/nbt_knob --seconds 40 &
knob_pid=$!
trap 'kill "$knob_pid" 2>/dev/null || true' 0
/boot/volume-popup-emulator
"""


def startup_script(script):
    marker = b"echo HMI_ORIGINAL_RUN_TEST;"
    probe = b"/boot/bin/sh /boot/popup-setup.sh || echo VOLUME_POPUP_FAIL guest_setup; " + marker
    result = bytearray()
    offset = changed = 0
    while offset + 2 <= len(script):
        size = struct.unpack_from("<H", script, offset)[0]
        if not size:
            result.extend(script[offset:])
            break
        if size < 4 or size % 4 or offset + size > len(script):
            raise ValueError("Unexpected NBT startup script record")
        record = script[offset:offset + size]
        if marker in record:
            if record[2] != 0 or record.count(marker) != 1:
                raise ValueError("Unexpected HMI launch record")
            record = bytearray(record.replace(marker, probe))
            record.extend(b"\0" * (-len(record) % 4))
            struct.pack_into("<H", record, 0, len(record))
            changed += 1
        result.extend(record)
        offset += size
    else:
        raise ValueError("Missing NBT startup script terminator")
    if changed != 1:
        raise ValueError("Expected one HMI launch record")
    return result


def verify(frames, serial):
    missing = set(STAGES) - frames.keys()
    times = {int(stage): int(ms) for stage, ms in re.findall(
        r"(?m)^VOLUME_POPUP_STAGE (\d+) (\d+)\r?$", serial)}
    if missing or set(times) != set(STAGES) or "VOLUME_POPUP_PASS" not in serial:
        raise RuntimeError(f"Guest did not finish all stages; missing captured frames: {sorted(missing)}")
    events = {name: (int(level), int(maximum)) for name, level, maximum in re.findall(
        r"(?m)^VOLUME_POPUP_EVENT (\S+) \d+ (\d+) (\d+)\r?$", serial)}
    if events != {name: (level, 40) for name, (control, level) in INPUTS.items() if control}:
        raise RuntimeError(f"Wrong events from the guest nbt_knob: {events}")
    adjustment = re.search(r"(?m)^VOLUME_POPUP_ADJUSTMENT (\d+)\r?$", serial)
    if not adjustment or not 2000 <= times[4] - int(adjustment[1]) < 2500:
        raise RuntimeError("The popup did not expire after the latest adjustment")

    def pixel(stage, point, expected):
        actual = frames[stage].getpixel(point)
        if actual != expected:
            raise RuntimeError(f"Stage {stage} pixel {point}: expected {expected}, got {actual}")

    for stage in STAGES:
        if stage != 6:
            pixel(stage, (640, 160), (40, 122, 84))
        pixel(stage, (80, 120), ((39, 32, 56) if stage == 6 else
                                 (0, 0, 0) if stage >= 5 else (40, 122, 84)))
        pixel(stage, (640, 25), ((23, 27, 34) if stage in (2, 3, 5, 8) else
                                 (39, 32, 56) if stage == 6 else (24, 54, 86)))

    blue, track = (74, 183, 255), (65, 75, 89)
    for stage, width in ((2, 42), (3, 126), (5, 168), (8, 0)):
        for column in range(168):
            pixel(stage, (556 + column, 44), blue if column < width else track)
        pixel(stage, (556, 26), (255, 255, 255))  # first pixel of the MEDIA VOLUME label
    numbers = {frames[stage].crop((690, 26, 724, 36)).tobytes() for stage in (2, 3, 5, 8)}
    if len(numbers) != 4:
        raise RuntimeError("Percentage readout did not change")
    for stage, tile, empty in ((2, 100, 116), (3, 116, 100), (4, 116, 100)):
        pixel(stage, (tile, 200), (255, 255, 255))
        pixel(stage, (empty, 200), (24, 54, 86))
    pixel(4, (1, 1), (3, 0x55, 0xaa))  # expiry did not redraw the projection
    unobstructed = frames[1].copy()
    unobstructed.paste((24, 54, 86), (100, 200, 108, 208))
    unobstructed.paste((255, 255, 255), (116, 200, 124, 208))
    if ImageChops.difference(unobstructed, frames[4]).crop((0, 4, *FRAME_SIZE)).getbbox():
        raise RuntimeError("Expiry did not restore the unobstructed moving projection")
    if ImageChops.difference(frames[7], frames[9]).crop((0, 4, *FRAME_SIZE)).getbbox():
        raise RuntimeError("Opt-out changed the unobstructed projection")
    for stage, background in ((2, 1), (3, 4), (5, 7), (8, 7)):
        # Ignore the top-left stage marker; the remaining difference must be exactly the panel.
        changed = ImageChops.difference(frames[stage], frames[background]).crop((0, 4, *FRAME_SIZE))
        if changed.getbbox() != (544, 14, 736, 52):
            raise RuntimeError(f"Stage {stage} popup was misplaced or disturbed the background")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emulator", type=Path, required=True, help="BMW-NBT-Emulator checkout")
    parser.add_argument("--compiler", required=True, help="QNX C++ cross-compiler")
    parser.add_argument("--output", type=Path, required=True, help="new directory for captured PNGs")
    parser.add_argument("--accelerator", choices=("kvm", "tcg"), default="kvm")
    args = parser.parse_args()
    emulator, output = args.emulator.resolve(), args.output.resolve()
    profile = emulator / "outputs/native-windows/original/linux"
    source, renderer = profile / "boot.ifs", profile / "nbt-glhost-v2"
    if not source.is_file() or not renderer.is_file():
        parser.error(f"Build the emulator's paired profile with build.py window-profile; expected {profile}")
    output.mkdir(parents=True)
    sys.path[:0] = [str(emulator / path) for path in (
        "tools", "work/graphics-port/hmi-runner", "work/graphics-port/native-controls"
    )]
    from inspect_nbt_ifs import find_imagefs
    from native_controls import data_frame
    from repack_nbt_ifs import repack
    from run_hmi import run

    frames, stop, finished = {}, threading.Event(), threading.Event()
    capture = input_link = None
    sent = []

    def ready(info):
        nonlocal capture, input_link
        # The guest graphics bridge requires both virtio ports to be connected.
        input_link = socket.create_connection(("127.0.0.1", info["input_port"]), timeout=5)
        input_link.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        folder = Path(info["run_directory"])

        def watch():
            target = None
            while not finished.is_set():
                finished.wait(.035)
                try:
                    serial = (folder / "serial_com1.log").read_text(errors="replace")
                    stages = re.findall(r"(?m)^VOLUME_POPUP_STAGE (\d+) \d+\r?$", serial)
                    frame_path = folder / "frame.ppm"
                    stage = int(stages[-1]) if stages else 0
                    if stage in STAGES and stage not in frames and frame_path.is_file():
                        with Image.open(frame_path) as frame:
                            marker = 3 if stage == 4 else stage
                            if (frame.size == FRAME_SIZE and frame.getpixel((1, 1)) == (marker, 0x55, 0xaa)
                                    and (stage != 4 or frame.getpixel((640, 25)) == (24, 54, 86))):
                                frames[stage] = frame.copy()
                    if target is None and "[MOST] link up" in serial and "NBT_MTP_VIRTIO_BIDIRECTIONAL_READY" in serial:
                        match = re.search(r"\[MOST\] registered: clientId=\d+ deviceId=0x([0-9A-Fa-f]{4})\r?$",
                                          serial, re.MULTILINE)
                        if match and int(match[1], 16) not in (0, 0xffff):
                            target = int(match[1], 16)
                            # Register the virtual peripheral FBlock/instance pairs with mtp2most.
                            for block, inst in ((0x15, 2), (0x15, 0x0C), (0x20, 0)):
                                input_link.sendall(bytes((0, 7, 1, 0, 2, block, inst)))
                    if target is not None:
                        for name in re.findall(r"(?m)^VOLUME_POPUP_INPUT (\S+)\r?$", serial):
                            if name not in sent:
                                control, level = INPUTS[name]
                                payload = data_frame(target, 0x20, 0, 0xC08, bytes((1, 0, level, 0, 40)))
                                if control:
                                    inst, function, data = CONTROLS[control]
                                    payload = data_frame(target, 0x15, inst, function, data) + payload
                                input_link.sendall(payload)
                                sent.append(name)
                    if "VOLUME_POPUP_FAIL" in serial or (
                        len(frames) == len(STAGES) and "VOLUME_POPUP_PASS" in serial
                    ):
                        stop.set()
                        return
                except FileNotFoundError:
                    pass

        capture = threading.Thread(target=watch)
        capture.start()

    with tempfile.TemporaryDirectory(prefix="nbt-popup-", dir=output) as temp:
        work = Path(temp)
        binary = work / "volume-popup-emulator"
        subprocess.run([
            args.compiler, "-std=gnu++0x", "-Wall", "-Wextra", "-O2", "-static-libgcc",
            str(ROOT / "src/android_auto/knob/tests/volume_popup_emulator.cpp"),
            "-lsocket", "-o", str(binary),
        ], check=True)
        knob = work / "nbt_knob"
        subprocess.run([
            args.compiler, "-std=gnu++0x", "-D_QNX_SOURCE", "-Wall", "-O1", "-static-libgcc",
            "-I", str(KNOB / "ref"),
            *(str(KNOB / p) for p in ("nbt_knob.cpp", "ref/dsi_client.cpp", "ref/most/client.cpp",
                                      "ref/car/ccs_input.cpp")),
            "-lqnxopen", "-lsocket", "-o", str(knob),
        ], check=True)
        setup = work / "popup-setup.sh"
        setup.write_text(GUEST_SETUP, encoding="ascii")
        data = source.read_bytes()
        entry = next(item for item in find_imagefs(data)["entries"] if item["path"] == "proc/boot/.startupscript")
        start = entry["absolute_offset"]
        startup = work / "startup.bin"
        startup.write_bytes(startup_script(data[start:start + entry["size"]]))
        del data
        image = work / "popup.ifs"
        repack(source, image, {"proc/boot/.startupscript": startup},
               {"boot/volume-popup-emulator": binary, "boot/nbt_knob": knob, "boot/popup-setup.sh": setup},
               add_mode=0o755)
        try:
            result = run(image, seconds=45, transport="virtio", input_port=0, virtio_port=1,
                         input_virtio=True, keyboard_hal=False, instruction_counting=False, stop_event=stop,
                         on_ready=ready, capture_protocol=False, retain_boot_image=False,
                         accelerator=args.accelerator, direct_renderer=True, block_publication=True,
                         dma_transport=True, renderer_path=renderer)
        finally:
            finished.set()
            if capture:
                capture.join()
            if input_link:
                input_link.close()

    folder = Path(result["run_directory"])
    serial_file = folder / "serial_com1.log"
    if not serial_file.is_file():
        raise RuntimeError(f"No QNX serial log ({result['stop_reason']}); "
                           f"see {folder / 'qemu-stderr.log'}: {result.get('qemu_stderr', '').strip()}")
    serial = serial_file.read_text(errors="replace")
    (output / "serial.log").write_text(serial)
    if sent != list(INPUTS):
        raise RuntimeError(f"Guest MOST injection did not complete; sent {sent}; see {output / 'serial.log'}")
    for stage, frame in sorted(frames.items()):
        frame.save(output / f"stage-{stage}.png")
    verify(frames, serial)
    print(f"Verified both MOST controls through guest nbt_knob and an independent popup window: {output}")


if __name__ == "__main__":
    main()
