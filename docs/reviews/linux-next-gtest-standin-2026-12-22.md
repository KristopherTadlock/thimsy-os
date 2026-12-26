# Adversarial review: `libthimsy/testing/gtest/gtest.h`

Reviewed at queue base `373eaef6` (725 lines). Current `linux-next` tip
`b7f38abd` differs only by `9873735d0`: `try`/`catch` in `TestRunner::Run`
and fixture construction are compiled out under `-fno-exceptions` (the AOSP
build mode), so at tip a throwing test in a no-exceptions TU terminates
instead of failing cleanly — the only available behaviour there, but see
finding 6 for the base. Every other finding stands at tip. Review only; no
fixes.

Provenance: this is not vendored GoogleTest. It is a fresh, MIT-licensed
stand-in written for this repo (header comment, `docs/linux/IMPLEMENTATION.md`
D.1), implementing the subset of the API the host tests use. A second, older
stand-in still lives at `tests/fixtures/nano_gtest/gtest/gtest.h` and is what
several `tests/fixtures/*_test.cpp` programs build against; the main
adversarial review already filed the two-stand-ins divergence as a low, so it
is cited here, not re-counted. Likewise already filed elsewhere and only
cited: skipped tests count in the total and exit 0, an inherited
`GTEST_FILTER` can filter a run to zero green tests, and `DISABLED_` does not
disable anything (overlay-plane test review; verified again below).

Who actually depends on its semantics: 320 files at base include
`<gtest/gtest.h>` or `"gtest/gtest.h"`. The Linux component suites
(thimsy-session, thimsy-padd, thimsy-stage, thimsy-btagent, thimsy-charge,
thimsy-eq, thimsy-update, thimsy-pdf-render, thimsy-sharefs) link
`thimsy::gtest_standin` unconditionally in CMake, and `nano/test/host/Makefile`
defaults to the stand-in (`GTEST ?= standin`). libthimsy's own tests, Nano's
CMake unit tests and shaderc prefer a system GoogleTest
(`find_package(GTest QUIET)`) and fall back to the stand-in; CI installs
`libgtest-dev`, so in CI those three paths run real GoogleTest while the Linux
suites and the Nano Makefile path run this header. That split is the risk
multiplier for every divergence below: the same test source can pass under one
runner and fail — or silently not check — under the other.

Evidence: full read at base, tip diff, the stand-in's own tests
(`libthimsy/tests/gtest_standin_test.cpp`, `gtest_selfcheck_cases.cpp`), the
CMake/Makefile selection logic, and compiled probes against the base header
(g++ -std=c++17, one ASan+UBSan build) for findings 1–5. No repo test suite
was run; probes were standalone programs in /tmp.

## Verdict

Medium-high. As a deliberately small subset it is well built — fixture order,
skip accounting, filters, 4-ULP float equality and GoogleTest-shaped output
are all pinned by a self-check program with deliberate failures. But it is
load-bearing for most of the Linux test suites, and three of its divergences
change verdicts, not just formatting: signed/unsigned comparisons use raw C++
conversions, suite-level setup/teardown failures are printed and then
discarded, and failure printing can read out of bounds and abort under ASan,
masking the failure it was reporting. A test harness whose failures can pass,
vanish, or crash the reporter is exactly the kind of green that cannot be
trusted at face value.

## Medium-high

### 1. Signed/unsigned comparisons use raw C++ conversions, so equality can pass on different values

`CmpEQ` and the `GTEST_STANDIN_CMP_` family (`:340-358`) compare with the
built-in operators on the deduced types, so the usual arithmetic conversions
apply. Probe-verified at base:

- `EXPECT_EQ(-1, 4294967295u)` **passes** — `-1` converts to `UINT_MAX`.
- `EXPECT_LT(-1, 1u)` **fails**, printing `actual: -1 vs 1`.
- `EXPECT_GT(1u, -1)` **fails** likewise.

