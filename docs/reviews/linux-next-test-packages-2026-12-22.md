# Adversarial review: `linux/tests/test_packages.py`

Queue base `373eaef6` (2,155 lines, 110 tests). Current `linux-next`
`54a8247f` grows the file to 2,330 lines (+187/−12, 8 new tests — see
"Delta" below); PR #164 `af0ddc04` changes one line (drops `"rcheevos/"`
from the `nano/NOTICE` assertion at :343). Review only; no fixes.
Run from a `git archive` extract of the base: **OK, skipped=2**
(`test_buildroot_check_package`, `test_cores_are_reported_pending_not_passing`).
`lint_packages.py` on the same tree: 85 packages, 0 errors, **56 pending**.

## Architecture verdict

Two halves. The strong half (~65 tests) executes production tools on
scratch trees: `ScratchLint` (:562) drives `lint_packages.py` rules,
`PinHashes` (:900) `pin_hashes.py`, `AssetAllowlist`/`AllowlistParsing`
(:1052/:1338) `assets_allowlist.py` install/filter/decide including
symlink refusal, `GpuPack` (:1414) and `BtPack` (:1783) move files out
of fake tier roots with rebuild-reuse and error paths, `BtPack`
executes `post-build.d/40-bt-pack.sh` under a shell (:2038), and
`Joey64Package` (:1673) runs `elf_deps.py` against synthetic ELF64s.
That coverage is behavioural, not snapshot theatre.

The weak half (~45 tests) is source-text pins: most of
`CommittedRecipes` (:68), `Fragments` (:2088) and the parity marker
classes (:2114–2151) assert substrings in `.mk`/`Config.in`/fragment/
`build.sh` text or first-assignment variable values via `lp.Recipe`
(88 `read_text`, 194 `assertIn` in the file). `hard_coded_build_dir`
(:56) is a rule defined in the test file itself, not production code.
CI wiring is real: `host-tests.yml` runs `tests/run.sh linux` →
`linux/tests/run.sh` → unittest discovery, path-filtered adequately.
But nothing in CI runs Buildroot, Kconfig, or `--strict`.

## Findings (new/materially extended only)

### Medium-high

1. **CI never executes Buildroot/Kconfig, and the one bridge is
   env-gated off.** "Nothing here runs Buildroot" (:5–6);
   `test_buildroot_check_package` (:517–521) is
   `skipUnless(THIMSY_BUILDROOT)`, which no workflow sets, so
   Buildroot's own `check-package` has never run in CI and recipe
   semantics are only ever substrings/first-assignment values. Not
   theoretical at this commit — three first-real-build failures were
   present and green here: `BR2_PACKAGE_HAS_UDEV` for `HAS_LIBUDEV`
   (RetroArch silently dropped by defconfig, SDL built without
   libudev), `thimsy-sdl2` missing `SUPPORTS_IN_SOURCE_BUILD = NO`
   (the :445–449 rule only catches recipes that *name*
   `buildroot-build`, scans only `linux/package/*/*.mk` — not
   `gpl/package/` — and exempts a recipe entirely if the `= NO` line
   appears anywhere), and yabasanshiro2's `file://` extra download
   (:269 asserts exactly the broken form; dl-wrapper needs
   `file+file://`). All three were later fixed on `linux-next` with
   new pins (see Delta) — which confirms the class rather than
   closing it: each fix is another substring.

### Medium

2. **"Pending" passes CI by design, at scale.** `test_lint_has_no_errors`
   (:75–76) asserts only `errors == []`; the 56 pending items are
   never asserted as a set or bounded against regression, and several
   tests pin the unbuildable state: SeedlessDS `TODO`-or-commit
   (:476), FFmpeg pending asserted as expected with filename-only
   hash presence (:417–421), Joey64 hash placeholders asserted
   verbatim (:1757–1760), selected-core "pinned" check is
   filename-only (:188 — a `# sha256 <hash> …` placeholder satisfies
   it), core versions may be `TODO` (:100–104).
   `test_cores_are_reported_pending_not_passing` (:86) now always
   skips (the source lock exists at base), so even its `--strict`
   exit-code check no longer runs, and nothing in CI runs `--strict`.
   A real build still stops under `BR2_DOWNLOAD_FORCE_CHECK_HASHES`,
   so this is false confidence, not silent shipping — but green here
   means "recipes are well-formed", not "the image builds", and
   pending can grow without any test noticing.

