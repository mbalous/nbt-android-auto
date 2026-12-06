# Android Auto audio

The default USB audio route mixes Android Auto media, navigation and system audio into 48 kHz stereo on A2I
`input_stereo_1`, the car's `f6` main source. The mixer reduces media volume during prompts and acknowledges audio
as it is consumed. On other sources, prompts can use `input_stereo_3` via the interrupting browser connection
`0xb8`; the main source is muted until that connection is removed. `prompts-off` disables this route.

The optional `aa-audio` switch selects the NBT-AAD browser mixer using `input_stereo_3` and `audioconn`.
`bt-audio` selects Bluetooth instead. An output failure or pending browser-route cleanup causes the next session to
fall back to Bluetooth. Cleanup retries because a connection request can succeed even if its reply is lost. Calls
and microphone input still use Bluetooth. See [configuration](../README.md#configuration-and-diagnostics) and
[workflow](WORKFLOW.md#android-auto-sound) for switches and diagnostics.

Both USB routes use `/opt/sys/lib/liba2i_client.so`; the original NBT does not use the NBT Evo libasound backend.
The browser shim is `src/android_auto/core/src/audio/asound_device.cpp`; the default mixer is `aa_media_out.cpp`.
Software media volume is applied to both routes. On `f6` the car may attenuate the sound again; this has not been
vehicle-tested and can be disabled with `aa-volume-off`.

## ConnectionMaster

`audioconn` and `nbt_knob` obtain the ConnectionMaster address and instance from the MOST registry. Build
(`0x053`) and remove (`0x054`) requests use StartResultAck with big-endian `u16 handle, u16 connection ID`;
`0xC03` reports the connection table. `0xb8` is interrupting rather than a main source: iDrive can still report
the original source while the amplifier is muted. `audioconn` accepts only browser connections `0xb8` through
`0xba`; configuring the browser route with `0` leaves it unrouted.

A beep test on an original NBT confirmed `input_stereo_3` was audible with `0xb8` built; other tested inputs
were silent. Wired stereo worked in limited parked testing of the merged implementation, but source switching,
the optional browser route and other cars and phones need further validation. The synthetic
[audio pacing study](AUDIO-PACING-STUDY.md) does not establish head-unit performance.

Upstream experiments also observed that disabling audio on the shared player could affect later stock playback,
and that blocking the Android Auto session thread on FIFO writes caused stalls. USB snap-in trials were not
incorporated into this fork; see the upstream
[audio handoff](https://github.com/JayJay3071/nbt-android-auto/blob/6c06f9e/docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md)
and [trial archive](https://github.com/JayJay3071/nbt-android-auto/tree/6c06f9e/experiments/ipod-usb-trials).
