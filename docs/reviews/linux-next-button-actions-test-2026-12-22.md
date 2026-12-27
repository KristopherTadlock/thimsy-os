# Adversarial review: `linux/src/thimsy-padd/tests/button_actions_test.cpp` (425 lines)

Reviewed at queue base `373eaef6`. At current linux-next tip
`6ec58779c` the file differs only in three comments ("a mirror" →
"another controller" and two like it); `ButtonActions.h` likewise
only rewords the every-pad claim to player 1. Every finding below
stands at tip, including finding 1, whose code is unchanged there.
Review only, no fixes.

Scope read: the subject (17 tests), `core/ButtonActions.{h,cpp}`,
`nano/NanoPadActions.h` (the shared rule/press model),
`nano/test/unit/NanoPadActions_test.cpp`, `core/HotkeyRouter`
(`tapKey`/`routerKeys`), `libthimsy/include/thimsy/padd_protocol.h`
(`isDefinitionId`/`padOpenValue`/`parsePadOpen`), the Router call
sites (`Router.cpp:86,320,346,391,517-525,584,663,1013-1032`), the
`button-actions` and `button-actions-launch` traces/goldens, and the
build wiring (Makefile and CMake both glob `tests/*_test.cpp`;
CMake's `THIMSY_BUILD_TESTS` defaults OFF, so `make check` is the
gate that runs this file).

Dedupe: the chords/hotkey-router/mouse-mode reviews cover the
layers around this one; the padd Router review covers
`runButtonActions` integration. `NanoPadActions_test.cpp` already
covers what this file does not repeat: `loadRules` hold parsing and
empty slots, `parseAction` leniency (`dpadswap` with no `=`, a prop
value containing `=`), a release past the hold firing the long
action, a duplicate press, and a press keeping its rule across
`Presses::setRules`. The traces cover hold-from-store (300 ms) and
the launch/shell routing end to end. None of that covers the
`ButtonActions`-level lifecycle in findings 2–4.

Verification: extracted the padd tree, libthimsy and the Nano rule
headers at base via `git archive` on this VM. Compiled the test
with `ButtonActions.cpp`, `HotkeyRouter.cpp` and libthimsy's
`atomic_file/config/json/watch/uevent`, g++ 13.3,
`-std=c++17 -Wall -Wextra -Werror -O0`, ASan+UBSan
(`-fno-sanitize-recover=undefined`): **17 tests, 0 failed**. A
probe program exercised the parser/plan boundaries in findings 1,
6 and 8. Six mutations of the subject code were built and run
against the unmodified test; all six survived (cited per finding).
Not run: the full `make check` (traces/goldens, device `--check`),
the CMake test build, and anything on a device.

## Verdict

The happy paths are well pinned: short/long timing at the exact
millisecond, the editor's default hold, exempt and intercept
behaviour, gammapad-vs-xpad code spaces, ABXY Swap and Button Remap
seen-code lookup (including a press keeping its code when the
settings change under it), the editor's key list against
`tapKeys()`, each `plan()` step kind, and per-definition rule
replacement. The weakness is the lifecycle around those paths:
nothing here holds a press across a rules reload, a controller
leaving and its id being reused, a partial keys-gone, or two
controllers' deadlines at once — and the one parser this file
tests for malformed input has an overflow its bad-input list
misses by one digit.

## Medium

1. **`parsePadOpen` overflows on a 19-digit timestamp, and the
   bad-input list stops one digit short.** `LaunchAppsValue`
   (`:375-389`) rejects `"12345678901234567890 x"` (20 digits), but
   `parsePadOpen` (`padd_protocol.h:368-380`) only refuses
   `sp > 19`, so a 19-digit field reaches `n = n * 10 + …` in a
   signed `long long`. Probe under UBSan:
   `parsePadOpen("9999999999999999999 x", …)` →
   `runtime error: signed integer overflow:
   999999999999999999 * 10 cannot be represented in type
   'long long int'`, aborting the probe. The freshness check that
   would reject the value (`nano/platform/linux/PadOpenKey.h`'s
   `accept`) runs only after the parse, so it cannot save it.
   Reachability is narrow — padd itself writes
   `sys.thimsy.padd.open` with a monotonic-ms value, and a Set
   Property action cannot write that key (gammaos only, tested at
   `:391-400`) — so a malformed value needs another store writer
   or a hand edit. But rejecting malformed values is this
   parser's whole job, its sibling `parseFnHold` caps at 18
   digits for exactly this reason, and the test's list gives
   false confidence at the boundary. Fix direction: cap at 18
   digits (or check overflow in the loop) and add the 19-digit
   case to the bad list.

## Low

2. **No press is held across a rules reload at this level.**
   `Router.cpp:517` calls `buttons_.readRules(...)` on every
   settings refresh, and `ButtonActions.h:90-91` promises
   "every controller's presses keep what they started with".
   `NanoPadActions_test` proves that for `Presses` alone, but
   nothing here presses, reloads, and then releases or ticks.
   Mutation M1 (`presses_.clear()` at the top of
   `ButtonActions::setRules`) survived all 17 tests: with it, a
   settings change mid-hold silently drops the long press and
   the release is swallowed by `taken_` instead of firing the
   short action. One test — press with a long action,
   `readRules`/`setRules`, release before the hold and tick past
   it — closes it.

