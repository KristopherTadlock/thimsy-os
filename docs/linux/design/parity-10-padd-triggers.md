# padd: block analog triggers during hotkey chords, and L2/R2 keys for unmerged axis-only pads
> Design and implementation (bb399dfe and later). Part of the Linux parity plan of 2026-12-20 (plan item 10 of 21).

> Changed 2026-12-30 (CU-COMBO-DEFAULT, CU-HOTKEY-HOLD in DECISIONS.md): the hotkey combo is off until the user chooses one. A chosen one arms with another button held and has no 200 ms window, and it holds the triggers back until both of its buttons are let go. The text below is as it was written.

## Problem

What a player sees on Android (nano-144, builds 52-54): with an analog trigger, function + R2 runs fast forward and function + L2 rewind, and the game reads the trigger as 0 while the chord has it. A trigger the player was already holding when the chord started stays the game's until it is let go (owner decision 2026-12-16, recorded in wt-android `HOTKEYS.md:99`, chord detector item 7). Android does this in gammapad's `TriggerGate.h` (wt-android `patches/thimsy/0001-thimsy.patch` from :298132), with one threshold for every trigger, press at half travel and release below three eighths (`TriggerThreshold.h`, :298517, `kTriggerPress` 16384 and `kTriggerRelease` 12288 of 32767). For a pad whose triggers are axes only, gammapad sends "policy keys" (KEY_MACRO1/2 on a "Thimsy Trigger Keys" device) so the L2/R2 hotkeys still fire.

What a player sees on Linux (linux-next 6355ac24):

1. **A second player's Xbox pad cannot run the L2/R2 hotkeys.** An external pad that is not merged into Thimsy Gamepad is passed through on its own uinput mirror (`linux/src/thimsy-padd/src/core/Mirror.h`). The hotkey layer only hears key edges (`Mirror::noteEdges`, `Mirror.cpp:93-119`, which builds edges from `held_`, the pad's EV_KEY state). xpad reports its triggers as `ABS_Z`/`ABS_RZ` only, with no `BTN_TL2`/`BTN_TR2`, and `Mirror::apply` only stores axis values (`Mirror.cpp:66-68`). So function + R2 on player 2's Xbox pad does nothing, and the trigger reaches the game.
2. **A pad's analog trigger reaches the game during a chord.** For any mirror with trigger axes (xpad, and hid-playstation, which has both `BTN_TL2` and `ABS_Z`), `Mirror::desired()` (`Mirror.cpp:71-90`) copies every axis value to the output whatever the chord state. On a DualSense the hotkey still fires (the key edge exists and is withheld) but the game also sees R2 pulled.
3. **The merged pad.** `Merger::desired()` (`Merger.cpp:272` onward) also emits axis outputs regardless of chords, which is what the parity review flagged. **Correction to the review:** on the shipped devices this cannot happen. Thimsy Gamepad only has `ABS_Z`/`ABS_RZ` when `device.json` gives the pad trigger axes (`computeLayout`, `Merger.cpp:49-93`: merge room adds the buttons, `ABS_RX`/`ABS_RY` and the hat, not trigger axes), and both ARC files have no `axes` and `"sticks": []`. A merged pad's analog triggers then become `BTN_TL2`/`BTN_TR2` keys at 128 and 96 of 255 (`mergedRoutes`, `Merger.cpp:131-147`; `Merger.h:121-124`), which the hotkey layer already withholds. So for player 1 on the ARC the chord block already holds; the gap is real on the mirrors and latent on the merged pad for a future device with trigger axes. (The same correction applies to DECISIONS.md CU-SYNC54-15, which says padd "presents analog trigger axes ABS_Z/ABS_RZ": not on the ARC; and to `nano/platform/linux/ButtonMapPaths.cpp:84`, whose fallback layout lists `ABS_Z`/`ABS_RZ`.)

#113 slice 9 (CU-SYNC54-15) is an audit with no code; this PR does not repeat it.

## Goal

Every padd device behaves as gammapad's `TriggerGate` does: the L2/R2 hotkeys fire from any pad's analog trigger, and a trigger pulled during a hotkey chord reads 0 for the game, with the owner's 2026-12-16 rule for a trigger held from before.

## Scope

- A pure padd core class, `core/TriggerGate`, with gammapad's rules on padd's 0..255 trigger scale.
- `Mirror`: trigger key edges for the hotkey layer when the pad has no trigger key, and the chord block on its trigger axes.
- `Merger`: the chord block on `ABS_Z`/`ABS_RZ` outputs when the layout has them.
- `Chords`: one new query, whether a trigger chord is on now.
- `Router`: tells every Merger and Mirror when that state changes.
- Host tests and a replay trace.

## Not in scope

