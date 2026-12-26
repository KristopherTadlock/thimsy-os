# Adversarial review: `nano/NanoMenuPS3EmuCatalog.cpp`

Reviewed at queue base `373eaef6` (1,073 lines). Current linux-next
`5567085d` changes it +24/−32: `emuAutoAddPick`'s default matching and
`emuDefaultFields` move into shared `nanosys::` helpers
(`imageDefaultPlayer`, `applyImageDefault`, the latter now also setting
`launchArgs`), and `gameEmuKey` delegates to
`nanolaunch::appVisiblePath` — none of the findings below is fixed by
that delta. PR #164 (`af0ddc04`) doesn't touch the file. Review only —
no fixes.

Deduped against prior reports: the generic `NanoMenu` god-object
coupling (NanoMenu.h review), add/remove mutating before
`saveSystemsConfig()` is known to have succeeded (NanoMenuPS3Folder
review — `applyEmulatorChoice` is another instance, cited not
re-raised), the known `{tags.*}` unfilled-placeholder players and
`DoubleCherryGB` capitalisation (documented in `NanoCatalog_test` /
TODO.md), and the documented Linux ES-DE label-import non-application.
Evidence: static review of the TU and its callers, plus Python probes
replicating the parser over the bundled data at base (107 platform
files, 752 players, 474 kept after the RetroArch filter). No build or
device run.

**Verdict:** the split of labour around the file is right — pure
helpers in `NanoSystemsHeal.h`/`NanoEsdeSystemName.h`, readiness asked
of the platform seam, launch-template handling in `NanoLaunch.cpp` —
but the TU itself is five subsystems on the god-object (Daijishou
catalog load, emulator picker, per-game picks file, image-default
store + launch fallback, ES-DE label resolution) with Android paths
hardcoded in a `[core]` file (Linux works via rootfs symlinks:
`/data` → persistent storage, `/system/etc` → image assets). Its
recurring weakness is identity and persistence being half-modelled:
catalog identity by display name/package, load-once caches with no
invalidation, and saves whose failure is invisible to callers. No
compiled test links this TU (see Medium 5).

## Medium-high

1. **Picker mutation races the background ROM scan.**
   `applyEmulatorChoice` (`:641-685`) runs on the render/input thread
   and mutates state the detached `bgScanThreadFunc` reads unlocked
   (`NanoMenuXmb.cpp:2904-2972`: `mXmbSystems[si]`, `sys.enabled`,
   `sys.scanInputsGen`, `sys.acceptExts`, `buildScanCandidates(sys)`).
   The add path `push_back`s into `mXmbSystems` (via
   `nano_makeUniqueSystem`, `NanoMenuPS3Folder.cpp:108-127`) — possible
   reallocation under the scan's references — and the edit path rewrites
   `acceptExts` (`:661`, via `applyEmuEntryToSystem:637`) and
   `enabled/scanned/scanInputsGen` (`gsEmulatorChosen:687-701`) as
   `std::string`/scalar writes racing scan reads. Sibling apply paths
   explicitly guard this (`gsAutoAddTick` `NanoMenuXmb.cpp:2093-2094`,
   `systemsHealTick:1711`, split-heal `:1897`); the picker dispatch
   (`NanoMenuPS3Menu.cpp:7012`, `QA_GAME_EMU_SET:7527-7533`) has no
   `mBgScanThreadRunning` guard anywhere. The guarded paths prove the
   intended rule; this TU's add path is one of the few input-driven
   `push_back`s that ignores it.

