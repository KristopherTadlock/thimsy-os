# Adversarial review: `linux/src/thimsy-session/src/core/Module.h`

Queue base `373eaef6` (480 lines). At linux-next tip `3f3bc53d` the file
is 492 lines: `watchFd` gains `priorityOnly`, `Services`/`Context` gain
`portRuns`, and `Module`/`ModuleHost` gain `stillClosing`. All findings
stand at tip; `portRuns` is one more instance of finding 1 and
`stillClosing`'s default is one more instance of finding 2. Review only;
no fixes.

Evidence: full read of the header at base and tip, `core/Module.cpp`,
the `Session.cpp` `Services` overrides, and module call sites for the
launch/screen verbs. The header syntax-checks standalone from a base
extract (session + libthimsy include paths). Probe-verified against the
extract: `Context` is copy-constructible and copy-assignable;
`Env::append("PATH", "")` on `/bin` yields `/bin:`, `prepend` yields
`:/bin`, and appending empty to an unset variable creates it empty; a
default `GameInfo` has empty `hook`/`display`/`kind`.

Deduped against the `core/Module.cpp` review (failed-start cleanup,
`stop()` launch give-back, key-delivery generations, throw-as-decline
loops, second `start()`, watch-pattern edges, fd identity, `Env`
dedupe, `launchJail` null out-pointers, `setTimerIn` overflow), the
`module_host_test.cpp` review, and the `Session.cpp` review (no
per-module capability scoping on `Context`, stopped guards): cited
where this header is the other half, not re-raised.

## Verdict

The seam is right and unusually well documented: one file pair per
module, declarations once, every call on the session's one thread,
name order stated as both routing and environment order, the launch
hold's owner-first shape and the lease descriptor's keep-open rule
spelled out, and the header compiles on its own. The weaknesses are
contract edges the documentation does not reach: load-bearing
`Services` and `Module` methods default to silent success, so an
implementation that forgets one compiles complete; `Context` can be
copied out of the lifetime the header promises; reentrancy is real
(`onLaunchReady` inside `holdNanoForLaunch`, a request or key write
reentering delivery) but nowhere stated as a rule a module author
must code against; and several value types (`GameInfo`, `Env` list
joins, `Declarations`) accept shapes their own comments say do not
occur.

## Medium

### 1. Load-bearing `Services` methods default to silent no-ops, indistinguishable from "unsupported"

`holdNanoForLaunch` refuses by default and `watchFd` returns false —
both fail closed. The rest fail open: `cancelLaunch()` and
`launchEnded()` do nothing, so a `Services` that forgets them leaves
Nano held (or never restarted) with the module told nothing;
`launchJail()` leaves both vectors empty, which the comment defines
as "no jail", so a forgotten override and a deliberate no-jail device
are the same value, and the launch's stage and game run unmasked;
`giveNanoLog()` returns false, documented as "the plain open", so
root creates the log in Nano's folder — the exact outcome the method
exists to prevent — again with no signal; `wakeScreen()` /
`keepScreenOff()` / `screenKeptOff()` default to a screen that never
wakes and is never kept off. `Session` overrides all of them today,
and the defaults exist so a test fake need not; but the interface
cannot tell a fake from a second production `Services` (a rescue or
fake-hardware session) that simply has not grown the method yet, and
nothing at the call site can either — `Context` forwards and the
module proceeds. Tip's `portRuns(bool)` adds another: a `Services`
without it silently never tells padd a port is running. The pattern
is the one the Router.h review filed for host callbacks; here two of
the defaults (`launchJail`, `giveNanoLog`) are privilege boundaries,
not conveniences.

### 2. The same shape on the module side: forgetting an override is a decision

`Module`'s defaults are mostly safe (`onRequest` answers
`error:not handled`, `closeGame` returns 0 = not taken), but
`releaseDrive()` defaults to `""` — "lets the eject go on" — so a
module that holds a mount of the drive and never overrides it (or
whose override is misspelled into an overload, which the compiler
accepts because nothing forces `override` in a new module file) is
indistinguishable from a module that checked and let go; the eject
proceeds over the held mount, the outcome the verb exists to
prevent. `dozeReason()` defaults to no reason, so a module doing
work it forgot to declare is slept through. Tip's `stillClosing()`
defaults false, so a module with parked work that has not grown the
method is not waited for at shutdown. There is no way for the host,
or a reviewer of a new module file, to tell "considered, nothing to
do" from "never considered" — the declaration surface a module
*does* fill in (`Declarations`) has no entry that says "I hold
mounts" or "I hold a doze", so the host cannot even warn.

