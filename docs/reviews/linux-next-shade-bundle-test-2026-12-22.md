# Adversarial review: `nano/test/unit/shaderc/ShadeBundle_test.cpp`

Queue base `373eaef6` (480 lines, 12 tests). The test, its subject
`nano/shade/ShadeBundle.h`, and `ShadeBundle_c11.c` are byte-identical at
linux-next tip `3f3bc53d`, so all findings stand at tip. Review only; no
fixes.

Evidence: built from a base extract (test + C11 TU + the six shipped
built-in manifests) under ASan/UBSan with the Makefile's warning set:
**12/12 passed**. A combined run of disjoint subject mutations also
passed 12/12: single-axis scale no longer copies to `sy`, last-pass
viewport default applied to `sx` only, format-1 `param`/`lut`/`history`/
`feedback`/`fragcoord-last` made format-2-only, published-key charset
widened from hex to `a-z`, deps integer-overflow guard removed, SHA-256
second half corrupted — plus, in the fixture tree, `crt-simple`'s
manifest replaced by a copy of `lcd3x`'s and an extra bundle directory
with no manifest added.

Deduped against the `ShadeBundle.h` review, which already filed: the
orphaned/unseeded fuzzer this file's header cites as coverage (its
finding 1), production paths never compiled in CI (2), writer
non-validation (6), one-sided locale proofing (7), round-trip
self-oracle spellings, unset `final_logical`, uncompared `scale_given`/
`sy.param` (10), untested strictness branches and trailing-junk
acceptance (11), no count floors / substring registration (16), and
skip-when-env-unset, SHA padding boundaries, deps/published truncation
(18). Cited where relevant, not re-raised.

## Verdict

The centre is exact: a format-2 manifest carrying every item and every
bind kind (with a completeness assert over `SB_BIND_KIND_COUNT`),
round-tripped field by field and as canonical text; a 35-case strictness
table built by single replacements from that manifest; unknown format
distinguished from parse failure with the exact error; deps with spaces,
published value, SHA-256 known answers, and the C11 compile. The
weaknesses are identity and one-dialect presentation: format 1 is
presented in one narrow shape, the shipped built-ins are counted rather
than identified, several assertions name the `sx`/first half of a pair
and never the other, and the small-format readers (deps, published,
float, SHA) are each pinned in one dialect.

## Medium-high

### 1. "Every item of formats 1 and 2" is not what format 1 gets

The header comment (`:4-6`) promises the writer against the parser "for
every item of formats 1 and 2". The format-2 half delivers. Format 1 is
presented as one synthetic Blur-Fill-shaped manifest (`needs`, `builtin`,
four passes) plus the six shipped built-ins, whose manifests contain
only `needs`/`builtin`/`pass` lines between them. So a format-1 `param`,
`lut`, `history`, `feedback` or `fragcoord-last` line, and the pass
options `alias=`, `mod=` and `final-logical`, are never presented in
format 1 anywhere in the suite. Mutation-verified: gating those five
items to format 2 only — i.e. a parser that refuses them in the legacy
format `manifest.c` reads — stays green. Format-1 param keys are also
the one place the key is *not* forced to `file:<id>` (store suffixes,
`enum:...`), and that dialect is likewise unpresented; the only param
lines in the suite are format 2's.

### 2. The `sy` half of format-1 scale defaulting is unpinned

`Format1ReadsTheBuiltInsAsManifestCDoes` asserts `passes[0].sx.param`,
`passes[2].sx.type` (no-scale default) and `passes[3].sx.type`
(last-pass viewport default) — every assertion is on `sx`. Nothing
asserts any `sy`: not the single-axis copy (`scale=viewport:@uResScale`
must set both axes, `sy.param` included), not the no-scale `sy`, not
the last-pass `sy` viewport. The round trip cannot catch it either:
the writer emits both axes explicitly, so a wrong `sy` default
round-trips to itself. Mutation-verified: deleting the `p->sy = p->sx`
copy and making the last-pass default `sx`-only both stay green, so a
built-in could render at source height instead of viewport height (or
lose its `@param` on Y) with the suite that claims manifest.c parity
passing. (The uncompared `sy.param` in `expectSameManifest` is the
already-filed half of this; the defaulting behaviour itself is new.)

