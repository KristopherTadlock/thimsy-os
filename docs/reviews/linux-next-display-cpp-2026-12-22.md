# Adversarial review: `nano/platform/linux/display/Display.cpp` (1,036 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6`. Current linux-next `b9d9665c` changes
this file +1/−2 only (the `disableOverlayPlanes()` call and its log count
removed from `releaseForChild`, `cfac532ec`); no finding below is touched.
PR #164 (`remove/drastic-runner`, `af0ddc04`) does not touch this file
(only a comment in `Display.h` beside it), so findings survive it.

Deduped against the `display_test.cpp` review (homeScreen().overlay
unreachable, fake-KMS masking incl. the `panelMain` onOutput argument,
single-CRTC colour coverage, ghost-monitor integration coverage,
followRoute take-back failure untested, colour no-retry, late-lit CRTC
colour skip, raised-floor-while-docked), the `DisplayOverlayPlane.cpp`
review, and the `NanoPlatform.h` review (panel-notice ask cache,
`create()` null). Cited where they bound a finding, not re-raised.
Evidence: static review of the file, `Display.h`, `DisplayKms.cpp` (the
Kms binding), `NanoDisplayColour.h`, `NanoBacklight.h`, and callers.
No build/run: the VM was memory-constrained and the compat guard was not
bypassed; interleavings and latches are by code reading.

## Architecture verdict

The seam is right — `Kms` isolates NanoMenuDrm/EGL/libdrm, the pure
pickers/parsers are exported and tested, observers only raise flags, and
the hand-off ordering (finishGpu → waitForFlips → planes off → remember
matrix → stop) is careful. Inside, `LinuxDisplay` is five subsystems on
one object (hand-off, output routing, rotation contract, property
publishing, colour + DC-dimming backlight) whose state is a set of
independent booleans and one-shot latches (`released_`, `overlay_`,
`scannedOut_`, `chosen_`, `nodesRead_`, `floor_`, `output_` vs
`onOutput_`) rather than a state machine. The recurring failure shape is
that identity is recorded before success is known — the named output,
the chosen rotation, the backlight nodes, the published properties —
and no path re-derives it when the first attempt was transiently wrong.

## Medium-high

1. **A failed splash is a terminal latch; nothing in the file can retry
   it.** `startScanout` publishes `panelMain` *before* checking
   `kms_->active()` (`:248-252`), so a failed splash can still publish a
   main-panel connector from whatever the Kms last lit. On failure it
   returns with `scannedOut_` false and `sHomeDisplay` never set (first
   splash) or still pointing at this display with stale state
   (re-splash). Every recovery entry then refuses: `reacquire()` returns
   `kms_->active()` when `!released_` (`:291`) instead of attempting a
   take-back, `followRoute()` clears `routePending_` and returns when
   inactive (`:348-351`), `releaseForChild()` returns false, and
   `publishPanelMainNow()` needs a home display that holds the card.
   Meanwhile `kShownKey` was cleared at splash start (`:235`), so the
   session waits for a shown value this process will never publish. A
   transient master/connector failure at boot — the exact class the
   boot-window rescan exists for — bricks the home display until the
   process is restarted by something outside this file. Fix shape: an
   explicit Failed state that `reacquire`/`followRoute` can retry from
   (takeBack is already the retrying primitive), and publish
   `panelMain` only after `active()` is known.

2. **A named output that fails to light is latched by name; re-naming it
   never retries.** `output_` is set to the session's connector before
   the splash/take-back (`:245`, `:301-305`), and `followOutput()` then
   records `onOutput_ = false` and shows on the panel (`:426-430`) —
   but `output_` keeps the failed name. From then on every retry path
   compares names, not lit state: `followRoute()` returns "nothing to
   do" when `named == output_` (`:356`), and `reacquire()` skips
   `useOutput()` when the name is unchanged (`:301`), which in the real
   binding also skips the connector re-lookup (`DisplayKms.cpp`
   `takeBack` looks up only when `output_ != lookedUp_`, and
   `earlySplash` sets `lookedUp_` even when `findConnector` returned
   0). So a monitor that was gone, refused, or lost the
   count-then-list ioctl race in `findConnector` (`:774`, growth
   returns 0 with no retry) at splash time stays unlit across games,
   docks, and session re-names of the same connector, until the name
   changes away and back or Nano restarts. `publish()` meanwhile writes
   `shown=panel`, and with a dock notice asked, `arranged=mirror`
   (`:452-457`), so the session can read the failure as a completed
   arrangement. (The ghost-monitor variant of this was raised as
   coverage in the display_test review; this is the general
   failed-light latch.) Fix shape: track lit-vs-named separately and
   treat "named but not lit" as pending work in `followRoute`/
   `reacquire`, or clear `output_` when the splash falls back.

