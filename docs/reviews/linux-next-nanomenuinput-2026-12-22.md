# Adversarial review: `nano/NanoMenuInput.cpp` (2026-12-22)

Reviewed at queue base `373eaef6` (4,729 lines). Current `linux-next`
(`8fabee35`) changes this file by +1/−6 only: the OSK touch-tune property
reads collapse into `touchTuneLoad()`; no finding below is affected.
PR #164 (`remove/drastic-runner`, unmerged) touches it +1/−2 (comment
reword, one `drasticParked` line deleted). Review only; no fixes.
Findings already in PR #160 (nav-prop injection headline, tap-socket
trust, [core]-TU size pattern, touch-viz range poisoning, slider NaN,
>3-option dialog routing) are not repeated; extensions are marked.

## Architecture verdict

71 `NanoMenu::` methods in one `[core]` TU (`nano/build/sources.txt:39`),
zero `#if`s, no direct unit test. `pollInput()` alone is 1,668 lines
(35%); `enterDrmSleep()` 406. The TU is not just input: legacy-menu
launch/reboot, Bluetooth LPM sysfs, idle timeout, TouchViz, DRM sleep
(GLES clear, wakelocks, netlink uevents, dock wake, music auto-advance)
all live here. ~80 property-API lines over 40 unique keys, 19 literal
`/dev|/sys|/proc` paths, EGL included and unused.

Seams are used where built (`nanoplat::input->deviceOpened/deviceClosing`,
`power->setScreenHold/setOwnTimeout/externalPower`, TouchViz/MenuFeed/Dock
headers, extracted idle/power-hold policy), but the load-bearing decisions
stay in core: discovery opens **every** `/dev/input/event*`
unconditionally (`:86-120`, `:178-195`, `:251-273`) and
`InputPolicy::deviceOpened` returns `void` — the platform cannot classify
or reject a device (sensor, virtual pad, keyboard, padd mirror).
Classification exists elsewhere (padd/gammapad PadClass) but core has no
equivalent seam, so Linux/host inherit Android's
open-everything-and-gate-in-`pollInput` model. Sleep/wake, slide/rotate
(7 `persist.gammaos.rotate.*` props despite `Cap::SlideSwitch`), and
BT-LPM are likewise inline in core, not behind the `Power` seam.
`Cap::` appears only in a comment.

Dispatch is three hand-synced copies — physical-key switch
(`:4320-4660`), nav hook (`:3180-3343`), touch SYN chain (`:3920-4010`) —
with gating split between `navPress`, `handle*`, and per-case checks.
That split is the direct cause of several findings below (clock,
repeat, bumper holes). Device enumeration + `EVIOCGNAME` is triplicated
in this TU and re-implemented in at least seven other places; drain-all-fds
loops exist at ≥9 sites with divergent bookkeeping, all bypassing
`nextInputEvent()`.

## Medium

1. **Wait-for-release defeated by the launching press's own `SYN_REPORT`**
   (`:4014-4015` vs `:4022-4035`). Any `SYN_REPORT` while `mWaitForRelease`
   stamps `mLaunchFadeStart`, with no check the launch was by touch or the
   select key is up. An evdev press packet is `EV_KEY BTN_SOUTH` then
   `EV_SYN` in the same drain, so with `launchFadeHoldMs()==0` the home
   exits next frame with A held — exactly the phantom-A-into-the-game leak
   the guard exists to prevent. Mouse launches have the same hole
   (`launchHeldByFinger()` polls touch panels, not `mPointerFd`). Correct
   pattern exists at `NanoMenu.cpp:5047`.

2. **Nav-hook command surface is far wider than "navigation"** (extension
   of the documented nav-prop injection). `:3200-3343`: `type:<text>` +
   `submit` types into and commits whatever OSK is up, including a
   Wi-Fi/password prompt; `streamopen:<url>` opens an arbitrary IPTV/HLS
   URL in the privileged player (LAN fetch + demuxer); `vidplay:`, `mtp`
   (file transfer on), `settings`, `ota_internet`, `wizard`/`btwiz`,
   `search:`, `powermenu`. Gating is only `mPromptUp` and the launch/boot
   freeze — no setup-wizard, BIOS-dialog, button-map, capture/test,
   PSP-clock, or `mWaitForRelease` check. Single-slot self-clear eats a
   second command written before the clear; nothing clears the prop on
   start/park, so a command written while parked executes on return,
   indistinguishable from fresh. The prompt guard is clear-then-read
   (`:3177-3178`), so a writer landing between still executes under a
   pop-up. The media sibling (`:3350-3367`) is not cleared by the freeze
   branch, so a transport command queued during launch fires after.