3. **`controllerGone` and partial `keysGone` are only checked for
   "nothing fires".** `EachControllerHasItsOwnPresses` (`:148-161`)
   ticks after `controllerGone` and stops there; it never reuses
   the id, so the `taken_`/`codes_` erasure in
   `ButtonActions.h:130-134` is untested. Mutation M2 (erase only
   `presses_`) survived: a reused controller id would keep the
   old code family until `setControllerCodes` runs again
   (`Router.cpp:320` does call it before first keys, which
   limits that half) and a release with no press would be
   swallowed as the dead controller's instead of reaching the
   hotkey layer in `rest`. Likewise `keysGone` (`:163-171`, and
   `:288-295`) is only ever given the sole holder of a code;
   mutation M3 (forget unconditionally, dropping the
   `stillTaken` guard at `ButtonActions.cpp:128-139`) survived.
   The two-buttons-one-seen-code case is already set up by
   `ARemappedButtonHasTheRuleOfTheCodeItIsSentAs`; `keysGone` on
   one of them (the merged pad leaving, `Router.cpp:391`) should
   leave the other's press to fire on release.

4. **`nextDeadlineNs` is never asked with two controllers
   holding.** Every deadline assertion is single-controller
   (`:84,88,106,288`). `EachControllerHasItsOwnPresses` has two
   presses due at 100 ms and 150 ms but never reads the
   deadline. Mutation M4 (return the last controller's deadline
   instead of the minimum, `ButtonActions.cpp:147-156`)
   survived. `Router.cpp:584` takes the minimum across layers
   and arms the host timer from it, so a wrong (later) value
   here delays a long press until some other event wakes the
   loop — exactly the failure the deadline exists to prevent.

5. **`tapKeys()` is checked as a superset, not as the allowlist
   it is.** `AKeyActionMayTapEveryKeyTheEditorOffers`
   (`:298-317`) proves every editor key and every router key is
   in `tapKeys()`, and that `BTN_SOUTH`/`BTN_MODE` are not. It
   does not bound the set above: mutation M5 (add `BTN_TL`/310 to
   `tapKeys()`) survived. `tapKeys()` is the only gate
   `HotkeyRouter::tapKey` applies to a button action's key tap
   on Thimsy Keys (`Router.cpp:1026`), so an extra gamepad
   button, trigger or modifier creeping in would pass this
   suite. Asserting `tapKeys()` equals
   `routerKeys() ∪ actionKeys()` (120 codes at base: 99 action
   keys plus the router's) pins both directions.

6. **The shell action's NUL guard is untested, and `plan()`
   leniency is unpinned.** `ButtonActions.cpp:240-246` refuses a
   shell command containing `'\0'`; no spec in
   `TheStepsEachActionTakes` contains one, and mutation M6
   (guard removed) survived — a command truncated at the NUL by
   a C-string consumer downstream would then run as its prefix.
   The same test never pins the lenient parses the probe
   confirms: `prop=persist.gammaos.x` (no `=`) plans a `Set` of
   the empty value, `key=115junk`/`key= 115`/`key=+115` all tap
   Volume Up (the model's documented `atoi` reading), and
   `dpadswap=xyz` swaps. Some of that leniency is the shared
   model's stated behaviour, but the empty-value `Set` is this
   layer's choice and is currently invisible to the suite.
   `propAllowed`'s boundary is likewise only sampled: the probe
   confirms `persist.gammaosx.y` and `persistx.gammaos.y` are
   refused and `persist.gammaos..x` is allowed, none of which
   `WhichPropertiesSetPropertyMayWrite` asserts.

7. **Unchecked indexing after `EXPECT_` size checks.** Several
   assertions index `[0]` where the size was only `EXPECT_`ed or
   never checked: `plan("key=")[0]`, `plan("key=99999")[0]`,
   `plan("dpadswap=")[0]` (twice), the two refused-prop plans,
   `plan(spec)[0]` in both loops, and `plan("sh=")[0]`
   (`:335-371`); `r.fired[0]` after `EXPECT_EQ(r.fired.size(),
   1u)` at `:210` and `:264`. A regression that returns an empty
   vector — the most likely shape of a `plan()` break — is
   undefined behaviour in the test itself rather than a clean
   failure, and can crash the binary before the remaining tests
   report. `ASSERT_EQ` on size first (as most of the file
   already does) fixes it.

8. **Millisecond truncation makes a long press fire up to 1 ms
   early, untested at sub-ms offsets.** `keys()` truncates
   `nowNs` to ms (`ButtonActions.cpp:21,99`) and
   `nextDeadlineNs()` reports the truncated deadline back in ns.
   Probe: a press at 999,999 ns with a 300 ms hold reports a
   deadline of exactly 300,000,000 ns and `tick` there fires the
   long action after 299.000001 ms held. Every test here uses
   whole milliseconds, so the boundary the Router actually
   feeds (monotonic ns) is never exercised. The effect is at
   most a millisecond on a 300–500 ms hold, so this is a
   pin-the-behaviour note, not a user-visible bug — but the
   exact-ms assertions (`:84,90-99`) read as if the deadline
   were exact.

## Gaps in this review

The full `make check` (all padd tests, trace goldens, device
`--check`), the CMake `THIMSY_BUILD_TESTS` build, the Nano-side
test binary, and any on-device behaviour were not run; the
compile above is this one test plus its direct dependencies on
this VM. Android/gammapad parity for the seen-code reading
(`ButtonActions.h:25-28`) is, as that header says, not in the
tree and was not checked.
