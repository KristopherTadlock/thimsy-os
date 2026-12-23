# Adversarial review: `linux/src/thimsy-padd/tests/merger_test.cpp`

Queue base `373eaef6` (737 lines, 37 tests in 4 suites). At current
linux-next tip `b7f38abd` the file is +179/−31 (47 tests): the merged
pad becomes multi-member `attachMember`/`detachMember`, idle-stick and
idle-trigger arbitration, player-device and odd-layout cases are added,
and `Merger.cpp`/`.h` change materially (+243/−… in the subject). The
findings below are at base; tip closes the multi-member/reuse shapes
that did not exist at base, but `releaseHeld` is still never called
there and the right-side gate, swap-pair and threshold gaps remain.
PR #164 (`af0ddc04`, DraStic removal) does not touch the file or its
subject. Review only; no fixes.

Evidence: full read of the test, `Merger.h`/`.cpp`, `padd_test_util.h`,
the padd Makefile and subject callers. Built standalone from the base
closure with the Makefile's ASan+UBSan flags (`MEM_FLOOR_KB=0`,
out-of-tree): **37/37 passed**. Sixteen subject mutations were rebuilt
and run against this suite: **twelve stayed green** (each named
below), four went red. Three unpresented shapes were probe-verified
against the same closure. Deduped against the padd-router review
(built-in `dropSource` without `gone`, merged-pad unplug/mouse combo,
attach failure state), the padd-main review (keyboard `releaseHeld`
grab race — a different `releaseHeld`), the chords_test review
(multi-edge hook batches), the router_lease/shared_cases/io reviews
(mirror/axis discards in their fixtures, no count floor in the padd
Makefile — cited, not re-raised), and `xform_stage_test.cpp`, which
does cover `setXform`/`setCalibrating` through this subject, so their
absence here is not counted.

Verdict: a strong exact-output suite for the shapes it presents —
remap/batch-until-SYN, two sources one target, hat synthesis,
calibration/inversion/clamping, intercept release/resume in one
batch, SYN_DROPPED resync, pass-through caps, face tag and swap,
hook withholding, merge-room layout/routes by family, adopted keys,
quiet detach, trigger-chord gate and synthetic L2. The false
confidence is at the transitions it never presents: a whole public
operation (`releaseHeld`) is deletable, replacing a merged pad is
deletable, the gate is only ever exercised on its left side, and
three state-machine seams (gone + synthetic trigger, partial-axis
sync, pending report across intercept) behave in ways no case states
— two of them contrary to the header's own contract.

## Medium-high

1. **`releaseHeld()` is never called, and deleting it stays green.**
   It is the Keep Running / sleep-thaw path (`Merger.h:206`,
   `Router.cpp:801`): release everything in one batch, suppress what
   is held, resume axes where they are. No test in this file — or any
   padd test — calls `Merger::releaseHeld`; mutating its body to a
   no-op passes 37/37. The intercept tests pin the sibling
   `setIntercept` transition, but `releaseHeld` differs where it
   matters: it stays on the same stream (pad or tap), so a held
   button must not re-press into the resumed game and a deflected
   stick must reappear in the same batch sequence. A parked game
   resuming with the resume press still down is exactly the stuck
   input this operation exists to prevent, and nothing would notice
   its loss. (Mirror's twin is likewise uncalled; the router review
   covers the Router-level resume, not this unit contract.)

2. **Quiet detach leaks the synthetic trigger release to the hook.**
   `TakenOutQuietlyReportsTheKeysOnlyItHeld` pins the contract for
   real keys: no hook release, keys reported in `gone`. But when the
   merged pad is detached with its trigger axis pulled (layout has
   `ABS_Z`, so the gate's synthetic `BTN_TL2` is down), probe-verified:
   `gone` comes back **empty** and the hook receives a
   `{BTN_TL2, false}` release edge. Cause: `dropSource` computes
   `gone`/`physical_` before `flush()`, while the gate still reports
   the synthetic key down; `flush`'s `gateUpdate` then drops it and
   `noteEdges` emits the release the gone path exists to suppress.
   A function/L2 chord held as the pad is unplugged or reassigned
   can therefore complete as a tap — the failure mode the header
   (`Merger.h:179-182`) says this path prevents. No case detaches
   with a trigger axis (or a kept synthetic key) held; the same shape
   applies to `dropSource(..., gone)` for a built-in trigger source.

3. **Replacing a merged pad is never presented; not detaching the old
   one stays green.** `attachMerged` promises "a pad merged before is
   let go first" (`Merger.h:193-195`), but every case attaches to an
   empty room. Deleting `if (merged_) detachMerged(out);` passes
   37/37: the old pad's routes, axes, trigger keys and hat would
   accumulate under the new pad's, its held keys never released, and
   both pads' events would drive the output through one source index.
   Reassignment is a normal Router operation (merge target changes),
   so attach-over-attach with the first pad holding a button, a
   deflected stick and a trigger — and with different caps/family —
   belongs here. Tip's member model changes the shape (places are
   reused, and tip tests reuse after detach), but attach-over-live-
   member is the base contract this suite leaves unpinned.

