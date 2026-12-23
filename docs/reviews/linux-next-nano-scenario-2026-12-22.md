# Adversarial review: `tests/e2e/nano_scenario.py` (1,076 lines)

Reviewed at queue base `373eaef6`. Current linux-next `5567085d`
adds `boot.shader_bundles` (+57/−1: validation, cache layout, one
call in `prepare`); it fixes none of the findings below. PR #164
(`af0ddc04`) does not touch the file. Findings stand at tip.
Review only, no fixes.

Evidence: static review against `nano_jail.py`, the scenarios
README, `test_nano_headless.py` (ScenarioFormat, RunnerWithAFakeNano,
RunnerChecks, NanoHeadless) and the host-tests workflow at base,
plus host probes of the extracted parser/`Events` (stubbed
`nano_jail`): every "probe-verified" case below was run. The
scenarios themselves were not played here (no nano-headless build
in this VM); CI wiring is traced from text.

Dedupe: the test_offline_mods and NanoRescue/NanoBiosWorker e2e
reviews covered their own suites' false confidence; the
NanoPlatform.h review covered Cap drift in shared code. This
review is about the scenario harness itself: what a green scenario
does and does not prove.

## Verdict

A well-built harness where it is strict: one step per line with
unknown-key refusal, line-numbered parse errors, a real jail, real
FIFO input, launch counted only from the fake launcher's event
(not the handshake, not a crash), exit-status and sanitizer
checks, unanswered-shell failure at the end, and a fake-Nano
end-to-end test of the runner itself. It genuinely runs in CI
(host-tests "Host scenarios", `tests/run.sh scenarios` fails
rather than skips). Its false confidence is in three places:
liveness is never asserted between steps, several checks are
instantaneous or match history rather than the step's own effect,
and the validator stops halfway — whole boot subtrees and most
operand types pass through to a host config that silently
defaults, so a typo'd scenario can run a different test than the
one written and pass.

## Medium-high

1. **Nano can exit 0 mid-scenario and the rest still passes.**
   `check_exits` (`:752`) fails only on signal/non-zero status,
   and is called only at `quit`, `child_exit` and the end of
   `play` (`:811-828`). Nothing asserts the process is alive
   before a step: `press`/`feed` write to FIFOs the runner holds
   open read-write (writes succeed with no reader), `set_prop`
   writes files, and `expect` event/prop/file conditions match
   state the dead process already produced. A clean early exit —
   the exact shape of a launch hand-off bug, or Nano deciding to
   quit — followed by stale-state expects and a `quit` step
   (`wait_for(lambda: not self.running())`, already true) is a
   green scenario. Symmetrically, `wait_for` (`:831-845`) notices
   the process died, re-polls once, and then keeps sleeping until
   the full deadline: a crash is reported as a 10 s timeout
   ("timed out waiting for …"), with the signal visible only in
   the appended context, and every later step's deadline is
   burned the same way before `check_exits` ever runs.

2. **Checks match history or an instant, not the step's effect.**
   `expect.event` matches any event since the current process
   started (`_expect`, `:961-980`); the first `expect_order`
   matches from the process start too (`_in_order`, `:947-959`,
   `order_from` only advances after an `expect_order`). A press
   that does nothing still satisfies `expect {event: show}` if a
   show happened at boot; authors must chain `after`/
   `expect_order` by hand, and nothing warns when they don't.
   The negatives are instantaneous: `expect_no_launch`,
   `expect_no_shell`, `expect_no_event` and `expect.none` poll
   once and pass if the forbidden thing has not happened *yet*
   (`:884-916`; `none` is documented "wait first", the others
   only by a README aside for `expect_no_launch`). And
   `check_shell` runs *before* `stop()` in `play` (`:819-822`),
   so shell commands Nano runs during shutdown — after the last
   step, on the quit path — are never checked for an answering
   rule at all.

3. **The validator stops halfway; typos silently change the
   test.** Probe-verified at base, all parse clean:
   `boot.barrier: "false"` becomes `True` (`host_config` does
   `bool(...)`, `:562`); `boot.display` and `boot.record_props`
   are not validated at all (`record_props: "sys."` passes
   through as a string where a list of prefixes is expected);
   device objects accept unknown fields (`keyz` for `keys`),
   duplicate nodes, `node: ".."`, and untyped
   name/bus/vendor/abs values; shell rules accept unknown keys
   and untyped `status`/`stdout`/`exact`/`default_status`;
   `volumes`/`emulators` interiors are unchecked (duplicate
   volume ids pass); `boot.devices: []` parses, then `press`
   indexes `layout.devices[0]`. Operand types are likewise
   unchecked, turning authoring errors into timeouts or crashes
   instead of parse errors: `present_count_at_least: "3"`,
   `exited: "false"` (truthy: waits for exit), prop condition
   `equals: 3` (never matches), `expect_file` with both
   `equals` and `contains` (equals silently wins) and
   `exists: "yes"`, `expect_shader.enabled: "false"` (expects
   enabled), `child_exit.after_ms: -5`, `within_ms: true`,
   modifiers on steps they don't apply to (`hold_ms`/`device`
   on `expect`, untyped `device` on `press`), and duplicate
   JSON keys in a step (last wins, `json.loads` default). The
   strictness that exists — unknown step/boot keys, event-match
   scalar check with its "would pass while checking nothing"
   rationale (`:282-288`) — shows the intent; it just doesn't
   reach the nested shapes.

