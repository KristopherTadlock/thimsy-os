# Adversarial review: `nano/NanoAppFiles.cpp`

Queue base `373eaef6` (694 lines). At current `linux-next`
tip `b7f38abd` the only delta is the DraStic removal
(`drasticSystemDirFrom`/`drasticSystemPathValue`/
`drasticSystemDirAt` and the `drastic` game-extension row
deleted, −30 lines); every finding below is in code that
stands unchanged at tip. Review only — no fixes, no
merges.

Deduped against the comprehensive/laptop-pass reviews and
the `NanoSdMove.cpp` / `NanoBiosWorker.cpp` single-file
reviews: SdMove's already-filed findings (ES-DE
`MediaDirectory` admitted into another app's
`Android/data/<pkg>/files`, `DCIM/Camera`, a subfolder of
Nano Backup; symlinked private folders escaping the pair
checks) and BiosWorker's duplicate-ini-key line are not
re-filed. Items below are new mechanisms in this file,
including one case-variant extension of the SdMove
media-folder finding.

Evidence: full read of the subject and `NanoAppFiles.h`,
the `nanobios` helpers it builds on (`canonical`,
`rawView`, `under`, `safePath`, `pkgAfter`), its callers
in `NanoSdMove.cpp`/`NanoBiosWorker.cpp`/
`NanoHotkeys.cpp`, build placement
(`nano/build/sources.txt`, `nano/Android.bp`), and
`nano/test/unit/NanoAppFiles_test.cpp` (37 tests), all
at base. Built the subject from a base extract with
ASan/UBSan plus a probe harness (the `nanobios` path
helpers stubbed with their base semantics;
`appFileRead`/`appPrefsRead` stubbed to fail): every
probe quoted below reproduced. The in-tree gtest suite
was not run (no gtest on this machine). No device run.

## Architecture verdict

The extraction itself is the right shape: pure
settings-text parsers and move-source decisions, no
Android UI, host-tested, and the security-critical half
(`sdSourceRoot`) is an allowlist that canonicalises
first, refuses other apps' `Android/data` and any
`Android/obb` on internal storage and on a card in any
case, and is re-checked by the file-job engine when it
runs. `storageTreeDir` is similarly careful (control
characters, volume slash, dot-parts all refused).

Two structural weaknesses. First, the file is entirely
Android knowledge — SharedPreferences XML, SAF tree
URIs, `/data/media/0`, per-emulator Android app folders
— yet it sits in `sources.txt` `[core]` (line 114), is
not in `[dropped-linux]`, and is linked into the Linux
core, where `nano/platform/linux/ButtonMapPaths.cpp`
already provides the Linux seam for the same questions.
On Linux its `*At` helpers answer with Android paths
that cannot exist there. Second, the parsers each
re-implement "read a key from settings text" with
different duplicate, malformed-input, and confinement
rules, so Nano's belief about where an emulator keeps
its files can silently diverge from the emulator's own
reading — the exact failure this file exists to prevent.

## Findings (new / materially extended only)

### Medium

1. **Duplicate settings keys: Nano reads and writes the
   first, the app reads the last**
   (`sdPrefsGet` `:180-191`, `sdPrefsSet` `:194-214`,
   `sdPrefsRemove` `:216-226`, `sdPrefsGetInt`/
   `sdPrefsSetInt` `:228-252`). Every prefs accessor
   stops at the first `<string name="…">`/`<int
   name="…">` match. Android's SharedPreferences loader
   puts entries into a map in file order, so a later
   duplicate overwrites an earlier one — the app sees
   the *last*. Probe-verified: with two
   `<string name="x">` entries `/first` and `/second`,
   `sdPrefsGet` returns `/first`; `sdPrefsSet` rewrites
   only the first, leaving `/second` as the value the
   app will load, so a move/BIOS write reports success
   and changes nothing the emulator reads;
   `sdPrefsRemove` likewise leaves the effective entry
   behind; `sdPrefsGetInt` returns the first of two.
   The same first-wins read is in `scummvmSavePath`
   (`:418-431`, duplicate `savepath` returns the first;
   ScummVM's config load overwrites, so the last wins
   there) and `vita3kPrefPath` (`:372-381`). A duplicate
   needs a hand-edited, restored, or partially rewritten
   settings file — all plausible for files this code
   itself rewrites as root — and the divergence is
   silent in both directions (move from the wrong
   folder; point the emulator at the card and have it
   keep using internal storage). Fix: one shared
   settings-text reader per format with last-wins
   semantics matching each app, and set/remove that
   collapse all duplicates to the single written entry.

