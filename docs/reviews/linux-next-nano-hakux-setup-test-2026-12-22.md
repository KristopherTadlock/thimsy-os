# Adversarial review: `nano/test/unit/NanoHakuxSetup_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (488 lines, 26 tests). The test,
its subject (`NanoHakuxSetup.cpp`/`.h`) and the caller
(`NanoMenuHakux.cpp`) are byte-identical at current linux-next tip
`3f3bc53d`; `tests/unit/test_nano_units.py` changed at tip but the
hakuX pin is unchanged there, so every finding stands at tip.
Deduped against PR #160: earlier reviews filed the surrounding
machinery (NanoBiosUtil/NanoAppFiles prefs and app-file writes,
NanoSdMove grants, NanoSystemsHeal folder identity, the
test_nano_units harness shape in other suites) — cited where they
meet this file, not re-raised. Below is this suite: what it pins,
and the identity/failure shapes it never presents.

Evidence: built from a base extract with the harness's own recipe
(ENGINE_HELPERS + `NanoHakuxSetup.cpp`, gtest stand-in, filejob
stubs, `-lcrypto -lz`): **26/26 passed**. A combined run of **12
disjoint subject mutations also passed 26/26**: deleting the
`gamesFolderUri` listed-fallback, the `<map />` empty-map handling,
`prefsLines` blank/duplicate filtering, planSync's thimsy dedupe,
the `sdPrefsRemove` pair on empty next, `packageRunning`'s
exact-name arm, the corrupt-prefs `<map` guard, the `.bak`
existence arm, the write-failure check, the folder-make failure
return, and reversing two-card sort order, plus dropping
mounted-card previous retention from the named arm. Edge claims
below were probe-verified against the same extract where marked.

## Architecture verdict

