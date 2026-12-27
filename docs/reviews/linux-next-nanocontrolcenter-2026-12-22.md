# Adversarial review: `nano/NanoControlCenter.cpp` (1,802 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450`; PR #164 (`af0ddc04`) changes only a comment (`:1549`,
drastic-nano → native session), so every finding stands at tip and on
#164. Review only; no fixes. Static review: no build, no device run, no
code executed; callers/callees traced at the same commit (park loop in
`NanoMenu.cpp`, Apps/ControlCenter/DeviceInfo seams, `loadInstalledApps`,
icon loader). Deduped against prior PR #160 reports by text; items cited
as deduped are not re-raised.

## Architecture verdict

One of the better-seamed shared TUs in nano, and a clear example of
where the seaming stopped halfway. The dashboard proper — draw
(`renderCcPass`, one body for static-bake + dynamic-overlay), gestures,
sliders, sleep ramp — is genuinely shared, and the extracted platform
calls are extracted well: volume/panel-volume/screenshot/backlight-name/
touch-name via `platform/seams/ControlCenter.h`, GPU/temps/battery via
`DeviceInfo.h`, app stop/launch/presence via `Apps.h`, Wi-Fi via
`SystemActions::setWifiEnabled`, capability gating for the
Performance/Mouse/Screenshot tiles. But roughly the back third (app
grid, bottom-app launch/exit orchestration, focus pinning, ~`880–1330`)
is an Android display-manager state machine living in shared code, kept
off Linux only by reachability and one tap-site capability check — not
by a seam. Tile actions are split-brain: half are prop contracts with
real Linux consumers, several are Android-only and ungated. State
ownership is fragmented three ways (~40 `mCc*` NanoMenu members, file
statics, park-loop/render/overlay callers) with no Control Center
object, no activate/deactivate pair, and no test of any shared logic in
the TU — only the Linux seam implementation has tests. Recurring defect
class: detached threads and one-way latches with no generation,
deadline, or self-healing teardown.

## Medium-high

1. **Dual-stack launch strands `drop_input=1`; the launched app gets no
   input.** `NanoControlCenter.cpp:1064-1091, 1215-1227`; park teardown
   `NanoMenu.cpp:4526`. The dual-stack branch calls
   `ccEndBottomApp(true)` (sets `drop_input=1` if a bottom app existed)
   and never clears it afterward — contrast the top-replacement
   (`:1128`) and bottom-launch (`:1158`) branches, both set `0`. Also
   reachable with no bottom app: force-visible CC over a dual-stack app
   has `drop_input=1`, the user launches another dual-stack app from the
   grid, the CC goes inactive, and teardown's `ccEndBottomApp(true)` is
   a no-op because `mCcBottomApp` is empty — its early return
   (`:1216-1219`) even claims to ensure `drop_input` is not left cleared
   and doesn't set it, so any path that cleared the member without
   restoring the prop (e.g. nano restart mid-bottom-app) never
   self-heals. Result: gamepad+touch globally dropped for the new app
   until the user happens to toggle KEY_ALL_APPLICATIONS. Same branch
   never clears a stale `sys.gammaos.nano.cc.bottomapp` prop when the
   member is empty. (Family of the already-filed summon strand,
   NanoMenu.cpp review MH1 — this is the launch-side instance, not a
   re-raise.)

2. **App page + bottom-app orchestration: dead UI on Linux now, unsafe
   capability later.** `:893-956, 1062-1233, 1505-1522`. Page 1 is
   unconditionally swipeable and rendered; on Linux the grid populates
   via the `applications()` seam but icons read the Android path
   `/data/system/nano_app_icons/<pkg>.png` (`:928`, blank tiles) and
   taps are silently dead (`Cap::SecondScreenApps` is `never()` on
   Linux, `platform/linux/Capabilities.cpp:180`). Worse, the cap is not
   a safe switch: flipping it would enable this file's Android
   transaction verbatim — dual-stack allowlist branches, display IDs
   defaulting to RG DS 0/2 (`:1121, 1146`), `sys.gammaos.nano.killing`
   guard, `drop_input`, `cc.bottomapp`, `focus.display` pin
   (`:1314-1326`, no Linux consumer), and an exit poll whose Linux
   `appPresent` always returns false (silent-success stub, deduped).
   The seam extracted the *commands* (`launchOnDisplay` etc.) but left
   the *transaction* in shared code. A visible dead page today; a
   future cap flip that misfires Android state machinery against a
   lease-based session.

## Medium

