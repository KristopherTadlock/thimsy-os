# Adversarial review: `nano/NanoDsLayout.cpp`

Queue base `373eaef6` (2,135 lines). Current `linux-next` `54a8247f`
is byte-identical for this file; PR #164 (`af0ddc04`, DraStic-wrapper
removal) does not touch it, its header, the apply glue, or its test.
Review only; no fixes. No prior PR #160 finding names this file
(the file-by-file ledger marked it reviewed with 0 findings on the
strength of its licence line; this is the first real pass).

## Architecture verdict

The split is the right shape and mostly honoured. This file is
`[core]`: pure geometry (five arrangements + swap + Auto for DS
256x192x2 and 3DS 400x240/320x240), the per-system/per-game choice
file, each app's settings text (WatermelonDS `layouts.json` merge,
SeedlessDS SharedPreferences nudges, Azahar INI), and the
ownership/stand-down launch step `run()` (`:1632`). No Android
headers; app-data file access goes through the injected
`Places::Io`, and the platform seam
(`platform/seams/EmulatorPaths.h`) supplies screens, running set,
versionCodes and Io per platform — firmware for all three apps,
Linux for SeedlessDS only, host writes nothing. Geometry is
per-launch, never per-frame. WatermelonDS (41) and SeedlessDS
(111) are version-pinned; Azahar is not (finding 11).

The weaknesses are not geometry — that maths checks out (see
Cleared) — but state handling around other apps' files, which Nano
rewrites as root: read failure conflated with absence, ownership
records that forget a user's change after one launch, a choices
file with an unlocked read-modify-write and a fixed temp name, and
hand-rolled line parsers for formats that are not line formats.
The public surface is also wider than the design: ~50 exported
functions for three real entry points (`run`,
`loadChoices`/`saveChoices`, `cycle*`/`*Value`), the rest exported
for tests.

## Findings (new only)

### Medium-high

1. **Read failure is treated as "file absent", then overwritten.**
   `Io::read` returning false means "not there *or cannot be
   read*" (header), but `run()` treats false as absent on the
   create paths: SeedlessDS config/ctrl (`:1953-1957`) are
   replaced with `emptyPrefs()` plus Nano's keys, and
   WatermelonDS `layouts.json` (`:2072-2093`) is replaced with
   only Thimsy entries, the `.thimsy-prev` backup taken only when
   the file was readable. A permission error, size-cap refusal,
   transient I/O error or symlink refusal therefore destroys all
   user layouts/prefs instead of standing down. Same pattern for
   the choices file: `readSmall` caps at 1 MiB (`:59-72`),
   `loadChoices` returns empty on any failure or parse error
   (`:407-412`), and `run()` then saves that empty state over the
   file on the adopt/kept/melonGames paths (`:1645,1723,1728,
   1939,1945`, all ignoring the result). Per-game entries are
   never pruned, so the file only grows toward the cap; past it,
   every choice resets and is truncated on disk.

2. **Choices read-modify-write race; fixed temp name.**
   `run()` load-modify-saves choices under the provisioning lock,
   but the menu writers (`cycleSystem`/`cycleGame` +
   `saveChoices`, `NanoMenuPS3Menu.cpp:6157-6160,7474-7478`) take
   no lock, and overlay launches run the sync on a worker thread
   while the menu stays responsive (home and overlay are separate
   processes). `writeAtomic` uses a fixed temp path
   `path + ".nanotmp"` (`:40-41`), so concurrent savers unlink
   each other's temp: one save fails `O_EXCL` (silently, in
   `run()`) or renames the other's content. Beyond a lost pick,
   `counter`/`picked` can regress, breaking the
   `explicitPick = res.picked > recordedPick` gate (`:1890`) in
   both directions: Nano overwrites a layout the user changed
   in-app, or stands down despite an explicit pick.

3. **A user change to an "extra" key is respected for exactly one
   launch, then reimposed.** In `extra()` (`:1988-2011`), a
   current value differing from the recorded `x:` value returns
   early — but the new sidecar record then contains neither
   `x:key` nor `prev:key`, and `recordFile` runs unconditionally
   (`:2066`). Next launch there is no `x:` record and
   `keepUsers=false` for shader/FX extras, so Nano captures the
   user's value as `prev:` and overwrites it. Affects
   WatermelonDS `video_filtering`/shader preset, SeedlessDS
   `_CurrentFx` (always written, `:1782`), Azahar
   `graphics_api`/`filter_mode`/`pp_shader_name`. Deleting the
   key behaves the same. Cycle lists are partly saved by
   `cycleUnset`, unless the user set Azahar's default
   list/proportion, which is then also reimposed.

