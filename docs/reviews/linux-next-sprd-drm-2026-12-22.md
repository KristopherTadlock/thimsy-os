# Adversarial review: `scripts/sprd_drm.py`

Reviewed at queue base `373eaef6` (1,567 lines). Byte-identical at current
linux-next `6a4f8450` and on PR #164 (`af0ddc04`, doesn't touch it). Review
only; no fixes.

This is not shared/platform code and has no runtime caller: it is a build-time
binary patcher for one stock vendor module (`sprd-drm.ko`, RG Cube 1.2,
`MODULE_SHA256:172`, `TEXT_OFFSET:213`, fixed cave/struct offsets throughout),
injecting hand-encoded AArch64 into the DisplayPort driver (mode table/filter,
HPD, IRQ guard/mask/lock fixes B/E/F, DP-gone fix G, wide/UHD/Y420/refresh
modes). Callers at base, exhaustive by `git grep`: `scripts/build.sh` (sets
`THIMSY_DP_*` env, invokes the patchers at `:437,458`),
`scripts/patch_vendor_dlkm.py:46,84` (`patch_release`, env-driven),
`scripts/patch_vendor_boot.py:31,124` (`patch_release(all_modes=False)`,
recovery forced plain — correct seam). No rc/init/session/Nano/installer/Linux
caller; Nano's only coupling is duplicated mode policy
(`nano/NanoMonitorMode.cpp` `kEntries`, `ro.gammaos.display.uhd/y420` via
`mods/52-monitor-4k.sh`), a real property-gated seam.

**Dedupe:** prior coverage is only the test-vendor-patches review (about the
tests): its H1 (real-module tests skip in CI), H2 (no shipped-composition
class), M1/M4/M5 are cited, not re-raised, except where the three
`test_sprd_drm_*.py` files extend them. In-file acknowledged items not
re-raised: audio check-then-use race (`:604-606`, but see MH2 — the same shape
in `encoder_disable` is not acknowledged), range-descriptor USERDEF caveat
(`:1338-1344`, but see M6 — it understates), TH40 small-blanking threshold,
second layer dropped in bypass, retrain-lowering-rate not re-probed.

**Run evidence:** `patches()` executed over all 2,048 flag combinations (128
distinct tables, 5 release-reachable; no overlapping sites, old/new lengths
always equal); env-downgrade cases executed; assembly read against the
documented invariants. No device run, no real `.ko` (gitignored `out/` absent).

## Architecture verdict

The fail-closed core is genuinely strong: stock-module SHA-256 before touching
anything (`:1510`), per-site original-word check (`:1517`), output SHA pin per
release variant (`:1563`) — a table/default change cannot ship an unreviewed
module through `patch_release`, and recovery cannot inherit all-modes from the
environment. The weaknesses are around that core: the variant space is 11
booleans plus mutable globals of which 5 combinations are reachable, the
documented rollback switches no longer reach their pins, env parsing is the
one fail-open surface, and the injected code's concurrency story (fix F) covers
`pd_event` but not `encoder_disable`.

## Medium-high

### MH1. The documented rollback switches are broken facades since fix G
`release_choice:1537-1545` special-cases only `IRQ_LOCK`
(→ `RELEASE_NOLOCK_SHA256`); there is no `DP_GONE=False` pin. Each single flip
the docs instruct now fails `patch_release`'s hash check, late in the build
(patchers run at `build.sh:437,458`, after mods/mounting):
- `IRQ_LOCK=False` alone (TODO.md step 6; README adds `EDID_1440=0` but not
  `DP_GONE=False`): output still contains fix G2, pin is the pre-F/pre-G module
  → exit. `:546` still claims "False gives the modules of test 42".
- `DP_GONE=False` alone (`:607` "False gives the modules before build 53"):
  pin remains the with-G `RELEASE_SHA256` → exit. True only via `patch_module`,
  which no production caller uses.
- Only the triple flip (`DP_GONE=False` + `IRQ_LOCK=False` + `EDID_1440=0`)
  reaches MOD-Y1-E. `test_sprd_drm_dpgone.py:409-411` codifies the stop as
  intended, so code and bisect instructions disagree.
Trigger: following the panic-bisect procedure after a fix-F/G regression.
Consequence: no build at all, discovered after the expensive stages.