2. **`sdPrefsSet`/`sdPrefsSetInt` destroy any prefs
   text without the substring `<map`, and report
   success** (`:195-198`, `:237-240`). The comment
   promises "a file never written, or an empty
   `<map />`, made one", but the test is only
   `find("<map") == npos`: any non-empty content that
   lacks that substring — a truncated write, a
   different-format file, a backup restored over the
   prefs — is replaced wholesale with a fresh map
   holding only the one key being set. Probe-verified:
   setting `x` in `"not xml at all, other settings
   here"` returns true and the text is now a new map
   with only `x`. Callers write the result back as
   root (`NanoSdMove` relocate steps,
   `NanoBiosWorker` ARMSX2/Yaba/Mupen), so every other
   setting the emulator had is lost in a step whose
   log says it worked. The mirror case is also wrong:
   text containing `<map` but no `</map>` (truncated
   after some entries) makes set return false with the
   text possibly already mutated (`<map />` expansion),
   which callers treat as a plain failure. Fix: only
   synthesise a map for empty/whitespace text; refuse
   (false, text untouched) for non-empty text that is
   not a recognisable complete map.

3. **`sdTooBroad`'s `Android/data|media|obb` guard is
   case-sensitive; the folders it guards are not**
   (`:62-65`). The standard-folder check lower-cases
   the basename, but the `…/Android` parent comparison
   and the `data`/`media`/`obb` comparison do not.
   Probe-verified: `sdTooBroad` returns true for
   `/mnt/media_rw/1234-ABCD/Android/data` and false
   for `…/android/data`, `…/android/obb`, and
   `/data/media/0/android/data`. Internal emulated
   storage and a FAT card are both case-insensitive, so
   the lowercase spellings are the same folders.
   `sdSourceRoot`'s card branch already treats these
   names in any case (and the test suite pins that),
   and `sdCardPlace`/`sdIsAppPrivateFolder` lower-case
   whole paths — this guard is the inconsistent one.
   Reachability: the emulator-move path is backstopped
   by `sdSourceRoot`, but the ES-DE media-folder path
   in `NanoSdMove.cpp:937` is guarded by `sdTooBroad`
   alone before the folder is marked `move=true`
   (`:1077-1078`); a `MediaDirectory` of
   `/storage/emulated/0/android/data` therefore moves
   every app's external data folder to the card and
   deletes the internal originals. (Extends the filed
   SdMove media-folder finding, which covered
   subfolders of `Android/data`, to `Android/data`
   itself via case.) Fix: case-insensitive comparison
   for the `Android` parent and the three names, as
   the card branch of `sdSourceRoot` already does.

4. **`flycastHomeFrom` re-implements prefs reading and
   diverges three ways** (`:298-306`). It does not use
   `sdPrefsGet`: an unclosed `<string
   name="home_directory">` takes the rest of the file
   as the value (probe: `…/Fly</stringX><string
   name="z">1` returned whole, where `sdPrefsGet`
   returns ""); XML entities are not decoded (probe:
   a home of `/data/media/0/A&amp;B` is returned with
   the literal `&amp;`, a folder that does not exist,
   while Flycast reads `A&B`); and duplicates are
   first-wins per finding 1. Callers
   (`NanoSdMove`, `NanoBiosWorker` SLOT_FLYCAST,
   `NanoHotkeys`, `NanoMenuRomSeed`,
   `NanoButtonMapReaders`) treat a non-empty answer as
   Flycast's real home, so a truncated or
   ampersand-containing prefs file sends the move, the
   BIOS install, and the hotkey relocation to a folder
   Flycast is not using, with no error anywhere. Fix:
   delete the hand-rolled parse and use `sdPrefsGet`
   (with finding 1's semantics), keeping only the
   default-when-absent rule.

### Medium-low / low

5. **Unreadable settings are indistinguishable from
   absent settings, and both answer "the default
   folder"** (`ppssppMemstickAt` `:656-675`,
   `flycastHomeAt` `:677-680`, `drasticSystemDirAt`
   `:682-686` at base). `appPrefsRead`/`appFileRead`
   fail for missing, unreadable, oversized, and
   link-planted files alike; each `*At` helper folds
   all of those into the emulator's default folder,
   which callers then move from, install into, or
   relocate hotkeys against as if it were authoritative.
   Probe-verified with reads stubbed to fail:
   `ppssppMemstickAt` returns the app-folder default
   and `flycastHomeAt` the Flycast default. If the
   prefs exist but cannot be read (ownership, size cap,
   a planted link — the cases `appFileRead` exists to
   refuse), the emulator may be using a chosen folder
   elsewhere while Nano moves/installs against the
   default. The PPSSPP tie-break has the same flavour:
   app-folder vs storage-root is decided by
   `ppsspp.ini` mtime at one-second granularity, ties
   (including both merely existing) go to the app
   folder, and `stat` follows links. Fix: return an
   explicit unknown (empty, as the content:// case
   already does) when the settings file exists but
   cannot be read; only a genuinely absent file means
   default.