4. **Explicitly re-picking in Nano never restores an edited
   Thimsy layout in WatermelonDS.** `melonMerge` (`:949-995`)
   replaces a Thimsy entry only on sidecar-hash match, formula
   match, or already-exact; otherwise it is kept (`:977-984`).
   `run()` never passes `explicitPick` to it (`:2079-2085`). So:
   edit the Thimsy Stacked entry in WatermelonDS, explicitly pick
   Stacked in Nano — prefs are rewritten to that id, `kept` is
   cleared, result can be `kWritten`, but the edited geometry
   remains forever, contradicting the header contract "stands
   down … until the user picks again in Nano". The kept entry
   never enters `choices.kept`; only a log note surfaces it.

### Medium

5. **Line-based SharedPreferences/INI parsers corrupt or misread
   valid files.** `prefLines`/`prefSet`/`prefErase`
   (`:1006-1027,1080-1133`) work on whole lines: a minified prefs
   file (all prefs on one line) has the entire line replaced by
   one pref, deleting every other pref and the `<map>` tags; a
   multi-line string value leaves orphan continuation lines.
   Duplicate names: `prefGet`/`prefSet` take the first
   (`:1035-1076,1113-1117`), Android's map parser keeps the
   last, so Nano believes its value is live while the app reads
   the stale duplicate; same first-only pattern for duplicate
   INI keys/sections (`:1291-1340`). Attribute order/quoting
   (`value=` before `name=`, single quotes — both valid XML)
   makes `prefGet` return found-but-empty or not-found and
   `prefSet` insert a duplicate, also defeating the first-write
   "user's own layout" checks. A zero-byte/truncated prefs file
   (no `</map>`) makes `prefSet` fail forever (`:1118-1122`)
   instead of being repaired as Android would treat it — even
   for SeedlessDS files Nano may create, because `there=true`
   skips `emptyPrefs()`. `xmlUnescape` handles only five named
   entities (no `&#10;` etc.) and `xmlEscape` does not escape
   newline/control characters, so restored `prev:` values can be
   double-encoded or invalid XML. Extra/restore `prefSet`
   results are ignored (`:2014-2024,2040-2044`) while `x:`
   ownership is still recorded.

6. **`sameValue` ignores pref type.** It discards the type
   `currentOf` returns (`:1515` vs `:1526`). A pref stored as
   `<string>_DefaultLayout=0</string>`, a boolean as string, or
   `input_cycle_layout_ids` as a plain string instead of a
   `<set>` compares "same" as Nano's int/boolean/set value, is
   never rewritten (`differs()`, `:1974-1979`), and is recorded
   as correct — while the app's typed getter can throw
   `ClassCastException` or fall back. Change detection has the
   same blind spot.

7. **Partial failure consumes the explicit pick.** `kept` is
   erased and saved before any writing (`:1945`); each edit
   records `ds:picked=res.picked` independently (`:2050-2066`).
   If edit 1 succeeds and edit 2 (or the layouts merge) fails,
   next launch `explicitPick` is false and the still-changed
   second file reads as a user change → `kKept`: the pick is
   spent by a half-applied write. Relatedly, edits are written
   and recorded before the `layouts.json` merge (`:1948-2067`
   then `:2070`) and shader copies (`:2112`), so a merge/copy
   failure leaves prefs pointing at Thimsy layout ids / shader
   presets that never landed, every launch until fixed.
   `recordFile` failures for layouts/copies are ignored
   (`:2106,2127`); a lost edit record makes the next launch take
   the `!any` path, where Nano's own SeedlessDS/Azahar-Custom
   values read as `userOwn` → permanent stand-down until
   re-pick. If the adopt save fails, app settings and sidecar
   still advance and the R3/L3 choice reverts next launch.