### 3. Shipped built-ins are counted, not identified

`ShippedBuiltInManifestsParse` walks the env directory and asserts six
entries had a readable `manifest` that parses as format 1. It never
asserts *which* six: no directory names, no `builtin` values, no pass
files. An entry whose `manifest` cannot be opened is silently skipped
(`fopen` failure `continue`s), dot-entries are skipped, and a read
error mid-file is indistinguishable from EOF (no `ferror` check), so a
truncated read that still parses counts. Mutation-verified at the
fixture level: replacing `crt-simple/manifest` with a copy of
`lcd3x`'s and adding a seventh bundle directory with no manifest
passes — the suite would not notice two bundles shipping the same
manifest, a bundle renamed, or a new bundle shipping without one, as
long as the count of readable manifests stays six. (The env-unset skip
is already filed.)

### 4. Caller-table limits: only the bind cap is discriminated

`TablesTheCallerGaveAreLimits` presents a bind table of 4 against a
27-bind manifest (fails, error text checked) and `Tables(1, 0)`, which
fails on *either* cap — the manifest has 2 params and 27 binds, and no
error text is asserted for that case, so it cannot tell which limit
fired. Never presented: a param cap that is the binding constraint
with binds to spare, exact-fit tables (2 params / 27 binds must parse),
one-short on each side, or NULL tables with zero capacity, which
`sb_manifest_init` explicitly allows and production readers use — the
`Tables` helper cannot even construct that shape, since it always
passes vector storage. An off-by-one that refuses an exactly-sized
table, or a param cap checked against the format maximum instead of
the caller's, is green as long as binds still fail first. (Format-level
caps at their boundaries are already filed; this is the caller-cap
half the test is named for.)

## Medium

### 5. Strictness cases assert failure, never the reason

Every `Format2IsStrict` case asserts only `SB_PARSE_FAIL`; the error
string is captured and never checked, so a case that starts failing for
a different reason than its label — an earlier line, a knock-on
reference check — stays green while the named check is deleted. One
label is already wrong: "needs below a pass" does not move the `needs`
line below a pass, it lowers it to `es300`, so line-order independence
of `needs` is unpresented while appearing covered. The `replaced`
helper also replaces only the first occurrence, so each case's target
is whichever line happens to spell the needle first; nothing pins that
the intended line was the one mutated.

### 6. Small-format readers pinned in one dialect each

Mutation-verified escapes, one per reader:

- **Published value:** the bad list covers case, length and missing
  colon, but no same-length non-hex key. Widening `sb_is_key_` from
  `a-f` to `a-z` stays green, so `surface:zzzz…` (32 chars) would be
  accepted as a bundle key and used as a cache folder name. Valid
  `surface:` parsing and `composition:` formatting are also never
  asserted — each target is presented in one direction only.
- **Deps:** the broken list has no overflowing number; deleting
  `sb_ll_`'s overflow guard stays green, so a size/mtime past int64
  wraps instead of making the file stale. Exact bounds (0, int64 max),
  a bad line after a good one (pos/bad state), an empty file, and
  `sb_dep_format`'s return value are never presented — the one format
  call's return is ignored, with a buffer sized to exactly fit.
- **SHA-256:** known answers compare only the first 32 hex digits
  (all any consumer uses today), so corrupting digest bytes 16-31 in
  `sb_sha256_final` stays green; the full-digest API is pinned in its
  first half only. (Padding boundaries already filed.)
- **Floats:** exactness is asserted by `strtof` equality, so `-0.0`
  losing its sign passes (`-0 == 0`); negative zero, subnormals and
  the smallest/largest finite values are absent, and "short" is pinned
  for exactly one value (`0.1`), so a writer emitting 9 significant
  digits for everything else is green.

