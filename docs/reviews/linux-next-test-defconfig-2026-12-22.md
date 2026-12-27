# Adversarial review: `linux/tests/test_defconfig.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,065 lines, 66 tests). The file is
byte-identical at current linux-next `5567085d` and on PR #164
(`af0ddc04`), so every finding stands at tip and survives #164.
Subject: `linux/tools/defconfig.py` (977 lines).

Deduped against PR #160: `test_packages.py` (CI never executes
Buildroot/Kconfig, first-real-build failures green at base, pending
unbounded) and the main adversarial review (release guard narrower
than the dev surface, `defconfig.py:570-625`) are cited, not
re-raised. What follows is this suite's own false confidence.

Evidence: suite run at base from an archive extract — 66 tests,
65 passed, 1 skipped (`test_upstream_symbols`, `THIMSY_BUILDROOT`
unset, as in CI: `host-tests.yml` runs `tests/run.sh linux` and
nothing sets the variable). ~35 subject mutations and 5 committed-tree
mutations were run against copies; the green ones are named below.
CI wiring traced from `tests/run.sh` / `linux/tests/run.sh`
(unittest discover, no count floor).

## Verdict

One of the stronger suites in the tree where it looks: exact merge
errors with file:line, override discipline, release policy on the
build-time merge, feature-fragment scoping, kernel-fragment
conformance against `kernel-critical.conf`, and a scratch tree that
exercises generate/check/stale/orphan end to end. The false
confidence is in three places: nothing here resolves Kconfig, several
committed-tree assertions are weaker than their comments, and whole
lint branches are deletable green.

## Medium-high

### 1. Every `is_y` assertion is a fragment merge, never a Kconfig resolution

The suite's own header says "Nothing here runs Buildroot" (`:3`), and
the one test that would check upstream symbols exists
(`test_upstream_symbols`, `:519-522`) skips unless
`THIMSY_BUILDROOT` is set — CI never sets it, so it has presumably
never run there. That gap is already raised in `test_packages.py`;
what is specific here is how much of this file's surface sits on top
of it. Bluetooth pack contents (`:185-189`), ffmpeg/browser/PanVK/
Joey64/light cores (`:340-485`), swrast (`:224-240`) and the release
policy (`:388-427`) are all asserted on `Merge.is_y`, i.e. "some
fragment wrote `=y`". A symbol whose `depends on` is unmet, a choice
that picks a sibling, or a renamed upstream symbol all keep this
suite green; the first thing that notices is `make defconfig` at
image-build time, where `--verify-config` (tested at `:993-1061`)
stops the build — late, and only for targets someone builds. The
browser test's own comment (`:346-348`) names the mechanism ("Cog
depends on (does not select) thimsy-wpewebkit, so both must be set
or Kconfig drops Cog") and then asserts only that both are written.
The scratch Buildroot fixtures (`:930-990`) prove the checker works
on a hand-made tree; nothing proves the committed fragments against
the pinned Buildroot.

### 2. Committed-tree assertions weaker than their comments (tree-mutation verified)

Each of these edits to the committed tree keeps all 66 tests green:

- **SeedlessDS not selected.** `test_seedlessds_is_in_every_tier`
  (`:437-450`) asserts the feature fragment is referenced, untiered,
  and merges without errors — but never `is_y`. Deleting
  `BR2_PACKAGE_SEEDLESSDS=y` from `seedlessds.fragment` passes,
  despite the docstring "the nds default ships in every tier".
  (Joey64's sibling test at `:376-387` does assert `is_y` twice.)
- **Left-out cores as `=m`.** `test_every_tier_builds_the_light_set`
  (`:464-480`) checks `LEFT_OUT` with `assertFalse(m.is_y(...))`;
  adding `BR2_PACKAGE_DRASTIC=m` to a feature fragment passes.
  `=m` is a built module in the image, which is what "left out"
  was supposed to prevent.
- **Kernel-fragment garbage.** The helpers `kconfig_values` /
  `critical_options` (`:43-83`) silently ignore any line they don't
  recognise and let later duplicates win. Prepending
  `CONFIG_MEDIA_SUPPORT=n` plus a garbage line to
  `board/rk3566/linux.d/00-base.fragment` passes: the later `=y`
  wins in the helper, and nothing checks the fragment is
  well-formed, duplicate-free, or that the merge Buildroot applies
  (fragment order, choice semantics) agrees with the helper's
  last-wins model. The squashfs choice test (`:286-297`) is the
  one place choice behaviour is pinned, by hand, for one symbol.
- **`[H700]` critical section unchecked.** `kernel-critical.conf`
  has `[all]`, `[RK3566]` and `[H700]` sections; this suite checks
  qemu against `[all]` and rk3566 against `[all]+[RK3566]`
  (`:242-284`). Flipping `CONFIG_DRM_PANFROST` in `[H700]` to `n`
  passes. There is no H700 board target yet, so this is a latent
  hole that opens the day one is added by copying the rk3566 test
  pattern — the section list is never enumerated, so a new section
  is invisible rather than failing.

### 3. Whole lint/release branches deletable green (mutation-verified)

Deleting each of these from `defconfig.py` keeps 66/66 green
(1 skip): the `kind must be tier or hw` check, the `sdk_from` must
name a *tier* check (only existence is tested), the dev-fragment
check by path name (`release_problems`' second arm — a target
including `configs/fragments/dev.fragment` by path rather than the
`dev` ref is untested), the pending-path "exists now; drop it"
note, malformed `$(BR2_EXTERNAL_THIMSY_PATH)` token reporting in
`ext_paths`, and `all_fragment_refs`' orphan-fragment scan (an
unreferenced `configs/fragments/*.fragment` with bad lines, unknown
symbols or dead overrides would never be linted; none exists today,
which is why the deletion is invisible). Similarly green:
`feature_tiers` honouring a `# tiers:` line after the first setting,
`tier_tokens` dropping the `release` token, `buildroot_problems`
treating a legacy symbol that is also a current symbol as legacy,
`verify_config` warning on an explicit `=n` in the `.config`,
`--list` order, and `main` linting only the named targets instead
of all of them. The scratch fixture is one shape — two tiers, one
optional hw target — so target-kind/sdk/feature-token combinations
outside it are unmodelled.

