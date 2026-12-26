# `nano/shade/GlobalShaderModel.h` — adversarial review (linux-next queue)

Reviewed at queue base `373eaef6` (1,111 lines). Byte-identical at current
linux-next `5567085d` and on PR #164 (`af0ddc04`), so every finding stands at
tip and survives #164. Review only; no fixes.

Evidence: static review of the header, its parameter table
(`nano/shade/GlobalShaderParams.inc`), and its callers (Nano's menu
`NanoMenuPS3Menu.cpp`, `nano/shade/ShadeCompile.h`, Linux's
`libthimsy-shade` settings/manifest readers); host probes compiling the
shipped header standalone (C11, ASan+UBSan; C++17 with and without
`-ffast-math`). Deduped against the ShadeBundle, ShadeGlRunner,
shade runner-test, shade_pass and Android.bp reviews — cited, not re-raised.

## Architecture verdict

The shared-core instinct is right and mostly honoured: one C11/C++ header,
no heap, no platform headers, the type/parameter/switch tables written once
(`GlobalShaderParams.inc` included twice as enum and rows), target
precedence written once (`gs_target_resolve`, :472), and the strict override
reader (:960-1033) is genuinely careful — whole-file invalidation, preset
identity check, NUL rejection, identifier-only ids. That is why the menu,
the hook in games, shaderc and the launch policy can agree.

The weaknesses are at the seams the header claims to close. It is five
subsystems in one header (types/params, options, target, status, parameter
files + override/rows) and all of it — menu labels, override writer, rows
rule — is parsed by every TU that includes it, including the hook linked
into games, which needs only the readers. More consequentially, identity
and range are modelled loosely exactly where the inputs are files in shared
storage other apps can write (`.shader_param_meta`, `.shader_params`, the
`.ovr` file): truncation is silent, ids are not validated on the meta side,
ranges are not validated at all, and three functions that must agree about
duplicate ids each pick a different winner. And the locale-proofing that
SHADE-CHAIN added to the reader was never applied to the writer in the same
file.

## Medium-high

1. **The writer is not locale-proof; the reader is, and they disagree.**
   `gs_parse_float` (:172-202) goes to lengths to read `.` whatever
   `LC_NUMERIC` says, because the hook runs inside games. `gs_format_value`
   (:275-279) is a bare `snprintf("%.*f")`, which follows `LC_NUMERIC`.
   Under a comma-decimal locale it emits `0,50`; `gs_parse_float` then reads
   that as `0` (the header itself documents `"0,5"` giving 0, :260), and
   `gs_override_number_` (:899) rejects the comma token, so the whole
   override file the writer just produced counts as no overrides
   (`gs_override_valid`, :960). Every path that persists a value goes
   through this formatter: `.shader_params` lines
   (`gs_param_values_line`, :728), the override file (`gs_override_format`,
   :844), and the differs comparison (:831). Latent today — nothing in Nano
   calls `setlocale` — but the header's own premise is that the process it
   runs in may have set a locale, and a single `setlocale(LC_ALL, "")` in
   Nano or a library it links silently turns saved values into zeros and
   invalid override files. This is the sibling of the ShadeBundle review's
   one-sided locale finding (`sb_float_text`), in the file that fixed the
   reader side. There is also no comma-locale test for either direction
   here; the one in `core_test.c` covers the manifest reader and skips when
   the locale is absent.

2. **`.shader_target` combinations are parsed strictly and then silently
   dropped.** `gs_shader_target_parse` (:513-525) accepts any strict target
   with any strict origin except menu — including `composition default`
   and `surface preset`, which no writer produces (default origin means
   surface by construction, :472-490). `gs_target_resolve_own` (:494-499)
   then routes the own target by origin: a `composition default` file
   resolves to **surface/default** (host-verified), and a `surface preset`
   file is indistinguishable from a real preset choice. The comment
   promises a damaged or foreign file "reads as 'not known yet' and never
   as a target" (:510-512); instead a foreign/inconsistent file reads as a
   confident surface, which is the one answer that runs a composition
   preset on the game's native pixels. The strict test
   (`ShadercTarget_test.cpp`) pins spelling, not combinations. The same
   class in the formatters: `gs_shader_target_format` (:506) of a
   `GS_TARGET_PRESET` target writes `" default\n"`, which its own parser
   rejects, and `gs_status_format(GS_STATUS_OTHER)` (:603) writes `""`,
   which `gs_status_parse` reads back as `GS_STATUS_OK` — a failure status
   round-trips to ok.

