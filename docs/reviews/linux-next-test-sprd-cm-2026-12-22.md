# Adversarial review: `tests/unit/test_sprd_cm.py`

Reviewed at queue base `373eaef6` (897 lines, 25 tests). Byte-identical at
current linux-next `b7f38abd` and on PR #164 (`af0ddc04`, doesn't touch it),
so findings stand at tip and survive #164. Review only; no fixes.

Subject: `scripts/sprd_cm.py` (273 lines) — PDHUB/PD10W binary patch of the
vendor `sprd-charger-manager.ko`, plus `patch_vendor_dlkm.py`'s charger step
and the `build.sh`/`build_144.sh` `CHARGE_FIX` switch.

**Dedupe:** the test-vendor-patches review's H1 (real-module tests skip in
CI) and H2 (no shipped-composition class) are cited, not re-raised as new;
MH1 below quantifies this file's extension of H1 with mutations. The
sprd_drm review covers `scripts/sprd_drm.py`, not this file. D11/D12
(contract-safety limits) are acknowledged in `sprd_cm.py`'s docstring and
not re-raised.

**Run evidence:** base extract (test + `util`/`a64` + subjects), quick mode:
25 ran, **7 passed, 18 skipped** — the CI shape, since the evidence modules
live under gitignored `out/dp-evidence/…` and a clean checkout has none.
Ten subject mutations run in that shape (MH1); two build-script text
mutations (M4). No evidence `.ko` on this machine, so the 18 skipped tests
were read, not run; no device run.

## Verdict

Where the evidence modules exist this is an unusually strong suite: exact
output hashes and changed-word sets, a register-level cave simulator run
over the full type/hub/contract matrix with saved-register and no-store
assertions, flow closure over every patched word, relocation censuses, and
a state-machine attribution for `explicit_contract`. The false confidence
is structural: in CI almost none of it runs, the completeness scans rest
on a partial disassembler's silence, and the parts that do run in CI are
substring and identity checks with deletable wiring behind them.

## Medium-high

### MH1. 18 of 25 tests skip in CI; the release wiring is deletable green there

`module()` (`:222-227`) and the `TCPM`/`MODULE_LOAD`/`TEST41_DLKM` guards
skip every test that touches a real module; `out/` is gitignored, so CI
(`tests/run.sh quick` on a clean checkout) runs only `test_words`,
`test_cave_result`, `test_wrong_module`, `test_changes`, `test_main`, and
the two `BuildSwitch` tests. Mutation-verified in that shape — each of
these stayed **green (25 ran, 18 skipped)**:

- flipping `TESTED_SHA256`, `TCPM_SHA256`, or `MODULE_SHA256` in
  `sprd_cm.py`;
- `patch_tested` calling `patch_module(ko, pd10w=False)` — the release
  patch silently dropping PD10W;
- `check_tcpm` returning `b""` instead of the module;
- inverting the CLI's `--pd10w` parse (`sprd_cm.py` `__main__` has no test
  at all);
- deleting `_apply`'s original-word check.

Even the cheap cross-checks sit behind skip points: `test_tested` calls
`self.module()` (`:756`) before asserting
`sprd_cm.TESTED_SHA256 == PD10W_SHA256` (`:757`), and the
`TCPM_SHA256` equality (`:601`) is after the `TCPM` skip (`:598`), so CI
does not even pin the subject's constants against the test's copies.
Production is fail-closed (the subject's own hash pins make a wrong module
exit the build), so the cost is a late build failure and a green CI that
says almost nothing about the charger patch — not a silently wrong module.
One partial exception, also mutation-verified: `test_pd10w_words`' decode
assertion runs before its `module()` skip, so changing the 3000 mA word
fails (reported as 1 failure, 17 skipped). No skip/count floor anywhere
catches the ratio getting worse.

### MH2. "Written only by / every access" scans rest on `a64.py`'s silence

The completeness claims are exact-list assertions over disassembly text:
`is_pd_hub` writers/readers (`test_is_pd_hub:353-365`, `t.endswith(", #912]")`),
the tcpm field stores (`:627-634`, `startswith("str")` + offset suffix),
every `explicit_contract` access (`:665`, `endswith(", #897]")`), and "the
only loads" in the hub gate (`:403`, `startswith("ldr")`). `tests/a64.py`
decodes only unsigned-offset and post-index load/store (plus signed-offset
`ldp`/`stp`); pre-index (`[x, #912]!`), register-offset, unscaled
(`ldur`/`stur`), SIMD, and `stp` stores decode as `? …` or non-matching
text and are silently absent from the lists. Unlike `test_relocations`'
branch scan and `jumps()`, none of these scans accounts for `?` words, so
a writer in an undecoded form in the pinned module — exactly what these
tests exist to exclude — would not appear. The SHA pin means the module
cannot change under the test; the gap is that the proof is only as complete
as the decoder, and nothing asserts that completeness. Base-register
identity is likewise by eye: the `+912` list mixes `desc+912` with
`cm+912` and the test sorts them in comments, not by dataflow.

### MH3. Cave-entry exclusion covers relocations and direct branches, not indirect entry

`test_relocations:277-351` proves no relocation points into
`sprd_fchg_change` except the CFI slot, and no decoded direct
`b`/`bl`/`cbz`/`tbz`/`adr` outside it targets it. It does not enumerate
indirect entry: `blr`/`br` register targets anywhere in `.text`, or
non-relocation pointers (absolute or relative jump-table words in
`.rodata`/`.data`) naming the cave. The CFI slot itself is an indirect
entry whose formation is analysed, but a second computed entry would pass
every assertion here. `test_pd10w_flow`'s epilogue-entry scan (`:491-494`)
has the same shape: text-suffix match over decoded branches only.
`elf()` (`:197-219`) compounds it: first `SHT_SYMTAB` wins, `funcs` is
keyed by name with no symbol-type check (a same-named object symbol
overwrites the function bounds), extended section numbering
(`PN_XNUM`/`SHN_XINDEX`) is unhandled, and `cstr` has no bounds check —
all moot for the pinned module, all silent if the fixture ever changes.

