# Adversarial review: `nano/NanoButtonMapReaders.cpp`

Reviewed 2026-12-22 at queue base `373eaef6` (4,690 lines). Current
`linux-next` (`8fabee35`) changes this file +28/−6: `settingsUnread`
treatment added for DraStic cfg, Mupen64Plus Linux cfg, and YabaSanshiro2
Linux keymap, plus Yaba SDL-name validation — that fixes the
DraStic/Mupen/Yaba-Linux instances of finding 6 below; the rest stand.
PR #164 (`remove/drastic-runner`, unmerged) deletes the drastic-nano
reader (~88 lines here); findings touching it are marked. Review only,
no fixes. Deduped against PR #160's earlier reports (incl. the
`NanoButtonMapReaders_test.cpp` review): only new or materially
extended issues are listed.

## What it is / architecture verdict

18 emulator config readers behind `readEmulator()` (`:4662-4687`),
feeding the Button Map panel. `[core]` shared, zero `#if`, host-tested;
platform differences arrive as data (`ReaderPaths`, empty = Android).
That seam is half-finished: it externalises *where files are*, but
*which format / input space* is re-decided inside each reader,
inconsistently — by `sdlPads` bool + path fallback (ScummVM, SeedlessDS,
PPSSPP, Flycast), by path-nonempty alone (Yaba, DraStic, M64), by
untrusted config string (RetroArch driver, finding 5), or not at all
(Android-only readers with hard-coded `/data/data/...` in core, e.g.
hakuX `:4114`, unreachable on Linux only because no Linux profile names
them). The invariant (firmware fills nothing, Linux fills everything)
holds today, so this is fragility: a partially-filled `ReaderPaths`
silently mixes Android paths with SDL inputs. No platform enum or
validation catches it.

Size is defensible (RetroArch + Dolphin are ~half the file; the other
16 readers are 60–250 lines each with good locality), but duplication
is the tax: SDL-name tables re-derived in SeedlessDS/Yaba/ScummVM,
defaults written twice (Android codes + SDL variant), 15
`settingsUnreadResult` sites yet several readers inventing their own
unread/malformed handling (finding 6), hand-synced table pairs
(`m64Anchor` vs `kNames`, `dsAnchor/dsHotkey` vs `kDrasticSlots`,
Flycast defaults ×2 vs `flycastAction` — Z/C have defaults but no
action entry, so mapping-file rows for them can never appear). Header
exposes all 18 readers + 11 helpers though production uses only
`readEmulator` (and `pspDiscId`): test-driven API surface. Adding an
emulator touches `ReaderPaths`, Linux `pathsFor`, header, dispatch
string, hotkey profile, two default tables, tests — no registry.

The recurring defect class is **byte caps without work caps**: every
read is size-bounded (header claim, `NanoButtonMapReaders.h:20`), but
collection counts, DOM nodes, chords, and per-row inputs are not, and
`build()` runs synchronously on the UI thread
(`NanoMenuButtonMap.cpp:288`). A crafted/corrupt app config freezes or
OOMs the privileged UI on merely opening the map. One central fix
(per-row input cap in `addIn`/`bindFor`, node budget in `njson`,
chord cap per bind) kills most of findings 1–3 for all 18 readers.

## Findings

### Medium — untrusted-config DoS of the privileged UI (no work caps)

1. **PPSSPP chords uncapped, quadratic row building** (`:1379-1398`,
   consumed `NanoButtonMap.cpp:1144-1155`). `split()` caps 4,096 parts
   per level but chords-per-bind and parts-per-chord are unbounded in
   aggregate. A 16 MiB `controls.ini` with one line of 4,096 chords ×
   ~640 parts retains ~2.6M `Input`s (~125 MB) and `makeRows` rebuilds
   `row.keys` by repeated concatenation: ~20 GB memcpy. Even the 1 MiB
   per-game ini gives ~1.3 GB copying. Hotkeys (`:1565-1575`) same
   shape. Dolphin caps expressions at 128 tokens (`:1609`); PPSSPP has
   no equivalent.
2. **JSON DOM amplification** (hakuX `:4115-4119`, Joey64 `:4279,4320`,
   Yaba Android `:4612`, WatermelonDS `:3085-3138`). 16 MiB accepted
   into `njson` DOM with no node budget: `Value` is 96 B, so
   `[0,0,…]` at 16 MiB is ~8.4M values ≈ 800 MB before shape checks
   reject it. WatermelonDS additionally never caps/dedupes chords
   (`keysTaken` gates only single inputs): ~260k minimal chord entries
   fit in 16 MiB, each accumulating, then quadratic `row.keys` copying
   with no `clipText` on that path.