3. **One-shot latches sample hardware that may not be ready, and the
   late-panel path refreshes none of them.** `chooseRotation()` sets
   `chosen_ = true` before reading any source (`:375-377`); if the
   panel orientation, fbcon file, and device rotation are all
   transiently empty at the first panel splash, rotation 0/"no source"
   is latched for the process, and a SurfaceFlinger property present
   at first splash latches `rotation_ = -1` even if it later clears.
   The boot-window rescan that lights a late panel republishes only
   `panelMain` (`publishPanelMainNow`, `:325-328`) — rotation, colour
   props (`props_` read once per splash, `:475-489`), and capability
   are not re-derived for the newly lit CRTC. Same shape in the
   backlight: `nodesRead_` latches the node list at first DC-dimming
   apply (`:547-550`); if no node existed then but the level arrives
   by key, `dcDimming` still returns a picture dim factor while
   `writeBacklight` writes to zero nodes (`:552-575`) — the picture is
   dimmed *and* the real backlight stays at the low level, a double
   dim, until restart. `floor_` is likewise read once (`:601-614`).

4. **Process globals are raw pointers with no lifetime or registration
   discipline.** `frameHook`, `followRoute`, `routePending`,
   `homeScreen`, and `publishPanelMainNow` load `sColourDisplay`/
   `sHomeDisplay` and dereference (`:209-212`, `:684-702`); the
   destructor's compare-exchange (`:198-204`) does not quiesce a
   caller that already loaded the pointer, and property observers are
   copied-then-called unlocked by the compat layer, so
   `removePropertyObserver` does not wait out an in-flight callback
   capturing `this` (`:165-196`). Registration rules also disagree:
   colour is first-wins CAS (`:486-488`) — a second display that
   splashes while the first lives never gets the frame hook until its
   next splash after the first dies — while home is unconditional
   overwrite (`:255`). Production has one leaked display per process,
   which narrows this; the class API and the tests (which construct
   and destroy displays) state no such restriction. Fix shape: a
   shared ownership token in the globals, or document/enforce
   single-instance and never-destroyed.

## Medium

5. **Colour applies consume their pending flag on transient failure.**
   `colourTick()` exchanges `colourPending_` to false before checking
   anything (`:500-504`); the released/inactive return is covered by
   `colourAfterSplash` re-asking, but `applyColour()`'s own early
   returns — `fd < 0`, no lit CRTCs (`:510`) — and per-CRTC skips for
   CRTCs missing from `props_` (`:521-522`) consume the splash's ask
   with nothing applied and nothing rescheduled until a key changes
   or the next splash. (Refused-write no-retry is the already-raised
   N17; this is the same consumption on the read/identity paths,
   including the first apply after a splash whose capability key was
   already published as "1".) A partial apply (CTM set, LUT refused)
   also clears both signatures (`:536-539`) and then waits for an
   unrelated key change to retry.

6. **The colour file is published regardless of what the CRTCs
   accepted.** `applyColour()` ends with `writeColourFile(...)`
   (`:543-545`) even when every CRTC was skipped (props missing) or
   refused its properties, so the plane hook applies to a game's CRTC
   a colour the home itself failed to apply — home and game diverge
   in exactly the failure case. The file's `dim` is also the panel's
   DC factor whenever Nano is not on the named output (`:518`,
   `:544`), with no check of which screen a leased game will use.

