# Adversarial review: `nano/test/unit/NanoTypec_test.cpp` (831 lines, 36 tests)

Base `373eaef6`. Test and subject (`nano/NanoTypec.cpp/.h`) are byte-identical at
linux-next tip `b7f38abd` and on PR #164 (`af0ddc04`); only the consumer
`nano/NanoMenuMtp.cpp` differs by a few lines in each, so every finding stands
at tip and survives #164. Review only; no fixes.

Evidence: full read of the test, `NanoTypec.h/.cpp`, the consumer's
`typecTick`/`swapTick`/`noticeTick` view construction and write handling
(`NanoMenuMtp.cpp:617-952`), `nano/nano-typec-guard.sh`, unit closure and CI
wiring. Built standalone against the repo's GoogleTest stand-in
(`libthimsy/testing/gtest/gtest.h`) with ASan+UBSan: **36/36 passed**.
18 subject mutations run; 15 went red, 3 stayed green (all constant values,
finding 1). Probes for unpresented shapes noted inline. Deduped against the
`NanoMenuMtp.cpp` review (consumer defects are cited there; here only where
the test cannot see them) and the `NanoUsbGuard` test review.

Verdict: one of the strongest suites in the queue — exact state strings,
one-factor guard tables for swap/notice, boundary pairs (-1/exact) for most
timers, hour-long no-loop simulations, and every guard deletion tried goes
red. The false confidence is at the edges the pure-logic fixture cannot
express: the constants themselves, garbled/huge persisted state, unreadable
sysfs roles, partner identity between polls, and the consumer seam that
builds the views.

## Medium-high

1. **The timing/threshold constants are a self-oracle.** The fixture and the
   assertions are written in the header's own constants (`view()` sets
   `partnerForMs = kHostWaitMs`, `:24`; deadlines as `1000 + kFlipWaitMs`
   etc.), so the device-derived values can drift without a red test.
   Mutations staying green: `kFlipWaitMs` 5000→500 (the flip would give up
   before a charger's ~6 s hard resets end), `kNoticeHpdMs` 15000→1500
   (inside the ~7 s hot-plug window the notice exists to wait out),
   `kFullPercent` 95→50. A few constants are pinned only incidentally by
   literal scenarios (`kHostWaitMs`, `kSwapQuietMs` mutations went red).
   Nothing asserts the values the hardware findings chose.
2. **A garbled monitor-fix state fails open, and is never presented.**
   `step()` clears an unrecognised state and falls through to the flip
   decision in the same call (`NanoTypec.cpp:169`): probe-verified,
   `step(sink/no view, "what"|"flip"|"FLIP:1000", …)` writes `source`
   immediately, discarding the once-per-plug-in memory. The swap and notice
   state machines fail closed on garbled state and the test pins that
   (`:505-507`, `:719-722`); for `step()` only garbled *times* inside
   `flip:`/`sink:` are presented (`:127-128`), and those write `dual`. The
   state is a system property, writable by any same-uid process and carried
   across Nano versions; the host/dock/full-battery guards still apply, so
   the exposure is a re-try against exactly the ambiguous sink/no-PD
   partner the once-per-plug-in rule exists for.
3. **A huge state timestamp is signed-overflow UB.** `since()`
   (`NanoTypec.cpp:107-112`) accepts any non-negative `strtoll` result,
   including saturation. Probe under UBSan: state
   `tried:9223372036854775807` overflows at `t + kSettleMs`
   (`NanoTypec.cpp:163`); `done:<huge>` has the same shape at `:256`.
   The test presents garbled (`"x"`), empty and future (`flip:9000`) times,
   never huge, negative, signed, space-prefixed or trailing-junk ones.
4. **Unreadable roles are presented as the normal case, and the policy is
   asymmetric.** `view()` leaves `dataRole` and `opMode` empty (`:14-25`),
   so most flip tests run with an unreadable data role — and `step()` flips
   a sink/no-PD partner whose `dataRole` is `""` (probe), while an unknown
   `pd` (`""`) blocks the flip (`:57`). In the consumer, a failed
   `data_role` read leaves `""` (`NanoMenuMtp.cpp:793`): a dock whose data
   role cannot be read is treated as a monitor candidate, not left alone.
   Whether that is intended is nowhere decided or pinned; likewise
   `powerRole == ""` in the idle state and `opMode == ""` under the
   full-battery branch are never presented.
5. **`kept:` is never re-examined while a partner is present, and no view
   carries partner identity.** Probe: `step(partner sink, no DP, "kept:1000",
   60000, 0)` returns `kept:1000` forever — a monitor that renegotiates to
   supplying power, or loses its picture without the partner dropping, is
   never retried; the test only presents `kept:` → partner gone
   (`:181-198`). More generally every state machine keys on plug-in timing
   alone: a partner swapped for a different device between the consumer's
   500 ms polls, or dropped and returned inside a settle/unplug window,
   inherits `tried:`/`kept:`/`done:`/`dc`. The hour-long loops step the
   logic at 500 ms but with perfect views, so sampling aliasing — the
   swap's partner-drop-to-`off:` transition included — is unpresentable.
6. **The consumer seam that builds the views has no test at all.** Nothing
   exercises `typecTick`'s sysfs→view construction (partner/contract/DP/
   no-contract timer resets, any-port `plugged`, stale-DP-at-flip,
   capacity→`batteryLow`/`batteryFull` thresholds, asleep properties,
   `usbHold` inputs), its write-failure semantics (a failed `source`/`sink`
   write still advances the state; a failed `dual` write retries), property
   persistence across processes, or `nano-typec-guard.sh`. The guard
   silently exits for `port10` and up (`port[0-9]` single digit) while
   `pdPort()` can return such a name — the test presents `port2` at most
   (`:203`) — and its 25 s deadline and `tried:0` write are unpinned. This
   is where real sysfs shapes enter; the pure-logic suite cannot see any
   of it.

