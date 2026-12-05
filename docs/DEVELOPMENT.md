# Development guide

Build the installed programs with `python3 scripts/build_all.py` in a QNX 6.5.0 VM. For source-to-program mapping,
see [src/README.md](../src/README.md); for routine installation and diagnostics, see [WORKFLOW.md](WORKFLOW.md).

## What you need

- **QNX SDP 6.5.0 (x86)** in a VM for supported vehicle deployment binaries.
- Linux or WSL with Python 3.10+, Git, OpenSSH and network access to the VM and the NBT ENET interface. Docker is
  optional for the experimental open toolchain. The installer GUI also needs `tkinter` and a display; `--cli` is headless.
- For the default HMI plugin build, two proprietary libraries from your own NBT; never commit or publish them.

Keep private inputs in `.local/` and build output in `build/`; both are ignored by Git.

## Setting up QNX 6.5.0

**Experimental open toolchain (CI / prototyping only):** [toolchain/README.md](../toolchain/README.md) builds most
programs with an open GCC 4.4.2 toolchain in Docker (no SDP, no VM), including `accessory_window` and the HMI plugin
(linked against stub HMI libraries by default). `./flash-aa-open.sh --build-only` runs this
experimental build; its `--install` / `--install-only` options are an explicit, unsupported experimental override. Use
the QNX 6.5.0 VM below for supported vehicle deployment binaries.

### Deployed-code static analysis

The optional **Static analysis (NBT)** check runs clang-tidy and Cppcheck against the open 32-bit QNX build
inputs (including the patched NBT-AAD tree and configured Mbed TLS). ShellCheck uses the installer file list
to find the shell scripts that run on the car. Findings, analyzer failures, and coverage gaps make the optional
job red without changing the required build or merge checks. See the job's `nbt-static-analysis` artifact for
the tool logs and `coverage.json`.

To reproduce with the open toolchain set up, the pinned NBT-AAD checkout, and `clang-tidy-18`, `cppcheck` and
`shellcheck` available, create the toolchain with `NBT_RUNTIME_CAPTURE=1 toolchain/setup.sh` in a fresh build
directory. The analysis job caches this instrumented build separately so the linked runtime's preprocessed
C/C++ inputs are available on cache hits, too.

```sh
python3 scripts/build_open.py --record-compiles --output-dir build/open-analysis
python3 scripts/nbt_static_analysis.py prepare
python3 scripts/nbt_static_analysis.py clang-tidy
python3 scripts/nbt_static_analysis.py cppcheck
python3 scripts/nbt_static_analysis.py shellcheck
python3 scripts/nbt_static_analysis.py coverage
```

The coverage report identifies linked runtime members without captured compile settings. It also labels
the SDP-specific application branches analyzed with open declarations rather than the proprietary headers;
that analysis does not validate the SDP ABI or proprietary binaries and is not a substitute for on-device
validation.

### Developing against captured NBT framework APIs

The committed [framework API catalog](../toolchain/framework-api/README.md) supports discovery and link-time development
without a head unit or private framework binaries:

```sh
python3 scripts/framework_api.py query 'PluginApp::start()' \
  --provider libAppFramework.A.so
python3 scripts/framework_api.py stubs --output build/api-stubs \
  --provider libsys_dsi_colibry.so.3
python3 scripts/framework_api.py check
```

Use `toolchain/framework-api/include/` for reviewed declarations. The catalog contains many symbol-only APIs; an
export name alone is not a signature or lifecycle contract. Generated provider libraries are build-time stubs with
no BMW behavior; generated function bodies trap rather than simulate success. Never include these libraries in a
vehicle package. Follow the catalog's focused-fake workflow and evidence requirements. New static HMI imports outside
the independent existing-usage baseline require `--allow-experimental-framework-api` for packaging and installation;
updating the exact import contract does not approve them. Non-HMI and `dlsym` changes still need review and separate
target/runtime validation.

