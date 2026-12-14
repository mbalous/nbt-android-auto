# NBT Android Auto

[![CI](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml)

**Wired Android Auto for the original BMW NBT.** Plug in your phone and use the car's display, audio and iDrive controller.

[What's different](#why-this-fork) | [Install](#install) | [Troubleshooting](#configuration-and-diagnostics) | [Development](#development)

<img width="1280" height="480" alt="Android Auto navigation on the BMW NBT display" src="https://github.com/user-attachments/assets/af738ebd-c241-4c9d-987f-225293efbba4" />

## Why this fork?

Unlike [upstream](https://github.com/JayJay3071/nbt-android-auto), this fork is **wired Android Auto only**:
no CarPlay or wireless projection.

| Feature | What it does |
| --- | --- |
| **Dropout recovery** | Video can restart without disconnecting the phone. If USB retries fail, iDrive asks you to reconnect. |
| **Phone connection** | Verifies the secure connection, rejects invalid messages, and won't guess which phone to use. |
| **iDrive integration** | Android Auto stays connected while you open settings. The parking camera takes priority, and turn directions work on [6WA](docs/CLUSTER-HUDTERMINAL.md#6wa-support) and 6WB clusters. |
| **Troubleshooting** | iDrive shows connection progress. [Logs](docs/ANDROID-AUTO.md#interpreting-dropout-diagnostics) help separate USB and video failures, and [read-only tools](src/README.md#tests-and-diagnostics-vm) check running processes and their connections without queries known to hang the NBT. |
| **Install and restart** | The [installer](installer/README.md) verifies files. iDrive asks for confirmation before restarting the head unit through the [vehicle gateway](src/idrive/reboot/README.md). |
| **Boot-loop safeguards** | The plugin won't repeat an unfinished startup. A service restart waits for the old process to stop. These [safeguards](installer/README.md#recovery-boundaries) can't prevent every boot loop or undo an interrupted install. |

## Install

**Before you start:** Get [root SSH access](#enable-ssh), a Linux or WSL laptop with an ENET cable, and an Android
phone with a USB data cable.

> [!IMPORTANT]
> If upgrading from before the executable rename, uninstall the old package and restart iDrive first.

1. **Get the build.** Build in a [QNX 6.5.0 VM](docs/DEVELOPMENT.md) or download a matching payload from
   [Releases](../../releases), if available. Older upstream releases do not contain this fork's build.
2. **Install over ENET.** Follow the [installer guide](installer/README.md) to verify the SSH host key, install
   the package, and restart the NBT.
3. **Open Android Auto.** Plug in your phone and select **Multimedia → Android Auto → Open Android Auto**.

### Enable SSH

Stock NBT does not accept SSH logins. Unlock it as described in the [installer's SSH notes](installer/README.md#before-installation-enable-ssh-access)
or the [serial-port guide](docs/SSH-ACCESS-SERIAL.md), then [verify the connection](docs/WORKFLOW.md#ssh-shortcut).

## Configuration and diagnostics

- **Change settings:** See the [configuration switches](CAR-TEST-aa-dev.md#configuration-switches) for audio, video,
  controls, and log history.
- **Report a problem:** Use **Save diagnostic logs** in the installer. Review the ZIP for private details before
  attaching it to a [bug report](../../issues/new?template=bug_report.md). Include the car model, build year, NBT
  software level, and phone model.

## Development

Start with the [build guide](docs/DEVELOPMENT.md) and [debug workflow](docs/WORKFLOW.md). See the
[source map](src/README.md) and [contributing guide](CONTRIBUTING.md).

**Without a car:** Use host tests, the [emulator](docs/EMULATOR-TESTING.md), or the
[experimental open QNX toolchain](toolchain/README.md). These don't replace in-car testing.

## Credits and license

This fork brings together the original [JayJay3071/nbt-android-auto](https://github.com/JayJay3071/nbt-android-auto)
and the [valinet](https://github.com/valinet/nbt-android-auto) and
[adityadroid](https://github.com/adityadroid/nbt-android-auto) forks.

Licensed under [PolyForm Noncommercial 1.0.0](LICENSE): noncommercial use only. Third-party notices are in
[NOTICE.md](NOTICE.md).

## Disclaimer

This unofficial project is not affiliated with BMW AG, Google LLC or Harman. BMW, iDrive and Android Auto are
trademarks of their respective owners. You modify your head unit at your own risk, without warranty; the authors are
not liable for damage or warranty claims. Experiments have crashed the head unit. Parked testing does not establish
safety. Follow local traffic laws and avoid distractions while driving.
