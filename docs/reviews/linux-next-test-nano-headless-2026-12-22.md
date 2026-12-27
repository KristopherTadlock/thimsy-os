# Adversarial review: `tests/e2e/test_nano_headless.py` (1,022 lines)

Reviewed at queue base `373eaef6`. Current linux-next `b9d9665c`
changes it +53/−4 (shader-bundle format/host cases, a few more
bad-input rows, overlay-layer/exit-status rows); it fixes none of
the findings below. PR #164 (`af0ddc04`) does not touch the file.
Findings stand at tip. Review only, no fixes.

Evidence: static review against `nano_scenario.py`, `nano_jail.py`,
`nano/test/host/glstub/gen.py`, the 24 scenarios, `tests/run.sh`
and the host-tests workflow at base, plus local runs from a base
extract: the 30 quick tests pass (0.6 s); twelve subject mutations,
ten stayed green (listed below). The 10 slow jail/fake tests were
also attempted here: all 10 failed in 90 s because this VM's
`Jail.available()` says yes while mounting `/proc` is refused
(finding 3). Real scenarios were not played (no nano-headless
build here); CI wiring is traced from text and the unittest loader.

Dedupe: the `nano_scenario.py` review covered the harness's own
false confidence (liveness, history/instant checks, half-finished
validator, jail-path escapes, `Events` tailing, sanitizer-marker
holes, mirror drift) — cited, not re-raised. This review is about
this test file: what its green does and does not prove, and which
of it CI ever runs.

## Verdict

The individual tests are mostly well aimed — exact host-config
values where asserted, a real jail probe, a fake Nano speaking the
protocol end to end, recorded-event checks for launch/order/exit
bookkeeping, and a scenarios mode that fails rather than skips.
The false confidence is structural: the failure-path half of the
suite is in classes no CI mode selects, the one CI scenario test
never asserts how many scenarios it played, and several contracts
(host-config defaults, mount plan, jail layout tables) are asserted
through the subject's own constants or not at all, so drift is
green.

## Medium-high

