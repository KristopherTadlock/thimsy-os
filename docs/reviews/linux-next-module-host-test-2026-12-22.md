# Adversarial review: `linux/src/thimsy-session/tests/module_host_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (652 lines, 19 tests). The test file is
byte-identical at linux-next tip `fe5b0e7a`; the subject moved only by a
`watchFd` priority flag, a `portRuns` passthrough, a new
`ModuleHost::stillClosing` verb and a `gamePidAllowed` signature change,
none of which this file exercises either, so all findings stand at tip.

Deduped against the `Session.cpp`, `launch_test.cpp`, `audio_route_test.cpp`
and `leds_test.cpp` reviews (the host used as a harness there; fd watching,
launch holding and `closeGame`/`releaseDrive` are presented in the launch,
dual-screen and usb suites, not here) and the `requests_test.cpp` coverage
of `doneValue` truncation, `RequestFilter` and `parsePowerctl`. What
follows is what this file itself pins and does not.

Evidence: full read of the test, `core/Module.h`/`.cpp`, `core/Requests.cpp`,
`io/Netlink.{h,cpp}` and the Makefile/CI wiring (`tests/run.sh cxx` runs
thimsy-session's `make check`, whose wildcard picks this program up, so it
gates in CI). The suite was built from a base extract under ASan/UBSan with
`makeModules()` stubbed to two sorted modules (the real link pulls every
module; the stub only affects the `ModuleList` case, noted below) and run:
19/19 passed. 24 mutation probes against `Module.cpp`/`Requests.cpp`:
**16 stayed green**, 8 went red.

## Verdict

The right shape and several exact oracles: verb claims and longest-prefix
matching, built-ins winning over module prefixes, declare order proven by
who holds `probe:`, a failed start's verb answering an error and its timer
dying with it, a throwing uevent handler not stopping the next module,
change-only key watches with removal, persist-prefix add/change/remove,
timers on a fake clock at the exact deadline, sleep-step rank order, and
environment contributions in name order. The weakness is fixture shape:
one fully-instrumented module (Probe), one that only throws and refuses
(Alpha) and one that fails to start (Broken), each presenting a single
dialect of every surface — so ordering, composition between modules, and
every failure arm that needs a second actor are largely unpinned, which is
where the 16 green mutations live.

## Medium-high

### 1. Lifecycle order and failed-start composition are mostly unpinned

Alpha has no `start`/`stop` observation and Broken declares only a verb, an
`extcon` subsystem and a persist key that Probe's prefix also covers, with
no sleep step, environment, doze reason or key watch of its own. Mutations
that stayed green: starting modules in reverse name order; stopping in
forward order instead of the documented reverse; `stop()` not idempotent
(the fixture's `TearDown` calls it a second time in two cases and cannot
tell); a second module with a duplicate name being allowed to run;
`watchesPersistKeys()` counting a failed-start module (Probe masks it, so
the session would add the persist inotify watch for nobody); and
`sleepSteps()` including a failed start's hooks (Broken has none to
include). Only the subsystem exclusion went red. Unpresented shapes in the
same area: `declare` throwing, `start` throwing rather than returning
false (its timers, verbs and hooks then), a null or empty module name, and
a failed module's environment/doze contributions being excluded — `call()`'s
running check is witnessed only by Broken's uevent `ADD_FAILURE`.

### 2. Timers are presented in one shape: one module, one id, rescheduling itself

Exact-deadline firing and late-tick behaviour are pinned (making the due
test strict went red), but: replacing a timer by setting the same id again
(keeping the old deadline stayed green), `cancelTimer` as a no-op (green),
due timers running in map order instead of deadline order (green — only
one timer is ever live), and `nextDeadline()` returning the latest instead
of the earliest (green, same reason). `timerSet`, a timer set in the past
or with a negative `setTimerIn`, a throwing `onTimer`, a timer set or
cancelled from inside `onTimer` (the due-list snapshot means a due-now
timer waits for the next tick — a real semantic nobody has written down),
and `setTimer` after `stop` are all unpresented. The session's epoll
timeout is `nextDeadline()`, so the earliest-deadline property is the one
that matters most and the one with a single live timer behind it.