3. **Launch/close races: unordered detached threads, no generation on
   launch.** `:1083-1091, 1133-1142, 1164, 1220-1222, 1624-1626`.
   Normal bottom launch runs `launchOnDisplay` detached with no token;
   summoning the CC and tapping Close App (or teardown) while it is
   still starting spawns an unordered `forceStop` that can run *before*
   `am start` — the app then starts after being "closed," member
   cleared, no exit watcher, `drop_input=1`, CC rendering over an
   orphan. The dual-stack/top branches share the `killing` prop: two
   overlapping launches each set `killing=1` and the first to finish
   (or time out its 6 s foreground poll) clears it during the second's
   transition; a stale worker can force-stop the *current* top app
   (`cur` captured at tap time). No re-entrancy guard in
   `ccLaunchBottomApp` — unlike the bottom-app exit poll, which has
   generation + poll-busy CAS.

4. **Bottom-app exit poll TOCTOU can latch `mCcBottomAppGone` with no
   app.** `:1193-1206, 1216-1219`; park `NanoMenu.cpp:4332-4335,
   4432-4435`. The poll checks generation, then writes streak/gone; a
   teardown+relaunch (or teardown alone) between check and store writes
   the stale result into the new instance — streak pollution, or
   `gone=true` after the member was cleared. Then `ccEndBottomApp(false)`
   early-returns without clearing `gone`, so the park loop re-enters
   the gone branch every frame: idle timer re-seeded, touch drained
   (taps eaten), fade-in reset, auto-sleep never arms — until the next
   bottom-app launch. Narrow race, bad latch. Related: `appPresent` is
   an unbounded `dumpsys` shell call; if it hangs, `mCcBottomPollBusy`
   latches and the exit watcher is dead for the session.

5. **Ungated facade tiles on Linux: Split Bright, Shader, Gamma EQ.**
   `:375-403, 1540-1545, 1592-1607`. `ccTileShown` gates Performance,
   Mouse and Screenshot by capability — the comment at `:391-397`
   states the principle — but returns `true` for the rest. Split Bright
   has no Linux consumer at all (`persist.gammaos.multidisplay.
   split_brightness` read only by shared nano + firmware WMS; absent
   from the Linux settings registry, so menu rows hide but the tile
   always shows and lights). Worse, it has a knock-on: with split on,
   releasing the top brightness slider takes the
   `shellCmd("setprop …d1.override …; setprop …d1.last …")` path — the
   TU's only remaining shell-out, bypassing every seam — instead of
   `mBrightness = lvl; syncBrightnessToAndroid()`, so on Linux one tap
   on a dead tile makes later top-slider changes unpersisted and undone
   on return to the menu. Shader bypasses `Cap::GlobalShaders` (which
   gates the PS3 row, QS tile and Settings tree, and which
   `settings_test.cpp` pins as "never stored as if it had worked") with
   a direct `property_set`; Gamma EQ likewise ignores `Cap::SpeakerEq`.
   On images without the runner/plugin both store, light, and do
   nothing. (Close App is also gated by `canScreenshot()`, so where
   screenshot is unavailable but bottom apps run, the close affordance
   disappears with it; both current platforms return true.)

6. **Split-brightness bottom slider clobbers unified brightness and
   isn't persisted; encoding drifted.** `:1538-1559`. On release only
   slider 0 (top) in split mode writes the split override; slider 1
   (bottom) falls into the unified branch, setting `mBrightness` +
   `syncBrightnessToAndroid()` from the *bottom* level — overwriting the
   system/nano brightness that drives the top panel — while the bottom
   change gets no split-slot (slot0) persistence and is lost on
   framework re-apply. The same prop is also written/read in three
   encodings: Settings tree `"true"/"false"` (default `"false"`), PS3
   row and this file `0/1`, and this file reads it as int32 for tile
   state/tap (`:383, 1593`) but bool for the slider path (`:1540`).
   Enable it in Settings (`"true"`) → CC tile shows off, first CC tap
   writes `"1"` (still on; cannot turn off on that tap), yet a
   top-slider release takes the split path. Tile, tap and slider
   disagree about one stored value.

