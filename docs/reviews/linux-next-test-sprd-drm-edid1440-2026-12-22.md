# Adversarial review: `tests/unit/test_sprd_drm_edid1440.py`

Reviewed at queue base `373eaef6` (659 lines, 14 tests). Test and subject
`scripts/sprd_drm.py` byte-identical at current linux-next tip `fe5b0e7a`, so
all findings stand at tip. Review only; no fixes.

Run evidence: suite extracted at base with its dependencies and run under
unittest: 13 passed, 1 skipped (`test_real_module`, stock `.ko` absent).
Helper probes executed for empty/single/duplicate lists and inferred-mode
shapes. CI wiring: `tests/run.sh quick` unittest discovery includes it.

**Dedupe:** the `sprd_drm.py` subject review already filed the weak
EDID1440 mark check (M6: no flags/even/refresh re-check), pregone-mock doc
pins passing against stale docs (M3), real-module/pin tests skipping in CI
(M5), first-match pick with no link fallback, and env downgrade (M1). Cited
below only where this file's own modelling extends them.

## Verdict

One of the strongest suites in the queue: exact disassembly of all 64 new
words, branch-target confinement, the pick/mark executed on the refresh
suite's connector model against two real EDIDs, bounds table (clock, rounded
refresh, flags, even-horizontal), the bit-0 core-prune regression pinned
both ways, release/env/build-switch pins. The weaknesses are in the model
around the caves: `kept()` stops at the link-check door and calls it kept,
the EDID list builder is a partial re-implementation of DRM's, and several
list shapes the pick will meet are never presented.

## Medium

### M1. `kept()` never executes the link/width/Y420 checks it claims to keep through
`mode_valid` (:122-129) stops the machine at `LINK`/`CLOCK_HIGH`/
`Y420_RECHECK`, and `kept` (:140-157) counts anything not `CLOCK_HIGH` as
kept. So "the probe keeps exactly one 2560x1440" (:218-222, :307-318) is
proven only up to mode_valid's door: a trained link too slow for the picked
241.5 MHz timing (HBR×1 = 241.5 MHz needs 724,500 B/ms vs 270,000 capacity),
a width-check rejection, or the Y420 recheck dropping it would all still
read as kept here. This is the test-side half of the subject review's
first-match/no-fallback finding: the suite cannot distinguish "picked and
drivable" from "picked and then dropped by the link check, table record
already suppressed" — the exact end state (no 1440p at all) the feature
exists to avoid. The refresh suite's model has link machinery; this file
doesn't drive it (no rate/lanes parameter anywhere).

### M2. `listed()`/`detailed()` is a partial DRM re-implementation, unvalidated against DRM
- Only the first CTA block is read (`edid[128:256]`, :74); extension count,
  checksums, CTA tag/revision, and data-block contents are unchecked, and
  the DTD walk `range(cta[2], 110, 18)` trusts the offset byte. A 128-byte
  EDID raises `IndexError` (probe-verified); an all-zero 256-byte EDID
  yields no detailed modes silently.
- Standard/CTA modes come from the refresh suite's table with invented
  porches and uniform flags `0x5` (:94), then detailed timings are removed
  from that list by exact tuple `rest.remove(...)` (:92-93) — first-match
  removal, so a duplicated timing (detailed + VIC identical) removes the
  wrong instance and ordering/counts silently shift.
- The Dell fixture's claim "serial zeroed, checksum made again" (:27-28)
  is asserted nowhere; neither fixture's checksum/extension-count is
  verified, so a corrupted hex digit in a non-DTD byte would pass as long
  as the 1440p assertions hold.
Both real monitors present the identical CVT-RB 241.5 MHz timing, so the
"two real EDIDs" are one timing shape twice; no base-block DTD 1440p, no
standard-timing/VIC 1440p, no range-inferred mode in the integrated list
(the inferred case is tested only isolated in `test_inferred_mode`).