## Medium

- **Request failure arms.** A throwing `onRequest` answering `"ok"`
  instead of `error:<name> failed` stayed green (Alpha throws only on
  uevents); an out-of-range or negative `Request::module`, a garbage
  result string passed through untouched, and a deferred `""` that is
  never answered, answered twice, answered for a request the module never
  took, or answered after `stop` are unpresented — the host keeps no
  deferred-answer bookkeeping at all, and `Session::answer` guards only
  `wantsAnswer`, so each of those writes the done key. Modules are trusted
  in-process code, but the contract the test documents ("answered later")
  has no negative side.
- **Children and the session passthroughs.** `FakeServices::spawn` always
  succeeds with a fresh pid; a `-1` spawn, a throwing exit callback, an
  exit delivered after `stop` (the guarded callback drops it via
  `call()`), spawning with no callback, and every `SpawnSpec` field except
  `argv` are unpresented. `tool()` always answers `/tools/<name>`, even for
  an absolute path. `Context::log`/`kmsg` name prefixing, `family()`,
  `fakeHw()`, `gamePgid()` and `nanoRunning()` are never called by any
  fixture module, so the passthrough layer is asserted nowhere in this
  file.
- **Key watches in one dialect each.** Exact run key and persist prefix
  are covered; deleting the exact-persist branch of `persistChanged()`
  stayed green, and a run-key prefix, a `*` pattern through the host, two
  watchers of one key (one throwing), and the `isPersist` edge patterns
  (`persist*`, `per*`, bare `persist`) that decide which inotify watch a
  key is seen through are unpresented. `hearNextWrite` is pinned for the
  same-value case, but it erases the shared `seen_` entry globally: any
  module can make every watcher of a key hear its next write, and on a
  key whose value is empty/removed it does nothing at all (`check()`'s
  never-seen-empty arm — deleting that arm also stayed green, so neither
  semantic is pinned).
