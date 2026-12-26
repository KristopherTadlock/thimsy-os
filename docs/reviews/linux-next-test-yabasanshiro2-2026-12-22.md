# Adversarial review: `tests/unit/test_yabasanshiro2.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,290 lines). Current linux-next
`54a8247f` changes it +112/−9 (THIMSY_BUILD 7→8, patch 0012 stand-in test;
added-apps still pins the complete thimsy7 line, so mirroring build 8
forces a test edit — but Linux ships build 8/0012 via the archive while
Android ships thimsy7, and no test asserts that divergence is intended).
PR #164 (`remove/drastic-runner`, `af0ddc04`) touches neither this file
nor any Yaba subject. No finding below is fixed by the delta; the 0012
test follows the same isolated stand-in pattern as finding 1.

Run evidence: `YabaSanshiro2CustomShader + YabaSanshiro2EveryGame` —
20 ran, OK, 2 skipped (glslang, real source; finding 3).

Deduped against PR #160: generic silent-skip / substring-pin themes are
already documented; below are the concrete instances in this file, plus
what is specific to the YabaSanshiro2 build subjects. Covered elsewhere
and not re-raised: Android launch argv and Pro exclusion
(`test_saturn_emulators.py`, `NanoAppLaunch_test.cpp`), BIOS catalog/
worker, buttonmap readers, Linux emulator def and recipe
(`test_emulator_defs.py`, `test_packages.py`), shader provision parity
(`test_hotkey_profiles.py`), Linux config parsing
(`test_yabasanshiro2_linux.py`).

## Architecture verdict

Two products share the subjects: the Android APK
(`tools/yabasanshiro2/{build.sh,Dockerfile,manifest.py}` + patches
0001–0011, manually built in Docker, mirrored, pinned in
`mods/added-apps.txt`) and the Linux standalone (Buildroot package
applies the whole series to the same tarball, SDL frontend in
`tools/yabasanshiro2/linux/`). This file is well above average for a
pin suite: executed stand-in tests with refusal/atomicity/CRLF checks
for 0005/0007/0009/0010/0011, expression-pinned Python models for the
0009 limiter/Vulkan present logic, and a host-compiled ASan/UBSan
preset-parser test with exact output strings. The false confidence
concentrates at the composition boundary: the series is never applied
as a series, the shipped Kotlin/C++/GL/XML is never compiled, `build.sh`
is never run, and the two strongest checks skip wherever `/root`
fixtures don't exist — which includes CI. No CI job builds the APK,
the Buildroot package, or runs on device.

## High

### 1. The patch series is never applied, in order, to anything

Production applies 0001→0011 in series order. Tests execute patches
only in isolation against hand-written anchor fragments: 0005 alone
(`:181`), 0007 alone on a fake F6 snippet (`:293`), 0005+0009
(`:644-662`, skipping 0006/0007/0008, which precede 0009 and edit the
same `yui.cpp`/`Yabause.kt`), 0010 on invented minima (`:929-1077`),
0011 on two files (`:2153`). Never executed anywhere: 0001–0004 (only
`set -euo pipefail` + an `assert |exit 1` regex a comment satisfies,
`:136-141`), 0006, 0008 (finding 2). Real interactions are untested:
0007 edits inside 0005's `thimsyToggleFastForward`, which 0009 then
deletes wholesale; 0006 rewrites `g_msg` handling in the `yui.cpp`
where 0009 anchors; 0010's anchor uniqueness/context in the real tree
after 0001–0009 (other `setFilter` call sites that don't send the
custom path first) is unknown. Drift between patches — the exact
failure series order creates — passes everything and fails only at
manual APK/Linux build time, or worse, an anchor matches a different
site than intended. At `54a8247f` this worsens: 0012 "applies after
0005/0007/0009/0010" per the series notes, but its test applies it
alone. Highest-value fix: one CI test applying the full series in
order to a fixture tree (or the pinned tarball).

### 2. Nothing compiles the shipped code except `crt_preset.c`; `build.sh` never runs