2. **Dev-override catalog shadows the bundled one all-or-nothing, and
   an empty catalog is re-parsed on every call.** `loadEmuCatalog`
   (`:85-166`): if `/data/system/nano_xmb/daijishou` contains *any*
   `.json` file, the bundled `/system/etc/nano_xmb/daijishou` set is
   never consulted (`:97-106` breaks on the first non-empty directory)
   — one stray/corrupt/partial file empties or truncates the catalog
   for the picker, auto-add, heal and catalog-first fallback. On Linux
   that path is writable persistent storage, so this is user-reachable,
   not just a dev feature; a partial load that yields any entries also
   latches for the process (`:86`), so missing platforms never come
   back. The inverse is worse: the cache guard is
   `if (!mEmuCatalog.empty()) return;`, so an empty result re-scans
   both directories and re-parses on *every* call — including
   `raCoreTakesM3u` (`NanoMenuXmb.cpp:4290`, per launch) and heal
   ticks — synchronously on the render thread. A successful first load
   is likewise ~511 KB / 107 JSON files parsed inline on first
   picker/heal/auto-add/launch use, with no preload.

3. **`setGameEmulators` reports success it didn't persist.**
   `saveGameEmulators` (`:771-803`) returns `void` and silently no-ops
   when `mGameEmusLoadErr` is set (unreadable or >4 MiB file,
   `:747-751`) or the write/rename fails — the `rename()` result at
   `:801` isn't even checked. `setGameEmulators` (`:817-859`)
   nonetheless mutates in-memory `mGameEmus` and rewrites Recently
   Played (`:839-858`). The pick shows as active this session, is
   recorded in recents, and vanishes on restart, leaving the recents
   entry naming an emulator the game file doesn't have. Same shape
   when the file lock can't be taken (`:826-828`): it proceeds anyway,
   and both Nano processes share one fixed tmp name
   (`kGameEmusPath + ".tmp"`, `:795`, opened `O_TRUNC` without
   `O_EXCL|O_NOFOLLOW`), so the unlocked fallback can interleave
   write/rename and tear the file — contrast `emuDefaultsSave:940`,
   which at least pid-suffixes its tmp. The lock-failure path is
   exactly when cross-process safety was the point
   (`NanoMenu.h:4383-4385`). Neither save fsyncs the directory after
   rename, so durability rests on the file fsync alone.

4. **Editing a system's emulator keeps the old emulator's extra
   arguments and, when the new entry has no extensions, its old
   extension list.** `applyEmuEntryToSystem` (`:615-639`) sets
   type/core/package/intent but never touches `launchArgs`, and
   `applyEmulatorChoice` doesn't clear it either — while every other
   emulator-switch path in the tree does, with the same comment
   ("the system's extra arguments belong to its own emulator",
   `:894`, `:985`, `:1018`; `NanoMenuXmb.cpp:1794,1980`). Extra args
   typed for one standalone/core are silently passed to its
   replacement. Extensions are the same shape: `:637-638` assigns
   `acceptExts` only when the extracted list is non-empty, so an entry
   whose regex yields nothing inherits the previous emulator's list
   (and the platform-regex fallback it would use is dead for 100% of
   the bundled data — see Medium 2).

## Medium

1. **Identity in the picker is display name and package, not the
   entry.** Add-mode platforms are keyed by platform *display name*
   (`:355-363`, `platforms[e.platform]`, last uid wins, ready counts
   summed): safe only because the 107 bundled names happen to be
   unique (probe-verified), and a dev-override catalog with two uids
   sharing a name collapses them into one row opening the wrong
   platform. Rows themselves are indistinguishable where entries share
   a label: `vpinball - Visual Pinball` appears twice with identical
   label/exts but different packages (`org.vpinball.app.gl` vs
   `org.vpinball.app`), their order unspecified (unstable `std::sort`
   over readdir order, `:158-164`); 16 groups / 36 rows share
   uid+package+core (MAME4droid variants, Flycast dev/stable,
   azahar/Lime3DS, Citra Nightly/legacy…), and Active marking compares
   only launchType+package/core (`:330-336`), so both rows show
   "Active" and `out.sel` lands on the last. Search and none-ready
   views likewise offer "Not installed" rows that dispatch applies
   without a readiness check — defensible with the launch fallback,
   but the row state and the applied state disagree.

