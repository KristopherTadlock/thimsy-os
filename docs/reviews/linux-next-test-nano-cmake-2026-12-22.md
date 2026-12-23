# Adversarial review: `tools/nano-tree/tests/test_nano_cmake.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,153 lines, 53 tests). Byte-identical at
current linux-next `5567085d` and on PR #164 (`af0ddc04`), so findings stand
at tip and survive #164. Evidence: static review of the test and its subjects
(`nano/CMakeLists.txt`, `nano/cmake/*.cmake` + `features.d`, libthimsy and
thimsy-{session,padd,stage} CMakeLists, the five Buildroot recipes and
`deps.d`, design C.2, the include census, host Makefiles); the suite run at
base (53/53 pass, 0.5 s); ~120 single mutations in a scratch copy, of which
~104 stayed green and 18 were caught; lexer/mirror probes against real CMake
3.28.3 (`cmake -P`, policy 3.16). CI wiring traced: `tests/run.sh nano`
(unittest discover, no count floor) runs this file, and
`.github/workflows/host-tests.yml:83-88` does configure+build+ctest nano's
CMake — but exactly one configuration (linux, MEDIA/PDF/AIRPLANE/RESET_RADIOS
ON, REQUIRE_IMAGE_LIBS/BUILD_TESTS ON, AC3/ARCHIVE/OTACHECK/WERROR OFF).
Never configured in any workflow: host/all/none platforms, ARCHIVE or AC3 ON,
scrape OFF, WERROR ON, tests OFF (the recipe configuration), and the
libthimsy/session/padd/stage CMake projects (built in CI only via Makefiles).
Deduped, cited not re-raised: the main review's CI findings (daemon
CMakeLists written-not-run, silent skips, stale "no CMake" comments — the
header premise at `:1-4` is one of those); census/unit-closure staleness,
byte-compared by `test_nano_sources.py:195-199` in the same nano mode;
Android.bp source-list hygiene (its own review).

## Verdict

Strong exactly where it compares two independently written lists: the
sources/Android.bp regex mirrors against `sources.py`/`androidbp.py` on real
and crafted inputs, wrap lists against C.2 + Makefile + `linker-wraps.txt`,
feature files against [core], fragment inventory/phase shape. Weak wherever
it would need to evaluate CMake/make semantics: it lexes without control
flow, reads first occurrences where CMake/make take the last, mirrors module
logic in Python instead of checking it, and asserts feature ON-paths and the
four non-nano CMake projects only as declarations/substrings. The image's
actual feature configuration can change or break with this test — and CI —
fully green.

## High

### 1. `deps.d/*.mk` recipe options are completely unread; recipe reading is first-occurrence where CMake takes the last
`recipe_conf_opts` (`:418-430`) reads only `linux/package/<pkg>/<pkg>.mk`.
The five `thimsy-nano/deps.d/` fragments that turn features on in the image
(MEDIA, PDF, ARCHIVE, AIRPLANE/RESET_RADIOS, libavif) are invisible:
mutation-verified green for a `-DNANO_WITH_MEDAI=ON` typo, AIRPLANE ON→OFF
(feature silently off in the image), and dropping `thimsy-ziparchive` from
archive's dependencies. Compounding: `test_recipe_options_exist` (`:968`)
builds its option set from `nano/CMakeLists.txt` alone, which does not
declare AIRPLANE/RESET_RADIOS/OTACHECK (fragment `option()`s); the
fragment-merged view exists (`:874`) but is not used there, so reading
deps.d naively would false-fail. And `out.setdefault` (`:428`) keeps the
first `-D` of each name while the recipe itself notes CMake takes the last:
appending `THIMSY_NANO_CONF_OPTS += -DNANO_WITH_AC3=ON` (GPL liba52 into the
image) or a trailing `THIMSY_NANO_CONF_OPTS =` (all options lost) both stay
green, as does flipping the scrape `else` arm so both arms pass ON. The same
inversion runs through the other readers: `cmake_set` first-match (`:194`)
— a later `set(CMAKE_CXX_STANDARD 20)` or second `set(NANO_STUBGEN_FROM …)`
without `${NANO_LEFT_OUT}` is green; `cmake_options` last-match (`:206`) vs
CMake `option()`/cache first-wins — WERROR flipped ON behind a trailing dummy
`option(NANO_WERROR … OFF)` is green, and a plain `set(NANO_WITH_X ON)`
shadowing an `option(… OFF)` is invisible; `make_var` first-match with `+=`
unmatched (`:410`) — EOF redefinitions of `HEADLESS_WRAP`, `GCC_SUPPRESS`,
`COMPAT_SRCS`, `LIB_NAMES` all green.

