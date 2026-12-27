# Adversarial review: `nano/NanoHakuxSetup.cpp` (374 lines)

Date: 2026-12-22 · Review #467 · Review only, no fixes
Reviewed at queue base `373eaef6`; blob `e7fa88b1` identical at base,
at review-branch head `020d8b696`, and at linux-next tip `37b9da6ac`
(header, caller `nano/NanoMenuHakux.cpp` and
`nano/test/unit/NanoHakuxSetup_test.cpp` also unchanged base→tip), so
every finding stands at tip. Callers/headers read:
`NanoMenuHakux.cpp` (settings/env wiring, `sDoneKey` cache),
`NanoMenu::buildScanCandidates` (`NanoMenuXmb.cpp:2239`),
`NanoHakuxSetup.h`, `NanoBiosUtil.h`, `NanoAppFiles.h`,
`NanoSdMove.h`, and the helper bodies this file leans on
(`azaharTreeUri`, `sdUriDecode`, `sdPrefsRemove`, `prefsGetBool`/
`prefsSetBool`, `safePath`, `lowerStr`, `appFileWrite`,
`sdUriCommand`). The other `packageRunning` callers
(`NanoMenuAppRefresh.cpp`, `NanoMenuMaliSx2.cpp`,
`NanoMenuRomSeed.cpp`) were read for composition.

Deduped against PR #160: the `NanoHakuxSetup_test.cpp` review already
filed, as test gaps with the subject behaviour spelled out, the
write-failure grant orphan, revoke-failure settling as `kDone`,
rollback-revoke failure, folder-make failure, corrupt/`.bak`/linked
prefs shapes, plan-vs-resolve case identity and volume-case/dash
volumes, the one-dialect prefs parser (duplicate `<string>`,
self-closing entries, comments, entities, CRLF, malformed prefs
settling as done), previous-folder retention shapes (deleted folder
kept, replaced card, two-card order), the fixture-vs-caller `Env`
divergences, `packageRunning`'s unpresented dialects (hidepid,
overlong cmdline, pid-shaped names), plan edges (empty next,
`setup_complete` left true, garbage lines) and folder-name edges.
The `test_hakux.py` review is the build/pin side, not this file.
None of that is re-raised below; what follows is what the subject
itself does wrong beyond those items. Evidence: the extracted file
compiled on this VM with faithful replicas of the helper semantics
above and probed (resolve/plan/sync/`packageRunning` cases quoted
below; a 15,000-line prefs timing). Helper replicas are a gap, see
Gaps.

## Verdict

