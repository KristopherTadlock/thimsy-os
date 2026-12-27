# Adversarial review: `tests/unit/test_dolphin_replace.py`

Date: 2026-12-24. Queue base: `373eaef6` (455 lines, 20 tests). Current
`origin/linux-next` tip when checked: `e3bf46149`; the test, its subject
`mods/dolphin-replace.hook` and `mods/45-replace-dolphin.sh` are
byte-identical there, so every finding stands at tip. Review only; no fixes.

Evidence: read the test, the hook, the mod that chains it, the MaliSX2 mod
whose hook it wraps, and `tests/util.py`. Ran the suite from a base extract
(test + util + the three mod files): 20/20 passed. Two combined
disjoint-mutation runs against the hook/mod also passed 20/20 (12 mutations,
then 3; listed in finding 1). Dedupe: no earlier PR #160 review covers the
replace hook or this test (the `test_dolphin.py` and NanoDolphinWii reviews
are the build/Wii-layout subjects); nothing to cite.

## Verdict

The centre is exact and unusually honest for a shell subject: the real hook
runs under `sh` against stand-in folders, the fake `pm` uninstalls the way
Android does (both folders deleted) and installs with a new user id and
fresh caches, and `assertReplaced` compares the whole data and Android/data
trees file by file — caches excluded, the card link still a link, the card
untouched — plus the exact `chown`/`restorecon -RFD` call strings, the copy
gone, and no `.thimsy` half-copies left. The cut-off/hand-install matrix
(before/during/after the uninstall, same user id handed back, failed
put-back never overwriting newer data on a later run) is the right matrix.
The weaknesses are identity and failure shape at the joins: whole classes of
entry, failure and marker ordering are never presented, the fake Android is
arg-blind in places the assertions don't cover, and the mod that installs
the hook into setup is only ever read as text.

## Medium-high

### 1. Fifteen subject mutations stay green

Combined run one (12): stash `chmod 700` deleted; `ls -A` → `ls` in both
restore loops (hidden top-level entries silently dropped); the
`uninstalling` marker never written; `pidof` and `pm path` aimed at
`com.example.other`; data `restorecon` failure ignored (`|| true`); the
second running-check (put-back while Dolphin runs) deleted; the
unknown-free-space guard deleted (a failed/wrapped `df` then falls through
the `-lt` test and the copy proceeds); and in the mod, the `APP_U`/`APP_G`
refresh and the `${previous}` hook chaining both deleted. Combined run two
(3): the `stashed` marker written *before* the copies instead of last, and
both restore loops skipping every top-level entry except the fixture's
(`files`/`shared_prefs` in data, `files` in ext). 20/20 green both times.
Each is a real behaviour the hook's header promises: root-only copy,
complete-marker ordering, the previous hook still running with the new user
id, and "all of Dolphin's data" rather than the two named folders.

### 2. Failure shapes are presented for exactly two calls

The only injected failures are `pm` (install/uninstall) and `chown` on
`shared_prefs`. Never presented: `cp`/`mv`/`mkdir`/`chmod` failing during
the stash (disk full mid-copy, ext copy failing after data), `stat` failing
or returning a uid under 10000/non-numeric in restore, `restorecon` or the
ext `chown` failing (finding 1 shows the first is deletable-green; the copy
is then deleted and success logged with labels Dolphin cannot read), the
put-back `cp` failing, a missing Android/data folder on the old install
(the `[ -d "$r/ext" ]` early return), a missing data folder with ext
present, and the image APK missing at runtime — the `[ -f $apk ]` guard is
unpresented and the fake `pm` cannot catch its removal, because its
`install` arms `cp` the APK and echo `Success` unconditionally, so
installing a nonexistent APK succeeds in the fake. `pm install -r` failures
other than downgrade/incompatible, and `pm path` returning split-APK lines
or a stale path, are likewise one dialect each.

### 3. The fixture census is one shape, and `tree()` sees contents only

Old Dolphin's top level is `files`, `shared_prefs`, `cache`, `code_cache`;
ext's is `files`. Android app data commonly also holds `databases/`,
`no_backup/`, `app_*` folders and a `lib` symlink — none presented, which is
what lets the unknown-entry skip in finding 1 pass (a hardcoded
`files shared_prefs` list *is* caught, by the sparse hand-install fixture;
skipping unknowns is not). `tree()` records file contents and link targets
only: empty directories are invisible (deleting every empty dir from the
put-back is green), modes are asserted only for the ext root (`2770`),
ownership and SELinux labels exist only as call-log strings, and call
*order* is never asserted — `restorecon` before the put-back loop, labelling
folders whose contents are then replaced, keeps every asserted string and
the exact restorecon count. Binary/non-UTF-8 contents, hidden entries,
top-level links in data, and names with spaces/newlines (the restore loop is
`ls | read -r`) are all absent. Several tests assert only part of the
state: kept-aside copies are checked for `data` but never `ext`; the
same-key, downgrade, no-room and uninstall-refused tests never check the
ext tree or card; the second-run no-op checks `pm` calls and the installed
APK but not that the data tree survived the second run.

