# Adversarial review: `tools/nano-tree/nanotree/importer.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (837 lines). At current linux-next
`b7f38abd` the file is +5/−3 (incoming patch read in path order, and
the conflict hint gains `--framework-of MERGE_HEAD`); PR #164
(`af0ddc04`) does not touch it. Every finding below stands at tip and
survives #164. Deduped against the `prefs.py` review (key scanning,
not this module) and the `test_nano_tree.py` review (fixture shape,
import-tree run once then cloned, three of four importer conflict
kinds and rename/symlink sections never presented — cited where this
module's behaviour is what goes unpinned). Evidence: full read of the
module plus its helpers (`compose.write_file`/`worktree_entries`/
`composed_entries`, `config.Upstream`, `gitcache.Fork.ignored`/
`Cache.cat_blobs`, `regen.regen_bytes`), the real `upstream.json`,
and host probes importing the base module (three_way mode cases,
add/add, rename-vs-modify, apply_plan against a symlinked
destination, a symlink-mode write, and broken-symlink delete/asset
paths). No full import run against the real tree, no device.

## Verdict

The shared core is the right architecture: one per-path three-way
(`three_way`) reused by import-patch, import-base and the fork-merge
driver, fork-only incoming changes turned into conflicts instead of
vanishing, base mismatches refused, and the series-exactness check
before a driver merge is called clean. The weaknesses are that the
four entry points wrap that core in divergent guards — the dirty-tree
check, fork-only exclusion, conflict staging and `deleted`
maintenance each exist on some paths and not others — and that
several state changes are committed (staged, saved, written) before
the operation is known to have succeeded, with no rollback.

## Medium-high

### 1. `import-patch REF` has no dirty-nano guard; uncommitted work rides into the regenerated patch

The no-REF form refuses unstaged/untracked nano/ files
(`:358-365`, android-safety-4) and the merge driver refuses any
uncommitted nano/ (`:724-730`). The REF form checks nothing:
`import_blocks` composes M from `worktree_entries` (dirty and
untracked files included, `compose.py:42-79`) and the closing
`regen_bytes(..., nano=None)` rebuilds the block from the working
tree again (`regen.py:104-106`). A dirty tracked file the incoming
patch does not touch produces no plan write, so nothing looks wrong,
but its uncommitted content is baked into the written series and
`block.sha256`; `check_files` compares the *index* against the
block, so it can pass while the committed nano/ does not produce
the committed patch. An untracked file under nano/ is likewise
absorbed into the patch with no nano/ file ever staged for it. This
is exactly the divergence the other two paths were hardened
against, reachable by choosing the documented REF form.

### 2. Conflicted imports are staged, markers and all

`import_blocks` stages its result by default (`:318-322`), and
`plan.write` includes files with conflict markers left in them
(`:137-140`). So `import-patch` on conflict returns 1 telling the
user to resolve and `git add` (`:387-391`), but the marker files
are already in the index: committing without resolving — or
resolving in the editor and committing without re-adding — commits
the markers. `import_base` does the same (`:826-833`: stage, then
report conflicts and return 1). Git's own merge leaves conflicted
paths unmerged for this reason; here the index asserts a resolution
nobody made. The fork-only conflict path (`:308-317`) likewise
stages the rest of the import around a change it just said would be
lost.

### 3. `import-base` saves the new base before applying anything; failure or conflict strands the tree between bases

`cfg.base = new; cfg.save()` runs before `apply_plan`, staging and
regen (`:818-837`). If applying fails partway, or conflicts are
reported, `upstream.json` already names the new GammaOS base while
nano/, the series and `block.sha256` still describe the old one —
and re-running `import-base NEW` no longer computes the same plan,
because `old_tree` is now read from the new base (`:810`), so the
three-way's O side is wrong. Recovery is manual archaeology across
four files. The `deleted` list has the matching hole: an asset
deleted under the old base that the new base carries unchanged
(`o == t`) is skipped by `three_way` (`:90-91`) and never reaches
the `deleted.discard` in `apply_plan` (`:156`), so it stays deleted
from the composed tree forever, with no conflict and no message.

### 4. `import-tree` deletes tracked files that happen to be ignored, and never maintains `deleted`

The source file list is filtered through `fork.ignored`, which is
explicitly "tracked or not" (`gitcache.py:122-135`), and the
deletion sweep then removes every tracked nano/ file not in the
keep set and not fork-only (`:304-313`). A tracked file present in
the applied source but matched by an ignore rule (a `*.o`-style or
local-config pattern) is therefore deleted from nano/ and staged as
a removal, logged only as "skipped (ignored)" plus "removed".
Separately, `import_tree` never updates `cfg.deleted`, unlike
`apply_plan`: an asset the applied tree no longer has is removed
from nano/ but not recorded deleted, so regen composes it back from
the base and the patch resurrects it; an asset that reappears
differing is written while still listed deleted, which
`check_files` then reports after the damage (`nano_tree.py:171-177`
runs the check only after the import). The A.2 invariant is
maintained by two of the three importers.

### 5. Symlinks are neither preserved nor refused; a symlinked destination is written through

Modes flow through `three_way`/`apply_plan`/`stage` as if only
`100644`/`100755` existed. Probe-verified: an incoming symlink
(`120000`) is written as a regular file containing the target path
text, `modes` records `120000`, and `stage`'s chmod logic
(`:192-200`) silently ignores it, so the index gets a plain file —
the link is lost with no conflict. In the other direction,
`apply_plan` writes via `compose.write_file`, which opens the
destination path directly: probe-verified, a pre-existing symlink
at `nano/f.txt` pointing outside the repo had its target truncated
and replaced with the imported bytes, the link itself left in
place. And deletion uses `os.path.exists` (`:161`, `:172`), so a
broken symlink at a path being deleted — or at an asset path that
now equals the base — is left behind while the path is reported
touched (probe-verified both). There are no symlinks in nano/ at
base, so all of this is latent until upstream or a build tool puts
one there; nothing refuses it when it happens.

## Medium

### 6. An incoming mode-only change is silently dropped when nano/ changed the content

`three_way` skips a path outright when only their mode changed
(`o[1] == t[1]`, `:103-104`), whatever nano/ did. Probe-verified:
old `100644`, incoming `100755` same blob, nano/ content edited at
`100644` — plan writes nothing, no conflict, the executable bit the
incoming side added is lost and regen never sees it. The comment
("keep ours") only justifies the case where ours changed the mode
too; when ours kept the old mode, theirs is the only mode change
and should land. The mirror case is handled (`take-content`,
`:99-102`), which makes the asymmetry easy to miss.

### 7. Fork-merge identity is "first branch whose patch blob matches", and the merge cache is trusted blindly

`_commit_with_blob` (`:455-460`) searches GITHEAD_* variables,
merge-state refs, then *every* local and remote branch
(`:440-453`), and takes the first commit whose file at that path is
the driver's blob. Two commits can share a patch or block.sha256
blob while differing in nano/ (a branch that cherry-picked the
patch, an old step branch); `identify_fork_merge` then verifies
ours is HEAD and the merge base's blob matches (`:498-511`), but
nothing verifies the chosen theirs is the commit actually being
merged — the regenerated patch can be computed from the wrong
nano/ tree and written as canonical. The result cache
(`:531-590`) compounds it: keyed only on the three commit ids,
`*.sha256` written non-atomically before the patch is
`os.replace`d into place, no check that the cached pair agree with
each other, and both drivers (patch parts and block.sha256) can
compute concurrently into the same `.tmp` name. A torn or stale
pair is served for a day (`_prune_store`, `:614-622`).

### 8. The fork-merge path does not exclude fork-only paths, unlike import-blocks

`import_blocks` removes fork-only paths from O/T/M and conflicts
on incoming changes to them (`:305-317`). `compute_fork_merge`
feeds `_nano_entries_at` for all three commits straight into
`three_way` (`:575-580`): a fork-only file both sides changed
(e.g. `platform/linux/**`, the bulk of the Linux work) makes the
whole patch merge refuse as "does not merge cleanly", even though
regen excludes fork-only paths from the block anyway
(`regen.py:27-36`) and git merges those files itself. The same
reader silently drops gitlink entries (`typ == "blob"` filter,
`:475-477`), so a submodule under nano/ is invisible to the merge
computation rather than refused.

### 9. Driver success can still leave patch and nano/ disagreeing

`merge_block` returns 0 immediately when both sides' block.sha256
are equal (`:782-783`) without checking either against the merged
nano/ — two sides carrying the same stale hash pass. The non-fork
`merge_patch` path writes the regenerated series and block.sha256
into the merge while the nano/ changes it just made stay unstaged,
returning 1 with instructions (`:755-766`); a user who commits the
merge without the `git add nano` step commits a patch nano/ does
not produce, and no `check_files` runs in the driver to catch it.
Both are the android-safety-4 shape again, at the driver boundary.

### 10. No import is transactional

`apply_plan` and `import_tree` write and delete file by file
(`:152-177`, `:277-313`); `cfg.deleted` is saved after the writes,
staging after that, regen after that. A failure midway (disk full,
permission, a path that is a directory where a file belongs)
leaves a half-imported nano/ with no record of which paths were
touched, and re-running recomputes the plan against the
half-applied tree as "ours", turning already-imported changes into
apparent local edits. Combined with finding 3, the recovery story
for every entry point is "inspect four files by hand".

### 11. Smaller identity and parsing gaps

- `base_of_commit` returns None when a commit has neither
  upstream.json nor fetch_nano.sh, and the base check skips None
  (`:369-374`): an old side with no recorded base is assumed to be
  on cfg.base, and the failure surfaces later as a block that does
  not apply. Malformed upstream.json raises raw
  `json`/`UnicodeDecodeError`, not `NanoTreeError` (`:54-61`).
- `is_binary` looks only at the first 8000 bytes (`:28-29`); a
  text file with a NUL later is handed to `git merge-file` as text
  (probe-verified the predicate; merge-file's own handling then
  decides).
- `_prune_dirs` tests `d.startswith(top)` without a separator
  (`:180-188`), so a sibling `nano-evil/` counts as inside `nano/`
  if a rel path ever escapes; rel paths from git trees cannot
  contain `..`, so this is defence-in-depth only.
- `import_tree` has no overlap guard: pointing it at nano/ itself,
  its parent, or a tree containing the checkout makes the deletion
  sweep operate on the tree being read; source symlinks are
  dereferenced silently (content copied, target's mode taken), and
  a nested `.git` *file* (worktree/submodule) is imported as
  content since only `.git` directories are pruned (`:241-255`).
  Untracked stale files already in nano/ are left in place (the
  test review's unpresented case) and then absorbed by the next
  regen's `worktree_entries`.

## Cleared

Fork-only incoming changes conflict instead of vanishing
(import-blocks); recorded base mismatches refused with the
import-base hint; both-sides-changed upstream.json and
different-base merges refused in the fork driver; MARK collision
counted before splitting framework sections; series part-boundary
movement detected (`_series_merge_is_exact`) rather than committed
as a wrong concatenation; add/add produces markers plus a conflict,
binary both-changed keeps nano/'s and conflicts; asset files equal
to the base are removed from nano/ instead of tracked; ignored
source files are logged; stage passes paths via `-z --stdin`, so
spaces and leading dashes are safe; the merge driver and no-REF
import-patch dirty guards themselves are correct where present.

## Refactors, in leverage order

1. One guard set for every entry point: dirty-nano refusal (or an
   explicit `--allow-dirty` that also stages what it absorbed),
   fork-only exclusion, and `deleted` maintenance shared by
   import-tree/import-patch/import-base/fork-merge instead of
   re-derived per caller.
2. Stage only clean results: on conflict, leave conflicted paths
   unstaged (or unmerged) and stage the rest; never put marker
   files in the index.
3. Make import-base (and apply_plan generally) recoverable: save
   cfg.base last, or record the in-progress import so a re-run
   resumes the same plan; reconcile `deleted` against the new
   base tree explicitly.
4. Decide symlinks: refuse mode `120000` (and gitlinks) with a
   conflict, unlink symlink destinations before writing, and use
   `lexists` for deletions.
5. Fix the mode-only arm of three_way to take theirs when ours
   kept the old mode.
6. Identify the incoming commit by merge state first and verify it
   (e.g. MERGE_HEAD ancestry) before falling back to blob search;
   write the merge cache pair atomically under a lock and verify
   sha against the cached patch's block on read.

## Gaps

No end-to-end import against the real 15-part series or a real
GammaOS base (cache not present on this VM); fork-merge driver
behaviour read and probed at unit level, not run under a real
`git merge`; Windows mode fallbacks in import_tree read, not
executed; tip delta by diff.