4. **Scenario paths escape the jail.** `boot.files` keys need
   only start with `/` (`:335-341`); `JailLayout.resolve`
   keeps `..` components, so `/storage/../../tmp/x` is written
   outside the work folder by `prepare` (`:687-694`), and
   `/storage/../system/usr/x` bypasses the image-roots refusal
   the parser exists to enforce. The same hole is in prop keys
   (`boot.props`/`set_prop` keys become file names under the
   run dir: `../../evil` writes outside it), device nodes
   (`..`), and `expect_file` paths (reads outside the jail, so
   a scenario can assert on host files). Scenarios are trusted
   repo content, so this is not a security boundary — but the
   parser is the format's reference and its one confinement
   promise ("the image is mounted over these") is defeatable
   by spelling, and a stray `..` in a generated scenario
   writes to the CI runner's filesystem instead of failing.

## Medium

- **`child_exit.status` is parsed and ignored** (`:1040-1053`):
  the step waits for Nano to exit and restarts it whatever the
  status says; `{"status": "crash"}` parses (probe-verified).
  The one scenario using it says 0, so the field is currently
  decoration that looks like an assertion about the game's
  exit. Likewise `capture` and `barrier` are fire-and-forget
  control lines (`:918-921`) — a capture that never happens
  passes unless the scenario separately expects the `capture`
  event (boot_home does; the harness doesn't require it).
- **`Events` tailing breaks on truncation and non-object
  lines** (`:603-633`). Probe-verified: if the log is replaced
  shorter (offset past EOF), polls return nothing until the
  file regrows past the old offset, then resume mid-line
  (`unparsed` fragments, events silently lost). A JSON line
  that isn't an object (`[1,2]`) is appended as-is and later
  `e.get(...)` consumers raise `AttributeError`, masking the
  real failure. A partial final line from a crashed process is
  held and prepended to the restarted process's first line,
  corrupting its `start` event — which `since_start`,
  `presents` and the restart bookkeeping all key on.
- **Boot files can pre-seed the evidence.** `prepare` writes
  `boot.files` before `host.json` (overwritten, safe) but
  nothing stops a scenario writing
  `/run/thimsy/headless/events.jsonl` with fabricated
  `start`/`present`/`launch` events, which `Events` then reads
  as Nano's own; `persist.props` and the prop store are
  similarly writable past the `props` mechanism. Again trusted
  content — but it means "the fake launcher recorded a launch"
  is only as strong as scenario review.
- **Sanitizer net has holes the markers imply are covered.**
  `ASAN_OPTIONS` sets `detect_leaks=0` (`:720`) while
  `SANITIZER_MARKERS` lists LeakSanitizer; ThreadSanitizer's
  `SUMMARY:` line and UBSan reports without the literal
  `runtime error:` are unlisted; and caller `env` is merged
  *over* the sanitizer options (`:722`), so a test can replace
  `ASAN_OPTIONS` wholesale and disarm abort-on-error without
  the harness noticing. `check_exits` also re-scans the whole
  log and re-raises the same reports on every call (only exit
  statuses are deduplicated via `checked_exits`).
- **`expect_shader` spawns the tool per poll, and once eagerly.**
  The failure message is built before `wait_for` runs
  (`:873-875`), so `shader_settings()` executes even if the
  condition would hold immediately; inside the wait it runs on
  every 20 ms poll, each with a 30 s subprocess timeout that
  ignores `within_ms` and `time_scale` — a hung tool blows the
  step deadline by up to 30 s, and a slow one turns the poll
  loop into process-spawn churn. `parse_shade_settings`
  silently last-wins duplicate keys and ignores malformed
  lines (`:138-145`).
- **Time handling is inconsistent.** `press` sleeps `hold_ms`
  unscaled (`:1034-1038`) while `feed` holds, `wait_ms` and
  deadlines scale with `time_scale`; on a scaled-up slow CI
  run the key hold stays 80 ms real time. `input_events`/
  `raw_events` stamp wall-clock `time.time()` (can go
  backwards; `usec` can round to 1,000,000) in native
  `struct input_event` layout (`llHHi`, `:590-600`) — correct
  on 64-bit Linux, silently wrong anywhere else, with the
  layout test skipped rather than failed off that platform.
  `frames` computes its target from `presents()` before
  granting (`:913-916`); with the barrier off, presents
  between the count and the grant make the step wait for
  frames it didn't grant, or pass on frames from before it.
- **Hand-maintained mirrors drift.** `CAP_FIELDS` is four of
  `NanoPlatform.h`'s ~30 Caps (`:121`) — a scenario cannot set
  any other Cap, and `LINUX_CAPS` hardcodes Linux's shader
  answers where `Capabilities.cpp` makes `CustomShaders`
  marker-conditional. `KEYS`/`ABS`/`MENU_SUMMON_EVENT`/
  `DEFAULT_PAD` duplicate Nano's input tables and padd's
  summon code with no cross-check; `SETTINGS_RULES` answers by
  prefix with trailing spaces (`:71-77`), so a command spelled
  without the trailing argument falls through to
  unexpected-shell. None of these is verified against its
  source in this file's tests.
- **`event_matches` conflates bool/int/float** (`:242-244`):
  probe-verified `{"on": true}` matches `{"on": 1}` and
  `{"n": 1}` matches `{"n": true}` (Python equality), so an
  event field changing type between bool and int — exactly
  what a seam refactor might do — passes every scenario that
  asserts it. `launch_matches` core is a basename substring
  and `rom_endswith: ""` / empty `expect_launch: {}` match any
  Core launch (`:1023-1032`).
- **Failure paths can mask the failure.** `play`'s `finally`
  calls `stop()`/`stop_http()` unguarded (`:825-828`):
  `abort_stuck` lists `/proc/<pid>/task` without a guard
  (`:781`), `stop`'s final `proc.wait()` has no timeout
  (`:805-807`), and `context()` itself calls `abort_stuck`
  as a side effect of formatting (`:1064-1066`) — an exception
  in any of these replaces the scenario failure being
  reported. `start()` increments `starts` before spawning and
  trusts the count of `start` events (`:719-733`): a Nano
  that emits `start` then dies is "started", and a duplicated
  `start` event shifts `start_index` past real events.
- **HTTP fixture root is never cleaned** (`:701-711`):
  `write_http_root` writes into `<work>/http-root` without
  removing prior contents, so a reused work folder serves
  stale files a scenario didn't declare; file/dir collisions
  between `files` and `zips` entries (one path a file, another
  beneath it) fail with raw `OSError`/`IsADirectoryError`, not
  `ScenarioError`. `_file_holds` reads the whole file on every
  poll and treats a directory or FIFO as "does not exist"
  (`:982-993`), so `exists: false` passes on a directory.

## Checked / cleared

- Step grammar strictness where present: exactly one step key,
  unknown keys refused, boot only first, line-numbered errors,
  event-match scalar guard, http path relativity and
  files/zips collision check, settings store/key validation,
  feed item validation, image-roots refusal for plainly
  spelled paths.
- Launch semantics: counted only from the fake launcher's
  `launch` event, consumed once matched, earlier process's
  launch doesn't recount (RunnerChecks pins all three);
  handshake shown in failure messages without counting.
- Exit/sanitizer/shell gates exist and are tested end-to-end
  against a fake Nano (crash-is-not-a-launch, sanitizer report
  fails, stuck Nano lists threads, unanswered shell fails,
  `unexpected: allow` opt-out explicit).
- CI truth: `tests/run.sh scenarios` builds nano-headless and
  fails rather than skips when binary/jail/scenarios are
  missing; host-tests runs it per PR; pending scenarios are
  parsed and named with reasons, played when named explicitly.
- `expect_order`/`expect_no_event` mark semantics are
  deliberate and unit-tested, including the negative counting
  from the first matched event.

## Refactors, in leverage order

1. Liveness as a harness invariant: assert the process is
   running before each step (except where exit is the point),
   fail `wait_for` immediately on death with the exit status,
   and run `check_shell` after `stop()` as well as before.
2. Make checks step-scoped by default: `expect.event` and the
   first `expect_order` look from a mark set at the previous
   step (opt out explicitly for boot history); negatives take
   a settle window instead of an instant poll.
3. Finish the validator: type-check every operand and nested
   boot subtree (display, record_props, devices, shell rules,
   volumes, emulators), refuse unknown nested keys and
   duplicate JSON keys, validate modifiers per step — parse
   errors with line numbers, never timeouts, for authoring
   mistakes.
4. Confine scenario paths: refuse `..`/empty components in
   `boot.files`, prop keys, device nodes and `expect_file`
   (the `_relative_path` check already exists for http), and
   refuse `boot.files` under the headless dir.
5. `Events` robustness: detect truncation (size < offset →
   resync), drop or wrap non-object lines, flush partial line
   on process death; type-strict `event_matches`.
6. Honour or delete `child_exit.status`; require a `capture`
   acknowledgement; scale `press` holds; spawn
   `thimsy-shade-settings` at most once per poll interval with
   the step's remaining deadline as its timeout.

## Gaps

Static review plus parser/`Events` probes; scenarios not played
here (no nano-headless build in this VM), host-side C++ parsers
(HostConfig, FakeEvdev, FakeLauncher) read only where the
Python mirrors them, dedupe by prior report text. Relay posting
was attempted first and timed out unapproved; this report was
posted via the GitHub connector instead.