The centre is careful: folder-name validation (UTF-8 shortest forms,
surrogates, grant-channel separators, edge spaces), URI spelling
borrowed from `azaharTreeUri` (its unescaped set is Android
`Uri.encode`'s), grant-before-write / revoke-after-write, rollback of
grants given before a failure, malformed or linked prefs never
replaced, the user's own folders kept after Thimsy's. The failures
are at the seams around that centre: which scan folders are
followable at all, what "done" actually proves, who owns a folder,
and how per-system settings are flattened before this file sees
them. Several settle permanently for the life of the Nano process
because the caller caches `kDone`/`kNotInstalled` under a key that
holds only systems and mounts.

## Medium-high

1. **Only `ROMs/<one folder>` scan shapes are followed; every other
   folder Game Settings scans is silently dropped, and the old
   folder is revoked.** `folderOf` (lines 93–117) accepts only
   `ROMs/<name>` on `primary` or a hex/dash volume. Probed false:
   `/data/media/0/Documents/Xbox`, `/storage/1234-ABCD/xbox`
   (card-root alias, which `buildScanCandidates` itself emits),
   `/data/media/0/ROMs/xbox/games` (nested), and
   `/storage/usbdisk/ROMs/xbox` (non-uuid USB volume, also emitted
   by the candidate walk). But `buildScanCandidates` puts
   user-chosen scan sources, device sources and a prop-overridden
   custom path first, and Nano scans all of them. So a user who
   points the Xbox system at `Documents/Xbox` (or a card-root or
   USB folder) gets: Nano lists the games, hakuX is never given
   that folder, any previous `ROMs/xbox` is removed from
   `gamesFolders` and its grant revoked (it is in
   `thimsy_folders` and no longer named), and `sync` returns
   `kDone` with no log line naming the unsupported candidate. The
   restriction is not Android's: the grant seam
   (`sdUriGrant(pkg, volume, rel)`) takes an arbitrary relative
   path, and the header's "(only those can be given)" is a
   self-imposed shape presented as a platform limit. Fix seam:
   carry candidate provenance/shape through `Settings`, grant any
   folder on a grantable volume, and at minimum log and report a
   distinct outcome when a named candidate cannot be given instead
   of settling as done.

2. **`kDone` proves prefs text, not grants, folders, or continued
   agreement — and the caller then stops looking.** `planSync`
   decides "no write" from prefs text alone (lines 232–235); `Env`
   has no way to read back persisted grants. Probed: prefs already
   in the synced state with the folder named returns
   `write=false, grant=0` even if the Android grant was revoked
   outside Nano (system settings, grant cleanup, a restore that
   brought prefs without grants) — hakuX lists a folder it cannot
   read, forever. The same settle covers a non-makeable or card
   folder deleted after the grant, and any prefs drift after the
   first `kDone`: the caller's `sDoneKey`
   (`NanoMenuHakux.cpp:91–145`) holds only system settings and
   `/proc` mounts, so the user removing a Thimsy folder inside
   hakuX, or hakuX dropping it as stale, is not re-followed at the
   next home start despite the caller's "after every game"
   contract — only a systems save, a mount change, or a Nano
   restart re-runs it. The running-check race lands in the same
   settle: hakuX starting after the second `running` check
   (line 347) but before/during the write can save its in-memory
   prefs over Thimsy's update on exit, `sync` still returns
   `kDone`, and the cache prevents the retry that would repair it.
   Fix seam: verify grant state (or re-grant unconditionally when
   cheap), include a prefs fingerprint in the caller's key, and
   re-check `running` after the write with a re-read before
   settling.

3. **Folder ownership is one app-writable prefs key, and it goes
   stale in both directions.** `thimsy_folders` is the sole record
   of which listed folders Thimsy may remove/revoke
   (lines 216–245), and it lives in hakuX's own prefs — writable
   by hakuX, restored from backups, carried between devices.
   Probed: a folder still in `thimsy_folders` that the user
   re-picked in hakuX after hakuX had dropped it (listed again,
   settings no longer naming it) is removed from `gamesFolders`
   and put on the revoke list — the user's fresh pick is taken
   back because the key says Thimsy owned it once. Conversely a
   folder the user picked first (correctly never owned while
   listed) becomes Thimsy's, grant and all, if it is absent from
   the listing the next time settings name it (hakuX stale-folder
   cleanup in between is enough): probed plan writes it into
   `thimsy_folders`, so a later settings change revokes what was
   originally the user's pick. There is no record of user-owned
   folders to break either tie. Fix seam: persist user-picked
   folders too, or treat "listed but not named by settings" as
   user-owned regardless of `thimsy_folders`.

## Medium

4. **`Settings` flattens every system into one bag, and the seams
   leak across systems.** `candidates`, `defaultScan` and
   `makeable` lose which system they came from
   (`NanoHakuxSetup.h:54–64`, caller lines 113–120). Probed:
   with a custom-scanned primary `ROMs/xbox` candidate and
   `defaultScan=true` contributed by a *different* system, a
   previous card `ROMs/xbox` is retained while the card is out;
   with `defaultScan=false` it is not — so one system's default
   scan keeps another system's card folder listed (and granted)
   indefinitely. `makeable` is matched by exact candidate spelling
   (line 145): probed, candidate `/sdcard/ROMs/xbox` with
   makeable `/data/media/0/ROMs/xbox` (the same folder) resolves
   to nothing, while the exact spelling resolves — the caller
   happens to emit the `/data/media/0` spelling first today, but
   the subject's own contract ("only while they are candidates
   too") is spelling-based where everything else here is
   folder-based. And `resolveFolders`' primary-first sort
   (lines 151–154) overrides candidate priority, so a user's
   chosen card source can be demoted below a default internal
   folder in `gamesFolders`/`gamesFolderUri` even though
   `buildScanCandidates` put it first. Fix seam: resolve per
   system (or carry per-folder provenance), and normalise
   `makeable` through `folderOf` like candidates.

5. **Case-folding the folder key merges distinct internal
   folders.** `folderKey` lowercases `rel` for every volume
   (line 70). That is right for a FAT card, wrong for
   case-sensitive internal storage. Probed: candidates
   `/data/media/0/ROMs/Xbox` and `/data/media/0/ROMs/xbox`, both
   existing, resolve to `[primary ROMs/Xbox]` only — the second
   folder's games are never given to hakuX, with no log. (The
   earlier review filed plan-vs-resolve case identity and volume
   case; this is the distinct-folders-on-primary arm.) Two
   enabled systems, or a system folder beside a user folder
   differing only in case, hit it. Fix seam: fold case only for
   card volumes, or key on the actual directory identity.

