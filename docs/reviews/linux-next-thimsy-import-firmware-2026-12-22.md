# Adversarial review: `linux/tools/thimsy-import/thimsy_import/firmware.py`

Reviewed at queue base `373eaef6` (1,105 lines). Byte-identical at
current linux-next `5567085d` and on PR #164 (`af0ddc04`), so every
finding stands at tip and survives #164. Review only — no fixes.
Evidence: static review plus host probes of the base module (each
"probe-verified" claim below was run); the existing suite passes at
base (`test_firmware.py`, 40 tests OK, run from a base archive extract
with its fixtures). Deduped against the `linux/tools/catalog.py`
review (duplicate/clashing firmware paths passing `check` and
collapsing in `lock`/`export`, `source.path`/`tag`/`commit`
interpolated unvalidated into URLs — cited, not re-raised; the
producer-side halves here are marked as extensions).

## Architecture verdict

The shape is right and unusually disciplined for an importer: ROCKNIX
and linux-firmware are read as data, never run; unknown install lines
stop the import; a pattern matching nothing stops it; a
`scripts/cleanup.sh` stops it; licence is recorded, never a filter.
The generated document at base is clean (rk3566: 306 entries, no
duplicate paths, one remove fix).

The weakness is the dual of that discipline: several *known* shell
shapes are translated to a model that silently differs from what the
shell would do, instead of stopping. `else` branches, case-pattern
labels, `cp -r dir/*` dotfile/link semantics, and the build system's
patch search are all in that class — each is a plausible upstream
edit away from a firmware set that is wrong with no error anywhere,
which is exactly the failure the fail-closed lines exist to prevent.
Secondary: the copied tree's invariants (links resolve, no
file/directory clash, one source per destination) are nowhere
validated, so malformed WHENCE/overlay input becomes plausible
entries instead of an import stop.

## Medium-high

1. **`else` branches are modelled with the `if` condition, not its
   negation.** `else` is a known line (`:451`) and `read_fixes`
   (`:484-538`) never flips the open condition on it. Probe-verified:
   `if DEVICE=RK3566 … rm a.bin … else … rm b.bin … fi` records both
   removes under `family=RK3566` — `b.bin` is removed for the family
   ROCKNIX keeps it for, and kept for every other family. The
   contrast is telling: `elif` is not a known line and stops the
   import (probe-verified), so the one branch form that is silently
   wrong is the one that was whitelisted. Same hole for an `else`
   under the structural `find_file_path` if: fixes there inherit
   only the enclosing family condition.

2. **Only top-level `patches/*.patch` are read; the build system's
   patch search is much wider and the rest is silently ignored.**
   `collect` (`:842-855`) globs `kf / "patches" / "*.patch"` only.
   The importer's own `patches.py` documents `scripts/unpack`'s
   order for a package: `patches/*.patch`, `patches/$PATCH_ARCH/`,
   `patches/<d>/` for `PKG_PATCH_DIRS`, `patches/$PKG_VERSION/`
   (and `…/$PATCH_ARCH/`), plus the project and device patch dirs
   for the package. A kernel-firmware patch landing in any of those
   — the normal LibreELEC idiom for an arch- or version-specific
   firmware fix — changes what ROCKNIX installs (patched WHENCE
   entries, patched bytes) and this module never sees it: no
   `not_installed` record, no guard diff (`guard_blocks` hashes only
   `post_patch`/`makeinstall_target` text, `:1063-1084`), no report
   line. If the patch adds a WHENCE entry a `.dat` pattern needs,
   the import stops loudly on the pattern; if it only changes bytes
   or a licence of an already-listed file, the document silently
   describes the unpatched file. The kernel series in the same tool
   reuses the full search (`patches.source_dirs`); firmware
   re-implements a one-directory subset.

