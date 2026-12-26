# Adversarial review: `tools/android-games/src/org/thimsy/androidgames/Games.java`

Date: 2026-12-22 · Review #480 · Review only, no fixes
Reviewed at queue base `373eaef6` (368 lines, blob `7d52e1aff`).
Unlike most of the queue, this file changed before the current
linux-next tip `0d1b6b608` (blob `e04996ae0`, 248 lines, commit
`d163d757b`): icons moved out of ES-DE's media folder into the
helper's own folder, extracted to a host-tested `Icons.java`.
Findings below are the base file's, marked where they still
stand at tip; the base-only art/adoption problems are listed
separately as already changed, not re-filed as current. No
existing report or commit for this file on the review branch
and no Review #480 / `Games.java` comment on PR #160
(absence-checked; review head was `2e6f328df`, clean tree).

Evidence: full read of the file, `Launch.java`,
`SyncReceiver.java` and the manifest at base; the Nano side
(`androidGameToggle`/`androidGameFile`/`appShortcutPackage` in
`NanoMenuXmb.cpp`, `isAndroidGamesIcon` in
`NanoScrapeQueue.cpp`); the producer side
(`scripts/build_android_games.sh`, the exclude list built in
`mods/50-nano.sh`); and the tip versions of `Games.java` and
`Icons.java` plus `IconsCheck.java`'s head, read through the
relay. Verified on an exact-base extract under
`~/workspace/projects/`: a Python probe of the pure logic
(Java `trim`/`fileName` semantics for the cases quoted, the
`.app` base name, the tEXt chunk's CRC). No JDK on this
machine and no Android runtime, so nothing was compiled or run
on a device; the extract was cleaned up afterwards.

Deduped against PR #160: the scrape-queue review already filed
`isAndroidGamesIcon` trusting a fixed offset (no chunk length
or CRC check); the cache-mods test review already filed the
exclude list's content and the APK install being unasserted;
the ES-DE-menu review already filed the Android-Games toggle
leaking onto Linux; the button-map reviews already filed the
`org.thimsy.androidgames` special cases. None of that is
re-filed.

## Verdict

The shape is right and several details are careful: `sync` is
synchronized, additions are gated on having read every existing
file (`complete`, `:85-125`), a game's file keeps its name once
made, hand-added apps are kept, the launcher test is stricter
than `getLaunchIntentForPackage` (CATEGORY_INFO-only apps are
not listed, `:149-157`), and at base only marked art was ever
replaced or deleted, published through a synced temp file.

The weaknesses are that the destructive half of sync has none
of the caution the additive half has, and that the `.app`
format carries no provenance: sync cannot tell "uninstalled"
from "temporarily invisible", "auto-listed" from "added by
hand", or "the file Nano just made" from "a name that is free".
Almost everything below follows from those two, plus a naming
function duplicated in C++ with slightly different rules. The
tip's icon move fixes the art half of this; the `.app` half is
unchanged at tip.

## Medium

1. **Sync deletes on transient PackageManager answers, and
   deletions are not gated by `complete`.** The comment at
   `:85-87` gates *adding* on a complete read, but the scan
   loop deletes (`:99-107`), renames and writes art as it goes,
   before `complete` is checked at `:122`. Worse, the two
   deletion tests treat every negative answer as permanent:
   `isInstalled` (`:159-166`) is `getApplicationInfo` not
   throwing, and the second test is `hasLauncher` returning
   empty. Three ordinary states trip them. (a) An update:
   `SyncReceiver` starts a sync on `PACKAGE_REMOVED` without
   looking at `EXTRA_REPLACING`, and `sync()` takes no
   parameter that could tell it a replacement is in flight, so
   a sync that runs while the old version is gone deletes the
   `.app` and its marked art; the `PACKAGE_REPLACED` sync then
   re-adds it under the *current* label, so an update that also
   renames the game silently breaks the favourites/recents key
   the header promises to keep. (b) A disabled game, or one
   whose launcher activity is disabled: `queryIntentActivities`
   with flags 0 does not return disabled components, so the
   file is deleted and re-enabling recreates it, possibly as
   `Name (2).app` if the name was taken meanwhile. (c) Package
   visibility: the whole listing rests on `targetSdkVersion
   25` exempting the helper from visibility filtering (the
   manifest says so). If the target is ever raised without
   `QUERY_ALL_PACKAGES`, invisible packages throw
   `NameNotFoundException` exactly like uninstalled ones and
   the first sync deletes every game file. A grace period (only
   delete a package missing from two syncs, or one whose
   removal broadcast was not a replacement), `MATCH_DISABLED_*`
   in the launcher query, and gating deletions on `complete`
   like additions would close most of this. Stands at tip
   (same scan, `f.delete()` plus the icon sweep).

2. **No provenance in the `.app` file, so duplicates are kept
   forever and the exclude list can only prevent, never
   remove.** `listed` is a set of packages (`:88`), so two
   files naming the same package both survive every sync, both
   get art/icons, and Nano shows the game twice with favourites
   split between the names. They arise easily: Nano's hand-add
   racing a sync (below), a user copying a file, an earlier
   incomplete sync, a restored backup. Nothing ever reconciles
   them, and there is no rule for which name is canonical. The
   same missing provenance means an excluded app that was
   listed before it was excluded (an OTA that adds an emulator
   to `android-games-exclude.txt`) is kept forever by the
   hand-added path (`:103-107`: installed + launcher = keep),
   indistinguishable from a user deliberately adding that
   emulator in Nano — which is a feature. And a user deleting
   an auto-listed game's file just gets it back next sync,
   which Nano already works around by hiding instead of
   deleting. One extra line in the file (or a sidecar) saying
   who made it would let sync dedupe, honour a grown exclude
   list, and honour deletions; the art side already had this
   idea (the tEXt mark) and the game file never got it. Stands
   at tip; tip's `names` map even keeps an icon per duplicate.

3. **The `.app` write is neither atomic nor exclusive, unlike
   the art write in the same file.** `publish` (`:230-248`)
   writes a temp file, syncs, renames; `write` (`:195-203`)
   truncates the target in place with no sync. `unique`
   (`:187-193`) is check-then-act, and Nano writes the same
   folder concurrently with `O_CREAT|O_EXCL` — so a hand-add
   landing between `unique` and `write` is truncated and
   overwritten with another game's package, and the dot-file
   rename (`:114`) likewise renames over a file Nano just
   created. A crash or power loss mid-`write` leaves an empty
   or truncated file: empty is skipped (`:98`) but occupies
   the name, so the game is re-added as `Name (2).app` and the
   empty husk stays forever; truncated names a package that is
   not installed, so the file and its art are deleted. At base
   the same check-then-act shape guards user art: `writeArt`
   checks `isOurs` (`:220`), then renders the icon, then
   publishes — a scraped cover arriving in that window is
   overwritten despite the header's "only marked art is ever
   replaced". The tip's move to its own icon folder closes the
   art half; the `.app` half stands. `O_EXCL` creation with
   retry (as Nano does), or temp+rename for `.app` too, plus
   repairing/removing empty files, would close it.

## Medium-low

4. **`packageOf` is stricter and looser than the format in
   the wrong places.** It reads one unbounded line
   (`:52-59`): a `.app` that is actually a large file (planted,
   miscopied, a symlink target) is read into memory whole by
   `readLine`, where Nano caps at 256 bytes. `trim()` does not
   strip a UTF-8 BOM (probe: `"\uFEFFcom.example.game"` trims
   to itself), so a hand-written file saved by a Windows editor
   names a package that is not installed and is *deleted* with
   its art, not merely ignored. A leading blank line reads as
   empty and is skipped forever while occupying the name
   (finding 3's duplicate). A file named exactly `.app` has
   base name `""` (probe), which does not start with a dot, so
   the dot-rename never fires: Nano skips the dot file, sync
   counts the package as listed, and the game never appears
   and is never re-added. An uppercase `Game.APP` — which
   ES-DE's extension list accepts — is ignored by the
   case-sensitive `endsWith(EXT)` (`:95`), so a second
   `Game.app` is created beside it. All stand at tip
   (`packageOf` unchanged).

5. **Naming: no length bound, case-only collisions, and a
   second copy of the rules in Nano.** `fileName` (`:180-185`)
   never truncates: a 300-character label, or 140 `é`s (284
   UTF-8 bytes with `.app`, probe), exceeds the 255-byte name
   limit, `write` fails, and the game is silently never listed,
   retried every sync. Two games whose labels differ only in
   case (`Foo`/`foo`) get distinct names from `unique`, but
   emulated storage takes two spellings of a name for one file
   (the tip's `Icons.sweep` comment says exactly this), so the
   second `write` truncates the first game's file and one game
   replaces the other; Unicode-normalisation twins have the
   same shape. Bidi controls and NBSP survive sanitising
   (probe: `A\u202EB`, `A\u00A0B` pass through), so visually
   identical or spoofed names are possible, and trailing dots
   are kept (`Game...`). Same-label games are assigned the
   plain name vs `(2)` in `HashMap` iteration order (`:127`),
   so which game owns the plain name is arbitrary. And the
   rules exist twice: Nano's `androidGameToggle` re-implements
   sanitising with subtly different whitespace handling, a
   100-try cap where `unique` is unbounded, and `O_EXCL` where
   `write` truncates. This is the shared-core challenge in
   miniature: one naming contract, pinned by one test both
   sides run, instead of two copies that have already diverged
   in the details that matter (exclusivity). Stands at tip.

6. **The exclude list fails open, and its first entry can be
   silently dropped.** `readExclude` (`:168-178`) returns an
   empty set on any `IOException`, so a missing or unreadable
   `/system/etc/gammaos/android-games-exclude.txt` (an image
   built without `50-nano.sh`'s step, a wiped `/system/etc`)
   lists every setup emulator/tool that declares itself a game
   — the exact outcome the file exists to prevent — with one
   log line. Failing closed (add nothing when the list cannot
   be read, deletions still allowed) matches the `complete`
   philosophy. A BOM on the first line makes the first excluded
   package not match (same `trim` gap as finding 4), and inline
   comments are not stripped, so `pkg # note` excludes nothing.
   Stands at tip.

7. **One bad app can poison a sync, and every broadcast pays
   a full scan with no coalescing.** Nothing in `sync` catches
   runtime exceptions from the PackageManager calls, label
   rendering, or icon drawing (`icon.setBounds`/`draw`,
   `:258-260`): one game whose icon drawable throws aborts the
   sync mid-scan — after some deletions, before additions —
   and does so again on every subsequent sync, so one broken
   game freezes the whole list. `launch` (`:138-147`) likewise
   lets `startActivity` throw `ActivityNotFoundException` /
   `SecurityException` (launcher disabled or removed between
   listing and tap) up through `Launch.onCreate` as a crash
   instead of the logged no-launcher path. Cost: every
   `PACKAGE_ADDED/REMOVED/REPLACED` and boot broadcast spawns a
   thread that queues on the synchronized `sync` and re-scans
   everything — `getInstalledApplications`, a launcher query
   per game-flagged app, another per existing file, a
   `getPackageInfo` and art stat/read per game — with no
   debounce, so an update storm serialises N full scans behind
   each other while `SyncReceiver`'s `goAsync` result is held
   open. At base, until `marked_v1` stuck, every sync also
   rendered every game's icon in `adoptArt` even when no art
   file existed to compare. The tip renders icons only when
   stale; the scan, the queueing and the poison-app shape
   stand.

8. **Icon freshness is mtime-vs-`lastUpdateTime`, at base and
   at tip.** `writeArt` skips art whose mtime is at or after
   the package's `lastUpdateTime` (`:220`); tip's
   `Icons.update` keeps the same test. An icon that changes
   without a package update (a launcher alias enabled/disabled,
   a themed/dynamic icon) is never refreshed; an icon file
   with a future mtime (clock skew, restored backup) is never
   refreshed again; and a corrupt or truncated icon with a
   fresh mtime is kept forever — at base `isOurs` only checked
   the head chunk, at tip `exists()` is the whole check, so
   even a directory named `Name.png` with a fresh mtime counts
   as the icon and blocks the real one. A size/PNG-signature
   sanity check and comparing against something the icon
   actually depends on would harden it.

## Low

9. **Symlinks in shared storage are followed for writing.**
   `unique`'s `exists()` is false for a dangling symlink, so a
   planted `Name.app` symlink makes `write` truncate and write
   through to its target, wherever the helper can write; at
   base the deterministic publish temp name
   (`.Name.png.tmp` in the shared media folder) had the same
   shape. The folder is world-writable shared storage, so this
   is a low-severity boundary, but the helper is the one
   writing through the link. `O_EXCL` creation (finding 3)
   closes the `.app` half. Stands at tip for `.app`.

10. **Failure returns are ignored where they change the
    outcome.** `delete` (`:356-359`) deletes the art even if
    the `.app` delete failed, leaving a shown game with no art
    that sync then treats as uninstalled again; `deleteArt`
    and the dot-rename's `deleteArt` ignore failures; a failed
    rename leaves the dot file invisible and retried forever
    with no log. At tip, `saveIcons` only removes the old
    marked art once *every* icon saved, so one permanently
    unwritable icon (finding 5's long name) blocks the old-art
    cleanup forever. Minor individually; together they make
    sync's log a poor record of what it actually did.

11. **Hardcoded paths and the target-SDK coupling are the
    contract, duplicated per consumer.** `ROMS`, `MEDIA` and
    `EXCLUDE` (`:42-47`) are literals that Nano's C++ repeats
    (`kAndroidGamesDir`, the media paths in the scraper/theme),
    with `LIBRARY-FORMAT.md` as the only shared statement; the
    tip adds a third spelling of the icon location
    (`getExternalFilesDir("icons")` here,
    `androidGamesIconDir` in `platform/firmware/Apps.cpp`).
    Nothing checks the copies agree. The manifest's
    `targetSdkVersion 25` is load-bearing for package
    visibility (finding 1), broadcasts and plain `/sdcard`
    access, and that coupling is stated only in a manifest
    comment, not where `sync` relies on it.

12. **No tests at base; at tip only the extracted half is
    tested.** Nothing at base exercised `Games.java` — the
    build script compiles it and that is all. The tip's
    `IconsCheck` host test covers `Icons` well, which proves
    the extraction pattern works, but `sync`, `packageOf`,
    `fileName` and `unique` — where findings 1-6 live — are
    still untested and still entangled with Android types in
    one class. Extracting the pure naming/parsing decisions
    the way `Icons` was extracted would make them host-testable
    and give Nano's copy a shared fixture to pin against.

## Already changed at tip (not findings)

- Icons as ES-DE art (`covers` + `miximages` both written, so
  the icon could shadow or be shadowed by scraped covers
  depending on theme order), the check-then-publish overwrite
  window over user art, and orphaned marked art: gone —
  icons live in the helper's own folder, swept to the listed
  games, and old marked art is removed once.
- `adoptArt`'s migration: exact-byte comparison meant any
  rendering difference (Android version, density, theme)
  silently treated first-build art as user art forever, art of
  a game uninstalled before adoption was orphaned, and
  `marked_v1` set on an empty folder meant later-restored
  unmarked art was never adopted. All deleted at tip.
- The mark check: base `isOurs` compared the whole chunk
  including CRC, so art marked under the helper's previous
  package name was treated as user art and never updated or
  deleted. Tip's `Icons.isMarked` recognises both names and
  checks the chunk length (the Nano-side fixed-offset check
  remains the scrape-queue review's finding).
- `publish`'s deterministic temp name in a shared folder and
  orphaned `.tmp` files: tip uses one `.tmp` in its own folder
  and `sweep` deletes what an interrupted write left.

## Checked / cleared

- Additions gated on a complete read of existing files;
  storage still mounting does not duplicate games.
- Hand-added apps (installed, has launcher, not game-flagged
  or excluded) are kept with art/icons, as documented.
- CATEGORY_INFO-only apps are not listed; the launcher test
  matches what Nano can start.
- Dot-file rename to the current label, self-exclusion, and
  the exclude file's comment/blank-line handling.
- The tEXt chunk construction: length, type, data and CRC32
  verified by probe; inserted after signature+IHDR (33 bytes)
  as PNG requires for a first ancillary chunk.
- `iconPng`'s 512px ARGB bitmap is bounded; `readAll` is only
  called with bounded lengths; `mark` is only called on
  `iconPng` output, which is always a full PNG.
- `sync` being synchronized does serialise the helper's own
  threads; the races in finding 3 are with Nano and the
  scraper, not within the helper.
- `SharedPreferences.apply()` for `marked_v1`: a crash before
  the flush just re-runs adoption, which was idempotent.

## Refactors, in leverage order

1. Make deletions as cautious as additions: gate on
   `complete`, honour `EXTRA_REPLACING`, include disabled
   components in the launcher test, and require a package to
   be missing across more than one sync before deleting.
2. Give the `.app` file provenance (auto vs hand-added) and
   reconcile duplicates to one canonical name.
3. Create `.app` files exclusively/atomically like Nano does;
   repair or remove empty files; strip a BOM and cap the read
   in `packageOf`; handle `.app` itself and `.APP`.
4. One naming contract shared with Nano: length bound,
   case/normalisation-aware uniqueness, bidi/NBSP handling,
   deterministic same-label assignment, one fixture both sides
   test against.
5. Fail closed when the exclude list cannot be read.
6. Per-game exception isolation in `sync` and `launch`;
   coalesce broadcast-triggered syncs.
7. Icon freshness beyond mtime: sanity-check the existing
   file, refresh on alias/icon changes.
8. Extract `sync`'s pure decisions for host tests, as `Icons`
   was extracted.

## Gaps

No device or Android-runtime run: the disabled-component,
`EXTRA_REPLACING`, package-visibility and case-insensitive
storage behaviours are argued from the Android API contract
and the code (the tip's sweep comment corroborates the
storage spelling point), not observed. No JDK on this
machine, so the pure-logic probe was a Python reimplementation
of the quoted Java semantics, not the compiled class. The tip
`Icons.java` was read to mark findings standing vs changed,
but it is a later queue file and was not reviewed in full;
Nano's side was read at base only. Whether any shipped game
label actually exceeds the name limit or collides case-only
was not settled.
