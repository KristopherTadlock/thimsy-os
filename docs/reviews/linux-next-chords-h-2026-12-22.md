# Adversarial review: `linux/src/thimsy-padd/src/core/Chords.h` (373 lines)

Date: 2026-12-22 · Review #469 · Review only, no fixes
Reviewed at queue base `373eaef6` (blob `ea5946548`, also the
review-branch head `2fe01863e` copy). Linux-next tip `37b9da6ac`
changes this header (blob `a4fd39230`): comment-only narrowing to
player 1 / Thimsy Gamepad, the menu-close `fnOverGame_` member and
its documentation, and dropping drastic-nano from two shared-rule
claims. No API signature, default, include or contract below changes
at tip, so every finding stands at tip; where tip routing makes a
path production-dead that is marked. Impl/callers/tests read in
full: `Chords.cpp`, `chords_test.cpp`, `Router.{h,cpp}` (the
production caller), `main.cpp`/`Replay.cpp` (clock and
`shaderToggled` use), `Merger.h` (`KeyEdge`), the shared
`NanoDeviceKeysRules.h` / `NanoHotkeyCombo.h` /
`NanoPadStandard.h` / `NanoBackHold.h`, `padd_protocol.h`, and the
Makefile/CMake wiring.

Deduped against PR #160: the `Chords.cpp` review (adopted held
keys, shared-Back go-home under the menu, pre-held keys and the
combo hold, dirty function hold, combo identity, alias collapse,
duplicate/batch edges, config-presence parsing,
`controllerGone(kBuiltIn)`), the `chords_test` review (batch,
mid-hold config, partial resets, collisions, defaults sampling),
and the `HotkeyRouter` review (downstream of the emitted names).
None of that is re-raised; extensions are marked. What follows is
the header's own surface: the 105-line specification it carries,
the API contract it does and does not state, and its include seam.
Evidence: the extracted header/impl compiled on this VM against
the extracted shared Nano headers (only `Merger.h` reduced to its
`KeyEdge` and `padd_protocol.h` to its key constants) under
ASan/UBSan and probed (scenarios A–J below). No device run, see
Gaps.

## Verdict

The shared-core shape the header claims is real in the impl:
Android's rules are imported, not copied, and the Linux residue is
device identity, withholding and deadlines. The header itself is
the weak seam. It is simultaneously a 105-line behavioural
specification that has already drifted from the code and from
`overlay.md`, a public API with almost no stated preconditions
(nullability, clock, copying, config validity, controller range),
and an include bundle that drags the merger, the protocol and the
kernel headers into every includer for one five-line struct.
Production callers are disciplined enough that most of this is
latent; the next caller, or the next maintainer trusting the
comment block, is who it bites.

## Medium