### 2. No conditional evaluation: dead branches and duplicates count as real
The lexer flattens everything; `cmake_targets` (`:217`) is a last-wins dict
with no branch or scope awareness. Mutation-verified green: wrapping
`add_executable(thimsy-nano …)` or `add_library(nano_core …)` in `if(FALSE)`;
a duplicate `add_library(nano_core STATIC)` (CMake configure error); swapping
the platform mapping so `host` sets `NANO_BUILD_LINUX` (`:964` checks only the
value list and default); platform-validation and MEDIA+host refusals demoted
FATAL→STATUS; the WERROR `-Werror`-removal inverted. Target sources are
mostly unchecked: `set(_core "")` (nano_core compiles nothing), the rescue
executable built from `main_linux.cpp`, headless dropping `${_host_gl}` —
green (CI's linux build catches some of these; host/rescue-source ones it
does not). `cmake_set` likewise returns the first `set()` inside a function
body or `if/else` branch; today no checked variable is set twice or
conditionally, so this is latent, but the idiomatic `if(NOT DEFINED …)`
wrapper would silently stale every value read through it.

### 3. Feature ON-paths asserted only as declarations; ARCHIVE and AC3 ON are configured nowhere
`Features` (`:850-961`) checks switch names, OFF defaults, feature files ∈
[core], fragment phase shape — never what ON does. Every ON-path mutation
stayed green: ac3 dropping the `nano_a52` link and its AC3+MEDIA conflict
fatal; archive dropping the `lzma_sdk` link / a pkg-config name typo; media
dropping the `swresample` link and the `NANO_MEDIA_FFMPEG` define; pdf
dropping the `NANO_FEATURE_ARCHIVE_RAR` define and libarchive link; otacheck
ON-refusal demoted; an airplane define-name typo; `features.cmake` dropping
`add_compile_definitions(${NANO_FEATURE_DEFINES})` entirely, or never setting
the phase to `"link"` (no feature ever links). CI covers media/pdf/airplane/
reset ON; archive and ac3 link phases have zero coverage anywhere. The
fragment `nano_bp_list` calls are also unscanned — the bp-reader comparison
(`:740`) reads only `nano/CMakeLists.txt` calls, so ac3's liba52
srcs/cflags/local_include_dirs reads are compared against `androidbp.py` only
where `test_bp_reader_on_other_lists` happens to list them (srcs and
local_include_dirs yes, cflags no).

### 4. The `.cmake` module logic is mirrored, not checked — only its regexes are extracted
`SourcesMirror`/`BpMirror` re-implement the algorithms in Python using
regexes read from the files, so logic edits that keep the regexes are
invisible. Mutation-verified green: sources.cmake's fragment glob emptied
(sources.d ignored), duplicate-in-section check disabled, unknown-section
fatal demoted, closure srcs/needs fields swapped, `nano_sources_require_files`
existence check disabled, androidbp_flags returning `""` instead of
`${_result}`, deps.cmake's REQUIRED fatal removed / pkg-config branch
disabled / tinyxml2 fallback dropped, stubgen DEPENDS archives dropped (stale
stubs) / `--from` args dropped, run_nm's demangle `-C` dropped, unit_data's
fixture copy dropped. CI's one linux build exercises most of these once; the
host-only paths (glstub generation) and all error paths run nowhere.

