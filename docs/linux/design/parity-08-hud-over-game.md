# Linux: volume and brightness bar over a game
> Implemented in #129 (DECISIONS.md CU-HUD-1 to 4); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 8 of 20).

## Problem

On Android, pressing Volume during a game shows a small volume bar over the game, as it does at Nano's home. On Linux the volume changes during a game but nothing shows, and the function + Volume brightness chord changes the backlight with no bar either. At Nano's home both bars show on both builds.

Evidence on linux-next 6355ac24:

- The session steps the volume and writes `sys.thimsy.hud.volume` (the new level, 0 to 100) on each step: `Session::stepVolume`, `linux/src/thimsy-session/src/Session.cpp:1452-1461`, the write at `:1457`, key name at `:109`. `linux/docs/session.md:151` documents it "for Nano's slider".
- No reader exists. Grep for `hud.volume` over the tree finds the session, its e2e test (`tests/e2e/test_e2e.py:527`, `:1691-1696`), a thimsy-eq test that uses it as "a key the EQ does not read" (`linux/src/thimsy-eq/tests/eq_test.cpp:453`), and docs. Nothing under `nano/`.
- Function + Volume over a game is `Session::stepBrightnessKey` (`Session.cpp:1535-1561`): it sets the backlight and later `persist.gammaos.nano.brightness`, and writes no HUD key.
- The overlay process (`nano --overlay`) is parked behind the game. Its parked branch (`nano/NanoMenu.cpp:4116-4500`) never reaches `pollInput`, where Nano reads the volume keys and calls `adjustVolume` (`NanoMenuSystem.cpp:284`), and never reaches `render`, where `renderVolumeBar` and `renderBrightnessBar` draw (`NanoMenuSystem.cpp:257`, `:321`; called at `NanoMenuRender.cpp:7479`). So the shared bar code never runs over a game on Linux.
- The parked loop sleeps on the `show_overlay` key's serial with a 250 ms timeout (`NanoMenu.cpp:4457-4479`).
- `docs/linux/overlay.md` section 11, phase O7 ("later"), lists "a volume and brightness HUD over a game". This item brings it into v1.

What already works on Linux and is the model for this design: the parked overlay shows a banner over a running game without raising the menu, pausing the game or taking input. `bannerParkedTick` (`NanoMenuRender.cpp:5922-5946`) draws a transparent frame with the banner, presents it through the overlay layer seam, and on Linux the plane hook shows that buffer on the game's spare plane (DECISIONS CU-W40-D3-4; the session's low-battery notice uses it). The Linux seam (`nano/platform/linux/OverlayLayer.cpp:187-241`) sends `show` and `frame <idx>` to the hook and no `pause on`.