3. **Home-hold teardown bypasses dialog ownership, including OTA**
   (`:2340-2399`). `functionHomeHeld()` clears dialog flags by direct
   writes instead of `closePs3Dialog()/closeXmbOpt()`, skipping the OTA
   guard (whose comment says exactly this leaves System Update unable to
   restart until nano restarts), shader cancel-revert, calibration
   preview restore, and the OSK password callback (dropped, never
   invoked as cancel). Reachable over any dialog/slider/wizard.

4. **Menu feed has no event-type allowlist; feed can synthesize
   touch/power** (`:1774-1836`, `:2012-2028`; extends tap-trust). Feed
   events enter the identical dispatch as evdev. `EV_ABS/ABS_MT_*` +
   `BTN_TOUCH` creates a `TouchPanel` for the socket fd, and
   `touchPanel()` defaults `direct=true` when `EVIOCGPROP` fails (it
   will, on a socket) — so the pad/keyboard feed can drive single-touch,
   multi-finger taps, and deferred presses. `KEY_POWER` from the feed
   reaches sleep/power-menu/7 s shutdown. The seam contract is
   pads/keyboards/summons only; core should enforce it and fail closed.

5. **Sleep loop freezes the wake set at entry** (`:1427-1594`). Hotplug
   never re-runs while parked: a controller plugged into an already-docked
   hub during sleep is never opened, so dock-wake can never see it —
   defeating the stated purpose for exactly the plug-in-while-asleep case.
   A node recreated during sleep leaves a stale fd in the epoll set and
   its replacement unopened until wake. The epoll-failure fallback
   truncates to 16 fds (`:1495-1500`).

6. **Unbounded drain in the sleep loop; one noisy device pins the SoC
   awake** (`:1502-1562`). Every fd is drained with no cap; a flooding
   source (gyro ABS stream — core opens sensors too — stuck auto-repeat,
   hostile USB HID) keeps the loop from returning to `epoll_wait`: no
   suspend, watchdog exempted, dock/music starved. The uevent drain has
   the same shape, each spoofed/flooded `typec`/`drm` message triggering
   a `dockedNow()` sysfs recheck with no rate limit; netlink sender
   credentials are never checked. Impact is battery/CPU pin, not false
   wake (the recheck bounds that).

7. **Linux idle-sleep wake stalls ~8 s on a lit, frozen menu**
   (`:1652-1685`). Post-wake wait polls `sys.screen.state` (default
   `"off"`) until `"on"`, capped at 8 s. Nothing on Linux writes that key
   (Linux uses `sys.thimsy.power.state`), yet `pmSleep` is true on Linux
   and `wokeWakelock` is set unconditionally even if the wakelock open
   failed (`:1395-1400`). Reachable via the ungrab-gated idle-timeout
   path and lid close; backlight already restored and input drained
   before the wait, so the user sees a frozen menu ignoring input for
   the full 8 s.

8. **Single-finger path follows slot 0 even when slot 0 is empty**
   (`:2035-2063`, `:1699-1725`). `touchPanelsMirror()` unconditionally
   mirrors `sx[0]/sy[0]`. Lift the primary finger while a second remains
   and the raw point becomes slot 0's stale position (or `0,0`): slider
   jumps, list scrolls, zones fire under a finger that isn't there.

9. **Touch gestures aren't bound to the screen that started them**
   (`:2258-2287`, `:2444-2964`). Gesture state is shared across
   carousel/submenu/picker/side-panel/dialog handlers with no owner or
   screen identity. A mid-touch screen change means the new handler
   never gets a down-edge and on release acts on the previous handler's
   down position/mode (carousel drag ending as dialog scrim-cancel).
   Deferred `touchPress` identity covers only dialog/wizard, so a press
   deferred 50 ms on a submenu fires on whatever replaced it; the
   submenu-arrow closure captures stale `n/maxScroll`.

10. **Held-direction auto-repeat leaks behind modals that swallow the
    release** (`:4725`, `:787-833`). Hold a direction, then a pop-up /
    PSP clock / capture / test / colour-picker / button-map opens: the
    release is consumed by the modal, `navRelease` never runs, and
    `tickNavRepeat()` keeps calling `handleUp/Down/Left/Right` directly —
    bypassing every modal's key gate, scrolling unseen behind it. The
    fd-loss version is handled (`inputEventsLost`); the modal version
    is not.

## Medium-low

- **PSP clock is only half a modal** (`:3856-3895`, `:4350-4645`).
  Behind it: Back/mouse-right pop the menu, Y sorts/pins, X/mouse-middle
  open options, L1/R1 fall through to persist toggles, L2/R2 bumper-skip,
  Select arms search, Start toggles menus. `handleBack` has no clock
  gate (asymmetric with `handleSelect`/`navPress`); nav-hook
  `up/down/back` bypass via direct `handle*` calls.
