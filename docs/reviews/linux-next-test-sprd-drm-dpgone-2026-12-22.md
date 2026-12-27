# Adversarial review: `tests/unit/test_sprd_drm_dpgone.py`

Reviewed at queue base `373eaef6` (422 lines). Byte-identical at current
linux-next tip `6ec58779c` and on the review branch; `scripts/sprd_drm.py`
also unchanged base→tip. Review only; no fixes.

Subject: fix G in `scripts/sprd_drm.py` (`DP_GONE`, build 53) — G1
`DP_GONE_UNPLUG` reports an unplug while DisplayPort is off from fix F's cave,
G2 `DP_AUDIO_PATCHES` guards the three DP codec ops
(hw_params/shutdown/digital_mute) on the encoder/pd_event power flags.
Callers: none in production — discovered by `tests/run.sh quick` unittest
discovery; imports `tests.a64`, `tests.util`, and
`tests.unit.test_vendor_patches` (`sprd_drm`, `word`, `words`,
`branch_target`). `test_dockwake53.py` cites it as the kernel-side evidence.

**Dedupe:** subject review (`scripts/sprd_drm.py`) MH1 (rollback switches
broken; this file's `test_release_pins:409-411` codifies the stop), M4
(`dp_gone=True, irq_lock=False` silently omits G1 — `test_table` here expects
exactly that), M5 + vendor-patches H1 (real-module tests skip in CI), vendor
M6 (hand-rolled ELF parsers, direct-only cave scans), M8 (decoder reserved
encodings), subject medium-low (G1 calls `extcon_set_state_sync` with
unchecked `dptx->extcon`; audio check-then-use race acknowledged at
`sprd_drm.py:604-606`). Cited below only where this file extends them.

**Run evidence (VM, extracts of the import closure + real
README/build.sh/dp_dock_findings.md):** 7 tests, 5 pass, 2 skip
(`test_real_module`, `test_release_pins` — no
`out/.dock/work/dpmodes-kernel/sprd-drm.orig.ko`, as in CI). Mutations:
typo in a `DP_AUDIO_PATCHES` original word (`0x38bdc` old
`0x52822c28`→`0x52822c29`) passes the executed suite (fake plants the old
words; only the skipping real-module test would catch it — H1/M5 instance);
shrinking `CAVES` to `[(0x24ae0, 0x24b28)]` passes the executed suite;
setting bit 23 of the hw_params `add` word is rejected by `a64.disassemble`
and fails 2 tests. No device run, no real `.ko`.

## Verdict

The executed half is strong: exact disassembly for all 45 new words, a model
that really executes G1 from fix F's cave (helper, fake `bl` targets, caller-
saved clobbering) and G2 over the full enc×pd×trained truth table, and a
composition/overlap check over 16 variant combinations. The weaknesses are
concentrated in the half that never runs in CI: the cave-entry evidence
(`test_real_module`) cannot see several reference forms its docstring claims
to exclude, its scan ranges are hand-maintained duplicates nothing
cross-checks, and both it and `test_table` claim "every variant" for an
enumeration that misses a release-reachable combination. Entry/exit register
liveness at the hooks is asserted by comment, not derived.

## Medium

### M1. Cave-entry scan cannot see `bl`, `adr`/`adrp`, or intra-`dpu_init` entry; relocation check ignores `r_type`
`test_real_module:336-388` claims "nothing refers into them; no relocation,
alternative or static key lands on a new word" and "no word outside
`dpu_init.1724` branches into the caves". The branch scan (`:382-388`) uses
`branch_target` from `test_vendor_patches.py:81-91`, whose B/BL mask
`w & 0xfc000000 == 0x14000000` matches only `b` — a `bl` into a cave returns
`None` (verified: `bl` word `0x94008eb8` at `0x1000` targeting `0x24ae0`
gives `None`; the `b` form gives `0x24ae0`). A same-section `bl` carries no
relocation, so the `refs` scan cannot see it either. `adr`/`adrp`+`add` and
literal-load entry are likewise unscanned (extends vendor M6, which noted
direct-only scans in the vendor file; here even `bl` is missing), and words
inside `dpu_init.1724` itself are exempt (`:384`), so a stock branch or
fall-through from the dead function's head/gap words (`0x24b70-0x24b78`,
between the shutdown and mute caves) into a cave interior passes. The
relocation half (`elf:311-334`) never reads `r_type` (`info & 0xffffffff`)
and treats every reference as absolute `value + addend`; relative
relocations (the form alternative-instruction and jump-table entries use)
encode target-minus-entry, so such a reference into a cave would not land in
the `CAVES` range check at `:374-376` — the "alternative or static key"
claim is not what the code checks. The stock module is hash-pinned, so this
is evidence quality, not a known live entry: if the authors' objdump reading
missed a `bl` into `0x24ae0-0x24b94`, overwriting the cave breaks that call
path and this test stays green.

