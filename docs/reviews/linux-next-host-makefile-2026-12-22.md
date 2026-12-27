# Adversarial review: `nano/test/host/Makefile`

Queue base `373eaef6` (528 lines). At current
`linux-next` tip `3f3bc53d` the file is 534 lines
(+7/-1: a headless comment rewording, and
`firmware_emulators_test` / `firmware_externalpads_test`
joining `HL_TESTS` with their `hl_extra_` objects).
Every finding below stands at tip. Review only; no
fixes.

Evidence: full read of the file at base and the tip
diff, its consumers (`tests/run.sh`,
`.github/workflows/host-tests.yml`), the fragments it
includes (`compat/compat.mk`, `compat/stubs/stubs.mk`,
`archive/archive.mk`, in part), `nano/build/sources.txt`
and `unit-closure.txt` shapes (117 programs, 94 with
no outside header), `nano/cmake/features.d/*.cmake`,
and the `headless/tests/` directory listing (33
`*_test.cpp`, matching `HL_TESTS` plus the conditional
`drm_host_test` at base). The local checkout tripped
an execution-risk notice and relay resources were red
(tiny jobs only, image build running), so the file was
read as plain text through the relay and no target was
built or run here; the make-semantics claims were
probe-verified on synthetic makefiles of my own
(empty `filter` selection, prerequisite removal not
relinking, `sed` with no file reading stdin).
Deduped against PR #160: the `nano/build/sources.txt`
review already filed this Makefile's awk never
recognising a section header (`SRC_core`/`SRC_host`/
`SRC_dropped_linux` always empty here, `syntax-core`
passing over 0 files, `headless` always SKIP, unknown
and duplicate sections, space-stripping in paths) —
cited where it interacts, not re-raised; the
`stubgen/gen.py`, `glstub/glue.c`, `DrmHost.cpp` and
`test_nano_cmake.py` reviews' findings about the
generated stubs and headless link are likewise not
repeated.

Verdict: the shape is right — one out-of-tree host
build reading the same `sources.txt` partition and
generated closure the other builds read, a guard
class per goal, header probes that SKIP instead of
failing, sanitized unit and headless-0 programs run
with exact totals, feature files left out of
nano-headless and stubbed the way CMake leaves them
out. The weaknesses are identity and staleness: what
was selected, what data it ran against, and whether
the binary on disk is the one the current lists
describe are all taken on trust.

## Medium-high

1. **An empty selection is a pass.** `PROGRAMS` is
   intersected with `UNIT_PROGRAMS` by `filter`
   (`:106-111`) with no check that anything matched:
   `make check-unit-0 PROGRAMS=Typo_test` selects
   nothing, `UNIT_RUN` loops over nothing, prints
   `0 tests, 0 failed, in 0 programs` and exits 0
   (probe-verified shape). `PROGRAMS="Foo_test
   Typo_test"` silently drops the typo. The same
   zero is reachable without `PROGRAMS`: an empty or
   truncated `unit-closure.txt` (the awk at `:98-102`
   skips every line with `NF < 3` silently, so a
   closure written with spaces instead of tabs parses
   as zero programs), and in `check-unit` when every
   header probe fails — including when the probes fail
   because `$(CXX)` is broken or absent, which is
   indistinguishable from missing headers
   (`have_header`, `:159`, is a bare preprocessor run
   whose failure is read as "header missing"). A
   program that runs and prints `0 tests, 0 failed`
   is likewise counted and passed; neither runner
   (`UNIT_RUN` `:196-218`, check-headless-0
   `:501-515`) has a per-program or total floor, and
   both take the *last* summary-shaped line in the
   log as the program's totals.

