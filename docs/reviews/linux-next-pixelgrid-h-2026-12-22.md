# Adversarial review: `nano/shade/PixelGrid.h`

Single-file review, 2026-12-22. Queue base `373eaef6` (619 lines). At current
linux-next tip `14b93135` the header is 631 lines: a longer `verify_frames`
comment and four new state fields (`pairs_dark`, `candidate_dark`, `lock_rho`,
`pair_checks`). No finding below is fixed there; one is illustrated by it.
Review only; no fixes.

Dedupe: the `PixelGrid.c` review already filed the exported-API precondition
gaps (invalid spacing/origin hangs and UB, unvalidated tuning, cast-before-
clamp), the tracker state-identity holes, and the `-ffp-contract` parity note;
the parity-test review filed the uncompared-state and default-tuning-only
coverage. This review is about the header as a contract: layout, initialisation,
validity, and versioning. Evidence: reading the header, the base `.c` entry
points, and in-tree consumers, plus a small probe compiled against the base
header/`.c` (sizes, poison-after-init, invalid mode/line arguments).

## Verdict

Documentation is unusually thorough — provenance, ownership, units, per-field
comments, failure returns for the fallible entry points — and the shape is
right for a shared core: no heap, no globals, no platform types, C11 that also
compiles as C++ (probe-verified), caller-owned buffers. The weaknesses are
that *everything* is public and almost nothing is pinned: internal state is
exposed field by field, init functions leave most of the bytes untouched,
several contracts live only in comments, and there is no version or size
discipline for a header whose stated future is crossing into Android's
SurfaceFlinger (SA1) and already crosses into libthimsy-shade.

## Findings (new; real issues only)

### Medium — init does not initialise; most of a `pg_tracker` is untouched bytes

`pg_tracker_init` initialises the two axis trackers and never touches `ws`;
`pg_axis_tracker_init` sets `prev.n/lines/line_count` but not the six profile
arrays, and leaves `phases[]` beyond `phase_count` alone. Probe: poison a
`pg_tracker` with `0xA5`, init it, and all 1,168,584 bytes of `ws` and all
16,384 bytes of `x.prev.e` are still poison. That is fine for the current
callers (scratch is written before read), but the header never says which
fields are valid after init, which are scratch, or that the struct must not be
copied, compared, hashed, or serialised — copying a tracker (1,367,960 bytes
by value) copies ~1.2 MB of uninitialised memory, and `pg_tracker_reset`
re-init leaves the same stale bytes. The mirror case is also unstated:
`pg_tap_cache` needs no initialisation at all (cleared per pass in the `.c`),
but the header doesn't say so, so a careful caller zeroes 532,480 bytes for
nothing and a careless one can't tell whether it matters. State the
valid/scratch split per struct, or memset in init and pay it once per game.

### Medium — no ABI or version discipline for a cross-build header

Every struct is fully public, including tracker internals (candidate, hold,
verify, fine-try state), and consumers allocate `sizeof(pg_tracker)` from
*their* copy of the header (`grid_worker.c`, `grid_gl.c`, tests). Any field
addition changes layout silently — tip itself just added four fields to
`pg_axis_frame`/`pg_axis_tracker` since the queue base. Today everything is
one static build, so skew can't happen in tree; at SA1, or if libthimsy-shade
is ever shipped separately from its consumers, a stale consumer allocating the
old size against a newer library is a heap overflow with no version check to
catch it. `pg_tuning` has the same shape in miniature: no size/version field,
and a designated-initialiser tuning written against an older header gets 0 —
not the default — for any field added later, which the `.c` review already
showed can mean "lock on the default candidate" for `lock_frames`. An opaque
tracker/workspace (caller allocates `pg_tracker_size()` bytes) or at minimum a
`PG_ABI_VERSION` + size check at init would close both.

### Medium — magic-int modes and booleans; invalid values silently accepted