7. **Backlight handling is a divergent copy of the shared
   `NanoBacklight.h`, and the initial level comes from whichever node
   sorts first.** `findBacklights`/`readIntFile`/`writeIntFile`
   (`:107-158`) re-implement `nanobl::nanoBacklightNodes`/
   `nanoBacklightSet` because the shared header hardcodes sysfs paths
   and this file needs injectable ones for tests. The copy already
   differs: sorted vs readdir order, `parseInt` vs `atoi` (zero and
   negative handling), checked vs unchecked writes, `O_TRUNC` on
   sysfs. Worse, the asked-for level is initialised from
   `nodes_[0]` only (`:558-563`) — alphabetically first, not the main
   panel's node — while writes drive every node to that fraction
   (`:590-599`), so on a dual-panel device whose panels were at
   different levels, the first DC apply silently re-levels both from
   the first node's reading. Fix shape: give `NanoBacklight.h` an
   injectable root and use it from both places.

8. **Published properties are fire-and-forget; the session's view can
   silently diverge from the process's.** `setProp` ignores
   `property_set`'s result (`:99-101`), and every publication goes
   through it: shown, rotation, home turn, arranged (`:445-460`),
   panel_main (`:322`), colour capability (`:485`), panel notice
   (`:369`), and the start-of-scanout clears (`:235-240`). If the
   clear of `kShownKey` fails, an earlier Nano's shown value stands
   and the session can read it as this Nano's; if `askPanelForNotice`
   's write fails, `panelAsked_` and the property disagree (extending
   the NanoPlatform review's ask-cache finding to the write side).
   `setProp`'s read-compare-write is also not atomic against the
   session writing the same keys, though in practice the keys are
   single-writer by convention — a convention stated nowhere here.

9. **The install matrix is rebuilt only when the screen changes, not
   when the turn does.** `reacquire()` calls `rebuildMatrix()` only
   when `shownNow()` changed across the child (`:313-315`), but
   `followOutput()`/`applyRotation()` re-read the Screen Orientation
   row and the Accel turn on every take-back (`:433-443`) and set the
   new degrees on the Kms. If the Auto turn (or the row) changed
   while a game ran on the same panel, the take-back restores the old
   matrix and nothing rebuilds it — `initShaders()` runs once at
   readyToRun — so the home is drawn with the previous turn while
   `kHomeTurnKey` publishes the new one, until a screen move or
   restart. Same shape for panel flips re-read by the re-splash.

10. **DRM count-then-list ioctls trust kernel counts and fail closed
    on growth.** `findConnector` and `readCrtcProps` allocate
    `count_connectors`/`count_props` entries straight from the first
    ioctl (`:767-774`, `:900-907`) with no sanity cap — a buggy driver
    returning a huge count is a `bad_alloc` abort in the home process
    — and return failure if the count grows between calls, with no
    retry loop; finding 2 is where that transient failure becomes
    permanent. `readCrtcProps` likewise accepts any
    `GAMMA_LUT_SIZE >= 2` (`:924-929`), and `writeCrtcColour` then
    allocates that many LUT entries twice (`:975-985`) and truncates
    the blob length to `uint32_t` (`:953`) — an absurd size from a
    driver is an allocation DoS, not a refused colour. The kernel is
    mostly trusted here; the caps are cheap and the failure mode is
    the unkillable home.

## Medium-low / low

11. `pickOutputMode` refresh ranking treats `refreshHz == 0` (unknown)
    as a real sub-60 rate: it beats any >60 Hz mode and loses to any
    known ≤60 Hz mode (`:828-845`). A preferred mode also wins at any
    refresh (e.g. 1080p30 preferred over 1080p60), and modes are
    identified only by size/refresh/preferred/interlaced, so duplicate
    sizes at different clocks resolve by list order. Partly by design
    (preferred first is documented); the 0 Hz case is not.
12. Float formatting is locale-sensitive: the colour file
    (`colourFileText`, `:991-1007`) and the gains signature (`:640-646`)
    use bare `snprintf("%.9f"/"%.6f")`. Nothing in Nano calls
    `setlocale` today, so this is latent — the same class as the
    ShadeBundle/GlobalShaderModel locale findings — but the colour
    file is a wire format another process parses.
13. Observers are registered in the constructor before the mode is
    known (`:165-196`), so the overlay process also wakes its render
    loop on output/power changes and accumulates colour/backlight
    pending flags it will never consume; the home process likewise
    takes route wakes before its splash (cleared there). Harmless,
    but the registration belongs after `startScanout` decides the
    mode. `routePending()` also re-reads the power property on every
    call while a move is pending (`:344`), against the header's
    one-atomic-load framing.
