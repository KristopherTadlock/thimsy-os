# Adversarial review: `tests/unit/test_vendor_patches.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,460 lines). The file is byte-identical at current
linux-next `8fabee35` and on PR #164 (`af0ddc04`), so every finding applies unchanged
to both. Deduped against PR #160: generic silent-skip/substring-pin classes already
recorded there are cited as instances, not re-raised.

## Architecture verdict

This is two things at once: a 53-test suite (44 sprd_drm, 2 vendor_dlkm, 7 vendor_boot)
and the shared fixture library (`fake_module`, `words`, `branch_target`, hash pins)
that `test_sprd_drm_edid1440.py`, `test_sprd_drm_refresh.py` and
`test_sprd_drm_dpgone.py` import — so helper defects propagate to ~30 more tests.
It runs in the CI quick gate by unittest discovery (`tests/run.sh:257`, no `@slow`
in the file). The sprd_drm half is unusually strong where it executes: exact
disassembly dicts per table, branch-target inventories, two hand-written AArch64
simulators (`run_ien`, the mode-table `Machine`), stock-reconstruction hash proofs.
The structural weakness is that the executed half is table-internal: the fake module
is built from the tables' own `old` words (`:58-65`) with `MODULE_SHA256` mocked to
the fake's hash (`:71`), while every test that ties the tables to the real stock
binary depends on gitignored `out/` artifacts CI never provisions. Coverage of the
vendor-patch system is fragmented across seven test files with mutual pin-offs, and
no class in this file exercises the currently shipped feature composition.

## High

### H1. 12 of 53 tests always skip in CI/fresh clone; 2 more silently assert nothing
Every real/evidence-module test skips when its `out/…` path is absent:
`SprdDrm` `test_real_module:1193`, `test_stock_from_test41:1211`,
`test_stock_from_test42:1256`, `test_mod_p:1310`,
`test_irq_mask_in_the_real_module:1336`, `test_relocations:1673`;
`SprdDrmUhdY420` `test_real_module:1835`, `test_mod_y1_and_fix_e:1849`,
`test_guard:1911`, `test_no_relocations:1925` (via `stock():1807-1810`);
`SprdDrmIrqLock` `test_shipped_module:2185`, `test_real_module:2219`
(via `stock():1993-1996`). All paths are under gitignored `/out/`; CI
(`host-tests.yml`) does a bare checkout, composes only the Nano base, and runs
`tests/run.sh quick` with no `.ko` provisioning — so these always skip there.
Worse, `:1864-1866` and `:2235-2237` guard the MOD-Y1-E evidence comparison with
`if os.path.isfile(built):` — not even a skip, a counted pass with zero assertions.
This is the concrete instance of PR #160's silent-skip class, with a sharper edge:
these are the *only* tests pinning `MODULE_SHA256`, `TEXT_OFFSET`, the tables'
`old` words against the real stock module, relocation/cave safety, and the pinned
output hashes (`:417-441,1762-1772,1966-1969`). Mutations that pass the entire
executed suite: a typo'd `MODULE_SHA256` (shipped patcher then rejects the real
module), `TEXT_OFFSET` off by 4 (fake build and verify shift together, `:62-65,78`),
any wrong `old` word (the fake is planted from it). CI green therefore says
nothing about stock-word or relocation drift. `test_release_pins:2148` partially
compensates on the fake and says so in its docstring.

### H2. No class tests the shipped default composition; the fake harness cannot express it
Each sprd class pins newer switches off to preserve historical hashes:
`SprdDrm.setUp:453-454` (`UHD/Y420/IRQ_LOCK/EDID1440/DP_GONE=False`),
`SprdDrmUhdY420:1796`, `SprdDrmIrqLock:1982-1985` (also pregone release pins),
mode-table execution at `wide_mp=False` (`:1621`). Production defaults are all on.
Interactions of the shipped composition (IRQ_LOCK × Y420 guard caves, EDID1440 ×
mode table, DP_GONE × IRQ-lock unlock pairing) are covered only by the shipped
hash — which H1 skips in CI. Sibling files cover each layer with the others pinned
off, so the matrix as a whole never validates the shipped module in CI.
Compounding it, `all_sites():46-50` claims "every patch" but omits the pinned-off
groups, and `patched():68-74` has no `irq_mask`/`uhd`/`y420`/`edid1440`/`dp_gone`
parameters — the fake harness cannot exercise the shipped variant at all, and each
new switch silently widens that gap.