Real GoogleTest special-cases signed-vs-unsigned integral comparisons
(`CmpHelperEQ`/`ComparisonBase`) precisely so these compare mathematically;
a suite developed against system GoogleTest (Nano CMake, libthimsy in CI) can
contain a comparison that is true there and false here, and vice versa an
`EXPECT_EQ` against an unsigned field can pass here on a `-1` error sentinel
that real GoogleTest would flag. The stand-in's own test even celebrates the
adjacent case (`EXPECT_EQ(2, v.size())` "compiles under -Werror, as with
GoogleTest", `gtest_standin_test.cpp:54`) without pinning the negative side.
No current call site was found comparing a negative literal against an
unsigned operand, so this is a latent verdict-changer, not a known live
false-green — but sentinel-vs-size/count comparisons are exactly the shape
these suites write.

### 2. Suite setup/teardown failures are discarded; a throwing suite hook aborts the run

`RunAllTests` calls `tests.front()->setUpCase()` / `setUpSuite()` and the
teardown pair (`:563-564`, `:593-594`) outside any guard, and the per-test
flags are reset *after* suite setup (`:569-571`). Probe-verified:

- `ASSERT_EQ(1, 2)` in `SetUpTestSuite` prints the failure to stderr, then
  the reset clears the fatal flag, every test in the suite runs and passes,
  and the program exits 0. Same for `TearDownTestSuite`: printed, discarded,
  exit 0.
- An exception escaping `SetUpTestSuite` is uncaught: `terminate` called,
  abort, no summary line — which downstream runners parse as a missing
  `N tests, M failed` line rather than a named failure.

Real GoogleTest reports a fatal failure in `SetUpTestSuite` as a failure of
the suite and does not run its tests as passes. Today only the stand-in's own
tests define suite hooks (grep at base: `gtest_standin_test.cpp`,
`gtest_selfcheck_cases.cpp`), so nothing live is masked; the first real suite
to add one gets setup failures that cannot fail the run. The self-check pins
the happy-path ordering (`[suite setup body teardown … suite]`) but never a
failing hook.

Related identity hole, probe-verified: suites are grouped by name string
only (`:540-551`), and only the first entry's hooks are called. Two fixture
classes with the same name in different namespaces (or a `TEST` and a `TEST_F`
sharing a suite name) merge into one suite; the second fixture's
`SetUpTestSuite`/`TearDownTestSuite` never run, and duplicate `Suite.Name`
registrations both run under one indistinguishable name in filters, lists and
the failed list. Real GoogleTest keys suites by fixture type as well as name.

### 3. Failure printing reads past char/byte buffers and aborts under ASan

`Print` (`:115-148`) decays arrays: a `char[N]` deduces `D = char*` and is
quoted as a C string via `Quote(v)` (`:128-130`), and a `uint8_t[N]` /
`unsigned char*` is "streamable", so `os << v` prints it as a C string too.
Neither knows the bound. Probe-verified with non-terminated 3-byte buffers:
`EXPECT_EQ(a, b)` printed `a` as `"xyzxyw"` — reading into the adjacent
buffer — and under ASan+UBSan (the flags these suites build with) the same
check dies with `stack-buffer-overflow` in `strlen` inside
`Print<char[3]>`, aborting the whole test program. The failure that triggered
the print is never reported; every later test in the program is lost, and the
runner sees a crash instead of a named assertion. Byte-buffer comparisons are
routine in this tree (protocol, crypto, frame tests); any of them written as
`EXPECT_EQ(buf, expected)` on raw arrays, or failing with a `uint8_t*`
operand, hits this. Real GoogleTest prints arrays element-wise and pointers
as addresses. The printing tests pin `std::string`, `bool`, `char`, `vector`
and `nullptr` — no array, no byte pointer.

## Medium

### 4. Test state is process-global, so late or foreign-thread failures land on the wrong test

`State` (`:267-274`) is one set of atomic flags for the process; `RunAllTests`
resets them at each test start with no quiescence requirement. Probe-verified:
a detached thread that fails an `EXPECT_EQ` 50 ms after its test passed marks
the *next* test failed (`B.Next` reported `[  FAILED  ]`, exit 1) while the
spawning test shows `[       OK ]`. Suites here spawn real threads (padd,
session, stage); a failure asserted on a worker thread after the body returns
— or simply after a join timeout the test chose to tolerate — is attributed
to whatever runs next, and `HasFatalFailure()`/`HasFailure()` answer for the
process, not the calling test or thread (real GoogleTest scopes fatal state
per thread). The same global is stale at suite boundaries: `HasFatalFailure()`
inside `SetUpTestSuite` reports the previous suite's last test, since the
reset happens per test, after the hook (see finding 2). `SCOPED_TRACE` is
thread-local (`:284-287`), so traces and the flags they annotate already
disagree about scope. `current_test_info()` likewise points at a stack
`TestInfo` (`:572`) that is cleared after each test; a stored pointer dangles.

### 5. Unknown `--gtest_*` flags are silently accepted and ignored

`InitGoogleTest` (`:516-534`) consumes every `--gtest_*` argument and drops
the ones it does not implement — `--gtest_repeat`, `--gtest_shuffle`,
`--gtest_break_on_failure`, `--gtest_output=xml:…`, `--gtest_also_run_disabled_tests`,
and even a malformed `--gtest_filter` with no `=`. Probe-verified: all of
those together run the suite once, unshuffled, exit 0, no diagnostic. The
header comment admits this ("other GoogleTest flags … are accepted and
ignored"), but the failure mode is the dangerous direction: a CI job or a
developer asking for repeat/shuffle/XML gets a plain green run that looks
like the thing they asked for. Real GoogleTest rejects unknown flags. No
in-tree caller passes such flags today (only `--gtest_filter`,
`--gtest_list_tests`, and `--gtest_color=no` in the self-check), so this is
about the next caller, and about `GTEST=system` parity: the same command line
means different things under the two runners. The no-argument
`InitGoogleTest()` overload (`:535`) is a no-op, so a custom `main` that calls
it (a real GoogleTest idiom) silently loses `--gtest_filter` and `GTEST_FILTER`
handling entirely.

## Low

### 6. At base the header does not compile with `-fno-exceptions`; tip fixes it, with a semantics change

Base `TestRunner::Run` and fixture construction use `try`/`catch`
unconditionally (`:465-478`, `:575-579`), so including the header in a
`-fno-exceptions` TU — how AOSP builds its modules, and the stated reason for
the tip change — is a compile error, not a degraded mode. Tip `9873735d0`
guards both sites with `#if defined(__cpp_exceptions)`; in that mode a
throwing `SetUp`/body/`TearDown`/constructor terminates the program instead
of failing the test, and nothing in the output says so. Recorded here so the
base behaviour is not rediscovered; no action needed beyond noting the
divergence is now crash-vs-failure rather than compile-error. Portability
neighbours: `#pragma GCC system_header`, `<strings.h>`/`strcasecmp` and the
weak-symbol `main` (`:21`, `:23`, `:721`) assume GCC/Clang on POSIX — fine for
every current consumer, but the header is installed
(`include/thimsy/testing/gtest/gtest.h`) as if it were a general consumer
target, and `THIMSY_GTEST_NO_MAIN` must be defined in *every* TU or another
TU's weak `main` still appears.

### 7. Printing and near-equality corners

- A `std::map` failure prints `{ <8-byte object> }` for both sides
  (probe-verified): pairs are neither streamable nor iterable, so the iterable
  branch (`:138-146`) recurses into a byte-count placeholder. The failure is
  reported but carries no values. The same branch has no size cap and no
  cycle protection, so a huge or self-referential container prints unboundedly
  (or recurses until stack exhaustion) on the failure path.
- `EXPECT_NEAR(inf, inf, 0.0)` fails (`CmpNear`, `:410-419`): `inf - inf` is
  NaN, NaN `<=` anything is false, and the message says the difference "is
  nan, which exceeds 0". Real GoogleTest also fails NaN differences, so this
  is parity, noted only because the message misleads.
- `EXPECT_NO_FATAL_FAILURE` after an earlier fatal failure in the same test
  does not report a *new* fatal inside the statement (`:700-705`:
  `gtest_before_ || !HasFatalFailure()`); the test is already failed, so only
  the diagnostic is lost.
- `TempDir()` (`:221-228`) trusts `TEST_TMPDIR`/`TMPDIR` verbatim apart from
  appending `/`; a relative or non-existent value is handed to callers that
  concatenate file names onto it. Real GoogleTest does the same, so parity.

### 8. The stand-in's own tests do not run in CI

`gtest_standin_test` is only added when the stand-in is the selected target
(`libthimsy/CMakeLists.txt:126-129`), and CI installs `libgtest-dev`, so the
libthimsy build there selects system GoogleTest and the self-check suite —
the only tests pinning this header's semantics — is not built. The
`gtest_selfcheck_cases` binary is always built against the stand-in but is
only ever executed by `gtest_standin_test`. The header is still exercised in
CI indirectly (Linux suites, Nano Makefile path), but a semantic regression
in, say, filter parsing or skip accounting would only surface as some other
suite's count changing. Pinning one CI job to the stand-in
(`THIMSY_USE_SYSTEM_GTEST=OFF`) would close this; that is a wiring change
outside this file, noted for whoever owns the workflow.

## Cleared

- Glob matching: the iterative backtracking matcher (`:423-440`) was
  brute-forced against `fnmatch` for all patterns over `{a,b,*,?}` up to
  length 6 and strings over `{a,b}` up to length 6 — no mismatches. Filter
  parsing (positive/negative split, empty positive meaning `*`, `GTEST_FILTER`
  overridden by `--gtest_filter`) is pinned by the self-check and reads
  correct; test/suite names are identifiers, so the first-`-` split cannot
  misfire on a real name.
- Float/double equality is a faithful 4-ULP `AlmostEquals` including sign
  biasing, `+0.0 == -0.0`, NaN never equal, same-signed infinities equal;
  pinned at exactly 4 and 5 ULPs in the self-check.
- Fixture lifecycle: fatal `SetUp` skips the body, `TearDown` always runs,
  exceptions in `SetUp`/body/`TearDown`/constructor become fatal failures
  (exception location is reported as `unknown file:0`, a diagnostic loss, not
  a verdict change), skip is not a failure, `ASSERT_` in a helper returns from
  the helper and `EXPECT_NO_FATAL_FAILURE` catches it — all pinned by
  `gtest_selfcheck_cases`.
- Registration is function-local-static backed, so cross-TU static-init order
  is safe; the weak `main` lets multi-TU programs and a user `main` coexist.
- Message streaming after any check, `SCOPED_TRACE` nesting/order, string
  quoting/escaping in `Print` for `std::string`/`string_view`/`const char*`
  (including embedded NULs in the string forms), and the summary-line format
  the Python runners parse are all as documented.
- `DISABLED_` tests running (probe-verified) and skip/filter accounting are
  already filed in earlier reviews, as noted at the top; not re-counted here.

## Suggested order

1. Signed/unsigned-safe integral comparisons (finding 1) — the only
   false-green that needs no exotic setup.
2. Guard suite hooks, attribute their failures, and key suites by fixture
   identity as well as name (finding 2).
3. Print arrays element-wise and byte pointers as addresses (finding 3).
4. Scope failure state per test/thread, or at minimum drain/attribute
   foreign-thread failures (finding 4); reject unknown `--gtest_*` flags
   (finding 5).
5. Run the stand-in's own tests in one CI configuration (finding 8).
