# Adversarial review: `nano/test/unit/NanoGpuStall_test.cpp` (419 lines, 28 tests)

Reviewed at queue base `373eaef6` (subject and `NanoGpuStall.h`
sha256-verified against the laptop worktree). At linux-next tip
`6ec58779c` both files are byte-identical to base (empty diff), so
every finding stands at tip. Review only; no fixes.

Subject: the host suite for `nanostall::Detector` (`NanoGpuStall.h`),
the pure decision core that takes the Quick Menu over from the overlay
when the GPU wedges: summon/no-frame windows (800 ms, raise cap 3 s,
build cap 6 s, build-end grace), stuck GPU sections (750 ms),
display-change grace (2 s window, 5 s cap), forced/dead/
GPU-unavailable immediate verdicts, the function-button hold, and
latching until released. Callers read alongside: `NanoRescueCore.cpp`
(`stallEnv`, summon edges on `showOverlay`, `tick`, `open`'s
`mapRequested` from `summonCode()`, `release()` on close) and
`NanoRescueShm.h` (the `Snapshot` the fixture fabricates). The suite
is built and run by `tests/unit/test_nano_rescue.py` (`gpustall`).

Dedupe: the NanoRescue e2e review already files that
`OverlayDead`/`GpuUnavailable` are exercised only as detector outputs,
never through `Core::open`; the `test_nano_rescue.py` review files
the harness name-pinning only 11 of these 28 tests; the Linux
rescue-test review files the display-change window in
`RescueLinux`'s own reader. None of those is re-raised; what follows
is what this suite itself fails to pin, mostly mutation-verified.

Run evidence (VM, base extracts, sha256-matched to the laptop): the
suite compiled clean under `-Wall -Wextra -Werror` with ASan+UBSan
against the in-tree gtest stand-in and passed 28/28. A 19-mutant
battery against `NanoGpuStall.h` killed 3 and let 16 survive (named
below); a probe program verified the current behaviours quoted in
M2/M3 and the low section. No device, overlay, SurfaceFlinger or
real-heartbeat run; reachability through `Core` is argued from the
call graph.

## Verdict

A well-aimed suite for the headline timings: the 800/750/2000 ms
boundaries are pinned to the millisecond on both sides, the
build-end grace to exactly 800 ms, and a GPU lock during a monitor
connect is caught at the cap counted from the section's own start
even while marks keep arriving. The false confidence is in
transitions and combinations: every verdict is presented in the
state it is first expected in, so the tick-time GPU-unavailable
branch can be deleted outright, a summon taken while the screen is
off ages through the dark and stalls the healthy overlay on wake,
and the display-change constants can drift by seconds. Several
guards (`armed`, flags-vs-state, summon codes 0/2) are not pinned
at all.

## Medium

### M1. Post-summon transitions to dead/GPU-unavailable are unpinned: the tick GPU-unavailable branch is deletable
`AnOverlayThatCannotDrawIsTakenOverAtOnce` presents
`GpuUnavailable` only to `onSummon`; `NeverWithTheScreenOffOrDuringSetup`
ticks with it only while ineligible. Mutation-verified: deleting
tick's whole `GpuUnavailable` branch passes 28/28, as does narrowing
tick's dead-overlay guard from `(mSummonPending || env.showOverlay)`
to `mSummonPending` alone. The reachable path both mutants break:
the overlay answers a summon (pending clears), is up, then EGL/the
layer fails or the process dies while `showOverlay` stays 1 — no GPU
section is open and no summon is pending, so under either mutant no
verdict ever fires and the user is left with a dead overlay and no
CPU menu (the function-hold path needs `systemStuck`, which a
healthy system_server defeats). Probe-verified the current code
returns `GpuUnavailable`/`OverlayDead` on exactly that tick; the
suite never presents it. The mirror guard is also unpinned: removing
`(mSummonPending || env.showOverlay)` from the dead check entirely
passes 28/28, so a dead overlay parked hidden with no summon
latching `OverlayDead` unprompted is equally invisible (today
`Core::wantsTick` mostly keeps tick from being called then, but the
detector's own contract is what this suite exists to pin).

### M2. A summon taken while ineligible stays pending and ages through screen-off/setup, then stalls on the first eligible tick
`onSummon` records pending/code/frame-baseline before the
`eligible(env)` check, and tick's ineligible early-return leaves the
pending summon untouched. `NeverWithTheScreenOffOrDuringSetup`
presents screen-off and setup only with the same ineligible env at
both `onSummon` and `tick(60000)`, so the transition back to
eligible is never presented. Probe-verified: summon at t=0 with
`screenOn=false`, screen on at t=10000 with no frame drawn meanwhile
(the overlay was dark), first tick returns `Stall`; same for
`setupActive` ending. Through `Core` this is a `showOverlay` edge
while the screen is off (or setup runs), `showOverlay` still 1 at
wake, and the first tick landing before the overlay's first
post-wake frame — a false takeover of a healthy overlay, against
the header's "never while the screen is off" (the verdict is
delivered after wake, but the wait that convicts was served in the
dark). `armed()` also returns true throughout the ineligible
period. Whether the fix is to not record an ineligible summon, to
restart its window at eligibility, or to clear it on the ineligible
tick, the suite currently pins none of them: a mutant doing any of
those passes, and so does the present behaviour.

