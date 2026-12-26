# Adversarial review: `tools/nano-tree/tests/test_nano_tree.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (863 lines, 34 tests: Unit 12, Regen 10,
Imports 12). At current linux-next tip `b7f38abd7` the file is 907 lines
(+46/−2: sibling fixture renamed, export-assets-without-cache case, and two
new Imports tests — conflicted-merge `--framework-of` and out-of-path-order
incoming patch); none of the findings below is fixed there. PR #164
(`af0ddc04`) changes it by 2 lines (the drastic-nano sibling fixture), so
findings survive #164. Evidence: static review of the test and its subjects
(`nano_tree.py`, `nanotree/{patchfile,series,regen,compose,importer,
gitcache,config,androidbp}.py`, `patch_series.sh`, real `upstream.json` and
`patches/thimsy/series` at base); the suite run from a base extract on this
VM (34 tests, 1 skipped — `test_androidbp_real_file`, no `nano/Android.bp`
in the extract; 3 failures all traced to this VM's git wrapper stripping
the merge-driver keys out of `.git/config`, not to the suite: the two
fork-branch driver tests and `test_status`'s driver assertion); subject
probes (rename sections, oversize section, manifest shapes, shell/Python
reader parity inputs); six subject mutations run against the Unit class.
CI wiring traced: `tests/run.sh nano` (unittest discover over
`tools/nano-tree/tests`, no count floor) runs this file, and
`.github/workflows/host-tests.yml` runs `tests/run.sh nano`, so the suite
does run in CI. Deduped, cited not re-raised: `prefs.py` key-scanning
misses and `test_nano_cmake.py`'s mirror/lexer false confidence (their own
reviews); Android.bp licence/source hygiene (its own review). This file is
the only suite for the patch machinery itself, so gaps here are gaps in
coverage of the tool that produces the shipped 15-part series.

## Verdict

Genuinely strong where it goes: a real synthetic GammaOS repo, real git
merges with the real merge drivers, byte-exact round-trips
(`test_round_trip`, regen `--force` restoring `p0` exactly), both git
merge-stop shapes for nano-144 (paired rename and modify/delete), and
hostile series inputs (symlinked part refused by both readers, shell reader
refusing before writing any byte). The false confidence is in the fixture's
shape and in what is asserted once: one tiny upstream, one sibling, one
asset glob, a patch small enough to be a single part, `import-tree` run
exactly once per module and then cloned, and whole subject areas — fetch
failure paths, import-base conflicts, three of four importer conflict
kinds, rename/symlink/submodule sections — never presented at all. The
real series is 15 parts over four siblings and ten fork-only globs; nothing
in the suite would notice the tool breaking at that scale or shape.

## Medium-high

### 1. The fixture never resembles the real patch: one part, one sibling, three fork-only globs

`build_fork` (`:236-263`) writes a config with one sibling, assets
`["ps3xmb/**"]`, fork_only of three globs, `deleted: []`, and a patch made
from a 10-line `a.cpp` and two 500-byte PNGs. The real `upstream.json` at
base has four siblings (two drastic-nano, sharefs, surfaceflinger), three
asset globs and ten fork-only entries (including bare filenames `LICENSE`,
`NOTICE`, `CMakeLists.txt` beside `/**` globs); the real series is 15
parts. Consequences never presented: a merge where the part count changes
(parts added/removed/renumbered on both sides, manifest and several parts
conflicting at once — the fork-branch driver tests merge a patch that fits
in a part or two); a sibling that is deleted or mode-changed upstream;
fork-only bare-filename matching in regen/import (only `CMakeLists.txt`
is exercised, `:475`; `LICENSE`-style entries and `platform/host/**`,
`test/host/**`, `compat/stubs/**`, `cmake/**` shapes are not); `deleted`
non-empty anywhere (compose `:100`, importer `:146-150` read it; the
fixture always passes `[]`). `split_patch`'s cap logic is unit-tested with
synthetic sections (`:339-359`), but no integration test ever regen/imports
a multi-part series, so part-boundary movement under edit — the normal case
for the real 20 MB patch — is unexercised end to end.

### 2. `import-tree` and `fetch --from-cache` run once per module; every test after that clones the result

`make_fork` (`:218-234`) builds the template fork once, asserting
fetch/import-tree/regen inside `build_fork` (`:256-261`), and every later
test clones it and copies its `work/` cache. So the A.2 import path is
verified exactly once, on exactly one applied tree, and a regression that
only shows on a second import (re-import over an existing `nano/`, import
after base moved, import of a tree with fork-only files already present,
stale files in `nano/` that the applied tree no longer has) cannot be
seen. The same applies to the shared upstream: `commit_from`/`applied`
use fixed `.git/tmp-index` names in the shared repo (`:165`, `:184`), so
the suite is serial-only by construction and any future parallel runner
(xdist-style) corrupts fixtures instead of failing loudly. Shared-template
cloning also means a subtly wrong template (e.g. cache copied but object
alternates pointing at the template) is inherited by all 22 integration
tests identically — they would pass or fail together, masking which step
broke.

