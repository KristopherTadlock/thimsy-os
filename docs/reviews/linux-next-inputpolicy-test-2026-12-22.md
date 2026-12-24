# linux-next adversarial review: `nano/platform/linux/tests/inputpolicy_test.cpp`

Queue base `373eaef6` (670 lines, 27 tests). At linux-next tip `fe5b0e7a`
the test grew 64 lines (the overlay `wantsDevice` phys filter and
ABXY-swap-is-player-1's-alone); the subject grew the matching
`wantsDevice`. None of the findings below is touched by that delta; all
stand at tip. Review only — no fixes.

Suite built from a base extract with the same sources `platform.mk`
links (`InputPolicy.cpp`, `MenuFeed.cpp`, compat log/properties,
libthimsy config) under ASan/UBSan: **27/27 passed**. (The in-tree
`make check` memory guard refuses on this VM; CI wiring verified by
reading: `PLAT_TESTS += inputpolicy_test` in `platform.mk`, run by
`tests/run.sh linux`.) Ten mutation probes against `InputPolicy.cpp`:
**5 stayed green** (named below).

## Verdict

One of the better lease-lifecycle suites in the queue. The fake is a
real `SOCK_SEQPACKET` socket speaking padd's record format, so packet
boundaries, EOF, reconnect and request ordering are presented for real,
not mocked: lease taken/given back on the menu's own connection, the
mirror property never written, a lease not taken re-asked at the next
read (I3), the standby summon-lease held one extra read (I4) including
the second-summon and close-while-held arms, per-pad print/family/rule
codes (I1), monotonic stamps. The gaps are at the edges the fake
cannot reach: failure of a send, packet size/count extremes, the
standby retry throttle, and a touch-calibration dialect with exactly
one shape.

Deduped against the padd io/router/shared-cases reviews (tap server
side, lease semantics there), the NanoMenuInput review, and
`gamemenu_test.cpp` (which pins `requestGameAction`'s happy paths:
lease-off-then-action, standby kept, fresh connection, no padd) and
`protocol_tables_test.cpp` (which literal-pins the lease words). Only
new mechanisms filed.

## Findings

### 1. Medium-high: packet size and count are unbounded, and truncation is silent

`readTap` and `drainLocked` loop `recv` until `EAGAIN` with no packet
or record budget, holding `mu_` throughout: a padd (or anything that
can write to the tap socket) flooding batches starves the menu thread
inside one call — the "never blocks" contract in the header is only
about a single `recv`. In the other direction, one packet larger than
`kMaxPacket` (512 records) is truncated by the `SOCK_SEQPACKET` `recv`
with no `MSG_TRUNC` check: the tail, including the closing
`SYN_REPORT` and any key releases in it, is dropped silently, which
is exactly how a menu ends up with a stuck held button. Probe-verified
with an appended test: a 602-record packet (pad record + 600 axis
records + SYN) reads back 511 events, last value 510, no SYN, no
error. The suite's largest batch is 5 records, so neither bound is
presented; `drainLocked` has the same shape (a summon record past the
512th in its packet is never seen, so its lease is never given back).

### 2. Medium: the fake can never fail a send, so every send-failure arm is unpresented

`Tap::send`/`sendRaw` write to a client fd that `accept4` returned
without `SOCK_NONBLOCK`, from a single-client listener with backlog 4;
nothing in the fixture can make the subject's `request()` fail, fill
the socket buffer, or refuse a connection with a full backlog. So
these arms have no presentation here or in `gamemenu_test.cpp`:
lease-off send failing in `silenceGamePad(false)` (close gives it
back), `requestGameAction`'s lease-off-fails / action-fails-and-
re-leases / standby-send-fails-then-fresh-connection paths,
`leaseTap`'s request-fails-after-connect, and `connectTap`'s
backlog-`EAGAIN` case. Mutation-verified in the small: deleting
`MSG_DONTWAIT` from `request()` — the header's "never blocks" — stays
green, because no test ever fills the buffer it would block on.

### 3. Medium: standby retry throttle and standby-off-while-silenced are deletable

Deleting the `kStandbyRetryMs` (1 s) throttle in `standby()` stays
green: no test calls `standby(true)` twice against a missing padd, so
the once-a-second retry the header promises (and the frame-rate
connect loop it prevents while padd is down) is unpinned. Deleting
the `if (silenced_) return;` guard also stays green: `standby(false)`
while silenced — which without the guard closes the lease's
connection under the menu — is never presented, and neither is
`standby(true)` arriving while silenced then `silenceGamePad(false)`
keeping the connection (the composition the parked overlay actually
lives in; each half is tested only separately). Related unpresented
composition: `silenceGamePad(false)` while a summon lease is pending
(`on == silenced_ == false` early-returns after clearing `wanted_`,
leaving `summonLeasePending_` for the next `readStandby`).

### 4. Medium: touch calibration is one dialect; invert X/Y can be swapped green

The three mount cases are: no touch key, touch with no flags, and
touch with `swap_xy=true`, `invert_y=false`. `invert_x` is never set
at all and `invert_y` never true, so swapping the X and Y arguments
to `mountFromDevice` stays green (mutation-verified) — a device whose
calibration is invert-X-only would mount mirrored and no test would
notice. Also unpresented: flags without the touch key, `touch=0` or
garbage values, `swap=false` with an invert true (the
any-flag-written branch with swap off), and the ro.* write-once
assumption the comment relies on is only as good as the scratch store
(the real store's behaviour is the properties suite's, not checked
here).

### 5. Medium-low: player identity is unbounded and aliases; packet grammar is one shape

A pad record's code is taken as the player number unchecked.
Probe-verified: player 60000 is reported as player 60000 in `players`
while its ABXY state silently aliases player 63's (`tapKey` clamps
≥64 to 63), so two such pads would share print/tag/held state while
claiming distinct players. Padd only sends 1–16, but nothing here
pins that the reader defends or even documents the bound. Packet
grammar likewise has one shape: every batch starts with exactly one
pad record; a batch with no pad record (header says player 0, passed
as read — untested), a pad record mid-packet switching player for the
records after it, two pad records, a garbage code-family value
(`padCodesFromNumber` of an out-of-range number), and `MSC_SERIAL`
tag values other than 1/2 are all unpresented. The keyboard case
(player 0) is presented; the no-record case it is conflated with in
the header is not.

