# Adversarial review: `linux/src/thimsy-btagent/tests/agent_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (434 lines, 18 tests). At current
linux-next tip `6ec58779c` the file gains one test
(`WakeReconnectsEveryPlayersPad`, +28 lines) for `Agent.h`'s
`kMaxReconnect` 4 → 16; `Agent.cpp` is unchanged. The findings below
stand at tip except where the new test is noted.

Deduped against the `Agent.cpp` review (pending-question overwrite,
declined honoured only in ask mode, acceptance never expiring,
generation-less resume callbacks, `released()`/lost `pairDone` wedging
pairing, pairing while unregistered, partial stale-key clearing in
`start()`), the `DbusBus.cpp` review and the btagent `media_test.cpp`
review. Cited, not re-raised as subject bugs; what follows is this
file's own false confidence. `Agent.h`/`.cpp`, `Protocol.h`,
`tests/protocol_test.cpp`, `io/DbusBus.cpp` and `main.cpp` were read
with it.

Run evidence: standalone ASan+UBSan build of the base extract
(test + `Agent.cpp` + `Protocol.cpp`, stand-in gtest): **18/18
passed**. Twenty-two subject mutations (finding 1), each rebuilt and
run separately, also passed 18/18; three controls failed as they
should (below).

## Verdict

The centre is exact and literal: ask-mode question/answer round trips
with seq and variant numbers as literals, wrong-seq and wrong-kind
answers, Back before and during a question, the ask timeout at its
exact boundary, BlueZ withdrawal, pin/auto answers, AlreadyExists as
success, unknown-device and busy results, inbound only while
receiving, the Yes-closes-the-screen-first grace, inbound PIN 0000,
passkey-entry refusal, service authorization, and wake reconnect of
trusted input devices. The weaknesses are that every number and name
shared with Nano/BlueZ is spelled through the subject's own constants,
the rig's Nano and bus are atomic and perfectly behaved, and the
sequences the `Agent.cpp` review found broken are exactly the ones
never presented — in one case the fixture enshrines the bug.

## Medium-high

### 1. Twenty-two subject mutations pass; several are whole contracts

Each applied alone, rebuilt, 18/18 green:

- **Every timing constant's value.** `kAskTimeoutMs` 60 s → 6 s,
  `kPairAskTimeoutMs` 310 s → 31 s, `kPairTimeoutMs` 55 s → 5.5 s,
  `kLeaveGraceMs` 3 s → 0.3 s, `kResumeMaxMs` 40 s → 4 s. The test
  advances its clock by the constants and asserts deadlines as
  `now + Agent::k…`, and `pairTimeout` against the same symbol, so
  the values Nano waits against (320 s / 60 s, per `Agent.h`) and
  Android's minute are pinned nowhere. The tip's new wake test keeps
  the shape (`now += Agent::kResumeMaxMs`).
- **The timeouts the fake drops.** `FakeBus::connect`/`powerOn`
  ignore `timeoutMs` (only `pair` records it): `kConnectTimeoutMs`
  8 s → 80 ms and `kPowerTimeoutMs` 5 s → 50 ms pass.
- **The reconnect cap.** `kMaxReconnect` 4 → 2 and 4 → 100 both
  pass; only two eligible devices are ever presented at base. (The
  tip test presents sixteen and asserts 17 calls, which pins 16
  from below; a larger cap still passes there.)
- **Every shared key name.** No `sys.` literal appears in the file;
  rig and subject spell all twelve keys through `keys::` constants.
  Renaming `kPairCmd`'s or `kInbound`'s string (a typo Nano would
  never write/read) passes — the same shape as the `media_test.cpp`
  review's finding 1, here with no literal-pinned exception.
  `protocol_test.cpp` pins value formats (`formatPairCmd` as a
  literal) but not key names, so nothing else catches it either.
- **The watched-key handling order.** Swapping `kPairCmd`/`kPairReply`
  in `kWatched` passes: `nano()` writes one key and calls
  `keysChanged()` at once, so a batch is never presented (finding 2).