### 4. Cut-off states are hand-built, and the matrix has holes at the markers

Every interrupted state is constructed by hand rather than by killing the
hook, and the states between marker writes are the unpresented ones —
finding 1's marker mutations (never writing `uninstalling`, writing
`stashed` first) pass precisely because no test observes the marker at the
moment `pm uninstall` runs or mid-stash. Also absent: a run cut off after
restore completes but before `rm -rf "$r"` — the next setup run then puts
the old copy back over whatever Dolphin wrote since, the exact hazard the
failed-put-back path guards against, with no test distinguishing the two;
a partial stash (`data.part` present, no `stashed`); torn/empty marker
files; a half-put ext entry (only data's `files.thimsy` is presented); and
two kept-aside copies in the same second, where `mv "$r" "$r.kept-$(date
+%s)"` nests the second inside the first instead of beside it.

### 5. The fake Android is arg-blind where assertions don't look

`pm()` filters `pm path` out of the asserted call list, and the `pidof`,
`df`, `chown` and `restorecon` stubs ignore their arguments entirely —
hence the wrong-package mutations in finding 1, and a `df` of the wrong
filesystem or a `chown` of a nonexistent path succeeding in the fake.
`stat` answers the uid file for the data path whether or not the folder
exists. `pm` speaks only on stdout (the hook's `2>&1` is unpresented), and
nothing models split APKs, `Android/obb`/`Android/media`,
`/data/user_de`, or runtime permissions — the hook documents not keeping
those, but no fixture proves it leaves them alone. Host dialect stands in
for the device throughout: GNU `cp -a`/`du`/`ls` and dash `sh -n` for
toybox and Android's mksh, ownership/labels stubbed away, and `step`
always defined, so the log's `echo` fallback (the 1.2 base) never runs.
`Box.script()` rewrites absolute paths by string replacement with no
assertion the replacements happened or that no absolute path remains — a
hook gaining a `/data/user_de` or `/sdcard` path outside its settings
would silently run against the host's real path. The fixture APK name is
hardcoded, tied to neither `apps.list` nor the Dolphin manifest, so it can
go stale without failing.

### 6. The mod is read, never run

`DolphinReplaceText` checks three strings and the mods' filename order.
`45-replace-dolphin.sh` itself never executes: the nano chaining
(`post_dolphin_replace` wrapping the previous hook, `APP_U`/`APP_G`
refresh — both deletable-green, finding 1), the 1.2 insertion after
Dolphin's install line, `setup_has` idempotence, the APK-name validation
and missing-APK exit, and the previous-hook name validation are all
unpresented. Filename order is asserted as the run order without anything
tying the test to how mods actually run, and the MaliSX2 hook running
*after* the replace with the new user id — the composition the whole
chaining exists for — is never presented end to end.

## Cleared

- Another-key replace, same-key in-place update, downgrade left alone,
  running Dolphin deferred, no-room refusal (the margin's presence is
  pinned: zeroing it fails the no-room test), uninstall refused, install
  failing with the copy kept and restored next run, setup installing first,
  and the hand-install/same-uid/failed-put-back kept-aside matrix all behave
  as the header promises, with exact `pm` sequences where asserted.
- The card link survives as a link and the card tree is byte-identical;
  caches are the new install's, not the old one's; no chown touches a cache.
- `restorecon -RFD` for the app folder is pinned both behaviourally and as
  text, with the plain `-R $data` form explicitly banned.

## Gaps

- Suite run from a minimal base extract (test, `tests/util.py`, the three
  mod files) under host `sh`/GNU tools, not through `tests/run.sh`, CI, or
  a device; toybox/mksh/SELinux/Android `pm` behaviour is assessed from the
  hook's comments and the fake's contract, not observed.
- Mutation evidence is two combined runs (12 + 3), not isolated per
  mutation; the margin-zero mutation was run separately and caught.
- Tip assessed by diff (empty for test/hook/mod at `e3bf46149`), suite not
  re-run at tip. Extract cleaned up.