2. **`extsFromRegex` discards platform intent and the fallback is
   dead.** The extractor (`:66-83`) takes the *first* `(?:…)` group
   and stops at the first `)`, dropping any token containing `\`. All
   107 platform regexes are the hidden-file lookahead
   (`^(?!(?:\._|\.).*).*$` and kin), so the platform fallback at
   `:637` yields `""` for every row — dead code that looks like a
   safety net. The platform exclusions inside those lookaheads
   (`(?<!bin|chd|bml)`) are ignored entirely: 42 kept rows re-admit
   the excluded extension via the player regex (Dreamcast/Saturn/PSX
   `.bin`, SNES `.bml`). Conversely 11 kept rows list `.dat`
   (Atomiswave/NAOMI/NAOMI2, `zmachine - mojozork` whose whole list is
   `.dat,.z1,.z3`) that `scanSystemDir` hard-excludes, so the picker
   desc says "Opens … .dat files" for files that never list. Eight
   rows' descriptions list extensions the regex (hence `acceptExts`)
   lacks (gopher64 `bin,ndd,u1`, NAOMI Flycast `chd`, ymir `bin`, PS2
   `isz`…). Latent: escaped/compound/uppercase extensions can't be
   represented (scanner lowercases filenames, not `acceptExts`).

3. **Icon map is not complete, contrary to its comment.** `:418-423`
   claims "Verified complete against the bundled icon set;
   pico8/lowresnx/wasm4 are absent" — none of those three is in the
   catalog at all. The map has 159 entries; only 94 of 107 uids are
   mapped, 13 are not (`coco, dragon32, electron, flash, laserdisc,
   microvision, namcops2, openbor, ports, samcoupe, trs-80,
   vpinball, zmachine`), and 65 entries are orphans with no platform
   file. Unmapped platforms fall back to a byte-sanitized display name
   (`Arcade__Namco_246_256_`, `MGT_SAM_Coup__` for "MGT SAM Coupé"),
   which doesn't follow LibretroDB `Vendor_-_System` naming and
   presumably lands on the generic cartridge. The header comment
   (`:8-10`, "119 platforms, ~917 players") is likewise stale against
   the repo's 107 files / 752 players (474 kept).

4. **Load-once caches with no invalidation, across two processes.**
   `mGameEmus`, `mEmuDefaults` and `mEmuCatalog` are read once per
   process; only `setGameEmulators`/the label import re-read. A
   long-lived overlay process launches with the other process's older
   per-game picks and defaults (mitigated for picks by the recents
   rewrite, not for defaults/catalog). `loadEmuDefaults` (`:905-919`)
   sets `mEmuDefaultsLoaded = true` before parsing, so a transient
   early-boot unreadable file caches empty for the process; a corrupt
   defaults file is worse — `emuDefaultsStored()` (`:921-924`) treats
   existence as seeded, so it is never re-seeded and the image-default
   fallback is silently dead until the file is removed by hand. The
   stored `version` field is written but never checked on load, and
   unknown fields in both JSON stores are dropped on the next save
   (an older Nano strips a newer one's fields).

5. **No compiled test links this TU.** `nano/Android.bp:79` puts it
   only in the `gammaos-nano` binary; the unit-test target
   (`:857-945`) doesn't include it. What exists is reimplementation
   and data-checking: `NanoCatalog_test.cpp` parses the Daijishou
   JSONs itself and copies `normalizeWs` (`:224-231`, comment admits
   it); `NanoLaunch_test.cpp` copies `normalizeWs` again (`:160-167`)
   and walks the catalog itself; `NanoSystemsHeal_test.cpp` tests the
   shared helpers this TU calls and *simulates* the game-emus
   load-change-save (`:915-925`) — the actual JSON read/write,
   `LoadErr` freeze and recents rewrite are untested;
   `test_saturn_emulators.py` text-asserts one line of this file. No
   host scenario touches the picker, catalog load, per-game picks,
   `emuAutoAddPick` or `esdeCatalogForLabel`. The data invariants the
   parser assumes (exactly one `-n`, no RA-without-LIBRETRO, player
   regex a single trailing `(?:…)` group — all probe-verified clean
   at base) are therefore guarded for the bundled set, but the
   classification/persistence code that consumes them is not.

6. **Render-thread IO in the picker build.** `buildEmulatorPicker`
   (`:290-356`) reads `packages.list` (up to 4 MiB) and then, in the
   platform view, `emuPlatformChoices` (`:220-232`) reads it again;
   add-mode tokenizes all 474 kept entries via
   `applyEmuEntryToSystem` and probes each (`coreSoExists` stat /
   `catalogAppReady`) on every build, search rebuilds included.
   `emuPlatformFor`'s `known()` (`:168-182`) is a linear scan of the
   catalog per candidate name, called from heal/auto-add loops.
   Individually small; collectively the picker and heal ticks do
   unbounded filesystem work inline under the watchdog.

## Medium-low / low

- **`esdeCatalogForLabel` bypasses the `catalogAppReady` seam**
  (`:1049-1066`): it tests `installed.count(p.package)` directly
  (`:1062`), as does the second import path in `NanoEsdeStore.cpp`,
  while `emuEntryUsable`/`emuPlatformChoices`/`emuApplyCatalogFirst`
  were fixed to ask the platform. On Linux `installed` is always
  empty (no `packages.list`), so standalone labels can never match.
  Currently latent — the only caller is the OA-55 label import, gated
  off on Linux — but it's a trap if that import is ever enabled there,
  and the seam bypass is exactly the class CU-YABA2-LINUX-1 fixed
  elsewhere in this file.
- **No runtime validation of launch fields; empty package reads as
  "can run".** Load requires only non-empty player/amArgs (`:128`);
  `applyEmuEntryToSystem` takes the *last* `-n`/`-e LIBRETRO` from a
  quote-blind space split and classifies RetroArch by package
  *substring* (`:627`), while the load filter drops by *prefix*
  (`:140-144`, would drop a hypothetical `com.retroarchfoo`
  standalone). An entry or `nano_game_emulators.json` `am` with no
  `-n` yields `CUSTOM` with empty package; `isStandalone()` is then
  false, so `emuCanRun` (`:952-954`) checks `coreSoExists("")`, which
  is fail-open — fallback never triggers. Bundled data is clean
  (probe-verified), so this needs a dev-override catalog or
  hand-edited game-emus file; `readGameEmulators` accepts any `am`
  verbatim, unlike the ES-DE card import which requires a catalog
  match because "anything can write to the card". The template itself
  is trusted by design downstream (`buildLaunchIntent` makes ROM-path
  injection safe; arbitrary am flags/components pass through), so the
  trust boundary is these files.
- **`readWholeFile` single `read()`** (`:40-53`): short reads
  (FUSE-backed storage, growing file) silently truncate;
  `st_size >= maxSz` or `== 0` returns `""` — a catalog file of
  exactly 2 MiB, a `packages.list` over 4 MiB (→ every standalone
  "Not installed"), or a game-emus file over 4 MiB (→ `LoadErr`
  freeze, Medium-high 3) all fail as "empty" with no log naming the
  cause. No `O_CLOEXEC`, no EINTR retry.
- **`gameEmuKey` spelling gaps** (`:717-721`): unifies
  `/data/media/0/`→`/sdcard/` and `/mnt/media_rw/`→`/storage/` but
  not `/storage/emulated/0/`↔`/sdcard/`, both of which are scan
  roots, so a pick made under one spelling can miss under the other
  (tip delegates to `nanolaunch::appVisiblePath`; whether that closes
  the emulated spelling wasn't verified). Case-variant FAT paths are
  likewise distinct keys.
- **Ignored catalog data:** `killPackageProcesses` is true for 30
  kept standalone rows (ScummVM, AetherSX2/ARMSX2 family, melonDS
  forks…) and never read; OpenBOR's sole row has no `{file…}` token,
  so every game launches the app menu while the catalog presents it
  as a per-game emulator; `normalizeWs` (`:55-62`) collapses
  whitespace inside quoted tokens (no bundled template is affected).
- **Picker/OSK details:** `emuPickerSearch` (`:358-369`) opens the
  password OSK then flips `mOskPasswordMode`/`mOskPlaintext` after
  the fact, and its callback rebuilds whatever `GS_EMUPICK` level is
  on top when it fires, not necessarily the one it was opened from;
  `mEmuPickFilter` is global state cleared only on some entry paths.
  Search title `snprintf` truncates at 256 bytes, possibly mid-UTF-8.
  `recentSystemIndex` (`:861-886`, not catalog code) linear-scans
  `roms` per recents update, and `setGameEmulators` leaves a recent
  entry's launch fields stale when its system can't be found
  (`si < 0`).

## Checked / cleared

- Bundled data vs parser assumptions (probe over all 107 files):
  no duplicate platform uid/name, no empty uid/name/player/amArgs,
  every player name carries the `<uid> - ` prefix, all 474 kept
  entries have exactly one `-n` with `pkg/activity`, all 199
  RetroArch rows use exactly `-e LIBRETRO <core>`, no
  `retroarch`-substring false positives, every player regex is a
  single trailing `(?:…)` group of `[a-z0-9]+` tokens and
  `extsFromRegex` returns non-empty for 474/474. The RetroArch
  filter's comment is accurate: exactly one core (`fbalpha` on CPS1)
  is lost with no kept same-platform equivalent.
- Launch-template consumption downstream is argv-safe
  (`buildLaunchIntent` tokenizes, substitutes `{file.*}` inside
  tokens, refuses quoted values with `'`/leading `-` and control
  chars; shell path quotes every non-option token) — ROM filenames
  can't inject. On Linux the am tokens aren't executed at all; the
  launcher keys off package identity.