### M3. List shapes the pick meets in production are never presented
`get_modes` forces every EDID mode's type to `0x40` (:109), so a preferred
1440p (`0x48`), a USERDEF-carrying detailed timing, or a mode already
marked by an earlier probe is never walked. Also unpresented: 1440p as the
first/only list entry in the bounds table (always behind a 1080p), an
empty-but-present EDID list in the suite proper (probe: works, adds
720p60 only — but no test pins it), duplicate exact 1440p timings through
`kept` (probe: one kept; the merge model dedupes by timing tuple
first-wins, :148-152, while the subject comment relies on DRM's type-OR
merge — the model assumes the conclusion), and a second probe of the same
connector (mark already set, vrefresh already rewritten).
`get_modes` asserts unmarked modes' type bits only (:118-119): their
timings and vrefresh are unchecked, so a pick that corrupted a neighbour
mode's fields (other than type) would pass; added records are checked as
(h, v, hz) only, porches/flags/type of the added table record unchecked
here (record bytes are pinned in `test_disassembly`, the added instance
is not).

### M4. `core_prunes` models one clause of `drm_mode_validate_basic`
(:132-137) Only type-bits-outside-`TYPE_ALL` is modelled. The real check
also rejects bad clocks/totals/flags shapes; a pick/mark change producing
a mode the core prunes for a non-type reason stays green. This is the same
class as the 2026-12-08 bit-0 bug the file proudly regression-tests: the
model was extended exactly to the clause that bit, no further. Relatedly,
`test_mode_valid` never presents type `0x61`/`0x41`-with-USERDEF variants
that pass the mark check but die in the core, and `test_inferred_mode`
asserts only the branch target, not type/vrefresh out — and presents only
size/clock variants, codifying the subject M6 weakness (probe-verified:
interlaced, odd-htotal, and ~30 Hz USERDEF 2560x1440 all reach `LINK`).

## Medium-low / low

- Bounds table gaps: flag bits beyond interlace/double-scan (composite,
  broadcast, 3D bits the `lsr #4` check also rejects), nonzero
  hskew/vscan, sync start/end beyond htotal, zero clock/htotal/vtotal
  (division path), exact .5 Hz rounding boundary, pick clock 297001
  (only 297002; mark side has 297001). Each is one row; the table's
  completeness is the suite's main claim.
- `test_release_and_build_switch`/`test_build_name_and_log` are substring
  and regex checks over `build.sh`/`build_144.sh` plus self-generated fake
  pins: a build.sh that sets the env var but never reaches the patcher, or
  exports it after the dlkm step, passes if the strings stay in order.
  Invalid env values (`yes`, `true`) unpresented (subject M1).
- `test_docs` asserts substrings under the pregone mock (subject M3):
  passes while docs name a stale pin; also `2173.5`, `15 s`, `adb connect`
  needles pin prose, not behaviour.
- No test-count floor: deleting a whole test method (e.g.
  `test_core_check_regression`) stays green in CI discovery.
- Header docstring is stale in the subject-M3 way: "On by default for the
  build 44 test… Not run on a Cube yet" (:4-5) and the setUp comment
  points at a `SprdDrmDpGone` in `test_vendor_patches.py` that the subject
  review already noted doesn't exist under that name.

## Checked and cleared

- Disassembly exact for all three caves; branch targets confined to caves
  or named exits; swap words and their originals pinned; no other swap
  touches HOOK/NOT_IN_TABLE; record identity (name, timing) verified.
- Pick bounds as tabled: 297000 in / 297002 out, rounded-refresh 59-61
  edges both sides, interlace/double-scan out, odd htotal/hsync out, odd
  vtotal in, first-qualifying wins, 120 Hz skipped, y420-off same pick.
- Mark check: USERDEF required, size exact, 297000 in / 297001 out,
  preferred cleared to 0x60, table record matched before mark, off-switch
  drops marked mode.
- Bit-0 regression: legacy words fail with core step, pass without;
  fixed words keep exactly one 1440p on both EDIDs; non-1440 modes
  untouched either way.
- Default/switch composition: caves+two words exactly, refresh on/off,
  wide-off coercion, word count 64.
- Release pins on fake module for all four env/refresh combinations,
  recovery plain either way, nolock EDID1440 SystemExit message.
- Real-EDID outcomes: Dell/H27S17 keep CVT-RB 241.5 MHz type 0x60 hz 60,
  table timing suppressed, 3440x1440 never kept, TV/no-EDID unchanged.

## Gaps

No device run; real-module test skipped here and in CI (subject M5);
link/width/Y420 stages beyond `LINK` not executed (M1); DRM merge/validate
behaviour modelled from comments, not kernel source; dedupe by prior
report text.
