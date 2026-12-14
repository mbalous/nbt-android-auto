# Testing in BMW-NBT-Emulator

Use the separate [BMW-NBT-Emulator](https://github.com/mbalous/BMW-NBT-Emulator) checkout for **isolated QNX smoke
tests**, not vehicle qualification. Its original firmware can exercise executable loading, resource-manager APIs,
HMI rendering and controller input. It does not provide a complete NBT USB/MOST/audio environment or a phone.

## Volume popup visual check

Use the Linux emulator with [native window support](https://github.com/mbalous/BMW-NBT-Emulator/pull/7)
and this project's [open QNX toolchain](../toolchain/README.md), including `libqnxopen`:

```sh
(cd "$EMULATOR" && .venv/bin/python work/bridge-v2/build.py window-profile)
"$EMULATOR/.venv/bin/python" -B scripts/test_volume_popup_emulator.py \
  --emulator "$EMULATOR" --compiler /path/to/i486-pc-nto-qnx6.5.0-g++ \
  --output build/volume-popup-emulator
```

Build the window-enabled profile once and use a new test output directory each run. The test boots a
disposable image, runs the real `nbt_knob`, and sends simulated steering-wheel, dashboard and
audio-master reports over MTP/MOST. The popup draws in its own EGL window above a moving projection
stand-in. The test checks both controls, centered placement, preemption, stale-event suppression,
opt-out, and whether expiry hides the popup without another projection draw. It saves PNGs and a
guest serial log. Use `--accelerator tcg` if KVM is unavailable.

This fixture does not install a production popup renderer or exercise stock VideoApp, Cinemo or WAL.
`libnbtgl.so` is for the emulator only.

The procedure below uses the emulator's existing repacker and diagnostic runner; it does not modify its source or
default images. These are development APIs, so check the sibling checkout's `docs/LINUX.md` and the signatures in
`tools/repack_nbt_ifs.py` and `work/graphics-port/hmi-runner/run_hmi.py` if they change.

## Prerequisites and build selection

Supply your own authorized firmware and shader assets and follow the emulator's Linux setup. QEMU, the native
renderer and usable EGL/GLES must already work. Never commit or upload firmware, private libraries or TLS identities.
Start from the **original** `walthread_keyboard_dma_v2_prio.ifs`, not the integrated native profile: the latter has its
own experimental phone menu entries, which are not evidence that this project's plugin loaded.

From this repository:

```sh
export AA_REPO="$PWD"
export EMULATOR="$(realpath ../BMW-NBT-Emulator)"
mkdir -p build
export TEST="$(mktemp -d "$PWD/build/emulator-smoke.XXXXXX")"
python3 -m venv "$TEST/venv"
export PY="$TEST/venv/bin/python"
"$PY" -m pip install -r "$EMULATOR/requirements.txt"
"$PY" "$EMULATOR/tools/check_runtime.py" --accelerator kvm --output "$TEST/runtime-check.json"
git rev-parse HEAD > "$TEST/commit.txt"
git -C "$EMULATOR" status --short > "$TEST/emulator-status-before.txt"
```

Use Python 3.12+ as required by the emulator. This example explicitly selects KVM; if its probe fails, use the
documented TCG configuration instead and allow more observation time. Do not silently interpret an accelerator
failure as a test of the guest. Keep dependencies in this private environment rather than changing a shared one.

Choose **one** build source:

- Build the current checkout using [the development guide](DEVELOPMENT.md#building-everything), then set `BUILT` to
  that build's absolute directory containing `programs/`, `plugin-resources/` and `build-provenance.json`.
- For an experimental open build with Docker and the toolchain already prepared:

  ```sh
  BUILD_DIR="build/emulator-build-$(date +%Y%m%dT%H%M%S)"
  python3 scripts/build_open.py --output-dir "$BUILD_DIR"
  export BUILT="$PWD/$BUILD_DIR"
  ```

- Alternatively, download the `open-qnx-build-*` artifact from the successful CI run for your exact change. Set
  `RUN` to that run ID and `MERGE` to its reported `headSha`:

  ```sh
  gh run view "$RUN" --repo mbalous/nbt-android-auto --json headSha,conclusion
  gh api "repos/mbalous/nbt-android-auto/git/commits/$MERGE" --jq '[.parents[].sha]'
  gh run download "$RUN" --repo mbalous/nbt-android-auto \
    --pattern 'open-qnx-build-*' --dir "$TEST/download"
  export BUILT="$TEST/download/open-qnx-build-$MERGE"
  ```

  PR/stack CI can build a synthetic merge commit rather than the branch tip. Verify that its ancestry includes
  the intended tip and that the artifact belongs to that run; do not use whichever artifact happens to be newest.

Open-toolchain and stub-linked **consumer** binaries are experimental. The emulator must supply the real framework
providers. Never add generated stub provider libraries to the guest to make a load succeed.

## Prepare a disposable deployment image

The reduced guest has writable `/var` but no vehicle `/fs/ram3` mount. This test maps `/fs/ram3` to writable guest
storage and copies the built files to their normal package locations. It deliberately installs no TLS identity and
disables `boot.sh` autostart. This is a package-layout smoke test, **not an SSH installer test or a complete install**.

Create a guest setup script:

```sh
cat > "$TEST/deploy.sh" <<'SH'
#!/boot/bin/sh
set -e
echo AA_EMULATOR_DEPLOY_BEGIN
/boot/bin/mkdir -p /var/tmp/aa-smoke-ram3
/boot/bin/ln -sP /var/tmp/aa-smoke-ram3 /fs/ram3
/boot/bin/mkdir -p /fs/ram3/nbt-aa-native \
  /var/opt/hmi/data/rw/NbtAndroidAutoRT /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto
for f in /boot/aa-smoke/rt/*; do
  /boot/bin/cp "$f" /var/opt/hmi/data/rw/NbtAndroidAutoRT/
  /boot/bin/cp "$f" /fs/ram3/nbt-aa-native/
done
for f in /boot/aa-smoke/plugin/*; do
  /boot/bin/cp "$f" /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/
done
: > /var/opt/hmi/data/rw/NbtAndroidAutoRT/disabled
echo AA_EMULATOR_DEPLOY_OK
SH
```

The startup script inside an IFS is **binary records, not shell text**. The following adapter inserts the setup
command into its existing shell record, preserving the other records and updating that record's aligned length.
It rejects an unexpected layout instead of blindly patching offsets.

```sh
cat > "$TEST/prepare.py" <<'PY'
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

test, emulator, built = (Path(os.environ[name]) for name in ("TEST", "EMULATOR", "BUILT"))
sys.path.insert(0, str(emulator / "tools"))
from inspect_nbt_ifs import find_imagefs
from repack_nbt_ifs import repack

source = emulator / "work/bridge-v2/ifs/walthread_keyboard_dma_v2_prio.ifs"
data = source.read_bytes()
entry = next(e for e in find_imagefs(data)["entries"] if e["path"] == "proc/boot/.startupscript")
script = data[entry["absolute_offset"]:entry["absolute_offset"] + entry["size"]]
result = bytearray()
offset = changed = 0
while offset + 4 <= len(script):
    size = struct.unpack_from("<H", script, offset)[0]
    if not size:
        result.extend(script[offset:])
        break
    if size < 4 or size % 4 or offset + size > len(script):
        raise ValueError("Unexpected startup record")
    record = script[offset:offset + size]
    marker = b"echo HMI_ORIGINAL_RUN_TEST;"
    if marker in record:
        if record[2] != 0 or record.count(marker) != 1:
            raise ValueError("Unexpected HMI launch record")
        record = bytearray(record.replace(marker, b"/boot/bin/sh /boot/aa-smoke/deploy.sh; " + marker))
        record.extend(b"\0" * (-len(record) % 4))
        struct.pack_into("<H", record, 0, len(record))
        changed += 1
    result.extend(record)
    offset += size
if changed != 1:
    raise ValueError("Expected one HMI launch record")
startup = test / "startupscript.bin"
startup.write_bytes(result)
additions = {"boot/aa-smoke/deploy.sh": test / "deploy.sh"}
for path in (built / "programs").iterdir():
    group = "plugin" if path.name == "libNbtAndroidAuto.so" else "rt"
    additions["boot/aa-smoke/" + group + "/" + path.name] = path
for path in (built / "plugin-resources").iterdir():
    additions["boot/aa-smoke/plugin/" + path.name] = path
manifest = repack(source, test / "smoke.ifs",
                  {"proc/boot/.startupscript": startup}, additions, add_mode=0o755)
manifest["commit"] = (test / "commit.txt").read_text().strip()
manifest["build_provenance"] = json.loads((built / "build-provenance.json").read_text())
manifest["deployed_plugin_sha256"] = hashlib.sha256(
    (built / "programs/libNbtAndroidAuto.so").read_bytes()).hexdigest()
(test / "deployment.json").write_text(json.dumps(manifest, indent=2) + "\n")
print("Prepared", test / "smoke.ifs")
PY
"$PY" -B "$TEST/prepare.py"
```

The repacker verifies checksums, retained startup instructions and embedded file hashes, and refuses to overwrite an
existing image. For another iteration, use a fresh `TEST` directory. Do not replace the emulator's default IFS files.

## Boot and inspect the UI

Create a bounded runner using the original graphics bridge and native controller session:

```sh
cat > "$TEST/run.py" <<'PY'
import json
import os
from pathlib import Path
import socket
import sys
import threading
import types
from PIL import Image

test, emulator = (Path(os.environ[name]) for name in ("TEST", "EMULATOR"))
sys.path.insert(0, str(emulator / "work/graphics-port/hmi-runner"))
sys.path.insert(0, str(emulator / "work/graphics-port/native-controls"))
import run_hmi
from session import NativeInputSession

# Test-local reservations avoid high ports that were unavailable on the test host.
# If occupied, choose other free ports; never stop another user's listener.
class TestSocket(socket.socket):
    ports = iter((23193, 23194, 23195))
    def bind(self, address):
        if address == ("127.0.0.1", 0):
            address = ("127.0.0.1", next(self.ports))
        return super().bind(address)

run_hmi.socket = types.SimpleNamespace(socket=TestSocket, create_connection=socket.create_connection)
stop = threading.Event()
controller = None

def ready(info):
    global controller
    print("Run directory:", info["run_directory"], flush=True)
    (test / "live-run.json").write_text(json.dumps(info, indent=2) + "\n")
    controller = NativeInputSession(info, stop, rotary_version=1,
                                    button_hold_seconds=.020, button_release_gap_seconds=0)
    controller.start()

try:
    result = run_hmi.run(
        test / "smoke.ifs", seconds=120, transport="virtio", input_port=0,
        virtio_port=1, input_virtio=True, keyboard_hal=True,
        instruction_counting=False, stop_event=stop, on_ready=ready,
        capture_protocol=False, retain_boot_image=False, accelerator="kvm",
        direct_renderer=True, block_publication=True, dma_transport=True,
        renderer_path=emulator / "work/bridge-v2/host/nbt-glhost-v2")
    (test / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    frame = Path(result["run_directory"]) / "frame.ppm"
    if frame.exists():
        with Image.open(frame) as image:
            image.save(test / "frame.png")
    print("Stop reason:", result["stop_reason"])
    print("HMI:", result["hmi"])
    if not result["collection_completed"] or result.get("collector_error"):
        raise RuntimeError("Collection failed; inspect result.json and the run logs")
finally:
    stop.set()
    if controller is not None:
        controller.join(timeout=5)
        if controller.thread.is_alive():
            raise RuntimeError("Controller did not stop")
PY
"$PY" -B "$TEST/run.py"
```

While it runs, use a second terminal and the printed run directory. Wait for `controller_configured` in
`controller-events.jsonl` before sending input:

```sh
printf '{"action":"menu"}\n' >> "$RUN_DIR/controller-actions.jsonl"
printf '{"action":"select"}\n' >> "$RUN_DIR/controller-actions.jsonl"
```

Each JSON command needs a terminating newline. Navigate to Multimedia and inspect the **actual frame**, not just
renderer counters. `frame.ppm` is updated atomically; copy or convert it while the page of interest is visible, since
the runner saves only its final frame. To finish early, append `{"action":"stop"}` with a newline. Normal completion
or this stop request lets the runner stop its owned QEMU/renderer processes and remove the private guest RAM file.

## Guest probes and interpreting results

For a separate diagnostic image, append probes to `deploy.sh` **after** deployment, before repacking. Run them before
the HMI launch so no arbitrary guest sleep is needed. Keep autostart disabled and use `/boot/bin` tools: the reduced
image does not contain every shell utility found on a vehicle.

```sh
cd /fs/ram3/nbt-aa-native || exit 1
export LD_LIBRARY_PATH=/boot/lib
probe() {
  label=$1
  shift
  if "$@"; then rc=0; else rc=$?; fi
  echo "$label=$rc"
}
probe ACCESSORY_SELFTEST_RC ./accessory_window
if LD_PRELOAD=/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/libNbtAndroidAuto.so /boot/bin/sleep 0; then
  echo PLUGIN_PRELOAD_RC=0
else
  echo PLUGIN_PRELOAD_RC=$?
fi
probe AA_SELFTEST_RC ./nbt_android_auto --selftest
```

The guards let the setup script retain `set -e` while reporting each diagnostic failure explicitly. Capture each
command's output and status before presenting the combined log. The collector treats **any** `ldd:FATAL:` line as a loader failure, including one from a
probe rather than HMI; use the separate UI run and process-specific evidence to distinguish these cases.

`native_service` is normally persistent, not a one-shot test. If explicitly probing it, capture its logs, record its
exact child PID, inspect whether it stays alive and terminate **only that PID** with SIGTERM before waiting for it.
Do not fabricate stock USB files or install stub providers to turn a missing-environment failure into a pass.
Never use the head-unit shutdown command or connect this procedure to a vehicle.

### Observed baseline: wired branch `24a0deb`

| Check | Result in the supplied reduced firmware |
| --- | --- |
| Package-layout deployment, QNX boot, HMI rendering and controller navigation | Passed |
| `accessory_window` self-test | Passed expiry, SIGTERM, SIGKILL and original-file preservation |
| Plugin dynamic-loader preflight | Passed; this does not invoke its HMI factory or prove registration |
| Android Auto entry under Multimedia | Not observed; working plugin activation was not established |
| `nbt_android_auto --selftest` | Blocked: `libusbdi.so.2` missing, before the self-test could run |
| `native_service` startup | Blocked: stock `aoap-switch`, `devc-serusb-aoap` and `iofs-pfs.so` paths missing |
| Wired phone, MOST/amplifier audio and in-process audio recovery | Not tested |

These are environment-specific observations, not failures to waive or guarantees for a newer emulator. A successful
`dlopen`/preload, an existing menu row, a live HMI or `collection_completed=true` alone is not an Android Auto pass.
Continue to run the [host and sanitizer tests](DEVELOPMENT.md#continuous-integration); this emulator run did not
exercise the mediaout recovery leak against a real A2I backend.

Keep the tested commit, CI merge identity if applicable, build provenance, source/image hashes, deployment manifest,
`result.json`, `serial_com1.log`, `controller-events.jsonl`, renderer logs and screenshots together under ignored
`build/` or emulator `outputs/`. Record blockers as blockers. Compare the source IFS hash and emulator Git status
before/after, preserve pre-existing changes, and verify owned test processes have exited before cleanup. Do not
commit generated images, binaries, logs or credentials.

## Handoff to another agent

This guide is independent of the wired rewrite; the baseline above was measured on [PR #93](https://github.com/mbalous/nbt-android-auto/pull/93),
not on every later `main`. Select and record the actual revision to test rather than assuming that baseline still
applies. No previous agent's session files are required to prepare a new run.

Reproduce the UI smoke test first, then collect separate loader/resource-manager probes. Investigate plugin
discovery/activation separately from dynamic linking: successful preloading did not make the menu entry appear.
Further USB/service testing requires genuine missing firmware components and a supported test environment, not
fabricated paths or provider stubs. Keep physical phone, MOST and amplifier qualification explicitly out of scope
until those facilities are available.
