# Adversarial review: `linux/src/thimsy-btagent/src/core/Agent.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (472 lines). The file is
byte-identical at current linux-next tip `3f3bc53d`; the tip delta
around it is `Agent.h`'s `kMaxReconnect` 4 → 16 (one pad per player)
plus a wake test, so the findings stand at tip, with the reconnect
cap noted where it matters.

Deduped against the `DbusBus.cpp` review (one-shot default-agent
registration and who may replace it, synchronous calls on the only
thread, failure exits that deliver no answer, sender authentication,
reply parsing) and the btagent `media_test.cpp` review. Cited, not
re-raised; what follows is the decision layer's own false
confidence. `Agent.h`, `Protocol.h`, `tests/agent_test.cpp` and the
`main.cpp`/`DbusBus.cpp` call sites were read with the file. The
shapes below were probe-verified against a base extract
(`Agent.cpp` + `Protocol.cpp` over a fake bus/keys/clock, in the
test's own style).

## Verdict

The shape is right: one pure decision TU behind `Bus`/`Keys`/clock
seams, Nano's pairing told from an inbound registration by the
device the agent itself is pairing, one question at a time with a
minute to answer, the wizard's Yes-closes-the-screen-first race
given a grace window, wake reconnect bounded and one at a time. The
weaknesses are identity and lifetime at the joins: a second question
can silently replace the first, "the user cancelled" is remembered
only by the ask path, acceptance is granted before pairing succeeds
and never expires, and the asynchronous callbacks carry no
generation, so a stale answer can end a newer operation.

## Medium-high

1. **`ask()` replaces a pending question without refusing it; the
   first call is never answered.** `inbound()` (`:107`) refuses a
   second device "busy", but `ask()` (`:84-105`) does
   `pending_ = Pending()` unconditionally. The composition is
   reachable without BlueZ misbehaving: an inbound request is
   waiting on the Receive screen, the user (or Nano) starts pairing
   a pad — `onPairCmd` (`:257`) checks only `pairing_.active`, not
   `pending_` — and the pad's first ask-mode question overwrites
   the inbound pending. Probe-verified: the phone's confirmation
   call is never replied to or rejected (it hangs to BlueZ's own
   timeout), `sys.gammaos.bt.inbound` still shows its request, and
   answering the wizard's new question answers only the pad. The
   same overwrite drops an earlier outbound question if BlueZ asks
   twice, and an inbound display pending (whose `cancelPairing`
   refusal is likewise lost). "One question at a time" is enforced
   on only one of the two doors.

2. **"The user cancelled" is honoured only in ask mode; pin/auto
   modes answer the next question anyway.** `pairing_.declined` is
   checked in `ask()` (`:86`) and nowhere else. After Back
   (`onPairReply` plain cancel, `:301-309`: declined set,
   `cancelPairing` sent), a question that was already in flight
   from BlueZ is answered normally by the other modes —
   probe-verified: `requestConfirmation` → ok, `requestPinCode` →
   PIN 0000, `requestAuthorization` → ok (`:144-193` never look at
   `declined`). `authorizeService` (`:195`) likewise allows the
   cancelled device's profiles via `ours()`, and `displayPasskey`
   republishes its code. CancelPairing is asynchronous; the whole
   point of remembering `declined` is the questions that arrive
   while it takes effect, and three of the four answer paths ignore
   it. The tick timeout (`:458`) sets the same flag with the same
   partial effect.

3. **Acceptance is granted before pairing succeeds, and never
   expires.** `onInboundReply` accept (`:345-382`) inserts the
   path into `accepted_` and calls `setTrusted` at the moment the
   wizard says Yes — for `Kind::Display` there is not even a call
   answered; the pairing may still fail, be cancelled by the
   device, or never complete. `authorizeService` then allows any
   service (the `uuid` is used only in the refusal log) for that
   path for the life of the process: probe-verified, a display
   accept followed by no pairing at all still authorizes a service
   with `paired=false`. Nothing ever removes from `accepted_` —
   not a later reject of the same device, not unpairing/forgetting
   it, not `released()`. Identity is the bare object path
   (adapter + MAC), so a different physical device later presenting
   the same MAC on the same adapter inherits the authorization.
   The header documents "one the user accepted" as allowed; it does
   not document "forever, paired or not".

4. **Resume callbacks have no generation; a stale answer ends the
   new wake.** `onResume` (`:384-395`) explicitly allows a new
   wake while one is running (`endResume("a new wake")`, then
   `powerOn` again), but `poweredDone(bool)` carries no token and
   `connectDone` only a path. Probe-verified: two wakes, the first
   `powerOn` then fails — its `poweredDone(false)` ends the
   *second* resume, and the second's `poweredDone(true)` is then
   ignored; nothing reconnects. The connect arm is the same shape:
   a delayed `connectDone` for a path the new wake is also
   connecting advances the new sequence early (two connects in
   flight, the real callback then mismatches `connecting_` and is
   dropped). `endResume` also cancels nothing in flight — the Bus
   has no cancel — so a power-on/connect already issued completes
   after "the device sleeps again" (`:397-399`), powering the
   controller during sleep; only further connects are stopped.

5. **`released()` and a lost `pairDone` leave pairing stuck, with
   no deadline of the agent's own.** `released()` (`:236-239`)
   clears the pending question and the ready key but not
   `pairing_`, publishes no `pair_result`, and does not clear the
   passkey. Probe-verified: pair, `released()`, next `pair_cmd` →
   `error:busy`, `nextDeadline() == -1`. Recovery depends entirely
   on the glue eventually delivering `pairDone` for a Pair call
   issued to a bluetoothd that may have died or handed the default
   agent to someone else (whose questions this agent will now
   classify as inbound and refuse, or take to the wizard as a
   registration). `tick()`/`nextDeadline()` (`:455-471`) bound the
   pending question and the resume, but not the pairing, although
   the agent chose both pair timeouts (`kPairTimeoutMs`/
   `kPairAskTimeoutMs`); a Bus arm that never calls back (the
   DbusBus review's silent failure exits) wedges every future
   pairing until the process restarts, and Nano is told only
   "busy", never that its pairing died.

6. **A pair command is run even when this agent is not BlueZ's
   default.** `onPairCmd` never checks `registered_`.
   Probe-verified: `start()` with no `setRegistered(true)`, a
   `pair_cmd` still publishes "`<seq>` pairing" and calls
   `bus_.pair`. The design's premise (Agent.h) is that pairing on
   its own connection makes BlueZ ask *this* agent — true only
   while it holds the default registration. In the window after
   bluetoothd restarts, or after another agent takes over (the
   DbusBus review's replacement finding), Nano is told the agent
   took the command — the result whose documented meaning is
   "else it pairs without the agent" — while the questions go to
   whoever is default, or nowhere. `sys.thimsy.btagent.ready`
   exists precisely so this state is known; the decision layer
   does not consult its own copy of it.

7. **`start()` clears only some of a previous agent's leavings,
   and value-identity then hides the wizard's answer.** `start()`
   (`:34-41`) clears `pair_request`, `inbound_reply` and `ready`,
   but not `sys.gammaos.bt.inbound`, `passkey`/`pk_variant`, or
   `pair_reply`. Probe-verified: a stale inbound request and a
   stale passkey `999999` survive start and stay on screen; a
   stale `pair_reply` of "`1 confirm`" also survives, `askSeq_`
   restarts at 0, the first new question is seq 1 again, and the
   wizard's genuine "`1 confirm`" rewrite is byte-identical to
   what `seen_` already holds, so `keysChanged()` (`:241-255`,
   change = value differs) never delivers it — the question times
   out unanswered. The same value-identity applies to every
   watched key whose writer's sequence can repeat across a restart
   the agent does not share: an identical `pair_cmd` or `resume`
   value rewritten after Nano/session restarts is invisible, with
   no result published for the command.

## Medium

8. **A display notification for another device actively cancels
   its pairing.** `displayPasskey` for a non-ours device goes
   through `inbound(0, …)`, whose refusals call
   `bus_.cancelPairing(path)` when there is no call to reject
   (`:110-114`). Probe-verified: not receiving, a display code
   for the phone → `cancelPairing` on the phone. A display is a
   notification, not a question; refusing to *show* it need not
   end a pairing the user may be conducting some other way (a
   phone-initiated pairing while the Receive screen is closed, a
   second device while one question is pending). `displayPinCode`
   (`:215-227`) at least returns false and lets BlueZ decide, but
   it is also stricter than `displayPasskey`: a PIN display for
   the very device whose request is pending is refused, where a
   passkey display for it is published (`:116-120`) — and that
   publish updates neither `pending_.variant/key/published` nor
   the deadline, so the wizard's inbound line keeps the old
   variant/code while `passkey` shows the new one, and an accept
   answers the original call kind (e.g. replies PIN 0000 to a
   request whose displayed code the user just compared).

9. **The leave-grace deadline is not restored by re-entering
   Receive, and passkey/inbound cleanup is asymmetric.**
   `onInboundOpen("1")` returns at once (`:335`); probe-verified,
   close → reopen after 1 s → the request is still refused at the
   3 s grace expiry while the Receive screen is open and the user
   is looking at it. Conversely each distinct non-"1" value
   re-arms the grace from now. On the cleanup side,
   `clearPending()` never clears the passkey: an inbound display
   refused, timed out or withdrawn leaves its code in
   `sys.gammaos.bt.passkey`/`pk_variant` indefinitely (only
   `pairDone` and the next `pair_cmd` clear it), and the accept
   arm (`:380-381`) bypasses `clearPending()` entirely, leaving
   `inbound` to whatever Nano last wrote.

10. **Reconnect identity is a snapshot, taken on trust.**
    `poweredDone` (`:401-415`) builds the list once: duplicate
    paths in `pairedDevices()` count twice against the cap (4 at
    base, 16 at tip) and connect twice; `nextConnect()` does not
    re-check paired/trusted/input/connected before connecting, so
    a device forgotten or untrusted during the 40 s window is
    still connected, and one that connected by itself is connected
    again. Order is the Bus's enumeration order with no recency,
    so which pads make the cap is arbitrary. A wake also does not
    coordinate with a pairing or pending question in flight: it
    powers on and connects, potentially including the device being
    paired. `onResume` accepts any non-empty value (no seq parse),
    and `onPowerState` only ever stops a resume — a
    sleeping→awake→sleeping sequence coalesced into one
    `keysChanged()` batch is value-identical to the last seen
    "sleeping" and never re-delivered (finding 7's mechanism).

11. **Smaller contract edges.** The constructor accepts an empty
    `now` function and calls it unguarded (`log_` is guarded,
    `now_` is not) — `bad_function_call` on the first question.
    `call == 0` is the display sentinel, so a glue token of 0 for
    a real question makes `refusePending` cancel the pairing
    instead of rejecting the call, and answers are sent to token
    0. Entry points do not validate `path`: an unparseable path
    gives `mac == ""`, an inbound line no `inbound_reply` can ever
    match (the reply parser wants a MAC), busy-blocking the wizard
    until timeout. `cancel()` carries no identity (BlueZ's Agent1
    Cancel has none), so it clears whatever is pending, including
    an inbound display that was not the withdrawn request.
    `keys_.set`/`bus_` calls return no success, and `setKey`
    records the value as seen regardless, so a failed publish of
    the question/ready/passkey is indistinguishable from success
    until the deadline refuses an unasked question. The inbound
    reply value is logged verbatim (`:354`), newline and all.

## Checked / cleared

- Ask-mode question/answer round trip, seq matching, wrong-kind
  answers refused, Back before/during a question, the minute
  timeout, BlueZ withdrawal, pin/auto answers, AlreadyExists as
  success, unknown-device and busy results, inbound only while
  receiving, the Yes-closes-screen-first grace, inbound PIN 0000,
  passkey-entry refusal, service authorization for paired devices,
  and wake reconnect of trusted input devices are all pinned by
  `agent_test.cpp` and read as intended.
- `keysChanged` handling order (pair_cmd before pair_reply,
  inbound_open before inbound_reply, resume before power.state)
  matches the documented writer races; the agent's own writes to
  watched keys update `seen_` so they do not re-trigger it.
- Clock is monotonic in `main.cpp`; `nextDeadline` in the past
  polls with timeout 0 and `tick()` runs after `keysChanged()` in
  the loop, so an answer arriving in the same batch as its
  deadline is honoured rather than raced.

## Refactors, in leverage order

1. One pending slot, enforced at both doors: `ask()` refuses or
   queues behind an active pending (and `onPairCmd` refuses while
   an inbound question is waiting), so no call token is ever
   dropped silently.
2. Gate every answer path on `declined` (and on `registered_` for
   `onPairCmd`), not just `ask()`.
3. Make acceptance expire with the pairing it accepted: record it
   on pair success (or clear it on failure/reject/release/unpair),
   and authorize by device identity plus paired state, not path
   alone forever.
4. Generation tokens on `poweredDone`/`connectDone`/`pairDone`,
   and a pairing deadline in `tick()`/`nextDeadline()` with a
   published error result; `released()` ends the pairing the same
   way.
5. Clear the full stale set in `start()` (inbound, passkey,
   pair_reply) and make watched-key delivery sequence-aware where
   the writer has a seq, so identical rewrites are not lost.

## Gaps

Probe-verified from a base extract over a fake bus; no BlueZ,
bluetoothd restart, wizard or device run, so whether BlueZ ever
asks a second question while one is pending, how promptly a dead
bluetoothd errors the Pair pending call, and whether Nano's seq
writers can repeat a value across a restart the agent survives are
assessed from the contracts and call sites, not observed. Tip
assessed by diff (`Agent.cpp` identical; `kMaxReconnect` 16).
Extract cleaned up.
