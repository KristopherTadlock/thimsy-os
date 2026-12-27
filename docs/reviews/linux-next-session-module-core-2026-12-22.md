# Adversarial review: `linux/src/thimsy-session/src/core/Module.cpp`

Queue base `373eaef6` (573 lines). At linux-next tip `3f3bc53d` the file
differs only by the `watchFd` priority flag, a `portRuns` passthrough and
`ModuleHost::stillClosing` (the same first-`wait > 0` loop as `closeGame`,
finding 4); all findings stand at tip. Review only; no fixes.

Evidence: full read of the file and `core/Module.h`, the `Session.cpp`
call sites (start once, loop tick/fdReady, stop at loop exit,
`watchFd`/`unwatchFd` epoll side), and the Launch/Charge/DualScreen
launch-ownership callers. Probe-verified from a base extract (stub
`Requests`/`SleepPlan`/`Proc`/`Sysfs`/`ConfigStore`/`json`/`kms`/`uevent`
headers, ASan/UBSan): failed start leaving a watched fd and a held launch,
`stop()` while holding a launch calling no `onLaunchEnded`, nested
`keyChanged` delivering v2 before v1 to the second watcher,
`persistChanged` delivering a stale snapshot value, `launchFds` returning
a partial list from a throwing module, `closeGame` falling through to the
next module after a throw, a second `start()` tripling sleep steps, and
the watch-pattern edges of finding 6.

Deduped against the `module_host_test.cpp` review (lifecycle/timer/key
presentation gaps, `hearNextWrite` erasing the shared `seen_` entry and
doing nothing on an empty value, untracked deferred answers, partial
environment contributions from a throwing module) and the `Session.cpp`
review (no per-module capability scoping on `Context`, no stopped guard
on `Context::spawn`/`request`, fd-number identity in the session's epoll
tags, stop-callback reentrancy against a not-yet-shutting-down
supervisor): cited where this file is the other half, not re-raised.

## Verdict

The shape is right: modules declare verbs/subsystems/keys/sleep steps
once, the host routes every session event to them in name order on the
one thread, a throwing module is logged and isolated, timers/fds/launch
ownership are tracked centrally so a module cannot watch another's
descriptor or end another's launch, and the launch hold is owner-first
with rollback on refusal. The weaknesses are failure composition: the
cleanup a failed `start()` and a `stop()` perform does not match the
state a module can have taken by then (watched descriptors, a held
launch, the give-back the header promises), key delivery has no
generation so reentrant or snapshot delivery can hand a watcher a stale
value after a fresh one, and several "first module to answer" loops
treat a throw as "not taken" even when the module acted before throwing.

## Medium-high

### 1. A failed `start()` cleans up only its timers: watched fds stay in epoll, a held launch stays held

`start()`'s failure arm erases the module's timers and nothing else
(probe-verified). A module that called `ctx.watchFd()` and then returned
false or threw leaves the descriptor in the session's epoll set and in
`fds_`: `fdReady()` finds it, sees the module not running, and returns
without unwatched it, so a level-triggered readable or hung-up
descriptor makes `epoll_wait` return immediately forever — the session
loop spins at full CPU until shutdown, when `stop()` finally unwatches
it. The same arm leaves `launchOwner_` pointing at the dead module if it
held Nano during `start()` (Charge holds Nano in its `start()`; the
shape is sanctioned). `launchReady()` rescues that only if it has not
fired yet: when Nano had already gone, `onLaunchReady` runs inside
`holdNanoForLaunch()`, before `start()` returns false, so the one
`launchReady()` is consumed, Nano stays held, every later
`holdNanoForLaunch()` is refused with "another module holds Nano", and
nobody is left who can call `launchEnded()`. Children spawned during a
failed start are likewise left running with their exit callbacks dropped
by `call()`'s running check. The asymmetry is the tell: timers were
thought of, descriptors and launch ownership were not — and the
descriptor half is a busy-loop, not just a leak.

### 2. `stop()` never gives the launch back, and `launchEnded()` during `stop()` restarts Nano