### M3. `release()` (and `onSummonCleared()`) leave `summonCode()` stale, and no test looks at the code after release
`TheControllerViewSummonIsRemembered` checks the code only while
latched; `OnceTakenOverItStaysUntilClosed` releases and immediately
re-summons with QuickMenu, overwriting the code before anything
reads it. Probe-verified: ButtonMap summon stalls, `release()`,
then a stuck GPU section with no new summon returns `Stall` with
`summonCode()` still 3. `Core::open` computes
`mapRequested = summonCode() == kSummonButtonMap && why != HoldNoSummon`
for every verdict, so that second takeover opens the controller
view the user did not ask for. Reachability: `Core`'s shown path
tracks `mLastShow` while the CPU menu is up, so if `showOverlay`
never fell during the takeover, the post-close GPU stall arrives
with no summon edge to overwrite the code. The same staleness
applies after `onSummonCleared()` followed by a shown GPU stall.

## Medium-low

### M4. The hold verdict's ordering against eligibility and the latch is unpinned
Mutation-verified: moving tick's hold branch above the
`eligible(env)` check passes 28/28, and so does moving it above the
latched check. No test presents a 2 s hold with `systemStuck` while
the screen is off or setup runs (`Never...` leaves
`functionHeldMs` at 0), nor a hold while a verdict is already
latched (`OnceTakenOver...` leaves it at 0). The first mutant opens
the CPU menu on a dark screen or over first-boot setup — the two
states the header says never; the second re-latches `HoldNoSummon`
over a `Stall` already being shown, changing the reason (and
`mapRequested`) under the user. The hold's own guards
(`systemStuck`, `summonDuringHold`, `showOverlay`, the 1999/2000
boundary) are pinned; only its position in the order is not.

### M5. The display-change constants can drift by seconds; raise/build caps are only loosely bounded above
The suite mixes literals and constants. 800/750/2000 are
literal-pinned both directions, but mutation-verified:
`kDisplayChangeCapMs` 5000→9000 passes 28/28 (every display test
either uses the constant itself or stops well inside it —
`AChangeSeenDuringTheSectionCounts` ends at t=24000 and never
asserts the stall at section-start+5001), and
`kDisplayChangeWindowMs` 2000→250 passes 28/28
(`AnOldDisplayChangeGivesNoGrace` constructs its section at
mark+window+1, true for any window; the tightest real constraint
is the 200 ms mark-to-summon gap in the summon-during-change
tests). So the grace can silently become 9 s, or shrink to a
quarter-second that no longer covers a monitor connect, with the
suite green. `kRaiseCapMs`→6000 and `kBuildCapMs`→9000 are killed,
but only indirectly (the long-build grace test and the build loop's
7000 ms ceiling), bounding them to roughly ≤4800/≤7000 rather than
the documented 3000/6000 — `ARaisePastItsCapIsAStall` and
`ABuildIsGivenItsCapEvenWithoutLoopProgress` tick at the constant
itself. These are owner-tunable values (OWNER_DECISIONS_45 names
the display pair), which is exactly why the suite should pin the
current numbers literally.

