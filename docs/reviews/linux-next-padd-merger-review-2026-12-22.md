# Adversarial review: `linux/src/thimsy-padd/src/core/Merger.cpp`

Queue base `373eaef6` (731 lines). At current linux-next tip
`b7f38abd` the file is 834 lines (+243/−… with `Merger.h` +142/−…):
the merged pad becomes multi-member player slots with idle-axis
arbitration, joystick-code and trigger-axis routes are added. Every
finding below was re-checked against the tip text: `gateAdopt_`, the
RX-keyed trigger selection, pass-through `targetFor` routing,
`attachSource`, the unbounded `pending_` push and the hat state all
survive in the same shape, so the findings stand at tip. PR #164
(`af0ddc04`, DraStic removal) does not touch the file. Review only;
no fixes.

Evidence: full read of `Merger.cpp`/`.h`, `TriggerGate`, `PadSpec`
(parse validation and `targetFor`), `Calibrate.h`, the Router
callers, and `Mirror.cpp` for the shared output contract. Two probe
programs were built from the base closure with ASan+UBSan
(out-of-tree, leak detection off — LeakSanitizer cannot run here)
and verified findings 1–4 and 6 and the face-tag behaviour.
Deduped against the merger_test review (releaseHeld uncalled, quiet
detach leaking the gate's synthetic release, attach-over-attach
unpinned, gate right side unexercised, sync overlaying axes, pending
report crossing intercept, swap/threshold boundaries, route-shape
laxity for one-hat-axis and one-of-Z/RZ, late ranges not flushing,
subset layout assertions — cited, not re-raised), the padd-router
review (built-in drop without `gone`, sync bypassing dock wake and
adoption, attachMerged failure state, late `attachSource` freezing
`stickClicks()`), the chords_test review (multi-edge batches), and
the router_lease/replay/io/shared_cases reviews. Subject findings
below are new only where those reports did not already document the
behaviour.

Verdict: the core diff-emitter is sound — held/suppressed/adopted
union, withheld releases, swap and intercept batches, trigger-key
gone path and hat arbitration all behave as the header promises.
The real issues are at the seams where two sources or two devices
share one state slot: the trigger gate adopts the *union* output
rather than the attaching pad's trigger, pass-through routing
ignores the Back-button contract the parser sets up, trigger-route
selection is keyed on one axis's presence, and late-arriving
capabilities can never widen a layout frozen at construction.

## Medium-high

1. **Gate adoption adopts the union output, so attaching a merged
   pad spuriously releases the built-in trigger's synthetic key.**
   `syncSource(adopt)` sets `gateAdopt_` whenever the merged pad has
   a trigger-axis route with any raw value — including at rest
   (`Merger.cpp:557-566`) — and `gateUpdate` then calls
   `gate_->adopt(t, raw)` on the *desired* output (`:420-432`),
   which is the arbitration union: the built-in trigger's value
   whenever the merged trigger is at rest (`:326-336`).
   `TriggerGate::adopt` unconditionally clears `syntheticDown` and
   suppresses the synthetic key until let go. Probe-verified:
   built-in `ABS_Z` fully pulled (synthetic `BTN_TL2` down to the
   hook), merged pad attaches and syncs with its trigger at rest —
   the hook receives a `{BTN_TL2, false}` release edge nobody
   caused, and nudging the still-pulled built-in trigger produces
   no re-press; the synthetic key stays suppressed until the
   built-in trigger is fully released and pulled again. A
   function+L2 chord held across a merge/reassignment therefore
   completes as a tap on attach, and L2 hotkeys are dead for the
   rest of that pull. The comment at `:559-560` says adoption is
   for "where the merged pad is the one driving that output", but
   nothing checks that it is: a rest raw value arms it, and the
   adopted value is whichever source won arbitration. Distinct
   from the merger_test quiet-detach leak (that is `gone` computed
   before `flush`); this is the attach side, and tip's member
   model keeps the same `gateAdopt_` shape.

## Medium