8. **Stale Dual-mode keys are never cleared.** Azahar Dual
   writes `enable_secondary_display=true` and
   `secondary_display_layout=4` (`:1350-1351`); the non-Dual
   plan never writes `enable_secondary_display=false`, so it
   persists into handheld/docked launches. SeedlessDS Dual
   writes `_ExtDisplayScreen`, `_DsIntAlign/_DsExtAlign`, fill
   flags, `_ExtDisplayBorder` (`:1188-1193`); the non-Dual
   config resets only preset/type/single flags, leaving
   alignment/fill/border live and untracked (the sidecar record
   is overwritten with current keys only). Same shape: Azahar
   `custom_*` rects after returning to a preset,
   `portrait_layout_option` after returning to landscape.
   Restoring an absent INI extra also writes an empty value
   instead of removing the key (`:2045-2048`; no `iniErase`),
   leaving `graphics_api =` etc. for Azahar's parser, and the
   `\x01` absent-sentinel collides with a genuine `\x01` value.

9. **Choices parsing: numeric UB, counter regression, silent
   downgrade.** `picked` is cast from a JSON double to
   `long long` unchecked (`:347`); `1e100` in the file is UB on
   cast, and `++c->counter` (`:450,1612`) overflows on
   `LLONG_MAX`. `parseChoices` never raises `counter` to the
   maximum entry `picked`, so a restored file with a low/missing
   counter reissues pick numbers at or below the sidecar's
   `recordedPick` and explicit picks stop overriding app-side
   changes. `version` is written but never checked, and unknown
   fields are dropped on the next save (`:361-405`): an older
   Nano silently destroys newer-format data instead of refusing.

10. **First-write "user's own layout" protection has gaps.**
    Azahar: only `layout_option==5` (Custom) counts as the
    user's (`:1816`); a pre-existing preset with custom
    proportion/position and swap on is overwritten on first
    launch, no `prev:` for layout keys. SeedlessDS: the ctrl
    check covers only `top_*/bot_*` (`:1790-1796`) but
    `seedlessCtrl` also overwrites `screen_scale/offx/offy` and
    `ext_scale` (`:1203-1208`), so a single-screen nudge is
    destroyed without standing down. Behaviour differs per app
    for the same user action.