3. **Parameter identity is truncated silently, and duplicate ids have three
   different winners.** `gs_copy_field_` (:674-680) truncates without
   signal, and every identity path uses it: a `.shader_param_meta` id over
   127 chars is cut to 127 (:710), and a `.shader_params` id over 127 chars
   is cut to 127 (:758) — host-verified both. A values line whose id is a
   real 127-char id plus a suffix therefore applies to that parameter, and
   two distinct long meta ids collapse into one row. The meta reader also
   accepts an empty id (`|desc|1|0|2|0.1` parses, host-verified) and any
   non-identifier id, while the override writer refuses to write those
   (:803-820): such a parameter can be shown and set live but can never be
   saved, with no diagnostic. For duplicates the three readers disagree:
   `gs_override_format` writes only the **last** entry (:853-858),
   `gs_override_apply` updates only the **first** matching entry and
   `break`s (:994-1000), and `gs_override_migrate` fills only the first
   entry (:1095-1099) but counts differing across all of them — probe:
   entries `DUP, DUP, bad-id` with values `DUP=1.5`, `bad-id=2.5` give
   `gs_override_migrate` = 2 differing while `gs_override_format` needs 0
   bytes, so the caller (`ShadeCompile.h` `overrideMigrateText`) sees
   "differing but nothing writable" and leaves `.shader_params` in place to
   retry forever. shaderc dedupes identical parameters and the meta writer
   sanitises descriptions, so the shipped writers mostly keep this latent;
   the meta and values files live in shared storage, and Android's
   SurfaceFlinger writes the meta on that side.

4. **Meta ranges are never validated, and the decimals derivation loses
   step precision.** `gs_param_meta_parse` (:686-724) accepts `min > max`
   (probe: initial 5, min 10, max 0 parses, step repaired to 0.01),
   an initial outside `[min, max]`, and a step larger than the range; the
   rows go straight into the menu's slider (`NanoMenuPS3Menu.cpp:12661`)
   and the entry's initial into the override comparison. Separately,
   decimals are derived from the step's magnitude only (:722): a step of
   0.25 or 0.15 gets 1 decimal, a step of 2.5 gets 0, so
   `gs_format_value` rounds every saved/applied value to a grid the preset
   did not declare — `.shader_params`, the override file and the differs
   check all see the rounded text, and a value one step from the initial
   can compare equal and never be saved. The comment says this is "as
   Nano's Parameters rows always did"; it is now also the persistence
   format's precision, which is a stronger claim. Numeric fields are
   likewise truncated to 63 chars and read as prefixes (`0.1|extra` in the
   step field parses as 0.1, host-verified), and a description containing
   `|` shifts every field — the writer replaces `|` in descriptions, the
   reader cannot tell.

## Medium

- **Non-finite and overflow handling diverges from the filters it mirrors,
  and the finite check is the one fast-math folds.** `gs_parse_float`
  returns not-ok for `nan`, `inf` and `1e999` (:199), so `gs_param_parse`
  gives 0 (then the clamp) or the default where the base filter's `atof`
  gives NaN or +inf and its clamp gives the high end — probe: `scan_px`
  stored as `1e999` shows 1 in the menu model; the Android filter clamps
  only from below. `gs_clampf` (:204) passes NaN through unchanged
  (host-verified), so any NaN that does arrive — a meta initial, an
  override value under fast-math — survives every clamp in the model.
  Under `-ffast-math`, which the Nano binary is built with
  (`nano/Android.bp:20`), `gs_finite` (:156) folds to always-true
  (host-verified: `gs_parse_float("1e999")` returns inf with ok=1), so in
  that binary the non-finite rejection, `gs_override_entry_ok_`'s finite
  check and the migration's finite check are all absent. The fold itself
  was raised in the Android.bp review; what is new here is that this
  header's whole input hygiene rests on that one predicate, with no
  fast-math test target for it (NanoJson has one).
- **Override and values application is unclamped by design, with no range
  to clamp to.** `gs_override_entry` (:793-798) carries no min/max, so
  `gs_override_apply` accepts `param X 1e30` and a later `-1e30` line
  (probe: applied=2, value −1e30) from a file in shared storage, and
  `gs_override_values_text` (:1014) forwards the token verbatim into
  `.shader_params`. The chains-read-it-unclamped rationale is documented
  for `.shader_params` (:733-736); for the override file, whose reader is
  otherwise strict precisely because other apps can write it (:783-787),
  the value is the one field with no sanity bound. Duplicate param lines
  also count multiple times in `applied` and are emitted multiple times
  by `gs_override_values_text`, relying on last-wins downstream.
