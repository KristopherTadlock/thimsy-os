# Adversarial review: `nano/NanoMenuFileExplorer.cpp`

Queue base `373eaef6` (724 lines). Byte-identical at current
`linux-next` tip `b7f38abd` (no commits in `373eaef6..b7f38abd` touch
the file), so every finding stands at tip. PR #164
(`remove/drastic-runner`, `af0ddc04`) does not touch this file.
Review only — no fixes, no merges.

Deduped against the `NanoArchive.cpp` review (unbounded index,
duplicate cleaned names first-wins, compress/rollback path races,
nothing-extracted success), the `NanoFileJob.cpp` review
(`treeCopyRec` trusting a pre-existing destination directory,
delete-result handling inside `run()`), and the
`NanoMenuPS3Folder.cpp` review (listing worker unbounded/stale
cache/teardown join, picker symlink presentation, render-thread
stat in Scan Folders). Items below are new or the File-Explorer
instance that materially extends those.

Evidence: full read of the TU; `NanoMenu.h:4583-4643,6104-6120`
(state), side-menu construction and dispatch
(`NanoMenuPS3Menu.cpp:14628-14666,15292`, delete confirm `:13488`),
listing worker (`NanoMenuPS3Folder.cpp:645-740`), `NanoFileJob.h`
tree-op contracts, `NanoArchive.h` extract/compress contracts,
`sdCanon`/`sdUnder` (`NanoAppFiles.cpp:40-48`), build lists
(`nano/build/sources.txt:56` `[core]`, `nano/Android.bp:81`).
No build or device run; no test in tree references this TU
(symbol grep over `nano/test/`, `tests/`, `linux/tests/` is empty
for `feAction`/`buildFileBrowser`/`NanoMenuFileExplorer`).

## Architecture verdict

The worker shape is right and clearly deliberate: copy/move/delete
and extract/compress run on detached threads capturing only a
`shared_ptr<FeOp>` plus value paths, listings and archive indexes
arrive from workers, the archive view is read-only, and rename is
no-replace. That is the correct response to the render-thread
watchdog, and most of the file honours it.

What is not right is identity. Every object the user acts on is a
bare path string captured at row-build or menu-open time — the
clipboard, the delete target, the archive being browsed, the row
payload — with no check that it is still the same object, still a
child of the folder on screen, or even a real entry rather than
the `..` navigation row. The one canonicalisation applied
(`sdCanon`) folds Android storage spellings lexically; it resolves
no symlinks and no bind mounts, which is exactly where the
self-paste guard needs it. State lives as magic ints and strings
on the `NanoMenu` god-object (op kinds 1–5, dialog themeKey 30,
folder-picker target 13, `fe*` action strings dispatched by
two-letter prefix), and the pure helpers (`feJoin`, `feParentDir`,
`feHumanSize` — duplicating `nanofilejob::sizeText`) are file-local
and untested. `[core]` on every platform, but Android layout is
assumed throughout (`/storage`, `/mnt/shares`, `/mnt/media_rw`,
`<utils/Log.h>`); Linux works because the rootfs recreates that
layout — safety by configuration, as with its sibling menu files.

## Findings (new / materially extended only)

### Medium-high