11. **`melonGameLayout` filename fallback can attribute another
    game's layout.** With no URI match, the sole entry with the
    same `fileName` is accepted (`:714-735`) even when its URI
    decodes to a concrete different path (`ROMs/a/game.nds`
    inherits `ROMs/b/game.nds`'s own layout), then persisted in
    `choices.melonGames` and shown as winning over Nano's
    choice. The `layoutId` is stored and interpolated into notes
    unvalidated (no UUID/length check, `:1714-1725`), so a
    corrupt `rom_data.json` can bloat the choices file (feeding
    finding 1) or inject newlines into logs; a stale entry
    survives forever if `rom_data.json` becomes unreadable.

### Medium-low / low

12. **Test false confidence around exactly these paths.** The
    suite is strong on geometry and happy-path ownership (18
    sizes x profiles x swap x consoles, byte-for-byte user-entry
    preservation, Azahar adoption), but: `testIo`'s write counter
    counts only `io.write/create`, not `saveChoices` or sidecar
    `recordFile`, so "nothing written" assertions cannot see
    half the writes; `testIo` follows symlinks and has no error
    injection, so no-follow behaviour, `linkOnTheWay`, and every
    write-failure branch are untested; the broken-`layouts.json`
    guard test asserts only that file is unchanged, not that
    prefs were already rewritten (finding 7); oracles are
    self-referential (`knownSizes()` hand-copied in the test,
    melon validation by production's own `melonEntryValid`,
    SeedlessDS nudges inverted with production `solve`, Azahar
    proportion check never asserts `t.h`/`b.w`); parser
    adversarial cases (duplicate keys, numeric entities,
    minified prefs, corrupt/oversized choices) are absent.
    Generic silent-skip/helper-duplication findings for this
    test file are already on PR #160 (G04/G11) and not repeated.

13. **Facade and lifecycle nits.** Menu rows key off package
    name only, so on Linux a WatermelonDS/Azahar definition shows
    Screen Layout rows and stores a choice that is then silently
    never applied (Linux places supply SeedlessDS only;
    `beforeLaunch` returns without logging). Firmware
    places-gathering writes (Azahar driver zip, version cache)
    happen before `run()`'s Own/running gates, so "Emulator's
    Own: Nano writes nothing" is not literally true. Lock
    timeout (<=200 ms) silently skips the layout for that
    launch; lock-open failure logs nothing. Azahar has no
    version gate (no version field in `Places`), so a future
    Azahar with changed key semantics is written to blindly.
    `melonEntryIsNanos` returns true for an entry with zero
    variants (`:848-862`); `melonEntryValid` is not called by
    `run()` and passes invalid `backgroundMode`, unchecked
    `uiSize`/rect types, and empty component lists.
    `canonical()` recurses over entry nesting with no depth
    limit in this file; `prefGet`/`iniGet` re-split the whole
    file per key. Sidecar identity is exact path strings, so
    alias forms (`/storage/emulated/0` vs `/data/media/0`,
    trailing slash) lose ownership/`prev:` and defeat adoption.
    `javaHash` UTF-8 decoding (`:1210-1235`) mishandles invalid
    sequences vs Java, so a ROM/profile name with invalid UTF-8
    hashes to a different per-game filename and the check
    misses. `readSmall` lacks `O_NONBLOCK` (FIFO at the choices
    path hangs launch) and treats `EINTR` as failure;
    `writeAtomic` fsyncs the file but not the parent directory.
    Created shader dirs and `.thimsy-prev` are absent from
    `Result::written`, so caller relabel never fixes them.

## Refactors, in leverage order

1. Distinguish absent from unreadable in `Io::read` (errno out),
   and stand down — never overwrite — on unreadable; same for
   choices (refuse to save over a file that failed to load;
   prune or raise the cap).
2. One lock for choices RMW (menu writers included), unique temp
   name, checked `saveChoices` results.
3. Ownership records that persist a user's extra-key change
   (keep `x:`/`prev:` with a "user's" marker), and pass
   `explicitPick` into `melonMerge`.
4. Transactional multi-file write: merge/copy first or record
   `ds:picked` only when every edit landed; surface partial
   failure as retryable, not as a spent pick.
5. Real parsers or stricter guards for prefs/INI (duplicate-key
   last-wins, attribute order, minified files, type-aware
   `sameValue`, `iniErase`), and clear Dual-mode keys on exit
   from Dual.
6. Test fake that matches production Io (no-follow, error
   injection, counts every write) and independent oracles
   (captured app fixtures, `knownSizes()` consumed not copied).

## Checked and cleared

- Geometry: big+little clamps `k` to [1/3,1] and rescales to
  fit; Auto tie-break, Single swap/show flags, `pixels()`
  clamping correct for int-bounded windows; Azahar
  `proportion=1/k` safe on `run()` paths.
- Symlink/traversal in app data is handled by the production
  Io implementations (firmware `O_NOFOLLOW` + regular-file +
  size cap, temp+rename preserving owner/mode; melon shader
  subdir charset-sanitised with `linkOnTheWay` per component;
  Azahar user folder lexically validated; Linux SeedlessDS dir
  confined under `/storage`). Residual: intermediate components
  followed on reads, Linux `mkdirs` follows symlinked
  intermediates — planting those needs the app itself, and
  firmware writes fail closed. The `Io` contract in the header
  states none of this, which is how finding 12's fake drifted.
- ROM path is only a choices key / hash input / `rom_data.json`
  match, never path construction. Running-app snapshot is taken
  under the lock before writes; Nano's own launch paths call
  `beforeLaunch` before commit.
- Ownership distinction (sidecar hash + formula check +
  cross-size `explained()` candidates) correctly separates
  Nano's writes, including card copies, from user edits;
  non-Thimsy layout entries preserved byte-for-byte; duplicate
  Thimsy ids dropped. Choices file is 0600 atomic-rename in
  root-only `/data/system` (Linux: link into `/storage`, so the
  Android-looking default is correct there too).
- `romKey` prefixes, `percentDecode`, SAF `primary:`/`raw:`
  handling, `arrayElements` guarded by full parse + count
  equality, `cycleUnset` defaults, `azaharAdopt` other-key/pick
  checks, version gates, `seedlessNudges` algebra.

Gaps: no device/host run, no code executed, dedupe by report
text. `Io`/`njson`/`nanoowned` behaviour taken from their
callers and headers as noted.