2. **`NANO_DATA` is trusted by non-emptiness, not by
   existence.** `UNIT_NODATA` (`:113-114`) is empty
   whenever `NANO_DATA_ABS` is non-empty, and
   `abspath` of a nonexistent path is non-empty, so
   `NANO_DATA=/typo` (or a file, or the wrong tree)
   makes the six `@ps3xmb` / two `@nano_esde_themes`
   programs runnable instead of skipped, and
   `UNIT_DATA_SETUP` (`:189-195`) then quietly copies
   nothing for the missing folders (`[ -d ... ]`
   guards). They run against a data tree without the
   assets they named, and pass or fail for reasons
   unrelated to the code. The default is the same
   shape one step removed: a stale
   `work/nano-composed` is picked up by `wildcard`
   (`:70`) however old it is, and because nano/'s
   files are overlaid on the linked base files, an
   asset deleted from nano/ still appears from the
   stale compose. Relatedly, a failure in the first
   half of `UNIT_DATA_SETUP` (`rm`/`mkdir`/`cp -R`
   fixtures) does not stop the run: `UNIT_RUN`
   separates setup from the loop with `;` (`:197`),
   so the programs run against a partial or previous
   data tree and their verdicts are reported as this
   run's. (The asset-copy failures inside the `for`
   loop do `exit 1`; the fixture copy does not.)

3. **check-headless-0's dependency files are included
   at the wrong depths, so platform objects go
   stale.** The `-include` at `:526-528` covers
   `$(HL_O)/obj/*.d`, `obj/*/*/*.d` and
   `obj/*/*/*/*.d` — but not `obj/*/*.d`, which is
   exactly where every `HL_PLATFORM_SRCS` object
   lives (`platform/host/*.o`, `:340-400`), along
   with the `hl_extra_` firmware/host objects. Their
   `-MMD` files are written and never read, so
   editing a header that only a platform TU includes
   (a `Fake*.h`, a seam header) rebuilds nothing:
   the test TU may rebuild and relink, against the
   stale platform object. The unit and headless
   patterns beside it cover their depths correctly,
   which is presumably why this survives. At tip the
   two new `hl_extra_` objects are at the same
   unincluded depth.

4. **The binary on disk is not tied to the current
   lists, flags or compiler.** Make compares
   timestamps of the prerequisites that remain; it
   does not notice prerequisites that left. Removing
   a production file from a program's closure row,
   an `hl_extra_` object, or a feature file joining
   `HEADLESS_LEFT_OUT` therefore does not relink the
   existing binary (probe-verified shape) — it keeps
   running with the removed object linked in, in the
   same `O` every later run reuses. The same holds
   for the recipe identity: no object rule depends on
   this Makefile or the included fragments
   (`compat.mk`, `stubs.mk`, `archive.mk`), so
   editing `UNIT_WARN`/`UNIT_CPPFLAGS`, switching
   `GTEST=standin` to `GTEST=system` (different
   headers, different `main`), or changing `CXX`
   reuses objects compiled the old way and links
   them with the new libraries. `archive.mk` warns
   to use a fresh `O` per compiler; nothing here
   enforces or detects it, and the default `O` is a
   persistent cache directory shared by every
   checkout on the machine, so two checkouts at
   different revisions also share objects whose
   `.d` files name the other checkout's headers.

5. **`lists.mk` is remade at parse time, through one
   fixed temporary name, before any guard.** The
   `-include $(O)/lists.mk` (`:104`) makes every
   goal — `clean`, `list-unit`, a SKIPping heavy
   target — first write into `$(O)` (and re-exec
   make) if the lists are stale; a read-only or
   unwritable `O` fails `clean` before its recipe.
   The recipe writes `$@.new` (`:90-103`) with no
   per-process uniqueness and no lock, so two makes
   sharing an `O` (the default cache, two terminals,
   a parallel `check` beside a manual run) interleave
   truncation and appends on the same `.new` and one
   of them `mv`s the other's half-written lists into
   place, to be included by the next invocation. The
   closure awk in the same recipe validates nothing:
   duplicate program rows append the program twice
   (it runs twice, counted twice) with the second
   row's `:=` silently replacing the first's sources
   and needs, and program/source/needs text is copied
   verbatim into an included makefile, so a closure
   or sources line containing `$(...)`, `:` or `#`
   is make code or a syntax error at parse time, not
   data.

## Medium

