# Adversarial review: `linux/src/libthimsy-shade/tests/pixel_grid_parity.cpp` (1,083 lines)

Reviewed at queue base `373eaef6` (20 tests). Current linux-next
`5567085d` changes only a header comment (patch series wording);
PR #164 (`af0ddc04`) does not touch the file or its subjects.
Findings stand at tip. Review only, no fixes.

Evidence: static review against `nano/shade/PixelGrid.h/.c`, the
libthimsy-shade Makefile, `tests/run.sh` and the host-tests workflow
at base. No local run: the Makefile's 6 GB MemAvailable guard refuses
on this VM (~0.7 GB available) and was not bypassed, so no pass is
claimed here; CI wiring is traced from text.

Dedupe: the PixelGrid.c review already raised the detector's own
state-identity/evidence holes, the public-API precondition gaps, and
`-ffp-contract=off` being test-only. The runner_test.c review raised
check-gl being out of CI. Cited, not re-raised; this review is about
what the parity test itself can and cannot catch.

## Verdict

The right test for the job, and unusually thorough where it looks:
both trackers on the same synthetic frames with profiles, raw lines,
span, per-axis estimate (fine on and off), locks, last frame,
distinct/phase counters, overlay/suspect and wants-lines compared
bit-for-bit after every frame (`:187-268`), then exact fit, tap
tables, planning, state text and half conversion on shared inputs.
It genuinely runs in CI (`tests/run.sh cxx` → libthimsy-shade
`check` → `check-grid`, host-tests workflow). Its false confidence
is the parity shape itself: it proves the C port matches Android's
C++ on these inputs, and almost nothing about whether either is
right, whether the scenarios reach the states their names claim, or
whether the production input path (GPU Pass A readback, unpack,
custom tuning, real frame sizes) behaves the same.

## Medium-high

1. **No absolute expectations; Android's own assertions are
   discarded.** The Makefile turns `ThimsyPixelGrid_test.cpp`'s
   tests into unused functions and uses only its frame generator
   (header `:13-18`), so the reference's expected locks — the one
   place "this content locks at s=2.25" is written down — never
   run here. The only absolute assertions in the file are
   `pg_lock_reach` values (`:695-718`, deliberately C-only) and
   four reachability floors: sharp frames > 0 (twice), overlay
   > 0, suspect > 0, planned > 100 of 6,912 planning cases
   (`:533,556,660-661,1011`). EveryScaleAndMethod, FineGrids, Bob,
   NoGrid, ContentKinds and the rest assert only that the two
   implementations agree: a generator change that weakens the art
   (or a tuning change applied to both copies, which is exactly
   how this port is maintained) can leave both unlocked on every
   "lock" scenario, or both locked on the photo/noise/menu
   scenarios, and the suite stays green. Parity catches port
   drift; nothing here catches shared drift, and the scenarios'
   names promise the latter.

2. **Tracker state compared is a projection; the rest can diverge
   silently until it matters.** Per frame the test compares
   changed, lock (grid only when locked, `:107-110`), last frame,
   distinct count, phase-history *count*, overlay, suspect and
   wants-lines (`:240-261`). Not compared, though all are public
   in `pg_axis_tracker`: candidate grid/frames/doubtful/decisive,
   duplicate_used, hold history, refine state, phase contents,
   bob_until, shrink_since, measured/lock spans, verify countdown
   and verify grid/frames, fine tries/wait/recent. A port error in
   any of these is invisible until it flips a lock frames later —
   at which point the failure message shows two locks, not the
   state that diverged — and in scenarios that end before the
   flip (most run 4-6 frames; toasts are the long ones) it is
   invisible outright. The PixelGrid.c review's continuity
   findings (verify evidence across episodes, stale decisive
   candidate, bob across blank frames) live exactly in this
   uncompared state: parity on these scenarios cannot distinguish
   "both correct" from "both carrying the same stale state", and
   a C-only divergence there would need a longer scenario than
   any here to surface.

