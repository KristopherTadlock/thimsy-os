# Adversarial review: `tests/unit/test_nano_units.py` (3,220 lines)

Reviewed 2026-12-22 at queue base `373eaef6`. The file is byte-identical at
current linux-next `8fabee35`. PR #164 (`remove/drastic-runner`, `af0ddc04`)
changes it +27/−53 (3,194 lines): DraStic-wrapper pins deleted/flipped, no
restructuring, so findings in the remaining lines apply to both. Review only;
no fixes. Deduped against PR #160: the generic silent-skip class, the two
gtest stand-ins, triple unit execution, and "Python source-text pins are the
only coverage" for several TUs were already recorded; below are the concrete
instances and extensions in this file, which itself was unmentioned before.

Method: full read; wiring classes run at the base rev (slice B: 24 tests OK;
slice C: 63 tests OK, 1 skipped); pins verified against shipped `nano/`
production sources; mutation claims checked by simulating the pin logic. No
production bug found — findings are false-confidence gaps.

## Architecture verdict

Two halves. `HostTests` (53 methods) is real execution: 55 C++ program builds
per full run (21 `PROGRAMS`, 7 `MULTI`, 15 `PLAIN`, plus readers/labels/
button-map/launch), 48 distinct C++ test files, ~1,258 `TEST` macros, built
with g++ against a GoogleTest stand-in from shipped sources
(`arrangement.shipped_text`: `nano/` first, else patch-created, else a
blob-checked AOSP copy), exit 0 + `\n\d+ tests, 0 failed\n$` + named
`[       OK ]` lines required. That is the right shape and it genuinely runs
in CI quick.

The other half — 16 wiring classes, 87 tests, ~500 `assertIn`/`assertNotIn`
— is source-text pinning of the glue the host builds cannot reach. The pins
are unusually specific (exact lines, counts, `index()` order, body slices),
and sampled counts match the full production files today. Their weakness is
structural: presence + order, never reachability, branch containment, return
values, or argument identity; and much of the text searched is patch-hunk
splices, not the shipped file. So the suite is strong on "the helper logic
works" and "these exact lines exist in this order", and weak on "this code
runs, with these arguments, and its result is used" — which is precisely
what wiring tests exist to prove.

## High

1. **C++-level skips are invisible; four button-map tests skip in every CI
   mode.** The stand-in counts skips as not-failed and neither builder
   asserts absence of `[  SKIPPED ]` (`:259-260`, `:330-331` check only the
   summary and `FAILED`). `NanoButtonMap_test.cpp` has 5 `GTEST_SKIP`s; four
   fire in CI (`EveryShippedCoreHasATable`, `EveryPerGameCoreHasAnArcadeTable`,
   `EveryShippedSystemHasAMap` need `THIMSY_DIR`/`~/thimsy`;
   `CoversEveryCaseOfBrowserModeOnButton` needs a GammaOS tree) — neither
   quick nor check-unit sets those, even though `mods/` and the composed
   tree are in the repo/CI. They run twice per quick run (`:515`, `:536`)
   and skip both times; only one is acknowledged (`:505`). Breaking the
   shipped-core/system catalogue mapping passes green. The filejob
   cross-filesystem skip is likewise unchecked. This is the concrete form
   of PR #160's silent-skip finding, inside the suite that looks most
   executed.

2. **Dead-branch / early-return mutations pass the wiring half everywhere.**
   Pins are presence + `index()` order, never containment or reachability:
   wrapping a pinned block in `if (false)`, moving it into a failure branch,
   or inserting `return;` before it preserves every substring, count, and
   order. Where branch identity is the whole point: overlay remap/disc
   settle after close (`:2002`, `:2029-2030` — move either into the
   refused/ended branch and it never runs on success), scrape skip
   (`:1866-1867` — delete the `return;` and the lookup runs anyway), stall
   reset (`:1644-1645`, no containment of `usbApplyAsync` in its branch).

3. **Return-value glue unpinned in the gate/note/writer wiring.**
   `overlayGate()` could `return Verdict::Open` unconditionally, or
   `overlayGateState()` `return {}`, and every OverlayGate test passes
   (`:3139-3150` pins only a log string and field assignments);
   `bmapOpenForChord`'s `overGame` hard-coded `false` means the gate is
   never consulted (`:3152-3174`). `noteLaunchPlace()`'s body and
   `searchLaunchNoteSettle()`'s condition are never asserted (`:2611-2650`)
   — always-record or never-record passes. GamelistWriter's thread spawn,
   `cv.notify_all()`, `waitIdle` predicate, and its only tick caller are
   unpinned (`:2300-2330`) — deleting the notify leaves edits queued
   forever, green. EmuSync constructs the dropped-keys text `t` but never
   pins its use (`:1573`): writing `cardText` instead re-imports
   `sysDirectoryVersion`, the exact bug the test names, and passes.

