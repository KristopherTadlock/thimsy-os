# Adversarial review: `nano/test/unit/ShadeCompile_test.cpp`

Reviewed at queue base `373eaef6` (1,111 lines, 41 tests) against its subject
`nano/shade/ShadeCompile.h` (1,054 lines). Current linux-next `5567085d` grows the test
+140 lines (six new `ShadeCompileValues` tests) and the header substantially
(+224/−63, plus a new `ShadeFileIo.h`); none of the new tests is named for the
ordering, failure-injection, or parser-identity gaps below, which are stated at base.
PR #164 (`af0ddc04`) does not touch the test or its subject. Review only; no fixes.

Run evidence: standalone host build of the shipped test + header with the repo gtest
stand-in, ASan+UBSan, **41/41 passed**. Five single mutations of the header were each
rebuilt and run: all five stayed green (below). Parser edges probe-verified with a
small program including the shipped header.

Deduped against prior PR #160 reviews, cited not re-raised: ShadeBundle (lookup
reuses on deps/stat identity without content hashing; manifest parsing re-implemented
by line-scraping in `ShadeCompile.h`), GlobalShaderModel (override format/locale
behaviour underneath `overrideMigrateText`), shade runner_test, and the platform
suite `nano/platform/linux/tests/shader_compile_test.cpp` (301 lines), which covers
the real Linux `ShadeIo`, job-file write, result-id matching, and session timeout —
the seams this suite fakes.

## Verdict

One of the stronger unit suites in the tree: exact argument lists, an exact
lookup-refusal matrix with reason strings, compiler-line invalidation, exit/status
agreement, override migration identity (another preset's values never migrate),
stale-result suppression, roots re-resolved per compile, job-id wraparound past
11.6 days of uptime, and driver moments read from key pairs. It is genuinely wired:
`unit-closure.txt` lists it with no outside libraries (host Makefile `check-unit-0`),
CMake `NANO_BUILD_TESTS` builds it as a CTest program, and CI runs both the C++
suites and the CMake configure+ctest. False confidence concentrates in what the
fake cannot express: **ordering, failure, and identity edges** — several load-bearing
behaviours can be deleted or inverted with all 41 tests green.

## Medium-high

1. **Ordering claims are unassertable; the fake has no event log.** `FakeIo`
   (`ShadeCompile_test.cpp:28-105`) records final file/property state only — no
   sequence of writes, removals, spawns, or property sets. The test named
   `TheSavedValuesAreInPlaceBeforeTheBundleIsPublished` (`:375`) asserts only final
   state, and the header's contract is explicitly temporal (values in
   `.shader_params` *before* the bundle key is published so the runner adopts both
   together, `ShadeCompile.h:684-686, 793-794`; `writeValues` writes values before
   the owner name so a stop between them fails safe, `:807-812`). Mutation-verified:
   swapping `applyOverrides` and `publishKey` in `reuse()` passes 41/41. The same
   blindness covers meta/target written before publish, error file cleared vs
   compile key set, status file removed before spawn, and `forgetPresetFiles`
   before a waiting compile starts (asserted only as absence at observation points).
2. **Four more load-bearing behaviours are deletable, mutation-verified 41/41 each:**
   the `mtimeNs` comparison in `lookup()` (`ShadeCompile.h:285` — the changed-file
   cases vary size and ctime, never mtime alone, so FAT-resolution edit detection
   rests on the unproven-window test only); `j.binary = binary` in `linuxJob()`
   (`:521` — the test passes the binary and never asserts it); the launcher's
   propagation of `cfg_.builtinDir/panelW/panelH` into the spawned job
   (`:758-760` — `config()` never sets them, so built-in-dir/panel reach shaderc
   only via the pure `jobText`/`linuxJob` tests, never end to end); and the
   `if (!running_) return;` guard in `ended()` (`:674` — a double/spurious end,
   e.g. poll and callback both firing, is never driven).
3. **No failure injection anywhere.** `FakeIo::writeFile` fails only for a
   `.params` write whose folder was never made (`:64-70`); `removeFile`,
   `setProperty`, and `makeDir` cannot fail; `statFile`/`readFile` cannot disagree
   (one map), and `nonRegular` expresses exists-but-not-a-file for exactly one
   branch. Untested as a result: `ended()` with exit 0 but no index key, or a key
   whose manifest cannot publish — the "finished without a bundle" branch
   (`:690-697`) has no test at all; `lookup()`'s manifest stat-ok/read-fails and
   "no deps" branches (`:262-276`); `applyOverrides` owner-file-exists-unreadable,
   values missing/empty, and meta-missing-leaves-values branches (`:837-855`);
   a failed override write after `makeDir` (owner name still written); a failed
   meta/values/error write followed by a successful publish. The suite proves the
   policy on a filesystem that never says no.
4. **Parser identity edges accept what the writers never produce (probe-verified).**
   `jobParse` and `resultParse` both accept id 0 (`ShadeCompile.h:467-516, 553-566`)
   although `jobId` is careful never to mint it — a job file or result with id 0 is
   vouched for by the session-side parser. Duplicate manifest lines are untested and
   resolve silently: a second `target` line wins, a bad `target` followed by a good
   one parses (`manifestTarget`, `:304-327`), and the first `compiler` line wins
   (`manifestCompiler`, `:220-233`) — a bundle whose manifest was appended to rather
   than rewritten can change target/compiler identity with no test noticing.
   `jobParse` duplicate `id`/`builtin-dir`/`panel` lines (only duplicate `preset`
   is tested), exactly-16 roots (only 17-refused), panel at the 16384 bound, CRLF
   job text (refused as "bad id", probe-verified — fine if intended, unpinned), and
   NUL/length-boundary paths are likewise unpinned.