4. **The trigger gate is only ever exercised on its left side.**
   The fixture layout has `ABS_Z` and no `ABS_RZ`, so every gate case
   (chord block, kept synthetic key, adopted trigger, real+synthetic
   union) is side 0. Mutating the constructor so side 1 is never
   present passes 37/37. A device.json with both trigger axes — the
   shape the gate's two-sided design, `gateAdopt_[2]` and the
   claim-on-chord loop exist for — has no presented case: right
   chord block, right synthetic `BTN_TR2`, both sides held with one
   claimed, adopted right trigger. The merged pad's right trigger in
   this fixture is a `BTN_TR2` key, which exercises the other
   mechanism and masks the absence.

## Medium

5. **Sync replaces keys but only overlays axes.** `syncSource` is
   documented as replacing the source's whole state, and keys behave
   that way; axes do not. Probe-verified: after `ABS_X`/`ABS_Z` are
   driven to full, `syncSource(sticks, {}, {{ABS_X, 0}})` centres X
   and leaves `ABS_Z` shown at 255 — an axis absent from the sync
   map keeps its stale raw value indefinitely. `currentState()` only
   reports axes in the node's caps, so a spec axis the reopened node
   no longer has (or a caps change across reopen) is precisely the
   absent case, and a trigger or stick would stay deflected with no
   event ever correcting it. `SyncSetsAxesToo` presents all three
   axes at once; the partial map is unpresented. Related deletable
   laxity: sync inserting unrouted keys into `held_` (dropping the
   `routed()` check) also stays green — `BTN_Z` is already in the
   sync set and nothing states it must not be held.

6. **A pending report crosses an intercept switch unsuppressed.**
   Suppression is applied to `held_` at the switch, but events
   already queued in `pending_` for a source whose `SYN_REPORT` has
   not arrived are applied afterwards as fresh edges. Probe-verified:
   press queued, `setIntercept(true)`, then the report's
   `SYN_REPORT` delivers `tap BTN_TL 1` — a press that began before
   the menu opened reaches the menu, against the header's "inputs
   held at that moment are suppressed" rule. Reachability needs a
   report split across reads (or a lease change between the daemon's
   event reads), which is why it is medium, not high; but the suite's
   `feed()` always appends `SYN_REPORT`, so split reports,
   interleaved sources' pending batches, and pending state across
   drop/sync/detach are structurally unpresentable here — only two
   cases hand-roll `process()` at all. The same hole covers a pending
   release crossing intercept-off into the game.

7. **Swap's north/west pair and the trigger-key thresholds are
   unpinned.** The fixture pad has no `BTN_NORTH`/`BTN_WEST`, and the
   merge-room cases never press them: removing the NORTH/WEST pair
   from `desired()`'s swap loop passes 37/37, so half of ABXY Swap
   could silently stop swapping on pads that have all four face
   buttons. Likewise `ATriggerKeyHasHysteresis` samples 200/100/50
   of 255: moving the press threshold to `>128` or the release to
   `<=96` both stay green — the exact `kTriggerPress`/`kTriggerRelease`
   boundaries, and a trigger whose range needs scaling to reach them
   (the Bluetooth fixture's `ABS_GAS` 0..1023 route is asserted as a
   route, never driven), are unpresented.

8. **Route-shape laxity in `mergedRoutes` is invisible to the
   harness.** The route cases collapse `buttons`/`axes` into
   `std::map`s before asserting, so duplicate routes for one input
   code cannot be seen. Two subject laxities stay green: hat routing
   requiring only one of `ABS_HAT0X`/`ABS_HAT0Y` (every fixture has
   both or neither), and the Bluetooth right-stick fallback engaging
   with only one of `ABS_Z`/`ABS_RZ` present (which would also
   reclassify that axis from trigger to stick). Families presented
   are Standard, XInput and XboxBtLegacy only; the remaining
   `PadCodes` families' position maps are left to the shared drivers
   fixture, which the shared_cases review already found defaults
   unknown families to Standard.

9. **Late ranges neither flush nor clear.** `AttachSourceGivesLateRanges`
   pins the happy path (range arrives, next event rescales), but
   `attachSource` itself emits nothing: an axis already shown at the
   old scaling stays wrong until its next event, and if the new caps
   lack the axis, keeping the old range instead of resolving to
   none stays green (mutation-verified). In the daemon `attachSource`
   is immediately followed by a sync, which masks the no-flush half;
   the caps-shrink half is the reopen-with-different-node shape and
   is unpresented either way.