## Medium-high

4. **Test deletion/filtering passes for almost every host program.** Only
   three programs pin an exact count (`applaunch` 5, `launchdisk` 3,
   `overlaygate` 23); `readers` pins ≥70 (`:473`) against 163 tests —
   deleting ~93 passes if the named ones remain. Elsewhere deleting,
   `#if 0`-ing, or `GTEST_SKIP`-ing any unnamed test passes. The
   environment is never scrubbed (`util.run` merges `os.environ`), and the
   stand-in honors `GTEST_FILTER`, so a leaked filter runs a subset and
   still satisfies summary + named checks for most programs; inherited
   `NANO_TEST_FIXTURES`/`THIMSY_DIR`/`TMPDIR` likewise redirect reads.

5. **`body()` overruns on spliced patch text.** `SdAdoptWiring.body`
   (`:1501-1503`, signature → first `\n}\n`) applied to
   `section_new_side`/`added` output, where closing braces are often
   stripped context lines: `ndsDlgIsSidePanel` extracts 498 lines vs 19 in
   production, so its pin (`:2102`) can be satisfied by unrelated later
   code after the real line is deleted. Same mechanism for
   `writeBufferLoop` (`:1714`), disc bodies (`:2035,2045,2052,2079`), and
   slice-C bodies (`gsearchBuild` 44 of 145 lines, `ps3XmbSelect` 763 of
   1,328). Count/`assertNotIn` pins over these bodies don't cover the
   missing lines.

6. **Patch-hunk text, not the shipped file.** `added()`/`section_new_side()`
   see only hunks (`NanoMenuPS3Menu.cpp` 20,037 lines vs ~7,624 hunk lines;
   `NanoMenuRender.cpp` 8,522 vs 3,088). `assertNotIn`/count claims are
   blind to base-region code and to other files: `discSettle`/`swapState`
   absence checked in two files' sections only (`:2066-2069`), a helper
   elsewhere evades; `needMeta`/`notFoundWaits` counts only in added lines.
   Mitigated for future edits (changed lines enter as `+` lines;
   `test_nano_patch_consistent` ties `nano/` to the patch), but today's
   absence claims are luck of hunk placement. `shipped_text`/`nano_sources`
   (already used for some files) would give full-file pins.

7. **Dead coverage via stale skip gates.** `test_launch` always skips in CI
   quick (`:789-791`): it requires `$AOSP/.../ps3xmb/daijishou`, the
   workflow never sets `AOSP`, yet the templates now ship in
   `nano/ps3xmb/daijishou/` — 42 `NanoLaunch_test` tests don't run in the
   local gate (check-unit does run them). The search-headings test reads
   `$AOSP/.../i18n/*.json` and always skips on linux-next (`:2922-2934`),
   although `nano/ps3xmb/i18n/*.json` ships in-tree with all keys in all 21
   languages. The gammapad threshold test skips if its headers leave the
   patch (`:3043-3055`) — deleting them converts failure into skip. The
   adbd AOSP check (`:1837-1839`) is the same shape.

## Medium

8. **Python-level silent skips.** No `g++`: every compile test skips
   (`:233-235`, `:284-286`, `:1448-1450`), only wiring runs; unittest runs
   without `-v`, so logs show `OK (skipped=N)` with no reasons.
   OpenSSL/zlib headers probed only under `/usr/include` (`:266-267` and
   four repeats) — sysroot/`/usr/local` headers skip despite being usable;
   inconsistently, `test_discs` links `-lz` with no check (`:851`), so
   missing zlib is a red failure there. No `git`: the four data programs
   skip (`:287-288`). On nano-144, one patch-modified-only file without an
   AOSP tree skips the whole program (`:225-226`). `run.sh slow` skips all
   53 HostTests (none `@slow`). CI installs the tools, so these are
   local/Windows holes — silent ones.

9. **stderr unchecked; stub divergences hide bugs.** Both builders ignore
   `proc.stderr`. The log stub discards `ALOGD` arguments entirely, so a
   broken format string or undefined variable inside `ALOGD` compiles here
   and fails only in Soong. Stub `ReadFileToString` follows symlinks
   uncapped where production refuses — removing a symlink check in
   `NanoDeviceKeys.cpp` passes here. `nosync.cpp` linked into every
   multi-source program makes a production `sync()` a no-op here
   (deliberate, documented, still a blind spot). The `NanoI18n.h` identity
   stub wins if an include ever becomes angle-form.