7. **App grid: only the first 20 apps are reachable; per-frame icon
   retry + unbounded PNG decode.** `:880-887, 913-955`. `mCcAppScroll`
   is never written anywhere in the tree and there is no vertical
   scroll gesture (swipes page horizontally only), so apps beyond row 4
   are invisible and untappable, silently. Failed icon loads aren't
   cached, so every visible app with a missing/corrupt icon re-`fopen`s
   (and re-decodes) every frame at 20–60 fps — on Linux all 20 cells,
   since the icon dir doesn't exist there. The loader allocates
   `rowbytes*h` from PNG header dimensions with no cap, so a large
   app-supplied icon decodes unbounded in the root UI, repeatedly if it
   fails late. Label truncation re-measures after each `pop_back` —
   O(n²) per frame for a long label, splitting UTF-8. `ccEnsureAppList`
   compounds it: `packages.list` open failure leaves `mAppsLoaded=false`
   (whole load retries every frame); an `fstat` size rejection latches
   `mAppsLoaded=true` with an empty list until the generation prop
   changes; a generation reload doesn't clear `mPs3AppIcons`, so updated
   icons stay stale in the CC (the home handler clears them).

8. **Touch identity: slots ≥5 hijack position; `SYN_DROPPED` lift
   latch; ABS minimum discarded.** `:104-131, 1404-1444`. Only 5
   contact slots are tracked, but `ABS_MT_POSITION_X/Y` updates the
   shared `mCcRawX/Y` regardless of slot: on a digitizer with >5 slots
   a second finger in slot ≥5 is invisible to multi-touch detection yet
   overwrites gesture position — dragging a grabbed slider or moving a
   tap's release point while `sCcMulti` stays false, defeating the
   "second finger cancels" design. `SYN_DROPPED` waits for the next
   `SYN_REPORT` before resyncing; if the dropped packet contained the
   lift and nothing further arrives, `mCcTouchDownRaw` stays true
   indefinitely — held slider never flushes, idle auto-sleep suppressed
   — until the next touch, whose first frame the resync consumes.
   Kernel semantics call for immediate ioctl resync. Raw ABS minimum is
   read for validation then discarded; mapping assumes min=0, so a
   nonzero/negative-min digitizer gives offset coordinates and
   unreachable edge controls. Taps have no duration bound: a long rest
   on a tile (incl. Close App / launch / Wi-Fi) fires on lift.

9. **Launching during the wake ramp leaves the bottom panel dim/black.**
   `:1062-1165`; park bottom-app branch skips `ccUpdateSleep`. A wake
   tap starts a 0.6 s ramp from near-black; a quick swipe+tap launches
   an app before it completes, no branch calls
   `ccRestoreBacklightIfSlept`, and the ramp never advances while the
   app owns the panel — the app runs at fractional (possibly near-zero)
   backlight for its whole session, `mCcSleepDir=+1` latched until the
   CC returns.

10. **One-way latches: digitizer identity/range, backlight names, touch
    fixups read once; hotplug not serviced while CC parked.**
    `:151-168, 1404-1413, 1452-1458`; park CC branch
    `NanoMenu.cpp:4276-4517` continues before `checkInputHotplug()`. If
    the bottom digitizer/key device is recreated during a game session
    (driver reset, gammapad re-seize, USB), the CC keeps polling the
    stale fd by name and touch/KEY_ALL_APPLICATIONS are dead until the
    overlay/home runs hotplug handling; a replacement digitizer with a
    different ABS range is mapped with the old range forever. (Extends
    the hotplug holes in the NanoMenuInput review; the CC-park-specific
    part is new. Name-only device trust deduped there.)

11. **Unbounded shell work on the touch/render path; worker latches.**
    `:1545` (split-brightness `setprop`×2 via `shellCmd`), `:1630`
    (screenshot synchronous in `ccOnTap`), `:1681-1697` (volume sends
    block the park loop for the binder round-trip, debounced),
    `:324-331` (a hung volume/Wi-Fi read latches `volBusy`; readouts
    never refresh again), `:1642-1651` (each Wi-Fi tap spawns a thread
    queueing on `sWifiMu`; queue and `sWifiPending` grow unboundedly
    under repeated taps, a hung apply leaves the tile optimistic
    forever since publishing is gated on pending==0). Same class as
    NanoMenuOverlay review M3/M4; these are the CC sites.

12. **No compiled test exercises this TU; the named test tests the
    seam.** `[core]` at `nano/build/sources.txt:72`, linked into
    `nano_core`/`nano-headless` and built in CI — link/syntax coverage
    only. `platform/linux/tests/controlcenter_test.cpp` links only the
    Linux seam (`ControlCenter.cpp ControlKeys.cpp`), never this file.
    No host scenario enables the feature (no CC prop under
    `nano/test/host/scenarios/`; `controlCenterActive()` additionally
    needs overlay + `app_launched` + secondary display), despite host
    seam comments describing such a scenario. All 1,802 lines of
    behaviour — stats poll, tile state/taps, slider geometry/apply/
    release, touch/swipe/page logic, settings page, the three launch
    branches, sleep ramp, static-cache signature — have zero executed
    coverage on any platform. The only source pins pin counts, not
    behaviour (`launchOnDisplay(` count == 2 passes with arguments
    swapped or the cap gate removed; `nanotrig::observe(` count == 1
    anywhere), and `shellgate_test.cpp`'s `// ControlCenter:<line>`
    audit comments now point at unrelated lines — every cited command
    has moved behind seams.