### 6. Medium-low: append semantics are pinned for events only

`readTap` appends to `out` (pinned), but `players` and `ruleCodes`
appending — and the size invariant between the three vectors when a
caller reuses non-empty ones — is not: every test passes fresh or
cleared vectors, and one (`PadRecordsNameThePlayerAndReadItsPrint`)
clears `evs` but passes no `players` on the second read, so a
`players` that was cleared, or not appended, would stay green. The
null-`out` case is a crash by construction (`out->push_back` with no
check) and the header does not say `out` must be non-null while
`players`/`ruleCodes` may be null.

### 7. Low: floors and defaults

No test-count or case-name floor (the platform.mk runner sums counts
but pins none per suite), so deleting a case is invisible. The
literal pins cover `kInterceptKey`/`kDefaultTapPath` and the touch
keys, but `Options`' default `tapPath = kDefaultTapPath` is not
pinned — changing the default leaves the suite green.
`DevicesAreLeftAlone` presents a pipe fd for all three `Opened`
kinds; that proves nothing is asked of the descriptor, but a real
evdev node's grab state is, by design, another suite's problem.
Event `input_event_usec` is never asserted, only the seconds and
their clock.

## Cleared

Lease on/off packet order and single-asking, mirror property
untouched at create/silence/destroy, re-ask after padd restart and
after a failed first take (including on the standby connection),
summon-lease hold/give-back timing (I4) in all three arms, drain
before taking the standby lease, per-pad print + code family + rule
code (I1), keyboard pass-through, summon pass-through, monotonic
stamps, too-long tap path, newest-policy seam with no stale active
pointer, truncated final record dropped. Mutations in these areas
(summon detection, same-state early return, drain-before-lease,
family `setCodes`, reconnect-without-lease) all went red.

## Gaps / evidence limits

Minimal-link sanitized build from a base extract, not the in-tree
`platform.mk check` (memory guard); CI wiring by reading. Ten named
mutations, not exhaustive. The fake Tap is not padd: lease semantics
on the server side (one lease per connection, summon grants) are
assumed from the protocol docs and covered, if at all, by the padd
suites. No device, real padd, or touchscreen run; touch behaviour is
property-string shape only. Tip delta assessed by diff via relay.
