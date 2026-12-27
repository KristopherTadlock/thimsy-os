# Adversarial review: `linux/tools/overlay-z/src/ovz_core.c`

Reviewed at queue base `373eaef6` (747 lines). Current `linux-next`
`b7f38abd` changes only the Z4 row's title/program (DraStic named at base,
"a closed SDL program" / `--comm NAME` at tip); PR #164 (`af0ddc04`) is
byte-identical to base. Every finding below stands at tip and survives
#164. Review only — no fixes.

Evidence: full read plus `ovz_core.h`, the callers in `ovz_game.c`,
`ovz_plane.c` and `ovz_sdl.c`, `tests/core_test.c`, the Makefile's
`check` wiring and `linux/tests/test_devtools.py`'s table pin.
Independent arithmetic/parser probes (reservoir replacement, band
geometry, libc `strtod`/`strtoul` dialects); the repo code was not
compiled or run here, and there was no device run. Deduped against the
`ovz_game.c` review (its async-classification and verdict-binding
findings are extended at the core layer, marked) and the `ovz_plane.c`
review (its `--hold inf` is finding 8's root cause, cited not re-raised
as a plane bug).

Verdict: the pure-core split is right and the ordinary paths are
careful — blob bounds arithmetic, nearest-rank percentiles, sequence
wrap, CRLF-tolerant summary parsing. The weaknesses are identity and
windows: a saved summary does not prove which check, run shape or
fields it carries, percentiles silently become "the last N samples"
while mean/spread/max cover the whole run, and several parsers accept
a wider dialect than their headers promise.

## Medium-high

1. **A baseline summary has no identity, completeness or sanity
   contract, and comparison passes on defaults.** `ovz_summary_parse`
   (`:225-254`) ignores the `check=` line entirely, counts duplicate
   fields toward its return value (twelve copies of `frames=` return
   12), silently skips over-long values, and leaves missing fields at
   the cleared defaults (0, latency -1). The one caller accepts
   anything that is not `< 0` (`ovz_game.c:823`), so a one-line file,
   an S2 summary used as a Z2 baseline, or a truncated save is a
   baseline. Values are not range-checked either: negative or
   fractional counts, negative spread, and `inf` (finding 8) all
   parse. An `inf` baseline spread/p95 makes any run pass those arms;
   a run summary missing `ebusy`/`errors`/`foreign`/`missed` compares
   as zeros. `ovz_summary_write` (`:216-223`) also writes every field
   as `%.4f` through a `void` API, so write failure and a `check_id`
   containing a newline are indistinguishable from a good save.

2. **Percentiles are the last `cap` samples, not a spread over the
   run, and nothing records the window.** Once the buffer fills,
   `ovz_stats_add` replaces `samples[n % cap]` (`:131-136`) — a
   deterministic cycle whose retained set is exactly the most recent
   `cap` values (probe: cap 8, values 1..20 retain 13..20), despite
   the "keep a spread over the whole run" comment. Mean, stddev and
   max cover all `n`; p95 and the S2 latency median cover only the
   tail (65,536 intervals / 1,024 latencies in `ovz_game.c`), and the
   summary carries neither `n` nor the window, so a baseline/run pair
   can compare a whole-run spread against a tail p95 from different
   phases of different-length runs with no sign in the record. This
   extends ovz_game's verdict-binding finding: even a correctly
   labelled pair is not comparing like with like.

3. **The comparisons do not establish that the two runs are
   comparable.** `ovz_compare_z2`/`ovz_compare_s2` (`:264-334`) never
   look at `frames`, `fps`, `mean_ms` or `max_ms`, and compare
   `missed` as an absolute count, so a much shorter run passes the
   dropped-flip arm by construction and a run at a different refresh
   period is judged by the same absolute p95 slack. Negative/NaN
   fields make every `>` arm false (pass); the S2 arm checks latency
   presence but Z2 has no "anything measured" precondition at all —
   two zero summaries pass as "same as the baseline". The tolerances
   are documented guesses (header `:101-107`); the missing piece is
   the precondition, not the constants.