### 7. The write helpers mask what `WriteReportsTheLengthItNeeds` claims

The `write()` helper allocates a value-initialised (zero-filled) buffer
of `need + 1` and ignores the second call's return, so a writer that
forgot its NUL terminator, or reported a different length on the
second call, is masked by the pre-zeroed last byte. The length test
itself checks one small buffer (16 bytes) and only its last byte:
never the truncated prefix's contents, never cap 0/1, cap exactly
`need`, or `need + 1`, and never an empty/minimal manifest. (The
subject's truncation semantics were cleared in the header review;
this suite does not pin them.)

### 8. Format-2 values presented in one spelling per item

Every format-2 *item* is present, but several value spaces are sampled
once: `target-from` only `preset` (`pragma` never; `default` appears
only in the C11 TU's text), `target` only `composition` here
(`surface` only in C11), LUT wrap only `repeat`/`edge` (pass wrap gets
all four), LUT filter/mipmap both ways but dimensions only 6x4 and
1024x32, param step only 0 and 0.05, `history` only 3, feedback only
pass 1, alias only on pass 1, `mod` only on pass 2, `vec2` only on a
`source-size` bind. A writer/parser pair that swapped LUT wrap
spellings or dropped `pragma` would round-trip green. (Format-row
spellings are already filed.)

## Medium-low

### 9. Helper fragility

`addBind` writes `m->binds[m->bind_count++]` with no capacity check and
unchecked `snprintf` truncations, so adding bind kinds past the
helper's 256 slots (or a name past `SB_NAME_MAX`) corrupts the fixture
instead of failing a test; the completeness assert indexes
`seen[kind]` unchecked. `Tables` takes signed caps into vector sizes,
so a negative cap is a huge allocation attempt, not a test case.
`ASSERT_*` inside `expectSameManifest` returns from the helper only,
so a count mismatch still runs the caller's remaining checks against a
half-compared manifest. None of this bites today; it is the shape that
turns the next fixture edit into a sanitizer report instead of a
failure message.

## Checked and cleared

- Bind-kind completeness is asserted against `SB_BIND_KIND_COUNT`, and
  the round trip compares canonical text byte for byte, not just
  fields — writer order/spelling drift in the presented items is
  caught.
- The strictness table's 35 single-replacement cases all fail at base,
  and the replacement needles all occur (the helper asserts presence).
- Unknown format returns `SB_PARSE_UNSUPPORTED` with the exact
  `"bundle format 3"` error, and a header line not on line 1 fails.
- Deps round-trip covers spaces in paths, a CRLF line ending, a blank
  CRLF line, and no final newline; five malformed shapes set `bad`.
- Published-value bad shapes cover empty, missing colon, empty key,
  uppercase target and key, short and long keys; format refuses
  `GS_TARGET_PRESET` and a short key.
- SHA-256 known answers are fed a byte at a time, exercising the block
  boundary; `sb_path_name` is pinned to the same answer.
- The C11 TU parses and re-writes an exact format-2 text and checks
  target resolution, so the C11 claim is behavioural, not just
  compilation.
- The suite runs in CI through `make -C nano/shaderc check` with the
  built-in env set (per the header review); the extract run here
  reproduced 12/12 under ASan/UBSan.

## Gaps

Base extract only: the test and C11 TU built standalone with the
stand-in gtest header, not through the shaderc Makefile/CMake, and
`ShaderOverride_test.cpp` (linked into the same binary in tree) not
built. Mutation evidence is one combined run, not each mutation
isolated. Whether format-1 `param`/`lut`/`history` items occur in any
shipped or user bundle is assessed from the six built-ins and the
parser, not a corpus; `manifest.c` parity is assessed from the test's
own claims, not by running `manifest.c`. Tip assessed by diff
(byte-identical), suite not re-run at tip.
