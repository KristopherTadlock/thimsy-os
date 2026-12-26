# Adversarial review #426: `nano/platform/linux/InputPolicy.cpp` (407 lines)

Reviewed at queue base `373eaef6` (sha256 `9db7180d…`, verified against
the laptop worktree). At linux-next tip `6ec58779c` the file gained only
`wantsDevice` (the overlay leaves padd's gamepads alone, ROOT-ORDERS-5)
plus its `Options` fields; the header's player wording also changed
(players 2–16 drive no menu, though `readTap` still accepts any player).
Finding 5 is that tip addition; everything else stands at tip.
Review only, no fixes.

Evidence: full read of the subject and `InputPolicy.h`, its callers
(`MenuFeed.cpp`, `GameMenu.cpp`, `LinuxPlatform.cpp`, `rescue_main.cpp`,
`NanoMenu::menuFeedPoll`), the seam contract in `NanoPlatform.h`
(`silenceGamePad`: any thread), padd's peer (`io/Control.cpp`
`TapServer`, `core/Router.cpp` `tapRequest`, `HotkeyRouter::runAfterThaw`),
and `NanoAbxy.h`'s tap-key state. Standalone build of the base extract
(real headers, stubbed properties/log; ASan would not run in this VM, so
plain `-g`): two probe programs with a real `SOCK_SEQPACKET` fake tap
drove findings 1–4; a third compiled the tip file and drove finding 5
against a fake sysfs.

Dedupe: the `inputpolicy_test.cpp` review already filed this file's
unbounded `readTap`/`drainLocked` loops and silent packet truncation,
unbounded player numbers aliasing ABXY state, null-`out`, send-failure
arms being unpresented, and the standby-throttle/silence-off-while-pending
compositions; the initial comprehensive review filed the tap socket
trust hole (no peer check either direction), padd's EAGAIN packet drops
with no resync, and the unthrottled reconnect. None of that is refiled
below; what is new is the state and lifetime behaviour around the lease.

**Verdict:** the lease state machine itself is careful — drain before
taking the standby lease, summon lease held one extra read, lease-off
before the game action on one connection, re-lease when the action send
fails, errno preserved across close. The holes are at its edges: the
global that seams reach it through has no lifetime, a queued send is
reported as padd having acted, the fd number is treated as the
connection's identity, and one `requestGameAction` path leaves the
silence still wanted so the next feed read takes the lease back.

## Medium

1. **`requestGameAction` outside the silenced path leaves `wanted_`
   set, so the next feed read retakes the lease it just gave the game.**
   Only the silenced branch clears `wanted_`/`summonLeasePending_`
   (`:298-300`). The standby branch (`:304-311`) and the fresh-connection
   branch (`:312-323`) return true with both untouched. Probe-verified:
   `silenceGamePad(true)` with padd absent (wanted, not silenced — the
   I3 state), padd appears, `requestGameAction("menu")` sends
   `action menu` and returns true, then `readStandby()` takes the lease
   (`silenced=1`, `intercept on` on a new connection). padd's
   `runAfterThaw` waits while intercept is held, so the emulator menu
   key is deferred behind a lease Nano took after asking for it, and the
   menu that closed to let the game have the pad has silently taken it
   back; only a later `silenceGamePad(false)` (drop_input toggling)
   undoes it. The summon-pending variant is the same shape: probe-verified
   order on the standby connection is `action menu` first and
   `intercept off` only at the next `readStandby`, so the action waits
   on a lease this client still holds, and if feed reads stop it never
   runs. Reachable when the Quick Menu row is used while the lease was
   never taken (padd restarting) or a summon lease is pending.

2. **`active()` is an unowned raw pointer, and destroying the newest
   policy orphans any older one.** `create` stores `p.get()` in
   `gActive` (`:402-405`); `MenuFeed.cpp` and `GameMenu.cpp` load it and
   dereference with no ownership, while the seam contract says
   `silenceGamePad` is any-thread and the destructor's CAS (`:79-84`)
   does nothing for a caller that already loaded the pointer and is
   blocked on `mu_` — it wakes into a destroyed object. Probe-verified
   the deterministic half: create `a`, create `b`, destroy `b`, and
   `active()` is null while `a` is alive, so the seams reach no policy
   even though `nanoplat::get().input` may still point at `a` — two
   sources of truth for the same object. Production makes one policy per
   process (`LinuxPlatform.cpp:53`; rescue constructs its own and never
   registers it), which is what keeps this latent; any platform
   recreation, test, or shutdown race with the poll thread is exposed,
   and the test suite pins the orphaning as intended
   (`TheSeamsReachTheNewestPolicy`).

3. **The tap fd number is treated as the connection's identity, and
   events read in the same call that sees EOF are dropped by the
   caller.** `readTap` returns events already read even when a later
   `recv` in the same call sees EOF and closes the tap (`:345-350`):
   probe-verified `n=2, tapFd=-1, silenced=1`. `menuFeedPoll` then sees
   `fd (-1) != mMenuFeedFd`, clears its queue, calls
   `inputEventsLost`, and inserts the just-read events only `if (fd >=
   0)` — so a press/release batch padd sent before exiting is discarded
   (the lost-reset covers held state, but a summon or a capture key in
   that batch is simply gone). The mirror case: after EOF, the next
   `readTap` reconnects and `socket()` returns the lowest free fd,
   normally the same number (probe-verified `sameFdAsBefore=1`), so
   `menuFeedPoll`'s fd comparison sees no change, no `inputEventsLost`
   runs, and held-key/trigger state from the dead padd carries into the
   new connection. `tapFd()` also hands the raw fd to pollers with no
   protection against a concurrent close-and-reuse between
   `menuFeedFd()` and `poll`.