6. **The guard class is chosen by goal name, and
   work happens before it.** `GUARD_GOAL` (`:117-118`)
   recognises only the named heavy goals; asking make
   for the file targets directly
   (`make $(O)/headless/nano-headless`,
   `make $(O)/unit/bin/<heavy>_test`) runs
   `host-guard` as `check-unit-0`, the small class,
   while compiling the heavy set. Conversely the
   header probes, `pkg-config`, the `features.d` sed
   and the `lists.mk` remake all run at parse time,
   before the guard the header says runs first
   (`:43-46`); the probes are compiler invocations
   with no `nice`, `prlimit` or timeout
   (`COMPAT_CC_RUN` is not applied), one per header,
   on every invocation that names a heavy goal. And
   if `linux/tools/build_guard.sh` is absent,
   `GUARD` is empty by `wildcard` (`:68`) and every
   target, heavy included, proceeds on compat.mk's
   memory floor alone with one line on stderr —
   a deleted or renamed guard script downgrades the
   whole file silently, where an explicitly wrong
   `GUARD=` at least fails.

7. **`HEADLESS_LEFT_OUT` is a sed dialect over CMake,
   read at parse time for every goal.** The pattern
   (`:277`) recognises one spelling:
   `set(NANO_FEATURE_FILES_<UPPER> <bare words>)` on
   one line. A multi-line `set(`, quoted file names,
   a hyphenated path, a lowercase feature name or a
   `CACHE` argument is silently not left out (the
   file is compiled into nano-headless and not
   stubbed, or `CACHE`/`FORCE` are treated as file
   names to filter and stub). If `features.d/` is
   ever empty or renamed, `$(FEATURES_D)` is empty
   and the `sed` reads make's stdin (probe-verified),
   hanging an interactive invocation and consuming a
   piped one. A left-out name that is not in
   `[core]` is not checked: it filters nothing, and
   as a `HEADLESS_DROPPED` prerequisite (`:308-311`)
   a nonexistent one fails the build with "no rule
   to make target" naming the stub file, while an
   existing-but-not-core one is handed to stubgen as
   a definition source. The same one-dialect shape
   is in the link: `HEADLESS_SRCS` keeps only
   `%.cpp` (`:279`), so a `.c` file joining `[core]`
   or `[host]` is silently omitted from nano-headless
   (none today; `nanosvg_impl.o` and the GL glue are
   hard-coded exceptions), and `dropped-stubs.cpp`
   is generated with a hard-coded `python3` (`:312`)
   where the GL stub rules use `$(PYTHON)`.

8. **The headless-0 lists are hand-maintained against
   nothing.** `HL_TESTS` currently matches the 33
   `*_test.cpp` on disk (with `drm_host_test`
   conditional), and `HL_PLATFORM_SRCS` is a hand
   subset of `[host]` plus core files — but no rule
   or test ties either to the directory or to
   `sources.txt`, so a new `headless/tests/*_test.cpp`
   that nobody adds to `HL_TESTS` is simply never
   built or run, green; a duplicated `HL_TESTS`
   entry overrides its own rule and runs twice. The
   tip diff is the pattern repeating: two new tests
   arrived by hand-editing these lists. Object
   identity is likewise by path alone: an
   `hl_extra_` object shared between tests is built
   once with whichever target-specific `HL_WARN`/
   `HL_CPPFLAGS` the rules attach (`:471-492`), and
   `fake_http_test`'s target-specific
   `NANOCOMPAT_ASAN_LIBS += -lcurl` (`:442`) is a
   property of that one link line, invisible to
   anything else that later links `Http.o`.

9. **Header presence is the whole dependency
   contract.** Probes test preprocessing only, with
   `LIB_CPPFLAGS` (freetype/libdrm) as the only
   package flags (`:156-160`): a header installed
   where its `pkg-config` would point but the
   fallback `-I` does not is reported missing and
   the program SKIPs; a header present without its
   library (or for the wrong architecture) passes
   the probe and fails the link instead of skipping.
   `unit_ldlibs` (`:150-152`) maps exactly the needs
   the closure has today (zlib, openssl, tinyxml2,
   ziparchive, freetype); a program whose closure
   gains e.g. `curl/curl.h` or `png.h` probes fine
   and links without `-lcurl`/`-lpng`. The headless
   link's libraries are a hard-coded list
   (`:288`) with no corresponding probe at all, so
   `HEADLESS_MISSING` can be empty while
   `-ltinyxml2 -lcurl -lssl ...` cannot link.
   `GTEST` is the same shape in miniature: any value
   other than exactly `system` — a typo included —
   silently selects the stand-in (`:141-147`).