- Thimsy Gamepad's identity (Xbox 045e:0b13 vs Thimsy 5448:0001): decided by the owner, OA-76 Q12: Linux keeps 5448:0001 (PARITY.md section 3).
- Making Thimsy Gamepad's triggers analog axes on devices without them (controls.md "Merge room", OA-77 follow-up 4).
- The Calibrate Analog Sticks regression from SYNC54 (#110's right stick on `ABS_Z`/`ABS_RZ`): fixed in shared code by one added commit in the #110-#113 stack (owner, 2026-12-20), not here.
- Android. gammapad is unchanged.
- Mouse Mode's use of R2/L2 (`core/MouseMode`): player 1 only, after the output stage; unchanged.

## Proposed fix

### 1. `core/TriggerGate.{h,cpp}` (new, pure, MIT)

*Since the group review of 2026-12-22 the rules below are one shared header, `nano/NanoTriggerGate.h` (Apache-2.0 OR MIT, written from the same documented rules), and this class is padd's thin adapter over it (CU-GROUP-PARITY-A-6).*

Written from HOTKEYS.md item 7 and TriggerGate.h's documented rules, not copied (padd is MIT, as DECISIONS.md records for SESSION-POWER's battery rule). One instance per padd device, two triggers each (0 left, 1 right).

```
struct TriggerSide { bool present; bool hasKey; uint16_t keyCode; };   // keyCode BTN_TL2 / BTN_TR2
class TriggerGate {
  void configure(TriggerSide left, TriggerSide right);   // clears state
  // A trigger's value on 0..255 (scaleTrigger); returns the value games see on the same scale,
  // *drop when nothing changes; appends a synthetic KeyEdge when !hasKey and a threshold is crossed.
  int onAxis(int t, int v255, std::vector<KeyEdge>* edges, bool* drop);
  // The chord state from Chords; appends the outputs that change (a 0, or the raw value back).
  void setChord(bool on, std::vector<std::pair<int,int>>* outputs);
  void releaseKeys(std::vector<KeyEdge>* edges);   // the pad went away
};
```

Rules (each one a test, named after gammapad's own test cases):

- Held state with hysteresis: pressed at `v >= kTriggerPress` (128), released at `v < kTriggerRelease` (96), the constants already in `Merger.h:123-124`. They equal gammapad's 50% and 37.5% (TriggerThreshold.h's own comment says "Linux thimsy-padd uses 128 and 96 of 255").
- Synthetic keys only for a side with no real key: one press per pull at 128, one release below 96 (gammapad case 1; case 2 for a side that has its key).
- At a chord's start: a trigger held then is let through (pass-through) until it falls below 96, from then on the chord has it (cases 5, 5b). Any other trigger, including one resting short of 128, reads 0 for the chord (case 5c, 5d). A trigger still held back from an earlier chord is not the game's at the next one (5e).
- During a chord a pull reads 0 (case 4). At the chord's end a trigger still at or above 96 stays blocked until it falls below 96, then passes (cases 4, 4b).
- No `reset` (gammapad's cases 11, 11b): on Linux the Router turns the chord off through `setChord` whenever `Chords::triggerChord()` goes false, so the chord's end rule covers lost input, and a lost pad's synthetic keys go through `releaseKeys` (`Mirror::drop`). *(Implementation note: the first implementation had a `reset` that nothing in padd called; it was removed in review.)*
- A trigger axis also reads at rest while the hotkey layer keeps its side's L2/R2 key, real or synthetic, until that key is let go: a chord press in the same report as the function button (the Router tells the gate after the batch), and a Custom Button Action's rule on L2/R2. When the chord comes on, a trigger whose key the hotkey layer keeps is claimed for it (`TriggerGate::claim`): it was not the game's at the chord's start, so it is the chord's, not let through as held from before. *(Added in review.)*

The output value on a mirror is in the pad's own range: the gate decides pass or 0 on the 0..255 scale, and the mirror writes the raw value or the axis's rest value (`restValue`, `Mirror.cpp:16-23`, the trigger minimum).

### 2. `Chords::triggerChord()` (`core/Chords.h`, `Chords.cpp`)

True when padd acts over a game with the menu hidden and input not dropped (`game_ && !shown_`), Universal Hotkeys on, and either:

- a function button is held and is the system's (`functionHeld()`, which already applies `fnToSystem`, Toolbox's switch), pressed over the game: a hold that began while the menu was up is the menu's until it is let go, as on Android, where such a press never starts a chord (CU-GROUP-PARITY-A-7), or
- the hotkey combo is armed (`combo_.armed`, `hkcombo::step`, which already requires no other pad button held and the 200 ms window for stick clicks) and Controller Bindings is on.

This is Android's gate exactly: `GamepadManager::triggerChordAllowed` (wt-android patch :296448-296467) sets `overApp` only with `show_overlay` and `drop_input` not 1, `fnAllowed = hotkeys && functionToSystem(...)` and `comboAllowed = hotkeys && bindings != "0"`, so Controller Bindings gates the combo's block and not the function button's.