## Medium-low / low

13. **Lifecycle/state fragmentation** (`:66-100, 881, 1452-1458`;
    `NanoMenu.h:6576-6669`): ~40 `mCc*` members + file statics (`sCc`,
    contact slots, Wi-Fi mutex/atomics, backlight/touch/app-generation
    caches, `sWokeThisTouch`) + park loop + render + overlay
    orchestration, no enter/exit owning reset — the mechanism behind
    findings 1, 4, 9, 10. (Header Pimpl extraction deduped to the
    NanoMenu.h review.)
14. **Backlight seam returns a name only; empty name yields dead-but-live
    sliders** (`:147-168, 239-244, 1702-1770`): no named backlight
    (explicitly possible on Linux) → path `/sys/class/backlight//
    brightness`, reads stale, writes fail logged, but sliders still
    render/drag/fill and run the persist sync. Touch handles empty-name
    correctly (inert); backlight has no equivalent gating. The two path
    caches duplicate the seam call and cache forever.
15. **Tile state/action duplicated across two switches** (`:375-390,
    1582-1618`): every prop key/encoding written in both `ccActState`
    and `ccOnTap` (perf string cycle, split/EQ/mouse int32, shader
    bool), a third time in PS3Menu/SettingsTree rows; no descriptor
    table, nothing checks agreement — the missed-sharing counterpart to
    the good geometry sharing. Slider/app-grid geometry is likewise
    hand-mirrored between render and hit-test/apply (`:628-629,
    698-699, 913-914` vs `:946-947, 1665-1674, 1705, 1717`) while tiles
    and settings rows share theirs; values agree today, drift is silent.
16. **Screen-timeout table duplicated and drifted** (`:965-967` vs
    `NanoMenuPS3Menu.cpp:10740-10741`): CC lacks the 10-min entry; set
    "10 minutes" in Settings → CC renders fallback `"600s"` and a tap
    cycles to 15 s, silently discarding the setting.
17. **Enable prop has no UI**: `persist.gammaos.nano.ps3xmb.
    controlcenter` defaults false, read once at construction, no
    settings row on either platform, absent from Linux
    `kNanoPreferences`; the two CC option rows are shown for a feature
    the user cannot turn on in-tree (manual `setprop` / prefs.json ini
    mapping only). A framework QS tile outside this repo could set it;
    grep of `patches/` found none.
18. **Numeric edges on unclamped inputs** (`:191-195` CPU% unsigned
    underflow → int-cast UB if idle delta exceeds total; `:235`
    `-ua` UB at `LLONG_MIN`; `:210-211` unchecked GPU MHz cast;
    `:1719` volume range subtraction overflow on extreme seam values;
    `:630-640` brightness fraction >1 draws past the track;
    `:1742-1743, 1756` sleep/restore fallback 128 and slider floor 4
    ignore `max_brightness` below them). Corrupt sysfs/seam values
    required; grouped low.
19. **Firmware backlight name is an unvalidated prop in a root-written
    path** (`:151-168`): firmware seam returns
    `persist.gammaos.nano.cc.bl_bottom/bl_top` verbatim; `../`
    redirects brightness reads/writes to any `…/brightness` node. Linux
    seam rejects `/`/leading `.`; firmware doesn't. Reachability
    depends on prop ACLs (unverified), hence low. Package names from
    the app list are likewise unvalidated for icon path/launch props
    (shell use is `shellQuote`d; sources are system-written).
20. **Optimistic state on failed writes** (tile `property_set` results
    unchecked — self-corrects via read-back; Wi-Fi tile optimistic
    ≥2.5 s on failed apply; brightness/volume lasts updated on failure,
    suppressing same-value retry until re-read). Transient; noted for
    completeness. Dead `sCc.fps = 60` (`:81`, never drawn; header still
    promises an FPS hero) is cosmetic.

## Checked / cleared

- `property_get/set` is a cross-platform shim (thimsy-prop on Linux),
  not an Android leak; per-key consumers are the question (finding 5).
  Perf/Shader/EQ/Mouse/Wi-Fi props have genuine Linux consumers where
  the backing ships; Wi-Fi latest-wins + settle-hold (`:282-291,
  1633-1654`) correctly rejects pre-tap reads.