### MH2. `encoder_disable` is not serialized with the threaded IRQ handler or `pd_event` off
Fix F (`:547-568`) makes `pd_event` off take the handler's mutex before
powering down; `sprd_dp_encoder_disable` does not. Its patched sequence is
IEN=0 (`:487-496`), clear encoder flag, `glb->disable` (`:346-350`).
- Panic window (same class as fix F/G): dock pulled while awake → `pd_event`
  off completes (pd ref dropped, IEN=0x15 because encoder on, G1 skipped).
  The unplug HPD wakes `dptx_threaded_irq`, which passes fix B's guard
  (encoder flag set) and runs the vendor path on the encoder's clock
  reference. A concurrent DPMS-off/atomic disable (power button, composer
  teardown) drops the last clock reference mid-handler → synchronous external
  abort, as in builds 43/53. The handler takes modeset locks only at
  `drm_helper_hpd_irq_event` near its end, so atomic disable's modeset lock
  does not close the window. The audio ops have the identical check-then-use
  shape (acknowledged `:604-605`, still live: game opens DP audio during
  unplug/sleep); the hard IRQ handler likewise in miniature, mitigated by
  IEN=0 preceding disable.
- IRQ-storm race: `IRQ_MASK_OFF` reads the encoder flag once and writes
  IEN = 0x15 × flag (`:473-486`). Interleaving: `pd_event` off reads
  encoder=1 → `encoder_disable` writes IEN=0, clears flag, drops its ref →
  `pd_event` off writes IEN=0x15, drops the last ref, clears pd flag. Final:
  IEN=0x15, both flags clear, controller unclocked, unplug HPD latched. The
  hard handler's guard (`:354-369`) returns IRQ_NONE without acking, the level
  line stays asserted, kernel disables IRQ 76 — the "nobody cared" failure
  fixes B/E exist to prevent, reached by race. The read-to-write window is
  small but preemptible (mutex held, not atomic).
Fixing is not a one-word patch: taking the dptx mutex in `encoder_disable`
runs under modeset locks while the handler holds that mutex into
`drm_helper_hpd_irq_event` (modeset locks) — ABBA shape. Needs a designed fix
(re-check/repair IEN after flag clear, or an atomic refcount scheme). No test
models concurrent `encoder_disable` vs handler/`pd_event`; the IRQ-lock and
dp-gone tests model single-threaded paths.

## Medium

### M1. Env parsing silently downgrades; validation lives only in `build.sh`
`patch_module:1508` treats anything but `"1"` as plain;
`release_choice:1530-1534` treats any non-`""`/non-`"1"` refresh/edid value as
off. Executed: `THIMSY_DP_ALL_MODES=true` → plain module, pin matches, ships
silently without modes; `THIMSY_DP_EDID1440=yes` with all_modes → table-1440
pin, ships the other timing silently; `THIMSY_DP_REFRESH=yes` → release
module, no error. `build.sh:173-197` validates its own switches, but
`patch_vendor_dlkm.py`/`patch_vendor_boot.py` are standalone `IN OUT` tools
inheriting ambient env — a typo there produces a valid, pinned, wrong module.
The one fail-open surface in an otherwise fail-closed design, because every
downgrade target is itself pinned. Reject values outside `{"", "0", "1"}`.

### M2. Weak link (RBR × 1 lane) yields zero modes — no fallback floor
Lowest table mode is 720p60, 74.25 MHz (`:719-720`); link check at
`:252-278`. RBR×1 capacity is 162,000 B/ms; 720p60 needs 74,250×3 =
222,750 B/ms, so the link check drops every table mode and `MODE_FILTER`
drops every EDID mode. A dock/adapter/cable that trains only RBR×1 (bad
cable, marginal adapter — the untrusted-sink case) leaves a connected
connector with an empty mode list; vendor behaviour would at least offer
640×480 (25.175 MHz, fits). No low-clock record exists as a floor. If the
monitor is the main screen: black until unplug.

### M3. Historical-variant machinery now certifies stale docs (extends prior H2)
`patches()` takes 11 booleans; executed: 2,048 input combos → 128 distinct
tables, exactly 5 release-reachable. The rest is archaeology kept alive by
mutable globals (`WIDE:974`, `IRQ_MASK:471`, `IRQ_LOCK:546`, `DP_GONE:607`, …)
only tests flip. Cost is visible: fix G forced `PREGONE_SHA256:206-212` plus
pin-off `setUp`s in the refresh/edid1440/vendor-patches classes — and those
mocks leak into doc tests. `test_sprd_drm_edid1440.py:638-644` asserts
`RELEASE_SHA256[True][:8]` appears in README/plan/TODO, but under the pregone
mock that's `a26a8f82`, so it passes while `display_modes_plan.md:331` still
names the pre-G pin as current; `test_sprd_drm_refresh.py:612-619` likewise
asserts pregone `6e1f349f` in `refresh_matching_plan.md:468`, whose device
step now names a hash `REFRESH_MODES=1` no longer produces (`67073ef7`). The
file's own header is stale the same way: `:153-171` and `:188-201` describe
pre-G pins (`47ad1bd2`/`ffa6102f`/`a26a8f82`, "build 43's module") as current,
contradicting `:183-186`. Cross-refs in refresh/edid1440 `setUp` comments
point at a nonexistent `SprdDrmDpGone` in `test_vendor_patches.py`. No test
checks the header.

