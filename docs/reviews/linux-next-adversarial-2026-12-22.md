# thimsy-os linux-next — comprehensive adversarial review

Date: 2026-12-22 · Review only, no code fixes
Head reviewed: `483ed0dd93d69968cab46a8d72fac2bcae09c76a` (Merge PR #156, 2026-12-22 02:26 PT)
Comparison base: nano-144 `1db06f9f0d92d4ad5b4f6b4f530f76005e4646ef` (merge-base)
Delta: +2,277 commits, 3,773 files, ~+1.03M lines. Test-ish files 239→1,050; C++/headers 61→1,656.

Method: six parallel adversarial subsystem reviews (launcher/seams; padd/overlay/HUD/power; installer/Buildroot/first-boot/USB/dev-options; emulator integration/config; settings/persistence/browser/sounds/screenshot; tests/CI/build), each finding verified by reading code at cited lines, siblings hunted. Bounded test runs: `test_nano_sources.py` 19 tests OK exit 0; padd CMake configure OK, build timed out at 180s/80% with no errors (exit 124); hotkey/emulator-def Python unittests OK. No device verification.

## Executive summary

The seam architecture is genuinely good where newer code follows it: 39 free-function seams, no `__ANDROID__/__linux__` conditionals in shared top-level code, single-sourced build lists with ratchets, ASan/UBSan host tests, SHA-pinned CI actions. The problems concentrate in four recurring shapes:

1. **Silent success on Linux.** Seam no-ops return success; shared callers trust it. Kill All reports success while stopping nothing; `Apps::forceStop` no-ops before file moves; settings writes discard failure and UI caches the lie; monitor-mode marker write failure defeats crash-settle. This is the single largest defect class.
2. **Second hand-maintained lists.** Writer-package list (Joey64 seeding dead), provision root (Joey64 sharp-bilinear skipped at launch), Yaba pad-name table ×3, core-definition launch entries ×6 dead, ButtonMap path constants, credential policy ×4 (causes the critical SSH hole), setting definitions ×2 menus with divergent defaults.
3. **Android model leaking through seams.** Package ids, Settings tables, property store as universal untyped IPC (~1,345 property calls in Linux-shared code), 352 `/data` + 76 Android-tool literals whose Linux safety is by shell-gate refusal, not by construction.
4. **CI proves the wrong thing three times.** Nano unit tests run up to 3× per CI run on x86-64 GCC, while firmware build, 10 daemon CMakeLists, 83 Buildroot packages, shader compiler backend, GL paths, fuzzers, and the 24 E2E scenarios are outside the gate, and several in-gate suites skip green.

Counts (approx, deduplicated across subsystems): 1 critical, ~16 high, ~38 medium, ~22 low. By category: silent-success/false-reporting ~12, duplicated lists/definitions ~14, seam/pattern breaks ~15, persistence/data-loss ~10, security/trust ~6, CI/coverage ~10, races/state divergence ~12.

## Top findings ranked

1. **CRITICAL — Key-only SSH leaves public default root password enabled.** `Debug.cpp:89-101` credentialSet true for any authorized_keys line; `D50ssh:141-160,266-275` defaults shadow to public `"thimsy"` hash when `root.hash` absent and starts Dropbear with password auth. Adding only a key (recommended path) exposes root with published password to USB/trusted-Wi-Fi peers. Fix: shared credential policy; lock shadow / disable password auth when no user hash. Effort S–M.
2. **HIGH — Game can steal pad/inject keys via padd tap socket.** `Control.cpp:92-94`, `main.cpp:955` no peer check; game+overlay same uid, jail doesn't mask `/run/thimsy`. Arbitrary homebrew can intercept indefinitely, receive all input, inject keys. Fix needs group/token/cgroup discrimination, peer-cred alone insufficient. Effort M.
3. **HIGH — Overlay create failure hangs forever in SurfaceFlinger wait.** `NanoMenu.cpp:1058-1099`, Linux stub `checkService` always null, no timeout; `available()` exists, never called. Effort S.
4. **HIGH — Kill All/Kill Background offered on Linux, do nothing, report success.** `NanoMenuOverlay.cpp:2727-2787`, `Apps.cpp:31`. Also `QA_LAUNCH_CALIBRATION` ungated. Effort M.
5. **HIGH — `Apps::forceStop` Linux no-op breaks file-mutation invariant.** Callers in SD-move/file jobs mutate files running emulator rewrites on exit. Effort M.
6. **HIGH — Joey64 ROM-folder seeding dead on Linux.** `EmulatorPaths.cpp:412` writer list excludes Joey64; `seedersOf()` filters it out despite implemented+tested writer. Fresh install → empty Joey64 library. Effort S.
7. **HIGH — Screenshot fd size never validated → SIGBUS.** `Screenshot.cpp:99-114` mmaps claimed size, libpng reads past EOF. Effort S.
8. **HIGH — Systems/categories any load failure reseeds defaults, overwriting user data.** `NanoMenuXmb.cpp:915-947` single read(), no short-read loop, no quarantine; credentials in file. Effort S–M.
9. **HIGH — ConfigStore runtime/ro writes race cache vs file; observers out of order; ro write-once check-then-write.** `config.cpp:515-550`. Effort M.
10. **HIGH — Installer flash integrity self-asserted by workspace job.json;** image never rehashed against catalog at flash time. `flash.rs:1196-1214`. Siblings: prepared-file stamps, fetch `.ok` markers. Effort M.
11. **HIGH — sdcard image source can overlap target via partition node** (`/dev/sdX1` vs `/dev/sdX`) destroying source mid-read. `cli.rs:525-545`. Effort S.
12. **HIGH — D50ssh doesn't enforce credential rule; session is only backstop;** preset switches/crashed session expose SSH; credential removal unwatched. Effort M.
13. **HIGH — CI never builds image path / firmware; silent skips; scenarios not in CI.** Daemon CMakeLists "written, not run", 83 Buildroot packages, firmware Clang/bionic never compiled, SKIP exits 0, 24 E2E scenarios manual only.
14. **MEDIUM-HIGH — Shutdown ESC dead property on Linux,** 5s wait, save-on-quit unstated. `NanoMenuSystem.cpp:777-798`.
15. **MEDIUM-HIGH — Tap packets silently dropped (EAGAIN/EINTR = delivered), no resync** → stuck held button in menu. `Control.cpp:154-167`.
16. **MEDIUM-HIGH — OverlayLayer commits Book before hook send known;** failed show never retries, pad taken, game paused, menu invisible. `OverlayLayer.cpp:215-260`.
17. **MEDIUM-HIGH — D50ssh ignores shadow-apply failure; in-place shadow rewrite** → possible passwordless root on dev images.

## Refactor roadmap

Phase 0 (security/data-loss, days): SSH credential policy single source + fail-closed D50ssh; screenshot fstat; systems/categories quarantine-on-corrupt; sdcard overlap check; installer clean symlink containment; flash rehash vs catalog.
Phase 1 (silent-success sweep, 1–2 weeks): seam results become bool/checked; Kill All real or hidden; forceStop real or aborting callers; settings write failure surfaces, cache only on success; monitor writeStore checked; Linux no-op seam ratchet shrink-only.
Phase 2 (single-source lists, 1–2 weeks): derive romseed writers/provision roots/ButtonMap paths from definitions; shared setting-definition table for both menus + readers; Yaba pad table generated; core-def launch entries real or stripped; credential/GPT/atomic-write/root-name helpers shared across Rust/shell/C++/Python.
Phase 3 (CI truth, days): daemon CMake job, fail-on-SKIP in CI, scenarios job, firmware Clang syntax pass, drop triple unit execution to pay for it, aarch64 cross-compile job.
Phase 4 (architecture, incremental): seam decision rule (stateful→service, pure→free seam), unfreeze Cap addition, typed property keys with owner annotations, platform-neutral ids at seam edges, intercept-state single reconciliation owner, shared /proc scanner + proc/fs helpers, host "linux" profile for scenarios. Do NOT sweep NanoMenuOverlay/Input; extract by reachability.

---

## 1. Launcher / nano shared code + platform seams

- HIGH Overlay create failure → unbounded SF wait (NanoMenu.cpp:1058-1099; OverlayLayer.h:94-100; linux/OverlayLayer.cpp:148-175; stub IServiceManager.h:34-38). Gate on available(); available-but-failed = NO_INIT. S/low.
- HIGH Kill All/BG false success (NanoMenuOverlay.cpp:2727-2787; PS3Menu.cpp:1505-1519,8030-8041; linux/Apps.cpp:31). Hide via Cap or apps::killAll seam. M/medium. Sibling QA_LAUNCH_CALIBRATION ungated.
- HIGH forceStop no-op vs file-mutation callers (Apps.cpp:29-44; NanoSdMove.cpp:594 invariant). Real via stage close or bool+abort. M/medium.
- MED-HIGH Shutdown ESC dead property (NanoMenuSystem.cpp:777-798; PS3Folder.cpp:945-961). GamePause::requestExitKey seam. M/medium. Sibling overlayCloseRunningApp correctly bypassed — pattern exists, missed here.
- MED-HIGH Two parallel seam systems, one frozen (NanoPlatform.h 14 virtual services/1133 lines vs 39 free seams; README forbids editing). Overlaps Launcher/OverlayLaunch, Display/Panels, Network/WifiConfig, Emulators/EmulatorPaths, Volumes/StorageNames, Power/PerfMode. Publish decision rule, unfreeze Cap. S doc/L migration.
- MED Shared code holds Android implementation; Linux safety by refusal: ratchets 352 /data, 171 /storage, 89 /system, 76 Android-tool literals, 39 spawners, 105 Android includes, 405 stub budget. Prioritize by reachability. L.
- MED Property store universal untyped seam: ~1345 calls, 65 files, three registries (props.txt, prefs.json 1098 keys, control-keys). Typed key constants + owner annotations. M/low.
- MED Host::androidSteps bool bundles 4 behaviours (NanoHotkeys.h:83), violates "shared never tests platform". Split capability fields. S-M/low. Only instance — contained.
- MED Running-process discovery reimplemented ≥7× divergent (runningPackages ×3 verbatim; isRetroArchRunning substring; raProcessRunning Android pkg never matches Linux). One shared /proc scanner + runningEmulators mapping. M.
- MED Android-shaped seam vocab (package ids, Settings tables, void* layer handles cast to SurfaceControl* NanoMenu.cpp:1165). Neutral ids + opaque handles. M-L/medium, persisted-key compat needed.
- MED-LOW Cap gating dual-encoded, 32/69 Caps never referenced in shared code; settings.d second encoding. Generate boilerplate, derive gating, delete/wire dead Caps. M/low.
- LOW-MED Triplicated seam bodies (StorageNames ×3 identical; ButtonMapPaths/Dock/LaunchWatch/Panels/SecondScreen firmware≡host; Hud/PadOpen linux≡host; ShareSecrets hex codec copied + redecoded in session). Rule headers + 5-line wrappers. S each.
- LOW-MED Host fake defaults to Android (all caps true); Linux behaviour opt-in per test. Add linux host profile, run scenarios under both. M/low.
- LOW Helper duplication: fork/exec runners ×6, readFile/writeAtomic/etc ×3-6. Shared NanoProc/NanoFs headers. M/medium.
- Verified good: no platform ifdefs in shared, seam headers clean, build lists single-sourced/test-checked, Capabilities has() no per-frame IO.

## 2. padd / input / overlay / HUD / power

- HIGH Tap socket trust hole (Control.cpp:92-94; main.cpp:955; Router.cpp:705-745; same uid, /run/thimsy not jailed). Sibling nav injection sys.gammaos.nano.nav NanoMenuInput.cpp:3159-3343 if store writable by game. Fix group/token/cgroup. M/medium.
- MED-HIGH Tap drop EAGAIN/EINTR as delivered, no resync (Control.cpp:154-180). Bounded queue or disconnect-on-overflow. S-M/low.
- MED-HIGH OverlayLayer Book committed before send (OverlayLayer.cpp:215-260,284); present counted before success → stale buffer. gateTo() already rolls back — apply same. S-M.
- MED Pause target captured once, never retargeted (NanoMenuOverlay.cpp:433-458; linux/GamePause.cpp:215,250); gate() void discards failure; closeGame outside mutex race. Reachability unverified, mechanism verified. M/medium.
- MED Chord timing processing-time not event-time (Router.cpp:88; EvdevSource.cpp:309-312; no EVIOCSCLOCKID). Hold-to-quit despite timely release. M/medium, goldens affected.
- MED HotkeyRouter latches (HotkeyRouter.cpp:432,515-524): failed quit wedges queue; menu bypass overwrites sequence; queued key_hold under menu; then-actions unchecked. S-M.
- MED-LOW Custom Button Actions pre-empt chords, act at home contradicting P-55 (ButtonActions.cpp:89-126). Decide intent first (gammapad parity is a reading). S/low.
- LOW-MED Duplicate overlayMenuRaised incl. swallowed summon (NanoMenuOverlay.cpp:3810,3821). Trivial.
- LOW-MED Quick Menu rebuild loads all hotkey profiles twice from disk on render thread (PS3Menu.cpp:2105,2112,2162). Load once/pass snapshot. S/low.
- LOW Count-watch collapse HUD/power (HudKeys.h:58,66; SessionKeyWatch.h:48-52). S/low.
- LOW InputPolicy reconnect no throttle when padd down → frame-rate connects (InputPolicy.cpp:127-136). Trivial.
- Pattern: NanoMenuOverlay.cpp 5415 + NanoMenuInput.cpp 4729 lines [core] with dumpsys/package/property machinery, gating scattered; intercept state represented 6 ways; summon 5 paths. Largest deviation; extract by reachability, never sweep. High effort/risk.
- Missed sharing: Merger/Mirror noteEdges duplicate; stage-verb senders duplicate (padd vs GamePause); Hud seam copy-paste; hotkey profile loading Nano vs padd.
- Verified intentional: emergency hold semantics, clock freeze, pair/back resets, lease-by-connection, pause rules centralized.

## 3. Installer / Buildroot / first-boot / USB / dev options

- CRITICAL key-only SSH default password (above). S-M.
- HIGH D50ssh no credential enforcement (above). M.
- HIGH Flash integrity self-asserted job.json (above); siblings prepared stamps flash.rs:1228-1290, fetch.rs:433-439,505-530. Markers hints, hashes evidence. M.
- HIGH sdcard partition-node overlap (above). S.
- MED-HIGH D50ssh shadow failure ignored, in-place rewrite (D50ssh:266,190-194). S-M.
- MED Installer clean deletes through symlinked parents (job.rs:1008-1100); siblings flash.rs:828,1584, job.rs:749, cache enumeration. Containment check before delete. S-M.
- MED BL31-required write reports success non-booting card (cli.rs:634-652). Model incomplete state. S-M.
- MED Storage prepare weak root, no identity recheck during copy, symlink-swap window (storage.rs:887-915,449-471). openat traversal. M. Positives: record validation, fsync+readback, never overwrite user.
- MED Preseed no target identity, arbitrary roots, NO consumer of ro.thimsy.install.profile (dead seam); thimsy-prop accepts any keys vs installer strict 3. Shared schema, wire or remove. M.
- MED Buildroot post-image symlink-following stage reuse, stale publishable image on failure (10-erofs.sh:89-201). Fresh stage, no-follow helpers, trap, temp+rename. M.
- MED Release guard narrower than dev surface (defconfig.py:570-625): new fragment could add gdb/dropbear unchecked. Symbol deny-list + rootfs scan. S-M.
- MED USB debug link not adopted/cleaned across session restart; prepare failure continues; umtprd pid substring adoption → kill innocent group on pid reuse (UsbIo.cpp, Usb.cpp). M.
- MED Wireless Debugging trust boolean, stale-reply/roam races, BSSID spoofable (Debug.cpp:520-695). Bind to iface/BSSID root state. M.
- MED First-boot root-name symlink siblings S00base:365-425, D60firstboot:95-102,668 (INDEX_PENDING printf> without link check; format games partition type+name only; seed failure still retypes). Shared root-name helper, O_EXCL/no-follow. M.
- LOW-MED Archive extraction no size cap, symlink output, first-basename wins (archive.rs:141-190). S.
- LOW fastboot from PATH, unlock cwd "."; driver hashes self-referential (mitigated MS-signed); D60 mkdir lock stale; sfdisk comma parse unverified.
- Duplication: credential policy ×4; integrity markers ×3; GPT/exFAT probe Rust/shell/Python/genimage; atomic-write ×5 inconsistent; root-name protection per script; settings keys ×4; build-prop parsing ×3; fake/real engine parity in result shapes.
- Type-C role switching not built: Cap keys off unpublished sys.thimsy.usb.typec, CONFIG_TYPEC off. Honest absence, parity-14 half unimplemented.
- Positives: sdcard GPT/whole-disk/serial/O_EXCL/hash-before-erase/readback; flash protected NV/backup gate; SSH gate fail-closed; D60 power-cut state machine; driver elevation; app confirmation pinning/cancel.

## 4. Emulator integration / config

- HIGH Joey64 romseed dead (above). S.
- MED Joey64 sharp-bilinear outside launch provision root /storage/.config vs .local/share (HotkeyPaths.cpp:44; joey64.json:10); first game may miss, once-rule may overwrite user choice later. Derive roots from config.home. S-M.
- MED Session reads user definitions before image, Nano opposite (Launch.cpp:159,896 vs NanoEmuDefs.h:175): imported pack can break RA launches / shadow app as browser. Shipped-first + shared duplicate rule; session reimplements def semantics raw JSON. M.
- MED Yaba Button Map reader vs frontend keymap disagree (yaba_linux_config.h:172,228 vs NanoButtonMapReaders.cpp:4567,4590); defaults duplicated ×3. Shared table; SeedlessDS does it right. M.
- MED Yaba XDG_CONFIG_HOME drift vs hardcoded /storage/.config everywhere else + env passthrough; pads enumerated once, no hotplug, always 2 ports; cart file per-type; bios path unsanitised. M.
- MED-LOW RetroArch core defs dead launch entries ×6 duplicated (Launcher.cpp:1118 searches frontend only). Make real or strip+enforce. S-M.
- LOW-MED ButtonMap paths partial definition migration, hardcoded yaba/seedless/joey constants (ButtonMapPaths.cpp:196ff). Derive from configHome. S.
- LOW-MED Global core-options readers not routed through coreOptFor (NanoButtonMapReaders.cpp:1187; NanoArcadeRemap.cpp:463). S.
- LOW Quick Resume one-shot consumed before launch known good (Launcher.cpp:488,686,702). Peek, clear when queued. S.
- LOW Keep Running substring neverKept vs UI drastic condition disagree (pkg_list.h:60; PS3Menu.cpp:14380). One shared predicate. S.
- LOW BFI parse permissive/narrower than Android (bfi.c:9,25: 0.2junk, inf→1, mode=re→ctm). Strict parse. S.
- LOW Merged Linux hotkey profiles carry dead Android pause:appctl. Drop in merge, extend leak test. S.
- Verified good: sharp-bilinear once-rules consistent; SeedlessDS model integration; orientation single resolver/no double-turn; def validation (LD_PRELOAD, argv0, placeholders, safe mode); KeepRunning/QR caps identical Nano/session.

## 5. Settings / persistence / systems / browser / sounds / screenshot

- HIGH Screenshot SIGBUS (above) + unbounded detached writers, same-second overwrite, 0664, no dir fsync, localtime unchecked. S-M.
- HIGH Systems/categories reseed-overwrite (above). S-M.
- HIGH ConfigStore races (above) + uncapped value-file read. M.
- MED Settings write failure discarded, UI cache lies (SettingsTree.cpp:1096-1281; PS3 chooser; firmware always success). Return+only cache on success. M.
- MED Duplicated setting definitions divergent defaults/encodings: 408 rows, 327 keys; rgb.scale_with_brightness tree false vs PS3 1, readers disagree; ui_night_mode opposite; fan_mode; true/false vs 1/0 forever. One shared table — highest leverage here. M-L.
- MED Dispatcher bypassed: 691 property_set sites; fragment registry aliasing/prefix gaps (shares.inc exposes credential subkeys). Ratchet + tighten rowProblem. M.
- MED Persist parse drops unknown data on rewrite; seeded defaults indistinguishable from user choices, never updated, clearing can't persist (config.cpp:58-86; thimsy-prop.cpp:513-540). Preserve unknown, defaults layer. M.
- MED Systems/categories mtime-only stamp, whole-file LWW, fixed .tmp O_TRUNC symlink-follow categories save, save failure ignored, unknown IDs/fields dropped, version written never read, scraper secrets plaintext in 0644 file, index-based row identity, label-path hide IDs. M.
- MED Settings refresh detached threads no generation/lifetime (SettingsTree.cpp:1153-1172); Android settings get truncates 256B. S-M.
- MED Browser URL intent non-atomic 0666 O_TRUNC symlink, torn write returns true, shared file; ftp:// Android vs Linux divergence; cog-start XDG trust, no --, sandbox varies. M.
- MED Cog tabs: save not on mutation, hand JSON parser steals next tab title, no scheme validation on restore, low-mem truncation deletes 7 tabs permanently, scroll stale/UB cast. Real JSON parser, save on mutation. M.
- MED Monitor modes write-failure blindness defeats crash-settle; absent vs unreadable conflated; fixed tmp; running marker races; 32-bit EDID prefix collision. M.
- MED Airplane persisted vs radios diverge across crash/processes; no boot reconciliation; remembered-state check-then-set per-process only. M.
- LOW Sounds boolean parsers ×3 divergent defaults; aplay no dedup; lock sound blocks 900ms intentional. Audio route default ×3. Heal monotonicity. Host fake divergence. BrowserMode candidate refuted.
- Positives: Linux dispatcher fail-closed/cap-gated; persist flock+atomic+fsync; systems PID temp O_NOFOLLOW; browser scheme validation; screenshot O_EXCL temps; monitor holder shared; anti-lockout; Capabilities CAS.

## 6. Tests / CI / build

- HIGH Image path untested: 10 daemon CMakeLists + shaderc + yaba "written, not run", 83 Buildroot packages, linux/tests/run.sh "Nothing here runs Buildroot". Source-list drift Makefile vs CMake. Daemon CMake CI job or generated lists. S-M.
- HIGH Firmware never compiled in CI (test_firmware_is_never_compiled); Clang/bionic/-O3/ThinLTO unapproximated; fuzzers/Java AOSP-only. Clang syntax pass + fuzzer smoke. M.
- HIGH Silent skips green: SKIP exit 0 (host Makefile:235, nano CMake:659,686); Esde ziparchive tests skip forever both paths; GL/shaderc/overlay/plane/ALSA skips. Fail SKIP under GITHUB_ACTIONS, assert counts. S.
- HIGH 24 E2E scenarios not in CI; slow mode not in CI. Scenarios job, fail loudly no userns. S-M.
- MED Triple unit execution per CI run, 120-min serial job, -j1 cxx. Build both, run once; parallel jobs. S-M.
- MED CI trigger gaps: stacked PR green = base code; pin check paths miss new workflows; installer PR paths omit pactool/lptool; no if:always masking. S.
- MED Patch series 15 parts/400k lines/22MB duplicating nano 36MB, split by size; merge drivers per-clone only, web merges/fresh clones lack them. Bootstrap check; consider generate-at-import. M.
- MED Linux silent-success stubs unbudgeted (Apps/ControlCenter/Keyboards/SetupInstall no-ops; dropped-file stub symbols DrasticRunner 114, LibretroRunner 26) vs 405 header budget. Shrink-only ratchet. S.
- MED Daemon io untested, every test links everything (build time, masks deps). Coverage/symbol report, per-test subsets. M.
- LOW Stale "no CMake" comments; two gtest stand-ins vs real CI gtest; Gradle Android/dolphin unbuilt, Rust stable unpinned + clippy -D warnings; no aarch64/Clang/coverage; apt unpinned, GammaOS fetch uncached.
- Credit: ASan/UBSan, -Werror, SHA-pinned actions, read-only tokens, pinned base, ratchets. Volume/rigor enormous vs nano-144; gate coverage is the issue.

## Gaps in this review
No device, no Buildroot/AOSP build, no full test suite. Unverified: persist-prop write ACLs (game-uid store access — affects padd tap sibling + F2 severity), /data backing FS timestamp granularity, screenshot writer UID, PAC/LP internals, MTP internals, Nano wizard beyond seam, macOS card path, pause-target reachability, ui_night_mode reader, monitor policy parse details.