2. **Pass-through Back never reaches the pad or the hook.**
   `parsePadSpec` converts mapped Back targets to `PadKey` so "the
   hotkey layer hears it" (`PadSpec.cpp`, hotkey.back handling),
   and explicitly exempts pass-through from the unmapped warning —
   but the Merger never consults `spec_.back`: `computeLayout`
   classifies pass-through caps by `targetFor` alone (`:63-78`),
   which puts `KEY_BACK` in `keysKeys`, and `routesOf` does the
   same per event (`:229-239`). Probe-verified with a
   kernel-joypad spec, `back = KEY_BACK`, caps containing it: the
   layout declares it on Thimsy Keys, a press emits on the Keys
   device, and the key hook hears no edge. So on a pass-through
   device whose Back is `KEY_BACK` (the shape `hotkey.back` exists
   for), Back is neither withheld nor seen by chords/buttons —
   it goes straight to the game as a keyboard key, and
   back-as-function fallback cannot work. No shipped device.json
   combines kernel-joypad with `hotkey.back` today (the one
   generated fixture has no hotkey section), so this is latent in
   configuration, not live on a named device; tip is unchanged.

3. **Trigger-route selection is keyed on `ABS_RX` alone, and
   BRAKE/GAS triggers are lost whenever it is present.**
   `mergedRoutes` decides the whole right-stick/trigger dialect
   from `caps.abs.count(ABS_RX)` (`:126-141`): with RX present,
   triggers are read from `ABS_Z`/`ABS_RZ` only. Probe-verified:
   a pad with `ABS_X/Y/RX` (no RY) and triggers on
   `ABS_BRAKE`/`ABS_GAS` gets axes X, Y, RX and **no trigger
   routes at all**; adding RY changes nothing — BRAKE/GAS are
   still ignored. The merger_test review documented the sibling
   laxities (one hat axis, one of Z/RZ engaging the Bluetooth
   fallback); this is the converse: a pad that reports a right
   stick *and* pedal-style triggers — or an RX with no RY, where
   the right stick is half-declared and the triggers vanish —
   silently loses L2/R2 in merge. Selection should be per-side
   and fall back to BRAKE/GAS when Z/RZ are absent, not a single
   dialect bit.

4. **Late capabilities can never widen the layout.**
   `attachSource` only re-resolves axis ranges (`:580-587`); the
   layout and `routesOf`'s slot-presence check are frozen at
   construction. Probe-verified: pass-through merger built with
   unknown caps (standard-set layout), then `attachSource` with
   caps containing `BTN_C` and `KEY_VOLUMEUP` — both presses emit
   nothing, forever, while `BTN_SOUTH` works. This is the
   daemon's late-source path (a source missing at `attachPad`,
   found later: Router `attachSource` → Merger), so a kernel
   joypad that appears after the present-timeout permanently
   loses every button outside the standard set until padd
   restarts — uinput cannot add capabilities, but the layout
   could have declared the union the node might bring, or the
   device could be recreated on late attach. The router review
   documented the frozen `stickClicks()` half; the dropped
   buttons are the subject half. (The no-flush half of late
   ranges is the merger_test finding, cited.)

5. **`pending_` is unbounded and uncoalesced.** `process` pushes
   every `EV_KEY`/`EV_ABS` onto the source's pending vector until
   its `SYN_REPORT` (`:505-529`), with no cap. A source that
   streams axis events without SYN — a malfunctioning merged
   pad's firmware, a uhid device, a driver bug — grows padd's
   memory without bound and without any output or resync ever
   triggering (`needsSync` is only set on the SYN_DROPPED path,
   which itself waits for a `SYN_REPORT` that may never come).
   Kernel evdev normally frames packets with SYN_REPORT, which
   is why this is medium and not high; but the merged source is
   an arbitrary external pad, and axis events could be coalesced
   by code (only the last value per report matters to `apply`)
   with a hard cap as backstop.

6. **Sync does not replace hat state.** The merger_test review
   documented `syncSource` overlaying axes; the hat is separate
   state with the same flaw: `passHat_`/`mergedHat_` are only
   written by `apply` when the sync map contains the hat axes,
   and never cleared by sync (`:533-578`, `:270-285`).
   Probe-verified: pass-through hat X=1, then
   `syncSource(0, keys, {})` — shown hat X stays 1 indefinitely.
   `currentState()` only reports axes in the node's caps, so a
   reopened node without hat axes (or a caps change across
   reopen) leaves the d-pad stuck deflected with no event ever
   correcting it — the exact absent-from-map shape as the axis
   finding, in state that finding did not name.

## Low

- **Face-tag goes stale when both pads hold the same button.**
  Probe-verified: built-in SOUTH down (tag 1 emitted), merged
  SOUTH down too (no output — value already 1), built-in up
  (no output), merged up emits the release with tag **1**, the
  built-in's, though the merged pad held it last. `desired`'s
  tag arbitration (`:298-313`) is correct, but `emitTo` only
  sends a tag on a value change (`:389-418`), so ownership
  transfer of a held button is invisible and the release tag
  names the wrong pad. Nano reads the tag per press, so impact
  is bounded to its source tracking for that button.
