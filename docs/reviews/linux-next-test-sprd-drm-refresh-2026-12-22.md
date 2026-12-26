# Adversarial review: `tests/unit/test_sprd_drm_refresh.py`

Reviewed at queue base `373eaef6` (625 lines, 9 tests). Test and subject
`scripts/sprd_drm.py` byte-identical at current linux-next tip `14b93135`
(verified by relay `git diff`, empty), so all findings stand at tip.
Review only; no fixes.

**Dedupe:** the `sprd_drm.py` subject review already filed pregone-mock doc
pins certifying stale docs (M3, this file's `test_docs`), real-module tests
skipping in CI (M5, `test_real_module`), env values silently downgrading
(M1), and `patches()` coercing unmet dependencies (M4). The
`test_sprd_drm_edid1440.py` review filed the partial EDID list builder
(its M2, sourced from this file) and `kept()` stopping at the link-check
door (its M1). Cited below only where this file's own modelling extends
them. Static review only: an execution-risk notice on the local checkout
limited this pass to plain-text reading; the suite was not run here.

## Verdict

Strong suite, and load-bearing beyond itself: it owns the connector
`Machine` model and `edid_modes` builder the EDID1440 suite executes on.
Exact record tuples, exact disassembly of the cave and every swapped word,
the LISTED gate executed on two real EDIDs plus a bounds table, a
mutation-style check that removing the highest-rate word opens 1080p50 on
a 60 Hz monitor, release/env/build-switch composition. Weaknesses are
model fidelity: the fake connector appends where DRM merges, the EDID
builder reads one block dialect, and the interpreter silently approximates
a few instruction shapes it doesn't implement.

## Medium

### M1. `Machine` appends where `drm_mode_probed_add` merges — the exact-CEA case is the fixture
`add_tail` (:161-167) always appends; `get_modes` (:265-285) then slices
`listed()[len(before):]` as "added" and asserts the count register equals
`len(before) + len(added)`. But the H27S17 fixture lists VIC 31 and VIC 64
— the exact CEA 1080p50/1080p100 timings the records duplicate. Real
`drm_mode_probed_add` merges a duplicate timing into the existing mode
(type bits ORed, no new list entry, count unchanged); the model invents a
second entry and the assertions are written against the invention
(`new = [r for r in got if r not in base]`, count = before+added). So the
suite never presents the production end state for its own headline case:
one merged 1080p50 whose type/vrefresh came from the merge, not two
entries. A gate change that added the record twice, or relied on the
merge to fix up type, reads identically here. The slice assumption also
misattributes if patched code ever prunes or reorders an EDID mode:
everything after `len(before)` is called "added" regardless of identity.

### M2. `edid_modes` reads one EDID dialect and fails loudly or silently outside it
(:59-104) Only base + first CTA block (`edid[128:256]`); extension count,
CTA tag/revision, and data-block bounds are unchecked — a second CTA or
DisplayID extension carrying VIC 31/64 would read as "gate closed" here
while DRM lists the mode and opens it. Inside the block: an unknown VIC
raises `KeyError` from the 21-entry `VICS` table (most CTA VICs absent),
a tag-7 block with `n == 0` raises `IndexError` on `body[0]`, a data
block length overrunning `end` truncates silently, and the DTD walk
`range(end, 110, 18)` trusts the offset byte (offset 0 walks the data
blocks as detailed timings). Standard timings get invented totals
(`w+160`, `h+45`) and a made-up clock, so their computed rate is the
model's, not DRM's GTF/CVT result. The header claims — range-inferred
modes are all 60 Hz, established timings all under 1920x1080 — are
asserted in prose, checked nowhere; both fixtures are EDID 1.3, so the
1.4 aspect-ratio encoding difference is unpresented. Checksum asserts
cover the two blocks read; a corrupted byte in an unread region, or a
fixture whose serial was not actually zeroed, passes. (Extends
edid1440-review M2, which is downstream of this builder.)

### M3. The interpreter approximates silently where it doesn't implement
`Machine.run` (:185-262) is exact for the words it knows, but three
shapes degrade without error: a shifted operand whose kind isn't `lsl`
is treated as `lsr` (:229-231, so `asr`/`ror` would compute wrong
values, not fail); `mov` with a shift ignores the shift (:225-226); and
flags survive the fake `CREATE`/`PROBED_ADD` calls (:205-215 clobber
x1-x18 but not NZCV), where a real call clobbers them — patched code
that compared, called, then branched on the condition would pass here
and misbehave on device. `store` accepts any address `>= CONN`
(:157-160), so a stray store to unmapped space silently creates memory
instead of faulting; `load` of a partially-initialised range falls
through to module bytes for small addresses. Signed conditions
(`b.ge` etc.) and unimplemented opcodes do fail loudly (`KeyError`/
`AssertionError`), which is the right behaviour — the three silent
approximations are the inconsistency. Register preservation is checked
only for x21-x25 and `sp` in `get_modes`; x19/x20 are inputs the code
may legitimately change, x26-x28 and vector regs unchecked.

### M4. Gate bounds present one mode shape, one at a time
`test_gate_bounds` (:380-408) walks single-mode lists whose fabricated
entries all carry flags `0x5`, type 0, vrefresh 0, and invented porches
(`hd+8`/`hd+16`, `vd+1`/`vd+2`, :272-275). Unpresented: interlaced or
double-scan 1920x1080 whose computed rate is 50/100 (flags never vary,
so whether the gate should reject them is unpinned either way); exact
.5 Hz rounding boundaries (49.5→50 opens, 50.5→51 closes, 99.5/100.5
likewise — the table has 50.35 and 48.48, neither boundary); zero
clock or zero totals (the `udiv`-by-zero path, modelled as 0 in
`Machine` and unexercised); multiple qualifying modes, 50 and 100 from
different entries in either order, duplicates of the qualifying mode;
a qualifying mode behind a long list (walk termination). The
`y420=False` half asserts only that 50/100 are absent, not that the
other records still land — a loop that ended early without Y420 would
pass those subTests. `rate()` in Python replicates the gate's rounding
by construction; the boundary rows that would pin the replication
against the assembly are the missing ones.

### M5. `test_mode_valid_keeps_them` mutates one field and stops at the recheck door
(:410-428) The bad case changes only the horizontal front porch
(2448→2008, sync shifted with it). Every other field MODE_FILTER is
supposed to match exactly — htotal, vtotal, clock, flags, sync widths,
vertical porches — is never varied, so a filter that stopped checking
any one of them stays green. Entry state is assumed (`x19` mode, `x20`
connector, `x10` clock preset by the test, :421): if the real
MODE_FILTER entry contract changed, this still passes. The good path
ends at `0x1f2c0` and the next two words are only disassembled
(`cmp w10, #0x49, lsl #12` / `b.ls` link check), never executed — the
1080p100 clock passing the 299008 kHz cap and reaching the link/width
checks is asserted by reading, the same door-stop as edid1440-review M1
in miniature. Type preset `0x48`→`0x60` and vrefresh rewrite are
pinned, which is the valuable part.

## Medium-low / low

- `fake_module` (:107-114) builds the stock image from the subject's own
  old-word table, so a wrong old word (vs the real `.ko`) passes every
  fake test; only `test_real_module` would catch it, and it skips in CI
  (subject M5). Overlapping patch sites would silently overwrite in
  list order here (subject review cleared overlaps across all flag
  combinations; this builder wouldn't notice a future one).
- `test_off_by_default` collapses patch sites into `dict` by address
  (:321-322): a duplicate site address in either table is invisible,
  and `changed` assumes every off-site exists in the on-table with equal
  length (a removed site is a loud `KeyError`, a duplicated one silent).
- `test_release_and_build_switch` is substring/index-order checks over
  `build.sh` plus self-generated fake pins (same shape as
  edid1440-review's note): env/kwarg precedence conflicts
  (`refresh=True` with `THIMSY_DP_REFRESH=0`, and vice versa) and
  invalid env values (subject M1) unpresented.
- `setUp` pops only `THIMSY_DP_EDID1440` from the environment (:300);
  ambient `THIMSY_DP_REFRESH`/`THIMSY_DP_ALL_MODES` in a developer shell
  can reach `patch_release` paths the test thinks it controls (the
  unset-case rebuilds `os.environ` minus REFRESH only, :484).
- `test_real_module`'s ELF walk (:494-546) takes the first `SHT_SYMTAB`,
  assumes `sh_link` names the string table, only reads `SHT_RELA`
  (not `SHT_REL`), lets duplicate symbol names overwrite in `funcs`,
  and skips the branch/adr scan inside `dpu_flip`/`dpu_init` entirely —
  a stray branch within those functions into a cave (executing records
  as code) is exactly what the scan claims to exclude and doesn't.
  `branch_target` coverage of `cbz`/`tbz`/`b.cond` into the caves is
  whatever `test_vendor_patches` implements; not verified here.
- `test_docs` regex `Phase 2.*REFRESH_SHA256` with `re.S` (:557)
  matches across the whole plan; substring presence only (subject M3
  covers the stale-pin half).
- No test-count floor: deleting any one of the 9 test methods stays
  green in CI discovery.
- `test_records` keys uniqueness on `(m[0], m[5])` (name, vrefresh)
  (:362-364): two records of one size and rate under different names
  would pass the check whose comment says "no two records of one size
  with one vrefresh" — the exact-tuple assert above it currently makes
  this moot for REFRESH's own pair, not for the table as a whole.

## Checked and cleared

- Records exact: CEA timings, 297 MHz divisibility, exact (not just
  rounded) 50/100 Hz, field-width limits, gate words `0x80003232`/
  `0x80006464`, 16-byte alignment, record end = Y420's step target.
- Cave and swapped words disassemble exactly; swapped set equals
  `REFRESH_WORDS` set, originals pinned too.
- Real-EDID outcomes: H27S17 opens both, Hisense and no-EDID open
  neither, other records identical to default module, ordering
  (after 4K30, before 4K60) pinned; EDID1440 on/off interaction with
  the 2560x1440 record pinned both ways.
- Bounds as tabled: VIC 31/64 open, 60/120 closed, 50.9/48.5/100.8
  closed, 50.35/99.9 open, 2560x1440@50 and 4K25 closed, both y420
  states; removing the highest-rate word demonstrably opens 1080p50
  on a 60 Hz list.
- Off-by-default composition: refresh needs all_modes+Y420+wide,
  exactly two new sites and seven changed words, `REFRESH_PATCHES`
  identity.
- Release composition on fake module: env 1/0/unset/empty × REFRESH
  default both ways, recovery plain, pin-mismatch `SystemExit`
  message; build.sh switch text, ordering vs `sudo -v`, `_REFRESH`
  naming reaching `ro.thimsy.release`, `build_144.sh` forwarding.

## Gaps

Static review only (execution-risk notice on the checkout; suite not
run, no mutation probes). No device run; REFRESH module itself has not
run on a Cube (file header). DRM merge/validate behaviour from kernel
semantics as documented in prior reviews, not re-derived. Dedupe by
prior report text.
