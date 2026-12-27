# Adversarial review: `nano/NanoTriggerPins.cpp` (823 lines)

Reviewed at queue base `373eaef6`. The file is byte-identical at linux-next
tip `b7f38abd` and on PR #164, so every finding stands at tip and survives
#164. Review only, no fixes.

Dedupe: the NanoHotkeys review already raised the stale running-set snapshot
this file consumes, the first-match/one-shot pad probe that gates it, the
unbounded provisioning flock it runs under, and Android literals in the
shared caller. Cited where they interact, not re-raised. The DolphinWii test
review's trigger-pin mentions are about that suite, not this file.

Evidence: full read of the file and header, the `triggerPinsLocked` caller in
`NanoHotkeys.cpp`, `raEditFile`/`readAt` in `NanoRaConfig.cpp`, and
`migrationDone`/`recordMigration` in `NanoOwnedFiles.cpp`. Standalone
ASan+UBSan probe build of the base closure (TriggerPins + RaConfig +
OwnedFiles + Json) verifying the behaviours marked probe-verified. No device
run; emulator config semantics are from the header, tests, and in-tree
readers, not the emulators themselves.

## Verdict

The transform layer is careful: line ends and the PPSSPP BOM survive, a
user's own axis bind wins in RetroArch and Azahar, left-behind binds are
noted rather than silently dropped, and every transform is idempotent so a
failed write can retry. The weakness is the one-time recording around it:
a step is recorded as done when its files merely existed and none failed to
write — not when the file set was completely enumerated, and not when the
parsers actually recognised the pins. Anything the enumeration or the
one-dialect parsers miss is missed permanently, because the sidecar then
suppresses every later run.

## Medium-high

1. **A one-time step records itself done without establishing that it saw
   all its files.** `once()` (`:264-292`) records when at least one listed
   file existed and none failed. But the list itself can be silently
   incomplete: `listed()` (`:236-253`) returns an empty or partial list on
   `opendir` failure, skips entries whose `lstat` fails, skips symlinked
   files and folders outright, and stops at `kMaxListed` (4096) in readdir
   order, sorting only what it took. RetroArch's override discovery also
   depends on `readText(cfg)` succeeding (`:714`): a config that cannot be
   read for the folder name (grown past 16 MiB, replaced by a link between
   listing and reading) yields a list of just the config, which edits
   fine and records — the overrides are never visited again.
   Probe-verified end to end: RetroArch config naming a config folder that
   does not exist yet records `kDone`; creating the folder with a pinned
   override afterwards and re-running returns `kAlreadyDone` and leaves
   `input_player1_l2_btn = "104"` in place. The card-not-mounted case the
   per-config step id was designed for is handled; the
   folder-appears/unreadable/symlinked-core-folder cases are not, and they
   are indistinguishable in the result. The same shape applies to Dolphin
   profiles and PPSSPP per-game files: one readable main file records the
   step over an unlisted profile set.

2. **"Changed nothing" and "could not parse" are the same answer, and both
   record as done.** Every text step returns a bare bool. `azaharPins`
   returns false for "no `</map>`: not a preferences file to touch"
   (`:514`, `:519`) exactly as for "nothing to move"; the other parsers
   return false for any dialect they do not recognise. `once()` treats
   false as success (`:285-291`). Probe-verified dialect misses that would
   each record a permanent no-op over live 104/105 pins: a UTF-8 BOM
   before RetroArch's first key (`retroarchPins` unchanged — only PPSSPP
   strips a BOM, `:432`); PPSSPP combo parts with spaces
   (`10-104 : 10-96` unchanged, parts are never trimmed, `:450-455`);
   Azahar ini parameters with a space after the comma
   (`engine:gamepad, code:104` unchanged, `:532-541` keys keep the space).
   These are hand-edited-file shapes, not emulator-written ones — but the
   step's whole purpose is migrating files users and older emulator
   versions wrote, and it gets exactly one chance.