## Medium

- **Self-oracle at the centre.** `test_each_defconfig_equals_its_merge`
  (`:102-109`) compares committed defconfigs against
  `tree.render(tree.merge(...))` — the same code that generated
  them. Render/merge bugs are caught only by the scratch tests'
  handful of exact strings (`:578-590`, `:795-810`, `:885-906`);
  e.g. a render change that drops a class of line regenerates
  cleanly and passes once committed. There is no golden defconfig.
- **E.4 target list is sampled, not pinned.** `test_targets_of_section_e4`
  (`:119-132`) exact-checks three targets and the rk3566 prefix;
  the two release targets are checked only relative to their dev
  twins (`:389-395`), and nothing asserts the target set itself —
  a new target (or a renamed one with its defconfig regenerated)
  is invisible here. `test_no_defconfig_without_a_target` globs
  `*_defconfig` while `main --check` globs `thimsy_*_defconfig`
  (subject), so the two orphan definitions already differ and
  neither is pinned against the other.
- **Bluetooth derivation mirrors the implementation.**
  `test_bluetooth_fragment_follows_the_cards` (`:161-193`)
  re-derives "served" with the same twin-name and `--family=`
  assumptions as the code it checks; a hw target whose
  `sdk_from` twin naming breaks, a device JSON outside
  `board/*/devices/*.json`, or duplicate device ids across
  families are all unmodelled. Only three BlueZ/D-Bus symbols are
  asserted; the rest of the pack (bluez-alsa etc.) is covered
  only by the scratch feature-refusal test (`:863-871`).
- **Hash-file test checks shape, not the hash.**
  `test_custom_kernel_and_uboot_versions_have_our_hash`
  (`:198-222`) asserts a `sha256 <64 hex> <tarball>` line exists;
  a wrong-but-well-formed hash passes until a download fails.
  That is arguably the right layer, but the comment's claim
  ("each custom version has its own file … with a line for its
  tarball") is stronger than what is pinned: duplicate lines,
  a second tarball line, or the version directory containing
  other files are unchecked.
- **No count/skip floor.** `linux/tests/run.sh` is plain unittest
  discover; deleting this file, or the upstream-symbols test
  skipping forever, is green in CI. The one skip is exactly the
  highest-value check in the file (finding 1).
- **`--info`/`--list` contract thin.** One target's three lines
  and the publish set (`:512-518`); `errors=`/`missing=`/
  `features=` on the committed tree, `--build --out`, unknown
  target for `--build`, and exit codes for `--info` with merge
  errors (subject returns 0) are unpinned — `build.sh` consumes
  this output.
- **Verify-config edges.** `=m` where `=y` was wanted, quoted
  string normalisation, and duplicate symbols in the `.config`
  (last-wins is tested only via the defconfig side, `:1009-1042`)
  are unpinned; the build.sh wiring test (`:1053-1061`) is
  substring-only, so a conditional or unreachable invocation
  passes.

## Checked / cleared

Merge conflict/override errors with exact locations; same-value
dedupe; fragment grammar refusals (8 cases); publish/release/dev
policy on both committed and build-time merges, including the
adbd-only-from-usb-debugging exception and its adb sibling;
feature tiers by tier/flavour/name and typo refusal; linux.d
expansion order and empty-dir refusal; generated `package/Config.in`
staleness and menu placement; Config.in reference extraction
(help/string/comment exclusion exact); stale/orphan defconfig
detection; hw toolchain vs SDK GCC/headers mismatch; pending
path/fragment lifecycle. Run evidence above; mutations that were
caught are not listed.

## Refactors, in leverage order

1. Run the upstream-symbol check in CI (vendor/fetch the pinned
   Buildroot Config.in set, or a symbol snapshot with a version
   pin) and fail, not skip, when it is absent; add a test-count
   floor for `linux/tests`.
2. Assert selection, not presence, in the committed-tree tests:
   `is_y` for SeedlessDS, `value(...) is None` for `LEFT_OUT`,
   and enumerate `kernel-critical.conf` sections so a new family
   section fails until a board test covers it.
3. Make the kernel-fragment helpers strict (unknown line,
   duplicate symbol, and section-header shape are errors), or
   reuse the import tool's conformance parser instead of a second
   last-wins reader.
4. Scratch-fixture variants for the deletable branches: bad kind,
   hw `sdk_from` a hw target, dev fragment by path, orphan
   fragment, `# tiers:` after a setting, legacy-and-current
   symbol.
5. One golden rendered defconfig (scratch) so render changes are
   reviewed as diffs, not regenerated away.

## Gaps

Static review plus local runs/mutations at base; no Buildroot tree,
no image build, no device. Whether `--verify-config` at build time
catches finding 1 for every shipped target depends on `build.sh`
paths not traced here. Dedupe by prior report text.
