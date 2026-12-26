# Adversarial review: `installer/app/test/process_engine_test.dart` (426 lines, 16 tests)

Reviewed at queue base `373eaef6`. The file and its subject
`installer/app/lib/engine/process_engine.dart` are byte-identical at
current linux-next tip `6ec58779c` (empty diff for both), so every
finding stands at tip. (`engine.dart`/`fake_engine.dart` changed at tip
only in storage/preseed doc comments and a fake `failed` field; nothing
this file asserts.) Review only, no fixes.

Dedupe: the `safety_test.dart` review covers the *fake's* instant
cancellation (stop tests assert only that cancel was requested); this
file is the real-process side and finding 3 is about what it still
doesn't pin there. The `app_state.dart` review covers `stderrLog`
growing unboundedly; not re-raised. The `fake_engine.dart` and
`flow_test.dart` reviews cover fake/catalog drift and call-log
exactness in the widget suites. Sibling suites were checked before
claiming a gap is suite-wide: `protocol_samples_test.dart` also drives
`ProcessEngine` (replaying recorded samples through a `cat` script) but
asserts parsing only, never argv, and never calls `prepare()`;
`safety_test.dart`'s `prepare` calls hit the fake. CI genuinely runs
this file: `installer.yml`'s App job runs `flutter test` on
ubuntu/windows/macos — but see finding 6 for Windows.

Verification: extracted `installer/app` at base, `flutter pub get
--offline`, `flutter test test/process_engine_test.dart` — 16/16 pass
(~1 s). Ten subject mutations were then run against this file; **all
ten survived** (each noted below). Extracts cleaned up after landing.

## Verdict

Strong on what it covers: exact argv strings for most commands,
failed one-shot results never swallowed (with hint and log path),
cancel-before-start, cancel with stdout held open by a background
tool, non-UTF-8 bytes, missing binary, empty `--confirm-root-id`
binding. Its false confidence is breadth: the argv harness cannot see
argument boundaries at all, one whole `Engine` method (`prepare`) and
the default-constructor engine location are never exercised, several
flag groups are never passed, and the cancel-escalation and
one-shot-error branches that exist precisely for failure paths are
mostly unpinned. 10/10 mutations survived.

## Medium

1. **The argv harness cannot see argument boundaries.** The stand-in
   echoes `args: $*` to stderr (`:15`) and every argv assertion
   compares that joined string. Joining two arguments into one, or
   splitting one into two, produces the identical `$*`. Mutation:
   `clean`'s `...['--path', path]` → single arg `'--path $path'`
   passes all 16 tests — the real engine would receive one unknown
   argument instead of a flag and a path. The one test that looks
   like it covers this, the space in `/w/cache/a b.7z` (`:330-341`),
   is vacuous for boundaries: split into two args it echoes the same
   string. Every exact-argv assertion in the file (build imports,
   sdcard-write bindings, `--set`, …) has the same blind spot; the
   script would need to print each argument delimited (e.g. one per
   line, or `$#` plus quoted args) to close it.