3. **SeedlessDS's analog-off opt-out fails open on any read or dialect
   miss, and the step then records.** `seedlessAnalogOff` (`:767-768`) is
   false when the config path is empty, `readText` fails, or
   `findEntry` does not recognise the entry — all treated as "analog path
   on", so `k_8`/`k_9` are cleared to -1 and the step recorded, defeating
   owner decision D7 (the header, `:33-37`, promises the binds are kept so
   `digital_triggers=1` still works). Probe-verified both ways: a
   `seedless_config.xml` that is a directory (unreadable as a file) still
   clears the keymap and records `kDone`; a canonical-but-rewrapped entry
   (`<boolean` newline ` name="_AnalogTriggers" ...>`) reads as not-off
   because `findEntry` requires a space before `name=` and after the tag
   (`:134`, `:143`). The safe direction (unknown → wait, unrecorded) is
   available and is what the pad gate does; this gate does the opposite.

4. **The SharedPreferences entry finder matches inside comments and takes
   the first duplicate.** `findEntry` (`:131-184`) is a substring scan
   with no XML structure: it does not skip comments, CDATA, or string
   values. Probe-verified: a commented-out
   `<!-- <int name="k_8" value="104" /> -->` before the real entry is the
   one rewritten to -1 (mangling the comment's line structure in the
   process), the real `k_8` keeps 104, `seedlessPins` reports changed, and
   the step records. Duplicate entries — which Android's writer does not
   produce but a hand edit or a torn sync can — resolve first-wins here,
   while `retroarchConfigDir` (`:365-372`) resolves last-wins and
   `retroarchPins`' axis lookup (`:322-341`) first-wins: three duplicate
   policies in one file, none argued. Probe-verified consequence for
   RetroArch: `l2_btn 104` with `l2_axis "+5"` then `l2_axis "nul"` is
   left untouched (first axis looks like the user's own), so under
   last-wins config semantics the trigger has neither key nor axis, and
   the step records.

5. **Azahar's axis state is only half-normalised when the guest button
   already matches.** In `azaharPins`, orientation and inverted are reset
   only when the `GuestButton` entry is absent or different (`:506-510`);
   if it already names the guest code, an existing
   `GuestOrientation 1` / `Inverted true` survives while the key bind is
   removed and `button_zl` is rewritten to `Axis 17+` (`:511-513`).
   Probe-verified: the migrated ZL ends up bound to the axis pressed the
   wrong way, with the key fallback gone. The ini path does not have this
   hole (it rewrites threshold and direction unconditionally, `:608`),
   which makes the prefs path's conditional reset look like drift between
   the two Azahar generations rather than policy.

## Medium

- **Dolphin rewrites inside comments and any key, not just bindings.**
  `dolphinPins` skips only the `Device` line (`:401`); a comment line
  containing `` `Button L2` `` in a pad section is rewritten
  (probe-verified), as is any non-binding key whose value quotes the
  token. Harmless to Dolphin, but it means "changed" can be reported for
  a file whose real binds were in a dialect the tokeniser missed, feeding
  finding 2. The first `Device` line per section wins (`:395`) with the
  same duplicate-policy question as finding 4.
- **Completeness of locations is asserted by the header, not checked.**
  RetroArch user autoconfig profiles (a saved profile pinning
  `l2_btn = "104"`) are outside the scanned set — only the two configs
  and `rgui_config_directory` overrides are visited (`:708-728`).
  Dolphin's per-game `GameSettings` inis, which the DolphinWii step
  treats as roots, are not visited here (`:732-745`). Either may be a
  deliberate scope line, but nothing records that the step knowingly
  skipped a place pins can live, and the sidecar makes the skip
  permanent.
- **Azahar runs at every provisioning with no total budget.** Unlike the
  recorded steps, Azahar re-reads its prefs, `config.ini`, and up to 4096
  `custom/*.ini` files on every run (`:794-817`), each through
  `raEditFile`'s whole-file read (16 MiB cap each), under the caller's
  provisioning lock, and re-emits the same "stays on key" notes every
  time. On a card with many per-game files this is the provisioning path
  doing thousands of file reads to confirm nothing changed; there is no
  mtime/size memo, and `Result::looked` deliberately does not count it
  (`:813`), so the cost is invisible to the caller's own accounting.
- **`readText`'s size cap is only checked before reading.** `st_size` is
  checked at open (`:223`) but the append loop (`:230`) has no cap, so a
  file that grows while being read — these are app-writable folders, and
  the emulator-running check is a snapshot (Hotkeys review) — is read
  without bound into memory. `NanoRaConfig::readAt` already has the
  growing-file check (`text->size() > kRaMaxCfgBytes`); this copy of the
  same reader dropped it. Two whole-file readers with divergent contracts
  again.
- **Symlink policy is inconsistent between listing and editing.** A
  symlinked profile/override is silently skipped by `listed()` and the
  step records over it (finding 1); a symlinked main file reaches
  `raEditFile`, fails `O_NOFOLLOW`, and retries forever with a note.
  Same user intent (Move Emulator Files links), opposite outcomes, and
  the silent one is the permanent one.
- **Architecture.** The file is classified `[core]` and compiled into the
  Linux build (`nano/build/sources.txt`), but everything in it is
  Android-shaped: `namespace android`, package-name literals for the
  running check (`:703`, `:732`, `:748`, `:763`, `:785`, `:791`), Android
  keycodes/axes as the domain, and a caller that only invokes it under
  `androidSteps`. Linux neither runs it nor has an equivalent need
  (CU-SEEDLESS-LINUX-4 already decided trigger pins stay Android-only),
  so the shared-core classification overstates the sharing and the Linux
  binary carries a dead migration engine. The pure text transforms are
  genuinely platform-free; the run/Places layer is the firmware part, and
  the seam could sit between them.
- **Notes are unbounded and un-deduplicated.** `left` notes are appended
  per code per file (`:496`, `:502`, `:599`, `:618`, `:648`) with no cap;
  combined with the 4096-file listing, a hostile or merely large config
  set produces an unbounded log burst from the caller, every run for
  Azahar.

## Cleared

- Idempotence of every transform, so write-failure retry is safe; a failed
  file blocks recording (`:289`) and a failed sidecar record reports
  `kFailed` rather than claiming done (`:291`).
- The pad gate fails safe: not analog-only means nothing runs and nothing
  records (`:695`), and a recorded step costs only the sidecar check.
- A user's own axis bind is respected in RetroArch (`:341`) and both
  Azahar paths (`:500`, `:597-601`), with the left bind noted; PPSSPP
  de-duplicates an axis token already in the same list (`:459`).
- Line ends (LF/CRLF, missing final newline) and the PPSSPP BOM are
  preserved; inserts inherit the neighbouring line's ending (`:356`).
- `listed()` never follows links, caps its take, and sorts; `readText`
  refuses non-regular files and cannot stall on a FIFO
  (`O_NONBLOCK`, `:220`); edits go through `raEditFile`'s
  no-follow, write-temp-then-rename path.
- YabaSanshiro's any-numeric-key rewrite (`:659-686`) looks over-broad
  but matches the file's schema (every numeric value is a bind code, per
  the in-tree fixtures), and `MENU = 104` moving to the axis is arguably
  the desired migration.
