# Android Auto transport and diagnostics

The supervisor switches the phone to Android Open Accessory mode, then `nbt_android_auto` runs version negotiation,
verified TLS, service discovery and the Android Auto session over USB. AOA connectivity alone does not establish an
Android Auto session. USB debugging is not required. AOA USB audio is distinct from Android Auto audio.

The session uses the pinned NBT-AAD protocol core with the Mbed TLS backend and checked patches described in the
[source map](../src/README.md). Certificate chain and usage checks remain enabled; the optional
`tls-allow-date-errors` switch relaxes only date checks. See [development](DEVELOPMENT.md) for builds and offline
protocol tests. Simulated-phone tests do not establish vehicle or phone compatibility.

If iDrive shows "Set the date and time in iDrive," correct the head unit's clock. This message identifies a
not-yet-valid certificate rejection with a clock set before 2020; it does not bypass certificate verification.

## Interpreting dropout diagnostics

The iDrive entry page shows USB, version negotiation, TLS and service discovery as wired setup progresses.
"Connected; video unconfirmed" means the authenticated service-discovery response reached the phone's USB
transport. The stock Cinemo path does not expose a verified first-presented-picture signal; decoder startup,
frame delivery and heartbeats do not prove the display showed a picture.

Normal `knob.log` lines carry monotonic seconds and milliseconds, from the same clock as `uptime_ms`.
With build provenance available, supervisor-launched session and helper logs start with `NBT_SUPERVISOR_BUILD`
and the supervisor's build ID. Reused helpers can come from a different build; this header does not identify
the individual helper binaries.

Correlate `AA_USB_CAPTURE_TARGET session=...` in the capture log with
`AA_VIDEO_RECOVERY session=... generation=...` and the matching `fifo-http-<session>.<generation>.log`.
Within one session log, `attempt=...` distinguishes USB capture attempts from one another.
Compare the earliest monotonic `uptime_ms` events before interpreting the later `AA_VIDEO_CAPTURE_STOP`,
`AA_USB_CANCEL`, or supervisor reset as the cause. `AA_USB_*_CANCELLED` describes intentional shutdown;
`AA_USB_*_FAILED` reports the transfer phase, completion result and raw status. `actual_valid=0` means
the reported byte count is not trusted. `DEV_NOANSWER` does not prove a physical unplug, and partial or
indeterminate USB transfers are not replayed. `ENODEV` from capture or reset means the current USB attachment
is unusable. Recovery waits for fresh enumeration rather than retrying the stale handle; a read timeout alone
does not establish that the attachment is gone.

The video chain can make one video-only restart per incident while keeping USB capture alive. `paused`, `opened`,
and `running` record progress; `running` follows delivery of codec configuration and an IDR frame. A failed
restart falls back to session teardown. Logs can show where the pipeline stopped, but host tests and these
diagnostics cannot establish the cause of an EHCI or phone-side USB failure.

For read-only inspection, `scripts/Inspect-NbtUsb.sh` reports cached enumeration without opening phone endpoints;
`scripts/Inspect-NbtAndroidAuto.sh` inventories device names, process arguments and candidate libraries. Logs can
contain private information. Avoid `pidin fds` on the head unit: past global and targeted queries hung. Do not stop
stock services to release a diagnostic. See the [SSH and safety guide](WORKFLOW.md#ssh-shortcut) before connecting.