10. **Dwc3 debugfs guard is the weakest relative to stakes.** The regex
    (`:202`, `kernel/debug/[^\s"']*dwc3`) is evaded by `snprintf`-built
    paths, adjacent-literal concatenation, readdir/glob construction, or an
    alternate debugfs mount — all verified. Scope is patch-added lines +
    `mods/` only; shipped `linux/`, `libthimsy/`, `installer/`, `scripts/`
    are unscanned. `test_pattern` is a duplicated oracle (3 positive /
    3 negative, no evasion cases). The hazard guarded is a kernel panic.

11. **Count/presence pins that can't distinguish sites.** `noteLaunchPlace(`
    ×3 can't tell the two identical call sites apart — delete one,
    duplicate the other (`:2619`). `setAside(`×2 / `sdReadFileTwice(`×3
    without argument or branch checks (`:1521-1522`); `Android.bp`
    `"NanoSdAdopt.cpp"` ×2 could both sit in one target (`:1546`);
    TriggerKeys `observe(` counts don't pin fd/argument or loop containment,
    and its file list is closed — a new raw pad drain in a new file is
    invisible (`:2981-3056`). GlyphAtlas counts are file-global: draw/draw/
    measure vs draw/draw/draw indistinguishable, `if (!slot.fits)`
    inversion passes (`:3057-3112`). MoveGate: overlay card-wait line
    unpinned (delete it, overlay launches don't wait, `:2162-2165`
    neighbours only); `mFileJobStopPkgs` completeness unpinned; quiet-move
    `cap` derivation unpinned (`cap = UINT64_MAX` passes, `:2241`);
    card-wait `return waits;` unpinned (`return false;` passes, `:2261-2263`).

