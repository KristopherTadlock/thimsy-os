# Adversarial review: `tests/unit/test_ds_layouts.py`

Queue base `373eaef6` (600 lines, 22 tests). At linux-next tip
`14b93135` the file differs +34/−5: two provisioning call strings
updated, the device-glue lock assertion follows the bounded-wait
change (`raLockWithin`), the file-Io strings move to
`NanoDsLayoutIo.cpp`, and a new `test_waits_for_a_provisioning_pass`
builds the apply step against a fake. None of the findings below is
addressed; the new test has the same skip shape as finding 1.
Review only; no fixes.

Dedupe: the `NanoDsLayout.cpp` and `NanoDsLayout_test.cpp` reviews
already filed the Python harness's ≥40-case floor / no-sanitizer
build, the geometry suite's failure blindness, and generic
silent-skip items; `test_dual_screen.py`'s review filed
presence-in-patch ≠ composed result and i18n format-safety in that
file. Below is what is new or specific to this file.

## Verdict

A broad contract suite over three different media: hotkey-profile
JSON read as data, Nano's provisioning engine and DS-layout unit
tests compiled from the patch text and run, and substring wiring
checks over the patch. The data assertions that are exact are
genuinely exact (SeedlessDS values/types/template, L3/R3 binds,
header constants, the slang preset). The weaknesses are the usual
ones for this queue, concentrated: one mega-test whose skip
swallows all provisioning behaviour, wiring proven by text
presence (with one ordering assertion that passes when its subject
is absent), and a hand-ported copy of WatermelonDS's shader rule
checked on five inputs.

## Findings

### Medium-high

1. **One missing file or tool skips whole behaviour areas, green.**
   `Engine.test_provisioning` is a single test: no `g++`, or any
   one of its eight extracted sources missing from the patch
   (`:194,202`), skips every provisioning case at once — SeedlessDS
   defaults, L3/R3 binds and combo behaviour, Azahar/Yaba/PPSSPP/
   Dolphin/Joey64/RetroArch rules, the >1 MB and bounded-read
   cases. Renaming one file in the patch turns the lot off with no
   failure. Same shape in `Sync`/`test_rules_name_files_the_sync_keeps`
   (source absent → skip) and `SharpBilinear.compile` (`:564`):
   glslangValidator is on neither a stock CI runner's PATH nor in
   the AOSP prebuilt paths CI provides, so both shader-compile
   tests skip where they gate; a shader that stops compiling is
   green in CI. No skip floor anywhere in the file.

2. **Wiring is text presence, and one ordering check passes on
   absence.** `test_l3_r3_follow_the_combo` asserts
   `prov.find("raComboSyncLocked(...)") < prov.find("provisionState();")`
   (`:121`): if the combo sync call is deleted, `find` returns −1
   and the assertion passes — the exact regression the test exists
   to catch (binds not coming off when the combo becomes L3+R3)
   reads as correct order, leaving only the Engine cases to notice.
   The rest of the wiring tests (`test_the_device_glue`,
   `test_the_menu`, `test_run_after_the_card_copy_before_every_launch`,
   `Sync.test_bak_written_before_anything_goes_over_it`) assert
   substrings and first-occurrence order in `shipped()` text, which
   for a file the patch only changes is just the added lines:
   a call in a comment, dead branch, or wrong function satisfies
   them; "versionCode asked once per APK", "under the lock",
   "never while the app runs", and the `.bak` break actually
   preventing the write are docstring claims no assertion touches.
   `assertNotIn("!emuSdMode()) return", body)` pins one spelling
   of an early return. (Presence ≠ result was filed for
   `test_dual_screen.py`; the `find` −1 pass is new.)

### Medium

3. **Profile-data checks let duplicates and excluded rules hide
   values.** SeedlessDS defaults are collected into a dict
   (`values[k] = v`, `:51`), so two rules setting `_DsSameSize`
   differently pass if the last is right — provisioning order,
   not the test, decides. A rule containing `_AnalogTriggers` is
   excluded from the check entirely (`:45`), so display keys
   riding in that rule (any mode, any type) are unchecked.
   WatermelonDS's controls template passes if a
   `{"input": "SWAP_SCREENS", "assignment": {"type": "none"}}`
   entry exists anywhere in the mapper (`:74`) — a second, bound
   entry for the same input alongside it passes. The preferences
   test pins `last_version` as the only key but not its
   mode/type/template, so an always-overwrite update mark passes.
   `MELON_PRESETS` (`:24`) is dead: defined, never asserted —
   the preset values it lists are checked nowhere since the
   preset rule was removed.