10. **Layout assertions are subset-shaped where it matters.**
    Plain `Layout` is exact for key/axis sets, but merge-room layout
    asserts presence of the standard set plus `ABS_RZ` absence — an
    extra declared key or axis (a capability games would see from
    the start, the thing merge room exists to fix in advance) passes.
    `UnknownNodeGetsTheStandardSet` pins size 13 but only two
    members. Axis ranges are sampled (`ABS_X` min, `ABS_Z` max, hat
    min); fuzz/flat/resolution of declared axes are never asserted,
    though `UinputSink` setup consumes them. `spec()` uses
    `EXPECT_TRUE` on parse, so a broken fixture spec degrades into a
    merger built on an empty spec and secondary failures rather than
    one clear one (the router_lease fixture point, repeated here).

## Low

- Hat arbitration between sources is unpresented: d-pad keys vs
  merged hat vs pass-through hat precedence, and opposite d-pad
  directions cancelling back to a held merged hat (probe: behaves
  sensibly — d-pad wins per axis, cancel returns the merged value —
  but nothing pins it; removing the merged-hat fallback for X alone
  stayed green because the merged-hat case drives Y).
- Intercept/swap/hook interactions are single-transition: withheld
  key across intercept on/off, swap toggled while a face button is
  withheld or held by the merged pad under intercept, face tag
  changed or cleared while held (release-tag preservation is pinned
  only for the merged pad's own tag), detach while intercept is on.
- Calibration boundaries are sampled at centre/full/clamp only:
  deadzone edges, trigger midpoint scaling, inverted trigger, and
  degenerate node ranges (min == max, flat beyond range) are absent
  here (Calibrate's own suite may cover the arithmetic; the merger
  wiring of it is what is thin).
- Unknown-source handling is pinned for `process` only;
  `syncSource`/`dropSource`/`needsSync`/`attachSource` with invalid
  or unmerged indices, and `detachMerged` with nothing merged, are
  unpresented. Event values other than 0/1/2 (negative, 3+) are
  never fed.
- `feed()` timestamps are always 0, so `nowNs_` never advances in
  this suite; the combo-window consumer is `xform_stage_test`'s,
  noted so the gap is not double-counted.
- No count floor for the suite (padd Makefile sums whatever ran) —
  the chords_test finding, cited.

## Checked / cleared

- Runs in CI: `tests/run.sh cxx` → padd `make check`, wildcard test
  discovery, ASan+UBSan with leak detection. Not a skip-in-CI suite.
- Exact ordered output vectors throughout, including SYN placement
  per device, tag-before-face-button on press and release, swap
  release-old/press-new in one batch, and intercept release batch
  ordering across pad/keys/tap.
- Mutation-red, i.e. genuinely pinned: intercept suppression of held
  inputs, withheld release clearing, merged stick yielding at rest,
  gone-path withheld clearing for real keys.
- Two-sources-one-target, adopted-key suppression (game and hook),
  quiet detach for real keys, trigger-chord tail staying held after
  chord ends, kept synthetic key holding the axis at rest, and
  real+synthetic trigger union are each presented in the shape that
  would break them.
- Pass-through caps discipline: undeclared key dropped, d-pad caps
  become hat, node hat passes through clamped, unknown node gets the
  standard set.

## Refactors, in leverage order

1. Call `releaseHeld` — pad and tap streams, held button, deflected
   stick and trigger, withheld key — and pin the one-batch release
   plus suppression, as the intercept cases do for `setIntercept`.
2. Detach/drop with the gate's synthetic key down (and kept): assert
   `gone` contains it and the hook hears no release; fix the
   gone computation to account for gate state if that is the intent.
3. Attach-over-attach: first pad holding key/stick/trigger, second
   pad with different caps/family; assert release batch and that the
   old routes are gone.
4. A both-trigger-axes fixture for the gate's right side and
   both-sides interactions; exact trigger-key threshold boundaries
   on a scaled range.
5. Partial-axis sync (absent axis returns to rest or is stated
   stale-by-contract), unrouted sync keys, split/interleaved pending
   reports across intercept, drop and sync — which needs a `feed`
   variant that does not force `SYN_REPORT`.
6. North/west swap on a four-face-button pad; route assertions
   without map collapse (exact vectors, duplicate detection);
   one-hat-axis and one-of-Z/RZ caps shapes.
7. Exact merge-room layout set and declared axis ranges;
   `ASSERT_TRUE` in `spec()`.

## Gaps

No device or daemon run; Router-level composition (lease timing vs
pending reports, sync completeness from real nodes) was read, not
executed, so finding 6's reachability is argued from the read loop
shape, not observed. Tip was assessed by diff, not rebuilt or
mutation-tested; tip's member/player-device additions may close or
move findings 3 and 8 in shape. Mutations were run against this
suite only — `xform_stage_test`, mirror and replay suites may pin
some deletable behaviours named here, and were checked for the named
APIs but not mutation-tested. Dedupe is by prior report text.