### H3. IRQ-lock model cannot catch callee clobber or lock/unlock mispairing
`run_model` treats `mutex_lock`/`mutex_unlock` as register/memory-preserving
no-ops (`:2057-2116`), and `test_disassembly`'s written-register set (`:2038-2046`)
covers only cave words, excluding the inserted calls' caller-saved clobber
(x0–x18, flags, x30 via the helper `bl`). Nothing asserts liveness of caller-saved
registers at `0x8a94`/`0x8adc` or that pd_event's prologue saved x30.
`test_lock_order:2118-2146` starts separately at the lock and at the unlock; it
never runs whole pd_event, so a path reaching unlock without lock, an early return
between them, re-entry via `glb->disable`, or double-lock all pass. Mutex state
itself is not modeled — unlock-of-unlocked passes. This is the fix for a dock-pull
kernel panic; its pairing proof is the weakest model in the file.

### H4. vendor_boot resign test masks the real image format
Shims make the image its own uncompressed ramdisk, `lz4` an identity copy, and
`mkbootimg` a plain `cp` of the fragment (`:2408-2431`). The mkbootimg invocation
is logged (`:2426`) but never asserted — wrong header version/page size/cmdline/
fragment type, dropped extra fragments, or wrong compression all pass. The footer
check asserts `--prop` count only (`:2460`); prop values/order and `--key` are
unchecked, and `pairs = dict(zip(args[2::2], args[3::2]))` (`:2451`) silently
absorbs duplicate/extra flag pairs. `patch_release` is mocked to `lower()`
(`:2437-2441`), so boot-path integration with the real patcher rests on the
substring checks at `:2158-2161` (M5). `all_modes=False` despite
`THIMSY_DP_ALL_MODES=1` *is* genuinely pinned (`:2432-2444`).

## Medium

### M1. `PATCHES`/`HPD_PATCHES` new words have no absolute semantic pin in the executed suite
`DISASSEMBLY` covers guard/mask/mode-change/get-modes/filter/wide/wide-MP tables
exactly, but not `PATCHES` or `HPD_PATCHES` — the core `mode_valid` logic.
`test_applies_every_patch:834-844` uses `sprd_drm.patches()` as its own oracle for
both expected words and the allowed changed set, so a changed/dropped/added entry
passes (the length formula at `:462` uses `len(sprd_drm.PATCHES)`; the fake
shrinks with it). `test_branch_targets:616-637` filters to seven addresses; the
three single-word `b.ne stub` entries (`0x8d04`/`0x8d18`/`0x8d88`) get no branch
check, and `branch_target:81-91` is target-only — condition code, register, tested
bit and cbz/cbnz polarity are invisible, so flipping a condition at
`0x8ce4`/`0x8e20`/`0x8e2c` passes. Every other table has a non-skippable semantic
pin; these two rely on spot checks (`:875-908`) plus the H1-skipped SHA pins,
which give no semantic review when regenerated.

### M2. No entry-point inventory for guard/mask/mode-change caves
The file inventories stock branches into the mode-table pieces (`:1715-1750`) and
IRQ_LOCK caves (`:2293-2310`), but not into the IRQ-guard (`0x32850…`, `0x328f4…`),
IRQ-mask (`0x328c0…`, `0x329f0…`) or mode-change (`0x61a4`, `0x61d8`) caves. A stock
branch into a cave interior — skipping flag/IEN setup — or a future cave
relocation passes everything executed. Concrete open question: `test_flip_words`
asserts "the printk at `0xb0c8` is never reached" (`:572`) from FLIP removing its
`b.ne` alone; the stock `b 0xaef8` return from that printk is pinned (`:799,1304`)
but no test proves `0xb0c8` has no other predecessor — if it does, it now lands on
FLIP's `strb w9, [x8, #152]` with `w9`/`x8` unset: a wild kernel store.

### M3. Simulator fidelity gaps (`Machine`, `run_ien`)
`Machine.get` defaults unseeded registers to 0 (`:1491-1495`), unlike `run_ien`'s
KeyError — reading an uninitialized register silently yields 0. Only x21–x25/sp
are seeded and asserted saved (`:1618,1641`); x26–x29 never, x30 seeded but not
asserted after GET_MODES, and the mode_valid loop (`:1651+`) seeds/asserts neither
x30 nor sp. The call model (`:1515-1526`) clobbers x1–x17 but preserves x0 across
`drm_mode_probed_add` and NZCV across both calls; AAPCS guarantees neither, so
authored code relying on flags/x0 surviving a call passes here, fails on device.
`Machine.store:1458-1461` has no bounds beyond table/bl sites — writes below sp
(no ARM64 red zone), past the 0xc8 mode struct, or into arbitrary connector
offsets are accepted. In the mode_valid loop, `match` is derived from
`m.timing(a)` *after* the run (`:1660`), so corrupting a later mode's timing
redefines the expectation; `+180/+52` are reset per mode (`:1656-1657`), hiding
cross-mode corruption; entry bypasses the cap logic before `0x8ce8`. `create_fails`
is all-fail from the first allocation (`:1667-1671`) — no fail-after-N partial
list/count case. `run_ien` likewise never asserts x19/x21/x30 preservation.