4. **i18n checks only patch-touched languages and only `%s`
   presence.** `test_every_language_has_the_strings` derives the
   language list from the patch's diff headers (`:389`), so a
   language file the patch doesn't touch is never checked for the
   DS strings, however many languages the tree ships. Format
   safety is `"%s" in value` for the two format strings: an extra
   `%s`/`%d`, a dropped `%%`, or a format specifier added to any
   of the other fourteen strings passes. Values need only be
   truthy — untranslated English, or a non-string, passes; the
   added-lines table builder last-wins duplicate keys and only
   sees single-line entries. Six keys are exempted on the
   assumption another checker covers the composed file.

5. **The ported WatermelonDS shader rule is five cases deep and
   can drift silently.** `requires_native_ds_source` is a hand
   port of `RetroArchShaderPreset.kt` checked against five
   synthetic presets (`test_the_ported_rule`). Unpresented shapes
   where a port and the original commonly diverge: duplicate
   assignment keys (dict last-wins here), quoted/escaped values,
   `#include <...>` or macro includes, grid words in comments
   (counted as code here), `scale_type` values with whitespace,
   and a huge `shaders =` count, which this port turns into
   `range(count)` work. For the shipped preset the test also
   asserts the size-uniform tokens are absent, so if
   WatermelonDS's rule grows a new trigger token in a later
   version, this suite still passes while the device drops to
   native resolution — nothing pins the port to the app version
   it was taken from.

6. **Build/no-Android checks count lines and tokens, not targets
   or platforms.** `test_built_with_nano` counts added lines
   containing `"NanoDsLayout.cpp"` (exactly 2) in the Android.bp
   patch section: a comment counts, the lines could sit in a
   target that is never built or is test-only, and deps/defines
   are unchecked; if Android.bp were the patch's last file the
   section regex (which requires a following `diff --git`) fails
   the test outright. `test_the_model_has_no_android_code` is a
   six-token denylist (`<cutils/`, `ALOG`, …): `<jni.h>`,
   `__ANDROID__`, `property_get`, `<log/log.h>` all pass. Both
   run over `shipped()` text, so for changed-not-created files
   only added lines are examined.

7. **Sync-identity regexes are narrower than the data.**
   `test_rules_name_files_the_sync_keeps` extracts kept items with
   `{"[a-z0-9_]+", "([a-z0-9_.]+)", false, ...}` — uppercase,
   hyphen, or slash-bearing rel paths, and any item whose third
   field isn't literally `false`, are invisible; a rule file
   under a kept *file* path (`rel + "/"` prefix) passes whether
   or not the sync item is a directory. Only SeedlessDS and
   WatermelonDS profiles are checked; Azahar's provisioned
   config has no equivalent assertion here. The `.bak` ordering
   test slices cases by first occurrence of the case labels, so
   a second `ToApp` arm or a nested switch reorders what is
   actually compared.

### Low

8. **Substring tails.** The slang preset is parsed with a dict
   comprehension, so duplicate keys last-win and a duplicated
   `shader0` line hides behind the final value.
   `test_installed_where_nano_reads_them` accepts the install
   lines anywhere in `59-ds-layouts.sh`, including commented out,
   and never checks `SRC`, permissions, or that `DEST` isn't
   reassigned later. `test_credited` passes on "sharp bilinear"
   anywhere in ATTRIBUTION.md. The Azahar compile header is a
   hand-copied subset of the app's real header, so it can pass
   against a stale declaration set; `i_resolution` is checked
   after stripping only `//` comments.

## Checked and cleared

- SeedlessDS display defaults: exact value set, per-key types
  against the app's reader, `ifUnset` mode, template shape and
  placement on the first rule only.
- L3/R3: exact binds for WatermelonDS and Azahar, `stickClicks` /
  `always` / `freeKey` flags, no other rule binding 106/107,
  SeedlessDS `s_4/s_5/s_8` absence.
- Engine: named provisioning cases asserted individually in the
  compiled run's output, `0 failed` tail, no `FAILED` anywhere.
- Header constants (props, choices file, owner, versionCodes,
  data dir) and menu row strings pinned exactly.
- The shipped preset's exact four assignments; CRLF rejection on
  shader inputs; include-following in the ported rule (the one
  case presented).

## Gaps

Static review only: the local checkout tripped an execution-risk
notice, so the file was read as plain text via the relay and the
suite was not run here; CI behaviour (glslang absence, g++
presence) is assessed from the skip conditions and runner shape,
not observed. Dedupe by prior report text. No device/AOSP run;
WatermelonDS/SeedlessDS/Azahar behaviour taken from the test's own
comments.