4. **Flip-event state transitions erase or invent gaps at the
   sync/async boundary.** `ovz_flips_event` (`:178-190`) always
   replaces `last_seq`/`last_us`, including for async events: a
   sequence jump absorbed by an async event is never counted, and
   the first sync event after async ones is measured against the
   async event's sequence, so gaps are counted or forgiven depending
   on which side of the boundary the jump lands (the caller's
   event-time async classification is ovz_game finding 8; this is
   the core state machine it feeds). Duplicate or backwards
   sequences are not distinguished from wrap: a gap just under
   2^31 counts as that many missed vblanks, a backwards timestamp
   becomes a negative interval in the statistics, and a
   non-positive/NaN `period_ms` silently disables or distorts the
   `late` arm. Nothing validates that events are monotonic, which
   is the assumption every derived number rests on.

5. **The IN_FORMATS parser validates bounds, not identity or
   structure.** `blob_header` (`:407-417`) checks only that the two
   arrays fit: version and flags are ignored, offsets may point into
   the header or make the format and modifier arrays overlap, and
   entries are read native-endian (`rd32`/`rd64` memcpy, `:389-399`)
   although the header promises a core that runs on any host.
   `ovz_in_formats_mods` stops at the first duplicate format entry
   (`:432-437`), so modifiers recorded against a second entry for
   the same fourcc are invisible; duplicate modifier entries are
   returned twice. `max < 0` writes nothing but still returns the
   count, `out == NULL` with `max > 0` dereferences null, and the
   `int` return truncates counts past `INT_MAX`. The kernel is the
   usual producer, so this is a record-integrity issue for the Z0
   dump rather than a hostile-input one — but dump already collapses
   absent/failed/malformed (ovz_plane finding 4), and a structurally
   odd blob is a fourth fact folded into the same output.

6. **kmsg parsing and classification are substring dialects, and one
   classifier has no production consumer.** `ovz_kmsg_parse`
   (`:454-474`) uses `strtoull`, so leading whitespace, `+` and `-`
   are accepted (`-1` wraps to a huge usec), the flags field may be
   empty, and pri/seq ranges are unchecked. The classifiers
   (`:488-512`) match substrings anywhere: "no underflow",
   "underflow counter: 0" and "gpu: reset completed" all classify
   as errors, while the generic `"gpu"` driver token makes the
   panfrost/lima/mali list redundant and matches unrelated clauses
   in the same record. Conversely, phrasings outside the list
   (other timeout/reset wordings, other GPU drivers) are silently
   not errors. `ovz_kmsg_is_gpu_reset` is exercised only by the
   test — Z12's actual watch is elsewhere — and the display-error
   pattern list is duplicated as a regex in `scripts/ovz-sample`,
   so the two copies can drift with no pin.

7. **Picture geometry trusts its inputs past the sizes the checks
   run at.** `ovz_fill` (`:516-525`) computes `x + w`/`y + h` in
   `int` (overflow is UB for large rects), casts `im->w`/`im->h` to
   `int`, and writes `row[xx]` for `xx < w` without checking
   `stride >= w` — a stride narrower than the width writes into the
   next row and past the end on the last. `ovz_band_for`
   (`:636-644`) forces `step >= 2` even when the picture cannot
   hold 16 steps (16x16 gives `x = -8`), so the menu ramp and the
   reference ramp clip differently and the Z1 comparison the band
   exists for is invalid at small sizes; huge `w`/`h` overflow the
   `(int)` casts in `ovz_game_rects`/`ovz_menu_rects` the same way.
   `ovz_digits` accepts zero/negative scale, and the rect
   functions count past a negative `max` without complaint. Normal
   panel modes are unaffected; the pure core is the layer the host
   tests are meant to pin, and they test one size (320x240).

## Medium

8. **The number parsers accept a wider dialect than documented.**
   `ovz_parse_double` (`:738-747`) rejects NaN but accepts `inf`,
   hex floats (`0x1p4`), leading whitespace and `+`, and rejects
   subnormals via `errno == ERANGE`; the header promises "a decimal
   with an optional fraction". `ovz_parse_u32` (`:727-736`) is
   base-0, so `010` is 8, and accepts leading whitespace, `+42`
   and ` -0` despite the explicit `-` check. This is the root of
   ovz_plane's `--hold inf`; it also reaches `--secs`, `--menu-hz`
   (range-checked by its caller) and every summary value.