### M4. `patches()` silently coerces unmet dependencies instead of refusing
`:1457-1466`: `uhd` without `wide_mp`, `y420` without `uhd`, `refresh`
without `y420`, `edid1440` without `wide`, `wide`/`wide_mp` without
`all_modes`, `y420_guard` without `y420` all silently become off. Worst case
`:1473`: `dp_gone=True, irq_lock=False` applies G2 (audio guard) but silently
omits G1 (unplug report) — a partial fix G with no signal, exactly the
combination MH1's rollback produces before the pin stops it. `patch_release`'s
pin catches these; `patch_module` (the API tests and manual use call) does
not. Positional-boolean call sites (`patches(*v)`,
`patched(all_modes, wide, wide_mp)`) make a transposed argument undetectable.

### M5. Current-default pin verification still never runs in CI (prior H1, extended)
CI wiring is real: `host-tests.yml` paths include `scripts/**`/`tests/**`,
`tests/run.sh quick` discovers `tests/unit/test_sprd_drm_*.py` (30 tests,
none `@slow`); the fake-module/model/disassembly halves genuinely execute and
are strong. But every test tying tables to the real stock binary or current
pins skips on gitignored `out/.dock/.../sprd-drm.orig.ko`, which CI never
provisions: refresh `test_real_module:540`, edid1440 `test_real_module:541`,
dpgone `test_real_module:336` and `test_release_pins:390` — the only test
asserting the shipped `3576c5d6`/`2af6bc5d` pins against actual output. In CI
those pins are checked only as substrings in README/build.sh, derived from
the module itself. Dpgone partially closes prior H2 (shipped-default
composition on a fake); refresh/edid1440 fake tests run under pregone mocks
and never exercise the shipped composition.

### M6. EDID1440 mark validation is much weaker than the pick validation
The pick (`EDID1440_PICK`, `:1353-1405`) checks size, sync-only flags, even
horizontal values, clock ≤297 MHz, 59–61 Hz. The mark check in `mode_valid`
(`EDID1440_MARK`, `:1408-1430`) re-checks only USERDEF bit + 2560×1440 +
clock ≤297 MHz — not flags (interlace/double-scan/composite pass), not even
totals, not refresh rate. The in-file caveat (`:1340-1346`) says an inferred
USERDEF mode "at 297 MHz or less and 59 to 61 Hz" could pass; in fact one at
any refresh the totals imply (minimal totals → ~80 Hz, huge totals →
single-digit Hz) passes, contradicting the "exactly one 2560x1440" invariant
if such a mode coexists with the picked one. Trigger: crafted EDID range
descriptor producing an inferred USERDEF 2560×1440. Consequence: unvetted
timing reaches bypass/DPTX programming; likely no-picture/wedged external
display rather than memory unsafety.

### M7. FLIP dereferences `planes[0].state` with no null check, before the guard's count check
`FLIP` (`:960-965`) unconditionally does `ldr x8, [x21, #1240]` /
`strb w9, [x8, #152]` in the bypass branch; vendor code checked `w2 == 1`
first. The Y420 guard (`:1183-1197`) contemplates `dpu_flip` with layer count
0 and avoids loading the state — but it is hooked in FLIP's spare word
(`:1207`), i.e. runs after FLIP's store, and is off by default anyway. A
bypass flip with no layers (empty/blank commit at 1440p/4K; first-ever commit
at a >1920 mode is a blank hotplug commit with no framebuffer, the docstring's
own scenario at `:3-6`) dereferences whatever `planes[0].state` holds; NULL if
never assigned since ctx allocation → kernel null deref. Stale-but-non-null is
harmless, consistent with test 42 not hitting it. Reachability unproven
(vendor composer reportedly refuses 0-layer commits), but the patch removed
the only guard that made it safe by construction.

