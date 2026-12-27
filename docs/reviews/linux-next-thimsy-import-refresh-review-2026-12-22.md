# Adversarial review: `linux/tools/thimsy-import/thimsy_import/refresh.py`

Reviewed at queue base `373eaef6` (391 lines). Byte-identical at
current linux-next tip `ee99a5853` (same blob `fbc422da`; the tip
delta under `linux/tools/thimsy-import/` and
`linux/tests/thimsy_import/` is kernel-critical fragment data and
its conformance fixture only), so every finding stands at tip.
Review only — no fixes. Evidence: full read of the file, its
callers (`cli.py` `_refresh_series`, `linux/tools/kernel_patches.py`),
`patches.py`, and `linux/tests/thimsy_import/test_refresh.py`, plus
host probes of the base module against GNU patch 2.7.6 with
synthetic tarballs (each "probe-verified" claim below was run).
Deduped against PR #160: the `thimsy_import/cli.py` review (exit-code
leaks in `cli.main`, recorded-state trust, identity collisions —
cited, not re-raised), the `thimsy_import/firmware.py` review
(patch-reading shapes there), and the `test_firmware.py` review.
No prior PR #160 report covers `refresh.py` itself.

## Architecture verdict

The core idea is sound and the verification step is the right
instinct: apply the series in order to the tarball's files, keep
zero-fuzz patches byte for byte, regenerate only the hunks of
sections that needed fuzz, then prove the rewritten patch
reproduces the fuzzed result at `-F0` before anything is written.
Fail-closed stops (creation sections needing fuzz, unreadable
hunks, non-regular tarball members) are consistent with the rest
of the importer.

The weakness is that the scratch tree is treated as the real tree
and a dry run is treated as an apply, when neither holds. GNU
patch's dry run does not simulate earlier sections of the same
patch, and the real apply that follows it is never checked, so
`check_series` — the tool whose whole job is predicting
Buildroot's patch step — is wrong in both directions on
constructible inputs. Second: a section is identified only by its
`---`/`+++` lines, so rename/copy/mode sections are invisible to
the extraction that is supposed to stage their files. Third: paths
from patch headers and tar members are joined onto the scratch
tree without confinement, so the one place upstream text becomes
filesystem writes is the one place with no validation.

## Medium-high

1. **The dry run is the verdict and the real apply is unchecked —
   `check_series` fails patches Buildroot applies and passes
   patches Buildroot fails.** `check_series` (`:343-353`),
   `refresh_series`' clean path (`:304-308`) and `_refresh_one`'s
   clean-section path (`:269-272`) all dry-run at `-F0`, then call
   `px.apply(...)` and discard its result. Probe-verified both
   directions:
   - False failure: a patch that creates `b.c` in one section and
     modifies it in a second, and a patch whose second section of
     `a.c` depends on the first section's change, both apply
     cleanly for real but fail the dry run (GNU patch does not
     simulate earlier sections), so `check_series` counts them
     FAILED and `kernel_patches.py check` exits 1 on a series
     Buildroot's patch step would pass. `refresh_series` survives
     this only because its section-by-section path re-applies for
     real; the check tool has no such path.
   - False pass: with a regular file `d` in the tarball, a patch
     creating `d/f.c` dry-runs clean, fails the real apply
     ("Invalid file name d/f.c -- skipping patch"), and
     `check_series` reports `ok` and returns 0; `refresh_series`
     likewise returns the patch unchanged with no rewritten paths,
     certifying a zero-fuzz series Buildroot stops on. Any other
     dry-ok/apply-fail shape (permissions, a path component that
     is a file, a full disk) takes the same silent path, and in
     `refresh_series` every later patch is then applied to a tree
     missing the change the series claims to have made.

## Medium

