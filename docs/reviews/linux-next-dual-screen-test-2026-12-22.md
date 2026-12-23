# Adversarial review: `linux/src/thimsy-session/tests/dual_screen_test.cpp` (763 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (36 tests). Current linux-next tip
`b7f38abd` adds 16 lines to this file (a plane-left-turned test,
CU-TURN-11) and 6 to the module (uprighting planes at lease end);
PR #164 (`af0ddc04`) carries this file byte-identical to base. Every
finding below stands at tip and survives #164; the tip's new test is
not reviewed here.

Evidence: full read of the test, `core/DualScreen.h`,
`modules/DualScreen.cpp`, `libthimsy/testing/fake_kms.h`,
`session_sys_fake.h`, and the DisplayRoute helpers the module reads
through. The suite was built standalone at base (ASan+UBSan, the
session Makefile's own flags) and run: **36/36 passed**. Twenty
subject mutations were run against that build: **thirteen stayed
green**, seven went red (two of them controls). Deduped against the
Display.cpp, display_test and NanoMenuMonitorMode reviews: the
MonitorMode review's `main_now` fail-open (anything not `"panel"`
reads as monitor) is cited where this suite enshrines it, not
re-raised; terminal-latch and fire-and-forget-property themes there
are that file's.

## Verdict

Strong where it looks, and it runs in CI (`tests/run.sh` →
thimsy-session `check`): exact ioctl call vectors for the probe and
a launch's leases, lease fds checked open then closed, master
dropped before Nano restarts, the trial's expiry boundary at
−1 ms/+1 ms, a launch during the trial ending it with the timer
changing nothing under the game, safe-mode/ABI hook gating, and
Dual-Stack's single lease with exact environment. The false
confidence is in identity and enumeration: almost every fixture
presents exactly one candidate for every choice the subject makes,
so "first", "the listed one" and "the panel" are never actually
distinguished, and the failure arms of the lease lifecycle cannot
be presented with the fake as written.

## Medium-high

1. **One candidate for every choice; order and identity unpinned.**
   `facts()` lists one output and connects one panel (`:28-35`);
   the module fixture's device.json lists one output (`:240`) on a
   card with one panel. Mutations that stayed green: panel
   selection taking the *last* connected panel instead of the first
   (`core/DualScreen.h:160-168`, where "first" is `std::map`
   lexicographic order, not device or card order), listed-output
   selection taking the last connected listed output instead of the
   first in device.json order (`:147-154`, the header's stated
   rule), the two-panel rule accepting a second panel that
   device.json lists as an output (the `listed` skip at `:223-225`
   deleted), and `isPanelConnectorName` matching the prefix without
   the dash (`"DSIX-1"`, `"eDP"` bare — `PanelNames` at `:102-109`
   presents only well-formed names and two non-panels). No fixture
   has two listed outputs, a panel plus a second panel type
   (DSI+eDP), or a listed panel-shaped output beside an unlisted
   panel, so which screen the game and overlay get on such a device
   is decided by code no test distinguishes.

2. **The command dialect is one shape, and answer precedence is
   sampled.** Green mutations: `keep` accepting trailing words
   (`parseMainCommand`, `core/DualScreen.h:248-262`), `try panel
   game` with no package accepted, `try monitor` always persisting
   `"monitor"` even when nothing was kept (the conditional at
   `:310`), and `try panel` answering `error:trial` before
   `error:game` when both hold (the check order at `:291-302`).
   `ParsesNanosArguments` (`:141-154`) presents no tabs, no
   leading/trailing/double spaces (the parser splits on `' '` only),
   no `keep`/`revert` with arguments, no five-word try, and no
   package containing spaces or shell-shaped text; the module-level
   `ask()` is only ever sent well-formed commands, so a `Bad`
   command through `onRequest` — its answer, its log line, that it
   changes nothing — is unpresented. The one precedence that is
   pinned is incidental: keep-after-launch expecting `error:trial`
   (`:627`) caught a keep-refused-in-game mutation.