14. `followRoute()` clears `routePending_` before attempting the move
    (`:354-360`); if `releaseForChild()` then returns false (display
    stopped between the active check and the release), the move is
    dropped with no retry and the named/shown mismatch stands until
    the next output change. (Take-back failure after a successful
    release is the display_test review's finding 6.)
15. Inconsistent trimming of store values: the output name and
    rotation texts are trimmed (`:398`, `:705-739`), but the rotation
    source, home-orientation row, Accel turn, panel-main port, and
    mount turn are exact-match (`:386-392`, `:437-440`, `:858-867`) —
    a flattened device.json value with stray whitespace silently
    selects defaults. Single-writer keys make this unlikely; the
    inconsistency is the finding.
16. `writeCrtcColour` reports success when a touched part has no
    property (`plan.touchCtm && props.ctmProp == 0` is skipped,
    `:960-985`), so a direct caller records the signature as applied
    for a CRTC that never got it; `planFor` never produces that plan
    today. Blob-destroy failure is likewise ignored (`:955-958`),
    leaking a blob per apply if it ever fails. CTM and LUT are set by
    two legacy property writes, so one frame can show new CTM with
    old LUT.
17. `readSmallFile` truncates at 64 bytes with no indication
    (`:71-82`); fine for fbcon/brightness today, a trap for the next
    caller. `writeIntFile` does a single `write` and reports
    short-write as failure after partial digits may already be in a
    regular file (`:118-129`; sysfs makes this mostly moot).
18. The overlay's flip decision trusts `kShownKey` left by the home
    (`:223-229`): if the home last showed on a monitor and died, a
    later panel game gets unflipped overlay canvas until a home
    splash republishes. The launch path is documented to leave the
    key standing; the crash path is not distinguished.

## Checked / cleared

Rotation parsers are strict (exact names/degrees, unknown → -1) and
`pickRotation` reads sources lazily in the documented order; the ghost
rule is the shared `NanoDockState` one, not a copy; colour composition,
identity-clearing, and signature dedupe are sound where they run;
`parseLevel` clamps and rejects malformed levels; `readPwmFloor`
range-checks (0,1] and falls back to the documented guess; DC dimming
restores the asked level when toggled off, provided an apply runs;
`findConnector`/`connectorNameById` ask for one mode (no probe) and
guard fd/id/ioctl; `panelMainConnector` gates on output and panel
count; `lockedRefreshHz` bounds the rate; `pickLockedMode` prefers the
preferred mode; observers only set atomics and wake; the sleeping move
is kept for the wake; a failed take-back leaves `released_` set for
retry; release ordering finishes GPU work before stopping; the colour
blob is destroyed after setting so the CRTC holds the only reference.

## Refactors, leverage order

1. **Explicit display state machine with a retryable Failed state**
   (Unstarted / Shown / Released / Failed), and publish only after
   `active()` is known. (Finding 1.)
2. **Separate named output from lit output**; "named but not lit" is
   pending work that `followRoute`/`reacquire` retry, including
   re-issuing `useOutput` so the connector is re-looked-up.
   (Findings 2, 14.)
3. **Re-derive one-shot state on late-panel rescan** (rotation,
   colour props/capability) and don't latch empty backlight/rotation
   samples. (Finding 3.)
4. **Lifetime-token globals** (shared_ptr/weak_ptr) and one
   registration rule for home and colour. (Finding 4.)
5. **Colour apply returns a result and reschedules on transient
   failure**; write the colour file only for what was applied (or
   mark it failed). (Findings 5, 6.)
6. **Shared backlight with injectable root** in `NanoBacklight.h`,
   used by both NanoMenu and this file; initial level from the main
   panel's node. (Finding 7.)
7. **Checked publish helper** for session-facing keys, logging (and
   where it matters, retrying) refused writes. (Finding 8.)
8. **Rebuild the matrix when rotation/turn/flips change**, not only
   when the screen does. (Finding 9.)
9. **Cap and retry the count-then-list ioctls**; cap `GAMMA_LUT_SIZE`
   to a plausible ramp. (Finding 10.)