## Medium

- **`pdPort()` with two qualifying ports is first-wins**, and the consumer's
  order is `readdir` order (`NanoMenuMtp.cpp:626`) — nondeterministic if a
  second PD port ever appears. Revision parsing is `atof` (`:96`):
  `"3.0junk"` qualifies (probe); `""`, `"nan"`, `"-1"` are rejected but
  never presented.
- **Parser edges unpinned:** `productType("-1")` and an overflowing
  `id_header` both return 7 (`strtoul` wrap/saturation, `errno` ignored,
  `NanoTypec.cpp:204`) — a garbage identity reads as a defined product
  type; trailing newline returns -1 (the consumer trims, so this is
  contract, not bug). `current("[sink] [source]")` is first-bracket-wins,
  `"[ sink ]"` yields `" sink "`, which matches no role string and so reads
  as unreadable downstream. `adbConnected` correctly ignores the remote
  port and handles a final line without newline (probes), neither presented.
- **Precedence/combination shapes absent:** both notices due in one tick
  (charger first, replug next tick — probe) is never presented; a garbled
  `typecState` (`"flip"`, `"what"`) lets the swap ask (probe) while the
  guard table (`:460-462`) presents only well-formed `flip:`/`sink:`/
  `kept:`; notice-state duplicates/order (`"ddccrr"`, `"rcd"`) normalise
  silently.
- **Fixture realism:** `dock()` always sits exactly on the contract/boot
  thresholds (`:404-405`), and `SwapNeverLoopsWithADockThatFails` returns
  the dock contract-aged after every drop, where the consumer resets the
  contract timer and requires `kSwapAfterMs` again — the loop proves
  ask-once under easier-than-real views. `view()`'s default
  `partnerForMs = kHostWaitMs` puts every partner test exactly on the
  host-wait boundary.
- **Log strings are mostly unasserted** (seven substring checks); a wrong
  or missing log line is green almost everywhere. State and write values,
  by contrast, are asserted exactly throughout.
- **No count floor:** deleting individual `TEST`s stays green. Deleting the
  file would break the build (unit-closure lists the program, needs `-`),
  and the suite does run in CI (`tests/run.sh cxx` → `check-unit`).

## Cleared

- 36/36 under ASan+UBSan; 15/18 mutations red, including deleting the host
  guard, dock data-role term, full-battery `acOnline` term, `usbHold` cap,
  `pdPort` writability, adb state check, notice hub term, swap adb guard,
  kept settle, swap `off:` transition, `noticeHolds` hot-plug term, and
  swapping the flip late thresholds.
- Boundary pairs (-1/exact) for host wait, flip wait, unplug, settle, hold
  applied/max, swap after/wait/quiet/unplug/boot, notice HPD/contract/
  unplug; exact state strings everywhere; one-factor guard tables for
  swap (19 cases) and notice (10 cases) with state-unchanged assertions.
- Garbled swap/notice state fails closed and is pinned; adb listening vs
  established and tcp6 shapes; hour-long no-loop simulations for swap and
  notice; `kNoticeGoneMs == kNoticeUnplugMs` asserted (`:767`).

## Refactors, in leverage order

1. Pin the constants literally (one `EXPECT_EQ` block, or literal times in
   the boundary tests) so device-derived timings cannot drift silently.
2. Clamp in `since()` (reject or saturate absurd times) and present
   huge/negative/junk state times for all three state machines.
3. Decide and pin the unreadable-role and garbled-`step()`-state policies —
   fail closed like swap/notice, or document why the flip path differs.
4. Give the views a partner epoch/identity (or revalidate `kept:` against
   power role/DP) so a swapped partner does not inherit the plug-in.
5. Extract the consumer's view construction behind a fake sysfs and test
   timers, write failures and the guard script (including `port10`).

## Gaps

No device run; consumer read, not executed; tip and PR #164 assessed by
diff; stand-in GoogleTest, not the real one. Mutations were run without
sanitizers (the baseline run was sanitized).