### M8. Y420 guard `csinc` off by one (guarded variant only, off by default)
`:1178-1179` with `Y420_GUARD_WORDS` (`:1206-1211`): preset `mov w8, #0x101`
(`:1210`), then `csinc w8, w8, wzr, hi`. CSINC: condition true → `Rn + 1`,
false → `Rm + 1`. Above 299008 kHz w8 = 0x102, and the `strh` stores
ctx+428 = 2, ctx+429 = 1 — not the 0x0101 the comment (`:1173-1174`)
specifies; preset should be 0x100. `sprd_dp_encoder_mode_set` loads the bypass
byte as boolean and transiently stores it to the DPTX pixel-mode byte (2 =
quad-pixel) before the 4:2:0 path overwrites it with 0, so that path
survives; any reader comparing against exactly 1 (e.g. `dpu_flip`'s bypass
branch, where the guard itself hooks) would treat 4K60 as not-bypass,
defeating FLIP's layer-7 store and the guard the variant exists to add.
Mitigating: `Y420_GUARDED = False`, explicitly untested/do-not-ship, flipping
it fails the release pin. `test_guard` only disassembles these words, never
executes the modeset path — why it survived.

## Medium-low / low

- **Duplicated patch engine, this copy least defensive.** Hash-check →
  sorted-table → old-word-check → `pack_into` exists three times (here
  `:1505-1520`, `sprd_cm.py:223-252`, `sprd_hwc.py:54-69`); siblings validate
  `len(new)==len(old)` and text bounds, this file has neither, no `TEXT_SIZE`,
  no overlap or swap-site-presence check in `patches():1492-1502` (a swap
  whose site was gated out is silently dropped). A `len(new)>len(old)` edit
  writes past the checked region in `patch_module`; the release pin is the
  only net. `patches()` returns global `old`/`new` lists by reference for
  unswapped sites — a caller mutating a returned table corrupts the module
  for the process. Test side: 7 hand-rolled ELF parsers and 3 fake-module
  builders across the four files; dpgone's generic `fake()` is the one that
  can express any variant.
- **Variant identity not encoded in the build product, except REFRESH.**
  `build.sh:203-208` renames `_REFRESH` builds; `EDID_1440=0` keeps the
  release name (owner decision) and a rollback build (MH1's triple flip) also
  produces the release-named `.pac` at the release version — distinguishable
  only by the `dp_sha` log line (SYSTEM_IMG only). A bisect artifact can be
  mistaken for, or overwrite, the release. The `THIMSY_MONITOR_4K` probe
  (`build.sh:259-260`) checks only that `Y420_PATCH`'s cave address is in
  `patches(True)`, not the Y420 output patches (pin backstops).
- **Fix G1 / threaded guard call `extcon_set_state_sync` unchecked.**
  `DP_GONE_UNPLUG` (`:608-631`) loads `dptx->extcon` (`:621`) and calls with
  no null check, while `dptx->drm` two instructions later is checked
  (`:625-627`); vendor `pd_event` off never called extcon, so this is new
  exposure from fix G if `pd_event` can arrive before extcon allocation /
  after teardown. Whether notifier order makes it unreachable isn't
  established in file or tests. Same shape, lower confidence: fix F/E caves
  dereference `dptx` (`[x20, #2984]`) unchecked.
- **GET_MODES OOM cascade.** If `drm_mode_create` fails for the first
  (720p60) record (`:840`), list-head sentinel `x23` stays 0 and every gated
  record is skipped via `cbz x23` (`:797`) though EDID modes are on the list;
  those are then all rejected by `MODE_FILTER` → zero modes, no preferred
  (same end state as M2), aspect clearing never runs. OOM-only, self-heals
  next probe; a test pins this as expected. Same head-dependence in
  `EDID1440_PICK` (`:1361`). No-EDID path unaffected.
- **EDID1440 first-match pick has no link fallback.** First EDID 2560×1440
  in list order wins and suppresses the table record (`:1355-1405`); if its
  clock exceeds the trained link (241.5 MHz on HBR×1) mode_valid drops it and
  no lower-clock 1440p timing is tried. No 1440p; 1080p still works.
- **Library/CLI asymmetry.** Siblings have `__main__` CLIs; this file has
  none, and library functions `sys.exit` (`:1497,1511,1518,1565`) rather than
  raising — callers can't distinguish "wrong stock module" from "pin
  mismatch" except by message text. Why MH1 surfaces as an opaque late stop.

## Checked and cleared

- Fail-closed core: stock hash, per-site old-word check, output pin;
  recovery forced plain, refresh/edid env coerced off without all_modes. No
  env leak into recovery modes. Sequential partial mutation on mismatch is
  in-memory only; `sys.exit` before any output. No ELF parsing to attack.
- All 128 distinct `patches()` tables: no overlapping sites, no
  `len(old)!=len(new)`, repeated calls stable (swap application copies).
- Link-bandwidth arithmetic: rate byte is an enum (0=RBR 162, else 270×rate),
  capacity = rate×lanes×1000 B/ms vs 3×clock is correct; Y420 clock halving
  correct; no table mode exceeds 82.5% of the smallest admitting link, so
  audio headroom is inherent. Trained values are driver-chosen, not raw sink
  bytes — no overflow/bypass via crafted DPCD.
- Mode-table timings: refresh rates compute correctly (1440p record
  59.934 Hz, stored 60); CEA timings/flags for VIC 4/16/63/95/97/31/64
  standard. GET_MODES gate walk: sentinel handling correct (`x23` is the list
  head, aspect loop clears every mode), exact/at-least `ccmp` logic correct,
  gate rate is rounded Hz (opens ~0.5 Hz below stated thresholds, consistent
  with the already-1-Hz-below-nominal thresholds).
- EDID arithmetic: gate/pick refresh computation can't overflow 32 bits for
  parser-bounded timings; ARM `udiv` by zero yields 0, gates fail closed.
  Table modes can't self-open later gates (ordering, incl. REFRESH
  highest-rate check). EDID1440 pick checks as documented; USERDEF mark
  inside `DRM_MODE_TYPE_ALL` survives `drm_mode_validate_basic`.