2. **Rename, copy and mode-only sections are invisible to
   `touched_paths`, so their files are never staged.**
   `Section.old`/`new` read only `--- `/`+++ ` preamble lines
   (`:75-88`); a pure rename/copy/mode section has neither.
   Probe-verified: `touched_paths` is `[]` for all three, although
   GNU patch itself performs the rename and the copy. In
   `check_series` the source file is therefore never extracted
   from the tarball and the rename fails in the scratch tree
   ("Cannot rename file without two valid file names") — a false
   FAILED for a patch Buildroot applies to a tree that has the
   file; a mode-only section fails the same way ("can't find file
   to patch"). Whether it fails depends on whether some other
   patch in the series happens to touch the same path and stage
   it. In `refresh_series` the same shapes are rejected outright
   by the `_GIT_APPLY` search (`:255-256`) whenever the patch
   needs any section refreshed — including a clean rename section
   beside a fuzzy text section — and the regex searches the whole
   patch text, so a commit-message line that is exactly
   `rename from` also stops the refresh (probe-verified).
   `patches.flatten` already acknowledges rename/binary patches
   can occur in the series (it skips substitution for them); the
   committed `linux/gpl` series at base contains none, which is
   the only reason this is not live. A binary section is likewise
   invisible to `touched_paths`, but GNU patch refuses it anyway,
   so that half is consistent with the documented Buildroot
   premise.

3. **Patch-header and tar-member paths are not confined to the
   scratch tree, and quoted paths are misread.** `_strip1`
   (`:57-62`) strips one component and returns the rest verbatim:
   `--- a/../escape.c` yields `../escape.c`, `--- a//tmp/x`
   yields `/tmp/x`. GNU patch itself refuses the traversal name,
   but this module does not stop at asking patch: `extract`
   (`:229-247`) writes `dest / rel` for any tar member whose
   stripped name is in the wanted set, and `Patcher.read`/`write`
   (`:213-225`) join the same strings onto the tree — an absolute
   `rel` replaces the tree entirely under `Path` joining.
   Probe-verified: a tarball member `linux-1//tmp/.../victim.txt`
   with a patch touching `a//tmp/.../victim.txt` makes `extract`
   overwrite the file outside the scratch tree, and a
   `linux-1/../victim2.txt` member with a `../victim2.txt` patch
   path writes one level above it, both before any patch is
   applied. The callers' sha256 checks (cli, when ROCKNIX states
   one; `kernel_patches.py`, when a `.hash` line exists) mean the
   tarball is usually the pinned one, so this needs a crafted
   tarball, a missing hash, or a future caller — but the patch
   names come from the upstream tree being imported, and the
   scratch tree is the module's only confinement story. The
   benign form of the same parser gap is live-shaped: git quotes
   paths with special characters, and `--- "a/sp ace.c"` parses
   to `sp ace.c"` (probe-verified), so the file is never staged,
   the check false-fails, and a fuzzy refresh reads and rewrites
   hunks against the wrong path until verification stops it. A
   tab in a file name is likewise truncated at the tab.

4. **`extract` models a tree of regular files only, and the
   differences are observable.** Only wanted regular files are
   written, with default modes, one copy per path. Probe-verified
   divergences from the tree Buildroot patches: a wanted path
   that is a symlink or hardlink in the tarball raises "not a
   regular file" instead of staging its target; a path under a
   symlinked directory (`link/f.c` where `link -> real`) is
   staged as an independent copy, so a series patching both
   `link/f.c` and `real/f.c` is checked against two files where
   the real tree has one, and can pass here while failing (or
   double-applying) there; a tarball whose members carry a `./`
   prefix stages nothing at all (`./linux-1/a.c` strips to
   `linux-1/a.c`) and every patch then fails or creates files
   against an empty tree; duplicate members for one path are
   last-wins with the path reported twice in the (unused) return
   list. Existence-based behaviour diverges with it: GNU patch
   chooses between the old and new names of a section by what
   exists, but directories, symlinks and modes from the tarball
   do not exist in the scratch tree, so that choice can differ
   from Buildroot's. Kernel and U-Boot tarballs do contain
   symlinks; whether any currently patched path crosses one was
   not checked against the pinned tarballs.

## Medium-low

5. **A section whose old and new names differ is refreshed
   against the wrong file.** `Section.path` is the new name
   (`:86-88`), but when the old file exists GNU patch patches the
   old file in place and never creates the new one
   (probe-verified). A fuzzy `--- a/x.c` / `+++ b/y.c` section
   therefore diffs `y.c` before and after (unchanged, often
   absent), regenerates empty hunks, and only the verification
   re-apply catches it — stopping the import with "the refreshed
   patch does not give the fuzzed result: Only garbage was found
   in the patch input", which names neither the rename shape nor
   the file. Fail-closed, but a rename-with-edits patch that
   ROCKNIX applies with fuzz can never be imported with
   `--kernel-tarball`, and the message sends the operator looking
   at the wrong thing. The same keep-the-preamble choice leaves a
   refreshed section's `index` blob ids and the header's diffstat
   describing the pre-refresh patch; GNU patch ignores both, but
   the written patch no longer describes itself. A deletion
   section, despite the error text at `:275`, is not rejected
   when it needs fuzz (only creation is, via `s.old is None`).

6. **Errors from this module leak past the documented exit
   codes.** `check_series` raises `ImportError_` (unreadable hunk
   header, missing patch command, non-regular member),
   `tarfile.ReadError` (malformed tarball) and `OSError`
   (unreadable patch file) — all probe-verified — and
   `kernel_patches.py` calls it outside the `try` that maps
   `UsageError`/`ImportError_` to exit 2, so each is a traceback
   exiting 1, the code documented as "one or more patches do not
   apply". On the cli side the general traceback leak is already
   filed in the `cli.py` review; the refresh-specific sources
   feeding it are `extract`'s tarfile errors, `split`'s
   `int()` on a hunk count with thousands of digits
   (`ValueError`, not `ImportError_`), and `Patcher.write`
   unlinking a path that is a directory or other non-regular
   file (`read` returned `None`, so verification restores by
   deletion).