3. **Hotplug settle is asserted by construction, not by test.**
   `hotplug()` (`:283-291`) advances the clock exactly 1000 ms —
   `kDisplaySettleMs`'s current value, copied as a literal — and
   ticks. Replacing the settle timer with immediate evaluation in
   `onUevent` (`modules/DualScreen.cpp:82-86`) stayed green, so
   nothing pins that a hotplug waits, that a second hotplug inside
   the window extends or coalesces it, or that the state published
   during the window is the old one. The device.json
   `outputs.settle_ms` override and its clamp to `kMaxSettleMs`
   (`:65-69`) are never presented, nor are uevent shapes other than
   `change`+`HOTPLUG=1` (add/remove, `HOTPLUG=0`, another card's
   devpath). And no hotplug is ever presented while leases are out:
   unplugging the monitor under a running game, or the panel,
   exercises `evaluate` publishing new `main_now`/`second` under a
   live lease, which no test looks at.

4. **The lease lifecycle's failure and re-entry arms cannot be
   presented.** `FakeKms` can refuse all leases or hold master
   elsewhere, but cannot fail the *second* `createLease`, a revoke,
   `dropMaster`, or `readCard` part-way; so the partial-failure
   cleanup in `launchFds` (`modules/DualScreen.cpp:208-218` —
   first lease revoked, card dropped, `leased` key cleared, no fds
   handed out), the Dual-Stack create failure (`:188-196`), and
   revoke/drop failure logging in `release` (`:266-285`) are all
   unexercised. Deleting the defensive `release(ctx)` at the top of
   `launchFds` (`:141`, "a launch that ended unseen") stayed green:
   no test launches twice without an end, or ends twice. The
   `Greedy` module's second descriptor is asserted not passed on
   (`:538-545`) but never asserted closed — a leaked fd per launch
   would pass. In the main lease test the environment is checked
   by searching for `THIMSY_OUTPUT=HDMI-A-1` among the entries
   (`:398-402`), not exact equality as the panel and Dual-Stack
   cases do, so extra environment would pass there.

5. **The probe's connector choice and verdict shapes are sampled
   once.** `probe` prefers a connected connector
   (`modules/DualScreen.cpp:303-307`); deleting that preference so
   it leases the first connector regardless stayed green, because
   the fixture card's first connector is always the connected DSI
   panel. Unpresented: first connector disconnected, no connectors
   at all, `readCard`/`planLeases` failure in the probe (publish
   `"0"` for the boot vs retry), revoke failure after a successful
   lease, `SET_MASTER` failing with an errno other than `EBUSY`,
   and a respawned session trusting a stored `"1"`/`"0"` without
   probing (`:72-79`) — including a stored verdict from a different
   card. The card-not-there-yet and Nano-holds-the-card retries are
   well covered; what a *wrong* verdict would look like is not.

6. **Two-panel and Dual-Stack configuration is one dialect.**
   Green mutations: `panels.count` clamp widened to allow 3
   (`modules/DualScreen.cpp:70-71`; count 0, negative, non-integer
   and 3 are all unpresented, and what a 3-panel device should do
   is undecided in the suite), and Dual-Stack accepting any
   non-empty `dual_stack` value instead of exactly `"1"` (`:181`).
   At module level there is no fixture where Dual Screen is active
   on a two-panel device (the dual-wins branch, `:156`), where
   Nano's named menu panel is stale or disconnected (core-only
   coverage, `:131-139`), or where a Dual-Stack game is gated by
   safe mode / hook-off / missing ABI copy (the gates at `:162-179`
   run before the stacked branch and are only presented for
   ordinary games). The stacked lease's object set is checked for
   containing both connectors (`:735-737`), not exact equality, so
   duplicated or extra objects — which `FakeKms::createLease`
   accepts, since it does not check duplicates within one lease —
   would pass.

7. **The trial's 15 seconds is a self-oracle.** The boundary test
   advances `kMainTrialSeconds * 1000 - 1` then `1` (`:599-603`),
   reading the constant from the subject header. Mutating
   `kMainTrialSeconds` 15→10 stayed green; 15→5 went red only
   incidentally, because the launch-during-trial test advances a
   literal 5000 ms and expects the trial still open. So the suite
   pins the trial length only to "> 5 s", although 15 s is the
   cross-process contract with Nano's Keep prompt countdown
   (`core/DualScreen.h:61-62`). Unpresented around it: keep pressed
   at the expiry boundary, `try monitor` during a trial at module
   level (core-only, `:186`), revert after keep, the mode leaving
   `dual` mid-trial (only unplug ends it in a test), and an external
   write to `persist.gammaos.display.main` during a trial.

## Medium

