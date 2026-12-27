# Adversarial review: `installer/app/lib/widgets/free_up_space.dart`

Date: 2026-12-22 · Review #476 · Review only, no fixes
Reviewed at queue base `373eaef6` (370 lines, blob `3f2a46675`).
The file is byte-identical at current linux-next tip `0d1b6b608`
(empty diff, same blob; tip unchanged since #475), so every
finding stands at tip. No existing report or commit for this file
on the review branch (absence-checked; review head was
`f17977e3f`, clean tree).

Evidence: full read of the file, its three callers
(`home_shell.dart` space dialog, `build_screen.dart` space
notice, `done_screen.dart` section), the `AppState` clean surface
(`loadCleanItems`/`cleanPaths`/`runClean`/`deleteBackups`/
`freeableItems`), `CleanItem` parsing in `events.dart`, the
engine's `cleanable`/`clean` in `job.rs` (what items exist, in
what numbers, and the side effects), and the clean tests
(`final_review_test.dart` C-7/C-8 + failed-clean, `flow_test.dart`
Done defaults, `log_file_test.dart`). A probe widget test was run
on this VM against an exact base extract of `installer/app`
(Flutter 3.50.3, `gen-l10n` first): Escape idle/busy in both
dialogs, held-clean state, backup-delete failure, six-download
truncation, zero-byte-only selection, duplicate backup paths,
400px width and 2x text, section null vs empty. Outcomes quoted
below; the extract is removed after posting. No real engine,
desktop window, or native picker was exercised.

Deduped against PR #160: `app_state.dart` finding 1 (clean
outside `busy`, listing not bound to its workspace, stale list
shown while the reload lands — it cites this file's
`:101,110,189`; shutdown not covering backup deletion),
`home_shell.dart` findings 1-2 (space-dialog arbitration,
`recheckSpace` acting on a cleared problem), and `common.dart`
finding 4 (bare dialog answers, stacking). Those are
cross-referenced where this file contributes an arm, not
re-filed.

## Verdict

The safety defaults are the right shape and mostly enforced in
this file, not just promised: backups are structurally absent
from `_kinds` (`:10`) so no tick combination in either surface
can include them; the dialog pre-ticks only scratch (`:93`,
downloads may be what the build needs, other images may be
wanted); the backup dialog starts with nothing chosen and
deletes only ticked paths, which `AppState.deleteBackups`
re-filters against the listed backups; both dialogs are
`barrierDismissible: false` and probe-verified Escape-proof,
idle and while a clean is held in flight; `cleanBusy` disables
every checkbox and action in all three surfaces. The existing
tests cover exactly this happy path well.

What is weak is the confirmation surface around a destructive
operation: the backup dialog closes on failure and throws the
selection away, the kind tiles ask the user to approve deleting
paths they cannot see beyond the third, and the loading state
gates almost nothing. None of it needs a hostile engine — a
permission error, a workspace with four cached downloads, or a
slow dry run is enough.

## Medium-low