- **Power-press busy loop drains and desyncs held state** (`:4140-4185`).
  Up to ~1.5 s of 50 ms sleeps raw-reading every fd, discarding releases
  that are never reconciled (direction release → repeat scrolls forever;
  Anbernic release → next button swallowed as chord; shift release → OSK
  stuck shifted). Feed and `mKeyReplay` are *not* drained, so queued
  presses fire stale; a feed power release is never seen (always a 1.5 s
  hold). A timestamp state machine already exists elsewhere in the file.
- **Bumper fallthrough toggles persisted modes behind modals**
  (`:4548-4645`). L1/R1 branches enumerate paging screens, then fall
  through unguarded: L1 flips XMB mode + persist, R1 flips Quick Resume
  + persist — reachable behind option menu, confirm dialog, wizards,
  pickers, slider, scrape modal, PSP clock. Keyboard `L`/`R` too.
  Persist writes are synchronous on the render thread, unlike the shader
  toggle that detaches because "a persist write waits for init's fsync."
- **Hotplug recovery holes** (`:115-195`). If `inotify_init1` fails, the
  1 s defensive sweep — whose purpose is recovering from missed events —
  is gated behind the mechanism it backstops, forever.
  `inotify_add_watch` return unchecked. On `IN_DELETE`,
  `mOpenedDevices.erase` runs even when no fd matched: stale fd stays,
  sweep opens a second fd for the recreated node, both deliver events
  (double nav) with competing grabs. `EVIOCGNAME` failure at open is
  never retried, permanently breaking name-based touch routing until
  replug. `usleep(100000)` per `IN_CREATE` on the render thread.
- **Indiscriminate device trust** (`:91-107` and twins). Any `event*`
  node is opened, optionally grabbed, trusted as menu/power input;
  touch routing identity is the self-reported `EVIOCGNAME` string. A
  uinput device from a game/port (padd explicitly ignores
  `/devices/virtual/input`; core does not) can inject select/back/power,
  and a device naming itself like the bottom digitizer hijacks Control
  Center touch routing. Exploitability depends on `/dev/uinput` and
  `/dev/input` ACLs (not verified); the trust decision is made here, in
  core, with no bus/phys/virtual check. Input fds also lack `O_CLOEXEC`
  (`:95,183,260`) — the only evdev opener in the tree that omits it —
  so grabbed fds leak into fork/exec helpers.
- **Held-button state is global, not per-device or counted**
  (`:1902-2009`, `:4665-4705`). Pair/Back/Shift/nav/stick/Anbernic/Start
  held flags are single booleans in a multi-pad product: second pad's
  press overwrites, first release fires replay/chord while second is
  still down; either Shift's release clears both (wrong-case password
  entry); `inputEventsLost` never clears `mKbdShiftHeld`, so unplugging
  a keyboard with Shift held sticks it indefinitely. `mNavFd` is recorded
  but any fd's centre releases another pad's held direction.
- **"Used" marking misses touch/mouse/stick** (`:1893-1965`). Hold
  Start, navigate by stick or tap a zone, release Start → Start replays
  and toggles a menu on top of what the touch just did. Same for Back.
- **Wake drain leaves stale held/deferred state armed** (`:1617-1619`).
  Back held before sleep, released during sleep: next stray Back release
  computes a huge hold → Quick Menu. Deferred touch press and queued key
  replay from before sleep fire after wake.
- **`inputEventsLost()` clears the pop-up swallow list for any fd**
  (`:1982`). SYN_DROPPED/hotplug on an unrelated device drops the
  swallow, so a held button's release acts on the menu behind the pop-up.
  The rest of the function is correctly fd-scoped.
- **Unclamped digitizer coordinates: signed-overflow UB** (`:2100-2104`,
  `:2218-2227`). Raw MT positions used without clamping to absinfo range;
  `std::abs(dx) * 25` overflows for extreme reported values (buggy/
  malicious HID touchscreen, uinput, or feed) — UB in the privileged UI,
  and can wrap negative to misclassify a drag as a multi-finger tap.
- **`EPOLLWAKEUP` failures silent** (`:1428-1438`). Only `epoll_create1`
  failure is logged. If `EPOLLWAKEUP` is refused per-fd (missing
  `CAP_BLOCK_SUSPEND`, plausible on Linux where nano may not run as
  root), wake falls back to the 5 s timeout drain — precisely the
  re-suspend race the comment says was fixed — with no log line.
- **Function-button Quick Menu lacks the setup-wizard guard** its
  siblings have (`:1838-1847`, `:2309-2322` vs `:1922`, `:1958`,
  `:2178`); Applications/ButtonMap summons likewise. Inconsistent either
  way.
- **BT LPM gate assumes `rfkill0` is Bluetooth** (`:946-985`): reads
  `rfkill0/state` without checking `rfkill0/type`; check-then-write
  races BT power-on during sleep.
