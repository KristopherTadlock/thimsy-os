# Adversarial review: `linux/src/libthimsy-shade/tests/grid_gl_test.c` (805 lines)

Reviewed at queue base `373eaef6`. Current linux-next tip `b7f38abd`
changes one comment line in this file (patch-series wording); PR #164
(`af0ddc04`) does not touch it or its subject. Findings stand at tip
and survive #164. Review only; no fixes.

Evidence: full read of the test, `shade_grid.h`, the reference
generator `tests/fixtures/pixel_grid/dump_reference.cpp`, and the
Makefile's `check-gl`/dump rules. No EGL/GLES libraries on this VM, so
the suite was not executed here; `check-gl` is excluded from
`tests/run.sh`/CI (already raised in the grid_gl/ShadeGlRunner
reviews, cited not re-raised). The `json_numbers` parser was extracted
and probe-run standalone (ASan+UBSan): missing key returns 0, a short
array returns 2 of 4 leaving the rest untouched, duplicate keys are
first-wins, `truex` parses as true, and a newline before the value
returns 0.

Deduped against: grid_gl.c (allocation/upload failure cached as
success, locale-formatted defines, GL-state contract half-kept,
readback failure policy), core_test.c (count floors, fixture parsers
defaulting silently, locale case never running), pixel_grid_parity
(tap tables compared on CPU). This review is about what this suite
itself can and cannot catch; where it fails to pin a subject finding
already raised, that is named as a coverage gap, not re-argued.

## Verdict

Where it looks, it looks hard: Pass A is compared entry-by-entry
against Android's C++ reference (all six profile arrays and every raw
line, both axes), Pass B pixel-by-pixel, the plan field-by-field at
1e-6, across five cases covering bilinear, nearest, tap tables on
both axes, tap tables on one axis, and the texel axis. The reference
is genuinely independent (the patch's `ThimsyPixelGrid.cpp`, not the
code under test). False confidence is structural: the reference files
are trusted without validation, three of the four test functions
compare the subject only against itself, Pass C's oracle is built
from the subject's own unchecked plan fields, and the presentation
shape is one square size, synchronously collected, on a fresh grid
per case — so the subject's known failure modes (resize, axis
change, queue depth, hostile GL state, locale, failure injection)
are exactly the shapes never presented.

## Medium-high

1. **Reference parsing is unvalidated, and a failed size check does
   not stop the reads.** `json_numbers` (`:123-149`) returns how many
   values it read; no caller checks the count. `check_plan` reads
   `v[0..5]` from an uninitialised `double v[6]` (`:251`) after calls
   that may have filled fewer (probe: short array leaves the tail
   untouched), and `case_plan` builds locks from an uninitialised
   `double a[3]` (`:235`) the same way — a renamed or truncated key
   in `plan.json` is undefined behaviour or garbage locks, not a
   clean failure. `json_number` defaults a missing key to 0, so a
   missing `lockedX` silently unlocks the axis. Duplicate keys are
   first-wins, `truex` reads as true, and `strtod` under a
   comma-decimal locale would truncate every fractional value at the
   decimal point. The binary side is worse: the size `CHECK` at
   `:309-311` records a failure and execution continues into
   `texture_rgba(SIZE, SIZE, frame)` and the profile/line loops
   indexed for the exact sizes — a truncated `frame.bin`,
   `profiles.bin` or `lines.bin` is an out-of-bounds read in the
   harness, not a reported mismatch. (`recon.bin` is the one file
   whose size gates its use.)

