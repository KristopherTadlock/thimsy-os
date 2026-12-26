# Adversarial review: `nano/shade/ShadeBundle.h`

Reviewed at queue base `373eaef6` (1,378 lines). Byte-identical at current
linux-next `975da983` and on PR #164 (`af0ddc04`, doesn't touch it), so every
finding stands at tip. Review only — no fixes. Deduped against prior reports:
no earlier report covers this header; generic classes already filed elsewhere
(unbounded allocation/CPU, substring pins, silent skips) are cited as
extensions only where this file has a concrete instance. Parser-acceptance
claims were host-verified against the base header under ASan/UBSan; no device
run.

## Architecture verdict

The seam intent is exactly right and mostly achieved: one header-only C11
copy of the bundle manifest format for shaderc (writer), libthimsy-shade (the
Linux hook and Nano's home), Android's runner and Nano's info row, so writer
and parser cannot drift (`:4-19`). The parser itself is unusually well capped
— no OOB read/write, overflow or aliasing bug reachable from bundle bytes was
found. The weaknesses are around it: the format's limits are per-item and
partly caller-chosen rather than format-level, so the writer can publish
bundles a reader refuses; integrity is an input hash plus existence checks,
so a damaged bundle latches; the writer validates nothing, so the documented
round-trip holds only for states shaderc happens to produce; and the test
story claims fuzzer and production-path coverage that CI never runs.

## High

1. **The fuzzer is orphaned, unseeded, and cited as coverage that does not
   exist.** `nano/test/unit/shaderc/ShadeBundle_test.cpp:7-8` says "the fuzzer
   … covers what the table does not." Reality: `nano/shaderc/Makefile:64`
   `check` excludes it, the `fuzz` target only builds, CMake defaults
   `THIMSY_SHADERC_FUZZ=OFF` with no `add_test`, no workflow step runs it, and
   the Makefile itself admits "written, not yet run" (`:20-21`). Even if run,
   there is no seed corpus or dictionary in tree, so reaching a valid
   format-2 manifest (five required singletons plus a well-formed pass line)
   from random bytes is unlikely and the write/reparse oracle
   (`shade_bundle_fuzzer.cpp:27-37`) may never execute; its caps (32
   params/64 binds) are far below production (1024/2048), and the oracle is
   text-stability only, so a writer that drops a field passes. A memory bug
   reachable only via a valid format-2 or >64-bind manifest ships green while
   reviewers believe the fuzzer covers it.

2. **Production writer/loader/runner paths are never compiled or run in CI.**
   `check-front` links only front-end objects; `BackendSlang/Image/Cache/
   Compiler` — the actual `sb_manifest_write` consumer, the SHA/cache-key
   code, `sb_variant_file` at `Compiler.cpp:214` — compile only under
   `check-tool`/`tool`, which need glslang, absent from CI.
   `linux/src/libthimsy-shade` `check-gl` (the only `ts_bundle_load` +
   `ShadeGlRunner.c` exercise) is excluded from `check` and from
   `tests/run.sh` explicitly. Mutation escapes thereby: `sb_variant_file`
   suffixes (`:163-175`, swap `.vert.spv`/`.frag.spv`), bind-kind `sampler`
   flags (`:229-259`, consumed only in the runner), and `sb_format_rows`
   `is_int/is_float/bytes/in_f1` for 25 of 29 formats (`:120-132`) —
   flipping `rg16f` bytes 4→8 corrupts budget/filter decisions with CI green.

## Medium-high

3. **Cache "integrity" is an input hash plus existence checks; a damaged
   bundle latches forever.** The key is SHA-256 over compiler version, format,
   flags and input files, truncated to 128 bits; nothing hashes or
   inventories the *output* bundle against that key — the manifest carries no
   file list/sizes/hashes, and `sb_published_format/parse` (`:1222-1242`) only
   binds target+key. `cacheHas` is "`<key>/manifest` exists"
   (`nano/shaderc/Cache.cpp:180-183`) and a hit reports OK without reading
   the manifest, pass files or LUTs; `ShadeCompile.h` `lookup()` reuses if
   the manifest exists, its scraped `compiler` line matches and deps are
   fresh — it never parses the manifest, never checks `source` equals the
   preset, never stats pass/LUT files. SD-card corruption or a partial
   delete removing `pass0.es300.glsl` (or truncating the manifest after the
   `compiler`/`target` lines) therefore publishes `surface:<key>`, status
   `ok`, forever: the runner fails, no path forces a recompile, and even
   invoking shaderc hits `cacheHas` and re-blesses it. Same latch if the
   index entry is swapped to another preset's key whose deps are still fresh.

4. **The writer can publish bundles the Linux reader cannot load: no
   format-level bind limit, no per-file size limit.** Format 2 caps
   passes/params/LUTs/history (`:50-53`) but has no `SB_MAX_BINDS`; bind
   capacity is purely caller-chosen (`:769-776`, advertised at `:17-19`). The
   writer sizes its tables to whatever it produced and its read-back check
   reuses those same oversized tables, so it always passes; the Linux reader
   hard-caps at `TS_MAX_BINDS 2048`. Forty passes binding ~60 shared
   params/LUTs/sizes each is ~2,400 binds — well within 64 passes/1024
   params — publishes OK, is refused "too many binds" as `parse_fail`, and
   per finding 3 lookup keeps reusing it. Any reader choosing a different cap
   makes "format 2" mean different things per consumer, the opposite of the
   one-copy contract. Same shape for sizes: shaderc accepts sources to
   64 MiB and caps only total bundle bytes, but the loader caps each pass
   source and the manifest at 1 MiB, so a generated variant over 1 MiB
   publishes fine and is unloadable; conversely the loader loads *every*
   listed GLSL variant, so a missing `es100` file breaks an ES3 device that
   would never pick it — completeness enforced where it doesn't matter, not
   where it does (finding 3).

5. **No aggregate LUT/source budget, no file dedupe, no referenced-check —
   allocation amplification bypassing the chain budget** (extension of the
   filed unbounded-allocation class). Limits are per-item (`:50-51,66`: 64
   LUTs, side ≤8192); LUT parse (`:739-766`) checks name uniqueness only,
   pass stems need not be unique, nothing caps total LUT pixels/bytes or
   requires a LUT to be referenced. A manifest with 64 lines
   `lut L<i> same.rgba 4096 4096 …` and one 64 MiB `same.rgba` parses clean;
   the Linux loader caps each file individually but loads and retains every
   LUT separately — 64 copies = 4 GiB RAM from a 64 MiB file — and the runner
   uploads all LUTs, referenced or not, with mipmaps (~5.3 GiB GPU). The
   chain budget counts pass targets/history/feedback but not LUTs or
   sources, so it never fires. Smaller same shape: 64 passes sharing one
   stem retain 192 source copies and 64 program compiles. On a small-RAM
   device this is OOM/LMK in the long-lived hook consumer, not a clean
   `parse_fail`. Fix direction: aggregate LUT byte/pixel cap counted against
   the same budget, dedupe identical files, skip unreferenced LUTs.

## Medium

6. **`sb_manifest_write` does not validate; the documented round-trip is
   false for representable states, and some are UB.** `:1076-1078` claims
   "Parsing the result gives m back"; the writer (`:1079-1157`) checks
   nothing. Out-of-bounds reads: `pass_count > 64`, `lut_count > 64`,
   param/bind counts beyond caller caps, `binds[i].kind` outside the enum
   indexing `sb_bind_kind_rows()[b->kind]` at `:1148` (unlike
   `sb_bind_kind_name`/`sb_format_name`, which bounds-check), non-NUL-
   terminated fixed strings read past their arrays via `%s`. Silent
   downgrade that re-parses cleanly, so shaderc's read-back check cannot
   catch the class: format 1 drops binds/variants/target/source/compiler and
   turns `filter=unspec` into `linear`; unknown variant bits vanish;
   `mipmap=2`→1, negative `frame_count_mod`/`history`→absent, feedback past
   `pass_count` dropped; invalid wrap/scale type default to edge/source;
   `geometry_quad01=0`/`preamble_bare=0` written as present anyway.
   Unparseable output: `format=3` writes a header its own parser calls
   UNSUPPORTED, `needs` is printed raw, invalid format enum → `format=`
   (empty), `target_from=menu` writes a value the parser explicitly rejects,
   and strings containing spaces/newlines inject extra manifest items —
   host-verified: a `source` containing a newline writes a manifest that
   re-parses with an injected item. Latent today (shaderc sets fields
   carefully, and the preset author already controls the shader), but the
   header is the shared contract for four programs: the parser is strict,
   the writer is a facade.

7. **Locale-proofing is one-sided: reader yes, writer no — and CI never runs
   either.** `sb_float_` (`:429-457`) carefully rewrites `.` to the locale
   decimal point because the parser runs inside games that may set
   `LC_NUMERIC`. `sb_float_text` (`:1058-1064`) uses plain
   `snprintf("%.*g")` + `strtof`, both locale-dependent, and its round-trip
   self-check uses the same locale so it "succeeds" while emitting `1,5` —
   which corrupts `scale=source:1,5,viewport:1` (comma is the axis
   separator) and makes param lines unparseable by `sb_float_`. shaderc
   currently never calls `setlocale`, so this is latent, but `sb_float_text`
   is also used for `.shader_param_meta`, and any embedding that calls
   `setlocale(LC_ALL,"")` silently breaks the canonical format. The one
   comma-locale parser test prints "not run" and passes when the locale is
   absent, and CI installs no locales, so the decimal-point rewriting is
   almost certainly never executed in CI. Related: `sb_float_` accepts
   underflow-to-zero (`1e-999` → 0) with no `ERANGE` check, silently
   truncating param defaults/steps; `sb_float_text` emits `inf`/`nan` for
   non-finite input the parser rejects.

8. **Format-2 `builtin` line is a dead end: expanded params can never be
   bound.** Parser and writer both carry `builtin` in format 2, shaderc emits
   it, Linux expands it into params after parsing — but format-2 uniform
   binding is exclusively via bind lines and nothing generates binds for
   builtin uniforms. A slang built-in preset using a CRT slider uniform fails
   "unknown uniform"; a legacy `.glsl` preset gets bind kind `unset` and the
   slider silently does nothing; declaring the uniform as a `#pragma
   parameter` to get a `param:` bind makes expansion fail "param listed
   twice". The built-in-preset path cannot work as designed. The expansion
   also lives only in Linux's `manifest.c`, while `sb_has_uniform_`
   (`:819-829`) duplicates its uniform list in the shared header — two places
   to drift, and a non-Linux reader using only `sb_manifest_parse` gets a
   manifest whose builtin params don't exist.

9. **Deps freshness misses environment and negative dependencies.**
   `sb_dep` (`:1163-1208`) records only files actually read
   (size/mtime_ns/ctime_ns/canonical path); `lookup()` takes no panel/env/
   roots inputs. `$VIEW-ASPECT-ORIENT$` wildcard resolution depends on panel
   orientation, so compile-vertical-then-rotate reuses the vertical bundle;
   the cache key also excludes env. Deps store canonical targets, so
   repointing an include symlink leaves every dep stat unchanged; a newly
   appearing higher-priority file or roots/builtin-dir policy change is
   invisible. A dep path ≥1024 chars is silently truncated by the writer
   (return value ignored), yielding a deps file that either never validates
   (recompile every launch) or validates against the truncated prefix.
   `sb_dep_format` (`:1170-1172`) itself accepts relative paths, negative
   stamps and embedded newlines that `sb_dep_next` then rejects or
   misparses — writer/reader asymmetry again.

10. **Round-trip tests are a self-oracle for most spellings and table
    semantics.** The format-2 round-trip pins only four literal substrings.
    Consistent writer+parser changes escape: bind-kind and format spellings
    (renaming one silently breaks every cached bundle on disk, CI green),
    row-order swaps vs the enums (swapping `frame-count`/`rotation` rows
    changes on-disk meaning undetected), and paired-function swaps
    (`wrap=repeat`↔`mirror`, `filter=linear`↔`nearest` — no CI test asserts a
    parsed filter/wrap value for these). "Every item" round-trip also never
    sets `final_logical` (writer line, parser branch and last-pass rule all
    untested in CI; deleting any is green) and never compares `scale_given`
    or `sy.param`, so dropping the Y-axis `@param` passes.

11. **Strictness/boundary branches largely untested — and three items accept
    trailing junk today.** Host-verified: `history 3 junk`, `feedback 0
    junk`, `fragcoord-last junk` all parse OK — those branches (`:969-987`)
    have no trailing-text check, contradicting the strictness claim
    (`:23-25`). Worse, `sb_tok_` returns 0 both at end-of-text and when the
    token doesn't fit, so a trailing token ≥ the check buffer is silently
    accepted everywhere else too: `needs es100 <16 chars>`,
    `thimsy-bundle 2 <32 chars>`, `target surface <32 chars>` all parse
    (verified), while short junk is refused. Untested strict branches whose
    removal is green include duplicate singletons other than `needs`,
    unknown pass option/bad filter/wrap/mipmap/format, duplicate
    variant/param/LUT, param range and LUT dimension refusals, unknown bind
    kind, the `-size` bind reference checks, format-2-only items in format
    1, line-too-long/NUL, and every cap at its boundary. A future "leniency"
    refactor quietly re-admits ambiguous manifests into the in-game hook
    while the suite that supposedly pins strictness stays green.

## Medium-low

12. **Versioning traps: no minor-extension path, fragile header detection,
    `SB_FORMAT_LATEST` half-wired.** Strictness means any new optional
    line/option/bind-kind/format/variant inside format 2 is a hard
    `parse_fail` on old readers; the only escape is a format bump, but
    bumping is not one knob: `SB_FORMAT_LATEST` feeds `sb_manifest_init` and
    the cache key, the parser accepts only `f == 2`, the writer treats any
    `format >= 2` as format-2-shaped, `sb_max_*` treat any `format != 1` as
    latest limits, and shaderc hardcodes `m->format = 2`. Setting LATEST=3
    changes cache keys and init defaults while still writing format 2 — or
    emits format-3 headers with format-2 bodies its own parser rejects.
    UNSUPPORTED detection requires `thimsy-bundle` to be literally line 1, so
    a future format with a leading comment/blank/BOM degrades to
    `parse_fail`, contradicting the reason-reporting design; conversely
    `thimsy-bundle 1` reports UNSUPPORTED though format 1 is supported
    (headerless), and `thimsy-bundle 02` is accepted — non-canonical
    spellings in, canonical out, no stated policy. Redundant metadata is
    accepted: `needs es310` with all-`es100` variants parses and runs on ES2
    while claiming to need 3.1 (the planner ignores `needs` for format 2);
    `geometry`/`preamble` are constants, not choices; param key `file:<id>`
    is forced to duplicate the id.

13. **Duplicate aliases/binds/files accepted; first-match consumers silently
    shadow the rest.** Alias parse (`:682-686`) checks no uniqueness vs other
    passes, params, LUTs or reserved names; `(pass,name)` bind uniqueness is
    never checked; duplicate bundle file names, a LUT file literally named
    `manifest`/`deps`, two passes with the same stem, or a LUT file equal to
    a pass variant file all parse (host-verified for alias/bind). Consumers
    resolve first-match, so the second bind/alias is dead and entries alias
    each other's contents. `vec2` is allowed on any bind kind including
    samplers; bind names like `123`, `a..b`, `]` pass `sb_is_glsl_name_`.
    `mod=0 mod=5` bypasses the format-2 duplicate-option check because it
    tests the previous value, not a seen-flag (verified); format 1 is
    generally last-wins for duplicates while `needs`/`builtin` duplicates are
    rejected in both formats — an undocumented mix. Claimed-but-absent
    variants (`sksl`/`spirv`) parse and round-trip though shaderc refuses to
    produce them and the loader never checks their files exist;
    `sb_variant_file` maps any `stage != 0` to `.frag.spv`.

14. **Quadratic name lookups; no total-length/line cap in the parser**
    (extension of the filed unbounded-CPU class). `sb_manifest_param`/
    `sb_manifest_lut` (`:356-368`) are linear scans called per param and per
    bind; 1024 params + 2048 binds with long shared-prefix names is a 569 KB
    manifest (under the loader's 1 MiB cap) taking ~35 ms/parse on desktop,
    slower on handheld silicon, and with no `SB_MAX_BINDS` a consumer
    granting a larger table scales worse. The parser caps line length but
    not total length or line count (`line` is `int`); the Linux loader's
    1 MiB cap makes that unreachable there, but the header — the shared
    contract for Android/Nano readers — states no cap. Same shape in deps:
    no line-count cap, and the consumer stats every line.

15. **"Stays in the bundle" is lexical only — symlinks escape.**
    `sb_is_bundle_file_` (`:494-503`) rejects absolute paths, `..` and
    (format 2) `/`, but the Linux loader opens with plain
    `open(O_RDONLY|O_CLOEXEC)` — no `O_NOFOLLOW`/realpath containment. A
    bundle extracted with symlinks can point a pass source or LUT at any file
    the consumer can read; LUT bytes become a sampled texture, source bytes
    become GLSL whose compile errors may echo content. The fix belongs in
    the loader, but the header's naming oversells the guarantee. (Extension
    of the symlink class filed for NanoSdMove/EsdeStore/Launcher.)

16. **No count floors; registration checks are substring-only.** Nothing
    asserts how many tests/cases ran — deleting a `TEST`, strict-case rows or
    fixture lines keeps every suite green; an empty fixture file is zero
    checks, pass. The static checker's "every test is registered in both" is
    substring presence in CMake+Makefile, satisfied by the orphaned fuzzer
    (finding 1) and would stay satisfied if `check-bundle` were dropped from
    `check`; its item/kind checks are substring/design-mention checks, not
    parser/writer behaviour.

## Low

17. **Duplicated logic that should be shared; private API leaked.**
    `ShadeCompile.h` re-implements manifest parsing by line-scraping
    (`manifestCompiler`, `manifestTarget`) with different semantics from
    `sb_manifest_parse` — first `compiler` wins vs duplicate-rejected, last
    `target` wins, target lines accepted without the format-2 header — so
    policy publishes based on a manifest the real parser might refuse
    (compounds finding 3). Key validation exists three times (`sb_is_key_`,
    nominally internal by trailing underscore but used outside; `isKeyName`
    in Cache.cpp; implicitly in `sb_published_parse`). `sb_manifest` is not
    safely copyable (self-referential `params`/`binds` pointers) with no
    warning beyond allocation advice.

18. **Error-path partial-output traps; build staleness; skip narrowing.**
    `sb_published_parse` writes `*target` before validating the key;
    `sb_dep_next` leaves `out` partially overwritten on a bad line, never
    clears `*bad`, treats `*pos > len` as clean EOF; parse failure leaves
    earlier lines' entries in place with no statement that the manifest is
    invalid. All in-tree callers discard on failure, so this is an API
    footgun, not a live bug. The C11/fuzzer/core-test objects have no header
    prerequisite and no `-MMD`, so editing only this header in a warm local
    tree relinks stale objects (struct-layout skew included) and can report
    green; CI's fresh tree masks it. `ShippedBuiltInManifestsParse` skips
    when its env var is unset and asserts only parse-OK + count 6; tests run
    `-O0` ASan/UBSan on 64-bit host only vs `-O2` arm64/armhf production;
    SHA-256 known answers miss most padding boundaries and multi-chunk
    updates; deps/published truncation cases untested.

## Refactors, in leverage order

1. **Make the format's limits format-level and the bundle self-describing:**
   `SB_MAX_BINDS` (and per-file/total size limits) in the header, enforced by
   writer and every reader; a file inventory with sizes/hashes in the
   manifest (or a sidecar) so cache reuse verifies output integrity, and a
   failed verification forces recompile instead of latching (findings 3–5).
2. **Validate in the writer or make it fail:** bounds/enum/string checks and
   a boolean/error return, so the round-trip claim is enforced by
   construction; locale-independent float text shared by writer and reader
   (findings 6–7).
3. **Wire the coverage that is claimed:** seed corpus + dictionary and a CI
   fuzz step (or delete the claim), compile/run `check-tool` and `check-gl`
   in CI, install a comma locale, add count/skip floors and literal spelling
   pins for every table row (findings 1–2, 10–11, 16).
4. **One manifest reader for policy too:** replace line-scraping in
   ShadeCompile.h with `sb_manifest_parse`; single key-validation and
   deps-sizing helpers (finding 17).
5. **Decide the builtin-in-format-2 story** (generate binds for builtin
   uniforms, or refuse the line in format 2) and move expansion into the
   shared header (finding 8); record environment/negative deps or fold them
   into the cache key (finding 9).
6. **Strictness completion:** trailing-text checks that distinguish
   end-of-text from too-long, duplicate alias/bind/file rejection, seen-flag
   for `mod`, aggregate caps in the parser (findings 11, 13–14).

## Checked and cleared

- Parser memory safety: every copy length-checked with NUL termination,
  memset-before-fill, line cap, embedded-NUL and control-byte rejection,
  CRLF handling; pass order/count, param/LUT caps incl. caller tables,
  history/feedback ranges, bind pass/index/reference validation in finish
  (pass-output earlier-only, feedback/history/LUT/param references), param
  range consistency, LUT side limits, absolute-scale integrality/range
  before the cast, format-1 `@param` uniform existence. No truncation-to-
  overflow path found.
- Extreme scale/history/feedback targets: non-absolute factor to ~3.4e38 and
  absolute 65536² are admitted, but the planner clamps axis size, computes
  bytes in `long long`, and the custom-chain budget is checked before target
  allocation — no overflow; the gap is only the LUT/source omission
  (finding 5).
- SHA-256 core: explicit big-endian assembly/padding, byte-wise block loads
  (no alignment/aliasing UB), known-answer tests; the format is text, so no
  struct-layout/endianness serialization risk beyond float text. 128-bit
  truncation of cache/path names is intentional and not a practical issue.
- Bundle-file lexical traversal (absolute/`..`/format-2 `/`) refused;
  published value strict (exact target, exactly 32 lowercase hex); writer
  truncation/sizing semantics correct for parser-produced manifests
  including `cap=0`/NULL; deps line/path caps and NUL rejection; error
  strings cannot contain newline/ESC, so no log injection via `err`.
- CI genuinely runs bundle+front+core+static suites with ASan/UBSan and the
  built-in env set; all 26 bind kinds present in round-trip with a
  completeness assert; strict table pins unknown item, missing/bad
  singletons, duplicate `needs`, needs-vs-variants, variant rules, scale
  rules, CR/control bytes, param key/range, unknown LUT/param binds,
  pass-output causality, feedback/history depth, stray/missing bind
  argument, slash/`..` files, out-of-order passes; unknown format →
  UNSUPPORTED with exact message; C11 compile with exact-text round-trip.
- Atomic publish via temp dir + rename and deps empty/bad handling in lookup
  are correct as far as they go; the gap is existence/freshness treated as
  integrity (finding 3).

## Gaps

Static review plus host probes of parser acceptance/writer behaviour against
the base header (ASan/UBSan); no device run, no crafted bundle loaded through
the real hook/runner, no comma-decimal locale available on the review VM so
finding 7 is by code reading, dedupe by prior report text. Android
SurfaceFlinger consumer is design/planned at this base, not present.