## Medium-low

4. **A queued send is reported as padd having acted; there is no ack,
   timeout, or validation.** `request()` success is only "in the socket
   buffer" (`:53-56`), yet `silenceGamePad(true)` sets `silenced_=true`
   and logs "on" on that basis: probe-verified against a server that
   never accepts or reads — `silenced=1`. A wedged (not dead) padd is
   indistinguishable from a healthy one: the menu believes the pad is
   silenced, the game keeps it, no tap events arrive, and nothing ever
   rechecks, because EOF is the only failure signal and a wedged padd
   never sends it. `requestGameAction` is the same shape with a sharper
   edge: probe-verified `requestGameAction("quit")` and
   `requestGameAction(nullptr)` both return true and queue
   `action quit` / `action `, which padd's `tapRequest` refuses (only
   `menu`); the header promises false when "nothing asked", but the
   only caller passes the literal `"menu"`, so the false-success is
   latent in the API rather than live in the row.

5. **Tip `wantsDevice` fails open, once, permanently for that node.**
   Any failure — phys unreadable, short read, missing file — returns
   true (`InputPolicy.cpp:240-252` at tip), and the callers insert the
   node name into `mOpenedDevices` either way, so a transient phys
   failure at hotplug (device still settling, teardown race) opens
   padd's gamepad node and the sweep never asks again until the node
   goes and comes back: exactly the game-writes-read-as-press exposure
   ROOT-ORDERS-5 exists to close, re-opened by one failed read. The
   check is also by basename against sysfs, then the caller opens the
   path afterwards, so an event-number reuse between check and open
   swaps the device under the decision; and the prefix is
   `thimsy-padd/p`, which probe-verified also matches a phys of
   `thimsy-padd/pxyz` (any uinput creator can claim either form —
   `thimsy-padd/keys` is wanted, `thimsy-padd/p…` is not). Callers pass
   only `/dev/input/event*` today, which bounds the basename half.

6. **Per-player ABXY state is never forgotten.** `readTap` calls
   `nanoabxy::setCodes`/`unswapTagged` keyed by `tapKey(player)` but
   nothing in this file ever calls `nanoabxy::forget` — not on lease
   end, padd EOF, reconnect, or player change. Held-face-button codes
   therefore survive across leases and padd restarts: the release batch
   padd sends on intercept-on for a button held from before is decoded
   with the previous lease's (or previous pad-in-that-slot's, or
   pre-ABXY-Swap-change's) stored code. A fresh press overwrites the
   slot, which bounds it to releases/autorepeats without a press in the
   new lease. `tapKey` also lands in the same 1024-entry state table as
   real fds (`stateOf(fd % 1024)`), so a device opened on fd 960–1022
   would alias a player's tap state; Nano's fd count makes that
   unlikely, not impossible.

## Low

- Silent failure paths: standby connect failure, `readTap` reconnect
  failure, and wanted-lease retry failure log nothing (the first
  `silenceGamePad` failure logs once), so a permanently wrong tap path
  or a padd that accepts but never grants is invisible in the log. The
  retry itself is unthrottled — already filed in the initial review.
- `readTap` heap-allocates and zeroes a 4 KB buffer on every call and
  `unswapTagged` reads the ABXY Swap property per face-button event,
  all under `mu_`, which any-thread `silenceGamePad` then waits behind;
  `drainLocked` puts its 4 KB on the caller's stack instead.
- Packet grammar is trusted beyond the pad record: summon code/value,
  event type/code/value, and batches with no `SYN_REPORT` are passed
  through as read (a keyboard packet's face-button codes are not
  unswapped, player 0). Padd is the only writer today; the trust hole
  itself is already filed.
- `digitizerMount`'s argument order is correct as written; the
  invert-X/Y swap the test review mutation-verified is a test gap, not
  a subject bug. `connectTap`'s empty-path `ENAMETOOLONG` and the
  `lastStandbyTryMs_ == 0` sentinel at monotonic 0 are cosmetic.

## Cleared

Lease-off-then-action ordering and re-lease on action-send failure (the
silenced path), drain-before-lease on the standby connection, summon
lease held exactly one extra read and cleared on take/close, reconnect
re-asking the lease while silenced, `MSG_NOSIGNAL|MSG_DONTWAIT` sends,
`SOCK_NONBLOCK|SOCK_CLOEXEC`, alignment-safe record decoding via
`memcpy`, player reset per packet, rule codes taken before the print
turns the key, errno preserved across `close` in `leaseTap`/`connectTap`,
too-long tap path refused, `deviceOpened`/`deviceClosing` genuinely
doing nothing, and the mirror intercept property never written.

## Gaps

No device or real-padd run; padd's side assessed from `Control.cpp`/
`Router.cpp` source. Relay amber (tiny jobs only), so verification was
the standalone local build above rather than the in-tree
`inputpolicy_test` on the laptop, and ASan would not run in this VM, so
probes are plain builds. The fd-reuse probe is an in-process analogue
(fake tap in the same process); in production padd is another process,
which makes reuse of Nano's tap fd number more likely, not less. Tip
assessed by diff plus the `wantsDevice` probe, not a full tip rebuild.
Threading finding 2 is from the documented any-thread contract and code
reading, not a TSan run.