### 3. `Context` escapes its stated lifetime: it is copyable, and its thread rule is unstated

"It stays valid while the session runs" is the whole lifetime
contract, but `Context` has a public implicit copy constructor and
copy assignment (probe-verified): a module can copy its `Context`
into a helper, a thread, or a spawn exit callback, and the copy
holds a raw `ModuleHost*` and entry index with no validity check on
most methods. After `stop()` — or after the host is destroyed, which
the header does not forbid doing without `stop()` — the copy's
`request`/`spawn`/`answer`/`log` dereference `host_->services_`
through a dead or stopped host (the stopped guards that exist cover
timers, fds and the launch hold only; that half is the Session
review's). Separately, "every call into a module happens on the
session's one thread" states the host's side, but nothing states the
converse for `Context`: that a module must only call it from that
thread. A module with its own worker (the shape several io helpers
already take, holding a `Context&`) that calls `ctx.request()` or
`ctx.setTimer()` off-thread races `timers_`, `seen_` and `fds_`,
which have no locking, and the header gives the author no sentence
to violate. Deleting the copy operations and stating the thread and
after-`stop()` rules would make the promise the comment already
makes enforceable.

### 4. Reentrancy is load-bearing but undocumented

Several `Context` calls can deliver a callback into the same module
before they return, and only one is hinted at (in `Services`, not
`Context`): `holdNanoForLaunch()` can run `onLaunchReady` inside the
call when Nano has already gone — the Launch module's call sites
comment "onLaunchReady may run inside it", the header's `Context`
entry does not; `launchEnded()` / `launchFollows()` run every
module's `onLaunchEnded` (including the caller's own) before
returning; `request()` runs the body as if Nano sent it, so a module
requesting its own verb, or a verb that writes a watched key,
reenters `onRequest` / `onKeyChanged` nested inside the outer call;
`answer()` and a store write from inside `onKeyChanged` have the
same shape (the stale-delivery consequence is the Module.cpp
review's finding 3). A module author reading only this header —
which is the documented contract for adding a module — will write
state machines that assume callbacks do not nest, and the first
nested `onLaunchReady` arrives before `holdNanoForLaunch` has
returned the `""` the author is about to check. The header should
name which `Context` calls may reenter, and that a module's state
must be consistent before making them.

### 5. `Declarations` accepts shapes the routing then treats inconsistently, with no refusal surface

The builders append unconditionally and the four vectors are public,
so a module can also write them directly. Verbs are the one checked
surface (a refused verb is logged; the module still runs). The rest
are taken as written: a duplicated sleep step runs twice (same
phase, rank and id — two hooks, both delivered to `onSleepStep`,
indistinguishable in the log); an empty sleep-step id and any rank,
including ranks past `kSuspend`/`kWakePowerState` that SleepPlan
clamps, are accepted silently; a duplicated subsystem or key watch
is harmless but invisible; an empty subsystem is filtered by
`subsystems()` while an empty key is skipped by seeding but still
counted by `watchesPersistKeys()`'s pattern test in some spellings
(the pattern edges themselves are the Module.cpp review's finding
6). Because `declare()` returns void and the host logs only verb
refusals, a module author who typos a subsystem (`"power-supply"`
for `"power_supply"`) or duplicates a step gets a module that
starts, logs "started", and simply never hears the event — the
failure mode is absence, and the header does not say which
declarations are validated, which are deduplicated, and which are
taken literally.

## Medium-low

- `GameInfo`'s documented invariants are not its defaults: `hook`
  is `"on"` "also when it names none" and `display` is `"kms"` (v1),
  but a default-constructed `GameInfo` has both empty
  (probe-verified), and `kind`/`abi` are bare strings every consumer
  compares by spelling. `extra` keeps only string fields of
  launch.json, so a numeric or boolean field a definition adds is
  silently absent rather than present-but-typed, and duplicate keys
  collapse in the map with the winner decided by the parser, not
  stated here.
- `Env::append`/`prepend` with an empty value still join: `/bin`
  becomes `/bin:` / `:/bin` (probe-verified), and for `PATH` an
  empty element means the current directory — a module appending a
  possibly-empty tool directory silently adds cwd to a game's or
  Nano's `PATH`. Appending empty to an unset variable creates it
  empty, so `has()` flips while `get()` still reads `""`. The
  separator itself is unchecked beyond the joined value's NUL/newline
  test in `set`.
- `LaunchFd` states the keep-open rule but not the descriptor's
  other contract terms: whether it must be close-on-exec (the child
  inherits it as `kLaunchFdNumber`, so a non-CLOEXEC original also
  leaks into every other child the session spawns meanwhile),
  whether the host or the module dups it, and that `to` values
  outside the enum (a cast) are treated as a third child kind by the
  one-per-kind rule rather than refused.
- Bare-`int` identity domains transpose silently: timer ids, fd ids,
  sleep ranks and the `runSleepStep(int hook)` index are all `int`,
  and `Context::watchFd(fd, id)` / `setTimer(id, at)` /
  `onTimer(id)` / `onFdReady(fd, id)` give the compiler nothing to
  catch a swapped pair with. `closeGame` returning a negative wait
  is unspecified (the host treats only `> 0` as taken, so a module
  returning -1 by mistake is "not taken" with no log).
- `Module::name()` returns `const char*` with no stated lifetime;
  the host copies it in the constructor (and treats nullptr as
  empty), but the header says only "Unique" — a module returning a
  buffer it later rewrites is safe today by implementation, not by
  contract, and duplicate/empty names are left out at `start()`
  rather than refused where the module is made.
- The blocking rule ("a step that waits keeps it under a second and
  says so") names no per-callback budget and no way to say so:
  `nanoEnvironment`/`gameEnvironment` run on every Nano/game start,
  `dozeReason` is read on every sleep ask, and `onSleepStep` runs
  with the device waiting, but the header gives one sentence for
  all of them, so a slow environment contribution and a slow sleep
  step look equally acceptable.
- `Services` hands out references (`store()`, `sysfs()`, `device()`,
  `family()`) with no validity statement: `device()` is "parsed once
  at start", but whether a retained reference survives `stop()`, and
  whether `family()` can change under a retained reference, is
  unstated. `ModuleHost::start(Services&)` likewise does not state
  once-only, `stop()` idempotent, or which host queries are legal
  before `start()` (most are safe by the running check; that is
  implementation, not contract — the second-`start()` consequences
  are the Module.cpp review's finding 5).

## Refactors, leverage order

1. Split `Services` into the pure-virtual core and an explicit
   capability surface: make `launchJail`, `giveNanoLog`,
   `cancelLaunch`/`launchEnded` and the screen verbs pure virtual
   (fakes implement them in one line each), or have them return a
   tri-state the host logs when a production session does not offer
   them. A forgotten override should be a compile error or a log
   line, never a silent unjailed launch.
2. Delete `Context`'s copy/move operations, and state its thread
   rule (session thread only), its after-`stop()` behaviour per
   method group, and that retained references die with the host.
3. Document reentrancy on `Context`: which calls may deliver a
   callback before returning (`holdNanoForLaunch`, `launchEnded`,
   `launchFollows`, `request`, store writes), and that module state
   must be consistent before them.
4. Validate `Declarations` at `start()` the way verbs already are:
   log and drop duplicate sleep steps (phase+rank+id), empty ids and
   subsystems, and duplicate watches; say in the header which
   declarations are checked. Consider a `Declarations` entry for
   "holds mounts / holds a doze" so the host can warn when the
   matching override is the default.
5. Give `GameInfo` its documented defaults (`hook = "on"`,
   `display = "kms"`) or make the fields enums; make
   `Env::append`/`prepend` treat an empty value as no join (and an
   empty current value as unset for `has()` purposes); state
   `LaunchFd`'s CLOEXEC/dup terms.

## Checked and cleared

Name-order routing and environment order stated once and matching
the host; duplicate/empty module names left out before `declare`;
throwing module logged and kept running, failed `start()` left out
until the session starts again (the cleanup gaps are the Module.cpp
review's); verb prefix grammar delegated to `Requests.h` with
built-ins winning; watch-pattern grammar (key, `.`/`*` prefix) and
change-only delivery with removal as `""` stated at the declaration
site; timer setting moving an existing id; launch hold owner-first
with `onLaunchReady` possibly inside the call (stated in `Services`,
if not in `Context`); one launch descriptor per child kind, second
not passed on; `Env` name/value validation and replace-in-place;
header self-contained under the session/libthimsy include paths.

## Gaps

Static review plus the extract probes above; no device or session
run, so whether any current module copies its `Context`, calls it
off-thread, or relies on a `Services` default was checked by call
site reading only (Session overrides every optional verb today; the
io helpers hold `Context&`, not copies). Tip assessed by diff; the
`stillClosing`/`portRuns` call sites were not reviewed as subjects.
Dedupe by prior report text.