2. **Flip, GLES 2 and first-use are relative-only oracles; both-black
   passes.** `test_flip_and_es2` compares the y_up crop against the
   y_down crop turned over, and the GLES 2 crop against GLES 3's
   (`:497-505`); `test_first_use` compares the no-float crop against
   the float crop byte-for-byte (`:554-556`). None of the three
   asserts a single absolute pixel. If Pass C samples an incomplete
   texture and draws black while returning success — the subject
   behaviour already raised in the grid_gl review — every one of
   these checks passes on two black frames. The helpers cannot catch
   it either: there is no `glGetError` anywhere in the file,
   `texture_rgba` and `read_texture` never check upload or
   framebuffer completeness (`:164-192`), and `target_make`'s return
   value is ignored at every call site (`:377`, `:455`, `:517` is
   `plain_crop`'s). A failed target allocation reads back as
   whatever the incomplete FBO gives, compared only against itself.

3. **Pass C's oracle is built from the subject's own unchecked plan
   fields, then sampled sparsely.** `check_plan` verifies
   displayToTexel, span, grid, sharpK, reconClamp, both recon axes,
   sizes and the tables flag — but never `dst`, `src_clamp` or
   `recon_offset`, even though `plan.json` carries `srcClamp` and
   `reconOffset` (and `range`/`tapCount`, also unread). The Pass C
   expectation then uses the plan's own `dst` to decide which pixels
   are inside, its own `src_clamp` for the outside-span bilinear,
   and its own `recon_offset` for the recon sample point
   (`:380-392`): a wrong `dst` shifts the drawn picture and the
   expected region together, and a wrong offset moves both the draw
   and the oracle. On top of that the comparison visits every third
   pixel in both axes (one ninth of the frame), skips a 1px margin
   inside the picture edge — where span/clamp bugs live — allows
   3/255 while the header promises "8-bit rounding", and never
   checks alpha anywhere in the file (Pass B and Pass C compare
   channels 0-2 only; the reference recon alpha is 1.0 and unchecked).

4. **One presentation shape: square, unturned, fresh grid,
   synchronous collect.** Every case is 720x720, `turn` 0, one of
   two crop types, settings limited to enabled/crop_reconstruct/type
   (`:230-245`, `:449-453`). Each case creates a fresh grid and
   reconstructs once, so target resize, tap-table axis change on a
   live grid, and cache invalidation are never presented — the exact
   paths where the subject caches failure as success. Pass A is
   always `glFinish()` then a single collect (`:318-320`), so the
   three-deep readback queue, collect-before-ready, tag ordering
   with several in flight, and a dropped slot's effect on the drain
   are untested. No hostile GL state is ever set (bound sampler,
   rasterizer discard, blend/scissor, extra attrib arrays, pack
   alignment), no failure is injected (texture 0, small
   `max_texture_size`, shader-compile failure), and there is no
   comma-locale case for the subject's locale-formatted defines.
   `ts_grid_place`, `ts_grid_output` and `ts_grid_forget` are never
   called at all — `test_first_use`'s comment claims the plain crop
   draws "before Pass A, Pass B or the place pass is built" (`:542`)
   but only the resample path runs, and lazy building itself is not
   observable through anything asserted (`ts_grid_detects` before
   the first profile proves detection is permitted, not that Pass A
   was unbuilt).

5. **No count floor; bench mode always exits 0.** `main` prints the
   check count and fails only on a failed check (`:799-801`); a
   `run_case` that bails at `goto done` after the files check, or a
   deleted case/test function, shrinks the suite green. Bench mode
   returns 0 unconditionally (`:793-798`), discarding even the caps
   `CHECK` at `:790` — a bench run on a driver without float colour
   buffers prints its table (or "no detecting grid") and succeeds.
   Combined with `check-gl` being outside CI (cited above), nothing
   anywhere pins that these checks ran.

## Medium

- **Locks are reconstructed by assumption, not read from the
  reference.** `case_plan` infers grid type from recon mode
  (`mode == 1 ? PG_PLATEAU : PG_BILINEAR`, `:242` — modes 0, 2 and 3
  all become bilinear) and native count from the recon size
  (`grid.n = reconW`, `:241`). If the reference's lock and its plan
  ever disagree with those assumptions, the test plans from
  different locks than Android held and the plan comparison either
  fails confusingly or, where the fields coincide, passes on the
  wrong input. The dump could write the locks directly; it writes
  `nw`/`nh`, which the test never reads.
- **Caps are mutated into combinations no driver reports.**
  `caps2` is the llvmpipe caps with `gles_major` overwritten to 2
  (`:475-478`), keeping `float_targets` and friends from a GLES 3
  query; `caps_nf` likewise flips one field (`:526-528`). Whatever
  the subject keys off the other fields is exercised in a state
  production never produces, and real variation (small
  `max_texture_size`, no half-float linear, no fragment highp) is
  never presented. The GLES 2 no-Pass-B check passes texture name 1,
  a bogus name, so it also passes if reconstruct refuses for the
  wrong reason (`:521`).
- **Case identity is hand-copied in three places.** The five case
  names and their `crop_y` factors appear in `main` (`:774-779`),
  again in `bench` (`:702-708`), and implicitly in
  `dump_reference.cpp`'s `dumpCase` calls. A new reference case is
  silently untested; a changed crop factor in the dump is caught
  only indirectly through plan mismatch. The Makefile's dump target
  is keyed on `case_vonly/plan.json` alone, so deleting or
  corrupting another case's files does not regenerate them — the
  suite then reads stale reference data (or hits finding 1).
- **`slurp` truncates long paths silently** (`snprintf` into 512
  bytes, `:108`, result unchecked) and `egl_up` requests an
  `EGL_OPENGL_ES2_BIT` config for a client-version-3 context
  (`:69-72`) — fine on llvmpipe, a portability trap elsewhere. The
  file header still says "Written, not yet compiled (OA-36)"
  (`:31`), which no longer describes a suite the Makefile builds
  with ASan+UBSan.
- **Bench numbers measure synchronisation, and say so nowhere.**
  `time_profile`/`time_recon` `glFinish()` every iteration
  (`:587-613`), tags are ignored, and a collect that returns
  nothing is indistinguishable from a fast one. As a host
  old-against-new record that is defensible; as printed it invites
  reading as per-pass GPU cost.

## Cleared

- Pass A comparison is exhaustive where it runs: every entry of all
  six arrays and every raw line, both axes, with F16-scaled
  tolerances; the no-lines variant asserts `line_count == 0` on
  both axes, not just success.
- Pass B compares every pixel (RGB) of the recon against the
  reference, for both the two-tap and tap-table paths, and the
  tables flag is asserted to match the reference's mode choice in
  both directions.
- The plan comparison is exacting (1e-6 relative) over the fields it
  does check, and the reference is Android's own C++ from the patch,
  regenerated by the Makefile — not output copied from the subject.
- Missing `THIMSY_GRID_DUMPS` or no EGL context exits 1 with a
  message, not a skip; the five cases do cover modes 0, 2 and 3 and
  both crop types; the flip comparison is full-frame.
- The Makefile builds the suite with ASan+UBSan (leak detection off
  for Mesa's sake, stated), so harness memory errors of the
  finding-1 kind would at least be caught when someone runs it.

## Refactors, in leverage order

1. Validate the reference before trusting it: check every
   `json_numbers` count, refuse on missing/short keys, and bail out
   of `run_case` when the binary sizes mismatch instead of reading
   on. Initialise the value arrays so a short read is a failure, not
   UB.
2. Give flip/GLES 2/first-use an absolute oracle (a few known pixels
   of the ramp picture, including alpha), check `glGetError` and
   FBO completeness in the helpers, and honour `target_make`'s
   result.
3. Assert `dst`, `src_clamp`, `recon_offset` (and `range`/
   `tapCount`) against `plan.json`, then build the Pass C oracle
   from the reference values; compare every pixel including the
   edge margin, or state the sampling as a deliberate budget.
4. Present the shapes the subject can fail in: a resize and an axis
   change on one live grid, several profiles in flight collected
   out of the synchronous pattern, hostile GL state set before a
   pass, a comma-locale run, and at least one `ts_grid_place` /
   `ts_grid_output` case. Pin the check count in `main`; make bench
   mode propagate failure.
5. Write the locks (and case list/crop factors) from
   `dump_reference` into the dumps and read them, instead of
   reconstructing them by assumption in two hand-copied tables.

## Gaps

Static review plus the extracted-parser probe; the suite itself was
not executed (no EGL/GLES on this VM, `check-gl` out of CI), so
llvmpipe-specific behaviour — readback types, F16 rounding margins,
whether the tolerances are tight or loose on real Mesa — is from
code reading, not a run. Subject findings are cited from the
grid_gl review, not re-verified here. Tip and #164 assessed by diff.
