# Adversarial review: `linux/src/libthimsy-shade/tests/core_test.c` (1,060 lines)

Reviewed at queue base `373eaef6` (13 test functions, 210 `CHECK`
sites, 446 checks run). Current linux-next `5567085d` leaves the
test and its core subjects byte-identical (only a `shade_core.h`
comment changed); PR #164 (`af0ddc04`) does not touch the file or
its subjects. Findings stand at tip. Review only, no fixes.

Evidence: standalone ASan+UBSan build of the base closure
(core + io + PixelGrid.c, hand-built because the Makefile's 6 GB
MemAvailable guard refuses on this VM and was not bypassed):
**446 tests, 0 failed**, locale case not run (no comma-decimal
locale installed here). Eleven subject mutations rebuilt and run;
ten stayed green (below). CI wiring traced from text:
`tests/run.sh cxx` → libthimsy-shade `check` → `check-core`,
ASan+UBSan, leak detection on.

Dedupe: ShadeBundle.h's parser depth, GlobalShaderModel.h's
override/locale writer, ShadeGlRunner's GL behaviour and
PixelGrid.c's detector are covered by their own reviews;
`ts_store_load`/`ts_store_roots` are exercised by libthimsy's
`shade_store_test.cpp`. Cited, not re-raised. This review is
about what this suite itself can and cannot catch.

## Verdict

One of the stronger core suites in the tree: shared fixtures with
hand-derived numbers (also read by the Python reference), exact
store contents including the secret that must not be kept,
settings rules against the shared model, built-in binding
checked row by row, format-2 through the shared parser, the
effective-target order enumerated over all combinations, and the
planner's fallbacks/budget/history/timing/geometry. It genuinely
runs sanitized in CI. False confidence concentrates in three
places: nothing counts the checks, the fixture parsers default
silently on typos, and whole settings/store fields the hook
reads are never asserted — several deletable green.

## Medium-high

1. **No count floor anywhere; empty fixtures pass.** `main`
   (`:1041-1060`) prints the count and returns failure only on a
   failed check; `run_fixture` (`:1034-1039`) checks only that
   the file is readable. Probe-verified: with all five fixture
   files emptied the suite reports **314 tests, 0 failed** —
   132 checks (every crop, rotation, store and pass-size case)
   vanish green. Deleting a test function from `main`, or a
   fixture row, is likewise invisible; nothing in CI pins 446.

2. **Fixture parsers default silently instead of refusing.**
   `crop_line` (`:84-85`): any crop token that is not `8x7` is
   4:3, any size token that is not `output` is Android, and any
   kind that is not `proj` runs the uniforms path (`:95`) — a
   typo'd fixture row tests a different case than it says and
   passes. `store_line` (`:211-242`) has no else: an unknown
   kind (`kept` misspelt, a new expectation kind) is silently
   ignored, unlike `rotation_line` which does refuse (`:165`).
   `sizes_line` ignores `ts_text_float`'s result for param
   overrides (`:565`), so a malformed override value silently
   keeps the default. `each_line` (`:55-65`) counts tokens, not
   lines (blank lines are skipped by `strtok_r`, so reported
   line numbers drift), and strips spaces but not tabs.

3. **Settings fields the hook reads are never asserted, and
   deleting their reads passes.** `custom_preset`, `res_scale`,
   `scanline_density` and `debug` (`settings.c`) have no check
   anywhere — the store fixture even carries a `custom.preset`
   value that is asserted kept in the store but never in
   `s.custom_preset`. Mutation-verified green (446/446):
   removing the `custom_preset` copy, the `res_scale` copy, and
   forcing `debug = 0`. The switches are checked only as
   `[0]==1 && [1]==1 && [2]==0` (`:309`): `switches[3]`
   (`lcd.half_res`) is never read, and swapping rows 0 and 1
   (`crt-simple.half_res` ↔ `fast`) passes, mutation-verified —
   both are set true in the one scenario.

4. **Store identity rules are sampled, not pinned.**
   `ts_store_key_kept`'s BFI keys (`persist.gammaos.bfi.*`,
   read by the plane hook) and the `sys.thimsy.shader.*` prefix
   are never presented; deleting the `bfi.enable` arm passes
   446/446 (mutation-verified). `dropped` is never asserted:
   removing every `st->dropped++` passes (mutation-verified),
   so capacity (`TS_STORE_MAX` 160), overlong key/value and
   unescape-overflow drops are all unpinned. The persist
   parser's return count, duplicate-key last-wins, CRLF line
   endings (the `\r` stays in the value), a final line with no
   newline, empty values in the file, `\r` escapes and a
   trailing backslash are all untested; the `persist.`-only
   restriction on file parsing is deletable green
   (mutation-verified: `sys.*` lines in persist.props would be
   kept). What is pinned is good — the secret exclusion, the
   escape round-trip, count and exact kept set — but it is one
   well-formed file.

5. **The comma-locale case silently does not run in CI.**
   `test_format2_manifest` (`:786-814`) tries `de_DE.UTF-8` /
   `fr_FR.UTF-8` and otherwise prints a note and passes. The
   host-tests workflow installs no locales, and this VM has
   none either (the case did not run here); on the usual
   runner image only C/en_US locales exist, so the one test
   that holds manifest/param/slider parsing locale-proof
   inside games is, as far as can be traced, never executed
   anywhere. It should fail, not skip, where it is meant to
   run — or CI should install a comma locale.

## Medium