1. Download **QNX 6.5.0** from QNX.
2. Install it in a VM. This video shows everything you need, step by step:
   [QNX 6.5.0 setup on YouTube](https://www.youtube.com/watch?v=3yjVaIwzPsc&t=182s).
3. If needed, adjust the VM BIOS date while it is off; for example, one year back in VirtualBox:
   `VBoxManage modifyvm "QNX" --biossystemtimeoffset -31536000000`.

## QNX VM

Use an unprivileged build user (historically `nbtbuild`) with a nonempty password and SSH enabled. The VM uses a
host-only network; historical addresses are VM `192.168.56.10` and host `192.168.56.1`. Check the actual addresses
(`ifconfig en0` on the VM console), especially with DHCP. The build VM is not the car.

For the historical static setup only, run the following as root on the **VM console** after startup:

```sh
slay dhcp.client; ifconfig en0 192.168.56.10; /usr/sbin/sshd
```

Do not run it blindly on another network: stopping DHCP and changing the address disrupts connections. Start `sshd`
and verify SSH authentication for the build user if the VM uses a different configuration.

### Trust and connection

Verify the VM's host-key fingerprint independently on its console:

```sh
ssh-keygen -lf /etc/ssh/ssh_host_rsa_key.pub
```

Then configure trust and key authentication from Linux/WSL:

```sh
python3 scripts/qnx_vm_setup.py init-trust --verified-fingerprint 'MD5:<console-fingerprint>'
python3 scripts/qnx_vm_setup.py setup
python3 scripts/qnx_vm_setup.py probe
python3 scripts/qnx_vm_setup.py smoke-build
```

Use the fingerprint from the console, not one obtained solely by scanning the network; `init-trust` accepts
`MD5:...` or `SHA256:...` and refuses to overwrite an existing known-hosts file. `setup` creates a dedicated key,
writes `.local/ssh_config` without overwriting an existing file, and installs the public key for the VM user with an
interactive password. `probe` checks VM identity and `qcc`; `smoke-build` verifies an ELF32 x86 artifact.

The helper defaults to VM `192.168.56.10` and restricts the key to host `192.168.56.1`; set `--vm-host` and, for
`setup`, `--allow-from` if needed. Older VM protocol tests still require `192.168.56.10`. For manual configuration,
copy [config/ssh_config.example](../config/ssh_config.example) to `.local/ssh_config` and set the actual address,
user and key. Builds use this config and `.local/known_hosts` in batch mode. Preserve existing host keys, investigate
conflicts and never disable host-key checking or commit keys, passwords or known-hosts files. If known-hosts already
exists, compare the candidate key's fingerprint with the console, then append only the verified key. If the SSH config
already exists, review it and use `python3 scripts/qnx_vm_setup.py bootstrap` to install the public key.

QNX OpenSSH 5.2 may require `HostKeyAlgorithms +ssh-rsa`, `PubkeyAcceptedAlgorithms +ssh-rsa` or `MACs +hmac-sha1`;
limit exceptions to the VM and enable only what is needed. If the host's OpenSSL blocks SHA-1, use
`OPENSSL_ENABLE_SHA1_SIGNATURES=1` **only for the affected command**, not globally; see
[WORKFLOW.md](WORKFLOW.md#apply-a-patch-build-install). Prefer upgrading the VM SSH server.

For manual builds inside the VM, set:

```sh
export QNX_HOST=/usr/qnx650/host/qnx6/x86
export QNX_TARGET=/usr/qnx650/target/qnx6
export PATH=$QNX_HOST/usr/bin:$PATH
```

## Building everything

1. Clone the pinned NBT-AAD protocol core and leave the checkout unmodified; the build patches a copy:

   ```sh
   git clone https://github.com/Sq00ky/Supra-iDrive6-Android-Auto .local/reference-nbt-aad
   git -C .local/reference-nbt-aad checkout cd1d9f87e330f90109068d8ccc3f7fd61f945d89
   ```

   When updating the pin, update `NBT_AAD_REVISION` in `scripts/build_all.py`, `flash-aa-open.sh`, CI and docs;
   review `scripts/aa_session_overlay.py` and `patches/*.patch` against the new revision.
2. Follow the [head unit SSH guide](WORKFLOW.md#ssh-shortcut), then copy `libAppFramework.A.so` and
   `libCoreFramework.A.so` read-only from your own NBT to the VM, for example `~/.nbt-build/hmi-libs/`. Never publish
   them. The default build skips the plugin if they are missing.
3. Build from the host, using the verified VM connection:

   ```sh
   python3 scripts/build_all.py --host qnx-build --hmi-libs '$HOME/.nbt-build/hmi-libs'
   ```

   Mbed TLS 3.6.7 is downloaded and hash-checked on the first run. `--compare installer/payload` is optional;
   `--identity`, `--ssh-config`, `--known-hosts` and `--nbt-aad` select nondefault inputs. Worktrees without their
   own `.local` inputs can point to an existing verified config, known-hosts file and pinned reference checkout.
   If trust fails, fix the configuration; do not disable verification.

Without BMW libraries, `python3 scripts/build_all.py --host qnx-build --hmi-stubs` builds the plugin with link-only
stubs. The stubs are not packaged, the real libraries are still needed at runtime, and this mode is **not qualified
for vehicle deployment**. See the [HMI build matrix](../toolchain/README.md#build-matrix).

Each build creates `build/qnx-build-<time>-<id>/` with `programs/`, `plugin-resources/`, `build.log` and
`build-provenance.json`. Upload/download failures retain and report the VM build directory. A successful build does
not install or test anything on the car.

## Installer and release

Package the specific VM build, providing PEM files on a fresh checkout:

```sh
python3 installer/make_payload.py <version> --built build/qnx-build-<time>-<id> --pem-dir <pem-folder>
```

Without `--pem-dir`, existing `installer/payload/rt` PEMs are used. The manifest contains file hashes and build
provenance; older builds without provenance must be rebuilt. Install `paramiko>=3.4,<4` for the Python installer:
the NBT's SSH server needs `ssh-rsa`, which Paramiko 4 no longer supports.

Test on a VM first using the installer's `--key` and `--root` test options. An SDP stub-linked payload requires
`--allow-qnx-hmi-stubs` in the CLI or GUI confirmation; this is not proof of safety. See the
[installer guide](../installer/README.md#safer-car-testing) before car testing. Release assets are the Python
installer, payload archive and SHA-256 sums.

## Continuous integration

CI runs the open cross-build, host tests (standard and ASan/UBSan), and Python checks. Run locally:

```sh
python3 scripts/test_host.py
python3 scripts/test_host.py --sanitize
python3 -m pip install cryptography==44.0.3 "paramiko>=3.4,<4"
python3 -m compileall -q scripts installer tools
python3 -m unittest discover -s scripts -p 'test_*.py' -v
```

Use a supported compiler and matching sanitizer runtimes; a normal host run is not a substitute for sanitizers.
Open builds and stub links do not establish ABI compatibility or vehicle safety. See
[open versus SDP](../toolchain/COMPARISON.md) for coverage. The older `scripts/Test-QnxTls.py`,
`scripts/Test-AndroidAutoCore.py` and `scripts/Test-AndroidAutoSession.py` run offline VM protocol/TLS tests.

## Working on the car

Follow the [head unit SSH guide](WORKFLOW.md#ssh-shortcut) before connecting and pin the independently verified
host key in `.local/nbt_known_hosts`. `tools/nbt_ssh_session.py` opens an interactive session without storing the
password; `tools/nbt_request.py` sends commands through it. See [WORKFLOW.md](WORKFLOW.md#logs-on-the-car) for logs
and examples. The NBT shell lacks `head`, `printf`, `env` and `which`; use `sed Nq`, `echo` and `ls -R`.

### Safety rules (learned the hard way)

- **NEVER run `/sbin/shutdown` on the head unit**, including through scripts or automation. It causes a boot lock that
  can only be cleared by disconnecting the vehicle battery. A diagnostic reset must go through the vehicle's ZGW
  (central gateway); see the [NBT reset guide](../src/idrive/reboot/README.md).
- **Never stop or restart stock processes** such as `io-nme` or `HmiMain3D`. Stop only your own processes, with SIGTERM.
- **Do not revive the WAL sprite overlay**: unpaced sprite uploads deadlocked the `WalServer` and crashed the NVIDIA
  driver. **No standalone EGL experiments** on the car; one crashed it. Never copy VM-only libraries to the car.
- Write files as `.tmp`, compare, then rename. Do not blindly repeat a command whose result is unknown.
- Test new things in RAM (`/fs/ram3/...`) first; it is gone after a restart.
- For an ordinary hang (not the `/sbin/shutdown` boot lock), hold the power button for about 30 s to restart iDrive.

## Open topics

See [CONTRIBUTING.md](../CONTRIBUTING.md#where-help-is-needed).