3. **Fixture-oracle blindness in the pack tests.** `BtPack`'s
   `BT_TREE`/`NEEDS`/`BT_PACKAGES` (:1575–1665) are hand-copied from
   what Buildroot's `packages-file-list.txt` contained when written;
   a real BlueZ/D-Bus/bluez-alsa update that adds a config file,
   library or helper is invisible — the fixture still packs cleanly
   while the real tier root keeps the new file (rule-3 catches it
   only if a root program needs a moved library; a new conf/policy
   file stays silently). Same shape in `GpuPack`'s fake Mesa tree
   (:1419–1435) and `Joey64Package`'s three-ELF tree (:1683–1701):
   no `PT_INTERP`, RPATH/RUNPATH, dlopen'd plugins, shebang scripts,
   32-bit/BE or malformed ELFs, so `elf_deps.py`'s blind spots are
   the fixture's blind spots. Mocked `mkfs.erofs` checks
   (`:1501–1520`, `:2018–2035`) assert `-T<epoch>`/`--all-root` in
   the first call only — source tree, output path and the second
   driver's argv are unpinned.

### Medium-low

4. **Silent skips that mask deletion, and a misplaced gate.**
   `PinHashes` (:899) is gated on `HAVE_ASSETS` (ASSETS.md +
   `nano/Android.bp` + nano-tree), yet its 8 tests run on scratch
   trees and need none of it; `AssetAllowlist` (:1052), which
   genuinely reads ASSETS.md/`mods/50-nano.sh`, is ungated and would
   error in a partial tree. The gate is on the wrong class.
   `test_versions_follow_the_android_build` (:111) and
   `test_core_repositories_match_core_sources` (:148) skip if their
   input file is deleted, while neighbours read `mods/hotkeys/…`
   (:142) and `nano/LICENSE` (:341) unguarded — the partial-tree
   rationale doesn't hold; the skips only convert accidental deletion
   into a silent pass. `Joey64Package.test_the_wrapper`'s
   executable-bit check (:1777–1780) asserts nothing if
   `git ls-files` fails or is empty (archive export). `GpuPack`'s
   symlink assertions silently vanish if symlink creation failed in
   `setUp` (:1436–1454).

5. **Package discovery blind spot.** `test_every_package_has_a_recipe`
   (:78–84) iterates `lp.package_dirs()`, which returns only
   directories containing `Config.in`; a new package directory
   missing `Config.in` is invisible to lint and test alike (only the
   10 hard-coded `E3_PACKAGES` are checked by name). At base the only
   such directory is the intentional `linux/package/libretro/`
   macro dir — the hole is structural, not current.

### Low

6. **Substring pins satisfiable by comments/dead code.**
   `Fragments.test_userland_tools` (:2095–2106) bare `assertIn`, so
   `# BR2_PACKAGE_…=y` commented out passes (Parity14 :2146–2151
   correctly checks `splitlines()`). `Parity13Markers` (:2129–2131)
   checks the `touch …/stay-awake|touch-viz` strings but not hook
   registration in `THIMSY_NANO_POST_INSTALL_TARGET_HOOKS` (Parity12
   :2122 does); `Parity14.test_session_installs_the_marker`
   (:2140–2142) checks marker path and hook variable as independent
   substrings anywhere in the file. The bash-visibility scan (:423)
   only matches tab-indented `select` in one-level `Config.in`s.
   Several yabasanshiro2 pins (:259–283) don't exclude comments,
   though FFmpeg (:391–392) and PPSSPP/gptokeyb do this properly.

7. **Scratch-lint oracle gaps.** `ScratchLint.add`'s default hash
   names `foo-1.0.tar.gz` for every package (:600) and `test_clean`
   (:611) passes with no hash line for the `COPYING` licence file —
   lint evidently requires neither the download's filename nor a
   licence hash line outside the core rules, and the suite codifies
   that as clean rather than flagging it.

## Delta to current `linux-next` (`54a8247f`)

+187/−12, 8 new tests, all regression pins for finding 1's failures
and first-compile findings: SDL2 out-of-source, no-udev-daemon +
`dependency_words` reading every assignment (explicitly because
`Recipe.vars` first-value reading misses `+=`/conditional deps),
RetroArch libudev, yabasanshiro2 licence completeness +
`file+file://` + compiler guards, SeedlessDS pinned to a full commit
(TODO allowance removed), GpuPack Vulkan-registry exclusion and
stripping, Joey64 every-file-pinned. Findings 2–7 are not addressed:
`THIMSY_BUILDROOT` still unset in CI, `PinHashes` gate unchanged,
pending still unbounded (SeedlessDS/Joey64 pinning shrinks it).