- **The fixture has two sources of connected truth that never
  diverge.** `evaluate` reads sysfs status; `planLeases` reads the
  KMS card and does not check `connected` at all
  (`libthimsy/src/kms.cpp:309-353`). In the fixture the fake card's
  connectors are always `connected=true` even when the test writes
  sysfs `disconnected` (`hdmi(false)`), and no launch is attempted
  in that state, so sysfs-connected/KMS-disconnected (and the
  reverse) lease behaviour is unpresented. The fake card's
  connectors also carry no modes, and `SET_MASTER` on an
  already-master file succeeds silently.
- **Sysfs and device.json dialects are one shape.** Status files
  are only ever `"connected\n"`/`"disconnected\n"` on `card0`;
  `connectedConnectors`' other shapes (missing status, `"unknown"`,
  a second card with the same connector name, non-connector
  entries) and `listedOutputs`' filtering (invalid connector names
  left out, missing `kind`) are DisplayRoute's, but this module's
  published keys depend on them and no fixture varies them.
  `set()` in the fixture (`:292-300`) routes persist vs key changes
  by hand, so the real watch routing for the three watched keys is
  assumed, not presented.
- **Existence over exactness in the small.** `svc.logged(...)` is a
  substring search throughout; several tests assert a log line and
  a key but not the full published key set (e.g. `second_id` is
  checked in one test, `panels_split` in two, `leased` mostly).
  `why` strings are asserted for two panel failures and no dual
  failures. There is no test-count floor: the session Makefile's
  `unit` target totals counts across suites and fails only on a
  missing summary line, so deleting tests from this file is green
  in CI as long as the rest pass.
- **One game shape.** The holder's game is always
  `ppsspp`/`standalone`/hook-on/`kms` except where a test flips one
  field; `display` and `hook` values other than the presented ones,
  a second launch with a different game after the first ends, and
  `gamePgid` shapes (0 vs a pid is presented; negative is not —
  `onRequest` tests `> 0`) are unpresented. `ThePanelAsTheMainScreen`
  enshrines the fail-open reading of an unknown `main` value as
  monitor (`:64-65`), cited from the MonitorMode review.

## Cleared

- Capability gating is genuinely pinned: leases, listed output and
  Nano two-screens each removed in turn at core level, and the
  Nano-two-screens gate at module level including no leases on
  launch (mutation removing it went red, 2 failures).
- `second_id` `"1"`/`"-1"` is literal-asserted (mutation to `"2"`
  red); panel-as-main environment `"panel"` is exact (mutation to
  the connector name red); trial surviving unplug is caught
  (mutation red).
- The probe's exact call vector (`set_master`, lease of the panel's
  objects, revoke, `drop_master`), the launch lease object sets,
  master held during the launch and dropped before `launchEnded`
  completes, and both lease fds closed at the end are all asserted
  exactly, not by substring.
- Safe-mode and missing-ABI hook gating, including recovery when
  the hook copy appears, and the card-not-there-yet retry at first
  launch with no premature `"0"` verdict, are presented with the
  negative log asserted too.
- The suite runs in CI via `tests/run.sh` → thimsy-session `check`,
  sanitized; it is not a skip-in-CI suite.

## Refactors, leverage order

1. Give the fixtures a second candidate everywhere a choice is
   made: two listed outputs (first disconnected, both connected),
   DSI+eDP panels, a listed panel-shaped output, and assert the
   chosen main/second by name; decide and pin whether "first panel"
   means lexicographic, card order or device order.
2. Pin the cross-process constants literally: 15 s trial (advance
   14999/15000 as literals), settle 1000 ms (assert nothing
   changes at 999 ms, changes at 1000), and present
   `outputs.settle_ms` override/clamp and a hotplug during a lease.
3. Add failure injection to `FakeKms` (fail the nth createLease,
   revoke, dropMaster, readCard) and present partial-lease
   cleanup, double launch without end, double end, and the greedy
   descriptor's closure.
4. Table-drive `parseMainCommand`/`answerMainCommand` over the
   dialect edges (tabs, extra words, precedence pairs) and send a
   bad command through the module.
5. Present the probe's other verdicts (first connector
   disconnected, no connectors, plan/revoke failure, stored
   verdict on respawn) and the two-panel config edges (count
   shapes, dual-active on two panels, Dual-Stack under the hook
   gates, exact stacked object set).

## Gaps

No device run; the tip's plane-uprighting change and its new test
were diffed, not built. `planLeases`/`readCard` internals are
libthimsy's and were read only where this suite's fixtures touch
them. Mutations were subject-side only; fixture mutations (e.g.
shrinking the fake card) were not run.