### 3. Three of the importer's four conflict kinds are never presented

`importer.py` reports four conflict shapes (`:109-135`): deleted-incoming
vs changed-in-nano, changed-incoming vs deleted-in-nano, binary changed on
both sides, and conflicting hunks. The suite presents only the hunk kind
(`test_import_patch_conflict`, `:656`) and the fork-only kind (`:716`).
Delete/modify in both directions and binary-both-sides — the cases where a
wrong resolution silently loses a file or keeps the wrong PNG — have no
test. Relatedly, `test_import_patch` (`:639`) asserts the happy merge of
disjoint hunks, an added file and a deleted file, but never: mode-only
change incoming, mode+content, incoming change to an asset that nano/
modified, incoming deletion of a file nano/ renamed, or import where
nano/ is dirty (the dirty refusal is tested only through the merge-driver
path, `:743`). `import-base` (`:848`) likewise has only the clean case:
upstream editing the same line Thimsy edited, upstream deleting a
modified file, upstream adding a file at a fork-only path, base already
current, and a nonexistent base sha are all unpresented, though
`import-base` rewrites `upstream.json` and `nano/` in one step.

### 4. Section shapes git really emits are filtered out by the fixture generator

`Upstream_.diff` (`:179-181`) generates every fixture patch with
`--no-renames`, so rename/copy sections never occur. Probe-verified at
base: `header_path` on a rename header returns the *new* path and
`Patch.parse` marks the section neither added nor deleted — reasonable,
but nothing pins what regen/import do with a rename section in an
incoming nano-144 patch (the old path's section is simply absent, so
import may leave the old file in nano/ forever, or regen may re-add it).
Also never presented in any patch, unit or integration: symlink sections
(mode 120000), submodule sections (160000), typechange (file↔symlink),
paths with spaces or non-ASCII in integration (only `header_path` unit
cases, `:310-313`), CRLF content, no-trailing-newline files, empty file
added/deleted, and file↔directory replacement. The real nano/ tree
contains several of these shapes; the tool's handling of them is asserted
nowhere.

### 5. Fetch is tested only on the happy file:// path; every failure mode is unpresented

