# Adversarial review: `linux/tests/test_ss_creds.py`

Review #435. Reviewed at queue base `373eaef6` (403 lines, 26 tests); the
file, `linux/tools/ss_creds.py` and `nano/gen_ss_creds.py` are byte-identical
at linux-next tip `128b5ee5c`. Tip delta in the other subjects is unrelated
(`linux/build.sh`: build epoch, two new archives, container packages;
`thimsy-nano.mk`: licence line; `host-tests.yml`: added steps) — the suite
passes 26/26 at base and again with tip `build.sh`/`.mk` overlaid, so every
finding stands at tip. Subjects read: `ss_creds.py` (246 lines),
`gen_ss_creds.py`, the `THIMSY_NANO_SS_CREDS` hook, the `build.sh` prepare
block, the consumer decode in `NanoScrapeQueue.cpp`/`NanoScraperDevCreds.h`.
Wiring: `linux/tests/run.sh` (unittest discover) via `tests/run.sh linux`,
run in CI by `host-tests.yml` ("Linux tests"); no test-count floor anywhere.
Review only — no fixes. Evidence: full-tree extract under
`~/workspace/projects/ss-creds-extract/` (removed after), 13 mutations plus
probes, all with fake credentials only. Deduped: prior PR #160 reports
mention `ss_creds.py` only as a `build.sh` invocation (build.sh review) and
ScreenScraper handling in the scraper reviews; the critical root-password /
SSH findings are a different credential path and are not refiled here.

## Architecture verdict

One of the stronger test files in the queue: fake credentials in a temp
"repository" with the real generator, an exact created-file list
(`:145-150`), plaintext/hex leak scans, mode checks, the hook recipe actually
executed under a POSIX shell, and build-order assertions. Its weakness is
the opposite of its strength: the behavioural core (`Prepare`, 14 tests) is
genuinely exercised, but the containment claims around it — header never in
the image, tarballs or legal-info, only in the extracted source — rest on
substring checks over two files, and those substrings can all stay true
while the containment breaks.

## Medium

1. **The mk/build.sh containment guards are substring-only; breaking
   containment keeps all 26 tests green.** Mutations, each run against the
   full file: commenting out the hook registration
   (`#THIMSY_NANO_PRE_CONFIGURE_HOOKS += ...`, `test_registered_before_configure`
   `:253-256` is a bare `assertIn`); adding a
   `THIMSY_NANO_POST_INSTALL_TARGET_HOOKS` hook that installs the header
   into `$(TARGET_DIR)/etc/` (nothing scans the rest of the `.mk` —
   `test_writes_only_the_source_directory` `:258-263` checks only the
   `define` block, `test_not_in_the_source_or_licence_files` `:265-270`
   only four single-line variables, and a multi-line continuation escapes
   even those); adding `cp "$BUILD_DIR/$SS_DIR/$SS_HEADER" "$WORK/images/..."`
   to `build.sh` after prepare (no scan for other copies of the header);
   replacing prepare's `|| die 1 ...` with `|| true`, so a failed prepare
   (e.g. incomplete credentials) lets the build continue and ship a stale
   header from a previous run; removing the `[ "$dry" = 0 ] && [ "$fetch" = 0 ]`
   guard, so dry-run/fetch read credentials and write the header; and
   renaming `SS_DIR="thimsy-secrets"` to `"images"` (the value is never
   asserted, only `"$BUILD_DIR/$SS_DIR/$SS_HEADER"` as a string). The
   file's stated purpose (`:2-4`) is exactly these guarantees. Fix seam:
   anchor the registration to a non-comment line, scan the whole `.mk` and
   `build.sh` for the header name outside an allowlist of lines, and assert
   the `die`, the dry/fetch guard and the `SS_DIR`/`SS_HEADER` values.

2. **The kept-header path is never tested against a tampered, corrupted or
   loosened header.** `test_kept_while_current...` (`:176-196`) checks a
   good header stays byte-identical and a changed credentials file
   regenerates. Probe: prepare once, overwrite the header with plaintext
   fake credentials at mode 0644, prepare again — returns `"present"` and
   keeps the plaintext file, because `ss_creds.prepare` trusts
   `isfile(out) and stamp matches` with no content or mode revalidation.
   A truncated/interrupted earlier write is the realistic version: it is
   silently shipped as "present". Related survivors: sidecar
   (`.inputs`) mode 0600→0644 and absent-prepare leaving the sidecar
   behind both pass (only the header's removal is asserted, `:205-213`;
   only header/dir modes are asserted, `:122-124`). Fix seam: corrupt and
   loosen the header between prepares and require regeneration (or at
   least re-chmod), assert sidecar mode and removal.

## Low-medium