6. **Transient install states settle as `kNotInstalled`, and the
   app folder's owner is never checked against the package.**
   `sync` returns `kNotInstalled` when `packages.list` is
   unreadable, when the package is absent from it, or when
   `appOwnerUid` fails (lines 278–282) — three very different
   states, one of them transient (install/update in flight, list
   not yet written). Probed with an unreadable list: outcome
   `kNotInstalled`, which the caller caches in `sDoneKey` exactly
   like a genuine absence, so hakuX finishing installing later in
   the same Nano process is never followed until systems/mounts
   change. Separately, the uid from `packages.list` is never
   compared with the app folder's owner: probed with package uid
   12345 and app-folder owner 999, `sync` grants and writes prefs
   into that folder anyway — a restored, reinstalled-under-a-new-
   uid, or planted app directory gets hakuX's settings written
   with the wrong owner (hakuX then cannot read them, or another
   app's data is overwritten). Fix seam: `kWait` for
   unreadable/transient states, reserve `kNotInstalled` for a
   readable list without the package, and require
   `appOwnerUid == pk.uid[kPkg]`.

7. **One bad folder poisons the whole sync, permanently.**
   Granting is all-or-nothing: probed, the first grant failing
   means the second folder is never granted and prefs are never
   written (`kFailed`, retry at next home start hits the same
   folder first). Reachable poisons: a previous folder retained
   by name whose folder was deleted and which hakuX dropped from
   the listing (grant to a missing folder), a makeable path where
   `ROMs/xbox` is a regular file or `ROMs` is a link (`openDir`
   failure returns `kFailed` before any plan, lines 311–322), or
   one alias folder on a card that errors. Every other system's
   folder, and the prefs update that would at least list the
   good ones, waits behind the bad one indefinitely. Folder
   creation also happens before the running check, so a `kWait`
   outcome can still have created folders — harmless today, but
   the side effect precedes the decision that supposedly defers
   work. Fix seam: per-folder failure isolation (grant/write what
   succeeded, record the failed folder), or drop a previous
   folder that no longer exists on a mounted volume instead of
   re-granting it.

8. **`packageRunning` trusts the process name string, with no
   uid.** It matches `<pkg>` / `<pkg>:<name>` at the start of any
   pid's `cmdline` (lines 254–272). Probed: a fake proc root with
   `4242/cmdline` = `com.rfandango.haku_x:evil` reads as hakuX
   running. Any process that can set its argv[0] (another app
   exec'ing a helper, a shell script) can therefore defer this
   sync indefinitely — and, because the helper lives in this file
   and is shared, also the app-refresh, MaliSx2-upgrade and
   ROM-seeding writers that include `NanoHakuxSetup.h` for it.
   `sync` already has the package uid in hand and never passes
   it down. Fix seam: check the pid directory's owner against
   the package uid, and move the helper to a shared home that
   does not make three features depend on the hakuX file.

## Medium-low

9. **Type-mismatched prefs keys produce duplicate names in the
   written file.** The substring codec only recognises
   `<string name="gamesFolders">` and `<boolean
   name="setup_complete">`. Probed with `gamesFolders` as a
   `<boolean>` and `setup_complete` as a `<string>`: the plan
   writes a second `gamesFolders` string and a second
   `setup_complete` boolean beside the originals. Which entry
   Android's map reader keeps, and whether hakuX's typed getters
   then throw `ClassCastException`, is not established here (see
   Gaps), but the subject writes a file whose meaning depends on
   duplicate-name resolution it does not control. Distinct from
   the duplicate-`<string>` shape filed earlier. Fix seam:
   detect the key name under any type tag and refuse (`kWait`)
   or replace that entry.

10. **Prefs list handling is quadratic in lines the app controls.**
    `prefsLines` dedupes with a linear `contains` per line and
    `planSync` repeats linear scans over `listed`/`before`/`next`
    (lines 185–245). Probed on this VM (`-O2`): 15,000 listed
    lines take ~1.6 s in `planSync`; the read cap in the helper
    is 64 MB, so a restored or corrupted prefs file with hundreds
    of thousands of short lines holds the caller's single sync
    thread (and its pending-request slot) for minutes on a
    handheld. Normal hakuX prefs are tiny; the point is nothing
    bounds lines before the quadratic passes. Fix seam: hash-set
    dedupe/membership, or cap accepted lines.

11. **Duplicated codecs and validators drift from the shared
    core.** `prefsText`/`prefsSetText` are a second
    SharedPreferences codec beside `sdPrefsGet`/`sdPrefsSet` in
    `NanoAppFiles.cpp`, with different escaping (this one escapes
    quotes/control characters and decodes numeric entities; the
    shared one does neither), so a fix to one does not reach the
    other. `isFolderName` is a third copy of the folder-name
    rules (`NanoRomSeed allowedRel`, `NanoUriGrant`) by its own
    comment. The header's `Folder.rel` comment still says
    `ROMs/<[A-Za-z0-9_-]+>` although spaces/UTF-8/punctuation are
    accepted, `folderUri` accepts any `Folder` including ones
    `uriFolder` then rejects (a `:` in the name), and `sync` /
    `resolveFolders` call every `Env` callback and dereference
    `out` pointers without checking — safe for today's callers,
    a crash for the next partial one. Fix seam: one prefs codec
    and one folder-name validator in the shared helpers, with
    this file's stricter escaping folded in.

12. **Candidate identity is lexical; links are never examined.**
    `folderOf` parses the path string, the caller's `exists` is
    `stat` (follows links), and the grant is for the
    `ROMs/<name>` tree URI. If `ROMs/xbox` (or `ROMs` itself) is
    a symlink to somewhere else on the volume — planted by
    another app with storage access, extracted from an archive,
    or left by a move — Nano grants hakuX whatever
    ExternalStorageProvider resolves that URI to, which may be
    broader than the ROM folder Game Settings names. Whether the
    provider canonicalises or rejects such a tree URI was not
    established (no device), so this is filed as an unexamined
    composition, not a demonstrated escape. Fix seam: `lstat`
    the candidate (and its `ROMs` parent) and refuse links, as
    the app-file helpers already do on the prefs side.

## Cleared

- Folder-name validation: `.`/`..`, control characters including
  DEL, `:|\\/`, edge spaces, invalid/overlong/surrogate UTF-8 all
  rejected; `safePath` rejects `.`/`..` components and
  tab/newline/NUL before parsing.
- URI round-trip for accepted folders, including `%`, `+`, `#`,
  spaces and UTF-8 names (percent-encoded; `uriFolder` requires
  the exact canonical spelling back).
- Grant-before-write, revoke-after-write, rollback of exactly the
  grants given before a failure or a mid-grant start; user folders
  kept after Thimsy's and never revoked while the ownership key
  is accurate; card-out retention and card-removed drop as
  designed; deleted makeable internal folder remade.
- Prefs preservation: other keys byte-for-byte, malformed/linked
  prefs never replaced, `.bak` honoured through the shared
  reader, and the shared writer creates a missing `shared_prefs`
  directory owned like the app folder.
- The primary-first sort comparator is a valid strict weak
  ordering (equivalence classes: primary, then card by volume);
  no shell anywhere, log calls use `%s` arguments, and the
  4,096-byte grant-argument cap is unreachable for real folder
  names (255-byte components, 36-char volume ids).

## Gaps

No device, hakuX, DocumentsContract or Android
SharedPreferences run: grant persistence/revocation visibility,
duplicate-name and type-mismatch reader behaviour, symlink tree
URI resolution, FAT case behaviour and whether custom scan
sources are used with hakuX in practice are assessed from the
subject/caller code, not observed. The probe linked faithful
replicas of the helper bodies read for this review, not the
helpers themselves, and its timing is host-only. `buildScanCandidates`
and the other `packageRunning` callers were read for composition
only, not reviewed as subjects. Tip assessed by blob/diff
identity, not re-run at tip.