## Medium

- **Lookup matrix holes:** a deps file with good lines then a trailing bad line
  (the `bad` flag after `lines > 0`, `:279-295` — only first-line-bad and empty are
  tested); duplicate dep entries; index text with CRLF/trailing space/leading space
  (`indexKey` trimming, `:209-216`, only `\n` exercised); a valid key whose manifest
  is a folder; deps proven for a preset that is not itself in the dep list.
- **`interpret` edges:** exit code 3 (or negative/128+) with a `compile_fail`
  status falls to the generic "ended with N and no matching status" text
  (probe-verified) — untested, as are exit 1 with an `ok` status (disagreement is
  tested only from exit 0), status `ok\r\n` / `ok` with no newline / `ok extra`,
  and `capText_` with no newline in the first 4 KB (cuts mid-line, possibly
  mid-UTF-8; the long-status test uses short lines only, `:359-366`).
- **Driver same-tick composition:** `tick()` collects an end *then* acts on key
  changes (`:1003-1025`), but no test changes keys in the tick that collects the
  end; `picked()` while a compile runs (consumed next tick as a pending
  PresetPicked) is untested; `shown()` with a failure status but missing/unreadable
  error file, and a stale error file under an `ok`/`compiling` status, are untested;
  `ends_` increments even when `ended()` drops the result (turned off meanwhile).
- **Moment composition:** `momentBetween` precedence when several keys change at
  once is sampled (preset+target) but not custom-type+preset, off→on with a new
  preset, or enable values other than `"0"`/`"1"`; TargetChanged during a running
  compile (republishes the old bundle under the new target while the new preset
  compiles) and disable-then-reenable before a compile ends (the end then
  publishes) are both undriven.
- **Fake fidelity:** `canonical()` is identity-or-link-table — no `..`, symlinked
  directory components, or case folding, so roots dedupe/cap (`:750-754`, the
  16-root launcher cap itself untested) is proven only for exact strings;
  `pollEnd` has no job identity (id matching lives in the platform suite, cited
  above); `spawn` cannot re-enter `ended()` synchronously; properties have no
  91-byte store limit (only `resultValue` length is asserted).
- **No count floor:** nothing pins 41 tests for this program (CMake `add_test`
  inherits the environment, `GTEST_FILTER` included, `nano/CMakeLists.txt:677-686`);
  deleting tests, or the closure line's program, shrinks coverage green — the
  closure/file agreement itself is guarded by the nano-cmake suite (cited, not
  re-raised).

## Medium-low / low

- `shadercArgs` panel with only one dimension (silently omitted), negative panel,
  `memoryMb` 0; `jobText` with >16 roots (written happily, refused by the session),
  relative/newline `builtinDir`, id 0 or 10-digit id written verbatim.
- `firstLine` invalid UTF-8 lead bytes and a cut exactly at a tab/space run;
  `overrideMigrateText` duplicate ids in meta, duplicate keys in values, malformed
  meta lines among good ones.
- `lastWhy()` after a reuse is asserted once (compiler test); after failure paths
  it keeps the compile's reason — unpinned either way.
- Several tests assert through `io.props[...]` map insertion, so a property never
  set reads as `""` — "cleared" and "never published" are indistinguishable in the
  off/failure assertions.

## Checked / cleared

Exact shaderc argument order incl. optional status/builtin/panel; memory-limit
boundary at 1.5 GiB; lookup reuse and refusal reasons (no index, non-key index,
evicted bundle, size/ctime change, gone include, bad/empty deps, FAT 2 s
unproven window at the exact boundary); compiler-line invalidation and the
unknown-compiler exemption; manifest target/origin refusal incl. `menu` origin;
exit/status agreement and disagreement, died-process reasons, error-text caps;
cached publish (meta/target/error clearing), override apply/bad-file/folder cases,
one-time migration incl. another preset's values and the nothing-differs case;
compile-then-publish, saved values after compile, new-compiler recompile once;
roots re-resolution and `setRoots`; failure clearing and messages; spawn failure;
gone preset; canonical preset lookup; Apply-To republish incl. nothing-published;
one-compile-at-a-time with stale result suppressed; meta removal on pick during
compile and on reuse without param_meta; off clearing incl. mid-compile; Linux
job text/parse refusals, job-id wraparound, session-fixed cache/limits, result
round-trip; driver moments, boot→compile→collect→Apply-To→off, same-preset pick,
failure first line, UTF-8-safe line cut. CI wiring traced above; platform suite
covers the real Linux io.

## Refactors, leverage order

1. Give `FakeIo` an ordered event log (writes/removals/property sets/spawns with
   sequence numbers) and assert the two temporal contracts (values before bundle
   key; values before owner name) plus status-removed-before-spawn.
2. Add failure knobs to `FakeIo` (write/remove/stat-vs-read divergence per path)
   and drive the no-bundle-after-ok branch and the `applyOverrides` refusal
   branches; assert `linuxJob` binary/builtin/panel and launcher builtin/panel
   propagation; isolate an mtime-only dep change; drive a double `ended()`.
3. Pin parser identity: refuse id 0 in both parsers (or pin acceptance as
   intended), duplicate manifest target/compiler lines, duplicate job lines,
   exactly-16 roots, CRLF job text.
4. Same-tick end+moment and picked-while-running driver cases; a per-program
   test-count floor with `GTEST_FILTER` scrubbed in the CMake registration.

## Gaps

Static review + standalone sanitized run + five mutations + parser probes at base;
no device, session, or real shaderc run; tip (`5567085d`) delta assessed from the
diff's test names/stat only, findings not re-verified at tip; dedupe by prior
report text.