1. **The slow failure-path classes run in no CI mode.**
   `JailRun` (`:589`) and `RunnerWithAFakeNano` (`:746`) are
   `@util.slow`: they run only in `tests/run.sh slow|all`. CI runs
   `quick` (this file's 30 quick tests), `nano`, `linux`, `cxx`,
   and `scenarios`, which selects `-k NanoHeadless` — verified
   with the loader: exactly one test,
   `NanoHeadless.test_scenarios`. So the jail probe (read-only
   binds, writable trees, `/proc` is the jail's), the fake-Nano
   end-to-end runner test, and every failure-reporting path —
   crash-is-not-a-launch (`:807`), sanitizer report fails
   (`:813`), stuck-at-quit thread listing (`:821`), unanswered
   shell (`:771`), overlay/feed (`:783`) — are exercised nowhere
   in CI. Real scenarios cover the happy jail/runner path, so a
   regression in how failures are *reported* (the thing you rely
   on when a scenario goes red) ships green. The same selection
   shape means marking a quick class `@slow`, or deleting tests,
   silently removes them from CI: there is no count floor
   anywhere in the file.

2. **`test_scenarios` never asserts that anything played.**
   `NanoHeadless.test_scenarios` (`:1002-1022`) iterates
   `scenario_names(...)` and `continue`s past pending scenarios;
   nothing counts played vs skipped. `scenario_names`'
   required check (`:47-58`) only refuses an empty *name list*.
   Probe-verified by simulation: if `pending.json` listed all
   24 scenarios, required mode plays zero and passes, while
   `tests/run.sh scenarios` prints "every scenario played
   passed". Short of that, the floor is
   `test_every_scenario_parses`'s `>= 4` files (`:129`, against
   24 today) plus the named design scenarios' step-kind
   presence (`:138-164`) — deleting most scenarios, or hollowing
   one out to the pinned kinds, is green. Pending entries need
   only a >20-character reason (`:121-125`): no cap, no owner,
   no expiry, so the pending list can only grow by accretion.
   `THIMSY_SCENARIO=<one>` in required mode likewise passes the
   mode having played one scenario (intended locally; the mode's
   green message does not distinguish it).

3. **`Jail.available()` is a weaker probe than the jail, and
   the tests trust it.** The probe (`nano_jail.py:369-383`)
   checks unshare exists and a tmpfs mount works; the jail also
   needs a pid namespace, `--mount-proc`, chroot and overlay.
   Verified live in this VM: `available()` returns true,
   `unshare … mount /proc` is `Operation not permitted`, and
   all 10 slow tests failed after burning their timeouts
   (90 s total) instead of skipping — each reported as a
   scenario timeout ("timed out … waiting for nano-headless's
   start event"), not as "jail unavailable". `JailRun`,
   `RunnerWithAFakeNano` and `NanoHeadless` setUps
   (`:593-595`, `:752-757`, `:989-999`) all gate on this probe,
   so on a host where proc mounting is refused (AppArmor
   variants, containers) CI's required mode fails as 23 opaque
   scenario timeouts rather than one clear jail failure.

4. **Host-config defaults are unasserted; five mutations stay
   green.** `test_host_config` (`:299-361`) pins devices, shell
   rules, caps, volumes/emulators pass-through and settings,
   but never the defaults the C++ `HostConfig.h` parser relies
   on. Mutation-verified against the 30 quick tests, each
   green: display default 1280×720→640 wide, `record_props`
   default `[""]`→`[]`, the events file path renamed,
   shell `default_status` 127→0, device `bus` default changed.
   `control`/`run_dir`/`log_file` paths, `barrier`'s default,
   device name/vendor/product/version defaults and abs
   value/fuzz/flat/resolution pass-through are likewise
   unasserted. And the settings-rules expectation is built from
   the subject's own `SETTINGS_RULES` (`:326-329`), so editing
   a rule's match/status/stdout updates the expectation with
   it — the one place the test could pin the answers shared
   code depends on, it mirrors them.

5. **`Events` and most of `HeadlessRun` have no quick test at
   all.** The file never references `Events`; `RunnerChecks`
   stubs `run.events.poll = lambda: []` (`:866-867`), so event
   tailing (partial lines, truncation, non-object lines — the
   harness review's finding) is untested here in any mode.
   `prepare`/`start`/`stop`/`wait_for`/`do` dispatch are
   reached only through the slow fake (finding 1) or real
   scenarios. Step kinds `events`, `expect_order`,
   `expect_shader`, `expect_no_launch` and `wait_ms` never
   appear in the fake scenario (`:727-743`); `expect_order`
   and `expect_no_launch` are unit-checked only as `_in_order`/
   `_launched` over hand-set state (including hand-setting
   `start_index`/`launch_from`/`order_from` to what `start()`
   "would" set, `:906`, `:947`), and `expect_shader` only as
   the pure matcher (`:363-375`) — the subprocess, polling and
   failure-message path is scenario-only.

## Medium

- **Jail plan/layout asserted through the subject's tables.**
  Mutation-verified green: dropping `"misc"` from `DATA_DIRS`
  (the test iterates `nano_jail.DATA_DIRS`, `:531`), dropping
  `urandom` from `DEVICE_NODES` (only `/dev/null` is asserted,
  `:455`), removing the fonts bind (no test sets `fonts`),
  dropping proc's `nosuid,nodev,noexec` options (setup-script
  checks are substrings, `:485-502`). `fake_host` is one shape
  (merged-/usr, real `lib64`): `lib32`/`x32` present, real
  `bin`/`sbin` dirs, symlinked `etc`/`lib`, missing `etc`, and
  `binary_dir=None` (no `/opt/nano`) are unpresented;
  `aslr_off=True`, env/argv quoting beyond one `$` path and one
  spaced value, and overlay `ro` are unasserted. `test_build`'s
  idempotence is a second `build()` with no assertion after it
  (`:540`); stale files/symlinks in a reused root, fifo modes,
  and `Fifos` close/unknown-node/partial-write behaviour are
  untested. Props round-trip never presents `\r` (dropping
  `\r` escaping is mutation-green), `=`/unicode/empty values,
  or a malformed persist file; the persist file's first line
  is skipped unchecked (`:512`).
- **GlstubGen tests the saved-nm path only.** `run_nm` and
  `main`'s `--objects`/`--defined-objects` (the form the build
  actually uses) are never run; `parse_nm` is presented only
  `U`/`T`/`W` (dropping `W` from `DEFINED_TYPES` is caught;
  `C`/`i`/`u`/local-`t`/versioned-defined/malformed lines are
  not), and narrowing `GL_NAME`'s digit arm is mutation-green.
  `generate` is checked for three lines, the count and one
  name; the names array's full contents/order, empty input and
  duplicate names are unasserted. `test_glue_names_are_not_generated`
  (`:107-117`) regex-scrapes `glue.c` (79 names today, all
  found) but asserts only that two are present and all match
  `GL_NAME` — a definition style the regex misses (multiline
  signature, pointer return) silently leaves the checked set,
  and nothing ties the scraped names to `generate`'s exclusion
  of defined symbols.
- **`test_errors` is one-directional.** ~70 bad inputs
  (`:178-262`) assert only that `ScenarioError` is raised — not
  the message, line, or reason, so a rejection for the wrong
  cause passes — and most have no valid counterpart, so a
  validator that over-rejects shapes no current scenario uses
  stays green. Boot fields `display`, `record_props` and
  `barrier` appear in no scenario's boot (12 of 15 fields are
  used across the 24) and have no positive parse/host-config
  case here either (finding 4). `test_the_design_scenarios_exist`
  pins step-kind presence, not assertion strength: an
  `expect_launch` of `{}` or a `capture` nobody checks would
  satisfy it.