3. **Quadratic `addIn` dedupe / rescans** (`addIn` `:283-286` linear):
   hakuX bind arrays (`:4172-4184`) and Joey64 `extra` (`:4379-4383`)
   — ~1M distinct `k<n>` strings in <10 MB → ~5×10¹¹ comparisons;
   Azahar legacy prefs (`:2579-2596`) — 100k tags mapping to one bind
   → ~5×10⁹ comparisons; Dolphin IMU row (`:2422-2428`) iterates every
   `IMU*` key, 20k distinct expressions → ~2×10⁸ string compares;
   ScummVM 4,096 unknown ~4 KB shared-prefix tokens → tens of GB
   memcmp; Mupen64Plus `m64Inputs` (`:3674-3735`) — unclosed `key(`
   rescans to end per occurrence (~10¹¹ bytes from a 1 MiB value) and
   ~90k distinct `key(k<n>)` → ~4×10⁹ comparisons.

### Medium-low

4. **Config-controlled directories = unconfined root read**
   (`rawPath/fullPath:88-115`, `readAppFile:420-425`). Any absolute
   path passes; only a symlinked/missing app folder is refused, not
   other apps' folders or system dirs. RetroArch cfg chooses roots
   (`rgui_config_directory:1090`, `joypad_autoconfig_dir:1116`,
   `input_remapping_directory:1143`, `savefile_directory:838`);
   Flycast `Dreamcast.MappingsPath` likewise (`:2769-2785,2840-2852`).
   A card `retroarch.cfg`/`emu.cfg` pointing at
   `/data/data/<other-app>/…` makes the root reader enumerate/read
   there and display filenames + bind values — a narrow oracle
   (filename constrained, symlinks/`..` rejected component-wise), but
   it contradicts the header's "apps' own files". Fix: allowlist roots;
   refuse other packages' `/data/data/<pkg>` and `/dev,/proc,/sys`.
5. **RetroArch switches ignored; cfg wins over launch-effective seam**
   (`:1112-1146`). `input_autodetect_enable`,
   `input_remap_binds_enable`, `input_remap_sort_by_controller_enable`
   never read; no built-in "Android Gamepad" autoconfig fallback.
   On Linux the launcher forces `input_joypad_driver=udev` +
   autodetect every launch, and the seam wins for autoconfig dir, but
   driver is cfg-first: a cfg carrying `input_joypad_driver="android"`
   (copied from Android) makes the reader interpret binds as Android
   keycodes and scan `android/` profiles while RA runs udev. Any
   garbage non-`android` string switches input space — platform
   selection by untrusted config. Fix: seam carries launch-effective
   driver/autodetect and wins.