12. **Order pin targeting the wrong line; condition structure unpinned.**
    LaunchHang cold-start (`:2496-2514`) orders against the first
    `launch_app` in the slice — the clear in a cancellation branch — not
    the actual `commitLaunch(...)` set, so moving the commit before the
    clear (the race named) passes. Back-hold pins `fetch_add` anywhere, not
    the capture-before-thread-creation that makes it non-vacuous. The
    system_server hook pins three substrings, not the `&&` (`:2581-2591`):
    `||` passes and any app's window marks Nano's launch drawn. MonitorMode
    label source unpinned (`modeLabel(all[i])` restores the duplicate Auto
    row, `:1605-1611`); X/O guard enumerates only exact-3-line shapes and
    doesn't check title uniqueness (`:1626-1629`). UsbDock: `mUsbRoleOk =
    roleOk` unpinned (`= true` passes), EPOLLWAKEUP/bind/filter unpinned,
    `mtpFindHost` "writes nothing" bans two spellings in one overload.

13. **Flags weaker than the other execution paths; e2e unsanitized.**
    Test TUs compile `-Wall` without `-Wextra` (`:256`, `:324`), so the 11
    header-only helpers are only ever compiled at `-Wall` anywhere. No
    `-O`, no sanitizers, no `-pthread` (links by glibc ≥2.34 luck),
    `-std=c++17` vs check-unit's `gnu++17`. check-unit adds ASan/UBSan but
    only for `test/unit`; `NanoFileJob_e2e_test.cpp` and
    `NanoBiosWorker_e2e_test.cpp` run only here (and Soong, not CI), so
    memory errors in the copy engine and BIOS worker have no sanitizer
    coverage in CI. Object files named by basename (`:312`) would collide
    on same-basename helpers (no current instance).

14. **Stand-in semantics gaps (latent).** Suite setup/teardown failures are
    erased: `SetUpTestSuite` runs before per-test state reset,
    `TearDownTestSuite` after judging, details to ignored stderr. No
    current fixture uses them. `DISABLED_` filtering unimplemented — such a
    test would run here/check-unit but not Soong. A test printing a fake
    `[       OK ] Suite.Name` then skipping satisfies the named check. If
    `libthimsy/testing` is deleted, selection silently falls back to the
    old stand-in where `GTEST_SKIP` counts as passed (`:36-38`); the
    self-test adapts its expectation to whichever was picked.

15. **Source-selection fallbacks.** A file deleted from `nano/` but still
    patch-created silently tests the patch text (only the consistency
    sibling catches it). AOSP fallback accepts any copy when the patch
    doesn't touch the file or the section has no `index` line — an
    arbitrarily stale file tests as "shipped" on nano-144. `data=`
    fixtures come from `git apply` of the patch, not `nano/`; the gate is
    only "each dir non-empty", so deleting most fixtures passes it.
    Sources written without `newline=''` get CRLF-rewritten on Windows.

## Medium-low / low

- Exact-whitespace/comment anchors throughout (`:1535`, `:2124`,
  `:2227-2229`, `:2508-2513`, `:3177-3178`) and fixed character windows
  (200/400/700/1600 chars): reformat false-fails, a comment false-fails,
  a window reaching the next branch false-passes. Duplicated oracles:
  changing pin + production together (coords, `kLookMs`, dirty-bytes)
  passes with no independent spec. PR #164 already had to touch 16 hunks
  here just to follow a deletion — the maintenance tax is real.
- Serialization pairs half-pinned in ScrapeSkip (`artonly`/`kept`/`nfq`
  read sides, `ask.by/query` assignments): rename/drop one side and the
  24 h wait silently breaks. Stay-awake reporter start/join unpinned.
  ArcadeRemap disc-settle else-branch/`asideFailed` unpinned;
  `assertNotIn("stateTime")` is a name oracle. SearchHome/Entry call sites
  (`renderGlobalSearch` ×8 themes, `gsearchOpen` ×3) unpinned — deleting
  one theme's render call passes. Several classes lack the non-empty
  section guard Trigger/Overlay have (missing section → `ValueError`
  noise, vacuous `assertNotIn`s before it).
- Wiring substrings inside HostTests (`:604-632`, `:827-840`, `:868-883`)
  share the spoofability: comment/dead-branch placement, 4-file scan scope
  for `safContentUri(`, one-spelling constant bans (`4u << 20` vs
  `4194304`), alias evasion.
- Timeouts are generous and propagate as errors (good), but stdin is
  inherited (a stdin-reading test hangs to timeout), stdout/stderr are
  buffered unboundedly (runaway printing OOMs Python), and every program
  recompiles helpers from scratch — readers/labels/bmapcore/bmap/bmapnano
  each rebuild ~11 helpers per run.
- MoveGate emulator-package regex oracle: uppercase package invisible to
  both sides, spaced initializer silently skipped, commented strings count
  as known, subset-only with a length floor lets deletions pass
  (`:2185-2196`, verified).

## Refactors, in leverage order

1. Assert no `[  SKIPPED ]` in both builders (allowlist the genuinely
   environmental ones by name), set `THIMSY_DIR` in quick/check-unit so
   the four catalogue tests actually run, and pin exact test counts per
   program (or a minimum within a few of actual). Scrub `GTEST_FILTER`
   and fixture env vars in `util.run` for these programs.
2. Fix the stale skip gates: `test_launch` and headings should read the
   in-tree `nano/` copies; missing gammapad headers should fail, not skip.
3. Wiring pins: search full shipped text (`nano_sources`) instead of
   patch splices where the file exists in `nano/`; make `body()`
   brace-aware; add return-value/argument pins for the gate/note/writer/
   emusync glue (the lines that decide), and branch-containment checks
   for the handful of pins whose branch is the point.
4. Check stderr (or at least `FAILED`/error patterns in it); compile test
   TUs with `-Wextra`; run the two e2e programs under ASan/UBSan in CI.
5. Dwc3 guard: scan all shipped trees, normalize string concatenation, or
   invert to an allowlist of debugfs paths.

## Checked / cleared

- Failure propagation is real: body/SetUp/TearDown `EXPECT`/`ASSERT`
  failures and C++ exceptions reach `[  FAILED ]`, non-zero summary, exit
  1; builders require all three signals plus named OKs. The stand-in
  self-test (`:1447-1473`) genuinely covers pass, fatal short-circuit,
  `EXPECT_STREQ(nullptr,nullptr)`, `SCOPED_TRACE`, streamed messages.
- Stale-AOSP rejection via blob-prefix match works for patch-touched
  files; `sources_or_skip` fails (not skips) on a stale tree and on
  missing files when `nano/` exists. `nano/`↔patch divergence is caught
  by `test_nano_patch_consistent` in the same discover; no duplicate patch
  sections at this rev (1,529 sections), so `added()`'s first-section
  lookup is currently sound.
- CI wiring: PR paths include `tests/**`, `nano/**`, `patches/**`; push
  runs unfiltered; tools installed; compose precedes quick;
  `GITHUB_ACTIONS` forces full check-unit. Stacked PRs run host tests only
  at the bottom — a slice change in an upper PR isn't tested until it
  reaches the bottom.
- Helper logic behind the wiring classes is execution-tested in HostTests;
  sampled pin counts equal full-file counts today; production spot-checked
  correct where tests are weak — these are coverage gaps, not live bugs.
  i18n values are real distinct translations in all 21 languages.
- No current instances of: duplicate patch sections, `DISABLED_` tests,
  suite fixtures, same-basename helpers.

Gaps: HostTests not run end-to-end in this review (wiring classes run;
mutation claims simulated/verified against production text); no device or
Soong run; dedupe by report text.