1. **The header's specification contradicts the code on the
   menu-shown chords, hold-timer cancellation, and the disc
   button.** Lines 92–96: with the menu shown, "a key pressed with
   the function button goes to the menu as a normal press, except
   Select (the shader)". Probed (A): function + Start summons 2
   and function + South (the Button Map Button) summons 3, both
   withheld — as `overlay.md` 5.3 and `MenuShownChords` intend
   (CU-W40-D3-2), and as the impl's own comment says. Only other
   keys (probed: R1) pass to the menu. Line 97: "A hold timer is
   cancelled whenever the menu opens or closes" — `setMenuShown`
   cancels the hold/quit/combo timers but deliberately keeps
   `emergencyAt_`, `backEmergencyAt_` and (plain Back's)
   `goHomeAt_`; the emergency surviving is load-bearing and is
   even documented at tip, just not here. And the menu-hidden
   hotkey list (lines 56–58) omits the Disc Swap Button entirely,
   though `cfg_.disc` defaults to West, `disc_next` is in
   `ChordAction`'s comment, and disc wins over the other hotkeys
   in `runHotkey`. This comment block is the document a maintainer
   reads instead of `controls.md`/`overlay.md`/`HOTKEYS.md`; three
   drifts in 105 lines, one of them (menu-shown Start/button-map)
   inverting which keys the menu receives, is how the next change
   "fixes" correct code. Fix seam: shrink the block to what this
   file alone decides and point at the docs for the rest, or pin
   the block's claims with the tests that already exist
   (`MenuShownChords` pins the code, nothing pins the comment).

2. **No stated contract for `out`, the clock, or `prop` — and the
   unstated parts are UB or throws, not no-ops.** `keys()` and
   `tick()` take `std::vector<ChordAction>* out` with no
   nullability or append/clear statement. Probed: `out == nullptr`
   is a null dereference in `publishFunction` (UBSan: member call
   on null `vector`), so a caller that wants only the keep-set
   cannot say so; and actions are appended, not assigned (probed
   G: a pre-filled vector keeps its sentinel), which Router
   relies on (`actions_` drained by `runActions`) without the
   header saying so. `chordConfigFrom`'s `prop` is called
   unconditionally: an empty `std::function` throws
   `bad_function_call` out of a settings path that otherwise
   treats every unset key as a default (probed). Time is worse:
   `nowNs` is never stated to be `CLOCK_MONOTONIC`, non-negative
   or non-decreasing, yet `holdSinceMs` is documented as
   CLOCK_MONOTONIC ms for thimsy-rescue, deadlines use `-1` as
   "none" with `due()`/`nextDeadlineNs()` treating every
   negative deadline as absent (probed F: a press at −10 s arms a
   hold that can never fire and reports no deadline), and
   `now + kQuitButtonNs`-style additions have no overflow story.
   Production is safe by convention — `main.cpp`'s `nowNs()` is
   CLOCK_MONOTONIC, Router always passes `&actions_`, Replay's
   clock starts at 0 — but the header is the contract a second
   caller (a test harness, a session-side reuse, the rescue
   reader) would code against, and it states none of it. The
   edge-ordering half of this was filed in the `Chords.cpp`
   review (#7); the pointer/clock/`prop` half is new. Fix seam:
   state it in the header (non-null appending `out`, monotonic
   non-decreasing ns from one epoch, `prop` callable), or take
   `out` by reference and return actions by value.

3. **A live `Chords` is copyable and movable, its config defaults
   disagree with the store's, and the config doubles as Router's
   settings bag.** Nothing deletes copy/move: probed C, copying a
   `Chords` mid-hold gives two state machines that both emit Quit
   (and both publish FunctionHold) at 3 s; `config()` hands out a
   reference into the object that `setConfig` then replaces under
   the holder. Router holds `chords_` by value and never copies
   it, so this is latent — but a state machine whose whole point
   is emitting each action once should not be silently
   duplicable. The defaults are a second trap in the same shape:
   a default `ChordConfig` has `overlay = true` (the header
   admits this is "Android's world") while `chordConfigFrom` on
   an empty store gives `overlay = false` (probed E), so the
   default-constructed layer Router starts with — and the test
   fixture's `Chords chords;` — summons where the store-read
   layer would send the game's own Menu, until `applySettings`
   runs. And `ChordConfig` carries fields `Chords` never reads:
   `twoFingerTap` is written by `chordConfigFrom` and read only
   through `chords_.config()` by Router (`twoFingerTapOn`,
   `twoFingerTap`), as are `bindings`, `combo` and `overlay` for
   Mouse/Browser/go-home. The hotkey layer is Router's settings
   store, so a settings change for the touchscreen re-applies
   (and re-derives combo/fnUsed/game state in) the chord layer.
   Fix seam: delete copy/move, make the defaults the store's
   defaults (or require a config), and split Router's settings
   out of `ChordConfig`.

4. **Identity fields are unvalidated, and changing them mid-hold
   strands state — including an emergency from a released Back.**
   `ChordConfig::hotkey`/`back` are bare `int`s, `backFallback`
   is not normalised outside `chordConfigFrom`, controller ids
   are bare `int`s, and `setControllerCodes` accepts any of them.
   Probed: `setControllerCodes(kBuiltIn, XInput)` remaps the
   built-in pad (307 becomes the disc button and fires
   `disc_next`, B) although the header says kBuiltIn is always
   gamepad.rst; a function button on controller 999999 summons
   with that attribution (I); `hotkey = back = BTN_SOUTH` with
   fallback, and `hotkey = 70000, back = -5`, are accepted
   silently (H). Worst is `setConfig` changing identity under a
   hold (extension of chords_test #5, which filed remapping the
   hotkey/disc/button-map buttons): probed D, Back held with the
   menu shown, `cfg_.back` changed by a settings re-apply, Back
   released — the release no longer matches `isBack`, `backDown_`
   stays set, and `tick` at 10 s emits Emergency from a pad
   nobody is holding, because `backEmergencyAt_`'s guard is only
   `shown_ && backDown_`. Production reachability is narrow
   today: `PadSpec` validates hotkey/back (including
   hotkey ≠ back) and Router re-applies the same `spec_` values
   every settings change, and at tip `setControllerCodes` /
   `controllerGone` have no production caller at all (player 1
   only; tests only) — so this is a dead-but-public API whose
   documented invariants (`kBuiltIn` is gamepad.rst, set codes
   before first keys) are enforced nowhere. Either enforce them
   (ignore/reject a family for kBuiltIn, forget a hold whose
   identity changed, bound controller ids) or delete the dead
   surface at tip so the header stops promising it.

5. **Three of the five includes are not needed by anything the
   header declares, and one drags in the whole merger.**
   `Chords.h` uses no `BTN_*`/`KEY_*` constant (only comments
   name them), yet includes `<linux/input.h>` — reintroducing
   the kernel header the shared Nano headers explicitly avoid
   ("plain C++, no kernel headers") into a core whose claim is
   purity. It includes `thimsy/padd_protocol.h` only for the
   `using thimsy::padd::kStagePidKey;` re-export, which nothing
   in padd uses through this header (Router/Replay name
   `pp::kStagePidKey` themselves); the `kSharedBackMenuMs` /
   `kSharedBackTapMs` re-exports are likewise dead, and the
   `Phys`/`backRelease`/`functionToSystem` aliases pollute
   `padd::` for every includer. And it includes `core/Merger.h`
   (333 lines) for `KeyEdge` alone, which transitively pulls
   `NanoPadTransform.h`, `Calibrate.h`, `PadSpec.h` and
   `Xform.h` — so `main.cpp`, `Replay.cpp` and both test files
   compile the merger's whole seam to name a five-line struct,
   and `KeyEdge` cannot move or be reused without the merger.
   The bare `"NanoDeviceKeysRules.h"`-style includes also make
   the header compilable only with three include roots (src,
   nano, libthimsy) that the header never states; the Makefile
   and CMake both supply them, a fourth consumer would find out
   by error. Fix seam: move `KeyEdge` (and `KeyHook`) to a leaf
   header, drop `<linux/input.h>` and `padd_protocol.h` to the
   .cpp, and delete the dead re-exports.

## Medium-low / low

6. **`ChordAction` is a bag with no invariants.** Default
   construction is `Summon` with `summon = 0` (no such view) and
   `controller = 0` (neither `kBuiltIn` nor a player Router
   assigned); `operator==` compares every field, so two Summon 1
   actions differing only in the irrelevant `hotkey`/`down`
   fields compare unequal (probed J) while the test formatter
   drops those fields entirely (filed in chords_test #3, the
   header half is new). `hotkey` is a free-form string where the
   five names are a closed set the profile router must match by
   spelling. None of this bites Router's exhaustive switch
   today; it makes the action stream harder to assert on than
   the tests already find it.

7. **Test-only accessors are public API.** `comboArmed()`,
   `functionShown()` and `functionHoldShown()` are documented
   "(tests)" and have no production caller; they expose
   publication state (`fnShown_`) that a caller could start
   depending on instead of the action stream. Minor, but it is
   the same dead-surface shape as finding 4.

8. **`kLongBackMs` is a `long` with an open TODO as the only
   guard.** The 500 ms long-press exit is AOSP's default, with
   `TODO(Phase 0, PADD-CHORDS)` to check GammaOS's overlay on a
   Cube before a Back device ships; the type also disagrees with
   the `int64_t` deadlines around it. Filed as self-referential
   in chords_test #11; noted here because the header is where
   the unverified constant lives.

## Checked / cleared

- Shared-rule delegation: tap/hold/Back/combo/button-position
  decisions really do come from Nano's headers, and
  `chordConfigFrom`'s store keys match `padd_protocol.h`; the
  `NanoTwoFingerTap` key is static-asserted against the protocol
  in the .cpp.
- Backwards time does not summon: a release 1 s before its press
  emits only the Function/FunctionHold ends (probed F), because
  `functionRelease` refuses negative holds.
- `shaderToggled`/`overlayReaches` behave as documented for the
  spellings sampled; the lax first-token acceptance was filed in
  the `Chords.cpp` review (#8) and is not re-raised.
- Router's use is disciplined: one `Chords`, always
  `&actions_`, `runActions` ticks after every state change so
  Function/FunctionHold publication is not left stale, and
  `PadSpec` validation covers the config-identity inputs in
  production.
- Tip delta: the player-1 narrowing and `fnOverGame_` are
  documented in the header at tip; no finding above depends on
  the base multi-controller routing except where marked.

## Refactors, in leverage order

1. State the API contract in the header (non-null appending
   `out`, monotonic clock, callable `prop`, controller range,
   config validity) and delete copy/move; enforce or delete the
   tip-dead `setControllerCodes`/`controllerGone` surface.
2. Shrink the 105-line spec block to this file's own decisions,
   correct the menu-shown/hold-timer/disc claims, and point at
   `controls.md`/`overlay.md` for the rest.
3. Leaf `KeyEdge` header; drop `<linux/input.h>`,
   `padd_protocol.h` and the dead re-exports from `Chords.h`.
4. Split Router's settings (`twoFingerTap`, and the
   `config()` reads) out of `ChordConfig`; align its defaults
   with the store's.

## Gaps

Probe-verified from a base extract (ASan/UBSan, scenarios A–J);
the in-tree `chords_test`/`shared_cases_test` suites were read,
not run, and the probe stubbed only `Merger.h`/`padd_protocol.h`
seams, so include-graph sizes are by line count, not a timed
build. Tip assessed by diff of this header and caller grep, not
re-probed. No device run: whether GammaOS leaves the long-press
timeout at 500 ms (finding 8) and Android parity of the
menu-shown chords are from docs/tests, not hardware. Dedupe is
by prior report text.