Android (nano-144 at 614ef51b), checked in `patches/thimsy/0001-thimsy.patch` (PhoneWindowManager's section):

- **Volume over an app.** PhoneWindowManager takes the volume keys in Nano mode and shows its `NanoVolume` window (`showNanoVolumeIndicator`, header at patch line 277958; `showNanoVolumeUi` for an app's own change, lines 277952-277955, OWNER_DECISIONS_45.md:490). nano-144's own README calls that window "Nano's volume bar" (`wt-android` `README.md:191-192`).
- **Brightness over an app.** Anbernic + Volume over an app calls `adjustScreenBrightness(direction)` and then opens an `if (!drmOwnsPanel) {` branch (patch lines 277918-277922). The patch's hunk ends there, so the branch's body is base code; with `mNanoBrightnessDismiss` and `dismissNanoBrightnessIndicator` declared beside the volume window's (line 275953), it shows the brightness window. That last step is inferred from the names, not read. So Android shows a brightness bar for the chord over a game.
- **Where Nano is in front** (the home, the raised overlay, a drastic-nano DS session: `gammaNanoForeground`), PhoneWindowManager leaves the chord to Nano, which steps the level and draws its own slider (patch lines 277910-277917). drastic-nano, a DRM renderer, draws its own volume and brightness bars too (patch lines 4432-4435), and PhoneWindowManager never shows its window while a DRM renderer owns the panels (`sys.gammaos.nano.drm_active`, line 277954).
- **The window's look and timeout** are in GammaOS's base PhoneWindowManager: the patch shows only the dismiss runnables and the method headers, not the drawing or the `postDelayed` time. Nothing in nano-144's tree states them. The bar timing that the tree does show is Nano's own: 90 frames, "~1.5s at 60fps", for both bars (`nano/NanoMenuSystem.cpp:127`, `:318`, shared code that Android runs at the home and in the raised overlay).

## Goal

During a game on Linux, each volume step shows Nano's volume bar over the game, and each function + Volume (or brightness key) step shows Nano's brightness bar, for about 1.5 s after the last step, without pausing the game, taking its input or costing frames while no bar is shown.

## Scope

- thimsy-session: a HUD key for brightness steps.
- Nano, parked overlay: read the two HUD keys and draw the shared slider over the game through the overlay layer seam, as the banner does.
- The parked loop's wake-up, so a step shows at once.
- Docs.

## Not in scope

- The home's bars (already working on both builds).
- An app's own volume change showing the bar (Android's `showNanoVolumeUi`): Linux games set no system volume.
- A bar drawn by the plane hook itself (considered below, not chosen).
- Games whose overlay path is `none` (no hook): no bar, as no menu or banner shows there.
- Two-panel devices' Control Center (not on a shipped Linux device).

## Proposed fix

**Where the bar is drawn.** Two ways were weighed:

- (A) The parked overlay draws it with Nano's shared slider (`nano_slider::draw`, `NanoSliderHud.h`) into the menu buffer and presents it on the plane, exactly as `bannerParkedTick` does. Chosen: the bar looks like the home's, the plumbing already exists and is used, and the game keeps running and keeps its input.
- (B) The plane hook draws a bar itself with the CPU into a dumb buffer. Rejected: a second drawing of the bar in C inside every game (the hook is MIT and shares no source with Nano, I5), a different look from the home's, and the hook would have to read the store.

**Steps.**

1. **thimsy-session.** In `Session::stepBrightnessKey`, after `setBrightness` returns "ok", write `sys.thimsy.hud.brightness` with the new level (1 to 255, Nano's scale). Name it next to `kKeyHudVolume` and add it to `linux/docs/session.md`'s key table. `sys.thimsy.hud.volume` stays as is (`setVolumeLevel`, the Control Center's slider, still writes no HUD key, by design).
2. **A platform answer for the HUD keys.** A new seam, `nano/platform/seams/Hud.h`: `bool nanoseam::hud::take(Step* out)`, where `Step` is `{kind: Volume|Brightness, value}`. Firmware: always false (PhoneWindowManager draws its own window over apps). Linux: keeps the last value of each key it saw; the first call only records them; later, a changed value returns one step (volume before brightness if both changed). Host: a fake fed by the headless runner. Register the seam in `platform/seams/README.md` and the nano-tree source lists (`test_registries.py`, `include-census.json`).
3. **The parked HUD tick.** `NanoMenu::hudParkedTick()` in `NanoMenuRender.cpp`, called right after `bannerParkedTick()` (`NanoMenu.cpp:4159`), only in overlay mode and not shown:
   - Drain `nanoseam::hud::take`. Volume: `mMaxVolume = 20`, `mVolume = level / 5` (the same index the session's mirror writes, `persist.gammaos.nano.volume`); brightness: `mBrightness = level`. Set `mShowVolumeBar` or `mShowBrightnessBar`, and a deadline 1500 ms after the step (`mHudParkedUntilMs`), the shared 90 frames at 60 fps (`NanoMenuSystem.cpp:127`, `:318`; settled below).
   - When a step came: draw one frame like `renderParkedBanner` (transparent clear, the overlay's rotation uniforms), with the banner too if one is up, then the bars; present through `nanoseam::overlaylayer::present` and show the layer (`setCrop(..., Visibility::Show)`), as the banner does. Only on a step: the bar is still between steps, so there are no frames in between.
   - When the deadline passes with no step: if a banner still holds the layer, redraw the banner alone; else `setCrop(..., Visibility::Hide)` and clear the flags.
   - The parked draw uses the frame-counted timers only as flags: `renderVolumeBar` and `renderBrightnessBar` decrement them per call, so set them high before the draw and let the deadline decide.
   - Theme: while parked, draw the shared flat slider in every theme (`nano_slider::draw`), not `renderThemedSliderHud`, whose DSi and Minima textures may have been dropped by `overlayGpuPark`. The home's bars are unchanged.
   - Never call `overlayShow`, `GamePause`, the intercept lease or `menuFeedStandby`: the game keeps running and keeps the pad.
4. **When the menu is shown over a game.** The overlay's own loop runs then. Call the same `take` once per frame and, on a step, set the bar from the session's level and its 90-frame timer, so the bar is right whether or not the overlay also reads the volume key device. The shown overlay already draws the bars in `render`.
5. **Wake at once.** The parked wait wakes only for `show_overlay` or after 250 ms. On a platform with the HUD seam (`nanoseam::hud::present()`, Linux true, firmware false), the parked wait uses the global serial (`__system_property_wait(nullptr, ...)`, which nanocompat supports, `nano/compat/src/properties.cpp:382-401`), with the same 250 ms timeout. The firmware keeps the `show_overlay` wait. Because the loop may now wake more often, change its two counter throttles to time throttles: `orientationTick` once a second (`sParkOrientCounter`, `NanoMenu.cpp:4495-4496`) and the monitor check after it (`sParkDisplayCounter`, `:4502-4514`). This also makes plan item 5's power hold immediate.
6. **The plane while the bar shows.** The hook already handles a shown plane over a running game (overlay.md 2A.4, the banner's path): on the ARC, path (a), the game's legacy flips become atomic commits carrying the plane; a game with vsync off is vsynced while the plane is shown. The bar is up for 1.5 s after a step, so that lasts as long as the bar.
7. **Docs.** `linux/docs/session.md` (the brightness key; the volume key now has a reader), `docs/linux/overlay.md` (move the HUD from O7 into v1, a row in 9.1, and in 5.1: Linux draws Nano's slider where Android's PhoneWindowManager draws its `NanoVolume` window, both for volume and the brightness chord), `docs/linux/FEATURE-GAPS.md` Y-7, `docs/linux/PARITY.md` (the Slider HUD row), DECISIONS (CU-HUD-1 to 4: drawn by the parked overlay, flat slider while parked, the global-serial wait, the brightness key).

## Dependencies

- Plan item 5 (Power-hold menu) also edits the parked overlay's loop and benefits from step 5. Either order; the second rebases.
- Plan item 9 (Screenshots): now only the Linux side of the Control Center's Screenshot tile, which needs two panels; no shipped Linux device has them, so the bar and a shot never meet on the ARC.
- Open PRs: SYNC54 (#110-#113) moves `Session.cpp` lines (`kKeyHudVolume` at `:118` on the stack top) and `NanoMenu.cpp` (+30 lines). Per the parity review, no open PR touches this path.

## Risks

- **Cost over a game.** One Nano frame per volume or brightness step, and the plane shown for 1.5 s. A held key repeats about as fast as the key's autorepeat; cap the parked HUD's draws at 30 per second (overlay.md 7.3's cap for a running game; 20 on Mali-G31, which the ARC does not have). Measure the game's frame time during a held Volume on the ARC against overlay.md 7.1's targets.
- **Extra wake-ups.** The global-serial wait wakes the parked overlay for any store write it sees during a game (padd's `fn` mirror, the session's volume keys). Each wake is a few key reads. The time throttles keep the heavier work at its old rate. If a game writes keys at a high rate, fall back to a 50 ms poll of the two HUD keys instead.
- **GPU memory.** The parked overlay dropped its XMB working set; the flat slider needs the shared shaders and the glyph atlas, which the banner already uses while parked. No new allocation beyond the banner's.
- **Path (c) or (d) families** (not the ARC): the bar is drawn into the game's last pass or replaces the primary; the banner has the same exposure today. Families other than RK3566 are not shipped.
- **Look against Android's window.** Android's `NanoVolume` window is drawn by base code not in the tree; Linux draws Nano's slider, which is what Android draws wherever Nano is in front. If the owner compares the two on a Cube and wants the window's look, only the parked draw in step 3 changes.

## Testing

### Host

- `linux/src/thimsy-session/tests/e2e/test_e2e.py`: `test_03` (function + Volume over a game) also checks `sys.thimsy.hud.brightness` is the new level; a Control Center volume request still leaves both HUD keys alone (`test_02a`). Run by `make -C linux/src/thimsy-session check`.
- A new `nano/platform/linux/tests/hud_test.cpp` (added to `platform.mk`'s `PLAT_TESTS`): `take` is false on its first call; one step per changed key; volume 65 gives the value 65; an unchanged key gives nothing.
- `nano/test/host/headless/tests/fake_overlaylayer_test.cpp` (or a new headless test in `check-headless-0`): in overlay mode, parked, a fake HUD step makes the fake layer record one present and one show, and no `pause on`, no lease; after 1500 ms of fake time with no step, one hide; with a banner up, the hide is replaced by a banner redraw; two steps 100 ms apart give two presents and one hide.
- `nano/test/unit/OverlayLayer_test.cpp`: unchanged rules still hold.
- `tools/nano-tree/tests/test_registries.py` and the include census: the new seam is registered for firmware, Linux and host.

### Device (RG ARC-D / ARC-S)

1. In a RetroArch game, press Volume Up once: the volume bar shows over the game for about 1.5 s and goes; the game does not pause and the pad keeps working.
2. Hold Volume Down: the bar follows down to 0; the game keeps its frame rate (compare the fps readout with and without the key held).
3. Function + Volume Up in a game: the brightness bar shows and the backlight steps.
4. Volume and then function + Volume within 1.5 s: both bars, brightness on top, as at the home.
5. With the low-battery banner up (or a test toast), press Volume: banner and bar both show; the bar goes after 1.5 s, the banner stays its own time.
6. Open the Quick Menu over the game, press Volume: the bar shows in the menu and matches the level.
7. In PPSSPP and in a PortMaster port: checks 1 and 3.
8. At the home: the bars are as before.
9. On an ARC-D (portrait panel): the bar is upright and in the same place as at the home.

## Acceptance criteria

- [ ] The session writes `sys.thimsy.hud.brightness` on each brightness step; e2e covers it.
- [ ] `nanoseam::hud` exists for firmware (false), Linux and host, and is registered.
- [ ] The parked overlay draws and hides the bars as described, with no pause, lease or raise; headless tests cover show, hide, the banner case and repeats.
- [ ] The parked wait uses the global serial only where the seam is present; the throttles are time-based.
- [ ] No firmware behaviour changes (the firmware's `take` is always false and its wait is unchanged).
- [ ] `tests/run.sh cxx` and `tests/run.sh nano` pass.
- [ ] Device checks 1 to 9 pass on an ARC-D and an ARC-S.
- [ ] session.md, overlay.md, FEATURE-GAPS Y-7, PARITY and DECISIONS are updated.

## Success criteria

- A player who changes the volume or brightness during a game sees a bar for each, as on Android, for the same 1.5 s as Nano's bars, and the game is not interrupted.

## Settled (owner, 2026-12-20)

The owner's rule: where Android has a defined behaviour, Linux matches it.

1. **The bar is Nano's shared slider.** Android shows a bar over a game for the volume keys (PhoneWindowManager's `NanoVolume` window, which nano-144's README calls Nano's volume bar), and where Nano or a DRM renderer is in front it is Nano's or drastic-nano's own slider (patch lines 277910-277917, 4432-4435). A Linux game is a DRM renderer under a parked Nano, so Nano's slider is Android's own behaviour for that case. The window's exact look is in base code that the tree does not have, so it cannot be copied.
2. **The brightness bar shows over a game.** Android shows one for Anbernic + Volume over an app (`adjustScreenBrightness`, then the `!drmOwnsPanel` branch whose base-code body shows the brightness window, patch lines 277918-277922, `mNanoBrightnessDismiss` at line 275953; the window itself is inferred from those names).
3. **It stays 1.5 s after the last step.** PhoneWindowManager's own `postDelayed` time for its window is not in the tree; the time the tree shows for Android's bars is Nano's 90 frames (`nano/NanoMenuSystem.cpp:127`, `:318`), so that is the one used.

None open.
