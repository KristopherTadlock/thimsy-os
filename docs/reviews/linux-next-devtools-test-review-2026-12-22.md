# Adversarial review: `linux/tests/test_devtools.py` (373 lines)

Date: 2026-12-22 · Review #470 · Review only, no fixes
Reviewed at queue base `373eaef6` (blob `e35830856`, also the
review-branch head `953a6ff78` copy, verified on the laptop).
Linux-next tip `37b9da6ac` changes this file only by renaming the
`test_maps_one_sdl` fixture comm `drastic` → `seedlessds`
(`4d7ed1a16`), and `ovz_core.c`'s Z4 row likewise; no finding below
changes at tip. Subjects/callers read in full: the
`thimsy-devtools` package (`Config.in`, `.mk`), the devtools
fragment and `defconfig.py`'s `Tree.features_for`/`build_merge`,
`overlay.md` section 12/12.1, `ovz_core.c`'s check table and
banner, the three C programs' banner calls, `ovz-sample` and
`ovz-run`, both Makefiles, `glt_core.h`/`gpu_lock_test.c` against
the Android `GpuRenderer.java`/`Main.java`, and the runner
(`linux/tests/run.sh` unittest discovery, run by
`host-tests.yml`'s `tests/run.sh linux`). Run from a `git archive`
extract of the base on this VM: **21 tests, OK** (POSIX sh present,
so `SampleTest` ran). Mutation probes A–O below were run on copies
of that extract; 15 of 16 mutations survived the relevant test
class (the one caught, renaming `glt_hang_trim(`, only proves the
pin is name-exact).

Deduped against PR #160: the `ovz_core` review (check table/pass
rules not pinned to the doc — extended here from the test side),
`ovz-sample` (absent subject = successful measurement, argument
validation — not re-raised; only this file's missing coverage of
its modes), `ovz_game` and `gpu_lock_test` (the programs
themselves), `test_packages`/`lint_packages` (substring recipe
pins, no Buildroot/Kconfig in CI — the class, not re-argued), and
`defconfig.py`. What follows is this test file's own surface:
what its assertions actually bind, proven by mutation.

## Verdict

Two halves. `SampleTest` and the tier-merge half of
`test_dev_tiers_only` are behavioural and good: the engine
client-dedupe, maps FAIL, kmsg/launch/audio/mem fixtures assert
real output and exit codes, and dev vs release tiers are checked
through `defconfig`'s actual merge. The other ~13 tests are
substring pins over source text, and they pin presence, not
effect: a commented-out `source`, a `default y` that puts the
GPU-locking tools in every image, a dropped program, a neutered
`check:` and a wrong check id in a banner all pass. The docstring
claims ("dev tiers only", "every program prints its check id and
pass rule", "the Makefiles build every source file") are each
stronger than what is asserted, in the direction that matters.

## Medium-high

1. **"Dev tiers only" is not bound: `default y`, a hardware-pack
   fragment, and a commented-out `source` all survive.**
   `test_config_in_and_recipe` (:60–69) asserts substrings only.
   Probes, all green: adding `default y` under
   `config BR2_PACKAGE_THIMSY_DEVTOOLS` (Kconfig then selects the
   package in every tier whose deps are met — release included;
   nothing here runs Kconfig, and the fragment merge cannot see a
   default); appending `BR2_PACKAGE_THIMSY_DEVTOOLS=y` to
   `configs/fragments/hw-common.fragment` (the non-tier arm at
   :79–81 asserts only that the devtools fragment ref is absent
   from `tree.features_for(name)`, which `defconfig.py` defines as
   `[]` for every non-tier target — the assertion is vacuous, and
   `build_merge(name).is_y(...)` is never checked for hw targets);
   commenting out the `source ".../thimsy-devtools/Config.in"`
   line in `package/Config.in` (the asserted substring
   `package/thimsy-devtools/Config.in"` is still present, and the
   fragment's `=y` then names an undefined symbol Kconfig drops,
   so dev images silently lose the tools); and appending
   `THIMSY_DEVTOOLS_DIRS =` after the asserted line, emptying the
   build/install loop while the pin still matches. The package
   exists to keep display-taking, GPU-wedging programs out of
   release images (its own `Config.in` help); the test that
   guards that property binds none of the four ways it can be
   lost. Fix seam: assert no `default`/`select` reaches the
   symbol, check `is_y` false for *every* non-dev target
   (hw included), and anchor the `source`/`DIRS` lines.

## Medium

2. **Check identity is never asserted: wrong or commented-out
   banners, wrong programs in both tables, and `ovz-run` absent.**
   `test_every_program_prints_its_check` (:128–138) asserts the
   substring `ovz_check_banner(stdout` in each C file — probe:
   `ovz-plane`'s `"Z1"` → `"Z99"` survives (the banner then prints
   "(not in overlay.md section 12)" on device), and commenting
   out `ovz-game`'s first banner call survives (the text remains;
   a second call also remains). The pass rule is asserted nowhere
   for the C programs (`"pass:"` substring in `gpu_lock_test.c`
   only), though the docstring claims id *and* pass rule for
   every program. `ovz-run` is in `PROGRAMS` but has no banner
   check and no behavioural test anywhere in the tree (grep at
   base: only this file names it) — the script that SIGSTOPs the
   session and kills Nano is exercised by nothing. The table
   tests bind ids, not rows: changing Z12's program in
   `kChecks` from `gpu-lock-test` to `ovz-game`, and Z12's 12.1
   invocation likewise, both survive (`test_core_rows_name_programs`
   accepts any `PROGRAMS` name anywhere in the last field;
   `test_section12_names_each_invocation` accepts any backticked
   call starting with any program). An operator following 12.1
   for the GPU-wedge check would run the wrong program and no
   test would say so. Sorted-list equality also lets a check be
   duplicated in both doc and table, and the 12.1 `rows` dict
   silently overwrites duplicate rows.