- Y420 gate: VIC 97 → bitmap word 1 bit 33 correct;
  `ycbcr_420_allowed` set unconditionally but MODE_FILTER + mode_valid 4:2:0
  recheck close the hole for later monitors. Clock-cap raise to 598016 kHz
  safe (filter admits only table timings / marked 1440p).
- HPD patch truth table (hpd 1 and 2 power up, 0 and 3 ignored); fix E IEN
  encodings (0 / 0x15|(pd<<7) / 0x15×encoder / 0x95) verified — only MH2's
  concurrency is at issue; flag bytes only stored 0/1. Fix F mutex cave
  register preservation and unlock ordering; G1 runs after unlock (no
  modeset-lock deadlock), register-free report can't trigger an EDID read on
  a powered-down controller. MODE_CHANGE type-2-only, panel preserved.
  TH40/MP/Y420_MP pixel-mode/threshold and NULL-framebuffer handling correct.
  REFRESH record ordering (before 4K60) and highest-rate gate correct.
  `_record` packing/offsets match the documented 80-byte layout.
- Resource handling: only allocation is `drm_mode_create`; success ends in
  `drm_mode_probed_add`, failure handled (OOM cascade aside). EDID `kfree`
  preserved on both hooks. Build-time only: no file I/O, subprocess, argv, or
  sysfs in the Python; runtime risk is entirely the injected code.
- `build.sh` switch validation, REFRESH/EDID requiring SYSTEM_IMG, `_REFRESH`
  naming, `THIMSY_MONITOR_4K` gating. REFRESH modes absent from Nano
  `kEntries` is intentional. Single-device hardcoding known/planned
  (multi-device registry); fail-closed on unknown hash is safer than the
  plan's skip-with-message for a single-device build.

## Refactors, leverage order

1. One variant type + explicit release matrix: frozen `Variant` dataclass
   replacing 11 booleans/globals; `release_choice` becomes a table of the 5
   reachable variants plus named rollbacks (MOD-Y1-E etc.) each with its pin
   — fixing MH1 by construction. Validate env strictly inside `sprd_drm.py`
   (M1). Refuse unmet dependencies instead of coercing (M4).
2. Design the `encoder_disable` serialization (MH2) — not the dptx mutex
   (ABBA); IEN repair after flag clear or atomic refcount, with a concurrency
   model test.
3. Freeze history out of the product file: `PREGONE_SHA256`/
   `RELEASE_NOLOCK_SHA256` and pin-off mocks into test fixtures; feature tests
   run against shipped defaults; doc tests assert unmocked current pins (M3).
   Provision the stock `.ko` in CI (or required-env gate) so
   `test_release_pins` fails-not-skips (M5).
4. Shared binary-patch helper for `sprd_drm`/`sprd_cm`/`sprd_hwc`: bounds,
   length, overlap, swap-site assertion, copy-on-return; shared test
   ELF/fake-module helper on dpgone's pattern.
5. Low-clock floor record (640×480) for RBR×1 links (M2); EDID1440 mark
   re-check flags/refresh (M6); FLIP null/count guard (M7); fix guard preset
   0x100 (M8).
6. Encode variant in product identity for rollback/edid-off builds; device-
   keyed patch-set registry only when a second T820 model lands; CLI parity /
   typed exceptions last.

**Gaps:** no device run, no real stock module (CI-skip paths unexercised),
concurrency findings by interleaving analysis not execution, dedupe by prior
report text.
