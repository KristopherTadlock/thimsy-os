# Adversarial review: `linux/src/thimsy-padd/src/core/Chords.cpp`

Reviewed at queue base `373eaef6` (672 lines). Current linux-next tip
`fe5b0e7ab` changes `Chords.{cpp,h}` (+33/−27 in the .cpp): the
`fnOverGame_` fix for a function hold begun under the menu (already
filed in the chords_test review, finding 2), and the header now says
only Thimsy Gamepad (player 1) reaches the layer, players 2–16 never
do. That narrows several multi-controller findings below to base /
latent; each is marked. The rest stand at tip. Review only — no
fixes. Deduped against the chords_test, padd Router, padd main and
Merger reviews; extensions are marked. Probe-verified from a base
extract under ASan/UBSan (two probe programs, scenarios A–T below);
no device run.

## Architecture verdict

The shared-core shape is right and unusually disciplined: every rule
Android also runs is imported from Nano's headers
(`NanoDeviceKeysRules.h`, `NanoHotkeyCombo.h`, `NanoPadStandard.h`,
`NanoBackHold.h`), and what stays here is genuinely Linux's — device
identity, withholding, deadlines, publication. The weakness is state
provenance: `held_` is a set of standard codes learned only from
edges, deadlines are bare timestamps whose cancellation has no
re-arm path, and several booleans (`armed_`, `chordUsed_`,
`fnHoldClean_`) record that something happened without recording
under what conditions. Most findings are that shape: a transition
(menu, game, pad arrival, another key) leaves the layer believing a
hold is clean, armed, or over when the physical state says otherwise.

## Medium

1. **Adopted held keys are invisible — there is no seed/adopt API.**
   `held_` (`Chords.h:289`) is populated only by `press()` edges.
   Router's adopt syncs deliberately send no press for keys held on
   arrival/reassignment/merge (`Router.cpp:330-336,371-375` at base;
   merged-pad adopt remains at tip, `Router.cpp:456-471`), and Chords
   has `controllerGone`/`keysGone` to forget keys but no counterpart
   to learn held ones. Consequences, all by construction from the
   missing edges: a function button held on arrival makes no chord,
   no shader chord (`physFunctionHeld()` false) and no trigger chord
   until re-pressed; an adopted R1/Start+Select does not count for
   `otherHeld`/`comboOtherHeld`, so a function press is a *clean*
   hold (published to thimsy-rescue, hold-to-quit armed — probe Q)
   and the combo arms over a held hotkey button, where Android's
   `comboOtherButtons` would refuse. Extension of the Router
   review's adopt findings (StartSelect not seeded, #9; sync paths,
   #8) to the hotkey layer itself, where the stakes are quit/rescue
   rather than an LED.

2. **Shared Back's go-home guarantee survives the menu opening when
   Toolbox's switch is off.** `setMenuShown(true)` cancels `goHomeAt_`
   only `if (shown && armed_ && functionHeld())` (`:125`), with the
   comment that keeping the button down under the menu must not quit
   the game at 4.5 s. With `fnToSystem=false` a shared Back takes
   Back's own path (`sharedBack()` false), `armed_` is never set, and
   the guarantee stands: probe I (Back down over a game, menu opens,
   tick 4.5 s) emits `GoHome{quitSent=false}` under the menu — the
   router then quits the game the menu is over, exactly what the
   guard exists to prevent. The guard should key on the shared-Back
   hold (`backDown_ && cfg_.backFallback`), not on the function
   path having armed. Stands at tip.

3. **Keys already held when the function button goes down don't make
   it a chord, and cancelling the combo hold never re-arms it.**
   `press()` computes `others` but uses it only for `fnHoldClean_`
   and the hold-to-quit arm (`:402-421`); `chordUsed_` stays false,
   and releasing a pre-held key during the hold doesn't set it
   either. Probe D: R1 held, function tapped and released with R1
   still down → `Summon 1`. Probe K: Start+Select combo armed and
   held, function tapped → Quick Menu opens over the held combo.
   A key pressed 1 ms after the function button chords; 1 ms before
   is invisible to the tap rule ("no key between", `Chords.h:47`).
   Related deadline asymmetry: a function press (`:425`) or Back
   press (`:349`) clears `comboHoldAt_` while the combo stays armed
   and held, and nothing re-arms it when the canceller is released —
   probes K/L: combo held past 3 s after a function tap or a Back
   tap, no quit, though `comboArmed()`/`triggerChord()` stay true
   and combo hotkeys still run (L). The combo's hold-to-quit is
   silently dead until both buttons are re-pressed.