6. **Folder parsers return unconfined paths, each with
   different rules** (`mupenDataDirFrom` `:335-345`,
   `armsx2SystemDirFrom` `:347-351`,
   `ppssppMemstickFrom` `:353-359`, `scummvmSavePath`
   `:418-431`, `vita3kPrefPath` `:372-381`).
   Probe-verified: Mupen accepts
   `file:///data/media/0/../../data/data/com.other`
   verbatim and a `%00` in the URI becomes an embedded
   NUL in the returned string (so every later
   `c_str()` consumer sees a shorter path than the one
   checked); PPSSPP and ScummVM accept `..` components
   in absolute paths; ARMSX2 returns `../../etc` with
   `*chosen=true`; Vita3K returns any trimmed text.
   The move path is backstopped (`sdSourceRoot`
   canonicalises and `safePath` refuses `..`/NUL), so
   this is not a move escape — it is that the same
   answers feed BIOS-install destinations, hotkey
   relocation, and existence checks whose guards differ
   per caller, and `storageTreeDir` in this same file
   shows the intended standard (control characters and
   dot-parts refused at parse time). Fix: one
   `plainFolderOrEmpty` validation (absolute, no
   control/NUL, no `.`/`..` part) applied by every
   parser before returning a folder.

7. **Rewrite helpers trust their `from` and their
   dialect** (`scummvmSetSavePath` `:434-459`,
   `armsx2RewriteIni` `:600-637`, `armsx2RewriteJson`
   `:571-598`, `vita3kSetPrefPath` `:383-401`,
   `flycastRewriteCfg` `:522-547`). Probe-verified:
   an empty `from` makes `scummvmSetSavePath` prefix
   every game's absolute `savepath` with the new
   folder (`sdUnder(value, "")` is true for any
   absolute value) and `armsx2RewriteIni` rewrite
   every absolute `[Folders]` entry under the new
   folder; today's callers guard both (SdMove sets
   `scummvm-from` only with a non-empty source and
   checks `armsx2-from`), so this is an API hazard, not
   a live path — but `armsx2RewriteJson` in the same
   file does guard empty `from`/`to`, showing the
   intended contract. In the JSON rewrite, the
   string-start test is "previous byte is a quote", so
   an escaped quote inside a longer string
   (`"x\"/old/states"`) is rewritten as if it were a
   whole string (probe-verified), and a `from` that
   appears as a JSON *key* is rewritten too.
   `vita3kSetPrefPath` only recognises `pref-path:` at
   column 0, so an indented existing key (probe) is
   left in place and a second top-level key is
   appended — duplicate YAML keys, with
   `vita3kPrefPath` reading neither the indented one
   nor, per finding 1, the last. `flycastRewriteCfg`
   takes the first matching map prefix, so overlapping
   prefixes resolve by caller order, not longest match
   (today's caller passes disjoint parts). Fix: guard
   empty `from` in both rewrites, parse JSON strings
   with escape awareness (or restrict to value
   positions), and make the Vita3K reader/writer agree
   on indentation.

8. **`azaharMoveParts` and `seedlessSavesOnly` decide
   by name and by a moment-in-time listing**
   (`:152-166`, `:500-521`). Probe-verified: with both
   `Config` and `config` present (possible on
   case-sensitive internal storage), the first in
   `readdir` order wins and the other folder is
   silently left behind; a regular file named `states`
   is returned as a move part on equal footing with
   folders (callers check existence, not type, before
   planning); an unreadable/absent `from` still returns
   all eleven parts with canonical names, so "cannot
   list" and "empty" are the same answer.
   `seedlessSavesOnly` returns true for an empty folder
   (vacuous) and is a check-then-move pair with its
   caller: anything written into the picked folder
   between the check and the file job running is moved
   whole under a verdict that no longer holds; the
   engine re-checks the source root but not this
   predicate. Both are fail-soft rather than escapes —
   the cost is a silently incomplete Azahar move, or a
   SeedlessDS folder moved whole on a stale verdict.
   Fix: report duplicate-case and non-folder parts as
   a refusal, distinguish unlistable from empty, and
   re-run `seedlessSavesOnly` in the job (or bind the
   verdict to the listing the job copies).

## Cleared

- `sdSourceRoot`: allowlist shape, canonicalise-then-
  check, other apps' `Android/data` and any
  `Android/obb` refused on internal storage and on a
  card in any case, card volume root and media root
  refused, `..` refused via `safePath`, own-app folder
  on a card requires the exact package component.
- `storageTreeDir`: control characters (including a
  decoded NUL), slash in the volume, and `.`/`..`/
  all-dots parts refused after decoding and trimming;
  `azaharTreeUri` percent-encodes the `volume:rel`
  separator and slashes.
- `sdVolumeOf`/`sdSameVolume`/`sdCardPlace`/
  `sdIsAppPrivateFolder`: every spelling mapped through
  `sdCanon`, card ids compared case-insensitively,
  tree URIs decoded before classification. (One
  wart, not filed: with a test `root` set, a path
  outside that root is still classified against the
  real `/data/media/0`.)
- `sdPrefsGet` entity decoding order (`&amp;` last, so
  `&amp;lt;` stays literal), `sdPrefsGetInt` range and
  terminator checks, `sdUriDecode` leaving invalid
  `%` literal and not treating `+` as space,
  `drasticSystemDirFrom`'s bounded length parse (base;
  deleted at tip with the rest of the DraStic helpers).
