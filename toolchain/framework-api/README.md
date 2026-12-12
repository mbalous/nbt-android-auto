# Binary-free original-NBT API development

Developers can discover APIs, compile/link features, and test their own logic without BMW binaries.
This is a compatibility surface, not a BMW SDK, runtime emulator, or vehicle-safety certification.
The catalog contains only the seven providers selected in `profiles/original-nbt.json`.

## One tool

```sh
python3 scripts/framework_api.py check
python3 scripts/framework_api.py query 'PluginApp::start()' --provider libAppFramework.A.so
python3 scripts/framework_api.py query --list-providers
python3 scripts/framework_api.py stubs --output build/api-stubs --provider liba2i_client.so
python3 -m unittest discover -s scripts -p 'test_framework_api.py' -v
```

`stubs` writes `<provider>.c` sources. Normal open/SDP-stub builds generate their HMI sources automatically.
Generated functions trap if called; data objects are size-only placeholders. Never execute, package, or install
these libraries. Their target SONAME must remain the real provider's name, not the catalog shard filename.

## Adding a feature

1. Query the catalog. An export proves availability in one captured build, not a callable signature.
2. Use `include/` declarations supported by existing callers, or document new ABI evidence before adding a
   declaration. C names do not prove parameter types; ordinary C++ mangling does not prove return types.
3. Keep feature logic testable with a focused fake, following `src/idrive/test_exit_handoff.cpp`.
   Model only the operations the test needs, assert their effects, and fail on unexpected operations.
   A fake's success says nothing about BMW behavior, ownership, scheduling, or lifecycle transitions.
4. Update the plugin's exact `toolchain/hmi-stubs/contract.json` imports when adding an HMI call.
   `declarations.json:accepted_hmi_imports` is an **independent existing-usage baseline**: changing the consumer
   contract does not approve the new API. Baseline additions require deliberate maintainer review and evidence.
5. Build and test offline. New HMI imports outside the baseline require
   `--allow-experimental-framework-api` both when packaging and when installing (or explicit installer GUI
   confirmation). These are independent acknowledgements; packaging does not authorize installation.
   The existing SDP `--allow-qnx-hmi-stubs` requirement still applies separately.

For example, `bmw::PluginApp::post(bmw::Runnable*, unsigned)` is caller-supported, but a new feature must still
respect the existing Runnable lifetime and HMI dispatch lifecycle. `PluginApp::start()` remains discoverable
but symbol-only: no reviewed return type or permission to take over the HMI lifecycle is implied.

The gate covers **static HMI framework imports only**. Changes using existing calls, new `dlsym` calls, and
non-HMI executables still require explicit review and target qualification. Real-library linking is not
qualification. No API in this catalog certifies a feature safe for vehicle deployment.

## Compact metadata (schema 2)

- `catalog/index.json` maps selected provider names to full SHA-256 identities and shard filenames.
- `catalog/symbols/<provider>-<first-12-hash-characters>.json` contains the provider/full hash, target architecture,
  SONAME, dependencies, and exports (raw name, optional demangled display name, type, binding, visibility, object
  size). The suffix is readable identification; only the full hash establishes the captured build identity.
  Unsupported/versioned names remain discoverable but are not emitted as guessed C definitions.
- `profiles/original-nbt.json` pins the selected provider builds. Normal development needs no captured binaries.
- `declarations.json` ties callable symbols to providers, headers, caller evidence, and shared ABI notes.
  Its provider hashes bind that evidence and the usage baseline to specific selected builds, so refreshing a
  firmware profile cannot silently carry old API review to a different build.
  `caller-supported` means inherited caller evidence, not independent ABI verification; `layout-partial` also
  warns about incomplete layout/callback assumptions. Symbols absent from this file are intentionally symbol-only.
  Shared notes record layout, ownership/lifetime, threading/lifecycle, and runtime limitations without repeating
  the same claims on every method.

### Original NBT teardown imports