- **Null and termination contracts are inconsistent.** Some entry points
  are null-safe (`gs_type_parse`, `gs_parse_bool`, `gs_override_valid`);
  others dereference unconditionally: `gs_parse_float`'s `ok` (:180),
  every option list's `count` (:309-366), `gs_res_scale_parse`'s `is_auto`
  (:552), `gs_param_meta_parse`'s `line`/`out` (:692-710),
  `gs_param_values_next`'s `pos`/`id`/`value` (:738-760).
  `gs_override_apply` (:995) and `gs_override_migrate` (:1097) call
  `strlen`/`strcmp` on entry ids without the bounded scan
  `gs_override_entry_ok_` (:815-820) performs, so an entry whose id is not
  NUL-terminated within its 128 bytes is read out of bounds by the reader
  while the writer refuses it. Current callers build entries from the meta
  parser, so this is API fragility rather than a live path.
- **`need` arithmetic is `int` throughout the formatters.**
  `gs_override_format` (:844-881) and `gs_override_values_text`
  (:1014-1033) accumulate `snprintf` returns into an `int` with no
  overflow check; a preset path or entry count large enough wraps `need`
  negative or small, and both callers size a buffer from it
  (`NanoMenuPS3Menu.cpp:12717`, `ShadeCompile.h:606`). Realistic inputs
  stay far below the limit; the contract ("snprintf's way") invites
  trusting the number. The duplicate scan is also O(n²) in entries
  (:853-858, :868-875) — 1024 parameters is ~1M bounded compares per
  save, fine, but `gs_override_apply` and `gs_override_values_text` each
  re-validate the whole file and then re-scan it, and
  `gs_override_valid` itself scans every unknown line with no line-count
  or file-size bound of its own (the bound, if any, is each caller's read
  limit).
- **Status and option parsers accept more than their formatters produce.**
  `gs_status_parse` (:620) takes any `passes:` prefix — `passes:`,
  `passes:abc`, `passes:-3` all parse as `GS_STATUS_PASSES`
  (host-verified) and therefore as a failure with the "too many passes"
  reason, whatever wrote the property. `gs_effect_height` (:567-574)
  returns 64 for `out_h` of 0 or negative and treats any unknown density
  string as the 6.0 period; `gs_res_scale_parse` (:551-563) accepts
  `3/4`, `1/5`, `0.75` etc. that `gs_res_scale_options` never offers, so
  the menu and the reader disagree about the value set (the base chain is
  the source; nothing pins the difference as deliberate).
  `gs_custom_target_parse` (:387-401) trims only space/tab, so a value
  with a trailing `\r` or newline — as a restored backup or a hand-edited
  property might hold — falls back to Preset's Choice;
  `gs_reconstruct_parse` and `gs_custom_crop_parse` are exact-match where
  the target parser is lenient, with no note on why.
- **Table invariants are conventions, checked by regex, not by the
  compiler.** `gs_param_first` (:246-257) documents contiguity but counts
  matching rows anywhere, so a non-contiguous table returns a first/count
  window spanning other types' rows. `GS_MENU_COUNT` (:88) is a literal 9
  beside the `menu_index` column it must match; a duplicate `menu_index`
  makes `gs_menu_type` (:90-95) silently return the first. The Python
  suite (`linux/tests/test_global_shaders.py`) mirrors the type, parameter
  and switch tables by regex — it checks names against bundles, not
  menu indices, contiguity, clamp ordering (`lo <= def <= hi`), step
  representability at the row's decimals, or alias collisions. The C side
  has no table test at all; `core_test.c` exercises settings through the
  store, and the override/target suites cover their corners well (27-row
  precedence table, bad-file matrix, rows-source cases) but not the
  combinations in finding 2, duplicate ids across the three readers, or
  any comma-locale path.

## Medium-low / low

- `gs_parse_float`'s comma-locale copy truncates a number longer than the
  96-byte buffer to its prefix (:190), so the same stored text reads
  differently by locale for very long digit strings; the comment
  acknowledges the prefix but the value change can be orders of magnitude
  (truncation before an exponent). `localeconv()` is also called on every
  parse — in the hook, 23 parameters per settings read — and its result is
  process-global state a game thread can change under the reader.