9. **The check table's pass rules and programs are not pinned to
   section 12.** The comment at `:16-17` says ids and programs are
   pinned by `test_devtools.py`; the test actually pins the sorted
   id set and that each program string contains a known program
   name. Titles, pass rules and exact invocations can drift from
   overlay.md silently — the banner every program prints is then
   the drifted copy. `ovz_check_banner` also prints an unknown id
   raw (newlines included) and dereferences a null `out`.

10. **Modifier naming drops information silently.** `ovz_mod_name`
    (`:343-378`) omits AFBC bits it does not know, prints `?` for
    block values past the table while `ovz_mod_is_afbc` still
    claims the modifier, and truncates into small buffers without
    the closing paren or any truncation marker — the Z0 record can
    name a modifier that is not the modifier. `ovz_fourcc_name`
    passes `"` and `\` through as printable, leaving escaping to
    each caller (the JSON dump does; text paths print raw).

11. **Statistics numerics have unguarded edges.** Stddev uses the
    sum-of-squares form (`:144-150`): cancellation can drive the
    variance negative, which is clamped to a confident 0.0, and a
    single huge interval makes `sumsq` infinite. `ovz_stats_add`
    accepts NaN/inf/negative values, after which mean, min/max and
    the sort order are poisoned without signal.
    `ovz_stats_percentile` with `p = NaN` falls past both range
    checks into a `ceil(NaN)`-to-`size_t` conversion, which is UB.
    The struct's fields are public, so `sorted`/`count`/`cap`
    consistency is caller discipline.

12. **`why` truncation is silent.** `add_why` (`:256-262`) drops
    findings that do not fit and truncates the last line that
    partially fits, with no marker; a caller with a small buffer
    gets a PASS/FAIL whose stated reasons may be a prefix of the
    real ones. The one caller uses a generous buffer, so this is
    API contract, not a live bug.

## Checked and cleared

- Blob array bounds use 64-bit products; a short blob and a missing
  header are refused (`:407-417`), and the count-past-MAX contract
  works for ordinary sizes.
- Nearest-rank percentile is correct over the kept samples,
  including both ends (`:157-170`); empty stats return 0.
- Sequence wrap at 2^32 is handled for the ordinary one-step case,
  and `ovz_flips_break` correctly starts a new chain (`:178-194`).
- Summary round-trip, CRLF, unknown keys and bad numbers behave as
  documented for well-formed files (`:225-254`); identical
  summaries pass and each compare arm fires on its own input.
- Known AFBC modifiers name correctly, LINEAR/INVALID are special-
  cased, and another ARM type is not AFBC (`:338-378`).
- Ordinary kmsg records parse, extra flags are tolerated, and the
  tested display/GPU messages classify as intended (`:454-512`).
- At 320x240 the game/menu/Z1 pictures, clipped fills, stride
  padding, premultiplied vs straight ramp and `ovz_argb` rounding
  are right (`:516-723`).
- `ovz_parse_u32` rejects trailing junk and overflow;
  `ovz_parse_double` rejects trailing junk and NaN (`:727-747`).

## Refactors, in leverage order

1. Give the summary a schema: check id, required-field set,
   duplicate rejection, finite/range validation, and run shape
   (frames, period, sample counts/windows) recorded and required
   to match before comparing.
2. Make percentiles honest: true reservoir sampling, or label the
   window in the summary and compare only equal windows.
3. Add compare preconditions (measured, comparable length/period)
   separate from the tolerance constants.
4. Make flip events a state machine that rules on duplicate,
   backwards and async-boundary transitions instead of absorbing
   them into `last_*`.
5. Validate IN_FORMATS structure (version, non-overlapping arrays,
   duplicate formats/modifiers) and state the endianness contract.
6. One kmsg classifier shared by core and `ovz-sample`, with
   word-boundary/negation handling and a production consumer or
   deletion for the GPU-reset half.
7. Checked geometry types for pictures (stride, size and rect
   bounds) with small/huge-size tests beside the 320x240 ones.
8. Strict decimal parsers matching the header, and pin the check
   table's pass/program strings to section 12 exactly.

## Gaps

No build or device run here; `make check`'s core test was read, not
executed, and caller behaviour is from source. Kernel IN_FORMATS and
kmsg producer formats are taken from the code and comments, not from
a live device. Tip and #164 assessed by diff/blob identity.