## Refactors, in leverage order

1. Run Buildroot's `check-package` (and a defconfig merge) in CI —
   vendor or fetch the pinned Buildroot tree; delete the env gate.
2. Bound pending: assert the pending set (or a count ceiling with a
   named allowlist) so it can only shrink; run lint `--strict` in CI
   once pending is empty, or report pending in the CI summary.
3. Derive pack fixtures from the real recipes/file lists (or assert
   fixture ⊆ real `packages-file-list` shape) instead of hand copies.
4. Move `HAVE_ASSETS` to `AssetAllowlist`; make deletion of
   `mods/`/`scripts/` inputs a failure, not a skip.
5. Line-anchored pins (`splitlines`/define-slicing) as the default
   helper; hook-registration checks for every marker test.

## Checked and cleared

Scratch-tree execution of lint/pin/allowlist/pack/elf tools is
genuinely behavioural (error paths, rebuild idempotence, ambiguity
refusal, reproducible-mkfs flags). Exact-commit pins (PPSSPP peeled
tag :126, gptokeyb :505, tag pins :451–466, FFmpeg ROCKNIX patch URL
:408–411) catch silent drift. Bash-visibility `seen` guard (:423)
and padd header closure (:364) are properly exhaustive. Platform
skips (Windows modes, no shell, no symlinks) all run on the Ubuntu
CI runner. Deterministic, stdlib-only, temp dirs cleaned, no network.

## Gaps

No Buildroot build or device run; dedupe against PR #160 by report
text (generic silent-skip/substring-pin classes already filed there;
these are the concrete instances in this file). Findings are at
queue base `373eaef6`; delta section covers what current
`linux-next` already changed.

## Addendum (second analysis pass, same base)

Materially extended findings, several mutation-verified against the
tools at `373eaef6`:

- **Recipe parser is a first-value self-oracle.** Tests read pins via
  `lp.Recipe(...).vars` throughout; `vars` keeps the first assignment
  (`setdefault`) while GNU make uses the last for `=`/`:=`, appends
  for `+=`, and honours conditionals the parser flattens. Verified:
  appending a second `_VERSION`/`_SITE` (e.g. `http://`), a bogus
  `_SITE_METHOD`, or `_EXTRA_DOWNLOADS += …` after the pinned lines
  yields zero lint errors and every committed-recipe test still sees
  the original values. (Current linux-next's `dependency_words` test
  covers deps only.)
- **Generic download validation nearly absent.** Verified clean for
  `http://` sites, hash lines naming unrelated/`../../` files,
  `LICENSE_FILES = ../../etc/passwd`, duplicate conflicting hash
  lines, md5-only hash files (committed `thimsy-cog`/`thimsy-wpewebkit`
  carry only md5+sha1, no test forbids it), and `_EXTRA_DOWNLOADS`/
  `_PATCH` http URLs with no hash line. Only hand-picked packages get
  exact treatment. Source-lock parser likewise: duplicate lines
  last-win silently, malformed lines ignored, `--sync-cores` only
  tested on canonical spacing (differently-spaced version line syncs
  nothing, returns 0).
- **`pin_hashes` trust-on-first-use; `--check` passes on missing
  files.** Tests verify the digest of whatever is in `dl/` (no
  upstream checksum comparison); `--check` with a pinned file absent
  exits 0 (only present-but-wrong tested); unknown `--package`
  silently no-ops; placeholder filenames unvalidated
  (`../../etc/hostname` accepted and joined onto the build dir, so a
  crafted hash file can get an arbitrary host file hashed into a pin).
- **Asset allowlist:** installing into a dest already containing a
  denied file reports "left out", returns 0, and leaves the stale
  denied file in place (tests always use fresh dests); the one
  committed `keep-sha256` entry's exact-hash-accept branch is never
  exercised (`decide(path)` without a file falls through to deny), so
  deleting it passes; `test_generate` asserts a subset, not equality.
- **ELF/pack false negatives:** `bt_pack.elf_needed` returns `[]` for
  malformed/truncated ELF and `users_of` skips symlinks (only negative
  test is a text file); same-named library anywhere satisfies a need
  (basename, not loader path — codified at :1989-1998); missing
  `EXTRA` files silently absent from BT pack; GPU pack accepts
  unknown driver names, stale-pack reuse trusts only `gpu.json`
  existence; `elf_deps` skips unparseable/symlinked/32-bit/wrong-arch
  ELFs, ignores slash-`DT_NEEDED`/`RUNPATH`/`GLIBCXX_*` needs.
