# Adversarial review: `nano/shade/PixelGrid.c`

Single-file review, 2026-12-22. Queue base `373eaef6` (3,586 lines); the file is
byte-identical at current linux-next `8fabee35` (the `nano/shade/` delta there is
`ShadeCompile.h`/`ShadeFileIo.h` only). PR #164 (`remove/drastic-runner`) does not
touch it. Review only; no fixes. Deduped against the PR #160 reports: the only prior
mention is the unrelated Joey64 sharp-bilinear provision-root finding. No code was
executed; findings are from reading the file, `PixelGrid.h`, and the in-tree callers.

## What it is, provenance, architecture

The pixel-grid detector: per axis it finds the native pixel grid an emulator scaled
its frame from, from Pass A's per-column/per-row profiles, holds a stable lock across
frames, and plans Pass B (native reconstruction), Pass C (the draw), and a custom
preset's native view. It backs 4:3/8:7 Cropped Sharpen Pixels and every custom
preset whose target is surface.

Provenance is stated in the header and is the right shape: a port of Android's
`ThimsyPixelGrid.cpp` (nano-144, in the thimsy patch series) to C11 that also
compiles as C++, "same rules, tuning and arithmetic, step for step", with Android
still the reference until SurfaceFlinger adopts this copy at its next AOSP window
(SA1). A host parity test (`linux/src/libthimsy-shade/tests/pixel_grid_parity.cpp`,
`make check-grid`) runs both on the same synthetic frames and requires the same
locks after every frame, and also compiles the file as C++.

Architecture verdict: **the cleanest seam reviewed so far.** No heap, no globals, no
threads, no GL, no I/O, no platform `#ifdef`s; caller-owned tracker/workspace/
profiles, clock passed in. Linux differences live in the GPU Pass A and wrapper
code (`grid_gl.c`, `grid_worker.c`, `grid.c`), exactly where they should. Tuning is
default-only in tree (`pg_tracker_init(..., NULL)`); no preset or user input reaches
the tuning values — presets only decide whether detection/reconstruction runs and
consume the native-view plan. Game-frame content is the untrusted input, and it
arrives bounded: profiles capped at 4096 texels/axis, unpacking
(`pg_unpack_profiles`) maps negative/NaN/inf halves to 0.

The weaknesses are of two kinds: (1) tracker/estimator correctness — several
state-identity and evidence-accounting holes reachable from ordinary frame content,
all of which also exist in the Android reference by construction, so fixing them is
a parity decision, not a port fix; and (2) a public-header trust boundary that
states almost no preconditions, so several exported functions hang or hit UB on
inputs the in-tree callers never produce. That second class matters at SA1, when
Android compositor transforms/locks become callers.

## Findings (new; real issues only)

### Medium — candidate agreement ignores grid bounds; different pictures confirm each other

`PixelGrid.c:2719-2725` increments `candidate_frames` when `pg_same_grid()` matches,
then overwrites the candidate with the newest estimate. `pg_same_grid`
(`1600-1608`) compares type, spacing, sharp ramp/smooth, and origin **phase modulo
one pixel**; it does not compare `n` or absolute origin. Two frames with the same
spacing/phase but origin shifted by exactly `s`, or different native counts/crops,
count as agreeing. With default `lock_frames=2`, the second frame's bounds lock
after a single observation of those bounds. The same phase-only identity is used by
refine/verify comparisons. Phase identity is right for "same grid"; it is not
"same picture", and lock confirmation needs the latter (or a separate bounds check).

### Medium — a duplicate can complete a stale decisive fine candidate the repeated frame never found

The fine-candidate retention path (`2728-2734`) keeps `candidate_frames` and the old
`candidate_decisive` when a distinct frame reports only `fine_candidates` and
`exact_against()` is false. If that frame is then duplicated, `2604-2607` can lock
solely from `prev_scored && candidate_frames == 1 && candidate_decisive`, although
the duplicated frame itself found no grid and was not decisive — contradicting the
rule stated at `2601-2602`. The stale decisive flag also drives the moved-picture
and against-lock duplicate branches (`2608-2624`). Retention across non-consecutive
frames is documented intent; retaining *decisiveness* is the hole.

