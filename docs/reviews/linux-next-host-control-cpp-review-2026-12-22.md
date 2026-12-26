# Adversarial review: `nano/platform/host/HostControl.cpp`

Queue base `373eaef6` (387 lines, review #454). At `linux-next` tip
`37b9da6ac` the file and `HostControl.h` are byte-identical to base
(blob `81b12a24` at base, review head and tip), so every finding
below stands at tip. Review only — no fixes, no merges.

Evidence: read the file in full, `HostControl.h`,
`host_control_test.cpp`, and the consumers that give it meaning:
`HostPlatform.cpp` (openEvents/setBarrier/startControl ordering,
`start` event), `main_headless.cpp` (quit handler installed after
`createPlatform`), `FakeMenuFeed.cpp` (feed handler), `DrmHost.cpp`
(`present` caller), `ShellGateHost.cpp` (fork-child `eventsFd`
writer), `HostConfig.cpp` (display validation), and the runner side
(`tests/e2e/nano_scenario.py`, scenarios README). Probe-verified the
shapes below by compiling the base extract (hash-checked against the
base blob) with a driver under ASan/UBSan; the shipped suite was
read, not rerun, and no nano-headless scenario was run.

Deduped against prior PR #160 reviews, cited not re-raised:
`DrmHost.cpp` (presents/captures succeeding without a frame, capture
readback and PPM write failures — here only what `present()` itself
does with the capture slot and the count), `nano_scenario.py`
(fire-and-forget `capture`/`barrier` steps, `frames` counting before
granting, dead-process false confidence), and `ShellGateHost.cpp`
(the fork-child shell writer's own quoting/truncation). Framing for
severity: this is host-only test infrastructure and the control FIFO
is a trusted channel from the scenario runner, so these are flakes,
hangs and silent evidence loss in the harness — not device bugs and
not attacks. That cuts both ways: when this file loses or reorders
something, a scenario can pass or time out for reasons that have
nothing to do with the code under test.

## Verdict

The centre is careful: `jsonQuote`'s UTF-8 validation is correct
(overlongs, surrogates and >U+10FFFF all refused), `feed` numbers are
range- and errno-checked, handlers are copied out from under
`gFrameMu` before being called, the barrier predicate/decrement pair
cannot over-release, and a capture request is consumed exactly once.
What is left is lifecycle and ordering: the control channel starts
before its handlers exist, the detached reader outlives the statics
it locks, and the event channel — the harness's only evidence —
fails silently. No critical or high; one medium, two medium-low,
the rest low.

## Medium

### 1. `quit`/`feed` sent before the handlers are installed are lost, and a late quit handler is never called

`createPlatform` calls `startControl` and then emits the `start`
event (`HostPlatform.cpp:150-156`); `installMenuFeed()` runs later in
the same function, and `main_headless` installs the quit handler only
after `createPlatform` returns and `NanoMenu` is constructed. The
runner keys on the `start` event, so a scenario whose first step is
`feed` or `quit` races handler installation. The loss is permanent,
not queued: probe-verified, `handleControl("quit")` with no handler
sets `gQuitting`, opens the barrier and returns true; a handler
installed afterwards is never invoked (`quits` stayed 0), so the
process keeps presenting with the barrier permanently open and only
the runner's exit timeout ends it. `feed` before `installMenuFeed`
is a `control_error` and the event is dropped. The mirror image:
`quit` is not once-only — probe-verified, a second and third `quit`
each re-emit `quit_requested` and re-call the handler, so a runner
retry (or a second writer) double-requests exit. Remembering a
pending quit and delivering it to a later `setQuitHandler`, and
making quit idempotent, closes both halves; alternatively starting
the control thread after the handlers are in would remove the race
window the `start` event opens.

## Medium-low

### 2. The detached control thread outlives the mutexes it locks, and `startControl` has no lifecycle

The comment at `:43-45` explains why the condition variable, capture
path and handlers are heap-leaked ("the detached control thread
reads them until the process has ended"), but `gEventMu`,
`gDisplayMu` and `gFrameMu` (`:37-43`) are ordinary statics with
destructors, as are `gEventFd`/`gPresents`/`gBarrier` in spirit. A
control line arriving during static destruction — exactly the
"quit sent as Nano exits" case the comment worries about — locks a
destroyed mutex: UB, in practice a hang or crash on the exit path
the harness is trying to observe cleanly. There is also no stop and
no once-guard: probe-verified, a second `startControl` on the same
FIFO succeeds and leaves two reader threads racing for lines, so
command ordering (barrier vs grant vs feed) becomes
nondeterministic; `resetForTest` documents that it does not stop a
control thread, so test binaries accumulate readers on deleted
FIFOs. `startControl` does not check that the path is a FIFO:
probe-verified, pointing it at a regular file executes the file's
contents as control lines (`ping fromfile` produced a `pong`), then
the reader hits EOF and polls `usleep(20000)` forever. A read error
other than EINTR emits one `control_error` and the thread returns
for good — if the barrier was on, presents then hang with no channel
left to grant or quit, and nothing restarts the reader. Finally, a
throwing quit/feed handler (or an allocation failure in
`handleControl`) escapes the detached thread and terminates the
process, where the API's `false`-and-`err` shape promises errors are
reported, not fatal; `std::thread` creation failure in
`startControl` likewise throws and leaks the fd instead of
returning false.

### 3. The event channel fails silently, and `eventsFd()` hands out an unowned descriptor

`event()` ignores `writeAll`'s result (`:211-212`). Probe-verified
against `/dev/full`: the event vanishes with no return value, no
error event (there is nowhere to put one) and no state change, so a
full disk or a broken event path turns into missing evidence and a
scenario timeout that points at Nano. A write that fails part-way
is worse: the partial line stays in the append-mode file and the
next event is concatenated onto it, corrupting two lines for the
runner's tailer. `openEvents` closes the previous descriptor before
opening the new path (`:188-199`), so a failed reopen — probe:
nonexistent directory — leaves events off entirely rather than
keeping the working file. And `eventsFd()` (`:202`) reads `gEventFd`
without `gEventMu`: a data race against `openEvents`, and the
returned descriptor has no lifetime — probe-verified, after
`openEvents` closed it the number was immediately reused by an
unrelated `open`, which is where a stale holder (the ShellGate
fork-child writer is the designed user) would write its shell event.
That writer also bypasses `gEventMu` by design, so its single
`write()` can land between the chunks of an `event()` line that
`writeAll` had to loop on, interleaving two lines. `event()` holds
`gEventMu` across the blocking write, so a slow or stuck event file
stalls every event caller — including the control thread, whose
`quit_requested` event is emitted before the quit handler runs, so
a stuck event write delays the quit itself. `openEvents` on a FIFO
path with no reader blocks in `open` indefinitely during platform
bring-up.

## Low

### 4. A present is counted, captured and logged before it is paced or released

`present()` increments `gPresents`, takes the capture and emits the
`present` event, and only then paces and waits at the barrier
(`:225-248`). So `presentCount()`, the `pong` reply and the runner's
`frames` step all observe a frame the renderer has not finished
presenting — with the barrier on, a frame that is still held. The
shipped test codifies this ("present 3 is logged and held"), and the
scenario review filed the runner-side half; the root is here: there
is no event or count that means "this present returned". The capture
slot is single and silent about replacement: probe-verified, two
`requestCapture` calls before a present keep only the second path,
with no event naming the dropped first. A capture requested while a
present is held at the barrier applies to the *next* present, not
the held frame a scenario author reacting to the `present` event
would expect. And if the capture callback throws, the exception
propagates out of `present()` with the count already incremented,
the capture request consumed, and no `present` or `capture` event
emitted (probe-verified) — the frame happened, the evidence says it
didn't.

### 5. The control parser is laxer than the documented protocol, and `grant` can wrap the barrier shut

The header documents `grant N` and `feed T C V` as decimal or `0x`
hex. Probe-verified: `grant 99999999999999999999999999` is accepted
— `strtoull` saturates at `ULLONG_MAX` and `errno` is never checked
(`:307-314`), unlike `feedNumber` which checks it — and `grant +5`
is accepted. Worse, grants accumulate unchecked: `grant
18446744073709551615` followed by `grant 1` wraps `gGrants` to 0 and
a present stays held at the barrier (probe-verified, still held
after 150 ms), the opposite of what two huge grants should do.
`feed 010 010 +5` is accepted and delivered as type 8, code 8,
value 5: base-0 parsing makes a leading zero octal, which the
protocol never mentions, so a scenario author writing `010` for ten
feeds a different event than written. In the other direction the
parser is stricter than its own trim: tabs are trimmed at line ends
but `barrier\ton` and tab-separated `feed` fields are
`control_error`s, and a whitespace-only line (which the reader
thread passes through, since it only skips truly empty lines) logs a
`control_error` instead of being ignored. `setBarrier(true)` clears
pending grants (`:255-259`), so a `grant` that arrives before
`barrier on` — two lines the runner may pipeline — is silently
discarded and the next present holds.

### 6. Control lines are unbounded, and handlers run on the reader thread

`controlThread` accumulates `pending` with no length cap and
rescans it for `'\n'` after every 1 KiB read (`:113-135`). Probe: a
2 MiB line with no newline was buffered whole, then emitted as a
2 MiB `control_error` event (the event file grew to 2,097,260
bytes), with the following `ping`'s `pong` delayed ~193 ms after
the newline; the rescan makes the cost quadratic in line length, so
a longer stray write (a binary blob into the FIFO, a capture path
gone wrong) stalls the control channel and bloats the evidence file
the runner tails. `ping` tokens and `capture` paths are likewise
unbounded. Because `handleControl` runs synchronously on the reader
thread, a slow feed or quit handler queues every later command
behind it — including the `quit` that is supposed to end a stuck
scenario.

### 7. `resetForTest` neither resets everything nor synchronises with an in-flight present

Probe-verified: after `setDisplayConfig` with width 111 / 7 Hz and
`resetForTest()`, `displayConfig()` still reports 111/7 — the
header's "back to its initial state" does not include the display,
so a test that forgets to set it inherits its predecessor's (the
shipped fixture sets it every time, which is the only reason this
is latent). `resetForTest` writes `gNextVblankUs` under `gFrameMu`
(`:383`) while `pace()` reads and writes it with no lock on the
render thread (`:55`, `:97-111`) — a data race if a present is in
flight, as is resetting `gPresents` under a present that has
already taken its number: the next present reuses number 1, so two
`present` events share an `n`. The event file is closed before the
frame state is reset, so an in-flight present's events can land in
the closed (or newly reopened) file. Test-only, but this is the
fixture every host test stands on. Related pacing nits: `pace()`
keeps the old cadence deadline across a `setDisplayConfig` refresh
change, so dropping from 1 Hz to 1000 Hz still sleeps out the old
period once; an interrupted `usleep` presents early and pushes the
debt to the next frame; and `1000000 / refreshHz` truncation makes
60 Hz pace at 16666 µs. `HostConfig` bounds refresh to 1–1000 Hz,
so none of this is reachable at extremes through the config path.

## Cleared

- `jsonQuote` is sound: lead-byte classes, continuation checks,
  overlong/surrogate/>U+10FFFF refusal via `kMin` and the explicit
  ranges, `0x7f` and controls escaped, valid UTF-8 passed through.
  The shipped test's cases plus the probe agree.
- `feed` parsing checks `errno`, full consumption and the
  `uint16_t`/`int32_t` ranges, requires exactly three words, and a
  missing or refusing handler is a `control_error`, not a drop.
- The barrier cannot over-release: waiters re-check the predicate
  under `gFrameMu` and only the waiter that decrements proceeds;
  `quit` and `barrier off` both `notify_all`, and `setBarrier(true)`
  after quit is a no-op (test-pinned). Handler copies are taken
  under the lock and called outside it, so a handler may itself call
  back into `event`/`requestCapture` without deadlocking on
  `gFrameMu`.
- `startControl`'s `O_RDWR` open means neither the open nor the
  reader sees EOF when the runner disconnects, CRLF is stripped,
  and a partial final line is held until its newline (test-pinned).
- `openEvents` creates 0644 with `O_CLOEXEC|O_APPEND`, reports the
  failing path and `strerror`, and an empty path cleanly disables
  events; `displayConfig` is mutex-guarded both ways;
  `monotonicMs` is a straight `CLOCK_MONOTONIC` read.
- Shared-core/seam shape: host-only file, no platform detail leaks
  into shared code, and the protocol is stated once in the header.
  The one seam smell is that the same protocol is re-implemented in
  the Python runner with no cross-check — already filed in the
  `nano_scenario.py` review, not re-raised.

## Gaps

- Probe driver compiled the base extract (blob-hash-verified) under
  ASan/UBSan, clean; the shipped `host_control_test.cpp` suite was
  read, not rerun, and no nano-headless build or scenario was run,
  so the handler-installation race window is sized from the wiring
  order, not observed as a flake.
- ThreadSanitizer could not run in this VM (`unexpected memory
  mapping` fatal), so the `eventsFd`/`gNextVblankUs`/static-destruction
  races are by inspection of the locking, not TSan reports.
- Whether any shipped scenario actually sends `feed`/`quit` as its
  first step, pipelines `grant` before `barrier on`, or captures
  twice between presents was not audited across the scenario files;
  the findings are what the channel permits, not observed scenario
  failures.
- Tip assessed by blob identity (file and header unchanged at
  `37b9da6ac`); tip consumers were not re-reviewed.