6. **Malformed/unreadable taxonomy contradicts the file's own
   principle** (`settingsUnreadResult:458-466`: unread settings must
   never show defaults as the player's). Only unreadable triggers it;
   parse/shape failure and secondary files diverge: SeedlessDS labels
   garbled XML `kConfig` over defaults (`:4051-4055`); hakuX garbled
   silently defaults; Joey64 wrong-shape JSON bypasses its mid-write
   guard, garbled per-game silently falls back to All-games; ScummVM
   claims `kConfig` for empty `[keymapper]`; WatermelonDS corrupt JSON
   defaults with no note; Vita3K multi-line flow list → identity binds
   labelled `kConfig`; ARMSX2/DraStic malformed prefs XML → seed values
   labelled `kConfig`. Secondary files silently fall back everywhere:
   PPSSPP per-game ini >1 MiB, Dolphin GameSettings/profiles >256 KiB
   (cheat sections plausibly exceed it, losing `WiimoteProfile1`),
   RA override/`.opt`/autoconfig/MAME caps, and worst, an oversized
   game `.rmp` falls through to folder/core remap and the note names
   that file as in effect (`:1152-1168`). `parseCfg/parseIni` silently
   truncate past 20,000 lines. (Fixed on current linux-next for
   DraStic cfg / Mupen cfg / Yaba-Linux keymap only.) Fix: one
   tri-state loader (missing / unread / ok) + parse-validity, reused.
7. **Autoconfig/`filesIn` scans unbounded** (`raAutoconfig:723-763`,
   `filesIn:3457-3479`). Caps count only suffix-matching names; a
   folder with millions of non-matching entries is walked in full,
   per map open, synchronously. RA reads+parses up to ~2,001 × 64 KB
   profiles per subdir even when pad identity is unknown (nothing can
   be picked) or all binds pinned. Truncation is filesystem-order, so
   the real profile can be silently excluded; `filesIn` cap-before-sort
   makes "first `.gptk`" readdir-first, and a non-regular `a.gptk`
   (dir/symlink) is chosen, rejected, and a valid `b.gptk` never tried.
8. **`readAt/readSmallFile` follow intermediate symlinks**
   (`:137-165`), unlike `readAppFile`'s component-wise `O_NOFOLLOW`
   walk. Consumer `pspDiscId` (romPath card-controlled) and
   `settingsUnread` lstat. Bounded impact, contradicts `.h:20`
   "no link is followed". `fileMd5` (`:3600-3616`) same class plus:
   128 MiB ROM rehashed synchronously every rebuild, read
   error/truncation silently returns prefix digest (wrong per-game
   prefs), size cap checked once but read loop unbounded if file grows.

### Low

9. Dolphin GC-pad view ignores the pad's `Device` (`:2455-2466`):
   another pad's binds shown as this pad's, no "Bound to …" note —
   exactly what `dolphinDevice` exists to prevent.
10. `dolphinExpression` partial mutation (`:1822-1850`): guard-only
    alternative appends raw expression *plus* earlier alternatives;
    unknown names silently dropped → keyboard/other-device binds read
    as "not mapped".
11. Azahar accepts out-of-range host codes/axes (`code:-1`,
    `axis:-999`) and reports `kConfig` (`:2512-2519,2586-2615`);
    PPSSPP/Dolphin range-check, Azahar doesn't. Flycast Android resolve
    likewise accepts arbitrary codes where Linux bounds-checks.
12. Disc ID trusted without GC/Wii magic (`:2211-2227`): alphanumeric
    header of a non-disc file selects another game's
    `GameSettings/<id>.ini`/labels. `.m3u` `../Game.iso` never
    identified (`..` rejected — security-correct, silently wrong).
13. PortMaster picks wrong `.gptk` (`:3501-3542`): first `.gptk`
    substring on any line wins; subdir/absolute paths reduced to
    basename; `foo.gptk.bak` truncated; `GAMEDIR` reduced to last
    component, last assignment wins even in conditionals; unreadable
    named file silently substitutes another port's mapping labelled
    `kConfig`. Its action name is also the one unclipped untrusted
    string reaching a row (`gptkAction:3427-3448` → `consoleName`,
    ~64 KiB, layout wrap non-linear in length).
14. Parser leniency, wrong-but-confident: `yamlIntList` block `-1`
    parses as `+1`, first `controller-binds:` anywhere wins, `key :`
    missed; Flycast analog sign is "`-` unless exactly `+`", malformed
    `bindN` drops all later binds silently; Mupen CoreEvents ignores
    joystick index (`J1B9` shown as this pad's); WatermelonDS Hinge
    chord dropped; Flycast arcade set misses `naomi2`/`naomigd`
    (catalogue systems — verify Linux definition) and forces
    `console=dreamcast` for arcade; analog-dpad modes 2–5 ignored,
    mode 1 suppressed without plan's "(digital games only)" note;
    `pspDiscId` SFO key prefix-match (`DISC_IDFOO`, truncated `DISC_I`)
    and 32-bit offset wrap; `parsePrefs` parses prefs inside XML
    comments, CDATA literal, numeric entities undecoded.
15. hakuX menu hotkey only in defaults branch (`:4166` vs profile
    return `:4170-4185`) — profile users lose the row if Mode-opens-menu
    is fixed. Joey64 unlisted per-game override merges `extra` instead
    of replacing (`:4372-4407`), stale All-games inputs shown.
16. Helper divergence: `readAppFile/readAt` break on `EINTR` where
    `nanobios::appFileRead` retries; `cfgValue/iniValue` reparse up to
    16 MB per lookup (called twice on RA cfg); `dirOf("/file")==""`
    makes root files unreadable; `parseInt` overflow acceptance on
    32-bit-`long` builds (aarch64 unaffected).

## Checked and cleared

`readAppFile` discipline (component `O_NOFOLLOW`, regular-file + size
cap, short-read = failure, TOCTOU-safe); `throughMoveLinks`
card-`emulator_config`-only, 4-hop, fail-closed; `safeName`/`safePath`
on composed paths; Dolphin expression parser caps (128 tokens, depth
≤16); GCZ parsing (no zip-bomb, offsets checked); profile/disc-id
filename sanitisation; PPSSPP device/code ranges; bind/axis/hat
clamping in RA; `addHotkeyAlts` cap; notes clipped to 120 chars in
`build()`; no writes/exec/format-strings; `bindFor` pointers never held
across another `bindFor` in this file; Joey64 `joey64SafeName` path
neutralisation and unreadable-`all.json` → `kUnknown`; SeedlessDS
profile clamp/first-wins; Yaba duplicate-key and NaN/range guards;
dispatch exact-match, unknown id → `kUnknown`.

## Refactors, leverage order

1. Central work caps: `njson` node budget, per-row input cap in
   `addIn`/`bindFor`, chord cap per bind — kills findings 1–3 for all
   readers at once.
2. Tri-state settings loader (missing/unread/ok + parse validity)
   replacing 15+ hand-rolled branches — kills finding 6 class.
3. Root allowlist for config-chosen directories (finding 4) + seam
   carries launch-effective driver/autodetect (finding 5).
4. Explicit platform/format field in `ReaderPaths`, validated at fill
   time, replacing empty-string discrimination.
5. One SDL element table (name ↔ `Sdl` ↔ Android code) shared by
   ScummVM/Yaba/SeedlessDS/PortMaster; defaults expressed once.
6. Split TU by family (RetroArch / Dolphin / standalones) only if
   build-list churn is acceptable — lowest leverage; locality is good.

Gaps: no device/host run, no code executed, no crafted-config PoC
(sizes computed from caps/struct sizes), dedupe by report text.