### Medium — bob/snap-back continuity is not broken by blank or no-evidence frames

Empty frames return at `2594-2597` and no-evidence distinct frames at `2638-2639`
without clearing bob phase history or `shrink_since`; duplicates retain both.
`note_bob()` (`2526-2545`) stores no timestamps. Alternating origins separated by a
blank scene, low-detail scene, pause, or long duplicate run are treated as
consecutive bob fields. Likewise one-end shrink time accumulates across gaps, and
`2669-2673` does not record *which* end shrank, so left-shrink followed by
right-shrink can satisfy `snap_back_ns` although neither end stayed shrunk that long.

### Medium — verify evidence survives across episodes and lock changes

`pg_axis_tracker_verify()` (`2575`) only sets the countdown; it does not reset
`verify_frames`/`verify_grid`. `lock_to()` (`2348-2363`) resets `verify_frames` but
not the remaining `verify` countdown; `unlock_axis()` (`2365-2375`) resets neither
verify nor suspect state. Countdown frames that are moved/bad/lock-changed decrement
`verify` without clearing `verify_frames` (`2799-2802`). So one coarser-grid sighting
from an earlier episode plus one in a later episode replaces the lock, despite the
"in a row" contract (`2807-2835`), and a leftover countdown can verify a different
lock from the one that triggered it.

### Medium — `acquire_fit` gives flat windows maximum regression weight, with a spurious origin

`1422-1430`, `1289-1313`. Window weight is `1/(e² + floor_rms²)`; a flat window has
`e≈0`, ~400× the weight of a detailed window, despite carrying no origin
information. For bilinear/sharp, `scan_origin` ties on all-zero residuals and
returns the scan edge, so the flat window's `ds` is `+0.48s` of pure artefact. One
flat quarter-span (sky in the selected lines) can dominate the slope/origin
regression and distort `s_new` (`1449-1452`); the final origin scan only searches
±0.04s around the biased origin (`1460`), so the true grid is rejected. For plateau,
flat windows return the hint origin at max weight, anchoring true drift instead.
Compounding: `rms_over` drops the worst of the 3 search lines (`1272`), so a window
with detail on one line can still score `e≈0` from the two flat lines. False-reject
channel for fine grids under partly-flat content.

### Medium — `rms_over` subset-dropping biases screens and contrasts

`1245-1278`, `1374-1390`, `1461-1479`. `keep = n - (n+2)/4`: for the screen's 2
lines this keeps only **1** — screen RMS/contrast/origin are decided by the single
easiest line, not "the worst quarter" as the comment claims. A spurious candidate
can pass the screen and consume one of only `PG_MAX_FULL_FITS=2` full fits,
starving the true candidate later in coarsest-first order, deterministically, every
retry. In `acquire_fit`, on-grid / half-off / spacing-off residuals each drop a
possibly different worst quarter, so contrast compares different line subsets; with
8 lines, 2 decisively contradicting lines are discarded. That is the stated overlay
tolerance, but at 25% of lines it also discards real content (HUD, second picture
region) and can false-lock.

### Medium-low — bad-hold unlock immediately relocks the same grid, looping

Candidate frames accumulate while locked whenever the lock is judged bad
(`2718-2727`). At `bad >= 2`, if the confirmed candidate is the same grid as the
lock, the axis unlocks (`2786-2792`) — but `unlock_axis()` does not reset candidate
state. Next distinct frame, the same estimate increments the already-confirmed
candidate (or a fine-candidate frame preserves it) and the unlocked branch relocks
it (`2796-2797`); hold history was reset by `lock_to()`, two more bad frames unlock
again. This is the unlock/relock loop the span-change branch explicitly avoids
(`2774-2782`); the bad-hold branch misses it. Effect: reconstruction/preset flicker
and tap-table rebuilds when off-grid/finer detail makes the lock "bad" while the
estimator keeps finding the lock's own grid.

### Medium-low — exact fit sees only the channel average

