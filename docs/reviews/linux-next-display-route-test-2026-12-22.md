# Adversarial review: `linux/src/thimsy-session/tests/display_route_test.cpp`

Queue base `373eaef6` (557 lines, 23 tests: 9 rule, 14 module).
Test and both subjects (`core/DisplayRoute.h`,
`modules/DisplayRoute.cpp`) are byte-identical at current
`linux-next` tip `3f3bc53d`, so every finding stands at tip.
Review only; no fixes.

Evidence: full read of the file at base, `core/DisplayRoute.h`,
`modules/DisplayRoute.cpp`/`.h`, the `ModuleHost` routing it
runs through, and the session Makefile / `tests/run.sh` wiring.
Static review only: the local checkout tripped an
execution-risk notice and relay resources were red (tiny jobs
only), so the suite was not built or run here and the
"deletable green" claims below are by construction from the
assertions present, not mutation runs. Deduped against PR
#160: the dual-screen test review (which noted
`connectedConnectors`/`listedOutputs` shapes were
DisplayRoute's to present — this file is that owner, and
finding 3 is that debt still open), the module-host review
(the session Makefile's missing test-count floor, not
re-raised), and the monitor-modes / NanoDisplayTarget reviews
(their subjects, not this route).

Verdict: a strong centre. The rule is pinned on exact
`docked`/`output`/`hdmi`/`external` for docked, panel, mirror
and dual (arranged and not), mode read as Android reads it
(unset/empty/unknown/case/leading-space all docked), only
listed outputs dock, first-connected in device.json order,
`connectedListed` in device.json order, the panel-notice
route, and connector-entry parsing. The module runs through
the real `ModuleHost` — so `declare()`'s uevent subsystem and
four key watches are genuinely exercised, since the host
routes by them — with a fake clock, store and sysfs: exact
published keys at start (including `.connected` "-"), booted
docked, a bouncing plug settling at exactly 1000 ms after the
last uevent, unplug, `main_now` moves, non-HOTPLUG uevents
ignored, plug and unplug held during a game with the facts
published at once, mode and panel-notice changes, publication
during setup/OTA/sleep, the route applied in
`nanoEnvironment` before the pid key's change arrives, no
listed output, device.json settle/poll with a bad connector
name logged and left out, and no poll deadline unless asked.
Key names are asserted as literals, not through the subject's
constants. The weaknesses are the states and shapes the
fixture never takes: a respawned session, the other uevent
arms, sysfs as the kernel actually varies it, and composition
around the game hold.

## Medium-high

1. **A respawned session is never presented, and neither is
   starting during a game.** The fixture's store is empty at
   every `start()` and every game begins after start, so the
   seeding in `start()` (`published_` read back from
   `.docked`/`.output`, `modules/DisplayRoute.cpp:99-104`)
   and the force-publish of the kept route while a game runs
   (`evaluate`, `:155`) are unpresented: deleting the seeding
   stays green by construction, and with it the respawn case
   it exists for — session restarts mid-game docked on
   HDMI-A-1, route keys must stay docked/HDMI-A-1 until the
   game ends, not fall back to panel/"0" for the stage's
   unplug ladder and the sound-card choice to misread. The
   setup/OTA/sleep test restarts the host over the same store
   but with no game and no assertion on the intermediate
   keys, so it does not cover this. Stale published shapes
   are likewise absent: `.docked` "1" with `.output` empty or
   naming a connector device.json no longer lists, `.docked`
   values other than "1"/"0", and `panel_notice`/`main_now`/
   mirror mode already set before start (only dual mode is
   pre-set, in `DualScreenMovesNanoToTheMainScreen`).

2. **The uevent dialect is one shape.** Every presented
   hotplug is `change` + `HOTPLUG=1` on card0, plus one
   `change` with no HOTPLUG. The `add`/`remove` arms (DP MST,
   a USB-C dock — half the comment at
   `modules/DisplayRoute.cpp:112-116`) are never presented,
   so deleting them stays green; `HOTPLUG` values other than
   "1" and absent ("0", "") are unpresented; and because the
   devpath is always card0's, a mutation that only settles
   for card0 stays green, which would silently break a
   device whose HDMI is on card1. The subsystem declaration
   is pinned (the host filters by it), but a HOTPLUG uevent
   from another subsystem is never shown to be ignored
   end-to-end.