- Volume/panel-volumes/screenshot/touch+backlight naming/GPU/temp/
  battery/app launch-stop-presence properly seamed; Linux panel-volume
  correctly reports false. `syncBrightnessToAndroid()` is seam-backed
  despite the name. `loadInstalledApps()` sourcing is seamed; only the
  CC icon path/tap dispatch are Android-shaped.
- Static/dynamic render is one body with a pass mask — layout cannot
  desync between bake and overlay; signature covers tile states,
  sleeping, Close-App mutation, locale, size, date. Volume staging
  publish discipline (single producer, render-thread publish,
  slider-held guard, acquire/release ordering) is sound.
- Shell injection via package names: Apps seam `shellQuote`s; top-app
  validated with `isValidPackageName`; split/volume shell strings
  interpolate only ints. Multi-finger cancellation within 5 slots;
  slider clamping; `appPresent` matches delimiter-anchored.
- CI wiring is real (host-tests runs the pins, CMake/CTest, scenarios;
  seam/capabilities/shell-gate/ratchet tests execute) — the gap is that
  none of it executes this TU (finding 12).

## Deduped (cited, not re-raised)

Linux silent-success stubs incl. Apps/ControlCenter no-ops (main
adversarial review §6); `ControlCenterState` Pimpl extraction
(NanoMenu.h review); `hideControlCenterLayer` clearing `mCcPanelLit`
(NanoMenuRender review); overlay god-object/reachability gating
generally (NanoMenuOverlay review); `apps_generation`/icon path in
PS3Menu (PS3Menu review); CC summon `drop_input` strand (NanoMenu.cpp
review MH1); duplicated-settings encoding issue generally (main
review); hotplug/name-only device trust (NanoMenuInput review);
unbounded shell on render path generally (NanoMenuOverlay M3/M4).

## Refactors, leverage order

1. **Make `SecondScreenApps` a safe switch**: move bottom-app
   launch/exit/focus orchestration behind a seam (transaction, not just
   commands), or gate page 1's existence + icon source on the cap — so
   Linux either doesn't show the grid or gets a lease-based
   implementation, never the Android transaction by cap flip. Kills 2,
   most of 3/4/7.
2. **`CcState` object with `activate()`/`deactivate()`** owning the
   `mCc*` cluster, file statics and worker threads (generation +
   join/cancel for launch threads, bounded `appPresent`); `deactivate()`
   unconditionally restores `drop_input`, backlight, focus pin, `gone`.
   Kills 1, 4, 9, 13.
3. **Tile descriptor table** `{act, shown(), state(), toggle()}` with
   capability gating for Split Bright/Shader/EQ and one encoding per
   key; route split persist through the ControlCenter seam, deleting
   the TU's last `shellCmd`; fix bottom-slider split persistence.
   Kills 5, 6, 15.
4. **Extract pure gesture/slider/tile logic and host-test it**; add a
   CC scenario (or delete the host-seam comments claiming one);
   replace count pins with branch/argument assertions. Kills 12.
5. **Backlight seam read/write (or panel struct)**: empty name →
   sliders hidden/inert like touch; validate firmware names like
   Linux; single path cache with invalidation. Kills 14, 19.
6. **Touch hardening**: slot-aware position (ignore/track slots ≥5),
   immediate `SYN_DROPPED` ioctl resync, honour ABS minimum, tap
   duration bound, hotplug service in the park CC branch. Kills 8, 10.
7. **Shared geometry constants** for sliders/app grid (extend the
   `ccTileXY` pattern); app-grid scroll or cap the list visibly;
   negative-cache icon failures, cap icon decode, clear icon cache on
   generation reload. Kills 7, 15.
8. **Bound the shell/worker paths**: screenshot/volume off the touch
   path or time-boxed, Wi-Fi tap queue coalesced to latest-only,
   `volBusy` watchdog. Kills 11.

## Gaps

Static only: no build on either platform, no device run, no code
executed, dedupe by report text. Unverified: digitizer slot count/ABS
minima on target panels; Android prop ACLs for
`persist.gammaos.nano.cc.*`; SystemServer icon/label size bounds;
framework consumers of `bottomapp`/`drop_input`/`focus.display`;
whether anything on Linux reads split-brightness/shader props
(grep-based; constructed keys would be missed); `NanoMenu` lifetime vs
detached `self`-capturing threads (assumed process-lifetime); whether a
host scenario could drive the CC headlessly.
