# Upstream Android Auto audio trials

These are historical observations from JayJay3071's Android Auto work, not capabilities of this fork.
The fork's `f6`, browser and Bluetooth audio routes are unchanged. Trial drivers and scripts are not part of this
fork's build or installer. Do not deploy the USB snap-in experiments to a head unit.

| Trial | Reported finding |
|---|---|
| Stock media audio and A2I | Starting the shared player with audio disabled could interfere with later stock media playback. The fork already avoids that option. In upstream's standalone audio/player trial, waiting for FIFO writes on the Android Auto session thread caused stalls; using a separate writer kept audio backpressure off that thread. |
| USB snap-in | Upstream demonstrated live audio through the stock media player in a test setup. The trials combined USB driver and media-device experiments; they did not become the released audio path. |
| Bluetooth media entry | Upstream later exposed USB audio and metadata through a separate media entry. The stock player interpreted the original stream as 44.1 kHz, so sending 48 kHz packets caused drift. On the final trial path, Bluetooth audio passed through when USB projection was inactive. None of that runtime is imported here. |

Primary sources: [audio and stability handoff](https://github.com/JayJay3071/nbt-android-auto/blob/6c06f9e/docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md),
[media-entry handoff](https://github.com/JayJay3071/nbt-android-auto/blob/6c06f9e/docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md),
and [USB snap-in trial archive](https://github.com/JayJay3071/nbt-android-auto/tree/6c06f9e/experiments/ipod-usb-trials).
The trial sources stay in the original repository under its [file-specific notices](https://github.com/JayJay3071/nbt-android-auto/blob/6c06f9e/NOTICE.md);
the upstream binary-release permission does not transfer to this fork.