2. **Whole surface never exercised: `prepare()`, `locateEngine()`,
   `detect --watch`, and several flag groups.** No test calls
   `prepare()` and the script has no `prepare` case (it would fall to
   `*) exit 3`); mutation hardcoding `--mode full` in `prepare`
   survives. No test constructs `ProcessEngine()` with no argument,
   so `locateEngine()` — `THIMSY_ENGINE` env precedence, the
   `engine/` subdirectory, the `.exe` suffix — is untested anywhere,
   yet `lib/main.dart:38` relies on exactly that default; mutation
   returning `<dir>/engines/installer` survives. `detect()` is only
   used for cancel-before-start: `--watch` is never asserted
   (dropping it survives) and no `DevicesEvent` watch flow is driven.
   Flag groups never passed: `clean`'s `dryRun/downloads/image/
   scratch/backup` (the script's `clean --dry-run` branch at `:69-70`
   is dead — no test calls `clean(dryRun: true)`; deleting all five
   flag lines survives), `storage`'s `packins`/`bios` (swapping
   `--packins` to `--bios` survives), `space`'s `deleteDownloads`.
   Empty-string handling is pinned only for `--confirm-root-id ''`
   (`:392-397`): empty `confirmSerial`/`expectSha256` bindings are
   not tested (dropping empty `confirmSerial` — the exact case the
   subject's comment at `process_engine.dart:191-192` warns about —
   survives), and the empty-import/path filtering in
   build/space/clean is not tested (keeping empty imports survives).

3. **Cancel escalation is unpinned.** Both cancel tests use engines
   that die on SIGTERM (`sleep 30`). No test traps/ignores SIGTERM,
   so the `_exitWait` → SIGKILL escalation
   (`process_engine.dart:404-412`) is never driven: mutation
   removing the SIGKILL survives. Related unpinned contract:
   `cancel()` returns right after firing SIGKILL without awaiting
   the run's end, so a caller can observe "cancelled" while the
   event stream is still open — nothing asserts either behavior.
   Double-cancel and cancel-after-completion are also untested.
   (The safety review's finding was the fake's instant cancel; this
   is the real process refusing to die.)

4. **One-shot and streaming error-semantics branches are unpinned.**
   `_one`'s `no_answer` branch (no event of the wanted type, no
   error — e.g. `catalog` answering only a bare ok result) is never
   reached; neither are wrong-type results, an error arriving after
   an ok result, or first-wins among multiple errors/`log_file`
   lines. On the streaming side, the error-then-exit-without-result
   sequence is only observed through `resolve`'s exception code,
   which keeps the *first* error — mutation adding a spurious
   `engine_crashed` error before the synthetic failed result
   survives. Events after a result, a second result, and an ok
   result with a nonzero exit code are likewise unasserted, so the
   "always ends with exactly one result" contract in `engine.dart`
   is only loosely held.

## Low

5. **The held-stdout test can pass vacuously, and its bound is
   weak.** The wait for `bg.pid` (`:237-239`) loops up to 2 s and
   then proceeds without asserting the file ever appeared; if the
   background tool never started, stdout was never held open and
   the test proves nothing. `watch.elapsed < 10 s` (`:248`) is the
   same bound as the timeout, so a drain regression from 500 ms to
   9 s would still pass.

6. **Windows runs none of this.** `@TestOn('!windows')` (`:2`) skips
   the whole file in the windows-latest App job, so `Process.kill`
   semantics, the `.exe` location path, and argv passing on the
   platform where `flash` actually writes devices have no
   process-level coverage anywhere.

7. **Exactness gaps in otherwise exact tests.** The build test
   indexes events `[0..3]` and `last` without asserting length, so
   an extra event between the log and the result passes; the stray
   line's message/level (`a stray tool line`, level `raw`) is never
   asserted. The flash test tolerates extra stage/log events.
   Overrides are tested with a single entry — no ordering, no `=`
   in a value, no empty value. Flash's default `full` mode is never
   asserted (only `update`). Storage/preseed result fields are
   barely read here (parsing is covered by
   `protocol_samples_test.dart`, so this is minor).

8. **Harness hygiene and untested failure shapes.** `setUp` ignores
   the `chmod` result (`:101`), so a chmod failure surfaces as
   misleading `engine_missing` failures. A non-executable file or a
   directory as the engine binary (permission-denied
   `ProcessException` → also reported as `engine_missing`) is
   untested. The subject never closes the child's stdin and the
   script never reads it, so an engine/tool prompting on stdin
   hanging until cancel is unpinned (subject file is separately in
   the queue). Malformed UTF-8 and a missing trailing newline on
   *stderr* are untested (stdout garbage is covered at `:256-268`).

## Mutation summary (all survived)

`prepare` mode hardcoded; all five `clean` kind flags deleted;
`--path` merged into one argument; empty `confirmSerial` dropped;
`locateEngine` path broken; spurious `engine_crashed` after an
engine error; SIGKILL escalation removed; `detect --watch` dropped;
`--packins` renamed `--bios`; empty imports kept. 10/10 survived,
16/16 tests green under each.