### 5. session/padd/stage/libthimsy CMake: substring presence only
`test_session_and_padd` (`:1002`) checks `THIMSY_BUILD_TESTS` exists, three
substrings, and session's install line. Green mutations: deleting
`src/core/Supervisor.cpp` / `StageCore.cpp` from source lists, breaking
session's module glob (`*.cpp`→`*.cxx`), padd's glob dropping `src/io/`,
padd's install destination BINDIR→LIBEXECDIR, stage's install deleted,
`THIMSY_BUILD_TESTS` default ON in all three. libthimsy (`:1084`): readfile
install dropped, headers `install(DIRECTORY …)` dropped, `THIMSY_INSTALL`
default inverted, source path `src/`→`elsewhere/` (basename-only compare,
`:1116`), test list emptied, `-Werror` dropped — green. Recipe side equally
thin: dropping session's `libthimsy` dependency, a wrong
`-DTHIMSY_NANO_DIR` path, session's unpack list dropping a header its CMake
requires, nano `LICENSE_FILES` naming a nonexistent file. The three-way
agreement Config.in selects ↔ recipe DEPENDENCIES ↔ `nano_dep … REQUIRED` is
unchecked: dropping `select BR2_PACKAGE_WEBP_DEMUX`, or the ALSA select+dep,
is green (the image configure then fails). (That these projects are never
CMake-configured in CI is the main review's finding, cited above; this is
what the static test does and doesn't add.)

## Medium

### 6. Install/link/compile assertions are membership, not exact
`test_installs` (`:630`) takes `args[1]` only: `install(TARGETS thimsy-nano
nano_core …)` is green (extra target invisible), and the destination check is
"`${CMAKE_INSTALL_BINDIR}` somewhere in args" (RUNTIME→LIBDIR with a decoy
LIBRARY BINDIR is green). Links: dropping `nano::alsa` from platform_linux or
scrape's curl/ssl/crypto/zlib is green; core links are read from the first
`target_link_libraries(nano_core)` only (`:928`). Compile: `nano_flags` /
`nano_scrape_flags` dropping `${NANO_BP_CFLAGS}` is green (`test_c2_flags`
checks bp contents and substrings, never application); bp call-site swaps
(cflags read from the scrape module, local_include_dirs read as cflags) are
green; image-format library swap (JPEG→gif), a dropped `NANOCOMPAT_NO_<fmt>`
define, REQUIRE_IMAGE_LIBS fatal demoted — green. Defaults unchecked: scrape
OFF, BUILD_TESTS ON, UNIT_SANITIZE OFF, USE_SYSTEM_GTEST OFF, LTO ON, C
standard/REQUIRED changes. Unit tests: sanitize flags dropped, the loop's
`add_test` commented out, TMPDIR/ASAN env values wrong, and
`nano_unit_header_dep`'s mapping itself — swapping zlib↔crypto return values
is green (only header *names* having rules is checked, `:1124`; the Makefile
side is four `-l` substrings).

### 7. Skip paths and no count floor
Renaming `nano/CMakeLists.txt` gives 49 skipped, 4 run, OK (`HAVE`, `:56`,
`:440`); deleting all five `Features` methods gives 48 run, OK. `Libthimsy`
(`:1084`) has no skip — loud if libthimsy vanishes (good), but it also
runs/passes when nano is gone, contributing to the green. The linker-wraps
skip (`:810`) is dead/misleading: deleting the file errors in
`test_every_wrapped_symbol…` (unconditional read) with 1 error + 1 skip, so
that path is covered, just not by the test that claims to skip.

### 8. Census consumption is silent-default; design C.2 parsing is a floor
Staleness is well covered by the sibling test (above), but this file reads
the census with `census["sources"].get(p, {}).get("needs", {})` (`:933`):
renaming a core source's census entry makes its library needs silently
unchecked. Only [core]/[drm] are iterated; `conditional` includes are ignored
for liba52 reachability (`:942`); the include-order check (`:819`) verifies
only the census prefix and a `_core_includes` substring — reversing the
local-include-dirs tail is green. `test_c2_targets_exist` (`:611`) is
first-column backticks with a `>= 9` floor: deleting the `nano_glstub` row
(12→11) and gutting nano_core's Links column are green; Kind/Sources columns
are never parsed (kinds are hard-coded at `:618`, and only STATIC-ness of 7
libraries + exe-ness of 3 — rescue/pad-shell kinds unchecked). The flags
check splits on literal `Flags:`/`Feature switches` and its `-[DOWf]…` regex
misses `-std=gnu++17`; it checks doc flags ⊆ Android.bp, never that CMake
applies them.

### 9. Lexer and regex-dialect gaps, mostly silent-pass
Verified against CMake 3.28.3. `cmake_regex` (`:225-230`) refuses
`\d\s\w\b`, `(?`, `{n}`, but not lazy/possessive quantifiers (`a+?`, `a++`:
Python accepts, CMake fails to compile — a PCRE-minded regex edit passes the
mirror and breaks configure), `\1`/`\x41`/`\A`/`\f` (Python meaning, CMake
literal), `a{,2}`, or class escapes `[a\-z]` / `[\]]` (different classes in
the two dialects); conversely `\\d`, `[(?]`, `a\{1\}` are false refusals.
Bracket arguments are unhandled (`:120-191`): `set(A [[a b]] c)` lexes as
`['A','[[a','b]]','c']`, and a bracket-arg regex — the idiomatic way to write
one — becomes a token including brackets that `cmake_regex` compiles as a
nested character class; bracket comments inside arguments raise
"unterminated" (loud). Unquoted escapes are verbatim: `a\ b` splits, `a\(b`
raises, unquoted `x\;y` stays `x\;y` where CMake's list is `x;y`, and
`set(X a;b)` / `set(X "a;b")` both read as `['a;b']` where CMake's list is
`['a','b']` — silent where only membership is checked. `file_strings`
(`:233-237`): CR alone is deleted-and-joins in CMake but splits in the
mirror (and `_read`'s universal newlines pre-split a CR-only file, so
mirror+sources.py accept what CMake rejects); a BOM is stripped by
`file(STRINGS … ENCODING UTF-8)` but kept by the mirror (loud false positive,
plausible from a Windows editor). Stray text (`set(A b) garbage`, stray `)`,
`${cmd}(…)`) is silently ignored rather than a parse error. No `[[` occurs in
any lexed file today, and the mirrors are faithful for everything the current
files contain.

## Low

- Closure duplicate programs collapse in the mirror's dict (`:286-307`);
  CMake appends to `_programs` unconditionally and would define
  `nano_unit_<prog>` twice. Generated file, so low.
- BpMirror keeps `""` list elements CMake drops (`:323-333`) — self-catching
  in read lists via the `bp_value` comparison. Mirror-faithful reader bug the
  crafted test doesn't expose: an inline bp list with a trailing comment
  (`cflags: ["-O2"], // x`) fails `LIST_INLINE_END` in both mirror and CMake,
  so the reader swallows following properties; the crafted layout (`:761`)
  places only an empty list after such a line.
- Version/variable checks are denylist + scope-blind (`:1020`, `:1059`):
  exactly 3.16 is declared, but newer-feature detection is three substrings
  (also false-positiving on comments); "defined" means set/option/list/file
  anywhere in any branch or function, dynamic `${NANO_FEATURE_FILES_${_f}}`
  and non-NANO variables unchecked, session/padd/libthimsy files unchecked.
  Balanced-blocks checks opener/closer pairing only (else/elseif placement,
  `endif()` args unchecked).
- `test_no_identity_escapes…` (`:1036`) flags `\<newline>` continuation in a
  quoted string, which CMake and `_unescape_quoted` both handle, and scans
  trailing comments as if quoted args — loud false positives.
- Mirror pattern-shape assumptions: `BpMirror.strings` uses `findall`, so
  editing `NANO_BP_RE_STRING` to a capturing form makes the mirror return
  group text where CMake `MATCHALL` returns whole matches (loud via the
  comparison); an unquoted regex containing a space truncates at
  `cmake_set(…)[0]`.

## Checked / cleared

- Sources/bp regexes and section lists: path regex allowing `;`, bp NAME
  regex breakage, feature file not in [core], fragment option default ON —
  all caught. Crafted-list verdict parity vs `sources.py`/`androidbp.py` is
  genuinely strong, and the mirrors match `sources.cmake` /
  `androidbp_flags.cmake` verdicts on unknown/duplicate sections, hand-section
  fragment restriction, duplicate paths across fragments, absolute/`..` paths,
  first-module-wins, map-stack path joining, indent-matched list close,
  `//` comment cutting, `<SEMI>/<BS>/<LB>/<RB>` round-trip and `;`-refusal,
  missing module vs missing property.
- Wrap lists exact vs C.2 + Makefile + `linker-wraps.txt` (dropping `execve`
  or the pad-shell wrap is caught); every wrapped symbol has a `__wrap_` in
  [linux]. `[firmware]` reference, main `.mk` option typo, nano install-target
  deletion, libthimsy export namespace, session install rename, rescue
  link-group removal, thimsy-nano exe→library — caught.
- Feature fragment inventory/phase shape, AC3 file placement (ARCHIVE ≠
  OTACHECK), GCC suppressions vs Makefile (first assignment), compat/stub
  glob stems vs `.mk` lists, closure program set vs [test-unit], the
  identity-escape scan.
- Lexer fidelity for current files: command-name case, nested parens and
  genex splitting exactly as CMake, quoted parens/semicolons/`#`, line and
  top-level bracket comments, empty quoted args, adjacent `"a"b`, all allowed
  quoted escapes; regex values extracted match CMake's for every pattern in
  both `.cmake` files. `file(STRINGS)` control-char splitting, CRLF, tab
  preservation, unanchored search semantics.

## Refactors, leverage order

1. Read the recipe as make/CMake see it: include `deps.d/*.mk` in
   `recipe_conf_opts`, last-occurrence wins, and check options against the
   fragment-merged option set. This closes the image-configuration hole
   (finding 1) with the machinery already in the file.
2. Make the readers occurrence- and branch-aware, or fail loudly on the
   shapes they can't model: a second `set()`/`option()`/target definition, a
   definition inside `if/function`, a `make_var` `+=` — error instead of
   silently reading first/last. Same for exact install/link lists
   (all `install(TARGETS …)` args, exact link sets per target).
3. Configure what CI doesn't, at least at configure-only cost: host/all/none
   platforms, ARCHIVE/AC3 ON, scrape/tests OFF, and the four non-nano CMake
   projects (the main review's daemon-CMake point); until then, extend the
   static checks to fragment ON-path link/define/refusal lines and scan
   fragment `nano_bp_list` calls.
4. Count/skip floor for the nano mode (or this file), and make `HAVE` a
   failure under CI rather than a skip.
5. Harden `cmake_regex`'s refusal list (lazy/possessive quantifiers,
   `\1`/`\x`/`\A`, class escapes) and teach the lexer bracket
   arguments/comments; census reads that fail on a missing entry instead of
   defaulting to no needs.

## Gaps

Static review + suite run + mutation sampling (~120 single mutations, not
exhaustive) + lexer probes against CMake 3.28.3; no Buildroot/image build, no
device run, CI behaviour traced from workflow/run.sh text rather than a live
run, dedupe by prior report text.