1. **Deleting backups closes the dialog on failure and discards
   the selection; the dialog itself never shows the error or the
   result.** The confirm handler (`:261-266`) awaits
   `s.deleteBackups(_chosen)` and pops unconditionally — the
   returned bool is ignored, there is no `mounted` check, and
   `_DeleteBackupsDialog` renders no `cleanError`/`freedBytes`
   (unlike both surfaces behind it, `:141-161` and `:345-363`).
   Probe-verified with a failing clean from Done: after confirm,
   the backup dialog is gone, the error is on the section
   behind it, and reopening shows `backup-0` unchecked — the
   user who wants to retry (the error hint is typically "close
   programs using the workspace") must re-tick every folder from
   memory. Worse, the engine removes sequentially after
   validating all paths (`job.rs` `clean`), so a mid-list
   failure deletes some backups, reports only the error, and
   this dialog still pops and forgets which were chosen; the
   reloaded list behind is the only record of what survived.
   The success path has the mirror shape: the dialog pops and
   the "Freed …" confirmation appears on a surface the user may
   not be looking at (the free-up dialog or Done), never in the
   dialog where they confirmed. `final_review_test.dart` covers
   backup success and cancel, and failed clean only on Done's
   section — the failure arm of this dialog is untested. Keep
   the dialog open on failure with the selection intact and the
   `ErrorNotice` inside it; pop only on success.

2. **Kind-level all-or-nothing deletion, with only the first
   three paths shown and no count.** `_byKind` (`:20-23`) plus
   one checkbox per kind (`:36-66`) means downloads, scratch,
   and other images are each taken or left whole, and `_paths`
   (`:29-34`) renders at most three paths plus a bare `…` — no
   "+N more", no expansion, no selectable text. The engine
   lists one item per cache file (`job.rs` `cleanable`), so a
   workspace that has fetched parts for two devices easily has
   more than three downloads; probe-verified with six: the
   fourth-to-sixth paths are nowhere in the widget tree, yet
   ticking the tile and pressing Free up deletes all six. The
   file's own comment (`:91-92`) acknowledges downloads may be
   the ones this build needs — but the user who wants to keep
   one download (or one other job's image, or one job's
   scratch) while freeing the rest cannot; the backup dialog
   right below demonstrates the per-item pattern (`:231-250`,
   every folder listed, individually ticked) that the free-up
   surfaces don't offer. Two undisclosed side effects ride
   along: deleting an image also deletes the job's `job.json`
   (the job can no longer be flashed, `job.rs` `clean`), and
   deleting a download also removes its `.ok` marker — neither
   is in the tile, the help text ("Removes files the installer
   can make or download again. Backups are kept."), or the
   button, whose size is the sum of listed bytes only. At
   minimum show the item count and make the full path list
   inspectable; per-item opt-out is the real fix and the backup
   dialog is the template.

## Low

3. **`_loading` gates only the "nothing to clean" text; every
   action is live against the previous listing while the dry
   run is in flight.** The core of this is `app_state` finding
   1(c) (previous workspace's paths shown and runnable before
   the reload lands) and is not re-filed. This file adds two
   arms that review didn't name: the "Delete backups…" button
   (`:162-174`) is rendered from the stale `backupItems` and
   enabled during loading, so the backup dialog can open on
   the old workspace's folders and then have its list swapped
   under it when `loadCleanItems` completes — `_chosen` is
   path-keyed, so ticked folders that vanish silently stop
   being deletable (`deleteBackups` filters to the new list)
   and new folders appear unticked, i.e. the confirmation list
   changes mid-confirmation; and "Check again" (`:192-196`) is
   enabled during loading, so it can pop `true` and start
   `recheckSpace()` (build or flash, per `home_shell`) while
   the dry run it was opened to inform is still running.
   Disabling actions (or at least Delete-backups and
   Check-again) until `_loading` clears is local to this file
   even before the `app_state` generation binding lands.

4. **Done's section is invisible while unloaded, and the kind
   vocabulary is split across three files.** `FreeUpSection`
   returns `SizedBox.shrink()` when `cleanItems == null`
   (`:298-299`) — probe-verified: no section, no spinner, no
   "nothing" text — so on first arrival at Done the section
   pops in whenever the dry run lands, and if the load never
   runs or returns early (empty workspace) it is silently
   absent, indistinguishable from the Linux-device case where
   Done deliberately omits it. There is no retry affordance in
   the section; a failed load at least lands as `[]` plus the
   error notice. Separately, what kinds exist is decided in
   three places that must agree by convention: `_kinds` and
   the dialog's default `_chosen = {'scratch'}` here,
   `cleanChoice` defaults and `setCleanChoice`'s guard in
   `app_state.dart`, and `freeableItems`' kind filter there
   too. A new engine kind added to any subset is silently
   invisible or untickable rather than an error; `_kindLabel`'s
   `backup` arm (`:15`) and unknown-kind fallback (`:17`) are
   already dead because `_byKind` only ever passes `_kinds`.
   One shared kind table (label, default per surface) would
   make the next kind a one-place change. The freed/error/
   delete-backups rendering is likewise duplicated between
   dialog (`:141-174`) and section (`:328-363`) with different
   keys, and they have already diverged in copy: the section
   shows `cleanBackupWarning` under the button, the dialog
   instead says "Backups are kept" above a Delete-backups
   button.

5. **Small confirmation and label gaps.** (a) Zero-byte cache
   items are undeletable on their own: the engine lists cache
   files with no `bytes > 0` filter (job folders and backups
   have one), so a 0-byte `.partial` shows as
   "Temporary files — —" (`formatBytes(0)` is `—`) and, being
   the only chosen item, leaves Free up disabled because both
   surfaces gate on `size == 0` (`:187`, `:324`) rather than
   on "nothing chosen" — probe-verified. It frees nothing, but
   it also can never be cleaned up from here, and a stale
   partial is exactly what scratch cleanup exists for.
   (b) The dialog's dismiss button says "Cancel" (`:182-186`)
   even after a successful free-up in the same dialog session;
   deletions are already done, and from `home_shell` Cancel
   also clears the space problem without rechecking, so the
   label promises an undo/no-op the button doesn't perform —
   "Close" would be accurate. (c) The backup confirm button
   carries no count or total size (`:268`), so "Delete
   selected" for twelve folders looks identical to one folder;
   the per-tile sizes are the only accounting. (d) Backup
   tiles are keyed by index (`backup-$i`, `:234`) while
   selection is keyed by path, so a list swap (finding 3)
   reuses tile positions for different folders — harmless
   today because the tile is stateless, but the key names the
   wrong identity for a destructive list.

## Checked / cleared

- Backups cannot enter a free-up deletion: `_kinds` excludes
  `backup`, `freeableItems` excludes it again, and
  `deleteBackups` re-filters paths; tests assert no backup
  tile in either surface. The current selection's image is
  kept in the dialog (`keepCurrentImage` default) and the
  "other images" label is accurate in both dialog call paths,
  where a device/profile is necessarily selected; Done's
  section deliberately offers all images including the
  current one, labelled as such (`others: false`).
- Escape and barrier taps do not dismiss either dialog, idle
  or with a clean held in flight (probe); `cleanBusy` disables
  checkboxes, Free up, Check again, Cancel, and Delete
  backups in all three surfaces, so the held-clean state
  cannot be double-submitted from this file. (Clean running
  outside `busy` once started is `app_state` finding 1.)
- Layout: no overflow at 400x800, 800x600 at 2x text, or
  1280x720 at 2x text (probe); the fixed 560 width is clamped
  by the dialog. RTL: directional alignment for the
  delete-backups button, paths forced LTR.
- Duplicate backup paths (malformed engine output) check both
  tiles together since selection is path-keyed (probe); the
  real engine cannot emit duplicates (`cleanable` walks
  distinct directories), so this is not filed.
- Defaults per surface are intentional and tested: dialog
  scratch-only, Done scratch+downloads with the choice
  persisting in `AppState` (persistence across workspaces is
  `app_state` finding 1).

## Refactors, in leverage order

1. Backup dialog: pop only on success; on failure stay open
   with selection intact and the `ErrorNotice` (and on success,
   arguably the freed amount) inside the dialog. Add the
   missing failure test.
2. Make the free-up confirmation inspectable: item count per
   kind, full path list reachable (expandable or scrollable),
   and per-item opt-out reusing the backup tile pattern;
   disclose the `job.json` side effect of deleting an image.
3. Gate dialog actions on `_loading` (at least Delete-backups
   and Check-again), ahead of the `app_state` listing
   generation binding.
4. One kind table shared by this file and `AppState`
   (kinds, labels, per-surface defaults); extract the shared
   freed/error/delete-backups block from dialog and section.
5. Small: gate Free up on "nothing chosen" instead of
   `size == 0`; "Close" after a deletion has happened; count
   and total on the backup confirm button; key backup tiles
   by path; a loading placeholder (or explicit absence) for
   Done's section while `cleanItems == null`.

## Gaps

Probe-verified on this VM from an exact base extract; no real
engine (FakeEngine and a held-future subclass stood in for
`clean`, so engine-side sequential deletion and workspace
locking are by reading `job.rs`), no desktop window-close
mid-clean (that path is `app_state` finding 1(d) /
`safety_test.dart`), no screen-reader pass (tile titles carry
kind and size, subtitles are raw paths; whether that is
adequate is untested), and no many-backups performance check
(the backup list builds every tile in a `Column`; dozens of
run folders is plausible but unmeasured). Existing
`final_review_test`/`flow_test` clean tests were read, not
re-run. Whether kind-level all-or-nothing is a deliberate
simplicity choice is a product question; the finding is that
the paths being approved are not fully visible either way.
