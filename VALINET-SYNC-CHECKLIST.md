# Valinet sync checklist — Android Auto only

Mark the groups to bring into `mbalous/nbt-android-auto`. These are **porting units**, not a
cherry-pick sequence: a commit may span several groups or contain CarPlay changes that must be
left out. Nothing is selected by default. Some groups are alternatives or depend on others.

Compared fork `main` at `0006941` with `valinet/nbt-android-auto:main` at `0b6e1ae`, from common
ancestor `9e40be5`. The [pinned comparison](https://github.com/mbalous/nbt-android-auto/compare/0006941898e4568d88daf30512b2565b363f1bd6...valinet:0b6e1aee0acc2d8c58b5fdbaaf237adabadd4f51)
has 165 upstream-only commits; the fork has 92 commits upstream does not have. These counts include
CarPlay and commits whose behavior the fork already has. Short hashes below refer to Valinet commits;
they are representative sources, not an instruction to cherry-pick whole commits.

**Landing approach:** Selectively adapt the chosen Android Auto changes on top of the fork, without
merging upstream ancestry. GitHub may still show the upstream commits as "behind." Keep existing
fork behavior and configuration unless a selected item explicitly changes it. Open PRs #61–#65
are **not yet merged** and must be reconciled with any overlapping work.

**Safety and validation:** Review licenses before copying or distributing each selected component
(L1). Use GitHub Actions for automated builds, tests and benchmarks, not local runs. Host tests
cannot establish head-unit behavior: changes to video, input, audio routing or vehicle data need
separately authorized validation on parked hardware. Keep unqualified behavior opt-in.

## Picture and overlays

- [ ] **V1 — Direct software decoder and sharp full-screen picture**
  (`01f8134`, `439b5c6`, `d1d62cd`, `3adab4b`, `8d46443`, `0197772`, `48283d7`,
  `1791947`, `00d854f`, `603b4a0`). Add the FFmpeg/QNX build and `nbt_decoder`, the phone's
  1280×720 canvas cropped to 1280×480, presentation and frame lifecycle, session/boot integration,
  and decoder reuse across service restarts. Preserve the fork's stock Cinemo path as a selectable
  fallback rather than changing the default without validation. Upstream reports head-unit freezes
  and failed restarts when managing the decoder incorrectly; assess its stream ownership, delayed
  display and safe recovery (`d5dc062`) as part of the complete port. #65's opt-in stock-player
  delimiter is not a direct decoder. **L1 and parked vehicle validation required.**
- [ ] **V2 — Hardware H.264 decoding**
  (`2870518`, `b4c6cd0`, `817e11d`, Android Auto portions of `d7b7ee4`). Add the native hardware
  decode path, software fallback and a software/hardware selection with restart-to-apply behavior.
  **Requires V1 and L1.** Upstream's hardware default and its decoder restart limitations should not
  be assumed safe on this fork; preserve stock-video fallback and use the ZGW for any NBT reset.
- [x] **V3 — Suspend background video**
  (Android Auto portions of `3f6795d`). Pause phone video while the projection page is hidden,
  then restore focus and request a fresh frame when it returns. The fork already has the opt-in
  `NBT_AA_BG_FOCUS` mechanism; evaluate the missing default/decoder integration rather than copying
  it anew. Preserve parking, focus and keyframe recovery. Independent of V1 for evaluation, but
  upstream enables it by default specifically in decoder mode.
- [ ] **V4 — Trip and vehicle telemetry**
  (`eba409a`, `676de8d`, `e0ba51b`, `b008d4b`). Acquire trip-computer and CDS data such as range,
  consumption, speed and battery state, with the fuel-counter scaling assumptions documented.
  This is the data source for V5, but can be reviewed separately. Treat logs as potentially sensitive,
  bound update rates and validate values against the vehicle before relying on them.
- [ ] **V5 — Trip-computer overlay**
  (`064735c`, `c2e6b04`, `bf75b44`, `81fdeca`, `b8847d5`, `352bb11`, `bd2ed48`). Render
  telemetry as a configurable full-width or paged info overlay, with visibility, size and color
  controls. **Requires V1 and V4, plus L1** for the font and icons. Use the later libnmsdk
  subpicture approach, not the earlier WAL sprite experiment: upstream and this fork both record
  graphics-server failures associated with sprites. Test hiding, reconnects and parking transitions.
- [ ] **V6 — Volume popup over the picture**
  (`6533b37`, `5ac100b`, `e6201ee`, `5a04175`). Read the entertainment volume from MOST and
  display a timed level/mute popup over the direct-decoder picture. **Requires V1 and its shared
  subpicture infrastructure;** coordinate with V5 if both are selected. Do not assume inferred mute
  state is reliable across vehicles.
- [ ] **V7 — Decoder frame-rate overlay**
  (`d920e56`, `3549d4c`). Add an optional diagnostic display of pictures shown per second.
  **Requires V1 and subpicture support;** keep it off by default and coordinate with V5/V6.

## iDrive and controls

- [x] **H1 — Full-screen TerminalUI input model**
  (`bcd762d`, `3c53f7f`, `8651f36`, `be54bd6`, `78e7dfc`). Replace the current hold-page
  controller workarounds with a full-screen TerminalUI state: short BACK goes to the phone, long
  BACK exits to iDrive, MENU is released to iDrive, and boot focus uses a combined action. This is
  a substantial input/UX change, not a mechanical cleanup. Preserve the fork's BMW-icon exit,
  focus-event pool, parking handling and #62's transient-page guard; validate HMI ABI, deliberate
  exits, split-screen and reconnects.
- [x] **H2 — Settings menu and OPTION panel**
  (Android Auto portions of `d7b7ee4`, `315e1c8`, `78e7dfc`). Add an Android Auto settings
  menu and OPTION entry for connection, audio and applicable feature controls. The upstream OPTION
  panel is tied to H1; decoder/widget controls additionally require their respective V groups.
  Decide each default separately, preserve existing flags and English resources, and omit mixed
  CarPlay and unsafe restart code.
- [x] **H3 — Parking-assistant return behavior**
  (`f51b366`, `9041044`, `2963541`). Evaluate the delta in tracking parking state and returning
  to projection after the assistant closes, including upstream's MENU-based return. The fork
  already hides and restores the page around PDC; do not replace it blindly or steal focus from
  the driver's intentional actions. Coordinate with H1 and #62.
- [x] **H4 — Reverse steering-wheel roller direction**
  (`b660202`). Change the default to roller up = previous and down = next. This is a preference
  change, not missing functionality; preserve the fork's overrides and confirm the desired mapping.
- [x] **H5 — Roller controls for the info overlay**
  (`2d780cc`, `69faba5`). Use a long roller push for short-term average speed and a double push
  to cycle overlay pages/on/off. **Requires V5.** A double-push detector delays single-push
  play/pause; preserve call and phone-list controls and make the interaction configurable.

## Audio, microphone and calls

- [x] **A1 — A2I audio batching and pacing**
  (`39c35e3`). Evaluate larger `f6` A2I packets, fallback to the existing packet size and timed
  waits to reduce wakeups. The fork already has USB audio and `aa_media_out`; preserve its routing,
  buffering and error handling. Compare underruns, input responsiveness and audio latency in CI
  and on authorized hardware. This does not change the browser-audio route.
- [x] **A2 — Additional A2I buffering and scheduling**
  (`37c7e22`). Evaluate a third output buffer and optional round-robin writer priority separately
  from A1. **Builds on A1's larger packets.** More buffering increases latency, and real-time
  scheduling can starve other head-unit work; keep scheduling opt-in with a rollback.
- [x] **A3 — Wired Android Auto microphone**
  (`320ef88`). Compare upstream's A2I capture, 22.05 kHz multichannel conversion to 16 kHz mono,
  gain and phone-session lifecycle against this fork's experimental microphone work. The fork's
  shipped configuration currently uses Bluetooth for calls/microphone and does not include the
  experimental wired microphone. Upstream initially host-tested its capture but had not yet
  car-tested it in that commit. Keep the existing Bluetooth path, guard privacy and make any wired
  path opt-in until qualified.
- [x] **A4 — Assistant routing across other audio sources**
  (`c441cfd`, `db23f40`). Track phone voice-session state, temporarily interrupt the current
  source and route Assistant answers to the prompt output when radio or another source is active;
  handle BMW voice interruptions and cleanup. The fork already routes ordinary prompts over `b8`
  with route locking and cleanup, so adapt only the missing voice-session behavior. Coordinate
  with A3 where microphone state is used; test refusal, disconnect and source changes.
- [x] **A5 — Enable steering-wheel Assistant by default**
  (`d113caf`). The fork already supports long-press Assistant through the opt-in `ptt-assistant`
  flag. This item changes the **default policy**, not the existence of the feature; consider
  duplicate Bluetooth voice activation and preserve an explicit opt-out.
- [x] **A6 — Pause and resume music around calls**
  (`2ed937b`, `d991c1d`, `83d6d37`, `84f5ace`). Detect the call connection, pause only if music
  was playing, keep it paused across ringing/talking transitions, and resume only if the automation
  paused it and the appropriate source remains active. Avoid duplicate play/pause from synthetic
  navigation events. Test dropped calls, user-initiated changes and the guessed second-phone ID.
- [x] **A7 — Return to projection during a call**
  (`ef8d78c`, `77df628`, `8a63bfd`, `84f5ace`). Optionally return to Android Auto when iDrive's
  call page interrupts an active projection session. Coordinate with A6's call state, H1 and H3;
  do not override parking, deliberate driver navigation or necessary call controls. This changes
  focus behavior and should remain opt-in until validated.
- [ ] **A8 — Restore the starting audio source**
  (Android Auto portions of `0b6e1ae`). Remember the source at session start and restore it at
  session end only if Android Auto still owns the source and the driver has not switched away.
  Preserve the fork's route ownership, locking and cleanup. Upstream says restoring sources other
  than `f6`/AUX was not car-tested; keep this opt-in and test interrupted/reconnected sessions.

## Diagnostics, docs and tooling

- [x] **D1 — Graphics-hang evidence**
  (`08808b6`, `1201fd7`, `612e2b9`). Adapt the read-only NVRM timeout watcher and collect bounded
  process/system-log evidence for graphics hangs. #63 adds USB and per-run diagnostics, not this
  watcher; integrate with that work instead of creating competing retention. Cap flash use, protect
  potentially sensitive logs and do not add an automatic reset.
- [ ] **D2 — Decoder statistics and debug interaction**
  (`1e3b91f`, `b920f62`). Add received/decoded/shown counters and an opt-in mode that hides the
  picture to diagnose HMI interaction. Counters require V1; the TerminalUI interaction changes
  depend on H1. Integrate with existing logging and #63 rather than replacing fork diagnostics.
- [x] **M1 — Wireless Android Auto adapter findings**
  (Android Auto portions of `5d4cf50`). Review the E-Boda AA30 adapter report, reconnect behavior,
  separate adapter/phone sessions and troubleshooting notes. #64 already adds a community wireless
  adapter reference; add only verified, useful differences. This is an external USB adapter, not
  native NBT wireless. Do not copy upstream's accept-any-certificate workaround (see exclusions).
- [ ] **M2 — Optional Windows NBT emulator tooling**
  (`560a0db`, `b434035`). Evaluate a developer-only way to stage and observe the iDrive plugin in
  the BMW NBT emulator, including its delayed plugin loading. Requires separately obtained emulator
  and firmware and review of their licenses; do not redistribute them or enable vehicle deployment.
  It does not replace GitHub Actions builds or actual vehicle validation.
- [ ] **M3 — Selective build improvements**
  (`5e58fcc`, `062114c`). Assess parallel compilation and build timing where useful in the fork's
  existing Linux/open-QNX and GitHub Actions workflows. Do not replace them wholesale with Valinet's
  Windows/private-toolchain pipeline or import its build-and-reboot automation.
- [ ] **L1 — License and attribution review**
  (`4376beb`, `8e6f6ca`; upstream `NOTICE.md`). Review provenance and distribution obligations
  for every selected source, generated asset, library and binary. Valinet lists its base as
  PolyForm Noncommercial, while its decoder, hardware header, FFmpeg scripts, widget assets and
  some docs are GPL-3.0-only with an additional head-unit-library permission; FFmpeg is
  LGPL-2.1-or-later, bundled VDPAU headers MIT, and DejaVu glyphs have their own notice.
  Check compatibility and relinking/redistribution requirements before shipping. Do not assume
  another fork's binary-release permission applies to this fork.

## Already present or covered elsewhere

- USB reset avoidance (`7ce28d2`), the 15-second session silence timeout (`116e853`), frame ACK
  and frame-rate work (`1e22ebf`, `a42f389`) overlap the fork's existing recovery and video code.
  Compare edge cases before importing changes, rather than replacing those implementations.
- Gateway discovery (`71f55ae`) overlaps open #61; USB/session history overlaps #63; wireless
  community documentation overlaps #64. Recheck their status and actual diffs before porting.
- The fork already has prompt audio, opt-in Assistant input, parking/focus handling, ZGW-based NBT
  reset and stock-video recovery. Feature-specific docs, packaging and tests belong with the
  selected group; do not treat equivalent upstream commits as separate missing features.

## Explicitly excluded — do not port

- **CarPlay**, Apple projection, its bridge, protocols, dependencies and mixed-commit hunks.
- **Head-unit shutdown reset:** `9c5ea39` replaces the safe gateway reset with
  `/sbin/shutdown -S reboot` and removes the gateway helper. Never port or run that path.
  `10c216b` and `bde7362` also include build/install automation that invokes it; exclude those
  reboot paths and keep the fork's [ZGW reset procedure](src/idrive/reboot/README.md).
- **Accept-any TLS:** `211b6f8` accepts unverified phone certificates. Do not port this security
  downgrade; retain certificate verification and the fork's narrowly scoped date-error option.
- **Stock-player reconnect/longer-timeout port:** the earlier V3 selection was explicitly
  discarded; preserve the fork's existing recovery and timeout policy.