- **`slotIndex_` is device-blind.** Slots are keyed by
  `(type, code)` only (`:162`), and `desired`'s `set()` likewise
  ignores which device a target belongs to (`:288-296`): if
  `padKeys` and `keysKeys` ever shared a code, the Keys slot
  would shadow the Pad slot and both targets would drive the
  keyboard device. `parsePadSpec` currently prevents the overlap
  (Back conversion rewrites every same-code target; `targetFor`
  is deterministic), so this is latent — but finding 2 shows the
  kind-routing contract is already maintained by convention in
  two places, and the slot key should carry the device.
- **Merger and Mirror duplicate the output contract.**
  `noteEdges`/`withheld_`, `emitTo` with press tags, gate
  claim/blocked handling and intercept/releaseHeld batches exist
  in both `Merger.cpp` and `Mirror.cpp`, and they have already
  drifted: Mirror's drop goes through `gate_.releaseKeys`, the
  Merger's gone path leaks the synthetic release (merger_test
  finding 2), and adoption exists only on one side. One shared
  output stage (slots, shown state, hook edges, gate) with
  Merger/Mirror as input adapters is the refactor that stops
  the next divergence; the shared Nano headers
  (`NanoPadStandard`, `NanoPadTransform`) are the right seam
  and are already used well.

## Checked / cleared

- Intercept and `releaseHeld` batches: old stream neutralised,
  held inputs suppressed, axes resume, per-stream press tags —
  all as documented (releaseHeld's *test* absence is the
  merger_test finding; the subject behaviour read and probed
  here is correct, including trigger-axis resume).
- Withheld union across sources: a second source pressing a
  withheld code produces no new edge and the release edge waits
  for both; withheld clears only on the physical release.
- Trigger-key (analog-as-key) gone path: `gone` contains the
  key, withheld is erased, no hook release — the axis/gate form
  is the leaky one, already documented.
- Hat arbitration: d-pad keys beat pass-through hat beat merged
  hat per axis, opposite directions cancel back to the held hat.
- Merge-room FF declaration is intentional: rumble routes to
  the merged pad when present (main's `rumbleTarget`), so
  `l.ff = true` with no built-in rumble source is not a
  dangling capability.
- Adopted keys: excluded from `physicalKeys`, suppressed in
  `desired`, release unseen — for real keys and trigger keys.
  Only the gate-axis form (finding 1) breaks the contract.
- Detach erases routes/axes/trigger keys and resets pending,
  dropping and needsSync for the merged slot; attach clears
  the same. No stale-route accumulation across attach cycles.
- Swap only where both pair slots exist; tags swap with values;
  withheld is pre-swap and pre-xform as documented.

## Refactors, in leverage order

1. Arm `gateAdopt_` only when the merged trigger is actually
   past the press point *and* is the value arbitration would
   show; or adopt per-source gate state instead of the union
   output. Regression: built-in trigger held, merged attaches
   at rest — no hook edge, synthetic stays down.
2. Honour `spec_.back` in pass-through layout and routing (one
   classification function used by both, replacing the two
   `targetFor` call sites' implicit contract).
3. Per-side trigger selection in `mergedRoutes` with
   BRAKE/GAS fallback when Z/RZ are absent; RX-without-RY and
   RX+RY+BRAKE/GAS caps shapes as cases.
4. Decide late-source layout policy: declare the possible union
   up front for pass-through, or recreate the device on late
   attach; at minimum log dropped late buttons.
5. Cap and coalesce `pending_` (axis events by code; hard cap
   with SYN_DROPPED-style resync on overflow).
6. `syncSource` replaces hat state (absent hat axis = centred),
   alongside the already-documented axis replacement.
7. Key `slotIndex_` by device; extract the shared
   Merger/Mirror output stage.

## Gaps

No device or daemon run; Router composition (merge attach timing
vs a held built-in trigger, late-source arrival) was read, not
executed, so finding 1's reachability rests on the Router's
attach-then-adopt-sync order, which is unconditional when
`padState` succeeds. Probes ran the base closure standalone, not
the padd test suite; tip was assessed by diff and targeted
re-reading, not rebuilt — tip's multi-member arbitration
(`axisWins`) may change which value adoption sees when several
members drive one output, but the gateAdopt shape is unchanged.
Whether any real pad presents RX+BRAKE/GAS or a pass-through
`KEY_BACK` Back is a device-catalogue question not answered
here. Dedupe is by prior report text.