The centre is exact and unusually well aimed: folder spellings and
name rejection (including the RG Cube card's `Roms/Microsoft Xbox`,
UTF-8 names, a 64-char folder, the Cube's uuid volume), resolve for
internal/card/card-out/card-removed/order, plan for
fresh/add-a-card/user's-folder/never-take-the-user's/dropped-folder/
nothing, and the whole sync on a scratch root with the real
`appPrefsRead`/`appFileWrite` — exact prefs text, exact
grant/revoke vectors, folder mode/uid copied from `ROMs`, mode
preserved on rewrite, grant-failure rollback, linked settings file
refused. Weaknesses are the recurring ones: identity is compared as
exact strings where the subject itself keys folders
case-insensitively, whole failure arms of `sync` are never made to
fail, the prefs parser is presented in one dialect, and the
fixture's candidates/Env are hand copies of the caller's, tied to
neither `buildScanCandidates` nor `NanoMenuHakux.cpp`.

## Medium-high

### 1. `sync`'s failure arms are mostly never made to fail

The fixture can fail a grant (`grantOk`/`grantsOk`) and flip
`running` during a grant, and those two paths are pinned well.
Everything else in `Env` always succeeds: `write` and `revoke` are
hard-wired true, `read` is the real reader over a well-formed or
linked file, folder-making always works. So unpresented: prefs
write failing after grants (subject returns `kFailed` but does
**not** take the grants back, unlike the grant-failure and
started-during-grant arms — if the settings then change, nothing
lists those folders as Thimsy's and the grants are orphaned);
revoke failing after the write (subject logs and returns `kDone`,
the caller caches that in `sDoneKey`, and `thimsy_folders` has
already been rewritten without the folder, so it is never retried
until the settings or mounts change); rollback-revoke failing;
`openDir` failing to make the system folder (`ROMs/xbox` a file, a
link, `ROMs` read-only); corrupt-but-regular prefs (no `<map`),
empty prefs, prefs a directory, `.bak` present without prefs.
Deleting the write-failure check, the folder-make failure return,
the `<map` guard and the `.bak` arm are four of the green
mutations. `running` flipping during the write or the revokes —
after the second running check — is likewise unpresented; the fake
only flips it during grant.

### 2. Folder identity is exact-string in the plan, case-folded in resolve

`resolveFolders` keys folders by `volume + lower(rel)`, but
`planSync` compares URIs as exact strings. Probe-verified: prefs
listing `primary%3AROMs%2FXbox` (the user's pick, capital X) with
Thimsy naming `…%2Fxbox` produces a write listing **both** URIs for
the one folder and a fresh grant, where `PlanNeverTakesAFolderTheUserPicked`
shows the exact-spelling case is recognised as the user's and never
granted/revoked. The same split applies to volume case:
`folderOf` accepts a lowercase-hex volume verbatim (probe), the
fixture's `mounted`/`exists` fakes match volume strings exactly,
and production `mounted` is a `stat` of `/mnt/media_rw/<volume>`
on a case-insensitive card filesystem — so candidate spellings
differing only in volume case are one folder to the device and two
to `folderKey` (volume is not folded), and no test presents it.
`FolderOf` also accepts a volume of pure dashes (`/storage/----/…`,
probe) — `isVolumeUuid` is a character class, not a uuid — and
`uriFolder` rejects lowercase percent-encoding and lowercase
`roms/` (probe), neither presented: the suite's URI negatives are
three (not-a-ROM-folder, unencoded, document URI).

### 3. The prefs parser is presented in one dialect, and malformed prefs settle as done

`PrefsTextAsAndroidWritesIt` pins one entity set; unpresented:
`&apos;`, unknown entities, `&#0;`, `&#128;` (left literal — only
ASCII references decode), missing/overlong semicolons, duplicate
`<string>` entries (probe: `prefsText` reads the first,
`prefsSetText` rewrites the first and leaves the second in place,
so whichever entry Android's map reader takes last/first, one of
the two readers is looking at a stale value), self-closing
`<string name="x" />`, attribute order/quoting variants, a comment
containing the key before the real entry, `<map />` (deleting its
handling is a green mutation), and `prefsLines` blank/duplicate/
CRLF lines (deleting the blank/duplicate filter is green; probe:
a CRLF line keeps its `\r` and counts as a distinct line).
Worst composition: prefs with `<map` but an unclosed
`<string name="gamesFolders">` makes `prefsSetText` fail,
`planSync` clears grant/revoke and returns `write=false`
(probe), and `sync` reports that as `kDone` — which the caller
caches — so a truncated settings file silently never syncs and is
never retried until the settings or mounts change. No test
presents malformed prefs to `planSync` or `sync` at all; the only
bad-prefs case is the symlink, which fails earlier, at read.

### 4. Previous-folder retention shapes beyond the one card

Retention is pinned for: card out (kept), card removed from
settings (dropped), chosen card folder while out (kept). Not
presented, probe-verified where marked: a previous card folder
whose card is mounted but whose folder was deleted is kept and
listed (named arm ignores existence), so hakuX is pointed at a
missing folder and, if it drops it as stale, re-granted it; a
replaced card (old uuid out, new uuid in, default scan) keeps the
old card's folder beside the new one's indefinitely — temporarily
out and replaced are indistinguishable to the subject, and the
suite never shows the two-card result; two cards' sort order
(reversing it is a green mutation — only one card ever appears);
a chosen card folder while the card is out with no previous entry
(dropped, unshown); duplicate/case-variant/invalid previous
entries; `defaultScan` retention when the internal folder itself
is missing and not makeable; `makeable` matched by exact candidate
spelling, so a makeable folder listed only as `/sdcard/ROMs/xbox`
is not resolved (production spells makeable `/data/media/0/…` and
candidates include that spelling first, but the fixture's
`defaults()` hand-copies that arrangement rather than tying it).

### 5. The fixture's candidates and Env are hand copies of the caller's

`defaultCandidates()` claims to be `buildScanCandidates`' list for
Xbox, but nothing ties it there: production also prepends a
prop-overridden custom path, adds user/device scan sources
(`rawHint` SAF resolutions), case-insensitive actual spellings
from `findCaseInsensitive`, card-root `/<alias>` folders
(`folderOf` rejects those — unshown), and non-uuid vendor volumes
like `usbdisk` (rejected — the suite shows `myshare` only), and
the caller concatenates candidates/makeable over *every* enabled
system hakuX plays, with `defaultScan` if any of them default-scans.
One system, one alias, one card is all the suite presents. The
`Env` fakes likewise diverge from `NanoMenuHakux.cpp`'s wiring:
production `mounted` is "a directory exists at
`/mnt/media_rw/<volume>`" (an empty mount-point directory reads
mounted), `exists` stats the path as spelled (the fixture rewrites
`/storage/` to `/mnt/media_rw/` under the scratch root, masking
spelling changes), `read`/`write` are `sdReadPrefs`/`sdWriteAppFile`
(not the root-parameterised `appPrefsRead`/`appFileWrite` the
fixture uses), grant/revoke are `sdUriGrant`/`sdUriRevoke`
answered over the bridge (a grant answered "ok" that never lands
is composition this suite cannot see), and `running` is
`packageRunning` over the real `/proc`, not a bool.

## Medium

- **Harness pins 3 of 26 names, with no count floor.**
  `test_nano_units.py`'s `test_hakux_setup` (base and tip) asserts
  `FolderOf`, `LongFolderNamesAndTheCubesCardAreGiven` and `Uris`
  ran, plus no `[  FAILED  ]`; `build_and_run_sources` accepts any
  `\d+ tests, 0 failed`. Deleting the other 23 tests — every
  resolve, plan and sync case — stays green there. The whole
  program also skips where g++ or the OpenSSL/zlib headers are
  missing (`build_and_run_multi`), although the subject needs
  neither directly; they come in through ENGINE_HELPERS. Soong's
  `gammaos_nano_unit_tests` globs `test/unit/*_test.cpp`, so the
  file is registered there by pattern, not by name.
- **`packageRunning` in one dialect.** Exact package name with no
  colon suffix is never presented (deleting that arm is a green
  mutation — the sync fixture's `running` is a bool, so nothing
  else covers it); also unpresented: unreadable `cmdline`
  (hidepid/other uid — reads as not running, and `sync` then
  writes under a running hakuX), empty cmdline, pid-shaped
  non-numeric directory names (`123abc` is opened), `cmdline` a
  directory or symlink, a cmdline longer than the 255-byte read
  with the package past the cut, `procRoot` with a trailing slash.
- **Plan edges unshown:** all of Thimsy's folders removed with no
  user folder (probe: `gamesFolders`/`gamesFolderUri` removed,
  `thimsy_folders` left as an empty `<string>`, `setup_complete`
  stays true — then stable); `gamesFolders` empty with only
  `gamesFolderUri` listed (the fallback hakuX reads by; deleting
  it is green); duplicate thimsy input (deleting the dedupe is
  green); garbage lines in `gamesFolders` kept verbatim as the
  user's, and in `thimsy_folders` revoked-then-cleaned (sync's
  `uriFolder` filter drops them from previous, plan still lists
  them in revoke and logs the failure as `kDone`); setup_complete
  absent/false with no Thimsy folder (stays false, no write —
  `PlanNothingToDo`'s fixture has no setup key at all).
- **Folder-name edges unshown:** DEL (`0x7f`), truncated/overlong
  3- and 4-byte UTF-8, `0xf5…` leads, emoji, names with
  `%`/`+`/`#`/`?`/`=`/`&`/`<`/`>`/`"`/`'` (all legal folder names
  whose URI encoding and prefs escaping then matter), `ROMs/`
  with empty name, doubled slashes, multiple trailing slashes,
  parent spelled `RoMs`, and `folderOf`/`uriFolder` leaving `*out`
  untouched on failure.
- **Sync assertions are partial where they could be exact:**
  `NotInstalled` checks grants and reads but not writes or folder
  creation; `NeverThroughALinkedSettingsFile` checks the secret
  and grants but not writes/revokes/folder; `FreshInstall` checks
  mode and uid of the made folder but not gid (the parent is set
  `02771`, so setgid inheritance is the point and unasserted);
  `RemakesADeletedFolder` checks existence only, not mode/uid;
  no interleaving log, so revoke-before-write (vs the subject's
  write-then-revoke) passes every case; `reads` is counted but
  asserted once.
- **Fixture helpers are trusting:** `mkdirs` ignores `mkdir`
  failures, `get` reads a read-error as empty (only open-failure is
  `"<none>"`), `chmod` results unchecked, `put` asserts the write
  count but not close. A scratch-root failure can therefore
  present as a subject result rather than a fixture error.

## Checked and cleared

Exact prefs text for fresh install and add-a-card (key order,
entity spelling `&#10;`, other keys preserved byte-for-byte);
user's folder kept after Thimsy's and promoted to first when
Thimsy's are gone; a folder the user picked first is never owned,
granted or revoked; a folder hakuX dropped is re-granted and
setup re-completed; no-change sync writes and grants nothing even
while hakuX runs; card in/out/removed-from-settings end to end
with exact grant/revoke vectors; grant failure mid-list rolls
back exactly the grants given and writes no prefs; hakuX starting
during grant rolls back and waits; deleted system folder remade
without rewrite or re-grant; not-installed (other package, missing
packages.list) reads nothing; linked settings file never followed
and its target untouched. Folder-name rejection covers `.`/`..`,
control characters, `:|\\`, edge spaces, invalid UTF-8 including
overlong and surrogate forms, and non-ROM shapes on every storage
spelling.

## Gaps

Base extract only: no device, hakuX, DocumentsContract grant, or
Android SharedPreferences reader run, so duplicate-entry winner,
grant persistence, `dropStale` behaviour and case-insensitive
card-filesystem spellings are assessed from the subject/caller
code and the fixture comments, not observed. Mutation evidence is
one combined run of 12, not each isolated. Tip assessed by diff
(test/subject/caller byte-identical; harness pin read at tip), not
re-run at tip. The caller (`NanoMenuHakux.cpp`) and
`buildScanCandidates` were read for composition only, not reviewed
as subjects.