3. **Sysfs and device.json shapes are one spelling each.**
   One card, DSI-1 plus HDMI-A-1, status exactly
   "connected\n"/"disconnected\n". Never presented: status
   "unknown", empty, missing status file, no trailing
   newline, a second card with the same connector name (the
   either-connected rule in `connectedConnectors` and the
   header), the listed connector absent from sysfs at module
   level, non-connector entries (`card0`, `renderD128`,
   `version` as directories), or two listed outputs at module
   level — so the `.connected` comma-join of two names
   (separator and order) is asserted nowhere; only "-" and a
   single name appear. On the device.json side only
   `"bad name"` exercises `validConnectorName`: the 32/33
   length boundary, empty, underscore/dot, leading/trailing
   hyphen, a lowercase `hdmi-a-1` (valid, never matches the
   kernel's name), a listed connector literally named
   `panel` (candidate collides with the panel sentinel:
   docked "1", output "panel"), duplicate listed connectors
   (`.connected` would read "HDMI-A-1,HDMI-A-1"), `kind`
   missing/mismatched (the settle/poll fixture omits it and
   nothing asserts the default), and non-array `external` /
   non-object entries are all absent.

4. **Settle/poll configuration is presented only in range,
   and the poll never re-arms on screen.** settle 300 and
   poll 2000 are the only values; the clamps
   (`modules/DisplayRoute.cpp:91-98`: settle negative → 0,
   over 10000 → 10000; poll under 1000 → 1000, over 60000,
   zero/negative disables) and non-integer values
   (string/double/bool, which `isInt()` rejects) are
   unpresented, so deleting any clamp stays green. The poll
   test advances through exactly one poll tick, so deleting
   the re-arm in `onTimer` (`:138`) stays green — a device
   relying on poll would read the connectors once and never
   again. `nextDeadline` is asserted only with no poll
   configured. Composition is absent too: poll during a
   game hold, a hotplug settle still pending when the game
   ends or the mode changes (the key-change `evaluate` reads
   the connectors immediately, before the settle the uevent
   asked for — intended or not, nothing pins it), and
   `nanoEnvironment` with a settle pending and no game.

5. **The game hold's composition and its observable contract
   are half-pinned.** Presented: plug held, unplug held,
   release at game end and in `nanoEnvironment`. Absent:
   plug then unplug before the game ends (route returns to
   published; `holding_` must clear), mode/panel-notice/
   `main_now` changes during the hold, a second game
   starting while held (pid 4321 → 5678 with no Nano between),
   and any disagreement between the pid key and
   `gamePgid()` — the fixture always sets both together
   (except the environment test, which clears both), so the
   stale-key and key-not-yet-written shapes are unpresented
   even though the subject holds on `gamePgid()` alone and
   only wakes on the key. During the hold, `.hdmi` is
   asserted but `.connected` and `.external` are not, so
   moving the facts publication below the game check would
   keep `.hdmi` correct only if it moved alone; the
   ghost-on-wake fact updating mid-game is unpinned. The
   publish ordering the subject comments as load-bearing
   (`.output` before `.docked`, facts before route) is
   unobservable to a fixture that reads final state, and
   `setKey`'s no-change suppression and store-failure log
   are never presented (the store always works).

## Medium

6. **Rule composition edges.** `panelNotice` is presented
   only docked and no-monitor: notice with dual arranged on
   the monitor (output must stay the monitor) and notice in
   mirror are absent, so applying the notice outside the
   docked arm stays green. `dualMain` garbage ("Monitor",
   " monitor", "tv") in dual mode, dual-main-monitor with a
   DP candidate, and mode spellings "dual " (trailing space)
   / "DUAL" / "Mirror" are unpresented (the dialect test has
   leading space and "Docked", not these). A DP-only
   connection never asserts `hdmi == false` (the
   first-connected test's DP-connected state also has HDMI
   connected), and an unlisted HDMI beside a listed DP is
   absent. `isHdmiConnectorName` widening from "HDMI-" to
   "HDMI" stays green (no "HDMI" or "HDMIx-1" case), as do
   `drmConnectorOfEntry` shapes "card0HDMI-A-1",
   "card01-HDMI-A-1" and "card0--HDMI-A-1". At rule level a
   listed connector named "" that reads connected hits the
   empty-candidate sentinel and reports no listed output;
   duplicate listed connectors duplicate `connectedListed`;
   neither is presented. `why` is substring-only except the
   two dual strings.

7. **Key-value dialects at module level.** `panel_notice`
   is only ever "1" and ""; "true"/"0"/"yes" (all read as
   no notice) are unpresented. `main_now` garbage, an
   unknown mode value, and a garbage game pid are likewise
   absent, so widening any of the exact-string reads stays
   green. `requests.empty()` — the "nothing is asked of
   Nano" claim — is not asserted in several tests
   (`OtherUeventsAreIgnored`, `AnUnplugDuringAGame…`,
   `NoOutputListedNeverDocks`, `DeviceJsonSettleAndPoll`,
   `NoPollUnlessAsked`), and most route-change log lines
   are unasserted, so deleting the changed-route log stays
   green.

8. **Fixture edges.** `nanoShows()` writes
   `sys.thimsy.display.shown` and `drm_active`, which the
   subject neither watches nor reads; deleting every call
   stays green — "Nano follows itself" is asserted only by
   the output key and empty requests, which is honest but
   thinner than the fixture's theatre suggests. `tempDir()`
   failure is unchecked: an empty root makes `path()` address
   the real filesystem root (`/sys/class/drm/…`,
   `/storage/.config/…`) instead of failing the test.
   `kDisplaySettleMs` is a self-oracle in the setup/OTA and
   environment tests and in `NoPollUnlessAsked`'s deadline
   (the 1000 ms value itself is pinned literally by the
   start log and the bounce timing, so this is local).
   `FakeServices::nano` is set but read by nothing in the
   subject; `spawn`/`tool`/`family` are inert. The clock
   only moves forward and timers are only ever advanced to
   or past their deadline in one step, so a settle timer
   armed in the past (clock jump) is unpresented.

## Gaps

Static review only — no build or run (execution-risk notice
on the local checkout; relay red, tiny jobs only), so no
pass count and no mutation runs; green-mutation claims are
by construction from the assertions. No device, kernel
uevent, or Nano run: hotplug dialect, sysfs status spellings
and the ghost-on-wake reader are assessed from the subject
and its comments. Tip assessed by diff (byte-identical), not
re-run. Extracts under `~/workspace/projects/` cleaned up.