- **Reconnect identity checks the fake pre-applies.** Dropping
  `d.known && d.paired` from `poweredDone` passes: `FakeBus::
  pairedDevices()` returns only paired devices and `dev()` always
  sets `known`, so the subject's own checks are unreachable here,
  while production's `DbusBus::pairedDevices()` enumerates managed
  objects whose state the agent must re-check itself.
- **Callback identity and lifetime guards.** `released()` keeping
  the pending question, `pairDone` accepting any path, `connectDone`
  accepting any path, and an empty `resume` value powering the
  controller on all pass: callbacks are always delivered once, in
  order, for the right path, and `released()` is only called with
  nothing pending (the `Agent.cpp` review's findings 4–5 live in
  exactly this space).
- **Whole answer/display arms.** `displayPinCode` for Nano's own
  pairing publishing nothing (its true arms are never presented;
  only the not-receiving `false` is), the inbound empty-name →
  MAC fallback dropped (every device is named), a display code for
  the device already pending being refused instead of published,
  `validPin` dropped from the ask-mode PIN answer (no invalid PIN
  is ever replied), and the `"<seq> cancel"` reply verb answering
  ok instead of rejecting (only plain `cancel` is presented) all
  pass.

Controls that did fail, so the harness itself is live: removing
`accepted_.insert` (service authorization after accept), removing
`setTrusted` (see finding 4 for how), and breaking the
AlreadyExists-is-success arm.

### 2. The rig's Nano is atomic; Nano is not

`nano()` writes one key into a map and calls `keysChanged()`
immediately. Production is a store watcher waking the main loop
(`main.cpp`): several keys can change between wakes and are handled
as one batch in `kWatched` order, the agent's own writes re-wake it
(and must not re-trigger it — the `seen_` mechanism), and Nano's
multi-key sequences (stop-receive then accept from a worker thread)
interleave with BlueZ callbacks. None of that composition is
presented: no batch (pair_cmd + pair_reply cancel together,
inbound_open + inbound_reply together, resume + power.state
together), no `keysChanged()` re-entry from the agent's own writes
(`MapKeys::set` records `writes` — never asserted anywhere — and
wakes nobody), and no same-value rewrite, which is the
`Agent.cpp` review's finding 7 mechanism (a genuine `1 confirm`
byte-identical to a stale one is invisible). The one race that is
modelled, Yes-closes-the-screen-first, is modelled as the exact
sequence the subject was written for, with a hand-placed 200 ms
tick. Likewise `FakeBus` answers synchronously, `device()` returns
a snapshot copy, `pairedDevices()` enumerates in `std::map` path
order (the wake test's connect order is lexicographic by
construction; production order is `GetManagedObjects` order, which
decides who makes the reconnect cap), and `devicePath()` matches
the MAC exactly — a lower-case MAC in `pair_cmd`, which
`parsePairCmd` upper-cases in production, is never presented.

### 3. The known-broken sequences are never presented, and one is enshrined

