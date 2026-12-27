# Adversarial review: `nano/test/unit/NanoAppFiles_test.cpp`

Queue base `373eaef6` (617 lines, 37 tests). At current
`linux-next` tip `14b93135` the delta in subject and test
is only the DraStic removal (the `drastic` parser/ext row
and its cases deleted, package names in two cases swapped
to Flycast); every finding below stands at tip. Review
only — no fixes, no merges.

Deduped against the `NanoAppFiles.cpp` subject review:
its findings (duplicate settings keys first-vs-last,
`sdPrefsSet` destroying text without `<map`,
`sdTooBroad` case-sensitive `Android/data|media|obb`,
`flycastHomeFrom`'s private parse, unreadable-vs-absent
settings, unconfined parser returns, empty-`from`
rewrites, JSON escaped-quote/key rewrite, Azahar
duplicate-case parts) are not re-filed as subject bugs;
finding 4 is that this suite presents none of those
shapes, so none of them is pinned either way. One
subject behaviour the subject review cleared is in fact
not covered and does not hold — finding 1.

Evidence: full read of the suite, `NanoAppFiles.h`, the
subject, and the CI harness (`tests/unit/test_nano_units.py`
`test_appfiles`, `build_and_run_multi`). Built from a base
extract (subject + `NanoBiosUtil`/`NanoBiosCatalog`, the
filejob stubs, the in-tree gtest stand-in) under
ASan/UBSan: **37/37 passed**. Seven named mutation probes
against the subject: **6 stayed green**, 1 red (below).
No device run.

## Verdict

A strong security suite where it looks: exact confinement
roots for every spelling of shared storage, cards and app
folders; other apps' `Android/data` and any `Android/obb`
refused (exact case internal, any case on a card);
`..`, relative paths, newline/tab in names refused; links
resolved before checking, including a link to a
not-yet-existing file under a system folder; parser
happy paths plus `content://` refusals for every emulator;
rewrite helpers checked by exact output string;
SeedlessDS saves-only shapes (profile folders, symlink,
nested folder, game file); Azahar's eleven part names
exact and in order. It is CI-wired through
`test_nano_units.py`, which builds the real subject.

The weakness is dialect coverage around that core: one
spelling family per surface, well-formed single-key
settings text throughout, tables checked by subset, and
a CI gate that names only 8 of the 37 tests. The one
place a second dialect was presented — card folders in
any case — is exactly where the internal-storage twin
was not, and it does not hold.

## Findings

### Medium-high

1. **Internal `Android/data`/`Android/obb` in any other
   case is accepted as a move source; the suite presents
   any-case only on a card.** `CardAppFoldersAsInternalOnes`
   pins `android/DATA` on a card, but every internal case
   is exact-case. Probe-verified against the base subject:
   `sdSourceRoot("/storage/emulated/0/android/data/org.ppsspp.ppsspp/files", "com.armsx2")`
   returns `/data/media/0`, as do `Android/DATA/…` for
   another app and `android/obb/com.armsx2` for the
   emulator itself. Emulated storage is case-insensitive,
   so those are the same folders the exact-case cases
   refuse; the allowlist's own-app/other-app and obb
   rules are bypassed by respelling, and the file-job
   engine re-checks with the same function. (The subject
   review cleared this surface as refused "in any case";
   that holds only on a card.) The mirror inconsistency
   is also unpresented: on a card,
   `Android/data/COM.ARMSX2/files` is app-private per
   `sdIsAppPrivateFolder` (pinned in `Armsx2Twin`) but
   `sdSourceRoot` refuses it (probe: `""`), because the
   package component is compared case-sensitively there.
   Fix direction: present internal any-case
   data/obb/other-app and card upper-case package cases;
   make the subject's internal check case-insensitive
   like the card branch.

### Medium

2. **The CI gate asserts 8 of 37 test names and has no
   count floor.** `test_appfiles` in `test_nano_units.py`
   checks `[       OK ]` lines for eight named tests
   (three `SdSourceRoot`/`SdVolume`/`SdCardPlace`/
   `AzaharMove` cases) and the program's exit code.
   Deleting or renaming any of the other 29 tests —
   including every parser, rewrite, SeedlessDS and
   link-resolution case — stays green in CI. The harness
   also skips the whole program if g++ or the OpenSSL/zlib
   headers are missing; CI installs them today, so it
   runs, but nothing pins that it ran. No test-count
   assertion exists in the suite itself either.

3. **The `*At` file-reading helpers are never presented**
   (`ppssppMemstickAt`, `flycastHomeAt`,
   `drasticSystemDirAt`: zero calls), and neither are
   `sdUnder`/`sdIniKey` directly. Mutation-verified:
   making `flycastHomeAt` always return the default home
   (ignoring the prefs file entirely) stays green. So
   PPSSPP's app-folder-vs-storage-root mtime tie-break,
   and the absent-vs-unreadable settings distinction the
   subject review filed, are pinned by nothing; the
   suite tests only the pure text parsers the helpers
   wrap.