- Header-only tables are per-TU copies in C (`static const` inside
  `static inline`, :71, :232): row pointer identity is not stable across
  TUs or across the C/C++ boundary, and every includer pays for the option
  lists and labels it may not use. No caller compares row pointers today.
- `gs_format_value` writes `-0.00` for −0.0; `gs_override_differs`
  special-cases −0.0 against a 0.0 initial (:833) but a −0.0 value against
  a small positive initial at 2 decimals still writes a `-0.00` param line.
- `gs_type_parse("off")` is `GS_TYPE_UNKNOWN`, not `GS_TYPE_OFF` — correct
  per the dispatch reading, but the one spelling a user or a restored
  backup would guess draws nothing while `enable` stays true, and the menu
  label for unknown is empty.
- `gs_param_values_next` accepts an empty id (`=1.5`) and returns it;
  callers match it against nothing. `gs_param_values_preset_is`
  (:1037-1043) strips any run of trailing `\r`/`\n`, so a file naming the
  preset followed by blank lines still counts as the owner.

## Checked / cleared

- Target precedence itself: menu > preset key > pragma > surface, with the
  27-combination test writing expectations out rather than computing them.
- Override reader strictness: header, preset line, second preset line,
  malformed param, NUL byte, unknown-line skipping, CRLF and
  no-final-newline handling, preset paths with spaces.
- Rows-source rule (`gs_param_rows_source`, :1069-1080) against its test
  matrix, including owner-unreadable and values-unreadable cases — the
  defaults outcomes there are the documented, tested design.
- Boolean parsing matches the tree's own `ParseBool`
  (`nano/compat/include/android-base/parsebool.h:33-37`) exactly,
  case-sensitivity included.
- Parameter table contents: 23 rows, contiguous by type, defaults inside
  slider and clamp ranges, `lcd.scan_phase` the one non-menu row; switch
  rows match their types. (Checked by reading; see the invariant-test gap
  above.)
- `gs_override_format` small-buffer behaviour: returns the full need and
  truncates safely (probe), and the zero-differing case returns 0 for the
  caller to delete the file.
- Hex float, leading-space and trailing-junk number reading match
  `strtof`/`atof` prefix semantics as documented.

## Refactors, in leverage order

1. One locale-independent float formatter beside the locale-independent
   parser (format, then rewrite the decimal point, or format in the C
   locale explicitly), used by `gs_format_value` and therefore by every
   persistence path; a comma-locale round-trip test that fails rather
   than skips when the locale is missing in CI.
2. Validate target/origin combinations in `gs_shader_target_parse`
   (default ⇒ surface; preset/pragma ⇒ either) so an inconsistent file is
   "not known yet", and make the formatters refuse values their parsers
   reject (`GS_TARGET_PRESET`, `GS_STATUS_OTHER`) instead of emitting
   text that reads back as something else.
3. Make identity exact: meta/values readers reject (or report) over-long
   and non-identifier ids instead of truncating, and give duplicate ids
   one winner across format/apply/migrate, with `gs_override_migrate`'s
   count defined as what `gs_override_format` will write.
4. Validate meta numerics on read (finite, `min <= max`, initial clamped
   or rejected, step within range) and derive decimals from the step's
   actual precision (shortest representation), so persistence precision
   is never coarser than the slider's.
5. A finite check that survives `-ffast-math` (bit-pattern test) or a
   build flag exemption for the TUs that include this header, plus a
   fast-math test target like NanoJson's; decide the overflow reading
   (`1e999`) to match the filters or document the divergence at the clamp.
6. Carry min/max in `gs_override_entry` and clamp on apply; bound the
   formatters' `need` accumulation; one null/termination contract for the
   whole header, enforced by the bounded id scan everywhere.
7. Compile-time or test-time table invariants: menu count derived from
   the rows, contiguity and clamp/default ordering asserted in a C test
   that includes the header, not only mirrored by regex in Python.

## Gaps

Static review plus host probes of the extracted header; no device run, no
Android renderengine/SurfaceFlinger run to confirm the base readings the
comments cite, no comma-decimal locale available on the review VM (the
writer finding is by `snprintf` semantics and the header's own documented
reader behaviour), and dedupe by prior report text. Caller behaviour
beyond the menu, `ShadeCompile.h` and `libthimsy-shade` readers named
above was sampled, not exhaustively traced.