1. **The `..` row is a full file-operation target: Delete on it
   deletes the parent folder, confirmed by basename only**
   (`:205-210` builds `..` as an ordinary `PS3_FE_DIR` with the
   parent as payload; menu `NanoMenuPS3Menu.cpp:14628-14651`
   offers Open/Copy/Move/Paste Here/Rename/Delete/Compress for
   every `PS3_FE_DIR`; `feAction` `:610-705` never checks the
   payload is a child of `mFeBrowsePath`). Trigger: browse
   `/data/media/0/ROMs`, open the side menu on `..`, choose
   Delete — the confirm reads "Delete 0" (`:695-698`, basename
   only, body empty) and `treeRemove("/data/media/0")` recursively
   deletes all internal storage as root. Same row: Move cuts the
   parent, Rename renames the folder you are standing in,
   Compress zips it, and Paste Here pastes into the *current*
   folder rather than the row's folder (`:655-656` uses
   `mFeBrowsePath`), so the row means three different things
   depending on the verb. The share rows on `/storage`
   (`:266-276`) and storage-volume rows are the same shape:
   Delete on "Share: nas" recursively deletes the share's
   contents, confirmed as "Delete nas". Root itself survives
   only by accident (`treeRemove("/")` fails in `removeTreeAt`
   on the empty name). The file's own comment (`:188-190`) says
   the delete confirm is the safety net for a root file manager;
   a basename-only confirm on a navigation row is not that net.
   Fix: tag navigation/root rows (or guard in `feAction` that
   the payload's parent is the browse path), refuse
   delete/move/rename of storage/share roots, and put the full
   path in the confirm.

2. **Self-paste guard is lexical: pasting a folder into its own
   subtree through a symlink or bind mount recurses until the
   disk fills** (`:658-667`). The guard compares
   `sdCanon(mFeBrowsePath)` against `sdCanon(mFeClipPath)`;
   `sdCanon` folds `/storage/emulated/0`↔`/data/media/0` and
   `/storage/<vol>`↔`/mnt/media_rw/<vol>` spellings only — no
   `realpath`, no mount resolution. Trigger: copy `/a/b`, browse
   to `/x` where `/x` is a symlink (or the `/storage/<share>`
   bind mount of `/mnt/shares/<share>`) resolving inside
   `/a/b/sub`, Paste Here. `sdUnder("/x", "/a/b")` is false, so
   `treeCopy` copies `/a/b` into `/a/b/sub/b`; `treeCopyRec`
   snapshots each directory's names as it descends, so the
   freshly created `b` inside `sub` is itself copied, then its
   `b`, deepening until path-length or ENOSPC stops it — a
   self-replicating tree filling the card/share, reported only
   as "Copy failed." A Move does the same copy first. This is
   the guard the comment at `:657-658` claims ("would recurse
   forever") failing on the two aliasing mechanisms this
   browser itself presents (symlink rows are shown as plain
   folders; shares are bind-mounted under both spellings).
   Fix: resolve both paths (`realpath` on the browse path and
   clipboard, on the worker) before the containment check, or
   have `treeCopy` refuse a destination whose real parent is
   inside the source.

3. **Render-thread filesystem work remains on the paths the
   worker design exists to protect** (`feShowInfo` `:442-503`,
   rename callback `:676-690`, paste preparation `:655-667`,
   `nanoRemovePath` `:393-396`). Information `stat()`s the row
   inline — including share rows, where the contents count is
   carefully avoided (`:477-478`) but the `stat` of the mount
   point itself, the exact call `mountedShareNames` refuses to
   make on a dead server, is not — and `opendir`/`readdir`s a
   whole local directory inline for the count. Rename runs
   `renameNoReplace` synchronously in the OSK callback. Paste
   runs up to 999 `lstat`s in `feUniqueDest` (`:165-181`) on
   the render thread, on what may be a NAS folder. And
   `nanoRemovePath`, this file's public delete for the media
   menus, is a synchronous recursive `treeRemove` called from
   the dialog handler (`NanoMenuPS3Menu.cpp:13573`) and the
   music/video delete paths — deleting a large folder on a
   share blocks the render thread for the whole walk, with no
   progress, while the File Explorer's own delete of the same
   folder is async. Trigger for all: dead/slow share (the
   browser's stated purpose is copying to/from a NAS) →
   watchdog abort at 8 s, Back dead. Extends the PS3Folder
   review's Scan Folders instance to this file's own verbs.
   Fix: route info/rename/unique-name/media-delete through the
   same worker pattern; show cached data meanwhile.

### Medium

4. **Copy/move/delete have no progress, no cancel, and no
   deadline; a dead share wedges the explorer and game launch
   for the life of the process** (`feStartOp` `:504-521`,
   `feTick` `:568-608`). Only archive ops get the progress
   dialog and cancel flag; a copy to a hung NAS sits in
   `mFeOp` forever, `feAction` refuses every further operation
   (`:611`), and `mFeOp` also blocks launch
   (`NanoMenuSystem.cpp:384,408`) with only a toast. There is
   no way to abandon it short of killing nano. Archive index
   loads are the opposite excess: `feEnterArchive` (`:348-365`)
   spawns an unbounded detached `readIndex` per entry with no
   cap or cancellation, so bouncing in and out of large
   archives on a share stacks workers each holding a full
   index (index size itself already filed under NanoArchive).
   Fix: progress + cancel for tree ops (the `Hooks` machinery
   in `nanofilejob::run` already supports it), a deadline or
   abandon path that at least frees the UI gate, and a
   single-flight archive loader.

5. **Path-only identity: clipboard, delete target, and the open
   archive act on whatever now lives at the path**
   (`mFeClipPath` `:651-652`, `mFeDeleteTarget` `:695`,
   `mFeArcPath`/`mFeArcIndex` `:348-390`). Nothing pins
   device/inode or a generation. Copy a folder, leave, let
   another program (Syncthing, MTP, a game) replace it, paste
   a Move: the replacement is moved and deleted. The listing
   cache has no invalidation on external change (filed under
   PS3Folder), so rows themselves can name recreated objects.
   Inside an archive, replacing the archive file while
   browsing leaves the old index on screen; Extract then reads
   the *new* archive by the old entry names — a different
   file's contents extracted under a listing the user
   inspected. Fix: capture `(st_dev, st_ino)` (and size/mtime
   for archives) with the clipboard/target/index and re-check
   on the worker before acting.

6. **A whole class of entries is invisible or mislabelled:
   dotfiles, dangling links, special files, and symlink
   identity** (listing worker `NanoMenuPS3Folder.cpp:662-676`
   skips `d_name[0] == '.'`, `stat()`s following links, and
   keeps only dirs/regular files; this file presents the
   result as the folder). The explorer cannot see or manage
   `.config`, `.retroarch`, or any dotfile tree — the folders
   a root file manager is most often opened for — nor a
   dangling symlink (it cannot be deleted from here at all),
   nor FIFOs/sockets/devices. A symlink to a directory is an
   unlabelled folder row; Information reports the *target's*
   type/size (`stat`, `:466-468`), Delete removes the *link*,
   Rename renames the link, Compress refuses it as a link
   (`NanoArchive.cpp:914`) — four verbs, two different
   objects, nothing on screen saying so. Extends the
   PS3Folder picker's symlink finding to the destructive
   verbs. Fix: `lstat` in the worker, carry link-ness in
   `FbEntry`, label links with their target, and show
   dotfiles (at least behind the same listing).

### Medium-low / low

- **Inert rows still offer verbs.** The Loading…/empty-folder
  placeholder (`:252-258,278-286`) and the archive-root `..`
  get Copy/Move/Rename/Delete/Extract menu entries that
  silently no-op on the empty/outside payload; Paste Here on
  the placeholder works, which is the one useful case, by
  accident of `:655`. Menu construction should key off row
  kind, not payload emptiness discovered in the handler.
- **Move-paste into the same folder silently clears the
  clipboard** (`:660`): no dialog, no toast; the user's cut
  is gone and nothing says why. Copy-paste in place creates
  " copy" as designed.
- **`feCanCompress` is lexical** (`:341-346`): a symlinked
  folder under `/storage/<x>` pointing at `/storage` itself
  passes, and only `compressToZip`'s `statfs` tmpfs check
  saves the zip from RAM. The guard duplicates a check the
  callee already does properly.
- **Truncation:** delete title at 320 bytes (`:697`), share
  label at 256 (`:270`), `feFmt` messages at 1024 (`:64-71`)
  — long names/paths are cut mid-UTF-8 in exactly the dialogs
  meant to identify the object (see finding 1).
- **Archive listing rebuilds on the render thread**,
  re-scanning and sorting the whole index per folder
  (`:306-339`); with the unbounded index already filed, a
  large archive makes every navigation step O(n log n) UI
  work. Duplicate file entries also render as duplicate rows
  with identical payloads (identity filed under NanoArchive;
  the row duplication is this file's).
- **No tests.** The pure helpers and the guard logic
  (unique-name, stem, under-check, extract/compress message
  mapping) are exactly the host-testable part, and none of it
  is linked by any test; the orchestration (menu → action →
  worker → tick) is exercised only on device.

## Checked and cleared

- Worker lifetime: `feStartOp`/`feStartArchiveOp` capture only
  the shared result block and value strings; teardown mid-op
  cannot use-after-free `this`. Result publication is
  release/acquire ordered (`done` after `ok`/`result`).
- Archive view is genuinely read-only: `feAction` returns
  before copy/move/delete/rename/paste when `feInArchive()`,
  and `..` at the archive root is outside the guard.
- `feUniqueDest` exhaustion returns empty and paste refuses
  rather than clobbering (the check-then-create race against
  a concurrently created destination is the NanoFileJob
  destination-trust finding, not re-filed).
- Rename is no-replace and strips `/` from the typed name;
  it cannot escape the folder or overwrite a sibling.
- Archive load adoption checks `job->path == mFeArcPath`, so a
  superseded load cannot install its index; failure defers
  its dialog until no modal is up, as does op reaping
  (`feTick` `:585-590`) — result dialogs do not clobber a
  pending confirm.
- Progress-dialog cancel detection by body identity is
  fragile but sound in the reachable flows: a replacement
  dialog is distinguished, and only an actual close sets
  cancel.
- Extract/compress result messages faithfully surface the
  `nanoarc` counters (skipped existing/unsafe/link/encrypted,
  rollback) rather than a bare success.

## Refactors, in leverage order

1. Give rows an identity: a row-kind enum (entry / parent /
   root / share / placeholder) plus `(dev, ino)` captured by
   the listing worker, carried through menu context,
   clipboard, and delete target; guard verbs by kind and
   re-verify identity on the worker. This closes findings
   1, 5, and the inert-row menu in one move.
2. Resolve real paths for containment (self-paste, compress
   parent, archive identity) on the worker, replacing
   lexical `sdCanon` comparisons for safety decisions.
3. One async file-op service for info/rename/unique-name/
   media-delete/copy/move/delete with progress, cancel, and
   a deadline, replacing the four ad-hoc patterns
   (detached op, archive op, synchronous calls, listing
   worker) — the `nanofilejob::run` Hooks shape already
   fits.
4. Extract the pure helpers (path join/parent/stem,
   unique-name policy, message mapping) into a host-tested
   unit shared with the folder browser, deleting the
   duplicated size formatter.

## Gaps

- No build, device run, or share/FUSE timing test; watchdog
  and recursion consequences are from code reading plus the
  documented 8 s abort, not observed on hardware.
- Whether the `..`-row and share-row destructive verbs are
  reachable on every theme's side menu was verified in the
  shared XMB menu construction only; flat-theme menus reuse
  it per `NanoMenuPS3Menu.cpp` comments, not independently
  traced.
- Linux behaviour of `/storage` bind mounts and share paths
  assumed from the rootfs layout comments; not verified
  against a running Linux image.