The ~531-line `CUSTOM_GL` appended to `crt_gl.c`,
`ThimsyShaderPreference.kt`, the `Yabause.kt`/`VideoFilter.kt` edits,
the `yui.cpp` JNI, and both preference XMLs are substring-checked
only. A syntax/type error, malformed XML, or missing
`R.string.thimsy_custom_shader_title/none/summary_none/missing` (only
`video_filter_custom` is asserted, `:1177`) passes every test; only
the Docker APK build catches it. Likewise `build.sh` is never run or
simulated: series-name traversal guard, `fetch_rev`, SOURCE_DIR diff
guard, patch loop, corresponding-source tarball, CMake ABI/API
options, Gradle-wrapper check, and the post-build package/version/
activity/native-lib checks (`build.sh:190-198`) can all be deleted
green. `manifest.py` gets only `ast.parse` (`:143-145`), never
executed (contrast the dolphin/hakux manifest tests).
`mirror-cmake-deps.sh` is read by no test at all, and its default
output name still says `thimsy1` — running it arg-less for build 7/8
produces a misnamed deps archive. The Linux frontend `main.cpp`
(496 lines) is compiled by no test either: argv handling, XDG
config-home override (can diverge from the def's BIOS/config paths),
BIOS path join/traversal, save/load-newest + auto-save on exit,
F2/F4/F6/F8 dispatch, and init ordering are untested production paths
(the sibling compiles only the config header).

### 3. The two strongest checks skip silently in CI and fresh checkouts

`test_converted_shaders_compile_with_glslang` (`:1348-1360`) skips
without `glslangValidator`/`THIMSY_GLSLANG`/`/root/yshader`; the
host-tests apt list has no glslang-tools, so it always skips in CI.
`test_applies_to_the_real_source` (`:2214-2220`) skips without
`/root/ysrc55`/`THIMSY_YABA_SRC` — always in CI. Green therefore means
neither converted-shader compilability nor 0011's real anchors /
`MAX_FREE_GAMES` audit ran, with no signal distinguishing it. 0010
has no real-source test at all, skippable or otherwise.

## Medium

### 4. 0006, the concurrency patch, is text-pinned and never executed

`test_slot_fix_gives_answered_requests_their_own_slot` (`:259-279`)
asserts substrings in `0006-one-render-request-at-a-time.sh` but not
the load-bearing lines: the `while (s_req != MSG_NONE)`
wait-for-free-slot, screenshot's `s_status = -1` reordering, ticket
assignment under lock, broadcast/unlock order, or which mutex
`s_replyDone++` runs under. Name-presence checks pass even if the
per-caller transform breaks for one caller. No second-run refusal,
refused-source, or CRLF check — all of which 0005/0009 have. This is
the highest-risk patch in the file (lost save / caller waits forever)
with the weakest test form. Same pattern, lower stakes: 0008
square-screen (`:347-355`) pins two fragments, not the outer `wrate`
condition, target file, or that `replace(old, new)` is what runs;
0001's jcenter/sonatype drop (supply-chain), 0004's ad app ID (app
dies at start if wrong) are likewise unexecuted.

### 5. Cross-file pins are format-only; shipped-APK lag is undetectable

`YABA_SHA256` is any 64 hex (`:58`); nothing compares it to
`linux/package/yabasanshiro2/extra-downloads.hash` — change one and
both suites pass while Linux and Android build different sources.
`YABA_VERSION`/`THIMSY_BUILD` vs the Linux mk/Config.in/def notes,
the libchdr rev (three copies: `build.sh:52`, mk, mirror script),
and the libpng sha256 (two copies) have no equality test; submodule
tags are ignored (`_tag`, `:65`). Editing any patch without bumping
`THIMSY_BUILD`, rebuilding, re-signing, and updating added-apps
passes everything — the installed APK silently lags the patches the
tests just "verified" (the `54a8247f` build-8/thimsy7 split proves
the lag is a real state; there it is at least encoded). Signing is
substring-deep (`:85-90`): alias/password wiring, `apksigner verify`
asserting v2 + throwaway DN, and any cert tie to the added-apps pin
are unpinned; a key path via variable indirection passes. The
added-apps `sha256` itself is format-only (`:80`) — inherent, but a
wrong value fails only at image-build download, not CI.

### 6. Substring pins don't prove reachability, arguments, or values

Concrete mutations that pass: `setCustomShader("")` in
`readPreferences` (the `getStringSafe` assert at `:1204` is
anywhere-in-slice, not the argument); either send placed after
`return`/`if(false)` (order by first `index`); JNI export losing
`extern "C" JNIEXPORT JNICALL` (only the name line pinned, `:1211` —
runtime `UnsatisfiedLinkError`); refusal log strings in dead code
with a wrong fallback return (`:1248-1258` counts
`crt_custom_built = -1;`, never asserts the return); setter
early-returning before `crt_custom_gen++` or writing the path
outside the mutex (`:1260-1268`). Value holes: `AA_CRT_CUSTOM = 99`
passes (enum position checked, explicit values aren't);
`VULKAN_VALUES` pinned as text but its use isn't — offering Custom
on Vulkan passes; raising `kShaders` to include custom passes
(`:1270-1288`). Per-frame GL behaviour is essentially unasserted: a
helper called per frame doing uniform lookups passes the
"no lookups per frame" ban; cut-rect, texture units, FBO/viewport/
blend restore, `MAX_FILES=2000`/`MAX_DEPTH=6`, sort comparator, and
scan wiring are unpinned (`:1218-1246, 1306-1316`).

### 7. FF/limiter/Vulkan models are unverified transcriptions

`test_model_is_the_patch` (`:838-847`) pins five expression strings
from 0009. Everything else is unpinned: `Limiter.vblank_out` skip
rules (`:505-520`; stand-in bodies are empty braces), second-reset/
target/sleep arithmetic, and `VulkanPresent`'s assumption that the
core maps mode 0→FIFO else MAILBOX with rebuild-on-change (no
VIDVulkan code in any stand-in). Only NTSC 60 Hz and
`frameLimitShift=0` are modelled; PAL 50 Hz and Double-mode shift —
both handled in production — are untested, so "never skips whatever
the vsync phase" (`:849`) is proven for one configuration of an
invented model. `test_fast_forward_draw_pattern` hand-sets
`last_draw`, bypassing the production transition reset. Titles
overclaim: `:740/751/819` are text-pin tests, and "every way out"
enumerates only exits the stand-in author included. The model tests
are not vacuous — upstream-contrast assertions prove the harness can
produce skips — but they prove properties of transcriptions whose
upstream half is nowhere pinned.

### 8. Hotkey/game-code guards and 0011 behaviour are inferred, not exercised

Profile test (`:159-172`) doesn't check `thimsyIsHotkey` membership
or `ACTION_DOWN && repeatCount == 0` — dropping F8 from the set, or
acting on key-up/repeat (held F2 re-saving), passes. Save/load test
(`:238-249`) pins thread/busy fragments; the exit path is asserted
only via `onNavigationItemSelected(item)` presence, and if
`savestate`/`loadstate` throws in the thread, `thimsyStateBusy`
never resets and hotkeys + pending exit wedge — invisible here.
Game-code test (`:293-345`) doesn't assert the `gameCode == null`
guard, `path.lowercase()` (uppercase `.CHD` falls to the ISO
reader), or the exception→null catch; no refused-source test for
0007. For 0011 (`:2134-2247`), nothing asserts `hasNoLimit` is
actually consulted by `lockedCount`/launcher/disc-swap — a dead
`hasNoLimit` passes; the real-source `MAX_FREE_GAMES` audit scans
only `.kt/.java` under `app/src/main`, line-by-line, missing
multi-line arithmetic, `.plus(1)`, `Array(MAX_FREE_GAMES)`
allocation, and other modules/native/XML.

### 9. glslang and preset-host gaps, when they run

The glslang test compiles `.vert`/`.frag` separately, never links —
cross-stage varying/uniform mismatch, precisely what `vary.slang`
exists to prove, passes; `extif.slang`, the reference preset, and
standalone shaders are uncompiled; which prefix (desktop vs
`_OGLES3_`) `crt_gl.c` selects is unasserted (`:1348-1394`). The
host preset test never exercises `float_framebufferN`,
`srgb_framebufferN`, or `mipmap_inputN` keys, `OriginalSize`,
sampler-vs-non-sampler kind mismatch (ignoring `is_sampler` passes),
`idx` on unsupported/unknown, pass-size rounding for zero/huge
scales, include cycles beyond self-reference, or
`MAX_TEXT`/`MAX_KEYS` limits (`:1412-2087`).

## Medium-low / low

- Download/host/image pins: `http://` to an allowed host passes;
  concatenated URLs evade; apt and `platform-tools` unpinned;
  `sha256sum -c`/`sdkmanager --licenses` are substrings (the latter
  matches a comment); cmdline-tools SHA1 format checked but not its
  use; `NDK_VERSION` and `platforms;android-36` unpinned;
  `test_toolchain_matches_the_project` claims to check `manifest.py`
  and never reads it (`:92-115`). Allowlist reads only
  build.sh+Dockerfile — patch/mirror-script hosts unchecked.
- Subprocess hygiene: patch executions use raw `subprocess.run` with
  no timeout and inherited environment, bypassing `util.run`'s
  timeout/process-group kill; `BASH_ENV`/`PYTHONPATH` leak in.
  `YabaSanshiro2FastForward.setUp` skips the pure-model tests too
  when bash/python3 are missing, though they need neither.
  Refused-source test (`:683-710`) checks only `vdp2.h` unchanged,
  not the other four files 0009 could have written.
- Sanitizer fallback is silent (`:1318-1337`): if the ASan/UBSan
  compile fails with "sanitize/libasan/libubsan" anywhere in stderr,
  it recompiles without sanitizers and passes — memory errors in
  `crt_preset.c` go undetected exactly where sanitizers are broken.
- `var()` (`:25`) reads the first `^NAME=` match; a later override
  in build.sh would make tests verify a value production doesn't
  use. Docs pins are presence-only (swapped F2/F4 in docs passes);
  brittle historical substrings will false-fail on correct updates.

## Checked and cleared

Series completeness (names == sorted directory, numbering,
uniqueness) is strong; the added-apps parser faithfully mirrors
`mods/40-added-apps.sh`; submodule paths/https/full revs exact, and
production `fetch_rev` verifies `HEAD == rev`. 0005/0009 execution
tests check CRLF-only output, hook placement, both frame-limit
resets, second-run and anchorless refusal. 0010/0011 patch atomicity
for sampled mutations and byte-identical files after refusal. The
preset host test core is genuinely concrete: multi-pass
sizes/aliases/override precedence, reference order, refusals with
reasons, exact conversion output strings, prefix exactness; `CHECK`
failures propagate to the exit code. No tautologies in the C host
test; Python asserts are weak in the ways above rather than vacuous.

## Refactors, in leverage order

1. One CI test applying the full series in order to a fixture tree
   (or the pinned tarball), covering 0001–0004/0006/0008 execution
   and patch interactions; provision glslang + real source in CI or
   fail-not-skip.
2. Compile the generated Kotlin/C++/GL/XML (or a syntax/typecheck
   step) and run `build.sh`'s checks against a fake tree;
   execute `manifest.py`; tie `mirror-cmake-deps.sh` pins to
   `build.sh`.
3. Equality pins across Android/Linux/mirror copies (source hash,
   version/build, libchdr, libpng) and a patch-content→build-number
   tie so shipped-APK lag fails CI.
4. Reachability/argument-aware assertions (or AST checks) replacing
   first-`index` substring order; link glslang stages; pin model
   transcriptions to upstream or label them as models of the patch
   only, with PAL/Double configurations.

## Gaps

No device run, no Docker/Buildroot build, no APK built. Dedupe by
report text against PR #160.