`test_fetch_over_file_url` (`:606`) deletes the cache, fetches from the
synthetic repo over `file://`, and re-runs `--offline` on the complete
cache. Never presented: `--offline` with an incomplete/absent cache
(`nano_tree.py:101` raises; untested), fetch when the source lacks the
base commit (`:80`), fetch over https (the real `upstream.json` repo;
`pinned_env(network=True)` and the promisor/partial-clone path
`_fetch_blobs`/`_not_partial`, `:110-135`, run nowhere in the suite —
the fixture sets `uploadpack.allowFilter` but file:// ignores filters),
fetch `--force` over an existing cache (`:141`), and a cache whose base
commit exists but blobs are missing (the "(0 blobs missing)" assertion is
the only blob-completeness check, always at zero). A fetch that silently
produced a partial cache would surface later as regen/compose failures
with no test pointing at fetch.

## Medium

- **`series_problems` checks deletable green (mutation-verified, Unit
  class):** removing the oversize-part check and the
  single-file-beside-series check both pass all 12 Unit tests. The
  canonical-split and manifest-text comparisons are caught. Probe: a lone
  section over `MAX_PART` splits to a single 3,145,767-byte part (cap
  3,145,728) — allowed by design in `series_problems`, but
  `test_series_split` asserts `all(len(b) <= MAX_PART)` only on sections
  that fit, so the oversize-section behaviour is pinned nowhere; empty
  patch splits to `[]` and preamble-only to one part, also unpinned.
- **Manifest reader parity is sampled, not enumerated.**
  `test_series_shell_reader` (`:391`) is thorough on refusals, but
  `parse_manifest` unit coverage is two cases (`:385-388`); probe inputs
  the Python reader accepts — unsorted parts (`0002` before `0001`),
  `# sha256: abc` (non-hex, short), leading-space names — are never fed
  to both readers, so shell/Python divergence on accepted-but-odd
  manifests would ship. `manifest_sha` returning a malformed value is
  likewise unpinned.
- **CLI surface mostly bypassed.** `tool()` (`:273-277`) calls
  `nano_tree.main()` in-process; only the merge drivers run as real
  subprocesses. Argument parsing, exit-code mapping in `__main__`,
  `--root` discovery from a subdirectory, `NANO_TREE_ROOT`/`NANO_TREE_CACHE`
  (popped in `setUpModule`, `:205`, never set), and unknown-subcommand
  behaviour are untested. `status` is asserted by two substrings
  (`:596-603`); its failure states (stale block, missing cache, wrong
  driver command, nanoblock driver absent — only nanopatch is checked)
  and `install-driver` idempotence/overwrite are unpresented.
- **Compose/export assertions are existence-only.** `test_compose_and_export`
  (`:573`) checks two PNGs' bytes, one absence, the sibling file, and that
  re-compose over its own directory works; it never plants a stale file to
  prove re-compose clears it, never checks modes (`run.sh`/`r.sh`
  executable bit through compose and export), never exports without
  `--from`, and never composes with a `deleted` asset or a second sibling.
  `files_problems` unit test asserts a problem *count* of 4 (`:467`), not
  which problems, so swapping one problem kind for another stays green;
  the `base=None` case asserts only the empty result.
- **Android.bp reader: one fixture, weak real-file assertions.**
  `test_androidbp` (`:435`) covers variables, filegroup, glob etc-install
  and unknown-variable refusal on a 12-line fixture; variable-referencing
  variable, `select()`, string concatenation, duplicate module names,
  filegroup cycles, and a glob matching nothing are unpresented.
  `test_androidbp_real_file` (`:449`) skips when `nano/Android.bp` is
  absent (any partial checkout) and otherwise asserts only `main.cpp` ∈
  srcs and two `of_type` lists non-empty — deleting most modules from the
  real file stays green here (the cmake suite's bp mirror covers some of
  this; cited, not re-raised).
- **Unit helpers pinned at one shape each.** `first_difference` (`:414`):
  equal and mid-diff only; probe-verified prefix/empty cases return
  `(2, b'b', b'')`-style results that nothing pins, and regen's "first at
  line" message (`:468`) depends on them. `test_globs` (`:422`): no `?`,
  no negated class, no `**` mid-pattern (`a/**/b`), no trailing `/**`
  matching the directory itself — while real fork-only/asset globs rely on
  exactly those edges. `keep_committed_binaries` (`:431`): one fabricated
  literal, same-path only; two binary sections for one path, mode change
  with same blob, and non-binary section with a binary-looking header are
  unpresented. `test_section_header` (`:417`): added and mode-change only;
  deleted-section and `post_id` on a deleted file unpinned.
- **No count floor.** `tests/run.sh nano` discovers the whole directory;
  deleting tests from this file (or the file failing to import in a way
  discover tolerates as a skip) shrinks coverage silently. The one skip
  (`test_androidbp_real_file`) is legitimate in partial checkouts but
  indistinguishable in CI output from a regression skip.

## Cleared

- Byte-exactness where it matters: round-trip import reproduces
  nano-144's block exactly (`:665`), regen `--force` restores `p0`
  byte-for-byte (`:562`), series parts concatenate to the logical patch
  (`:351`), split is deterministic (`:359`).
- Both real git merge-stop shapes for the single→series transition are
  constructed and asserted, not assumed (`merge_nano144`, `:622-638`),
  including the `find-renames=100%` trick documented inline.
- Hostile inputs that are covered are covered well: symlinked series part
  refused by Python reader, problems list, writer and shell reader
  (`:389-412`); shell reader writes zero bytes before refusing; fork-only
  incoming section is a conflict in both merge shapes (`:716`);
  dirty-nano merge refusal leaves the patch untouched and abort restores
  it (`:743-761`).
- Intent-to-add empty-blob trap, mode-from-index, uncommitted-file
  warnings (untracked/unstaged/staged/committed transitions) are each
  pinned with exact message text (`:488-555`).
- Fixture hygiene: isolated HOME/XDG, `GIT_CONFIG_NOSYSTEM`, author/committer
  pinned, `core.autocrlf` off in forks (`:195-263`) — the suite does not
  depend on the developer's git config, this VM's config-stripping wrapper
  aside.

## Refactors, in leverage order

1. Grow the fixture to real shape once: multi-part patch (force a small
   `MAX_PART` via config/env for tests), two-plus siblings, bare-filename
   fork-only entries, one non-empty `deleted`, then add the part-count-
   changing merge. This single change exercises most of finding 1.
2. Present the three untested importer conflict kinds and an import-base
   conflict; assert file contents after resolution, not just rc/message.
3. Drop `--no-renames` for one fixture patch and pin rename/symlink/
   typechange handling through import and regen.
4. Fetch failure table: offline-incomplete, missing base, `--force`,
   missing blobs; assert message and that no half-cache remains.
5. Re-import and import-over-dirty cases for `import-tree`; make the
   template build assert per-test instead of once (or rebuild template
   per class) so import regressions localize.
6. Enumerate manifest parity: one corpus fed to both readers, asserting
   identical accept/refuse; pin oversize-section and empty-patch splits.
7. Assert compose/export modes and stale-clearing; assert `files_problems`
   problem identities, not counts; add a test-count floor for the nano
   mode.

## Gaps in this review

No device/AOSP run; https fetch and partial-clone behaviour assessed from
code, not executed; the 3 local failures are this VM's git wrapper, so
driver-test green status at base is taken from CI wiring, not a local
pass; tip delta assessed from diff, tip suite not run; mutation sample is
six Unit-class mutations, not exhaustive.
