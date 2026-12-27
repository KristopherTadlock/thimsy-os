# Adversarial review: `libthimsy/tests/thimsy_prop_test.cpp`

Queue base `373eaef6` (540 lines, 25 tests). The test and
its subject `libthimsy/tools/thimsy-prop.cpp` are
byte-identical at current `linux-next` tip `3f3bc53d`
(the tip's only nearby change caps key-file reads in
`config.cpp`), so every finding stands at tip. Review
only; no fixes.

Evidence: full read of the suite, the subject, and
`test_util.h`; wiring read in `libthimsy/Makefile`,
`libthimsy/CMakeLists.txt`, and `tests/run.sh` (the
libthimsy suite is CI-wired through `make check`).
Built from a base extract under ASan/UBSan and run
directly: **24 passed, 1 skipped** (`FailedSeal…`
skips as root in this VM). A combined run of **14
disjoint subject mutations also passed 24/1**: help
text moved to stderr, `get`/`list` accepting extra
arguments, watch's no-pattern default changed from
`""` to `"sys."`, `set KEY ""` made a no-op instead
of removing, the `ro.product.*.brand` and `.name`
derivations deleted, `panel.width` dropped, `leds`
requiring a non-empty backend, the modules-not-array
warning deleted, the rk3588/rk3399 CPU-id offsets
changed, `cleanSerial` dropping `.`/`_`, and the
`ro.thimsy.kernel` conflict warning suppressed.
Deduped against the `thimsy-prop.cpp` subject review
and the `config.cpp`/`config_test.cpp` reviews: their
findings are cited where this suite leaves them
unpresented, not re-filed.

Verdict: a strong program-level suite where it looks.
The real binary is run against a scratch store; list
output is exact (sorting, `\n` escaping, secret
redaction, explicit `get` of a secret); boot's match
keys, family/modules, install confinement, precedence
with warnings, capability/panel/touch derivations,
the Rockchip serial as an exact literal, defaults
seeding that never replaces a choice (inode-checked
on the later boot), and watch redaction are all pinned
with exact values and exit codes. The weaknesses are
the gate that can skip the whole program green, the
filed subject defects no case presents, and breadth:
one dialect per input surface, subset key assertions,
and a CLI/watch surface sampled at its centre.

## Medium-high

1. **The whole suite skips green when `THIMSY_PROP`
   is unset.** `SetUp` `GTEST_SKIP`s every test if
   the variable is missing or empty; the stand-in
   counts skipped as not failed and still prints
   `25 tests, 0 failed` with exit 0 (probe-verified
   by running the binary without the variable), and
   `libthimsy/Makefile`'s check totals that line, so
   a lost `TEST_ENV` entry turns the program into a
   green no-op that still contributes 25 to the
   total. Both build files set the variable today,
   but nothing asserts the suite ran: no count floor,
   no required-environment failure. The same shape
   hides `FailedSealStillSeedsTheDefaults` on any
   root runner (it skips here), with no note in the
   total.

2. **None of the filed subject defects is presented,
   so fixing or worsening them is invisible here.**
   From the `thimsy-prop.cpp` review, all unpresented:
   a FIFO/symlink/oversized user-writable
   `install.json` hanging or bloating boot; sealing
   a partial `ro.*` set after a per-key I/O failure
   (the one failure case makes the whole `ro/` dir
   read-only, so the seal itself fails — the
   pre-created `ro/<key>` directory shape, where the
   rest write and the seal succeeds, is absent);
   silent within-source collisions and duplicates
   (sanitised `a.b`/`a_b`, duplicate build.props
   lines, empty values, a top-level scalar beating a
   derived key); uneven derived-key validation
   (`mount_rotation` 999, `sensors.accel: false`,
   empty `fan: {}`, duplicate modules, boolean
   `product.model`); build.props standing in for
   `ro.thimsy.serial`; watch duplicates from
   overlapping patterns, the stdout-wedge defeating
   `--timeout`, and invalid patterns accepted
   silently; stdout write failures (`/dev/full`)
   exiting 0; `get bad..key dflt` and `list nope.`
   reading as unset. A regression in any of these
   directions stays green, and a fix would too.

3. **Boot's written key set is asserted as a subset,
   never exactly.** No case compares the full
   `ro.` list, so extra, renamed, or dropped keys
   outside the named ones are invisible — the
   mutation run deleted every `ro.product.*.brand`
   and `.name` key and `panel.width` green (brand is
   asserted only empty when absent; name and width
   never). The same holds for `vendor`/`odm`
   `device`, panel height, most top-level scalars,
   and anything a future derivation adds or stops
   adding. Warning text is likewise subset-matched
   (`find` on stderr) on every warning path: extra
   warnings, duplicated warnings, and a missing
   second warning are green — suppressing the
   kernel-conflict warning in
   `BootKeepsAndroidsVersionProperties` passed,
   because only the serial warning is looked for,
   and `BootWithBrokenOrMissingFiles` looks for one
   `"missing"` among three missing files.

## Medium

