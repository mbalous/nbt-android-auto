# NBT Android Auto Installer

Installs Android Auto on an original BMW NBT (QNX), adding an **Android Auto** entry under **Multimedia**. The installer
needs SSH access to the NBT: its IP address and root password. The password is not stored.

**Sleep regression:** users have reported battery drain with the package installed and normal sleep after uninstalling.
The current idle-activity changes have not been verified to restore sleep; an activated service still polls USB and
holds the stock-USB lease. See the [vehicle test checklist](../CAR-TEST-aa-dev.md).

## Before installation: enable SSH access

The stock NBT does not accept SSH logins, so SSH must first be unlocked.

- **How the developer did it:** with **FeatureInstaller**. This can take **several attempts**, and the last step may
  report **errors even when SSH was enabled**. Check the connection afterwards using the
  [head unit SSH guide](../docs/WORKFLOW.md#ssh-shortcut).

Enabling SSH changes the device configuration. As with everything here, you do it at your own risk.

## Usage (Linux and WSL)

**Vehicle installation is disabled.** The installer rejects installation before connecting because the current
in-place update has no established safe plugin activation or interrupted-update recovery protocol. Experimental
framework/stub options and `--force` do not override this. Log collection, uninstall and diagnostic reset remain
available; uninstall is best-effort and requires SSH. Existing installations are not automatically disabled.

If upgrading from a version before the executable rename, uninstall the previous package first and restart iDrive.
The installer does not migrate old files automatically.

1. Connect the Linux or WSL laptop to the car with an ENET cable and switch on the ignition. See the
   [head unit SSH guide](../docs/WORKFLOW.md#ssh-shortcut) for the address and WSL networking. Use `--cli` if no
   X11/WSLg display is available.
2. Install the Python dependency (once):
   ```sh
   pip3 install "paramiko>=3.4,<4"   # paramiko 4+ no longer supports the NBT's old ssh-rsa
   ```
3. Start the installer (the `payload/` folder must be next to `nbt_aa_installer.py`):
   ```sh
   python3 installer/nbt_aa_installer.py                  # GUI (requires tkinter + X11/Wayland/WSLg)
   python3 installer/nbt_aa_installer.py --cli install    # terminal (works headless on Linux/WSL)
   ```
4. Enter the IP address and password, then install. For the full head-unit restart, enter the ZGW IPv4 address
   or use **Search** over link-local ENET. With the field blank, the installer keeps an existing valid address
   or looks for a gateway. CLI: `--gateway IP`.
5. To load the new menu entry, use **Restart NBT** and confirm the reset when safe, or use `--cli restart`.
   This restarts the head unit through the ZGW and interrupts radio and navigation. The install flag `--restart`
   still restarts the Android Auto service only.
6. Connect the phone over USB and select **Multimedia → Android Auto**.

## Android Auto features on the NBT

- **Picture mode** on the Android Auto page:
  - **Widescreen** (default) uses the full width.
  - **16:9** is sharper and leaves the iDrive split screen visible on the right.

  Changes take effect the next time the phone connects.
- **Control** with the iDrive controller (turn, press, tilt, BACK).
- **Instrument-cluster navigation** (6WB) while Google Maps guides a route:
  - Arrow, distance bar and street name.
  - Motorway and road shields.
  - Lanes.

  BMW navigation takes priority when it is guiding a route.
- **Restart Android Auto** on the Android Auto page restarts only the Android Auto service, not the NBT. It first saves
  a diagnostic snapshot, which **Save diagnostic logs** includes.

In **Widescreen** mode, switch off the iDrive split screen (OPTION → split screen off). Otherwise, tilting right twice
quickly opens the side panel.

**Uninstall** removes exactly the two installed folders. **Save diagnostic logs** downloads the logs as a ZIP,
including `versions.txt` with the NBT and HMI versions and head-unit clock.

## Files written to the NBT

| Location | Content |
|---|---|
| `/var/opt/hmi/data/rw/NbtAndroidAutoRT/` | Service, cluster navigation, certificates, `boot.sh`, `restart.sh`, `vid.dpi`, `logs/`, `snapshots/` |
| `/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/` | iDrive plugin (menu entry) |

The installer checks the complete expected payload and its sizes and hashes before connecting. The legacy test-root
installer writes each file as `.tmp`, reads it back and compares it before renaming. This is not a package transaction
and does not prove durability. No vehicle installation is allowed until safe activation is established.

## Verified SSH host-key checking

For verified SSH host-key checking, pass an OpenSSH `known_hosts` file containing the independently verified NBT key:

```sh
python3 installer/nbt_aa_installer.py --cli install --host 169.254.199.99 --known-hosts /path/to/known_hosts
```

Unknown or changed keys are rejected before authentication. Verify the fingerprint through a trusted channel first;
`ssh-keyscan` alone does not establish identity. The same option works for the GUI and other CLI actions. Without it,
the installer accepts an unknown host key and logs its fingerprint after connecting.

## Safer car testing

The merged build has had limited parked testing; see the [test checklist](../CAR-TEST-aa-dev.md). Park safely,
use stable vehicle power and confirm that the head unit is an original NBT before installation.
Read-only inspection should establish the existing installation state, free space
and whether another Android Auto solution or similarly named service is present. Keep the existing installation and
settings backed up, and prepare a known-working recovery path where possible.

The installer's preflight creates its target folders and a temporary write-test file. Each payload file is verified
before rename, but an interrupted installation can leave a mixture of files. If the result is uncertain, stop and
inspect before retrying or restarting. Uninstall deletes the two folders above and stops `native_service` and
`nbt_cluster` by name; check that those processes belong to this package first. It cannot guarantee recovery if SSH or
the head unit is no longer available. Logs may contain vehicle and phone details; keep them private.

### Recovery boundaries

The plugin manifest specifies automatic HMI loading. The runtime `disabled` file stops `boot.sh`; it does not prevent
the HMI from loading or calling the plugin. A service fault may leave SSH available for diagnostics or uninstall, but
neither is guaranteed. A plugin loader or factory crash can recur before our runtime starts, and a full head-unit
bootloop can make SSH unavailable. No independent pre-HMI quarantine or automatic rollback is currently implemented.
If SSH is unavailable, software recovery cannot be guaranteed; do not repeatedly restart or attempt unverified
recovery procedures.

The plugin loads inside iDrive, and neither a host test nor the isolated plugin linkage check exercises the factory or
the stock loader lifecycle. The QNX filesystem's power-loss durability and stock loader's behavior during manifest
updates are also not established by this repository. These gaps must be resolved before allowing vehicle installation.

## For developers

- Build vehicle binaries in the QNX 6.5.0 VM (`python3 scripts/build_all.py`), then assemble the payload from that
  specific build directory:
  `python3 installer/make_payload.py <version> --built build/qnx-build-<time>-<id>`
  collects the build files in `installer/payload/`. `manifest.json` contains the SHA-256 for each file. The folder is
  not checked in. The packager needs build provenance, so rebuild older build directories first.
- `python3 scripts/build_all.py --hmi-stubs` builds the HMI plugin without car libraries using the SDP VM.
  This path is not yet vehicle-qualified. The installer records its link mode and requires
  `--allow-qnx-hmi-stubs` for CLI installation or explicit GUI confirmation. This opt-in is not proof of safety
  or a tamper-resistant approval. The real BMW libraries must still be present on the head unit.
- New static HMI framework imports outside the independent existing-usage baseline require
  `--allow-experimental-framework-api` separately on `make_payload.py` and the CLI installer, or explicit GUI
  confirmation at installation. The existing SDP stub opt-in is still required independently. Required provenance
  binds review results to plugin bytes; missing or old metadata is rejected. This gate does not cover changed
  behavior through existing APIs, dynamic `dlsym` usage, or non-HMI executables. See the
  [binary-free API workflow](../toolchain/framework-api/README.md).
- The installer is distributed and run directly with Python 3 on Linux and WSL (no packaged OS binaries).
- For testing in a QNX VM, the hidden `--key <ssh-key>` and `--root <test-directory>` options install under a test
  directory instead of the system paths.