4. **Settings text is presented in one dialect:
   well-formed, single-key, exact-case.** No duplicate
   keys (first-vs-last divergence), no truncated or
   `<map`-less prefs text for `sdPrefsSet`/`sdPrefsSetInt`
   to destroy, no XML entities or unclosed tag in
   Flycast's home, no `..`/NUL/relative folder from any
   parser, no empty `from` for the ScummVM/ARMSX2
   rewrites, no escaped quote or key-position match for
   `armsx2RewriteJson`, no indented `pref-path:` for
   Vita3K, no duplicate `savepath` sections. Each of
   those is a filed subject finding; the suite would
   stay green under either behaviour, so fixing or
   regressing any of them is invisible here. Parser
   out-parameters are likewise sampled once
   (`internal`/`chosen`/`set` each in one direction per
   emulator, `azaharDir`'s `uri` never asserted).

5. **Tables are subset-pinned; most entries are
   deletable green.** Mutation-verified (all 37 green):
   dropping Azahar's `zcci/zcia/zcxi`, PPSSPP+ARMSX2's
   `zso`, and DraStic's `dsi/srl/rar` from `sdGameExts`
   (the test checks membership of a subset, never the
   exact vectors — unlike `azaharMoveParts`, whose exact
   name list is pinned and whose case-preservation
   mutation did go red); reducing `sdTooBroad`'s
   standard-folder table to `dcim/android/roms` (12 of
   15 entries — download, pictures, music, movies,
   documents, alarms, notifications, podcasts,
   ringtones, recordings, audiobooks, bios — deletable);
   deleting the Nano Backup guard entirely (no case
   presents it); and deleting the `/data/media` and
   `/mnt/media_rw` roots from `sdTooBroad`. A game
   extension dropped from the table is a game file the
   move then copies; a standard folder dropped is a
   folder that can be moved whole.

### Medium-low

6. **`AcceptsTodaysDefaultSourcesOfEveryEmulator`
   asserts non-emptiness, not the root.** Each case checks
   `sdSourceRoot(...) != ""` and `!sdTooBroad(...)`, so a
   wrong-but-nonempty confinement root (card root for an
   internal folder, media root for an app folder) passes.
   The cases are hand-built strings, not paths
   `emuMoveStart` actually builds, despite the comment;
   PPSSPP and Azahar defaults are absent from the table
   (SeedlessDS has its own case); and the shared
   `internal`/`chosen` out-parameters are reused across
   cases without assertion, so a parser leaving them
   stale is invisible.

7. **Remaining one-shape surfaces.** Multi-user
   spellings unpresented (probe: `/storage/emulated/10/…`
   and `/data/user/10/<pkg>/…` are refused,
   `sdVolumeOf` returns `""` — reasonable, unpinned);
   link shapes beyond the two presented (dangling link,
   link loop, link to the emulator's own app folder, link
   inside a card's `Android/data` pointing at another
   app); `azaharMoveParts` with duplicate-case folders, a
   regular file named as a part, or an unlistable `from`
   (the test's absent parts pin canonical names, which
   also codifies "unlistable = empty"); `seedlessSavesOnly`
   with a FIFO, an unreadable entry, or upper-case
   extensions beyond `.SAV`; rewrites with CRLF, no
   trailing newline, or overlapping Flycast prefixes;
   `sdPrefsRemove` of an absent or duplicate key;
   `sdPrefsGetInt` overflow/whitespace values;
   `sdVolumeOf`/`sdCardPlace` tree URIs with encoded
   slashes in the volume or a `primary` subpath beyond
   the one presented. `mkdirs`/`touch` failures in the
   filesystem cases are unchecked, so a fixture that
   failed to build can turn a case vacuous (the symlink
   creations are asserted; the directories are not).

## Cleared

- Exact confinement roots for `/storage/emulated/0`,
  `/sdcard`, `/storage/self/primary`, `/data/media/0`,
  card spellings, `/data/user/0` vs `/data/data`, and
  app-private folders internal and on a card.
- Refusals: system folders, other apps' folders
  (exact case), any `Android/obb` (exact case internal,
  any case on a card), roots themselves, `..`, relative
  paths, newline/tab names, empty package.
- Link resolution before checking, including through a
  link to a nonexistent tail.
- `sdCanon` spellings including `/storage/emulated/10`;
  `sdVolumeOf`/`sdSameVolume`/`sdCardPlace` across
  spellings, tree URIs, FAT-serial case, and a fake root.
- Parser defaults and `content://` refusals per emulator;
  prefs entity decoding order (`&amp;lt;` stays literal);
  int prefs round-trip and prefix-key non-match
  (`_SaveLocationOld`).
- Exact-string rewrite outputs (Flycast cfg incl. quoted
  value left alone, ARMSX2 ini incl. Bios/Cache/Logs
  staying and `resourcesFollow`, ARMSX2 JSON whole-string
  and escaped-slash forms, ScummVM section handling,
  Vita3K set/insert).
- SeedlessDS save-location matrix and saves-only shapes;
  Azahar part names exact/in order and existing-case
  preservation (mutation red); game-extension negatives
  (`3dsx`, Azahar `zip`, PPSSPP `pbp`, DraStic `bin`).

## Gaps

- No device run: internal-storage case-insensitivity for
  the finding-1 spellings is as Android's emulated
  storage is documented to behave, not observed on
  hardware; the probe shows what the subject returns for
  those spellings, not what the filesystem resolves them
  to on the Cube.
- The CI harness was read, not run; whether
  `test_appfiles` currently executes in CI is from
  `host-tests.yml` installing the headers it gates on.
- Mutation probes were the seven named ones, not
  exhaustive; subject behaviours quoted from probes ran
  against a base extract with the real `NanoBiosUtil`
  helpers, not stubs.