4. **CLI surface sampled at the centre.** Usage is
   presented for no arguments, an unknown command,
   `set` with one argument, `--defaults` with no
   value, and `--help` by exit code only (its stream
   and text are unpinned; `-h`/`help` unpresented).
   `get` with zero/three arguments, `list` with two,
   `set` with three, `boot` with an unknown flag, a
   flag value that is itself a flag, and duplicate
   flags are all absent — accepting extra `get`/`list`
   arguments was green. Documented behaviours never
   presented: `set KEY ""` removing a value (making
   it a no-op was green), the exact 91-byte boundary
   (92 refused, 91 never accepted), `ro.*` values
   over 91 bytes, list prefixes that are not
   dot-terminated or match nothing, and escaping
   beyond `\n` (`\r`, `\\`, tab, `=` in a value;
   only one secret-key spelling, `sspass`, for
   redaction). Open-store failure is never presented:
   the fixture roots are always valid scratch paths.

5. **Boot inputs in one dialect each.** device.json:
   `product` fallbacks are sampled (model and
   platform fall back; brand present, name, and an
   empty product field falling back are absent),
   scalar types beyond string/int/bool, non-scalar
   `props` values, invalid `props` keys, a
   non-object `panel`/`audio`/`touch` section,
   `touch.present` non-boolean, `fan`/`slide`
   non-objects, `leds` with a missing/empty backend
   or non-array zones (requiring a backend was
   green), `panels.count` 0/float/string, `main`
   out of range, `mount_rotation` values other than
   180 and port keys like `"01"`/`"10"`, backlight
   names at the 64/65 boundary or with `:`/inner
   `.`, touch names at 79/80 or with a trailing
   space, and `modules` not an array (deleting its
   warning was green) or duplicated. install.json:
   only two scalar keys — non-scalars, empty values,
   and a broken or non-object install.json (warning
   and exit 2, unlike a missing one) are absent.
   build.props/defaults: duplicates, `=` in values,
   CRLF in build.props, and a NUL in a defaults
   value are absent; the seeded persist file is
   checked by one `find`, not its exact text.
   Flag-over-environment precedence is presented
   only for a missing `--install`; `--device`/
   `--build` overriding the fixture environment,
   and an empty environment variable falling back
   to the production default path, are unpresented.

6. **Serial derivation pinned for one compatible.**
   The rk3568 OTP case is exact, including a blank
   rk3399 block passed over — but no valid rk3588,
   rk3399, or rk3328 block is ever presented, so
   their offsets are unpinned (changing both was
   green). `cleanSerial` is presented only with a
   clean hex string plus NUL: padding, invalid
   characters, `.`/`_`/`-`, over-91 truncation, and
   a device-tree value that cleans to empty and
   falls through to nvmem are absent (dropping
   `.`/`_` was green). A multi-string `compatible`
   list with the match not first, an all-zero (vs
   all-`0xff`) blank block, a short nvmem read, and
   two matching devices are absent. The kernel
   assertion reads `uname` in the test, the same
   source the tool reads, so it pins plumbing, not
   which field.

7. **Watch presented in one shape, with a timing
   dependency.** One exact key and one secret key,
   `--once` with a generous timeout, and a
   no-change timeout. Prefix (`sys.`) and `*`
   patterns, no pattern at all (changing the
   default was green), multiple patterns, deletion
   events, a change before watch starts, `--once`
   without `--timeout`, `--timeout 0`, an invalid
   timeout/flag, and the `watching` ready line on
   stderr are all unpresented; the changed value
   itself is asserted by prefix only. The writer
   loops for about 8 s and each watch allows 8 s,
   so a slow start can exhaust the writer before
   the second watch — the ready line exists to
   avoid exactly this race and is not used. If
   `fork()` fails, `writer` is -1 and the cleanup
   `kill(writer, SIGKILL)` signals the whole
   process group; `waitpid`'s result is unchecked.

8. **Fixture failure shapes.** `spit` ignores
   `writeFileAtomic`'s result, so a failed fixture
   write surfaces as a missing-file boot rather
   than a fixture error. `ScratchDir` (shared
   `test_util.h`) leaves its path empty if
   `mkdtemp` fails, after which the fixture roots
   resolve under `/` (`/run/thimsy/props`,
   `/device.json`). `BootWithBrokenOrMissingFiles`
   dereferences `store()` without the `ASSERT_TRUE`
   the other cases use. `runTool` has no deadline,
   so a hung tool (the filed install.json FIFO, a
   watch regression) stalls the program until the
   Makefile's 300 s timeout; the CMake registration
   sets no timeout at all.

## Cleared

Exact list output and sorting, secret redaction in
list/watch with explicit `get`, boot precedence
(build over device, runtime over device props) with
exit 2 and sealing, install confinement to
`ro.thimsy.install.*`, capability keys from present
blocks and none from absent/plain/pending ones,
panel port validation for the presented shapes,
defaults never replacing a choice across boots
without rewriting persist.props, defaults seeding
on already-sealed and failed-seal boots, and the
0/1/2/64 exit codes on the presented paths all check
out. The suite runs the real binary, not a model of
it, and the serial literal pins the CRC mix exactly.

## Gaps

Built and run from a base extract with direct g++,
not through `libthimsy/Makefile`, CMake, or CI (their
wiring was read, not run); the root-skip means
`FailedSealStillSeedsTheDefaults` was not observed
passing here. Mutation evidence is one combined run
of 14 disjoint mutations, not each isolated. No
device, init (S01props), or real device.json/
install.json from a card was presented; production
input shapes are assessed from the subject's parsers
and the fixture, not from shipped files.