3. **The production input path is not the tested one.** Frames are
   720x720 (a few smaller), profiles come from the C++
   `profilesOf`, are compared against `pg_compute_profiles` on the
   full frame at tight stride with left/top 0 and raw lines always
   `PG_EXACT_LINES` (`:192-199`), and then the *C++* profiles are
   converted and fed to both trackers (`:204-205`). Never
   exercised: `pg_unpack_profiles` (the actual Linux/Android GPU
   readback path, F16, negative/NaN sanitising), sub-rectangles,
   padded stride, raw_lines 0 or partial, NULL profile, frames
   over 720 or near `PG_MAX_LEN` 4096, non-square panels. 17 of
   the header's 48 exported functions are never called here,
   including `pg_unpack_profiles`, `pg_profile_resize`,
   `pg_measure`, `pg_has_evidence`, `pg_is_duplicate`,
   `pg_mirror_span`, `pg_exact_line`, the affine helpers and
   `pg_axis_tracker_verify` (some are covered by core_test /
   android_crop_test; unpack and verify are the production-shaped
   gaps). A divergence in unpack alone — the one transform every
   real frame goes through — passes this suite untouched.

4. **Only default tuning, only well-behaved time.** Both sides run
   default tuning (`pg_tracker_init(..., NULL)`, `:175`;
   `const Tuning t`, `:207`); no scenario varies a tuning field,
   so a port error in reading any of the ~35 tuning values
   (windows clamp, exact_below, lock_frames, bob/snap/verify
   timings) is untested — and custom tuning is the stated SA1
   direction. Time is monotonic `+kFrameNs` with two jumps
   (+1 s, +1.1 s); no equal timestamps, no long idle, no
   boundary-exact bob_hold/snap_back/verify expiry, so the
   time-based state machines are compared only well inside their
   windows. Reset is called once, turned toggled twice; no
   reset-while-locked-then-same-content, no turned mid-lock.

## Medium

- **Estimator compared only on the measured span.** `pg_estimate`
  is checked on `findSpan`'s span, fine on/off (`:208-219`); the
  mirrored-span estimate the tracker itself uses internally, and
  spans from `pg_mirror_span`, are never compared directly, so a
  mirror divergence surfaces only if it changes a lock.
  ExactFit reuses the C++ span for both sides (`:761`), one frame,
  one seed, origins {0, 0.3, 90} on both axes.
- **Planning inputs are a narrow, well-formed slice.** Clip is
  always `kPanel`, buffer always 720x720, three bounds, four
  scales, six hand-made lock pairs, eight maps (`:941-1011`).
  No offset/small clip, no other buffer size, no negative or
  huge scale, no locked-with-n=0, no negative origin; planNative
  compared only where planResample succeeded. `planned > 100`
  of 6,912 cases would pass even if most of the matrix stopped
  planning. TapTables/TapsAndSharpCoordinates use lo=0, hi=720
  throughout (no sub-window, no lo>0), k sampled every 37/29/7,
  and the first loop leaves `cg.ramp`/`cg.smooth` uninitialized
  (`:791-795`, same at `:1037-1041`) — unread for bilinear/
  plateau today, indeterminate if that ever changes.
- **SameGrid's grid set is thin where it matters.** n fixed at
  256, s in {1.40625, 1.41, 2.8125}, origins {0, 0.1, 0.5}
  (`:722-733`): no pair differing only in n or by exactly one
  period of origin — the phase-only identity the PixelGrid.c
  review flagged is neither pinned as intended nor caught; no
  s at the tolerance boundary.