These are gammapad's `fnAllowed` / `comboAllowed` gates (TriggerGate.h's `onKey` comment: Nano over a running app, hotkeys on, Toolbox). Because the synthetic trigger keys reach `Chords` as key edges, "a trigger pulled past the press point keeps the combo from arming" (gammapad case 9) comes from `hkcombo::step`'s existing rule for any held button, with no new code.

### 3. `Mirror` (`core/Mirror.{h,cpp}`)

- At construction, for each side find the pad's trigger axis with `isTriggerOf` (`Mirror.cpp:12-15`): left is `ABS_Z` (with `ABS_RX` present) or `ABS_BRAKE`, right `ABS_RZ` or `ABS_GAS`; and whether the pad has `BTN_TL2`/`BTN_TR2`. Configure the gate.
- `apply`, on `EV_ABS` for a trigger axis: run `onAxis` with the scaled value; keep both the raw value (`abs_`) and the gate's decision.
- `noteEdges`: add the gate's synthetic edges to the batch the hook hears, as `BTN_TL2`/`BTN_TR2`. They are hook-only: the mirror declares exactly the pad's inputs (Mirror.h header comment) and has no slot for them, so nothing new reaches games and each game's mapping for the pad still fits. Chords reads `BTN_TL2`/`BTN_TR2` by position through the controller's code family, so `Phys::L2`/`R2` (the hotkey settings' `fastForward` and `rewind`, `Chords.h` ChordConfig) match.
- `desired()`: a trigger axis the gate holds back shows its rest value.
- `setTriggerChord(bool, out)`: calls `setChord` and emits the changes in one batch with a `SYN_REPORT`, as `setSwap` does.
- `drop` and `sync`: release synthetic keys (`releaseKeys`), so `Chords::keysGone` sees the release and a lost pad never leaves L2/R2 held (gammapad's `releasePolicyKeys`, review53). An adopted trigger (held when the mirror takes the pad) counts as held from before, as adopted keys already do.
- Intercept on: unchanged (every axis centres; the gate's state is kept).

### 4. `Merger` (`core/Merger.{h,cpp}`)

- Configure a gate over the output slots `ABS_Z`/`ABS_RZ` (`isTriggerOut`, `Merger.cpp:20`) when the layout has them, the right-hand side of `desired()`. With no trigger axes (both ARCs) the gate has no sides and costs one branch.
- The merged pad's trigger keys (`triggerKeys_`) are unchanged: they already are keys the hook withholds.
- `setTriggerChord(bool, out)` as in the Mirror.

### 5. `Router` (`core/Router.cpp`)

After each `Chords` call (in `hookFor`, `Router.cpp:58-74`, and on its timers) compare `chords_.triggerChord()` with the last value; on a change call `setTriggerChord` on the Merger and on every player's core (`p.core`, `Router.cpp:301`). On a game's start or end and on `setIntercept` the chord is off (Chords already forgets chords then).

### What stays shared with Android

The rules are shared as code since the group review of 2026-12-22: `nano/NanoTriggerGate.h` (the press and release points and the gate), tested by `nano/test/fixtures/triggergate/cases.json` in Nano's unit tests and in padd's. gammapad lives in `frameworks/native` and still has its own `TriggerGate.h`; it takes the header at the AOSP job (TODO.md). `nano/test/fixtures/devkeys/cases.json` is unchanged.

## Dependencies

- None of the other plan items. It touches no file plan item 6 or 13 touches.
- Open PRs: #110-#113 (SYNC54) do not change `Mirror.cpp` or `Merger.cpp` (checked against wt-sync54); this PR can go before or after them. #113 slice 9 is the audit this PR acts on; the PR description should say so.

## Risks

- **A game that uses a trigger during a hotkey chord on purpose** loses it, as on Android. That is the owner's 2026-12-16 rule.
- **Ordering inside one batch.** A function press and a trigger move in the same `SYN_REPORT` from one pad: `apply` runs before the hook, so the trigger counts as pulled before the chord (passes). gammapad sees the same order from one device. Across two pads the order is the epoll order; both are within a frame.
- **Synthetic `BTN_TL2` code clash.** A pad with `BTN_TL2` for something else and an `ABS_Z` trigger (none known) would get no synthetic key on that side because `hasKey` is true. Acceptable.
- **Scale.** `scaleTrigger` must use each axis's own range (xpad 0..255, xpad One 0..1023, hid-playstation 0..255). Tests cover a 0..1023 pad.

## Testing

### Host

All in `make -C linux/src/thimsy-padd check` (`tests/run.sh cxx` runs it).

- New `tests/trigger_gate_test.cpp`: one test per rule above, named after gammapad's (OnePressAndOneReleasePerPull, NoPolicyKeyForASideThatHasItsKey, APullDuringTheChordIsHeldBackUntilLetGo, LetGoDuringTheChordPassesAfterIt, ATriggerHeldBeforeTheChordStaysTheGames, AHeldTriggerLetGoDuringTheChordIsTheChordsThen, APartPulledTriggerIsNotHeldThroughTheChord, HeldIsByTheThresholdWithoutPolicyKeysToo, ATriggerHeldBackFromAChordStaysHeldBackAtTheNext, ResetReleasesHeldKeysAndClearsBlocks, AHeldTriggerAfterAResetStaysTheGamesThroughAChord), plus `TheThresholdsAreHalfAndThreeEighths` (128 == 256/2, 96 == 256*3/8).
- `tests/mirror_test.cpp`: an xpad caps fixture (keys without `BTN_TL2`/`BTN_TR2`, `ABS_Z`/`ABS_RZ` 0..255 with `ABS_RX`): a pull past 128 gives the hook one `BTN_TR2` press and the mirror never emits `EV_KEY BTN_TR2`; with `setTriggerChord(true)` the output `ABS_RZ` goes to 0; a DualSense fixture (both key and axis) gets no synthetic edge but the axis is still blocked; `drop` releases the synthetic key.
- `tests/merger_test.cpp`: a spec with trigger axes (the existing four-source fixture at :22) gets the block on `ABS_Z`; the ARC-like spec (no axes) has no gate side and unchanged output.
- `tests/chords_test.cpp`: `triggerChord()` true for function held over a game, false with the menu shown, false with Universal Hotkeys off, false with the function button given to games (Toolbox), true while the combo is armed, false when a trigger is pulled before the combo, false for the combo with Controller Bindings off while the function button still gives true.
- New trace `tests/traces/xbox-triggers.trace` and `.golden` (Merge Controllers off in the header, as `xbox-faces.trace` does): an xpad pad as player 2; function + R2 runs the fast_forward hotkey through the router and the mirror's `ABS_RZ` reads 0 during the chord; a trigger held before the function press stays at its value; release order variants.
- `tests/replay_test.cpp` runs the new trace (goldens by `make golden`, reviewed by hand).

### Device (RG ARC-D / ARC-S)

1. Merge Controllers off. Connect an Xbox 360 or Xbox One pad (xpad) as player 2. In RetroArch with a racing game, hold the pad's guide button and pull R2: fast forward toggles; the car does not accelerate.
2. Same with L2: rewind (with rewind on) and no brake.
3. Hold R2 halfway (past 50%), then press guide: the car keeps accelerating, no hotkey runs; let R2 go below about 37% and pull again with guide held: fast forward, no acceleration.
4. Rest R2 at about 30%, press guide: the car stops accelerating during the chord, resumes on guide release.
5. A DualSense as player 2: steps 1 and 3 behave the same.
6. Pull the pad's USB cable while R2 is held, reconnect: Start + Select combo and function chords still work.
7. Merge Controllers on with one Xbox pad: steps 1 and 3 on player 1 behave as before this change (regression check).

## Acceptance criteria

- [ ] `core/TriggerGate.{h,cpp}` is pure (no I/O, no clock), uses `Merger.h`'s 128 and 96, and every rule has a test.
- [ ] `Mirror` sends synthetic `BTN_TL2`/`BTN_TR2` edges to the hook only for a side the pad lacks, and never declares or emits them.
- [ ] `Mirror` and `Merger` hold back trigger axes per the gate while `Chords::triggerChord()` is true.
- [ ] `Router` propagates the chord state on change only (no per-event cost when no chord changes).
- [ ] `xbox-triggers` trace and golden added; all existing goldens unchanged.
- [ ] DECISIONS.md gets a CU entry naming HOTKEYS.md item 7 and the owner decision of 2026-12-16; CU-SYNC54-15's "presents ABS_Z/ABS_RZ" corrected; `docs/linux/controls.md` describes the gate.
- [ ] `make -C linux/src/thimsy-padd check` passes; device checks 1-7 recorded in TEST-PLAN.md (controls).

## Success criteria

On the ARC, function + L2/R2 hotkeys work from every connected pad, merged or not, and no game sees a trigger that a hotkey chord took, with the same feel as Android for triggers held before the chord.

## Open questions

None open.

Settled (owner, 2026-12-20: same as Android):
- The block applies only over a game with the Quick Menu hidden. Android's `triggerChordAllowed` (wt-android patch :296448-296460) needs `show_overlay` and `drop_input` not 1; while the menu is up, padd's intercept already centres every axis for the game.
- The hotkey combo (Start + Select) blocks triggers too, while Controller Bindings is on: `comboAllowed = hotkeys && bindings != "0"` (patch :296466), and the gate's combo chord (TriggerGate.h `chordActive()`: `fnChord_ || comboChord_`, patch :298312).