`945-978`. Lines are reduced to `(R+G+B)/3` before fitting. Complementary R/G
detail averages to constant grey: `prepare_lines` energy ~0, lines excluded, a fine
grid the per-channel profile energies can see is never exact-confirmed. Conversely
opposite-sign per-channel residuals cancel, so a wrong grid can score near-zero
RMS. A deliberate 3× cost saving, but a real false-reject/false-lock channel for
saturated complementary-colour content; worth a comment stating the trade, or a
max-channel-energy line selection.

### Medium-low — coarse candidate just under `exact_below` bypasses coherence and exact fit

`1630-1648`. `refine_candidate` allows 2% below `s_lo` (`1637`), so with defaults
`s≈1.47` is accepted into the coarse stage, where `s < coarse_min` returns on
phase-fit RMS alone (`1643`) — no `rho >= rho_acquire`, no exact fit — although the
header (`PixelGrid.h:71-74`) says grids under `exact_below=1.5` can *only* be
confirmed by the exact fit. Threshold cliff: `s=1.51` needs coherence, `s=1.47`
does not. Symmetrically, candidates up to 2% above `s_max` are accepted. The later
alias checks mitigate; the invariant as documented does not hold.

### Medium-low — worst-case estimator CPU is large and content-triggerable

`1663-1679`, `1783-1830`, `1397-1481`. Bounds are finite but generous: up to 64
frequencies, each trying plateau then bilinear refine; each refine runs phase-fit
plus coherence over up to 4096 events with `cos`/`sin` per event — order 2M trig
pairs per axis per estimate in the code-bound worst case, before exact fits; one
`acquire_fit` is ~100 texel-fits per span texel. Noisy/checkerboard content that
keeps the tracker unlocked with many spectrum peaks forces this repeatedly on the
grid worker. Bounded, so not an unbounded DoS, and it is off the render thread on
Linux; there is no per-frame budget or early peak-count reduction. (A bench exists:
`grid_bench.cpp`; the gap is a stated worst-case budget.)

### Medium-low — public API: invalid spacing/origin hangs or hits UB; preconditions unstated

The header exports ~30 functions with almost no stated preconditions, and several
assume finite, in-range grid/tuning/profile values:

- `pg_exact_fit` plateau with `s<0` (search=0): `fit_plateau_line` (`1172-1194`)
  loops forever (cell increments while the true index decreases; `j` never
  advances). `s=0`/NaN: `floor_int(inf/NaN)` at `1177`, out-of-range cast, UB.
  `acquire_fit` checks `s > 1` but its spacing-contrast probe computes
  `s2 = s·(1 - s/(hi-lo))` (`1475`), zero/negative when `s >= hi-lo` — a plateau
  grid with `s == hi-lo` can pass the gates and hang in the probe.
- `fit_bilinear_line`/`fit_sharp_line` cast `floor_int(u0…)` (`1020-1021`,
  `1078-1079`) *before* the scratch guard; tiny/huge/NaN spacing or huge origin
  overflows the cast first. Same cast-before-clamp shape in `pg_native_taps`
  (`2896-2910`), `pg_exact_taps` (`3189-3195`, cast before its guard),
  `snap_edge` (`3031`), `output_pixels` (`3515-3517`), `spectrum_peaks`
  (`437-438`), `place_on_span` (`726-733`), and `model_response` via public
  `pg_measure` with NaN/tiny `s` or huge hint (`216-217`, `341-347`).
  `split_at` (`525-530`) has no termination guard for `s<=0`/NaN.
- `pg_axis_tracker_push` does not validate `0 <= p->n <= PG_MAX_LEN` before
  `profile_copy` (`2580-2591`, `755-763`): `n > PG_MAX_LEN` overflows the tracker's
  fixed `prev` arrays; negative `n` becomes a huge `size_t`. `pg_estimate` with
  span > 4096 overflows the workspace event arrays via `events_of`;
  `prepare_lines` accepts `span.start == -1` and plateau `edge_origin` then reads
  `p->f[-1]` (`945-960`, `1282-1285`).