3. **The Makefile pins survive dropping a program, a script, and
   `check` itself.** `test_makefiles_build_every_source`
   (:239–246) asserts each `src/*.c` stem + `.o` appears
   somewhere in the Makefile text. Probes, all green: removing
   `ovz-plane` from `PROGRAMS` (its object rule remains, so
   `ovz_plane.o` still matches; nothing asserts the program is
   built or installed); replacing `check: $(O)/test/core_test` +
   recipe with `check: true` (the strings `check:` and
   `tests/core_test.c` remain — the latter only needs to appear,
   here in a comment); and dropping `ovz-run` from `SCRIPTS`
   with its name left in a comment (`test_scripts_installed`
   asserts the name appears in the Makefile, not that the
   install loop installs it). The glob is also non-recursive
   (`src/*.c`), so a source added under `src/<sub>/` is invisible
   to the one test whose job is "build every source", and an
   object that is compiled but never linked into a program
   satisfies the pin. These Makefiles are the only build the dev
   tools get before a dev image; `make check` in each is the C
   cores' only gate (CU-TOOLS-OVZ-8), and this file cannot tell
   whether either still runs.

4. **Android parity is a hardcoded list, and the tag cycle it
   claims to pin is read only on the Java side.**
   `test_constants` (:145–184) compares nine named pairs.
   `glt_core.h` defines three more behavioural constants outside
   the list — `GLT_TAG_MAX 250`, `GLT_HANG_STUCK_MS 2000.0`,
   `GLT_PROBE_RATE_MIN_MS 20.0` — and probes changing
   `GLT_TAG_MAX` to 25 and `GLT_HANG_STUCK_MS` to 200 both
   survive. The tag is the pointed case: the test asserts
   `"tag % 250 + 1"` in the Java ("the Android tag cycle the
   Linux tool repeats", :175) but never reads the Linux side
   (`glt_next_tag`/`GLT_TAG_MAX`), so the one constant whose
   parity is the pixel-identity mechanism of the probe can drift
   freely. A constant added to both tools tomorrow is likewise
   uncompared until someone extends `pairs`. The `eval` of both
   sides' expressions (:156, :161) is also first-match regex
   text: a duplicate or shadowed definition earlier in either
   file is what gets compared, and a C suffix (`250U`) or a Java
   cast turns parity into a spurious error rather than a
   comparison. (Repo text eval'd in CI is not a security issue —
   the same tree's code runs anyway — but it is a fragility one.)

5. **`OvzGameTest` pins spellings, not the two behaviours it
   names.** Probe: flipping the freeze condition
   `t - silent_from >= 2.0 * period_ms` to `<=` — menu-solo
   commits from the first silent instant instead of after two
   periods, the Z8 behaviour the test exists to guard —
   survives, because only the substring `2.0 * period_ms` is
   asserted (:230). Likewise `menu_solo(`, the blocking
   `drmModeAtomicCommit(..., 0, NULL)` and `menu_ebusy++` are
   substrings in sliced text: commented out, made conditional,
   or moved after a `return`, they still pass; and the atomic
   modeset pin (:221) binds the call's spelling, not that it is
   reached, nor that `ps` carries the rectangles.
   `test_hang_trims_after_the_poll` has the same shape in
   miniature: first-occurrence order of three names in the
   function text, so a second trim before a later poll, or the
   calls under a dead branch, is invisible. These are the
   device-only paths the class docstring says "only a device
   would show wrong" — the pins show spelling only.

6. **`SampleTest` covers the happy single-shot of each mode and
   none of the verdicts.** Every run is `--once` or one-shot.
   Untested, by reading against `ovz-sample`: the `kmsg summon`
   mode entirely (Z9's banner/regex — `test_every_program...`
   regex-matches only the first `banner` in `mode_kmsg`, which
   is display's Z5); mem over budget (`OVER its budget`), audio
   with an XRUN transition (the `xruns` counter is only ever
   asserted at 0), launch over 200 ms or with a marker missing,
   kmsg with zero matches, maps with zero SDLs, and every
   continuous/`--secs` loop (the form 12.1 actually prescribes:
   `engine --secs 600`, `audio --secs`). `test_engine_needs_a_process`
   asserts only `rc=2` with no output, so a usage error from
   broken `--comm` parsing passes as "no such process". The
   class is also `skipUnless(sh())` wholesale: on a host without
   POSIX sh all eight behavioural tests vanish silently (CI is
   Ubuntu, so this is latent, but nothing asserts the skip did
   not happen where it matters).

## Low

- `test_scripts_installed` iterates `scripts/` with `iterdir()`
  and `read_text` on every entry: a subdirectory or binary asset
  added there fails the test for the wrong reason; the
  executable bit is never checked (install mode covers it).
- `section12()`/`core_checks()` slice on first `index()` matches
  (`## 13.`, `kChecks[] = {` … first `};`): a heading or table
  mentioned earlier in prose silently re-anchors every check
  test. Currently correct; brittle in the direction of passing.
- `test_dev_tiers_only`'s `seen_dev`/`seen_release > 0` is the
  only guard against the target list emptying; it does not pin
  that the dev targets are the publishable twins' dev halves.
- `run_sample` inherits the full environment (only `OVZ_ROOT`/
  `TMPDIR` overridden) and a 60 s timeout per call: a sampler
  regression into its continuous loop hangs the suite for a
  minute per test rather than failing fast.

## Checked and cleared

- The suite as committed passes (21 tests, extract of base, this
  VM), and the tier merge assertions are real: release tiers'
  `build_merge(...).is_y(...)` false and dev tiers' true, with
  merge errors asserted empty.
- `SampleTest`'s fixtures are discriminating where they exist:
  engine counts each DRM client once across duplicate fdinfo
  (1250 = 1000 + 250, not 2250), maps FAILs with rc 1 on two
  SDLs and distinguishes hook attached/not, launch timing is
  exact (150.0 ms), kmsg gpu/display each match exactly one of
  the two error lines.
- The nine compared Android/Linux constants and the mode order
  (`linux_modes[1:]`, keys 1–5) do currently agree; the
  lose-context attrs pin does strip block comments and does
  exclude robust access.
- No test here compiles C, as the docstring says; `make check`
  wiring is asserted only as text (finding 3), but the cores'
  own tests exist in both tools.

## Gaps

No device or dev-image run; no Buildroot/Kconfig execution (the
`default y` consequence is Kconfig semantics, not observed);
the C programs were not compiled here (their banner/modeset
paths are read, not run); `ovz-run`'s behaviour is untested by
design of the tree, so its risks are the `ovz-sample` review's
neighbour, not measured here. Mutation probes were run against
the extract on this VM, not on the laptop worktree; the reviewed
blob was verified identical there (`e35830856` at head
`953a6ff78`).
