### Before any car test

- If wired projection connects and immediately drops, try a short, known-good USB data cable directly connected to
  the head unit's USB port before changing software. Keep the phone, port, and settings fixed to isolate the cable.
- Confirm the head unit is the original NBT and check free space, existing
  installations and relevant process names read-only before installing.
- Verify the SSH host key and use the installer's `--known-hosts` option. Preserve any existing package and settings
  and have a recovery path ready. Uninstall is best-effort and requires working SSH; it is not guaranteed recovery.
- A partial installer failure is not automatically rolled back. Stop and inspect the actual state before any retry or
  reboot. Avoid stopping or restarting stock HMI or audio processes.
- Make initial checks while stationary. Stop on hangs, repeated restarts or abnormal audio, and keep diagnostic logs
  private; they may contain phone and vehicle details.

## Logs: pull after driving
With the explicit `incident-logging` flag, the car keeps `events.log` and `incidents/` (a snapshot with
the QNX system log each time something goes wrong: program crash, session end, no picture, freeze, replug, iDrive
restart, service recovered, user restart; newest 40). It also keeps up to 15 compact session-end summaries in
`session-summaries/`, including available USB stop and failure details. These records are best-effort: abrupt power
loss, forced termination, missing logs or storage failures can leave them incomplete. Their capture fields preserve
the reported validity of USB status and byte counts; they do not establish a root cause. The separate
`extended-log-history` flag keeps up to 15 boot histories and approximately 20 MB. Baseline `logs/`, `logs.prev/`
and restart snapshots remain enabled as before, with baseline logs rotated on head-unit boot rather than service restart.
`usb-events.txt` captures recent USB controller messages around session transitions the log watcher sees. It can
include unrelated bus events and miss very short sessions. Logs may contain phone and vehicle details.

After a drive, ENET cable in, ignition on:
```bash
python3 scripts/nbt_pull_logs.py
```
It asks for the NBT root password once, saves everything to `.local/car-logs/<time>/` and prints `summary.md`
(sessions and end reasons, incidents by kind, crashes / freezes, and suspected reboots while Android Auto ran).
The summary separates the reported running session's capture, QNX system warnings, and other pulled logs, including
leftover session files. Event-based counts are unavailable when their event logs are missing or unreadable; sampled
states are not exact session counts. Compare clocks before correlating sources. A system warning alone does not
establish an Android Auto fault. Read-only on the car.

## Microphone, calls and voice

Experimental wired car-microphone integration is deferred. Keep the phone paired for existing Bluetooth calling and
microphone behavior.

A long press of the steering-wheel voice button sends the Assistant key during a running Android Auto session, even
when its page is hidden. iDrive also receives the button, so some Bluetooth setups may start voice twice. This default
has not yet been validated on a car.

## Radio-panel track buttons

The radio panel's Previous and Next buttons control the phone when Android Auto is running on its selected audio
source, even if playback is paused. They stay with iDrive on other sources and during calls reported by Android Auto.
A custom `mfl.map` in `/var/opt/hmi/data/rw/NbtAndroidAutoRT/` replaces the built-in mapping. The old `radio-keys`
switch is no longer needed.

Parked vehicle checks: try both buttons with music playing and paused, confirm a held button skips only once, then
switch to a native iDrive source and check its controls. With Android Auto selected, confirm skips are suppressed
while a reported call is ringing or active and work again after it ends. This port has not been verified on a car.

## Configuration switches

Switches are files in `/var/opt/hmi/data/rw/NbtAndroidAutoRT/`. Restart the Android Auto service after changing them
unless noted otherwise.

| File | Effect |
|---|---|
| `aa-audio` | Use the browser USB audio route instead of `f6`. |
| `bt-audio` | Use Bluetooth audio instead of USB. |
| `aa-volume-off` | Disable software media-volume adjustment (for example, if volume is attenuated twice). |
| `prompts-off` | Disable prompts over other car audio sources. |
| `no-hud-track` | Hide the track line in the cluster. |
| `wheel-off` | Keep the steering roller with iDrive only. |
| `video.fps` | Set the video ACK rate limit (0–60; default 20, 0 disables the limit). |
| `video.gate.off` | Disable decoder-paced video ACKs; the rate limit still applies. |
| `video.trailing-aud` | Experimental: send an early H.264 frame separator on the stock video path. Tested only with the host parser; no confirmed head-unit latency improvement. |
| `video.drop-idr` | Experimental: request a fresh keyframe after a video queue drop by briefly cycling phone video focus. Off by default; not yet car-tested. |
| `tls-allow-date-errors` | Allow expired or not-yet-valid phone certificates; all other TLS checks remain. |
| `incident-logging` | Enable bounded incident snapshots, event logs and compact session summaries. |
| `extended-log-history` | Keep bounded service-run records in `history/` and boot-log history starting at the next head-unit boot. |
| `usb-rx-16k` | Request 16 KiB USB bulk IN reads instead of 64 KiB for diagnostics. |

Keep a known-working installer payload for rollback before any future vehicle test.