- `pg_compute_profiles` (`768-835`): `height=0` with a horizontal profile samples
  row `-1`; `t->sample_lines == 0` divides by zero (`816-817`); negative
  `raw_lines` silently accepted (the unpack API rejects it); `rgba`/`t`/negative
  `left`/`top`/short `row_bytes` unchecked. Production uses GPU Pass A + unpack, so
  this is the reference/test API — but empty layer geometry is a plausible future
  caller.
- `pg_axis_taps` mode 3 with `size > PG_TAP_CACHE` distinct phases fills the
  open-addressing cache and `tap_cache_slot` (`3233-3237`) loops forever;
  `pg_exact_tap_count` guards `n <= PG_MAX_LEN`, `pg_axis_taps` only checks
  `size <= cap`. In-tree caller caps at `PG_MAX_LEN`.
- Geometry: `pg_plan_resample` allows infinite/tiny scales and unchecked affine
  components (`3401-3450`); `pg_affine_invert` can return success with infinite
  translation (`2963-2975`); `pg_axis_aligned`'s relative epsilon treats some
  sheared matrices as aligned (`3043-3053`); `pg_crop_scale` with both dimensions
  infinite returns NaN factors with success, and an invalid crop enum falls through
  to 8:7 (`3562-3586`). Invalid `pg_grid_type`/recon `mode` fall through similarly.
- Custom tuning is copied unvalidated (`2295-2301`): `bob_pairs <= 0` makes one
  phase set bob; `lock_frames <= 0` can lock the default candidate; only
  `tuning.windows` is clamped (`79`). `pg_recon_axis_of` hard-codes
  `exact_below = 1.5` (`21`, `3067-3070`), so custom tuning above that would
  reconstruct an exact-fit lock with native taps instead of tap tables.

None of this is reachable from the current Linux game/preset path (default tuning,
profile-derived spans, detector-bounded spacing ~1.1–8.0, rotation/flip matrices
with 0/±1 entries). It is a shared-header contract gap that becomes live at SA1 or
any new caller. Fix once at the boundary: validate-or-document per exported
function; a `pg_grid`/`pg_tuning` sanity helper used by the entry points.

### Low

- Tap-cache interior margin one texel short on the right for 6-tap windows
  (`3225-3228` vs `3199-3201`): a cached rightmost window can end at `hi + 1` when
  reused at `c = hi - 6`; GL clamps, so exactness breaks in the last native
  column/row rather than OOB. Conditional on that window being chosen.
- `span_changes` counts moved frames, not confirmations of the same destination
  (`2676`): oscillation between two positions reaches `span_change_frames` with one
  observation at the final position (compounded by phase-only identity above).
- `exact_against()` treats any epsilon-better half-pixel fit as decisive
  (`2399-2402`): fine-candidate churn/delayed locking, not wrong locks.
- Fine-line demand can stick on for a held coarse lock (`2408-2410`, `2484-2486`,
  `2685`): Pass A asked for raw lines indefinitely; and during fine backoff,
  candidate retention still runs `exact_against()` work the backoff meant to space.
- Screen windows cover only three 96-texel windows at span quarters
  (`1318-1358`): detail near span ends on a long span screens the candidate out.
  Dof definitions differ by model (bilinear/sharp/plateau), favouring sharp a few
  percent on small windows; no minimum dof.
- Unpack sanitizes sign/finiteness but not magnitude (`889-925`): finite halves up
  to 65504 retained; thresholds assume normalized [0,1]. No overflow (double sums
  are far from limits); a hot/HDR readback silently shifts every threshold. The F32
  Linux unpacker has the same policy. Clamp to Pass A's mathematical ranges or
  document the invariant.
- `pg_profile_resize` failure leaves stale `line_count` (`738-751`);
  `pg_unpack_profiles` dereferences profiles before any NULL check and accepts odd
  `row_bytes`, forming misaligned `uint16_t*` rows (`894-920`). Production stride
  is a multiple of 8.
- Time contract unstated (`PixelGrid.h:409-410`): implementation assumes
  non-negative monotonic `time_ns` (`shrink_since=-1` sentinel, `now + bob_hold_ns`
  unchecked). In-tree caller uses `CLOCK_MONOTONIC`.