Against the `Agent.cpp` review: no inbound question is ever pending
when Nano starts pairing (finding 1's overwrite), Back is never
followed by a pin/auto question (finding 2), acceptance is never
followed by a failed pairing, a reject, or a later service request
from a re-paired device (finding 3), no stale `poweredDone`/
`connectDone` crosses a second wake (finding 4), `released()` never
arrives mid-pairing (finding 5), and `start()` is seeded only with
the stale keys it does clear — `pair_request`, `ready` — never a
stale `inbound`, `passkey` or `pair_reply` (finding 7), despite the
test's name claiming the stale-question case. Sharpest:
`setRegistered(true)` is called in exactly one test, after the
pairing assertions; every pairing test pairs successfully while the
agent is not BlueZ's default, which is finding 6 — so fixing that
finding breaks this suite until the fixture registers, and until
then the suite asserts the buggy behaviour is correct.

## Medium

### 4. `calls.back()` turns failures into undefined behaviour

Eleven assertions read `bus.calls.back()` with no emptiness check,
after non-fatal `EXPECT`s. When the expected call is the one that
regressed away, the test does not fail cleanly: the `setTrusted`
control above died in UBSan (`applying non-zero offset … to null
pointer` in `stl_iterator.h`) at `InboundAcceptedThroughTheWizard`'s
`calls.back()`, naming neither the test nor the missing call. The
same shape waits at the two Back tests and the inbound-display
reject, where `calls` is empty until the asserted call.

### 5. The fake records less than the assertions imply

`FakeBus::reject` drops the reason (only the canceled flag
survives), so every refusal reason can change or swap unnoticed.
The double-answer guard (`" TWICE"` in `record`) is only observed
where `answer(call)` is later asserted; a second answer to an
unchecked call passes. Call order is mostly `back()`/`size()`, so
an extra `cancel`/`trust`/`connect` earlier in the sequence passes
as long as the last call and count still match where counts are
checked at all. `MapKeys::writes` is recorded and never read, so
write count, order and redundant clears of the shared keys are
unpinned.

### 6. Remaining unpresented arms

Inbound question timeout (only the outbound minute is ticked), a
display pending timing out, inbound display accept (trust granted
with no call answered), `cancel()` with an inbound/display pending
or with nothing pending, a malformed `pair_cmd` while idle (the one
malformed command is sent while busy, where "ignored" and "busy"
are indistinguishable in the result key), `pairDone` error spellings
beyond AuthenticationCanceled (`shortError` on a bare or dotted
name), a second wake while a resume is running, a wake during a
pairing, `nextDeadline()` with a question and a resume both live
(the min-of-two arm), an unknown device asking inbound or for a
service, and a device name needing `formatInbound`'s tab/UTF-8 cut
arriving through the agent (the format is `protocol_test.cpp`'s,
the composition is nobody's). The clock is one shape throughout:
starts at 1000, only advances, deadlines asserted symbolically
(finding 1).

## Checked / cleared

- Literal pinning where it exists is real: seq/variant/key values,
  passkey zero-padding, `pair_result` spellings, the ask-timeout
  boundary at deadline−1/deadline, and the leave-grace deadline.
- The fixture's member order (`bus`, `keys`, `now`, `agent`) makes
  the clock lambda safe; each test gets a fresh agent, so ask seq
  restarting at 1 is exercised implicitly.
- `startPairing` building its input with `formatPairCmd` is not
  circular in practice: `protocol_test.cpp` pins that format as a
  literal, and one test here writes a literal `pair_cmd`.
- The suite runs in CI (`tests/run.sh cxx` → the btagent Makefile
  `check`, ASan+UBSan), and the Makefile/CMake test lists glob
  `tests/*_test.cpp`, so the file cannot silently drop out of the
  build the way a hand-listed suite could.

## Refactors, in leverage order

1. Pin the shared contract literally: key-name strings, the five
   timing constants and the reconnect cap as numbers, and record
   `connect`/`powerOn` timeouts in the fake. One table of literals
   kills most of finding 1.
2. Present batches and re-entry: a `nanoBatch` that writes several
   keys before one `keysChanged()`, a `MapKeys::set` that queues a
   wake the test can drain, and the same-value-rewrite case.
3. Add the `Agent.cpp` review's sequences as tests (they fail today,
   which is the point), and register the agent in the fixture so
   finding 6's fix does not break the suite.
4. Assert whole `calls`/`writes` vectors (or guard every `back()`),
   and record reject reasons in the fake.

## Gaps

Standalone extract only: no BlueZ, wizard, store watcher or device
run, so batch coalescing, `GetManagedObjects` ordering and callback
timing are assessed from `main.cpp`/`DbusBus.cpp` contracts, not
observed. Tip assessed by diff (one added wake test; subject
unchanged). Mutations were one-at-a-time against the base extract;
combined-mutation and coverage-tool runs were not done.