### M2. `CAVES` is a hand-maintained duplicate nothing cross-checks
`CAVES` (`:83`) restates the cave ranges that `DP_GONE_UNPLUG` +
`DP_AUDIO_PATCHES` already define, but unlike `SITES` (derived from
`DISASSEMBLY`, cross-checked against the tables in `test_disassembly`) it is
never compared with the patch tables in any executed test — shrinking it to
the G1 cave alone passes the executed suite (mutation above; its only user,
`test_real_module`, skips without the `.ko`). If a cave patch moves or grows
and `DISASSEMBLY` is updated but `CAVES` is not, the relocation/branch scans
silently cover the wrong range. `func_at` (`:343-344`) likewise checks only
each cave's start address, not that the cave end stays inside
`dpu_init.1724`, and picks `[0]` among possibly aliased function symbols.
Deriving contiguous ranges from the sorted non-hook sites would close the
drift; as written the scan's coverage rests on two constants staying in sync
by hand.

### M3. "Every variant" enumerations miss a release-reachable combination
`test_table:191-221` enumerates 8 variant tuples × `irq_lock` on/off = 16
combinations of `patches()`' 11 booleans, and `test_real_module:377-388`
diffs 5 keyword sets × `all_modes`. Neither includes
`refresh=True, edid1440=False` — the `REFRESH_TABLE1440_SHA256` module
`build.sh` can actually write — in the composition/overlap or
exact-diff checks; that combination is only hashed against its pin in
`test_release_pins` (real `.ko` only, skips in CI). `test_real_module` also
omits `irq_lock=False` (where the diff is not `SITES | {HOOK_WORD}`) and
`y420_guard=True`, despite "in every variant" in both docstrings. The tables
are additive, so pairwise overlap is mostly covered and the practical risk
is low; the claim is the problem, and a future swap targeting `0x32a10`
index 4 from the refresh/edid1440 side (swaps apply sequentially in
`patches()`) is exactly the interaction the missing combination would catch
in CI via `fake()`.

## Medium-low / low

- **Hook entry/exit liveness is comment, not evidence.** The model starts
  mid-function with invented register state (`test_unplug_while_off:243-280`
  from `0x32a10` with only x20 set; `test_audio_refuses_without_clock:282-309`
  from the three hooks) and ends at the go/return addresses without executing
  the vendor prologue, epilogue (`ldp x29, x30` at `0x38c88`), `ret`
  (`0x38b98`) or `mov w0, wzr` (`0x38cec`). That x9/x10 (hw_params, G1) and
  w10/w11 (shutdown/digital_mute) are dead at the hooks — the load-bearing
  assumption for the caves' register choice — is asserted only by the
  `test_disassembly` dest allowlist and docstrings; the real-module test
  spot-pins a handful of surrounding vendor words (`:354-372`) but never
  scans the three functions for a live use of a clobbered register across
  the hook. Stock hash makes this a one-time manual verification; the test
  does not re-derive it. Relatedly, nothing inventories `sprd_dp_audio_*`
  symbols (the `funcs` dict in `test_real_module` could): a fourth codec op
  touching the controller while "trained" would leave G2 incomplete and
  every test green.