- **The fake is more compliant than Nano, and its checks are
  substring-deep.** `FAKE_NANO` (`:651-725`) presents every
  10 ms, captures always succeed 2×1, shell matching is its own
  `startswith` (the `exact` flag is ignored, status always 0),
  and it reads only `devices[0]`. Failure tests assert message
  substrings (`"launch"`, `"timed out"`) that a wrong-cause
  failure also contains; none asserts the process is gone
  after a failure except the stuck test. Clean early exit,
  crash after launch, stuck at start/`child_exit`, ASan
  anywhere but quit, and `events`/`expect_shader`/`http`
  through `HeadlessRun` (http is unit-tested as write+serve
  only, `:264-289`, zip never fetched over HTTP, no 404) are
  unpresented — the harness review's liveness finding has no
  test here that would catch it. The fake and the runner share
  the native `llHHi` input-event layout assumption, so on a
  32-bit host both are wrong together and pass; only the two
  layout unit tests skip there (`:386`, `:407`), the slow
  classes do not.
- **Selection/env edges in `NanoHeadless` are unpinned.**
  `THIMSY_SCENARIOS_REQUIRED` counts only the exact `"1"`
  (any other value silently re-enables skipping); `BINARY`
  is checked with `isfile`, not executable, so a non-executable
  or stale binary fails per-scenario instead of in setUp;
  `THIMSY_HEADLESS_TIME_SCALE` is parsed with bare `float()`
  (0/negative/garbage untested); assets/fonts env pass-through
  is unasserted; scenario discovery is `*.jsonl` in one
  directory only (uppercase extension or a subdirectory of
  scenarios is invisible to both the player and the parse
  test). `test_scenario_selection` (`:166-176`) covers the
  pure helper well; the loop around it is the untested part
  (finding 2).

## Checked / cleared

- Quick suite genuinely runs in CI (`tests/run.sh quick`
  discovery) and passes at base: 30/30 in 0.6 s from a base
  extract. Scenarios mode fails rather than skips on missing
  binary/jail/scenarios, removes stale binaries before
  building, and `-k` matching nothing exits 5 (verified), so a
  renamed class cannot silently empty the mode.
- `scenario_names` typo/required logic, pending names existing
  on disk, every scenario parsing with a boot first and a
  JSON-serialisable host config, design-scenario kinds present.
- Launch bookkeeping: handshake alone is no launch, earlier
  process's/matched launch does not recount, kind/package/
  core/rom matching table, order marks, exit-status and
  UBSan-marker reporting once-only (`RunnerChecks`, `:859-980`).
- Jail plan basics: tmpfs first, binds read-only and never
  `/`/home, proc before asset mkdir/bind, image-file overlay
  over assets with traversal refusal, props merge/escape for
  `\n`/`\\`, FIFO never-EOF semantics.
- Fake-Nano happy path: barrier/frames/capture/press/launch/
  child-exit restart (`starts == 2`), overlay feed lines exact,
  overlay-over-game and after-game prop clearing.

## Refactors, in leverage order

1. Run the slow classes in CI: add `JailRun` +
   `RunnerWithAFakeNano` to the scenarios job (they need the
   same jail the job already enables), and add a test-count
   floor per class/mode so selection changes are visible.
2. Assert played count in `test_scenarios` (played ==
   names − pending, or a floor near today's 23), cap pending
   as a fraction, and make the run.sh green message state how
   many played.
3. Make `Jail.available()` probe what the jail uses (pid ns +
   mount-proc + chroot, ideally a trivial jail run), so
   unavailability is one skip/clear failure, not 23 timeouts.
4. Pin the host-config contract whole: one exact expected
   `host_config({})` dict and one fully-populated boot, with
   `SETTINGS_RULES` written out literally in the test.
5. Quick tests for `Events` (partial/truncated/non-object
   lines) and for `do()` dispatch of the kinds the fake
   scenario lacks; fake-Nano modes for clean early exit and
   crash-after-launch.
6. Mutation-proof the tables: literal `DATA_DIRS`/
   `DEVICE_NODES`/mount expectations, fonts/binary-dir plan
   cases, `gen.py --objects` against real `nm` output.

## Gaps

Static review plus local quick/mutation runs and the slow
attempt above; real scenarios and the fake/jail slow classes
were not run to green here (jail unavailable in this VM, no
nano-headless build), CI selection traced from workflow/run.sh
text and the unittest loader, dedupe by prior report text.
