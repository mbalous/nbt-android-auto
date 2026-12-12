# Stock video path without a USB stick

## Why

The WAL sprite path (uploading the picture as a texture) is not viable for continuous operation. Evidence:
- Three runs on 7 November:
  - Run 1: about 60 s, then the session ended.
  - Run 2: 800x300 at ~9 fps, reboot after ~30 s.
  - Run 3: 640x240 at ≤6 fps, reboot after ~40 s.
- Runs 2 and 3 both ended with `NVRM: PUSHER RESERVED CMD ERROR / Fifo: Parse Error` in the NVIDIA driver, immediately
  after `create sprite 31281`. All GPU processes then received SIGSTOP, followed by the watchdog and reboot.
  Evidence: `build/aa-entry-20261106/dump-run2/`, `dump-run3/`.
- In run 3, the driver did not appear in the CPU measurements. Load is therefore not the cause: repeatedly replacing a
  large texture triggers the error sooner or later.
- Raw image pipes also use ~28% CPU (`pipe`), and the software decoder (io-nme) ~24%.

The earlier PNG image pipeline was limited to about 3 fps. A later USB-file overlay used the stock player but
occupied the car's only USB port, leaving no port for the phone. Both were superseded by the current stock video
window path. Standalone EGL initialization also crashed the head unit; do not repeat it blindly.

## How the HMI starts video (MOST capture, 7 November, phone MTP video)

Capture: `build/video-trace-20261107/trace.log`, recorded with `nbt_knob --trace` (listen only).
Times match the system log (`slog-video.txt`: nvideocapture start 00:13:01 = t≈781, stop 00:13:33 = t≈813).

Participants:

| Address | Role |
|---|---|
| 2021 | HMI |
| 2008 | `VideoApp` with FBlock **D7** (VideoConnectionMaster) |
| 2007 | `VideoApp` with FBlock **D8** (VideoSink CID) |
| 2006 | FBlock 07/11, notified by VideoApp |

Start (observed twice identically, t=738 and t=781):
```
2021->2008 D7/01 fkt=060 op=6 (StartResult)  03 aa 16 01     BuildVideoConnection(handle 0x03aa, source 0x16, sink 0x01)
2008->2006 07/11 fkt=D62 op=0  06 00 00 00 00 00 00 nn        (internal to VideoApp)
2008->all D7/01 fkt=062 op=C  00 00 16 00 00 00 00           Connection table: sink CID <- source 0x16
2008->2021 D7/01 fkt=060 op=D (ResultAck)  03 aa 16 01
2021->2007 D8/01 fkt=C05 op=0 (Set)  16 00                    CurrentVideoSource = 0x16
2021->2007 D8/01 fkt=C03 op=0 (Set)  00 00 00 00 07 80 04 38  VideoViewport (source area) 0,0,1920,1080 -> DisplayManager Src-size
2021->2007 D8/01 fkt=C01 op=6 (StartResult)  03 aa           StartVideo -> dev-nvideocapture starts (800x480, 60 Hz)
2007->2021 D8/01 fkt=301..304 op=C                            Brightness/contrast/color/tint
2007->2021 D8/01 fkt=C01 op=D  03 aa                          ResultAck
2021->2007 D8/01 fkt=C04 op=0 (Set)  01 0e 00 8c 01 40 00 b4  ScreenViewPort 270,140,320,180 (preview)
2021->2007 D8/01 fkt=C04 op=0 (Set)  00 d5 00 00 03 55 01 e0  ScreenViewPort 213,0,853,480 (full screen 16:9)
```
Stop (t=762 and t=813):
```
2021->2007 D8/01 fkt=C02 op=6  35 1d          StopVideo
2021->2008 D7/01 fkt=061 op=6  35 1d 16 01    RemoveVideoConnection(source 0x16, sink 0x01)
2021->2007 D8/01 fkt=C05 op=0  00 00          CurrentVideoSource = none
```
Source 0x16 is the multimedia player (Cinemo output 1, windows `CinemoVideo1_TaskA/B`). VideoApp then sets
Src-pos/Src-size/Visibility on DisplayManager, starts NVIDIA capture and configures the WAL video layer
(`CPVideoSinkWALController`, `WalHmiInterface::setViewport`).

## Current integration

`fifo_http` serves the phone's H.264 stream to `decode_runner`, which starts `NmeCmdLine` with `NmeDeviceScreen`
and the stock output-1 window classes. `nbt_hwvideo` manages the VideoApp connection and viewport. This avoids
the raw image pipe and sprite uploads. The decoder uses software decoding by default; the `hwdecode` opt-in
increased latency in earlier vehicle testing.

### Parking-camera handoff

Reverse gear or active PDC bypasses the normal 400 ms hide delay. While either
is active, Android Auto does not claim the shared video sink. When they clear,
it waits for VideoApp to report a free or projection source, and for the
Android Auto page to be in front. Empty or partially written CDS samples do
not cancel a previously observed parking state.

For parked testing, engage reverse twice, shift out of reverse while the
parking view stays on, and open and close manual PDC. Verify that the camera
and stock parking view stay visible and that projection returns only after
they release control. Compare `CDS driving.gear` / `CDS sensors.PDCStatus` in
the plugin log, the parking/source/show transitions in the hardware video log,
and VideoApp's stream transitions in the system log. A focus return from iDrive
is not itself evidence that projection reclaimed the sink.

The merged build has had limited parked testing only. Incorrect VideoApp messages can disrupt the video chain;
host or VM tests do not establish vehicle safety. See the [test checklist](../CAR-TEST-aa-dev.md).