7. **Continuation after a failed patch is polluted by patch's
   own artifacts, and `series_dirs_patches` silently skips
   shapes Buildroot would attempt.** `check_series` applies a
   failed patch with fuzz "as far as it goes" (`:352`), which
   leaves `.rej` (and potentially `.orig`) files in the scratch
   tree that the real tree would not have, since Buildroot stops
   at the failure. Probe-verified: a following patch that creates
   `a.c.rej` then false-fails ("would create the file a.c.rej,
   which already exists"), cascading the count. In
   `series_dirs_patches` (`:357-369`), a subdirectory named
   `*.patch` is silently skipped where Buildroot's
   `ls -d *.patch` hands it to the patch step to fail on, and a
   file name that is not valid UTF-8 raises `UnicodeEncodeError`
   from the C-locale sort key instead of sorting by its bytes.

8. **The Buildroot/ROCKNIX flag contract is hardcoded with
   nothing tying it to the versions in the tree.** `APPLY_F0` and
   `APPLY_FUZZ` (`:40-42`) restate Buildroot 2026.08.2's
   `apply-patches.sh` line 119 and ROCKNIX's `scripts/unpack`
   default as literals. The cli guards hash the unpack block, so
   a ROCKNIX flag change stops the import for review, but a
   Buildroot bump that changes its patch options changes nothing
   here: `check_series` keeps certifying against the old flags
   with no guard, version check or test naming the coupling.
   Smaller costs in the same vein: `extract` streams and
   decompresses the whole tarball even after every wanted file
   is found and reads each member fully into memory, and
   `unified_hunks` runs `difflib.SequenceMatcher` over the whole
   before/after files, which is quadratic on large repetitive
   kernel files; both are import-time costs only. Refreshed-path
   lists can also repeat a path when two sections of one file
   are rewritten, and that duplicate is what `rocknix.json`
   records.

## Checked / cleared

Split/join round-trips byte for byte, including the format-patch
trailer and the mailer-ate-the-space context line; the rewritten
patch must reproduce the fuzzed result at `-F0` on the restored
files or the refresh stops, and nothing is written by this module
outside the scratch tree in the normal path; a creation section
needing fuzz stops rather than guessing; GNU patch's own refusal
of `../` names means the traversal in finding 3 cannot be driven
through the apply step itself; the callers check the tarball name
and, when a hash is recorded, its sha256 before calling in; the
committed series at base has no binary/rename/copy sections;
where each fuzzed hunk landed was hand-read for the current
series (BUILD-12), so the inherent wrong-landing risk of fuzz is
a reviewed process step, not an unexamined one — though the
report and `rocknix.json` record only the rewritten paths, not
the offsets, so a future re-refresh gets no such signal from the
tool itself. `test_refresh.py` covers split/join, the fuzzy
rewrite, byte-identical clean patches, the unappliable stop and
the re-import guard; none of the shapes in findings 1–7 is
presented there.

## Refactors, in leverage order

1. Make the real apply the verdict: apply once for real in the
   scratch tree and check its result, instead of dry-run-then-
   unchecked-apply. That fixes both directions of finding 1 and
   the dependent-sections false failure in one move; keep the
   dry run, if at all, only to produce the failure message.
2. Stage what a section names, not only what `---`/`+++` name:
   parse `diff --git`, `rename from/to`, `copy from/to`, mode and
   binary sections into `touched_paths`, and either refresh them
   or stop with a message naming the section shape. Match the
   git-apply rejection against section preambles, not the whole
   patch text.
3. Confine every path at the seam where upstream text becomes a
   filesystem path: reject absolute, `..`, empty-component and
   quoted-unparsed names in `_strip1` (or unquote git's quoting
   properly), and assert in `extract`/`Patcher` that the joined
   path stays under the tree.
4. Stage the tarball faithfully for the paths that matter:
   resolve symlink/hardlink members to their targets (or stop
   naming the path), handle a `./` top component, and stop on
   duplicate members instead of last-wins.
5. Refresh a section against the file GNU patch actually wrote
   (old name when it exists), or stop up front naming the
   old/new-name shape; regenerate or drop the stale `index` and
   diffstat lines of a rewritten patch.
6. Map this module's errors at its boundary: wrap tarfile and
   `OSError` failures in `ImportError_`, and move the
   `check_series` call inside `kernel_patches.py`'s exit-2
   handling. Clean `.rej`/`.orig` artifacts between patches in
   `check_series`, or record that continuation is approximate in
   the count it returns.
7. Tie `APPLY_F0` to the Buildroot version the tree pins (a
   guard or a test that names both), so a Buildroot bump forces
   the flags to be re-read.

## Gaps

Static review plus host probes against GNU patch 2.7.6 on this
machine; the laptop's patch (Git for Windows) and the relay's
resource state (red at review time, tiny jobs only) meant the
existing suite was not re-run on the laptop, and `test_refresh.py`
was read, not executed, in the extract. Buildroot's
`apply-patches.sh` behaviour beyond the flags quoted in the
module docstring (binary patches, `*.patch` directories) is from
the documented `ls -d *.patch` order and the docstring, not a
Buildroot run. No pinned kernel/U-Boot tarball was available, so
whether symlink-crossing or rename shapes are live in the current
series is checked only against the committed patches (none) and
not against the tarballs. Dedupe by prior report text.