- **Bundle-dir and cache-root edges unpinned.** Deleting
  `ts_bundle_dir`'s truncation refusal passes (mutation-
  verified): no small-cap, exact-fit, empty-root or
  empty-key case. An empty `THIMSY_SHADER_CACHE` returning ""
  instead of the device default also passes (mutation-
  verified); only set-and-nonempty and unset are checked
  (`:834-836`). Published-bundle variants are three: no
  short/overlong/non-hex key, no empty value, no second colon
  (the shared parser's own depth is ShadeBundle's review; the
  settings-level `bundle_bad` mapping is this file's).
- **Planner state machines stop before they wrap.**
  History: depth 3, three pushes — the ring never wraps, so
  slot reuse, `slot(0)`, depth 0, negative and over-max
  history clamping are untested (`:986-998`). Timing: one
  window closes; a second window, backwards clock, delta
  clamping and sub-second fps retention are untested
  (`:1000-1007`). MVP: one diagonal affine, four of sixteen
  entries checked (`m[10]`/`m[15]` unchecked), no shear/
  rotation affine, no zero target (`:1009-1015`). Geometry:
  four cases, all with positive in-bounds rects except one
  SRC-outside refusal; negative/zero dst, dst partly off-mode,
  mode 0 fallback and composition with no src/dst are
  untested (`:1017-1031`). Budget: two RAM points and the
  zero case, no boundary at 1.5 GiB (`:978-980`).
- **Grid plan sampled at the panel.** Sharpen is tested
  y-locked only (x-locked and both-locked plans, nonzero
  x origin, `PG_PLATEAU` sharpen, 8:7 shape through
  `ts_grid_plan_make` are not); native is one turned case
  (270°, unturned native, custom crop shape through the plan
  are not); `ts_grid_unpack_f32` is tested at exact row width
  only — padded stride (`row_floats` wider than the profile),
  `PG_EXACT_LINES` exactly, and NULL profiles are not
  (`:428-495`). `ts_grid_mode_of` combinations are good but
  8:7-cropped and enabled-but-unknown type are absent.
- **Manifest rules are a refusal sample, not a matrix.** Nine
  bad manifests, error text never checked, manifest state
  after a failed parse never inspected (a half-filled `m`
  reused by the next parse is the pattern here, `static`
  throughout). `ts_manifest_copy` is checked for table
  pointers and one bind ref only — passes, param binds,
  self-copy and zero-param copies are not (`:774-777`).
  `ts_param_file_apply` duplicate ids (both applied, count 2),
  unknown ids and enum/file key confusion are untested.
  Built-in binding covers the four parameterised bundles;
  the two crop bundles' manifests are only size-checked, and
  `pass_sizes.txt` is three identity rows (original ==
  viewport), so `ts_pass_sizes`' max_dim clamping and
  original-vs-viewport scaling rest on Blur Fill's rule test
  and one synthetic manifest.
- **`near()` is loose where values are large.** Tolerance is
  `1e-3 * (1 + |want|)` (`:36`): a projection width of 800
  passes within ±0.8 px, dst coordinates within ±0.7 px —
  off-by-one-pixel geometry regressions in the fixture cases
  pass. The exact-integer checks elsewhere (sizes, slots,
  counts) show the suite can be exact where it chooses.
- **Text helpers tested at the surface.** `ts_text_float`
  gets five cases; `ts_text_token`, `ts_text_copy` and
  `ts_text_join` (truncation behaviour the store/settings
  code relies on) are only exercised incidentally, and
  `ts_text_int`'s bounds are checked at 12-in-[0,20] only —
  no boundary, negative-range or overflow case (`:497-505`).
  Affines: invertibility and one round trip per rotation,
  mat3 six of nine entries; singular invert, `ts_affine_mul`
  /identity/scale and `ts_target_to_logical_intermediate`
  are never called (`:168-196`).
- **Status and target origins half-asserted.**
  `gs_status_format` for OTHER/UNSUPPORTED and
  `gs_status_is_failure` are unchecked; in
  `test_target_effective` the published-target branch asserts
  the target but not its origin (`:864-867`), so an origin
  regression there passes while menu/own origins are pinned.

## Cleared

Fixture numbers are hand-derived and shared with the Python
reference (not generated by the code under test); the store
secret-exclusion check scans every kept key and value; settings
defaults, alias folding (`lcd_shader`, `blurfill`, `letterbox`),
crop skip logic (exclude list, window key, app_launched) and
grid-mode selection are exact; built-in binding is row-by-row
against the shared model including switches; format-2 items,
own-target origin and copy table identity are checked; the
effective-target enumeration covers menu × published × own;
planner fallbacks carry exact note text; sanitizers and leak
detection are on in CI and the suite is in the cxx gate, not
optional.

## Refactors, leverage order

1. Count floor: assert the check count (and per-fixture row
   counts) so deletions and empty fixtures fail; make the
   locale case fail-not-skip and install a comma locale in CI.
2. Fixture parsers refuse unknown kind/crop/size tokens
   (as `rotation_line` already does) and check every parse
   result; count real line numbers.
3. Assert every `ts_settings` field from one rich store
   (preset/res_scale/scanline/debug, all four switches with
   distinct values), and pin `ts_store_key_kept`'s full list,
   `dropped`, capacity and persist-parser edges (CRLF,
   duplicates, no trailing newline).
4. Wrap the planner state machines (history past capacity,
   second timing window, full MVP, geometry refusals) and
   tighten `near()` for pixel quantities to exact or
   sub-pixel tolerance.

## Gaps

Static review + standalone sanitized run + mutations/probes at
base; the Makefile guard was not bypassed, so no `make
check-core` run is claimed. No device/hook run; CI locale
absence inferred from the workflow text, not a live runner.
Dedupe by prior report text.