- `worse()` ranking and the per-config RetroArch step ids do what the
  header says, including the card-config-arrives-later case.

## Refactors, in leverage order

1. Make `once()` record only on established completeness: listing errors,
   cap overflow, and unreadable config-for-discovery become `kFailed`
   (retry), distinct from "folder genuinely absent". Return a tri-state
   from the text steps (changed / unchanged / unrecognised) and treat
   unrecognised as retry-or-note, never as done.
2. Fail safe on the SeedlessDS opt-out: unreadable or unparseable
   `seedless_config.xml` waits unrecorded, like the pad gate.
3. Give `findEntry` comment awareness (or a real SharedPreferences
   reader shared with the Button Map readers, which parse the same
   files), and pick one duplicate policy per format, argued from each
   emulator's reader.
4. Normalise Azahar orientation/inverted unconditionally, matching the
   ini path.
5. Memoise Azahar's every-run scan (mtime/size per file) and count it in
   `looked`; cap and de-duplicate notes.
6. Split the pure transforms (core) from the run/Places layer
   (firmware), and classify accordingly.

## Gaps

No device run; whether each emulator's reader is first- or last-wins on
duplicates, and whether user autoconfig/GameSettings pins exist in the
wild, are from in-tree code and docs, not the emulators. Probe shapes are
hand-edited-file shapes; emulator-written files in the canonical dialect
migrate correctly, which is what the existing test suite pins.
