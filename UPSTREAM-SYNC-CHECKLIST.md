# Upstream sync checklist — Android Auto only

Mark the groups to bring into `mbalous/nbt-android-auto`. These are **porting units**, not a
cherry-pick sequence: one upstream commit can contain several groups, and shared commits can
contain Apple projection code that should stay out. Nothing is selected by default.

Compared fork `main` at `0006941` with `JayJay3071/nbt-android-auto:main` at `6c06f9e`, from
common ancestor `12c8411`. The [pinned comparison](https://github.com/mbalous/nbt-android-auto/compare/0006941898e4568d88daf30512b2565b363f1bd6...JayJay3071:6c06f9e320107a43d0cafb19fa23b89ce36d6959)
contains 27 upstream-only commits; the fork has 175 commits upstream does not have. Short hashes
below refer to that upstream comparison.

## Display and iDrive

- [ ] **V1 — Direct 1280×480 decoder** (`e424abc`, Android Auto portions). Port `nbt_decoder`,
  its FFmpeg/QNX build and payload, the 1280×720 phone canvas cropped to 480 rows, and decoder
  lifecycle/boot integration. Includes the hidden placeholder, decoder reuse between sessions,
  30 fps phone output, 60 Hz head-unit stream and hardware-to-software fallback. Keep the fork's
  existing Cinemo path and picture modes available as a fallback. Build against the fork's tooling.
  **License review before distribution** (L1); build and parked vehicle validation before enabling.
- [ ] **V2 — Decoder selector on the iDrive page** (`e424abc`, Android Auto portions). Add the
  hardware/software button, text and restart-to-apply behavior. **Requires V1.** Keep the fork's
  existing service restart and full-NBT restart actions distinct.
- [x] **V3 — Stock-player reconnect tolerance** (`ae7e754`). Evaluate a longer stall deadline,
  in-process HTTP client reconnect, SPS resync and the FIFO regression coverage. The fork already
  has generation-based chain recovery and keyframe requests. Port only behavior that improves
  recovery without delaying detection of a genuinely dead player.
- [x] **V4 — Stock-player latency and idle handling** (`ae7e754`). Evaluate access-unit delimiters,
  post-frame filler bursts, idle keepalive and FIFO stall reporting against the fork's existing H.264
  padding and flow control. Independent of V1; benchmark latency and avoid duplicate padding.
  The experimental SPS timing rewrite is off by default upstream; don't enable it as part of this.
- [x] **V5 — iDrive transient-page press guard** (`ae7e754`, `e424abc`). Port only the protection
  against a controller push accidentally hitting restart or mode change just after BACK/tilt
  exposes the entry page, if still reproducible. Compare focus retry behavior and review IDs for
  any new controls; keep the fork's existing larger focus-event pool and parking/reverse behavior.
- [x] **V6 — Radio-panel next/previous** (`ae7e754`, `244b47b`, media-key portions of `588a5cf`).
  Ship the tested `mfl.map`, adapt playback-only and edge-triggered handling to the fork's existing
  key mapper, and keep steering-wheel behavior unchanged. The reverse-direction mapping was inferred
  upstream; validate both directions. Don't blindly copy the upstream stock-player stop action,
  which was coupled to its audio route.

## Audio

- [ ] **A1 — Android Auto as an Apple media device** (`588a5cf`, `ae7e754`, `244b47b`, audio
  portions of `e424abc`, `6d7c116`). Port the **complete** `nbt_aa_wms` / `nbt_ipod_tap` /
  `nbt_aa_ipod` pipeline, media status and metadata (title, artist, album, art, duration), media
  controls, helper lifecycle and packaging. Include the 44.1 kHz timing fix, blocking first read
  and plain-Bluetooth passthrough before/after a USB session. Bluetooth is still needed for the
  media entry; projection and its media stream use USB. Offer this as an **opt-in** route alongside
  the fork's existing `f6`, browser and Bluetooth routes; don't copy the installer behavior that
  clears `iap.off` at every update.
- [ ] **A2 — Standalone A2I media player** (`588a5cf`, `ae7e754`). Optional alternative to the
  fork's existing A2I integrations: `nbt_a2i_play`, bounded media buffering, endpoint/channel
  settings (`sound.args`) and stock-player pause control (`sound.nostop`). Independent of A1;
  add only if this route solves a specific compatibility problem.
- [ ] **A3 — Metadata on the normal Bluetooth media entry** (`588a5cf`, `ae7e754`). Developer
  alternative to A1: `nbt_bt_inject`, launch wrapper and its media-status input. Not the default
  shipped route; keep it separate from A1, which uses a different Bluetooth driver filter.

## Installer and diagnostics

- [x] **I1 — Gateway setup in the installer** (`e424abc`, `6bd0e30`). Add manual IPv4 entry,
  **Search**, `--gateway` and installation-time discovery/storage; preserve an existing gateway
  when no override is supplied. Integrate with the fork's existing ZGW reset tools.
- [x] **I2 — Restart NBT from the installer** (`6c06f9e`). Add GUI confirmation, a post-install
  restart prompt and `--cli restart` through the diagnostic gateway reset. **Builds on I1** for
  upstream-equivalent gateway selection. The fork already has an on-page action and a laptop script.
  Upstream tested this installer action against a simulated head unit only.
- [x] **I3 — Head-unit versions and clock in diagnostics** (`6c06f9e`). Add software/HMI versions
  and head-unit time to install/log output and the ZIP's `versions.txt`, with a warning for years
  before 2020. Read-only and independent of I1/I2; upstream tested on a simulated head unit.
- [x] **I4 — LF/no-BOM HMI resources** (`244b47b`, mechanical parts of `e424abc`). Normalize
  packaged XML/manifest, and enforce LF for XML/manifest/map in `.gitattributes`. Keep the fork's
  page contents and English-only resources. Independent of V1 and A1.
- [x] **D1 — USB controller events on session transitions** (`33cf893`). Add a bounded persistent
  system-log excerpt for USB bus errors/removal to the existing session diagnostics and installer
  ZIP. Distinct from the fork's live USB watcher and transport diagnostics.
- [x] **D2 — Per-run log journal and session history** (`ae7e754`, log-export portions of
  `244b47b` and `e424abc`). Review retention of 60 service runs, periodic refresh, filtered
  per-session logs, session-end reasons, queue/controller/helper logs and restart snapshots.
  Port only the retention or signals missing from the fork's snapshots and diagnostic bundles.
  D1 can ship separately; audio/decoder-specific logs follow the corresponding feature group.

## Docs, tooling and licensing

- [x] **M1 — Wireless adapter compatibility note** (`c65483d`). Document the F11 user's report
  of an external USB wireless Android Auto adapter working with occasional disconnects. Not
  built-in wireless support. [Upstream report](https://github.com/JayJay3071/nbt-android-auto/issues/3).
- [x] **M2 — Alternative SSH guide link** (`00a61d9`, merge `3d1a416`). Add the community-tested
  Bimmerfest link to the fork's existing SSH guide, without changing its host-key or credential
  guidance.
- [x] **M3 — Audio experiments and handoff notes** (`ae7e754`). Import the Android Auto audio
  handoffs, bench/probe and USB snap-in trials as **developer-only** material. Keep experimental
  driver substitution out of the shipping `accessory_window`/USB code. Translate or adapt the
  useful material to the fork's docs. No runtime dependency.
- [x] **M4 — Developer deploy/build extras** (`588a5cf`, `ae7e754`, `e424abc`). If wanted,
  adapt feature-specific staging, restore, test and collection helpers to the fork's Linux/WSL
  workflow. Integrate selected binaries into the existing builds and payloads under V1/A1/A2/A3,
  not via wholesale replacement of build files. Upstream's packaged Windows/macOS installers
  predate the split; restoring them would be a separate fork decision, not a new upstream change.
- [x] **L1 — License and attribution review** (`e424abc`, `a0f5699`, `95d9aa0`). Review file by
  file before distributing selected code: upstream relicensed its own work as GPL-3.0-only with
  additional permissions; NBT-AAD portions remain PolyForm Noncommercial. The special permission
  to ship Valentin Radu's binaries names JayJay3071 and is not transferable. Don't adopt the
  upstream license, package permission, or credits UI as if it covered this fork. If a separate
  release permission is obtained, handle its notices and credits as part of that release.

## No separate port needed

Keep the fork's NBT-AAD pin/patch stack, decoder-paced ACKs and frame cap, keyframe requests,
video-chain recovery, wired USB pause/recovery handling, shared-media-player audio fix, existing
USB audio, cluster navigation/now playing, focus pool, ZGW page/laptop reset and shutdown warning.
Upstream's analogous changes can be used as reference, but replacing the fork's implementations
would lose fork-side work. Patch numbering alone is cosmetic. Apply release notes, contributor
docs and feature-specific diagnostics only for selected groups; omit upstream's release branding
and unrelated changes from mixed commits.

**Landing approach:** Port selected groups as focused PRs onto the fork's current `main`. For
mixed commits, take only the relevant Android Auto hunks. This brings over the selected behavior
without importing unwanted history; GitHub may still show the original commits as “behind.”