- **Unmodelled G1 inputs.** The model always presents `extcon=0x60000` and
  `pd=1` (`:258-259`): no NULL-extcon case (the subject review's unchecked-
  extcon item — this file neither pins nor refutes reachability), no
  already-off `pd=0` double-off case, and encoder flag only 0/1 (any nonzero
  is `cbnz`-equivalent; disassembly pins that, so this last is cosmetic).
- **`test_docs:414-422` is substring-only and narrower than its docstring.**
  Pin checks are 8-hex-char substrings anywhere in README/build.sh (a
  historical mention satisfies them); the REFRESH pins are not checked in
  docs at all, and only `dp_dock_findings.md` must name fix G. Same shape as
  the edid1440 review's `test_docs` item.
- **`test_release_pins:390-412` refusal check is loose.** `assertRaises(
  SystemExit)` for `DP_GONE`/`IRQ_LOCK` off does not check the message, so
  an exit for an unrelated reason satisfies it; only the default
  refresh/edid1440 combination is refused-tested, and env-selected pin
  paths (`THIMSY_DP_REFRESH=1`, `THIMSY_DP_EDID1440=0` through
  `patch_release`) are not exercised here (covered in sibling files).
- **`elf()` assumptions.** Extended section numbering (`shnum==0`), SHT_REL
  sections, and duplicate relocations per offset (dict overwrite at `:326`)
  are unhandled; `TEXT_OFFSET` is never checked against `.text`'s
  `sh_offset` (H1's mutation class). All inert against the hash-pinned
  stock module; they matter only as evidence the parser would notice a
  different module — it would not, `stock()`'s hash check does that.
- **Model memory is value-per-address, not bytes** (`run:97-160`): a
  width/overlap error (e.g. word store over the link-state byte clearing
  neighbours) would not alias in the model. Backstopped by exact
  disassembly pinning every store's width and offset, so no live hole;
  noted because the model alone would not catch it. The call model preserves
  NZCV and x18+; no flag-setting op is in the pinned set, so that too is
  inert here.

## Checked and cleared

- Disassembly exact for all 45 new words (G1 19, hw_params 11, shutdown 6,
  digital_mute 6, hooks 3); dest-register allowlist with x19/w0 confined to
  the hw_params exit; `bl` only in G1; hook word and `DP_GONE_WORDS` tuple
  pinned exactly, including the pre-G `b 0x8b1c` it replaces.
- G1 model: enc on/off × drm present/NULL, all_modes on/off; flag clear,
  unlock argument, link-state/trained/link-check clearing, extcon (40, 0)
  before the DRM hotplug event, state cleared before extcon is told, NULL
  drm skips the event, encoder-on adds nothing. Caller-saved clobbering in
  the call model means a missing x9 reload after the extcon call would fail.
- G2 model: full enc×pd×trained truth table; hw_params reaches
  `dptx_audio_core_config` only clocked+trained, else `-ENODEV` with x19
  restored and no stores; shutdown/digital_mute preserve w9 (`0x1161`) and
  w1, set x8 to the dptx, and return unclocked. The crash case (both flags
  clear, trained set) is in the table.
- Composition: `DP_GONE` default on (other defaults pinned in sibling
  files); G2 always, G1+hook only with fix F, across the 16 enumerated
  combinations with no overlapping sites; `dp_gone=False` and the
  `DP_GONE=False` global both reproduce the pre-53 tables; without fix F
  the G1 cave is not written (composition check is stronger than the
  first-word check at `:279-280`).
- `setUp` clears `THIMSY_DP_REFRESH`/`THIMSY_DP_EDID1440`; every
  `patch_module`/`patch_release` call passes `all_modes` explicitly, so
  ambient `THIMSY_DP_ALL_MODES` cannot leak in. Mocked globals are
  context-managed and restored.
- Release pins (real `.ko` only): all four with-G pins and all four pregone
  pins recomputed from the stock module, pregone release pins tied to the
  vendor file's historical constants.

## Gaps

No device run ("Not run on a Cube yet", header); real-module and pin tests
skipped here and in CI for lack of the stock `.ko`, so M1/M2's scan behaviour
against the actual module, ELF section/relocation forms present in it, and
whether `dpu_init.1724` has any `bl`/relative reference into the caves are
unverified by execution. Dedupe by prior report text.