`pg_recon_axis.mode` is a bare `int` whose 0–3 meanings exist only in the
comment; there is no enum. Probe: `pg_axis_taps` with `mode = 7` or `mode = -1`
returns `r->size` and fills native taps, indistinguishable from mode 2 — a
corrupt or future mode renders *something* instead of failing. (Invalid-enum
fallthrough for `pg_crop`/`pg_grid_type` was filed in the `.c` review; `mode`
is the same shape in a struct field, where it is easier to persist or
serialise wrong.) Booleans are `int` throughout (`locked`, `bob`, `smooth`,
`mirrored`, `texel`, `reconstruct`, `analyse`/`sharpen` parameters) with no
statement that any nonzero value is accepted — mostly true in the `.c`, but
`pg_axis_tracker_init` stores `vertical` unnormalised, so the public field can
hold 7 while `pg_tracker_set_turned` compares it as a boolean. And
`pg_tap_count` returns 1 for an empty array and for all-zero counts (probe),
so "the most taps any pixel has" is never 0; a caller sizing a loop or table
from it can't distinguish "no taps" from "one tap".

### Medium — output validity and failure semantics are unstated

Several results carry fields whose validity depends on a flag, without the
header saying so: `pg_axis_frame.grid/rho/fit_rms/off_grid` when evidence is
not `PG_EVIDENCE_GRID` (the `.c` zeroes them via `axis_frame_init`, with
`fit_rms = off_grid = 1.0` sentinels a reader can't know are sentinels);
`pg_exact` fields when `measured` is 0; `pg_grid.ramp/smooth` on non-sharp
grids (`pg_axis_lock_equal` compares `ramp` even for bilinear, so a bilinear
lock with a stray ramp compares unequal to itself-as-default — the header
never says ramp must be 0 outside `PG_SHARP`). Failure outputs are likewise
implicit: `pg_crop_scale`, `pg_affine_invert`, `pg_plan_resample`, and
`pg_plan_native` all leave their outputs untouched on failure (probe-verified
for the first two) — good behaviour, but a caller who doesn't know it either
defensively zeroes (masking the untouched guarantee) or reads stale values
believing they were written. `pg_format_state` truncation is detectable only
via the snprintf count, and `out = NULL`/`cap = 0` are unaddressed.
`pg_sample_line`/`pg_exact_line` state no preconditions at all: probe,
`pg_sample_line(0, 0, 100)` returns `INT_MIN` through the same cast-before-
clamp shape the `.c` review filed elsewhere, and `pg_sample_line(0, 8, 0)`
returns -1, a plausible-looking row index.

### Medium-low — constant relationships are comments, not assertions

There is not one `_Static_assert` in the header, yet the `.c` and the GPU
passes depend on relationships between constants: `PG_TAP_CACHE` must be a
power of two (the slot mask) and large enough for the distinct phases (the
comment says "over twice PG_MAX_LEN"; 8192 is exactly twice 4096);
`PG_MAX_PHASES` vs the `bob_pairs` cap of 14 mentioned only in a comment;
`PG_MAX_WINDOWS` vs the clamp in `tuning_windows`; `PG_PASS_A_ROWS` vs Pass
A's shader rows; `PG_LINES_LEN` vs the raw-line layout, whose stride is the
profile's current `n` — so `pg_profile_resize` after lines are read silently
reinterprets every line, and the header never says resize invalidates them.
Editing any one constant breaks these silently, in some cases (tap cache) as
the infinite loop the `.c` review filed. The relationships belong in
`_Static_assert`s next to the defines.

### Medium-low — copy semantics and stack hazard unstated

`pg_profile` is 98,328 bytes and contains an owning-looking `float* lines`;
copying it by value (as `profile_copy` deliberately avoids, per the `.c`
review) shares the line storage with no stated ownership rule, and copying a
`pg_tracker` is a 1.37 MB by-value copy of mostly scratch. The header says
buffers are caller-owned and allocated once per game, but never says
heap/static only: a stack `pg_tracker` (1.37 MB), `pg_tap_cache` (532 KB), or
even `pg_profile` (98 KB) is fine on a desktop main thread and a crash on a
small thread stack — exactly the kind of caller SA1 adds. One sentence in the
top comment ("never stack-allocate these") is the whole fix.

### Low

- Provenance comment is stale: it cites `patches/thimsy/0001-thimsy.patch`,
  which no longer exists (the series is split; the reference now lives in the
  frameworks-native part), and says the parity test runs under `make check`
  where the Makefile target is `check-grid` (reached via `check`). The
  nano-144 commit list is the only pin, and nothing checks it against the
  patch series — the same unpinned-vendor shape filed for liba52, milder here
  because the parity test would catch arithmetic drift.
- Size claims in comments are approximate in the safe direction but unpinned:
  tracker "about 1.4 MB" is 1,367,960 bytes, tap cache "about 0.6 MB" is
  532,480, raw lines "about 0.4 MB" is 393,216. No assert ties comment to
  layout, so they will drift as fields are added (tip already added four).
- `pg_span` empty is documented as `{0, 0}` only; `{5, 5}` and inverted spans
  have no stated meaning, and `pg_mirror_span`/`pg_is_duplicate` don't state
  what they do with them.
- `pg_tuning` field comments cover the non-obvious fields well, but roughly
  half (the coherence thresholds, `duplicate_*`, `refine_frames`,
  `span_change_frames`) have no units or range at all; with custom tuning
  copied unvalidated (filed in the `.c` review), the header is the only place
  a future tuning author could learn the ranges, and it doesn't give them.

## Refactors, in leverage order

1. **Validity contract per struct**: which fields init makes valid, which are
   scratch, copy/compare rules, heap-only allocation — one comment block per
   public struct, plus memset-or-document for `ws`/`prev`.
2. **Version/size handshake** before SA1: `PG_ABI_VERSION` checked in
   `pg_tracker_init`, and a `pg_tuning` size field so older designated
   initialisers fail loudly instead of zero-filling new fields.
3. **Enums for mode and booleans** (`pg_recon_mode`), invalid mode returns 0
   from `pg_axis_taps`; `pg_tap_count` returns the true maximum.
4. **`_Static_assert` the constant relationships** and fix the tap-cache
   comment; state that `pg_profile_resize` invalidates raw lines.
5. Failure-output and field-validity sentences on the planning/exact/frame
   results; preconditions on `pg_sample_line`/`pg_exact_line`.

## Checked and cleared

- Include guard, `extern "C"`, only `<stddef.h>`/`<stdint.h>` included;
  compiles as C11 and as C++17 (probe). SPDX dual licence stated.
- No heap, globals, threads, GL, or I/O in the header; clock passed in;
  positions/units stated once at the top and used consistently.
- Ownership of `lines` storage and the `PG_LINES_LEN` bound are stated;
  `pg_profile_resize` failure semantics (`p->n` then 0) are stated.
- Fallible entry points document their 0 returns (`pg_compute_profiles`,
  `pg_unpack_profiles`, `pg_plan_resample`, `pg_plan_native`, `pg_crop_scale`,
  `pg_axis_taps` cap check).
- Struct sizes match the comment claims to rounding (probe, x86-64):
  profile 98,328; axis tracker 99,688; workspace 1,168,584; tracker
  1,367,960; tap cache 532,480; tuning 232.
- Enum values are explicit where they cross into shaders/tables
  (`PG_BILINEAR/PLATEAU/SHARP`, crop kinds); `pg_format_state` example matches
  the `.c` format.

## Gaps

Static review plus the named probe only; no device, GPU Pass A/B/C, or Android
build run. Whether SurfaceFlinger at SA1 would allocate these structs itself
or through a wrapper is read from the header comment, not an AOSP tree.
Consumer list from `git grep` at base; dedupe by prior report text.