- `seedlessSavesIn` fails closed on unreadable entries,
  symlinks, FIFOs, nested folders, and non-save
  extensions; profile folders are one level only.
- The subject compiles clean under ASan/UBSan in the
  probe harness; no memory errors in any probe,
  including the empty-`from` and duplicate-key cases.

## Refactors, in leverage order

1. One settings-text layer per format with the owning
   app's semantics (last-wins duplicates, entity
   decoding, malformed-input refusal), used by every
   parser and rewrite in the file; delete
   `flycastHomeFrom`'s private parse (findings 1, 2, 4).
2. Case-insensitive `Android/data|media|obb` in
   `sdTooBroad`, matching `sdSourceRoot`'s card branch
   (finding 3).
3. Distinguish absent from unreadable settings in the
   `*At` helpers, and validate every returned folder
   through one plain-folder check (findings 5, 6).
4. Move the Android-only knowledge behind the platform
   seam (or into `[dropped-linux]`): `[core]` should
   not link SAF/SharedPreferences parsers into the
   Linux build when `ButtonMapPaths.cpp` already
   answers these questions there.

## Gaps

- No device run: whether Android's emulated storage
  and the card mount are case-insensitive for the
  exact spellings in finding 3, and each emulator's
  duplicate-key behaviour in finding 1, are as the
  platform/app parsers are documented to behave, not
  observed on hardware.
- The in-tree `NanoAppFiles_test` suite (37 tests) was
  read but not run — no gtest on this machine; probe
  evidence is from a base extract with the `nanobios`
  helpers stubbed to their base semantics, so
  `canonical`/`appFileRead` behaviour itself is
  NanoBiosUtil's own review, not verified here.
- Callers were read for reachability of the filed
  paths only; `NanoSdMove.cpp`'s own findings stand in
  its review and were not re-audited.