- **Failure inside `push` doesn't stop the scenario.** Profile
  and estimate mismatches are `EXPECT_TRUE` (`:195-218`); `run`
  continues feeding frames and most callers ignore its return
  (`:270-281` and call sites), so one divergence produces a
  cascade of secondary failures with the first cause buried, and
  the reachability counters keep counting a diverged run.
  `cAlloc` results are never checked (`:155-161`): an allocation
  failure is a null deref in the Pair constructor, not a test
  failure. No sanitizers in this build (Makefile: "no sanitizer
  (the frames are 720x720)"), so the C tracker's fixed arrays
  are exercised unsanitized at -O2 — the one suite that runs the
  full tracker is the one without ASan/UBSan.
- **No count floor; extraction is silent.** The gtest stand-in
  runs whatever registered and prints the count; deleting tests
  (or the sed in the Makefile failing to rename a future
  `TEST_F`, leaving Android tests to run — or not compile —
  unnoticed as a change in what's tested) stays green. The awk
  extraction from the patch series fails only on empty output:
  a truncated extraction that still compiles tests a reference
  that is not Android's.
- **Half conversion edges.** `halfToFloat` is exhaustive
  (`:1073-1077`, cleared below); `floatToHalf` steps h by 3,
  skips non-finite halves, and never feeds NaN or infinities
  (`:899-906`), so the saturation/NaN behaviour the header
  promises ("finite values; out of range saturates") is compared
  only on finite inputs. `sampleLine` is compared only at
  lines=96 (`:1078-1079`); `pg_exact_line` not at all, though
  FineGrids' overlay placement depends on its C++ twin.

## Checked / cleared

- Per-frame comparison breadth where it looks: profiles with raw
  lines bit-for-bit, span, estimate fine on/off, changed, locks,
  last frame, distinct/phase counts, overlay/suspect,
  wants-lines on both axes and the pair.
- onlyAsked modelling: raw lines withheld on the two-frame delay
  Android's pushAsked uses, asked state taken from the C++ side
  and wants-lines compared, so a C-side divergence in asking
  still fails.
- Scenario coverage of the named behaviours: fine grids, sharp/
  smooth/prescale, doubled-then-bilinear fractions, wider-union
  grids, overlay icons, toasts/snap-back/verify, bob and turned
  buffers, coloured bars, soft rows/columns, repeats and stills.
- Tap tables compared run-by-run including packed halves;
  tap cache is cleared per pass in the subject, so sharing one
  cache across the whole test is sound. State text compared over
  all lock pairs x texel flags; halfToFloat exhaustive.
- CI wiring: `tests/run.sh cxx` runs libthimsy-shade `check`
  (check-grid first) and the host-tests workflow runs cxx; the
  memory guard refusal is a suite failure there, not a skip.
- Both copies built with the same flags and `-ffp-contract=off`,
  so bit-for-bit comparison is meaningful on this host.

## Refactors, in leverage order

1. Absolute expectations per scenario: expected lock (s, n, type)
   or no-lock at named frames, imported from Android's test
   assertions rather than discarding them — converts shared
   drift and generator weakening into failures.
2. Compare the full tracker state (candidate, hold, refine,
   phases, verify, fine, shrink, spans) after every frame; the
   struct is public and the C++ side exposes most of it — where
   it doesn't, that asymmetry is itself the SA1 gap to close.
3. Production-shaped inputs: unpack parity on synthetic F16
   readback, sub-rectangle/padded-stride compute, raw_lines 0,
   a >720 and a near-4096 axis, one custom-tuning scenario.
4. Reachability floors per test (locks reached, bob entered,
   verify entered, planned fraction), a test-count floor, and
   sanitizers on a reduced frame set if 720x720 is too slow.
5. Fail-fast in `push` (return false on profile/estimate
   mismatch), checked allocations, initialized `pg_grid`s.

## Gaps

Static review only; the suite was not run here (Makefile memory
guard, ~0.7 GB available vs 6 GB floor, not bypassed) and no
mutations were executed — escapes are by reading. The Android
reference and generator were read through this file's usage and
the Makefile extraction, not line-by-line. Dedupe by prior report
text.