- Overlay-island containment uses fixed 1-texel reach and one end (`2565-2569`),
  narrower than `pg_lock_reach()` for coarse non-plateau grids; both-ends trim can
  return the full span including the other island.
- NaN reporting inconsistency: `ok` is fail-closed, but `measured=1` with NaN
  rms/origin is returned (`1465-1515`); `pg_has_evidence` counts NaN energy as an
  event; `pg_same_grid` returns true for two `s=inf` grids and is vacuous when both
  `n=0`. API-level only.
- Parity portability: exact Android parity is tested with `-ffp-contract=off`
  (`linux/src/libthimsy-shade/Makefile:176-183`) but production flags do not set it
  explicitly; borderline lock decisions could differ across future builds if FMA
  contraction differs. Pin the flag in production or document why defaults suffice.

## Refactors, in leverage order

1. **State-identity reset discipline in the tracker**: one place that clears
   candidate/verify/suspect on unlock, lock replacement, and new verify episode;
   candidate agreement that includes bounds (or a bounds-confirmation count);
   decisiveness that does not survive retention. Most Medium findings are this one
   shape: evidence outliving the episode that produced it.
2. **Boundary validation for the exported API** (pre-SA1): finite/range checks for
   grid, tuning, span, profile length, affine/scale at entry points, or explicit
   preconditions in the header where the caller must guarantee them. Cast-after-clamp
   everywhere.
3. **Exact-fit evidence accounting**: weight windows by information (detail), not
   residual alone; screen keep-count that matches its comment; contrast over a fixed
   line subset. These change lock behaviour, so they are Android-reference changes
   first, port second — or a documented divergence.
4. Continuity breaks: blank/no-evidence frames clear (or timestamp) bob phases and
   shrink timing; record which end shrank.
5. A stated per-frame CPU budget for the estimator (peak cap by strength, early
   exit), checked by `grid_bench` worst-case content.

## Checked and cleared

- Seam/architecture: no platform code, heap, globals, threads, GL, or I/O; census
  shows the sole include is its own header. Caller-owned buffers sized as documented
  (~1.4 MB tracker, ~0.4 MB raw lines); over-4096 frames refused at unpack.
- Events/coherence/FFT/spectrum: bounded by span/`PG_MAX_LEN`; FFT size a bounded
  power of two; peak insertion capped and stable; NaN energies excluded by `>0`
  tests on the production path.
- Estimator capacities: frequencies ≤64, accepted ≤65, phased ≤128 guarded, fold
  candidates bounded, full exact fits capped (`PG_MAX_FULL_FITS`), scan steps
  clamped. Scratch sizing in bilinear/sharp fits sound for finite in-range inputs.
- Half conversion: subnormals, signed zero, saturation, mantissa carry correct.
- Raw-line storage indexing exact at 4096×8; profile copy intentionally drops
  raw-line ownership.
- Tracker bounds: hold history ≤3, phase history trimmed and hard-capped, duplicate
  completion single-use, bob expiry before duplicate handling, empty frames clear
  `prev_scored`.
- Taps/packing in-tree: indices in `[lo,hi)` for sane grids, count clamped,
  Gram/ridge arrays bounded, cache cleared per pass, `first/64`+`first%64` encoding
  exact, GL caller rejects oversize axes.
- Geometry in-tree: affine compose/invert/map, region rounding/clamping, quarter
  turns/flips, native/upright/output dimension swaps, output clamped to
  `PG_MAX_NATIVE_OUTPUT`, caller checks texture limits. Crop formulas correct for
  finite positive sizes. `pg_format_state` bounded `snprintf`.
- No unbounded loops in-tree except the invalid-spacing API cases above; worst-case
  work bounded by profile length and fixed caps.

## Gaps

No device/host run and no code executed (parity/bench suites not run); findings are
from reading. Lock-behaviour findings (flat-window weight, subset dropping,
channel average, identity/continuity) are not demonstrated on captured frames —
`tools/pixel_grid/` replay would be the way to confirm frequency. Android reference
compared only via the header/parity-test description, not line-by-line. Dedupe by
report text.