- **Env and subsystem edges.** Appending to a set-but-empty variable
  gaining a leading separator, and `setEntry` truncating a value at its
  second `=` (a `gpu.json` entry like `X=a=b`), both stayed green;
  custom separators, unset-then-set ordering, and empty values are
  unpresented. The verb table itself is well pinned (bare-word boundary,
  longest prefix, claimed/built-in/sequence-number refusals all went red
  when broken), but a module argument containing a space (allowed) or
  UTF-8 (refused, with the built-in's misleading error), and
  `rawSubsystem` with a duplicated `SUBSYSTEM=` field (first wins) or the
  key in the header field, are not. Composed shape worth naming: an empty
  `SubsystemFilter` wants everything, and `Session` builds it from
  `modules_.subsystems()`, so "no module wants any subsystem" and "no
  filter" are the same object — every uevent passes the netlink filter
  and is dropped by the host instead. The test asserts the empty-filter
  half as intended and cannot see the composition.
- **The build's module list has no identity.** `ModuleList` asserts the
  list is sorted, named and non-empty per module, but not that it is
  non-empty as a list or contains any known module: a broken
  `modules.inc` generation (empty wildcard, wrong directory) yields an
  empty list, the session runs with no modules at all, and this case —
  the only one that calls the real `makeModules()` — stays green, as do
  the per-module suites, which construct their modules directly. The
  comment's "names itself after its file" is also unchecked and
  uncheckable from the list alone. (Here the case ran against the stub;
  the empty-list shape is by construction.)
- **The fake reimplements composition it should witness.**
  `FakeServices::gameEnvironment` hard-codes the session's GPU-variable-
  then-modules order, so a change to `Session::gameEnvironment`'s real
  order (GPU pack, modules, proxy) cannot go red here; the nano
  environment case sets `ALSA_CARD` before the modules although the
  header says the session sets it after them unless a contribution did.
  `tempDir()` failure returns `""`, after which the store roots become
  `/storage/.config/...` and `/run/thimsy/props` on the real filesystem —
  in a root CI container that opens (and the destructor then does not
  remove) real paths; the `device.json` parse result and every
  `store().set` in `SetUp` are unchecked, and `removeTree` ignores all
  errors.

## Medium-low

- Doze reason first-module-wins stayed green when inverted to last-wins
  (only Probe ever holds one); a throwing `dozeReason`, and a reason
  containing a newline, are unpresented. Sleep steps: equal ranks across
  modules, duplicate ids, an invalid hook index to `runSleepStep`, and a
  throwing sleep step are unpresented; only Probe declares steps, so
  cross-module hook ordering is unwitnessed. A throwing
  `nanoEnvironment`/`gameEnvironment` leaving its partial contribution in
  place is unpresented. Uevent delivery for a duplicated subsystem
  declaration (delivered once, by `find`) and an empty-string subsystem
  (filtered out of `subsystems()` but still matched by `uevent("")`) are
  unpresented. No count floor: deleting a case, or the file, reduces the
  Makefile's summed total without failing anything.

## Cleared

- Verb table: claimed, built-in bare, built-in-with-argument, sequence
  number, space, leading colon and empty refusals; longest-prefix match;
  bare word taking itself or `word:arg`, never `wordx`; built-ins winning
  over a module's `reboot:safe`; unnumbered module done value; control
  bytes refused.
- Declare order by name (Alpha holds `probe:`), refused verbs logged with
  reasons, failed start excluded from `names()`/`subsystems()`, its verb
  answering `error:Broken is not running`, its timer removed.
- Deferred answer delivered with its sequence number; uevent subsystem
  routing and throw isolation continuing to the next module; key
  change-only, same-value silence, removal as `""`, unwatched keys;
  `hearNextWrite` exactly once; persist prefix change/add/remove with
  sorted delivery; timer exact deadline, late tick runs once and
  reschedules from now, `kNever` after stop; sleep-step ranks, clamping
  at both ends, doze running no module steps and the post-doze sleep
  running them; environment name order with later replacing earlier,
  armhf/aarch64 `LD_PRELOAD`, hook-off; child spawn argv and exit
  callback, `ctx.request` and error passthrough; nothing delivered after
  stop (uevent, key, timer, doze).
- Key patterns (exact, `.` prefix requiring a suffix, `*` prefix, empty
  pattern), `Env` set/replace-in-place/append/prepend/unset and bad-name
  and newline refusals, subsystem filter membership and the
  value-contains-the-key `rawSubsystem` case.

## Refactors, in leverage order

1. Instrument Alpha and Broken like Probe (start/stop order log, sleep
   step, environment, doze reason, a persist key nobody else watches),
   and add duplicate-name, declare-throws and start-throws fixtures, so
   lifecycle order and failed-start exclusion are witnessed per surface.
2. A second timer actor: two modules with interleaved deadlines, replace
   and cancel, past/negative delays, throwing and reentrant `onTimer`;
   assert `nextDeadline()` is the earliest with several live.
3. Failure injection in `FakeServices`: spawn returning -1, exit after
   stop, `tempDir` failure asserted rather than falling through to real
   paths; check the `device.json` parse and `SetUp` store writes.
4. Request negatives: throwing handler, out-of-range module, deferred
   answer twice/never/after stop — or document that deferred answers are
   untracked by design and pin that.
5. `ModuleList`: assert non-empty and at least one known module by name,
   so a broken `modules.inc` cannot ship a module-less session green.
6. Key-watch dialects: exact persist key, run-key prefix, `*` pattern,
   two watchers with a thrower, `hearNextWrite` on an empty key and by a
   non-watcher.

## Gaps

Built and run from a base extract with `makeModules()` stubbed (two sorted
modules), not through the Makefile's full module link or `make check`;
the `ModuleList` empty-list claim is by construction. Mutation probes
were named single edits to `Module.cpp`/`Requests.cpp`, restored after
each, not exhaustive. No device, netlink or session run; `Session.cpp`
composition read at base. Tip assessed by diff; dedupe by prior report
text.