The approval is for the plugin's existing `destroy` hook and the exact `libAppFramework.A.so` SHA-256 in
`declarations.json`. Reproduce the review with `readelf -Ws` and `objdump -dw --disassemble=<mangled-symbol>` on
a matching local copy. The pinned ELF exports both as 32-bit x86 member functions. The bodies take the receiver
as the first stack argument and neither establishes a consistent result or uses hidden result storage;
the plugin consumes no result. The non-const CDS key reference is supported by the mangled type and by the
second stack argument being passed by address.

- `PluginApp::stop()` (`0x5afc`): the provider's complete-object destructor (`0x5d60`) calls it in applicable
  states without reading a result, and skips it once stopped. The matching stock `HmiMain3D` capture (SHA-256
  `554b67d4d6317cfb1715d544874fae8ddd2c975be503c9e2514e2dc2f3a0d693`) has a PLT relocation for the method
  and references the entry alongside other lifecycle methods. It corroborates stock linkage, not the thread
  identity of the plugin's destroy hook. The provider posts a handler stop message, clears queued handler work
  when dispatching that message, and signals the stop semaphore through the completion callback. The caller
  waits before completing the stop transition. Do not invoke the blocking call from work serviced by that
  dispatcher, or while preventing the dispatcher from running.
- `PluginApp::cdsRemovePropertyChangedEventHandler(BasicString<char>&)` (`0x4d94`): the provider forwards the
  same key to its CDS interface and removes the matching entry, if present, from the delegate map used by
  `invokeCDSUpdate`. This is the key-based counterpart to registration; the method does not establish an
  in-flight callback barrier. Keep the receiver alive, pass a framework-constructed key for each registration
  the app made, and remove those registrations before stopping and deleting it.

The host fake checks the plugin's key selection, queued-work guards, and teardown order. It does not emulate the
BMW dispatcher or establish thread safety for calls outside the framework lifecycle.

### Original NBT checkbox imports

Offline approval covers the first-session checkbox and the exact `libAppFramework.A.so` SHA-256 in
`declarations.json`. Reproduce the review with `readelf -Ws` and `objdump -dw --disassemble=<mangled-symbol>`
on the matching x86 provider:

- `PluginApp::addHandler(unsigned, const ActionDelegate&)` (`0x4f62`) copies both delegate words into the
  action-ID map. `invokeCommand` (`0x5048`) looks up the same map, requires both words to be non-null, then
  calls the stub with the object and `const Parcel&` and propagates its result. The factory passes the live
  `Entry` as receiver. This registration and dispatch do not require decoding the checkbox action payload.
- `PluginApp::updateModel(unsigned, bool)` (`0x49b4`) reads the boolean byte from the third stack argument
  and forwards it and the model ID through the framework interface. This is separate from the integer
  overload. The plugin consumes no result from either registration or model update.

The stock `HmiMain3D` capture identified above imports `invokeCommand` and contains `checkbox` and
`raBoolModel` resource names. The existing NBT-AAD checkbox caller independently uses the same two
overloads and `raAction`/`raBoolModel` bindings. The host fake checks action registration, checked-state
updates, persistence and failure recovery without focus changes. This approval does not establish
on-vehicle rendering or callback delivery for this plugin, or compatibility with other firmware.

### Build provenance

Build provenance schema 2 binds the HMI plugin hash to its actual framework imports, unreviewed additions, and
profile/declaration digests. Packaging rechecks these against the plugin and current metadata. The installer
validates required metadata and payload hashes before connecting. Missing or old provenance is rejected.
This is a development-policy guardrail, not an authenticated approval or defense against deliberate metadata edits.

## Maintainer refresh

Only maintainers need a private capture. Update the selected full hashes deliberately, then regenerate:

```sh
python3 scripts/framework_api.py refresh --source /private/capture
python3 scripts/framework_api.py refresh --source /private/capture --check
```

Refresh selects only pinned hashes, never executes input files, and rejects symlinks. No raw bytes, implementation
code, capture-wide inventories, or local capture paths are committed. Add a provider only when development needs
it; review independently authored declarations and their provenance before publishing. Refresh does not qualify APIs.