### M4. UHD/Y420 records and guard are tautological/spot-checked
`test_records:1877-1886` compares each record to `sprd_drm._record(*mode)` — the
same generator — independently pinning only UHD clock/h-timing and Y420 clock;
name, v-timing, flags, vrefresh, type could all be wrong. `test_guard:1911-1923`
checks four disassemblies and HDR-block invariance; the guard is never executed
with ctx+429 both ways and the guarded-vs-plain diff set is not asserted exactly
(hash covers it only when stock is present, H1). `test_code_words:1888-1908`
requires non-branch new words merely to decode. `test_switches_need_their_base:
1829-1833` codifies silent feature downgrade (UHD/Y420 requested without base =
plain table, no error) and never tests `y420_guard` without `y420`.

### M5. Release-pin wiring is substring + self-derived pins
`:2158-2161` assert source substrings in `patch_vendor_dlkm.py`/
`patch_vendor_boot.py` — a comment or dead code satisfies them; dlkm `main()` is
never executed in this file (sibling `test_sprd_cm.py` covers `changes()`/`main()`
with fakes; real `erofs_image.rebuild` is still fake-only there). Fake-module pins
are computed from `patch_module`'s own output (`:2170-2174`), so content
correctness is tautological; only mismatch-refusal is really tested. Env parsing
is only ever `"0"`/`"1"` (`:2175,2196,2200,2215`) — invalid values for
`THIMSY_DP_ALL_MODES`/`THIMSY_DP_EDID1440` are untested here (the `"true"`/`""`
cases at `:1089` cover `patch_module`, not `patch_release`).

### M6. Hand-rolled ELF parsers collapse duplicates; cave scans are direct-only
`in_text` dict comprehensions (`:1705,2265`) keep only the last relocation per
offset, so a second relocation on a patched/cave word is invisible (UHD's
set-based version at `:1933-1942` is the correct pattern). Cave-entry scans
(`:1739-1749,2293-2310`) follow only `branch_target`/`adr`/`bl` and skip relocated
words — `adrp`+`add`, literal loads and indirect entry are unhandled. Three
near-duplicate ELF parsers (`:1673,1925,2219`) with inconsistent duplicate
handling is the smell behind it. `test_relocations`' docstring says "any variant"
(`:1674`) but iterates base `VARIANTS` only; refresh/EDID1440/DP_GONE words get no
relocation check here. The altinstructions check (`:1376-1392`) is start-address
only; `orig_len` is never read, so a patched word inside a multi-word alt
sequence passes.