## Medium

- **M1. Simulator model narrower than its claims.** `run_pd10w:74-194`
  models the two calls as direct functions (the subject notes the `bl`
  word may lead to a PLT entry), clobbers x1–x17 but not x18 (the shadow
  call stack register the hook site itself uses), and the port dict omits
  `pps_active` (+1401) / PPS current (+1384) even though
  `test_pd10w_tcpm_port` documents `CURRENT_MAX` diverting to +1384 when
  PPS is active (`:618-621`) — so the PD_PPS (usb_type 8) contract cases
  in `test_pd10w_cave` are presented indistinguishable from inactive PPS,
  while the cave reads +1148 unconditionally. Kinds are 0–8 and hub 0/1
  only; a nonzero-non-1 `is_pd_hub` and out-of-range types are never
  presented (the encoding handles them; the test doesn't show it).
- **M2. Hub-gate and state windows assert less than their docstrings.**
  `test_tcpm_hub_gate` windows 0xc4d0–0xc548 and never traces where `w25`
  (the VDO) was loaded, so "nothing on that path reads the PD contract"
  is wider than the window; `ldp` loads are invisible to its `ldr` filter.
  `check_explicit_contract`'s branch-free windows (SNK_STARTUP
  0x5f6c–0x5fbc, 0x9ce8–0x9d14) exclude branches but not `bl` calls —
  only one call in the first window is asserted — and only 13 of the
  state machine's ~85 states are pinned by name/address.
- **M3. dlkm wiring: two of four combinations, flag parsing untested.**
  `test_changes` covers `(load_leds, charger)` = (False, True) and
  (True, False) only; `test_main` never presents an unknown flag, a
  duplicated flag, or flags after the positional args (the subject's
  list-membership parsing treats all three differently), and stdout is
  asserted only for the charger path. `MODULES` is built from
  `dlkm.LAST`, so the reorder fixture is partly a self-oracle.
- **M4. Build switch is substring-pinned, not executed.** Mutation-verified:
  deleting `build_144.sh`'s `env_args+=(-e "$v")` append (the line that
  actually passes `CHARGE_FIX` through; the regex at `:897` only checks
  list membership) and adding a second `patch_vendor_dlkm.py` invocation
  to `build.sh` without `"${charger[@]}"` both stay green. Reachability of
  the `CHARGE_FIX` validation case and the `SYSTEM_IMG` empty-vs-unset
  behaviour are pinned as text, not behaviour.
- **M5. Load-order and rebuild tests skip or substitute away their subject.**
  `test_load_order:841-851` `skipTest`s inside the loop, so a missing
  `modules.load` means `modules.load.charger` is never checked even when
  present; `mods.index` takes the first occurrence, so a duplicated
  charger entry earlier than its dependencies passes. `test_rebuild`
  replaces `MODULE`/`MODULE_LIST` with identity (`keep`, `:861`), so the
  shipped composition is never rebuilt end-to-end here (vendor-patches
  H2, cited), and its manifest compares content/mode/link-target only —
  no ownership or xattrs, extracted `--no-preserve`.
- **M6. Refusal surface is thin.** `test_wrong_module` is zeros only (the
  SHA gate); `_apply`'s bounds/overlap/length checks, `patch_module` on
  PD10W output, `check_tcpm` on same-length corruption, and the CLI's
  usage/output paths are unpresented. Most are unreachable behind the SHA
  gate today, which is precisely why a refactor that moves the gate would
  not be caught.

## Cleared

- With the evidence present: exact patched/PD10W hashes, changed-word
  sets, and length preservation; PD10W-on-stock refusal; cave result
  matrix (type × hub × contract, incl. stale-contract and renegotiation
  min-current cases) with one-at-a-time gate edges; saved-register,
  no-store, and call-count assertions in the simulator; flow closure
  (every branch/fall-through lands on patched, relocated, `CALLW`, or
  return words; no `ret`); no relocation on any patched word; tcpm store
  census and psy property table; `explicit_contract` store values and
  state attribution; dlkm `changes` identity assertions; word-table
  mutations caught even in CI shape (MH1).

## Refactors, in leverage order

1. Make CI see the suite: commit or fetch the evidence modules for CI, or
   fail-not-skip when `out/dp-evidence` is absent under CI, plus a
   skip-count floor. Cheap interim: move the constant-equality and
   `patch_tested`/`check_tcpm` wiring assertions before the skip points
   (mock `patch_module`/`check_tcpm` where no module exists).
2. Give the completeness scans a `?`-word census (fail if any word in the
   scanned range is undecoded), or scan load/store encodings directly
   instead of disassembly text.
3. Enumerate indirect entry to the cave (`blr`/`br` sites, non-relocation
   pointer words) or narrow the docstring claim to what is proven.
4. Execute the `CHARGE_FIX` switch logic (extracted function or shell
   harness) instead of substrings; pin `build_144.sh`'s pass-through line.
5. `subTest` per load-order path; dlkm flag/combination matrix; a CLI
   test for `sprd_cm.py` itself.

## Gaps

The 18 evidence-dependent tests were read, not run (no `out/` modules on
this machine); mutations were CI-shape only, so deletability with evidence
present is assessed statically. No device run; charger behaviour on
hardware is taken from the subject's docstring. Dedupe against prior
reviews is by report text.