10. **Paths are assumed absolute, space-free and
    exclusively owned.** A relative `O` builds, then
    breaks at run time: both runners `cd` into the
    output tree and then execute `$(UNIT_O)/bin/<t>`
    / `$(HL_O)/bin/<t>` and export
    `NANO_TEST_FIXTURES=$(UNIT_DATA)/...` as paths
    relative to the original directory (`:183-184`,
    `:202`, `:506-507`). An `O` (or `HOME`, or
    checkout path) containing spaces breaks the
    unquoted expansions throughout, starting with
    `rm -rf $(UNIT_DATA)` in the data setup.
    `clean` guards only empty and `/` (`:523`), so
    `O=.` or `O=$HOME` deletes `./unit`, `./syntax`,
    `./headless`, `./headless0` and `./lists.mk`
    wherever that points; it also leaves compat's
    and archive's trees behind (only compat's is
    documented), so a "clean" rebuild can still link
    stale archive objects. Nothing locks `O` against
    a second make: the data setup's `rm -rf` and the
    shared log/tmp/run directories race any
    concurrent run in the same `O`, and `check`
    itself does not declare `.NOTPARALLEL`, so
    `make -j check` runs compat, stubs, unit and
    headless-0 compiles and test programs
    concurrently under a guard and per-compile
    `prlimit` that were sized for `-j1` (`:20`).

11. **Warning and language identity differ per
    target for the same files.** Unit programs build
    `-Wall -Werror` with the GCC suppressions
    (`:136`), syntax-core `-Wall -Werror`
    (`:261`), headless core/host objects `-Wall`
    without `-Werror` (`:296`, `:315`), headless-0
    `-Wall -Wextra -Werror` (`:437`) with per-object
    downgrades to `UNIT_WARN` for core files pulled
    in (`:471-489`). A warning in a `[core]` file is
    therefore an error in one target, invisible in
    the nano-headless build CI plays scenarios on,
    and the suppressions list is the only record of
    which. Everything is `gnu++17`/`gnu11` here
    (`:135`, compat's `COMPAT_CSTD`), matching
    CMake's stated standard today, with nothing
    tying the two if either moves.

## Medium-low

12. `TEST_ARGS` is expanded unquoted into every test
    program's shell line (`:202`, `:507`): arguments
    with spaces split, globs expand in the run
    directory, and a `;` in the value is shell. It is
    the caller's own variable, but `tests/run.sh`
    forwarding a user's filter through it would
    inherit the shape. The asset folders in the data
    tree are symlinks into `NANO_DATA` (`cp -Rs`,
    `:192`) while fixtures are real copies, so a test
    that writes into an asset folder writes into the
    composed tree; the comment notes no test reads
    them through `ReadFileToString` today, and
    nothing checks the write side. `list-unit` and
    `clean` still pay the parse-time probes, sed and
    lists remake, and `list-unit` reports
    `check-unit-0` for asset-only programs that will
    in fact skip without `NANO_DATA`.

## Cleared

The guard ordering for the named goals (order-only
`host-guard`/`compat-guard` on every compile and link
rule), the SKIP-instead-of-fail intent for missing
headers and stubs, the data-tree layout matching
Soong's `data` install, the `--wrap` set shared
between nano-headless and check-headless-0, and
`HL_TESTS` matching the tests on disk at base and
tip all check out. `check` accumulating prerequisites
from compat.mk and stubs.mk is deliberate and works.

## Gaps

Static review only: the local checkout tripped an
execution-risk notice and relay resources were red
(tiny jobs only), so no target was built or run and
the file was read as plain text through the relay at
base, with the tip assessed by diff. Make-semantics
claims (empty selection, prerequisite removal,
`sed` stdin) were probe-verified on synthetic
makefiles, not this one; the stale-object and
`.d`-depth claims are by construction from the
patterns and object paths. Whether CI's fresh `O`
per job masks the staleness findings there is
assessed from `tests/run.sh` passing its own output
tree, not observed. The included fragments were read
only where this file depends on them; their own
findings belong to their queue entries.