3. **Short credentials decode wrong in C++, and the test helper masks it.**
   Only long fakes are used. Probe with 1-char `devid`/`devpassword`: the
   generator's empty second chunk is emitted as `{ 0 }`, so the consumer's
   `sizeof(chunk)` is 1 and `nanoSsDecode` appends an extra
   `0 ^ key[1]` byte — the device credential is wrong. The test's
   `arrays()` (`:51-57`) drops non-`0x` values, so it parses that chunk as
   empty and `deobfuscate` returns the right answer: even adding a
   short-credential test with this helper would pass. The same untested
   input space: non-UTF-8 credentials raise an uncaught
   `UnicodeDecodeError` (no `CredsError` code, traceback exit) instead of
   the documented 1/2; a UTF-8 BOM makes `devid` unrecognised and fails
   the generator; duplicate keys silently take the last; precedence
   (`--creds` over `$THIMSY_SS_CREDS`, probe-verified correct) and empty
   env var are untested. Real developer credentials are long, so impact is
   bounded, but the helper/consumer divergence is the kind that hides the
   next format change too. Fix seam: parse arrays with C++ `sizeof`
   semantics (or compile the header), add short/unicode/`=`-in-value cases.

4. **Generator key strength and header validity are unguarded.**
   Mutations that pass all 26: `secrets.token_bytes(32)` →
   a deterministic 1-byte key, and appending a non-C++ line to the header.
   Nothing asserts key length, that two fresh prepares of the same
   credentials produce different headers, or that the header compiles;
   `deobfuscate` re-implements the consumer logic in Python rather than
   compiling `NanoScraperDevCreds.h` with the generated header. The
   obfuscation is only anti-readable-string (the key ships in the same
   header), so this is low impact, but "random per-run key" is the
   generator's stated property and no test would notice losing it.

5. **Skip gates silently shrink the suite; there is no count floor.**
   Renaming `nano/gen_ss_creds.py` away makes all 14 `Prepare` tests skip
   via the class-level `skipUnless` (`:69`) and the file reports
   `OK (skipped=14)` — exactly the failure (generator moved/renamed,
   `ss_creds.GENERATOR` stale) the suite exists to catch. `Repository`
   skips when git is missing or the tree is not a checkout (`:379-403`),
   the hook execution skips without a POSIX shell (`:290`), and neither
   `linux/tests/run.sh` nor CI floors the count, so a shrinking suite is
   green. The sparse-checkout rationale is real locally; in CI the
   generator and git are always present and the skips should fail there.

## Low

6. **Hook execution does not assert what the recipe writes, or its mode.**
   `install -m 0600` → `0644` passes; a guarded extra
   `cp $(@D)/NanoScraperDevCreds.gen.h $(@D)/../leaked.h` in the recipe
   passes (the unguarded version fails only incidentally, because the
   absent rerun then copies a missing file). `test_recipe_copies_and_removes`
   (`:290-321`) checks the destination bytes and consumer mtimes, not the
   exact file set inside/outside `$(@D)` — unlike `Prepare`'s exact list.
   The consumer fixture is a top-level `*.cpp`, mirroring the recipe's
   glob; both real consumers (`NanoMenuScraper.cpp`, `NanoScrapeQueue.cpp`)
   are top-level today, but a consumer moving into a subdirectory would
   stop being touched and no test would notice. `expand()` (`:272-279`)
   is a hand-rolled make expansion that a recipe using nested `$(...)`
   would break or silently mis-model (guarded only by `assertNotIn("$(")`).

7. **Repository scan is name-only and index-only.** `CRED_PATTERNS`
   (`:46`) misses `screenscraper.txt`, `devcreds.txt`, `creds.json`,
   `.env`, `NanoScraperDevCreds.gen.hpp` (probe-verified against the
   patterns); a credential value pasted into any tracked file is not
   scanned for at all; `git ls-files` reads the index, not `HEAD`, so a
   staged deletion hides a committed credential file locally (CI's fresh
   checkout is unaffected). The `keys/` prefix rule and the
   `check-ignore` assertions are the backstops, and they are the stronger
   half of this class.

8. **Error paths leave stale state unexamined.** The incomplete-file test
   (`:198-206`) starts fresh; an error after a successful prepare
   (incomplete file, named file deleted, BOM) leaves the old header and
   sidecar in place, with `build.sh`'s `die` — itself unasserted,
   finding 1 — as the only thing stopping a stale-credential build.
   `main()` is tested only for the present case (`:223-234`): absent and
   error output/exit codes, and that stderr names no value, are unchecked.
   `check_out`'s `libthimsy/` refusal is untested (backstopped by the
   git-ignore check, since that path is not ignored), as are relative or
   symlinked `--not-under` arguments.

## Gaps

No Buildroot or Docker run (the hook is executed only as an expanded shell
snippet, as the file itself does); no Windows run, so the `os.name != "nt"`
mode assertions, Git Bash shell discovery and `fnmatch` case behaviour
there are read-only; the generated header was not compiled (that absence
is finding 4). Mutations were applied to an extract and restored; the
extract is removed after landing. No real credentials were read or printed.