3. **extra-firmware case labels are stored literally; wildcard and
   pattern branches never match, duplicate labels take the last.**
   `extra_firmware_dirs` (`:629-664`) accepts `*` and `RK35*` as
   label text (its regex allows `*`), and `collect` looks the family
   up exactly (`:949`). Probe-verified: a `*) cp -a COMMON/* …`
   default branch yields `{'*': 'COMMON'}`, so a family with no
   explicit branch is recorded `files: 0`, "its install copies
   nothing for \<family\>" — while ROCKNIX copies COMMON. A repeated
   label keeps the *last* branch (probe-verified); shell `case`
   takes the first match. Both are silent: the package record looks
   like a deliberate nothing-to-copy.

4. **Overlay and extra-firmware collection does not match
   `cp -r dir/*` / `cp -a dir/*`: top-level dotfiles are included,
   symlinks are flattened or dropped.** `collect` walks both trees
   with `rglob("*")` (`:835-841`, `:953-958`), which yields dotfiles;
   the shell glob in `post_patch` (`cp -r ${PKG_DIR}/extra-firmware/*`,
   per the fixture's package.mk) and in extra-firmware's
   `cp -a <dir>/*` never matches a leading dot at the top level. A
   top-level `.hidden` overlay file is modelled as installed
   firmware ROCKNIX does not ship (and a `.dat` pattern can then
   select it). Symlinks diverge the other way: `cp -r`/`cp -a`
   preserve them as links (host-verified), but the overlay walk
   keeps only `p.is_file()` — a symlinked directory and everything
   under it vanish from the copied tree with no record — while
   extra-firmware lists a symlinked directory as one file entry
   whose contents are missing, and a symlinked file as a regular
   entry with the *resolved* content's sum (`:959-962`) but a
   download path that, fetched raw from GitHub, returns the link
   target text, not those bytes: the recorded sha256 can never
   match the download. No `link_to` is recorded in either walk, so
   the install cannot reproduce the link ROCKNIX ships.

## Medium

5. **Dangling, cyclic and self links in WHENCE become ordinary
   file entries.** `build_tree` (`:329-342`) chases link targets
   with a seen-set that terminates cycles by stopping mid-loop, and
   never checks the final target exists. Probe-verified: `l.bin ->
   missing.bin` yields a node whose source path is `missing.bin`;
   `x -> y -> x` yields each as a link to the other with the other
   as its source path; `self -> self` yields a node whose
   `link_to` equals its path, which `_entry_from_node` then
   suppresses (`:758`), leaving a plain linux-firmware file entry
   for a path that is a symlink in the tarball. ROCKNIX's
   `cp -Lv` fails on a dangling/cyclic link and stops its build;
   here a `.dat` pattern selecting one produces an entry that only
   fails much later (tarball member missing at install/lock), or
   not at all. Duplicate WHENCE entries compound it: licence is
   first-wins (`setdefault`, `:90`) while the link target is
   last-wins (`:92`) — probe-verified a repeated `Link:` keeps the
   first block's licence with the second block's target, a pairing
   no WHENCE block ever stated. A file/directory clash is likewise
   unvalidated: WHENCE `File: a` plus `File: a/b.bin` builds a tree
   where `glob("a")`/`walk("a")` return only `a` (probe-verified) —
   `a/b.bin` is reachable only via `a/*`, and no real filesystem
   state corresponds to the model.

6. **`apply_fixes` reports fixes applied that did nothing, and
   treats copy/move destinations as directories unconditionally.**
   Probe-verified no-ops recorded in the applied list: `remove`
   with a trailing slash (`dir/` matches nothing — `seg_match`
   splits it into `["dir", ""]`), `remove` matching no file,
   `move` from a missing folder, and `move` whose `from` contains
   a glob (`mv ${FW}/brcm/*.bin …` is accepted by `_MOVE` and
   matches no prefix). Shell `rm -fr dir/` removes the tree and
   `mv` of a missing source fails the build; the document's
   `fixes` list claims all four happened. Destination semantics
   are assumed, not read: `copy a/b.bin c/renamed.bin` becomes
   `c/renamed.bin/b.bin` (probe-verified) where `cp -Lv` creates
   the file `c/renamed.bin` when `c` does not exist as a directory
   in the installed set; `move` onto an existing file silently
   overwrites it and `link_to` silently overwrites an existing
   stem file (probe-verified: an installed `stem` is replaced by
   the link), where `ln -s` would fail. `link_to` also only
   considers installed *files*; the shell loop iterates directory
   matches too.

7. **Patch reading loses licence changes and files with spaces,
   and counts mode-only changes as content changes.**
   `patch_whence` (`:397-421`) raises on a removed `File:`/`Link:`
   line but not on a removed `Licence:` line, and parses only added
   lines in isolation: a patch that changes a block's licence
   produces an empty Whence (probe-verified) and the old licence is
   kept; a patch that adds a `File:` under an unchanged context
   `Licence:` line records licence `""` (probe-verified) — "no
   usable licence" for a file WHENCE licences. `patch_files`
   (`:365-388`) keys on `^diff --git a/(\S+) b/(\S+)$`, so a path
   with a space (git-quoted or not) is silently not a patched
   file — no stop, unlike rename/delete/binary which all stop —
   and a mode-only diff is recorded `"changed"`, re-sourcing the
   entry to `thimsy-release` although its bytes are the tarball's.

8. **`package_var` is first-match, double-quotes-only, and blind to
   conditionals — a second, weaker package.mk reader beside
   `LinuxMk`.** `:223-225`: probe-verified `PKG_VERSION="1"` then
   `PKG_VERSION="2"` reads `1` (shell: last wins); single-quoted
   and trailing-comment forms read `None`. It feeds the
   linux-firmware tag/url/sha256 (`:826-832`) and every
   FIRMWARE package's version/licence/site (`:937-939`), so a
   conditional or repeated assignment — normal in LibreELEC
   package.mk files — silently pins the wrong tarball identity or
   drops the URL to `None`. The same file already imports
   `LinuxMk` for function blocks; variable reading was re-done
   with a regex.

9. **`parse_builtin_block` assumes every `cp` destination is a
   directory and ignores the lines that state the result.**
   `:1042-1060`: `cp …/a/b.bin ${PKG_BUILD}/external-firmware/c/renamed.bin`
   becomes dest `c/renamed.bin/b.bin` (probe-verified, same class
   as finding 6); `cp -r …/.copied-firmware/brcm …/external-firmware/`
   becomes a single builtin *file* entry named `brcm`
   (probe-verified) — the directory's contents never enter
   `CONFIG_EXTRA_FIRMWARE`. `FW_LIST=` and the
   `scripts/config --set-str CONFIG_EXTRA_FIRMWARE` line are
   skipped unread (`:1048-1049`), so if the block's stated string
   ever differs from the cp-derived list (an appended name, a
   second `--set-str`), `extra_firmware_value` (`:1026-1033`)
   silently disagrees with what ROCKNIX builds into the kernel.
   The hash guard on the block catches edits, but the translation
   of the current shape is assumed, not checked against the
   block's own statement.

## Medium-low

10. **Shell-glob fidelity gaps in `CopiedTree.glob`/`seg_match`.**
    POSIX bracket classes and backslash escapes are shell syntax
    the model reads through `fnmatch`: probe-verified pattern
    `a[[:alpha:]].bin` matches nothing (shell: `ax.bin`) and
    `a\*.bin` matches nothing (shell: the literal `a*.bin`). The
    first fails loudly as a missing pattern; a class pattern that
    happens to match a one-character name from the set
    `[:alpha:]` would silently select the wrong file. `children()`
    (`:275-281`) also rescans every node and re-sorts every
    directory on each call, so expansion is quadratic in tree size
    per pattern segment — an import-time cost only, but
    `find_package` (`:183-193`) similarly `rglob`s the whole
    packages tree on every call (once per FIRMWARE package, twice
    more in `guard_blocks`) and does not descend symlinked package
    directories.

11. **Destination uniqueness is first-wins in `collect`, and
    cross-kind duplicates are emitted.** Extension of the
    catalog.py duplicate-path finding, producer side: the `seen`
    key (`:1010-1018`) is `(path, load, kind, package)`, so two
    builtin copies to one dest from different sources keep the
    first (shell `cp` order: last wins) with origins merged, and
    an extra-firmware file at a path kernel-firmware also installs
    yields two entries for one destination — ROCKNIX installs one
    over the other; the document lists both and lets
    `fwinstall.problems()` refuse the package later. A missing
    extra-firmware subdir and an empty one are also
    indistinguishable (`:950-981`): both become the unexpanded
    `*` entry with a note telling the operator to pass
    `--extra-firmware`, even when it was passed and the checkout
    simply has no such folder at that commit.

12. **Dead and half-modelled surface.** `condition_holds`
    (`:541-556`) implements `kernel_config` and
    `firmware_package` conditions that `read_fixes` can never
    produce — only the tests construct them, so the document's
    `fixes[].when` vocabulary is wider than the reader's, and a
    future reader emitting them would bypass the unknown-line
    stop. `Node.installed()` (`:239-243`) shares the `source`
    dict with the tree node. `purpose()` (`:690-714`) is a
    path-prefix guess recorded as fact in every entry (qcom
    `a\d{3}_` → gpu, anything unlisted → other) with the override
    living in the catalog, so a misclassification is only visible
    downstream.

## Checked / cleared

Pattern matching nothing stops the import; unknown makeinstall
lines stop it; `cleanup.sh` presence stops it; patch rename /
delete / binary stops it; `.dat` list order and `find_file_path`
search order match the documented ROCKNIX order; unknown /
not-redistributable WHENCE licences record as unknown rather than
dropping the file; output ordering is sorted and deterministic;
the committed rk3566 `firmware.json` at base has no duplicate
paths and its single fix is the arch-conditional remove the reader
models correctly; `test_firmware.py` passes 40/40 at base.

## Refactors, in leverage order

1. Make the known-shape translations fail closed or faithful:
   negate on `else` (or stop on `else` like `elif`), match
   extra-firmware labels as shell `case` patterns with
   first-match wins, and walk overlay/extra-firmware with
   `cp -r dir/*` semantics (no top-level dotfiles, links recorded
   as links).
2. Read kernel-firmware patches through the same search
   `patches.py` already models for the kernel (arch / version /
   `PKG_PATCH_DIRS` / project / device dirs), or stop when any of
   those directories exists for the package; extend the guard to
   their presence.
3. Validate copied-tree invariants at build time: every link
   resolves acyclically to a listed file, no path is both file
   and directory, duplicate WHENCE entries agree; stop the import
   otherwise, as `cp -Lv` would stop ROCKNIX's build.
4. `apply_fixes` should report what it matched: a fix matching
   nothing, a move from a missing/glob source, or a copy/link
   overwriting an existing destination should stop or be recorded
   as such; destination-as-directory should be checked against
   the installed set.
5. Read package variables through `LinuxMk` (last assignment,
   quoting forms) instead of `package_var`; check
   `parse_builtin_block`'s derived list against the block's own
   `FW_LIST`/`--set-str` statement.
6. `patch_whence`: stop on a removed/changed `Licence:` line and
   take context licence lines into account; `patch_files`: stop
   on a `diff --git` line it cannot parse instead of skipping it.

## Gaps

Static review plus host probes of the base module and its test
suite; no real ROCKNIX tree beyond the `rocknix-mini` fixture, so
whether any finding is live in the currently imported tag is
checked only against the committed rk3566 document (clean, above).
`scripts/unpack`'s patch search is taken from `patches.py`'s
documentation in-tree, not read directly; `post_patch`'s copy
flags are from the fixture's package.mk, which states it follows
ROCKNIX's. Dedupe by prior report text.