The header promises `onLaunchEnded` when "its module stopped while it
held Nano" — what a module took for the launch goes back (DualScreen's
lease release is the one implementation). `stop()` does not call
`giveBackLaunch()` or `endLaunch()` at all; it stops the modules in
reverse order and silently clears `launchOwner_` (probe-verified: the
other module's `onLaunchEnded` count stays 0). So on a session stop
mid-launch the leases/master are released only by process exit, not by
the documented path, and any module whose release does more than close
an fd never runs it. The converse also holds: `Context::launchEnded()`,
`cancelLaunch()` and `launchFollows()` have no `stopped_` guard (unlike
`setTimer`/`watchFd`/`holdNanoForLaunch`), so a module that tidies up in
its `stop()` by calling `ctx.launchEnded()` — the natural cleanup —
runs `endLaunch()` into `Services::launchEnded()`, restarting Nano
during session shutdown, before `sup_.shutdown()`. Ownership is checked
(`launchOwner_ == index_`) but lifecycle is not, in either direction.

### 3. Key delivery has no generation: a watcher can receive a stale value after a fresh one

`check()` records `seen_[key] = value` and then delivers to watchers in
name order, with no re-check per watcher. If the first watcher's
`onKeyChanged` writes the key again and delivery reenters (a `ctx.request`
whose verb writes the property and runs `onPropChanged` synchronously is
enough), the nested `check()` delivers the new value to everyone, and
the outer loop then delivers the old value to the remaining watchers —
probe-verified: the second watcher receives `k=v2` then `k=v1`, and
`seen_` says v2, so nothing corrects it. `persistChanged()` has the
snapshot form of the same bug without reentrancy: it builds the whole
`now` map before delivering any of it, in alphabetical key order, so a
module reacting to `persist.a` by writing `persist.b` still receives the
snapshot's old `persist.b` afterwards (probe-verified), with the fresh
value only on the next inotify pass — a watcher that acts on the stale
delivery (re-applying a setting, say) acts on a value the store no
longer holds, after the fresh one was already written. Delivery order
across keys is likewise the map's, not the change's: a dependent key
alphabetically before its trigger is delivered first.

## Medium

### 4. "First to answer" loops treat a throw as "not taken", even when the module acted first

`call()` isolates the throw, but the loops that consume a return value
cannot distinguish "declined" from "acted, then threw". `closeGame()`:
a module that sent the game its quit and then threw leaves `wait == 0`,
so the next module is asked too, and if none answers the session signals
the game's group itself — the save ladder and the blunt signal both run
(probe-verified fall-through; `stillClosing()` at tip has the same
shape). `releaseDrive()` fails open: a module that holds a mount of the
drive and throws — before or after detaching — contributes no refusal,
so the eject proceeds over a still-held mount, the exact outcome the
verb exists to prevent. `dozeReason()` likewise reads a throw as "no
reason" and the sleep proceeds. And `launchFds()` processes the partial
out-vector of a throwing module (probe-verified: the fd it added before
throwing is passed on), so a lease whose owner died mid-declaration is
handed to the launch with nobody keeping its copy open until
`onLaunchEnded` as the contract requires. `launchReady()` is the one
loop that thought about this — a throw ends the launch — but even there,
a module that started its launch child and then threw gets Nano restarted
over the running launch.

### 5. `start()` is neither restartable nor refused a second time; unguarded setup can abort every module

Nothing records that `start()` already ran. A second call (after
`stop()`, or without one) re-declares into the same `Declarations`
without clearing them, appends the sleep hooks again — probe-verified:
one module's sleep steps go 1 → 3, because the accumulated declaration
is re-pushed whole — re-claims its own verbs (refused as already
claimed, logged as if another module took them), re-seeds `seen_`, and
replaces each `Context` object, dangling any `Context&` a module or its
io helper retained from the first start, against the header's "stays
valid while the session runs". Timers, fds and `launchOwner_` from a
previous run carry over if `stop()` was skipped. The session starts the
host once today, so this is an API trap rather than a live bug, but the
host is also the test harness for every module suite. Separately, the
parts of `start()` outside `call()` are unguarded: a module whose
`name()` throws kills the `ModuleHost` constructor, and
`services.store().list()`/`get()` during seen-seeding, or a throwing
`services.log()`, propagates out of `start()` with earlier modules
declared and later ones never reached — one module's watched prefix can
abort the whole module system, where a throwing `declare`/`start` is
carefully isolated.

### 6. Watch-pattern classification: `foo.*` and `foo.` disagree, broad prefixes are persist watches, seeding pollutes `seen_`

`keyPatternMatches("foo.*", "foo.")` is true (the `*` is dropped and the
prefix matches itself) while `keyPatternMatches("foo.", "foo.")` is
false (a `.` prefix requires a suffix) — two spellings of the same
intent with different edges, probe-verified. `isPersist()` classifies by
whether the pattern *could* match a persist key, so `watch("per*")` and
`watch("*")` make `watchesPersistKeys()` true (probe-verified) and
`persistChanged()` then lists and delivers every `per*`/all store keys
through the persist path, including run keys, sharing the one `seen_`
map with the run-directory path: the same key arriving from two sources
is deduped by value, so a run value and a persist value that differ
flap, and equal values mask each other. Seeding at start inserts every
key `store().list(listPrefix(p))` returns without checking
`keyPatternMatches`, so a `foo.` watch seeds `seen_["foo."]`, a key the
pattern does not cover, where it then suppresses or fabricates the
first real delivery if another pattern does cover it. None of this
bites the current declarations, which are well-formed; it is the
contract a new module author reads.

## Medium-low

- `watchFd()` registers with the session first and records ownership
  second: if the `fds_` insert throws, epoll watches a descriptor the
  host has no entry for and `fdReady()` ignores it level-triggered
  forever. `unwatchFd()` erases first and unwatches second, the mirror
  hazard if `Services::unwatchFd` throws. Identity is the bare fd
  number with no generation (the Session review's point, mitigated only
  by modules obeying "unwatch before closing"): a stale entry blocks a
  reused number's `watchFd` and misroutes its readiness to the old
  module and id. Two modules also cannot watch one descriptor, and a
  module cannot change a watched fd's id.
- `check()` updates `seen_` before delivery, so a watcher that throws
  is never re-told the value it missed; there is no per-watcher seen
  state to retry from. `seen_` itself only grows: every distinct key
  matching a prefix is retained for the session's life, removed keys
  included, with no eviction.
- Every routing surface is a linear scan — `watched()` and `check()`
  over all modules' patterns per property write, `uevent()` over
  subsystems, `persistChanged()` over `seen_` per prefix,
  `nextDeadline()` over all timers on every loop iteration — and
  declarations are unbounded. Fine at the current module count; the
  per-write scan is the one a game writing properties in a loop can
  reach.
- `Context::launchJail()` dereferences both out-pointers unchecked;
  `setTimerIn()` overflows signed `Ms` for a huge delay (UB, where
  `kNever` is the intended spelling); a timer cancelled and re-set to
  the identical deadline inside `onTimer` fires again in the same
  `tick()` because due-identity is (entry, id, deadline) with no
  generation; `Env::append`/`prepend` never dedupe, so a contribution
  applied to a reused `Env` grows `LD_PRELOAD`-style lists without
  bound.
- Destroying a `ModuleHost` without `stop()` destroys modules in name
  order with no `stop()` calls and no fd unwatches; `stop()` clears
  timers before modules stop, so a module cannot tell in its `stop()`
  whether its timer was pending.

## Refactors, leverage order

1. One teardown path for a module that will not run — failed start and
   stop share it: unwatch its fds, clear its timers, and if it holds
   the launch, give the launch back (`onLaunchEnded` to the others)
   and end it. `stop()` gives the launch back before stopping anyone,
   and `launchEnded`/`cancelLaunch`/`launchFollows` refuse once
   stopped, like `holdNanoForLaunch` already does.
2. Give key delivery a generation: re-read or re-check `seen_` before
   each watcher in `check()`, and in `persistChanged()` deliver from a
   queue that re-reads a key whose value changed during delivery (or
   record per-key delivery order and drop stale snapshot entries).
3. Make the answer loops fail closed on a throw: `releaseDrive` and
   `dozeReason` treat a throw as a refusal/reason, `closeGame` treats
   it as taken with a bounded wait, and `launchFds` discards a throwing
   module's partial list.
4. Refuse a second `start()` (or fully reset declarations, hooks,
   verbs, `seen_`, timers, fds and ownership first), and guard the
   seeding/verb-claiming half of `start()` per module like `declare`.
5. Record fd ownership before registering with epoll (roll back on
   failure), and unwatch before erasing; consider a generation in the
   epoll tag so a reused number cannot inherit readiness.
6. Unify the pattern edges (`foo.*` ≡ `foo.`), classify persist
   watches by the keys they can actually deliver, and seed `seen_` only
   with keys the pattern matches.

## Checked and cleared

Name-order sorting with duplicate and empty names left out before
`declare`; a throwing `declare` leaving the module out with no verbs or
hooks claimed; refused verbs logged while the module still runs;
seen-seeding so a module's first `onKeyChanged` is a real change;
change-only delivery with removal as `""`; persist-prefix add/change/
remove; timer snapshot in `tick()` honouring cancel/move during
delivery, deadline order, `nextDeadline()` earliest; `fdReady()` on an
unwatched fd ignored, another module's fd unwatch refused; hold
owner-first with rollback when the session refuses, second holder
refused, `cancelLaunch`/`launchEnded`/`launchFollows`/`launchFds`
owner-checked; `launchReady()` ending the launch when the holder threw
or is gone; `launchFds` first-per-child-kind wins with the second
logged, negative fds skipped; `stop()` reverse order, idempotent,
timers and watched fds cleaned up; `Env` name/value validation,
replace-in-place, `setEntry` keeping later `=` in the value; exact,
`.`-prefix and `*`-prefix pattern matching and the empty pattern.

## Gaps

Static review plus the probe above (stub headers for the host's
dependencies, not the real `Requests`/`ConfigStore`); no device or
session run, no real epoll/PSI descriptor, and the busy-loop claim is
from the level-triggered registration in `Session::watchFd` plus
`fdReady()`'s early return, not observed on hardware. Whether any
current module actually watches an fd or holds Nano before a start that
can then fail was checked for Charge/Launch/Usb/Debug/ShareIo call
sites only. Tip assessed by diff; dedupe by prior report text.