### M7. VendorDlkm/VendorBoot helper coverage is narrow and loose
Only `reorder_modules` (2 tests): with leds on, only last-element + sorted
multiset are asserted (`:2327-2329`) — the rest of the order could scramble.
Errors cover 3 cases, all `leds=False`; missing anchor modules, duplicates,
CRLF/blank lines, unknown extras, cust-leds already present with `leds=True` are
untested, and `MODULES:2313-2315` is hand-listed with no real `modules.load`
fixture to catch drift (`test_sprd_cm.py` derives from `dlkm.LAST`; this file
doesn't). Cpio tests compare name+data only (`:2342-2377`) — mode/uid/gid/mtime
corruption (e.g. zeroing `init`'s permissions) passes; size-change coverage is
the last entry plus one middle shrink; duplicate/`./`-prefixed names, links,
trailer preservation untested; malformed input is missing-entry + CRC magic at
offset 0 only (truncated headers, bad hex, oversize namesize may raise
non-`SystemExit` or loop). `drop_deferred` pins one exact case — a
substring-replace implementation would pass. `test_footer_info_needs_every_field:
2400-2407` removes only 3 of the fields its name claims; no duplicate/malformed/
avbtool-failure cases. (Descriptor-vs-image flags *is* well pinned, `:2389-2398`.)

### M8. Decoder certifies reserved encodings; `test_decoder` has no reserved-bit cases
`tests/a64.py` masks accept reserved forms in classes the tables use:
add/sub-immediate shift field `10`/`11` (only bit 22 read — `0x918142b5` decodes
as the valid GET_MODES word's text), `movk` w-register hw=2/3, add/sub
shifted-register shift=`11` printed as `ror`. A hand-encoded cave word with a
reserved bit set passes `test_disassembly` against the intended objdump text, and
a regenerated SHA pin then ratifies it — the decoder is the only semantic oracle
in that workflow, and it aliases. Reserved encodings may UNDEF in kernel context.
Severity capped: a word change without pin regeneration is caught by the pins.

## Medium-low / low

- `irq_mask=False` *application* is spot-checked (`:972-979`): a mutation honoring
  the hooks but always writing the caves at `0x328c0…`/`0x329f0…` passes, the
  latter overwriting vendor `dptx_soft_reset_all` in a fix-E-free module.
  Env-driven `all_modes` output is likewise spot-checked; explicit `True` against
  env `"0"` is never tested (only explicit `False` wins, `:1101-1104`).
- IRQ-lock `test_table:2001-2028` is differential (`want` derived from
  `patches(irq_lock=False)`), so a patch dropped in both variants passes; its
  no-overlap check (`:2022-2025`) runs once, on the last `irq_mask=False` table.
  `test_lock_order` asserts only `trace[:3]` + stores for the lock half.
- `test_irq_mask_values` never simulates glb-absent encoder-disable (ends include
  `0x923c`, `pc == 0x921c` always asserted, `:1040-1046`), enc=0, pd already 0, or
  enc_on=1/no-glb pd_event-off where IEN must still become 0x15 (`:1060-1062`
  discards that trace).
- Mode-record rate word bits 8–30 unpinned for records 1–2 (`:1408-1409` decodes
  `(rate & 0xff, bool(rate >> 31))`; R0/R3 are raw-pinned).
- `SprdDrm.setUp` doesn't pop `THIMSY_DP_REFRESH`/`THIMSY_DP_EDID1440` unlike the
  later classes (`:1804-1805,1990-1991`); direct `patches()` calls inherit ambient
  env. Loops without `subTest` (dlkm errors, footer fields) mask later cases.
  `test_mod_y1_and_fix_e` diff ranges over `len(y1)` only (`:1862`).
- Hash-pin architecture: ~10 opaque SHA constants make intentional changes a
  one-line rubber stamp with no semantic diff forced — mitigated where exact
  disassembly dicts exist, unmitigated for `PATCHES`/`HPD_PATCHES` (M1).

## Refactors, in leverage order

1. Make the real-module tests fail-not-skip where the artifacts are expected
   (CI provisioning or a required-env gate), and convert the two
   `if os.path.isfile(built)` checks to explicit skips at minimum — this one
   change closes H1 and most of H2's consequence.
2. One shipped-default test: no pin-offs, fake or real module, asserting the
   composed table's sites/disassembly; extend `patched()`/`all_sites()` to take
   the full switch set so the harness can express it.
3. Exact disassembly (or exact word dict) for `PATCHES`/`HPD_PATCHES`, and
   into-cave entry inventories for guard/mask/mode-change caves reusing the
   mode-table/IRQ_LOCK scan.
4. Model mutex state + caller-saved clobber in `run_model`, run whole pd_event
   lock→unlock; seed/assert x26–x30/sp and unseeded-register failure in `Machine`.
5. Assert mkbootimg argv and footer prop values/`--key`; execute dlkm `main()`
   with shims here or move the substring pins to the sibling that does.
6. One shared ELF/relocation helper (set-based, duplicate-aware) for the three
   parsers; reserved-encoding cases for `tests/a64.py`.

## Checked and cleared

Variant matrix closure (`test_wide_table:500-528`, nine gating combos, default
mocks, explicit-overrides); table overlap/alignment/`old != new` and exact-dict
disassembly for covered tables; MP/FLIP/TH40 old/new words, branch targets, TH40
simulation; mode-table adr/alignment/function-fit, record fields, 12-shape EDID
matrix with exact added records and aspect clearing; `test_wrong_module:1106-1160`
interior byte flips, inactive-site preservation, reported addresses;
`test_refuses_its_own_output` hash-gate phrase; both swap families refusing wrong
words (`:1170-1191`); `run_ien` exact traces with `0xffffffff`-seeded IEN catching
read-modify-write; stock-reconstruction differ sets when files are present;
decoder unknown forms decoding as `? hex`; relocation→CFI-slot→ops→compatible
chain (`:1717-1737`); exact IRQ-lock unlock trace and same-mutex value;
release-pin refusal on wrong variant/table change; CRC cpio rejection; footer
salt/props/opts extraction. Sibling coverage deduped, not re-reported:
`patch_vendor.py`/`ext4_image.py`, `sprd_cm.py` + dlkm `changes()`/`main()`,
`sprd_hwc.py`, EDID1440/REFRESH/DP_GONE layers.

## Gaps

No code executed in this review (execution-risk notice on the fetched tree;
plain-text reading via the GitHub connector only), no device run, dedupe by
report text. Whether the `out/` artifacts exist on Michael's laptop (making H1
locally moot) was not checked; the CI/fresh-clone claim is from the workflow text.