4. **A function hold that starts dirty has no deadline at all.**
   Pressed while another key is held, `holdAt_` is suppressed and,
   because `canHold` is true, `emergencyAt_` is also `-1`
   (`:418-419`). Probe A: R1 held, function down, R1 released,
   function held alone past 10 s — no quit, no emergency,
   `nextDeadlineNs()` is -1 throughout, `triggerChord()` true the
   whole time, and the eventual release does nothing. The chord
   variant (probe B) is documented ("any other key cancels it until
   the function button is let go"), but the pre-held variant is not:
   once the other key is gone the button is held on its own, which
   is the header's own condition for both the 3 s and 10 s holds,
   yet neither is armed and the emergency — the last resort — needs
   a release and re-press. If the menu/overlay is hung, that
   re-press is the only way back, and nothing tells the user.

5. **Combo identity is the last pad to press, and `forget()` loses
   it while `held_` keeps the keys.** `comboKey` derives
   `k.held[i]` from `heldOn(combo_.downDev[i], …)` (`:313-315`), so
   a second pad pressing Start silently transfers the slot: probe G
   (Start pad 1, Start pad 2, Select pad 1) never arms, while probe
   N (Select on pad 2) arms — the combo belongs to whichever pad
   pressed last, though the function button's held state and
   `comboOtherHeld` are unions over pads, and cross-pad Start+Select
   (probe M) never arms at all. At tip players 2–16 no longer reach
   Chords, so this is base-only in production; the surviving half is
   probe O, which stands at tip: game ends and restarts under a held
   Start+Select, `forget()` resets `combo_` (including `downDev`)
   but not `held_`, and re-pressing Select while Start stays held
   never re-arms — `heldOn(downDev[0], …)` reads a forgotten device.
   The combo is dead until both buttons are fully released and
   re-pressed inside the window, with no signal.

## Medium-low / low

6. **Held state collapses standard-code aliases.** `held_` stores
   standard codes, so a family's main and alt code for one position
   are one entry. Probe J (XInput pad, KEY_HOMEPAGE then BTN_MODE,
   both standard BTN_MODE): the second press is a "second function
   button" (`chordUsed_`, hold cancelled), and releasing
   KEY_HOMEPAGE publishes Function down=false and lets R1 reach the
   game while BTN_MODE is still physically held; its later release
   is then a release of nothing. A pad sending both codes is
   unusual and tip's player-1-only routing (Merger converts by
   position) makes it latent, but the root cause — held identity is
   the standard code, not (device code) — is in this file.

7. **No edge contract: duplicate presses double-fire, batches are
   reordered.** `press()` never checks the key is already held:
   probe E, duplicate R1/Select press edges emit `save_state` twice
   and toggle the shader twice. `keys()` processes all releases
   before presses regardless of report order: probe F, one batch
   {R1 press, function release} summons the Quick Menu and passes R1
   to the game, where press-order would have chorded. Both shapes
   were filed as untested in chords_test (#1, #13); the new angle is
   that `Chords.h` states no transition-edge or ordering contract
   for callers, so KeyHook's diff guarantee is load-bearing and
   undocumented here.

8. **Config presence is identity.** `chordConfigFrom` reads
   `gameWithoutStage` as any non-empty `sys.thimsy.game.pid`
   (probe R: `"0"` counts as a running game) and `overlayReaches`
   accepts any first token except exact `none` (`"garbage"`,
   `"None"`, `"nonexistent"` all reach; the header says the first
   word is `"a"` to `"d"`). Writers are session-controlled today and
   the same-uid props boundary is already filed, so this is
   robustness, not a hole — but a stale or half-cleared pid keeps
   padd withholding keys on the home indefinitely.

9. **`controllerGone(kBuiltIn)` leaves Back's emergency armed**
   (probe P: menu shown, Back held, controller gone, tick 10 s →
   Emergency from a pad that no longer exists). Router never calls
   it for the built-in pad (`keysGone` is that path, and it does
   clear Back), so latent API asymmetry; cited with the already
   filed partial-reset findings (chords_test #6), not re-raised.

## Checked / cleared

- Shared-rule delegation is real: tap/hold/Back/combo decisions all
  come from Nano's headers, and the Linux-only residue is device
  identity, withholding and deadlines, as the header claims.
- Withholding shape: function button and chord keys kept press and
  release, pre-held keys pass, menu-shown normal keys pass,
  Start/Button-Map chords under the menu (including with Toolbox's
  switch off — intended and tested, `MenuShownChords`), shader by
  physical state with the switch off.
- Base `triggerChord()` true for a function button held from the
  home into a game start (probe C) is the same mechanism as the
  menu-close bug filed in chords_test #2; tip's `fnOverGame_` closes
  both. Not re-filed.
- Mid-hold config toggles, `controllerGone`/`keysGone` partial
  resets, combo/Back across menu transitions, Quit Game Button
  release semantics, button collisions: filed in chords_test
  #5–#8/#14, cited not re-raised. Probes H (quit fires after
  function release) and T (stale `fnController_` attribution)
  confirm those filings from the subject side.
- `nextDeadlineNs()` covers all seven timers; `tick` guards each
  firing on current state (held/armed/shown), so stale deadlines
  mostly no-op rather than misfire — the exceptions are findings
  2 and 9, where the guard itself is the gap.

## Refactors, in leverage order

1. A seed/adopt entry point (`keysAdopted(controller, codes)`)
   mirroring `keysGone`, called from Router's adopt syncs, so
   `held_` reflects physical state on arrival (finding 1).
2. Record press provenance once (where/under what the function and
   Back presses began: game/menu, switch state, other keys held)
   and derive tap/hold/emergency/trigger from it, instead of
   re-deriving from current booleans at each transition (findings
   2–4; tip's `fnOverGame_` is one bit of this).
3. Deadlines as small objects with a cancel reason and a re-arm
   rule, so a cancelled combo/function hold re-arms when its
   canceller clears and the physical condition holds again
   (findings 3–4).
4. Held identity as (controller, device code) → standard code, a
   multiset per position (finding 6), and combo slot identity as a
   set of controllers per slot (finding 5).

## Gaps

Probe-verified from a base extract (ASan/UBSan, scenarios A–T);
the in-tree chords_test suite was read, not run. Android parity
claims (whether PhoneWindowManager treats pre-held keys as a chord,
finding 3) are from the header's own wording, not a device or
nano-144 run. Tip delta assessed by diff; Router at tip was checked
only for the adopt and player-routing points. Dedupe is by prior
report text.