### M6. Display-change and flag combinations are presented only one at a time
Mutation-verified survivors, each a plausible refactor slip:
extending the summon limit for a display change only when the
raising flag is clear (a raise during a monitor connect then stalls
at 3 s instead of waiting the 5 s cap — the summon-during-change
tests set no flags, the raise tests set no mark); capping a build
at the display cap when a mark is present (building+mark stalls at
5 s instead of the 6 s build cap); and suppressing the stuck-GPU
branch while the raising flag is set (a section wedged during a
raise is then caught only by the 3 s raise cap, not at 750 ms —
`ABuildWithAGpuSectionStuckIsAStall` pins the building case, the
raise-uploads test's section is short). The detector's whole
purpose is these overlaps (a monitor connecting during a raise is
test 47's scenario); the suite presents each mechanism in
isolation.

### M7. Summon codes 0 and 2 are never watched to a stall, and a second summon while pending is unpresented
`TheSettingTakesQuickMenuSummonsAtOnce` presents codes 2, 3 and 0
only to `onSummon` under `forced`; only codes 1 and 3 are ever
ticked to a stall. Mutation-verified: recording pending only for
QuickMenu/ButtonMap passes 28/28, so the power-hold menu (0) and
Applications view (2) summons going unwatched — a wedged GPU on
those summons never rescued — is invisible. Separately, no test
calls `onSummon` while a summon is already pending: probe-verified
the current code resets the window and the code (summon at 0,
re-summon at 700, stall at 1501 not 801), and a mutant ignoring
the second summon passes 28/28. Through `Core` a second edge needs
a `showOverlay` flap, but a flap inside one tick interval is
exactly how a re-summon would arrive without a cleared edge.

## Low

- **`armed()` is barely pinned and has no production caller.**
  Mutation-verified: dropping `env.showOverlay` from `armed()`, or
  dropping `mSummonPending`, both pass 28/28 (the suite checks
  armed only for a hold, while latched, and after a cleared summon
  with a hidden env). No caller in `nano/` uses `Detector::armed`
  (`Core::wantsTick` re-derives it from `mLastShow`), so the
  contract the header documents ("whether tick() needs calling")
  is both dead and unpinned; a future caller trusting it could
  stop ticking during a pending summon.
- **Flags vs state is never separated.** Every raise test sets
  `state = Raising` and `kFlagRaising` together, and building
  tests vary state inconsistently. Mutation-verified: taking the
  raise cap from `state == Raising` instead of the flag passes
  28/28. In production the two are separate heartbeat atomics read
  field-by-field, so torn snapshots (state Raising, flag already
  cleared, and vice versa) are real inputs the detector's
  flag-based contract should be pinned against.
- **Verdict priority when causes coincide is unpinned.**
  Mutation-verified: checking dead before forced in `onSummon`
  passes 28/28 (probe: forced+dead currently returns `Forced`, so
  the menu says "CPU Quick Menu is on" rather than "graphics
  aren't available" for a dead overlay). Hold-vs-dead,
  GPU-section-vs-frame-answered and dead-vs-GpuUnavailable
  orderings are likewise presented only in isolation; the reason
  string and `mapRequested` are the visible stakes.
- **Time-domain edges are unpresented: future marks and sections.**
  `displayChanging` has no upper bound, and `Core::followDisplays`
  accepts a heartbeat mark however far ahead it is. Probe-verified:
  `displayChangeMs` far in the future grants the 5 s cap to both a
  GPU section and a summon wait, and would keep granting it to
  every wait starting before mark+window — a corrupt or
  clock-skewed heartbeat mark disables the 750/800 ms detection
  for as long as it stays ahead. A `gpuOpStartNs` in the future
  similarly delays its stall until the clock catches up. No test
  presents a mark or section start after `now` (the rescue-test
  review filed the future-section case for the Linux reader, not
  for this detector).
- **Fixture dead weight misleads.** `progressSeq` is incremented
  through the healthy-raise and slow-build loops although the
  detector never reads it (`ABuildIsGivenItsCapEvenWithoutLoopProgress`
  proves the point the other way); `pid` is set and never varied,
  so an overlay restart mid-summon (new pid, seq continuing in the
  persistent heartbeat) is unpresented; `state` is set to
  Shown/Raising in tests whose outcome depends only on flags and
  `showOverlay`. A reader reasonably infers these inputs matter.
- **Assertion style hides values.** Every verdict check is
  `EXPECT_TRUE(a == b)` (one `EXPECT_EQ` in the file), so a failure
  reports no expected/actual verdict, and the loop tests
  (healthy summon ~200 ticks, slow build, monitor connect) emit a
  failure per tick with no tick value attached — the first failing
  tick, which is the diagnostic, has to be reconstructed by
  counting.

## Cleared

- Exact boundaries both sides for the summon window (1800/1801),
  GPU section (10750/10751), hold (1999/2000), and the build-end
  grace (4800/4801 after a 4 s build); a short early build keeping
  the raise cap from the summon.
- A GPU lock during a monitor connect caught at the cap from the
  section's own start while marks keep arriving every tick (the
  cap-from-latest-mark mutant is killed); an old mark giving no
  grace; a summon during a change stalling at summon+cap.
- Forced only for QuickMenu among codes 0/2/3; hold suppressed by
  a healthy system, a summon during the hold, and the overlay
  already up; latch holding against recovery and re-summon, then
  release re-arming to a fresh stall; cleared summon unwatched;
  hidden overlay's stuck section unwatched; building with a stuck
  section stalling at the GPU cap, not the build cap.
- The frame-answers-summon rule pinned as frameSeq-only (a frame
  while state is still Hidden answers), matching the detector's
  contract.

## Refactors, in leverage order

1. Present the transitions: GpuUnavailable/dead arriving after a
   summon is answered and while shown; dead hidden with no summon
   (M1).
2. Decide and pin ineligible-summon semantics across the
   screen-off/setup boundary (M2); clear `summonCode` in
   `release()`/`onSummonCleared()` and pin it (M3).
3. Present hold while ineligible and while latched (M4); pin
   `kDisplayChangeCapMs`/`kDisplayChangeWindowMs` (and raise/build
   caps) with literals (M5).
4. Cross the mechanisms: display mark × raising/building flags,
   stuck section × raising flag (M6); watch codes 0/2 to a stall
   and pin re-summon-while-pending (M7).
5. Pin or delete `armed()`; separate flags from state in the
   fixture; pin verdict priorities and future-mark/section inputs;
   `EXPECT_EQ` with tick values in loops.

## Gaps

Host-only: no device, overlay, heartbeat file or `Core` run, so
M2/M3 reachability (summon edges across screen-off, `showOverlay`
never falling during a takeover) is argued from `Core`'s edge
tracking, not observed. Mutants were applied to the header copy in
the extract, not through the Python harness; the harness's own
build of this suite was not re-run. Tip assessed by empty diff for
subject and header, not recompiled.