- **Idle-settings worker** (`:1044-1057`, extension of detached-thread
  pattern): hung settings shell leaves `mIdleSleepReading` true forever
  (timeout never refreshes again); thread-construction throw sticks the
  flag and propagates on the render thread; `atoll` on store-controlled
  text is UB out-of-range before clamping. Process-global statics shared
  across instances (`:207`, `:1078`).

## Low

- Legacy launch reads `launch_app` back from the property store
  (`:434-439`) instead of the known package; a stale/foreign value makes
  nano record (and later force-stop) an arbitrary package.
- TouchViz: per-fd batches write one model keyed only by slot, so two
  panels overwrite each other's contacts; contacts can publish at raw
  (0,0) on partial ioctl failure. Cosmetic.
- Hardcoded stick threshold ±29490/±32767, no `EVIOCGABS` normalization
  (`:4665-4705`): 0..255 pads never stick-navigate, 0..65535 sticks latch
  at centre. `gpAxisNorm` already does this range-aware elsewhere.
- Mouse escapes two modal gates: wheel scrolls behind dock notice;
  middle-click opens options behind button map.
- Slide trigger: three property name lookups on *every* input event
  including ABS floods (`:3489-3491`), before any modal gate (clock
  opens over pop-up/password OSK); persist-configured code can be
  remapped onto `KEY_POWER`/`BTN_SOUTH`, swallowing it device-wide;
  comma-list parsing inconsistent between clock and rotate branches.
- `persist.gammaos.nano.touch_input` latched for process life
  (`:3759-3762`): toggling Touch Input in the home's own settings does
  nothing until restart, both directions.
- Anbernic+Select shader toggle races itself (`:3679-3685`): read,
  detach-write-inverse; fast double-press loses a toggle, launch-exit
  drops the write, success logged before the write.
- `menuSummon()` unknown `which` still clears `mAnbernicArmed`;
  ButtonMap summon inserts swallow code 0. `pairButtonKey/backKey` treat
  any value ≠1/2 as release (feed-only reachable). Multi-finger tap
  window starts at second finger; tap row computed with scroll at
  release, not press. `touchResync` X/Y ioctls independently best-effort
  (mixed coordinate). Wake path blocks render thread up to ~8.2 s and
  drains unboundedly; presses during framework-wake wait process as
  fresh input (immediate re-sleep risk). Dual-screen setup-wizard SYN
  skip leaves stale touch edges. US-only keyboard layout, no Caps Lock
  or numpad — wrong characters silently entered into passwords on
  non-US keyboards (`:2985-3019`). DSi theme hit-geometry re-derived
  from renderer constants in four handlers, drift-prone.

## Refactors, leverage order

1. One "modal owner" query consulted by all three dispatchers (physical,
   nav hook, touch) — kills the clock/repeat/bumper/feed-guard class.
2. Device classification seam: `deviceOpened` returns a verdict
   (accept/class/reject) using bus/phys/virtual checks, shared with
   padd's PadClass; dedupe the triplicated open block (`O_CLOEXEC`,
   name retry) into one helper used tree-wide.
3. Per-fd/refcounted held state + gesture/screen generation stamps;
   identity, not globals.
4. Sleep/wake behind the `Power` seam (wakelocks, BT-LPM, framework-wake
   wait, slide/rotate); hotplug reconciliation inside the sleep loop;
   capped drains everywhere.
5. Extract non-input subsystems (idle, TouchViz, DRM sleep, legacy
   launch) out of the input TU; range-aware stick normalization via
   `gpAxisNorm`; serial-cached slide config.

## Checked and cleared

Inotify walking and `(deleted)` sweep matching; `forget(fd)` before
`deviceOpened` at all open sites; nav repeat timing/clamps; legacy-menu
selection indices; `ndsBumperSkip` bounds; auto-scroll clamps; TouchViz
slot/range bounds; idle policy delegation; wakelock write lengths;
slot-index bounds at every use; key-repeat handling in pair/Back;
deferred-press dialog/wizard identity; OTA close guard on the dialog
touch path; resync-changed gesture abort; launch-held-by-finger cap;
chord-summon gates; physical-down rechecks; SYN_DROPPED skip +
fd-scoped `inputEventsLost` clearing (except swallow list above);
prompt key/touch/mouse consumption; BIOS dialog capture;
capture/test/colour-picker raw recording; colour-picker cancel and
calibration discard semantics; per-panel touch bounds and
`virtual_gamepad` filter; stuck-contact watchdog; power overlay/OTA
guards; Wi-Fi reprompt same-thread snapshot; OSK physical keyboard
handling. No direct shell-outs in the TU; two detached threads total.

## Gaps

No device/host run, no code executed, no crafted-input PoC; `/dev/uinput`
and `/dev/input` ACLs and Android prop ACLs/SELinux not verified in
repo; dedupe by report text.