- `mEmuCatalog` itself is effectively immutable after first load and
  all entry points are render/input-thread; the bulk-add worker
  snapshots `(platformId, catIdx)` before detaching and never touches
  the catalog. `gameEmulatorFor`'s returned pointer is used
  immediately at every call site, and `setGameEmulators` copies
  `*emu` before re-reading.
- Fallback ordering (`emuLaunchFallback:1027-1047`): image default →
  system's own (game pick) → catalog-first, launch-only, nothing
  saved; `emuAutoAddPick`'s Linux image-default preference is the
  documented CU-YABA2-LINUX-1 behaviour.

## Refactors, leverage order

1. Guard picker mutation like the other apply paths (defer while
   `mBgScanThreadRunning`, or snapshot-and-apply on the scan's
   terms); make `applyEmuEntryToSystem` total — clear `launchArgs`
   and assign `acceptExts` unconditionally (empty means empty).
2. Catalog load as a value with a state (not-loaded / loaded /
   failed-empty), merged override-over-bundled per platform instead
   of first-directory-wins, negative result cached with a retry
   trigger; parse off the render thread or preload at boot.
3. Persistence that reports: `saveGameEmulators` returns success,
   unique tmp name + `O_EXCL|O_NOFOLLOW` + directory fsync, lock
   failure is an error the caller surfaces instead of proceeding;
   same for the defaults store, plus version check and corrupt-file
   recovery (quarantine + reseed) instead of existence-as-seeded.
4. Identity by uid/entry index end-to-end: add-mode keyed by uid,
   Active by entry identity (or label+package+intent), stable sort
   with a total order; validate entries at load with the existing
   `nanolaunch::isValidComponent` and reject empty-package customs.
5. Extract the pure parts (catalog parse/classify, ext extraction,
   game-emus/defaults JSON) below the god-object so a compiled test
   links them, replacing the copied `normalizeWs`/simulated
   load-change-save in the current suites; generate or test the icon
   map against the catalog uids so "verified complete" is checked,
   not commented.

## Gaps

Static review + data probes only: no build, device, or picker run;
icon PNGs aren't in git, so fallback icon existence in the bundled
set couldn't be verified; bg-scan race is by interleaving analysis
against the guarded sibling paths, not reproduced; tip delta read
from diff, `appVisiblePath`'s spelling coverage not verified;
dedupe by prior report text.
