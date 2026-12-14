# NBT Android Auto

[![CI](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml)

Wired Android Auto for the **original BMW NBT**, using the car's display, audio system and iDrive controller.

<img width="1280" height="480" alt="navigation" src="https://github.com/user-attachments/assets/af738ebd-c241-4c9d-987f-225293efbba4" />

## Why this fork?

Unlike [upstream](https://github.com/JayJay3071/nbt-android-auto), which offers both CarPlay and Android Auto,
this fork focuses on **wired Android Auto** for the original BMW NBT. It does not provide CarPlay or wireless projection.

- **USB and video recovery.** USB retries are limited to the failed attachment; if recovery runs out, iDrive asks
  you to reconnect. The video pipeline can attempt a restart without dropping the USB session.
- **Connection and dropout diagnostics.** iDrive shows wired setup progress, from USB through service discovery.
  [Correlated USB and decoder logs](docs/ANDROID-AUTO.md#interpreting-dropout-diagnostics) help identify where a
  session stopped, and opt-in incident snapshots and history retain evidence across restarts.
- **iDrive controls and display.** A dedicated Multimedia settings page keeps the phone session running in the
  background and lets you choose whether the first connection opens projection automatically. The parking camera
  gets priority over projection, and [6WA cluster guidance](docs/CLUSTER-HUDTERMINAL.md#6wa-support) extends
  turn-by-turn directions beyond the existing 6WB display.
- **Installation and restart checks.** The [Linux/WSL installer](installer/README.md) checks payload hashes before
  connecting and reads files back before renaming them into place. Full head-unit resets go through the
  [vehicle gateway](src/idrive/reboot/README.md), with bounded retries only when the gateway explicitly reports it is
  busy.
- **Development without a car.** Host tests simulate USB and protocol failures, and the
  [emulator guide](docs/EMULATOR-TESTING.md) covers isolated iDrive testing. The
  [experimental open QNX toolchain](toolchain/README.md) can build without the vendor SDK or a VM; these paths do not
  replace vehicle testing.

## Install

You'll need [root SSH access](#enable-ssh), a Linux or WSL laptop with an ENET cable, and an Android phone with a USB
data cable. If upgrading from before the executable rename, uninstall the old package and restart iDrive first.

1. Build the payload in a [QNX 6.5.0 VM](docs/DEVELOPMENT.md), or use a matching payload from [Releases](../../releases)
   if available. Older upstream releases do not contain this fork's build.
2. Follow the [installer guide](installer/README.md) to verify the head unit's SSH host key, install over ENET and
   restart the NBT.
3. Connect your phone over USB, then select **Multimedia → Android Auto → Open Android Auto**.

### Enable SSH

Stock NBT does not accept SSH logins. Unlock it as described in the [installer's SSH notes](installer/README.md#before-installation-enable-ssh-access)
or the [serial-port guide](docs/SSH-ACCESS-SERIAL.md), then [verify the connection](docs/WORKFLOW.md#ssh-shortcut).

## Configuration and diagnostics

See the [configuration switches](CAR-TEST-aa-dev.md#configuration-switches) for audio, video, controls and optional log
history. For a [bug report](../../issues/new?template=bug_report.md), use **Save diagnostic logs** in the installer.
Review the ZIP for private details before sharing it with your car model, build year, NBT software level and phone model.

## Development

Start with the [build guide](docs/DEVELOPMENT.md) and [debug workflow](docs/WORKFLOW.md). See the
[source map](src/README.md) and [contributing guide](CONTRIBUTING.md).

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
