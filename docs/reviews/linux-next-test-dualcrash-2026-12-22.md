# Adversarial review: `tests/unit/test_dualcrash.py` (568 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (30 tests). At linux-next tip
`3f3bc53d` the file differs by +13/−15 (DraStic removal, resumeTarget
signature, one dock assertion); every finding below stands at tip.

Evidence: full read of the suite, its `test_dual_screen.Sections`/
`function()` helpers, and the subject code in `nano/`. Suite run at
base in a detached worktree: **30 tests, OK** (CI-wired: `tests/run.sh`
quick discovers `tests/`). Fourteen named mutations were run against
the patch text/docs the suite reads: **11 stayed green**, 3 went red
(controls: panel-stack check 500→60000, settle-min 500→0, ticking the
TODO checklist). Deduped against the `test_dual_screen.py` review
(presence-in-series ≠ composed result, "gone" only inside hunks,
`function()` first-match/brace-naive, trial/gap constants named not
valued), the `dual_screen_test.cpp` and `NanoDisplayTarget_test.cpp`
reviews, and the NanoMenuMonitorMode review: those are cited, not
re-filed. This file is the Android wiring half: it asserts on the
patch hunks' new side (`left()`), plus a few direct reads
(`nano/NanoPlatform.h`, TODO/OWNER_DECISIONS/README).

## Verdict

An unusually thorough wiring checklist for one owner-reported crash:
the second surface is remade at its display's size, the game is
suspended before the swap is asked for, the hold follows every answer
(Keep/revert/B/trial-ended-elsewhere/failed Keep), the resume waits
out the settle under the right mutex, a refreeze timer needs no render
loop, a touch-only menu waits for the second screen, and quit paths
disarm the refreeze. Ordering assertions are everywhere and mostly
the right ones. Its weakness is that ordering is all it can see:
guards, argument identity past the asserted prefix, timer precision,
and several constants are outside the text it pins — and a third of
it pins documents instead of code.

## Medium-high

1. **Ordered calls need not be reachable calls.** The rebuild test
   pins `uiToPanel(false)` → `releaseSecondarySurfaces()` →
   `setupSecondaryEglSurfaces()` → `uiToPanel(panelUiWanted())` by
   first-occurrence order. Making either of the last two conditional
   (`if (w < 0) setupSecondaryEglSurfaces();`, likewise the UI
   return) stayed green — the surface is never remade / the UI never
   goes back, which is the crash this file exists to prevent, and
   every assertion still passes. Same shape throughout: presence +
   order, never the guard the call sits under, never an early return
   between the pinned lines.

2. **Argument identity stops at the asserted prefix.** The stale
   check is asserted only up to `shownW,`; swapping the seen-size
   arguments (`mSecondarySeenSize.second, .first`) stayed green, and
   deriving `shownW` from `getHeight()` stayed green — the surface
   is then remade (or not) against a transposed size. Only surface
   `[0]` is ever presented: a second secondary surface going stale,
   `mSecondaryCreatedSize` shorter than `mSecondaryEglSurfaces`, and
   setup failing after release (empty surfaces, UI returned to
   nothing, rebuild retried every ~1 s with no backoff or failure
   count) are all unpresented shapes.

3. **Timer precision is asserted as `usleep(`.** The refreeze timer's
   100 ms poll and the waiting resume's 200 ms poll are comments, not
   assertions: widening them to 10 s and 20 s stayed green. A 10 s
   poll fires the refreeze after the screens have already swapped
   back under the running game; a 20 s poll leaves the game frozen
   long past the settle. The arm's identity is the target time by
   value (disarm + re-arm at the same `atMs` lets the old thread
   fire), each arm spawns a detached thread capturing `this`, and
   neither shape is presented.

## Medium

- **Constants loose where the host suite only bounds them.**
  `kSwapHoldMaxMs` 25000→250000, `kSwapAfterTryMs` 3000→30000 and
  `kSwapSecondWaitMaxMs` 15000→1500000 stayed green here; the host
  `NanoScreenChoice_test.cpp` checks them only by inequality
  (`EXPECT_LE(... kSwapHoldMaxMs)`, `EXPECT_GT(kSwapSecondWaitMaxMs,
  ...)`), so the game can be held ten times longer than designed, or
  a touch-only menu can wait 25 minutes for a second screen that is
  gone, with both suites green. (`kSwapRefreezeLeadMs`→0 and
  `kSwapFreezeWaitMs`→0 also stayed green here but the host suite
  bounds those below; the settle clamp's 500 ms floor is exact here
  and went red — the pattern the others lack.)

- **The settle property is read "once" in one file's hunks.** The
  count is `mm.count(...) == 1` over MonitorMode's patch hunks, with
  absence checked in three named files; a second read in any other
  TU, or outside the hunks, is invisible. The member's default
  (`mSwapSettleMs{kSwapAfterTryMs}` → `{0}`) stayed green, so a swap
  path that never goes through `mainScreenChosen` can hold for 0 ms;
  the buffer size and the property's value dialect (garbage,
  negative, overflow — `swapSettleMs` parsing) are presented only
  through the clamp's two ends.

- **A third of the suite pins documents, and pins them shut.** Four
  tests slice TODO.md/OWNER_DECISIONS_45.md/README.md by heading and
  assert phrases, values-by-presence (`"3000"`, `"2000"` anywhere in
  the section), and the device checklist's unchecked boxes: ticking
  `- [ ] 1. (Blocking` to `- [x]` after actually running the Cube
  check turns the suite red (probe-verified). The settle grep pattern
  is extracted from TODO and matched against five hand-written log
  lines, never against lines the code's format strings produce, so
  the pattern and the logging can drift apart in argument order or
  wording the substrings don't cover. Editing the docs breaks CI;
  completing the work the docs describe also breaks CI.

- **Identity is package-shaped.** `swapTargetGone` is pinned by the
  `fg_prev_gone` property and `fg == t.pkg`; the same package
  relaunched as a new process, pid reuse, and a target whose package
  is running but is not the held game are unpresented, while
  `resumeTarget(pkg, pid)` is asserted as text only. A second swap
  chosen while a call/trial is already in flight, and
  `mainScreenChosen`'s own guards (`sel`, rows shown, already-panel)
  are never presented — only the refusal message's position is.

- **`waitSent`'s answer is pinned as ignored.** The revert path
  asserts the exact call and its position before `displayCommand`,
  but the timeout return is discarded in the subject and the suite
  codifies that: a suspend that never lands still swaps the screens
  back under the running game after `kSwapFreezeWaitMs`, with no
  log or distinction. The firmware `waitSent` line is asserted; the
  Linux seam's behaviour and a `waitSent` that returns false at once
  are not.

## Medium-low

- `test_the_state_is_declared` is a declaration checklist: types and
  initialisers of several members (`mSwapResumePending`,
  `mSwapTarget`, `mMainDone`) are unasserted, so a non-atomic or
  wrongly-initialised flag passes.
- Log-format substrings pin wording, not arguments: swapping the
  settle/answer values in the timing lines stays green, which
  silently corrupts the Cube settle-limit measurement the logging
  exists for.
- One unclosed-file `ResourceWarning` (`open(...).read()` for
  NanoPlatform.h) — the runner suppresses it, so it is invisible in
  CI output.

## Gaps

Static review plus mutation probes against the patch text; no Cube,
SurfaceFlinger, or system_server run — the swap/hold behaviour itself
is assessed from the code and the host decision suites, not observed.
Mutations were named shapes, not exhaustive. Whether `nano/` and the
patch copy can diverge is the nano-tree sync tests' surface, not
re-checked here.
