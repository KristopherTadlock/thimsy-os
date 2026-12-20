# Linux: hide rows that have no Linux backend
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 6 of 16). No code in this PR yet.

## Problem

Several rows show on Linux and do nothing, or fail with a message. On Android each of them works. On Linux the user picks one and nothing happens, or sees "No browser is installed."

| Row | Where | What happens on Linux |
|---|---|---|
| Quick Resume (Game Settings switch) | `kGameSettingsCh`, `NanoMenuPS3Data.h:89`; bound at `NanoMenuPS3Menu.cpp:10192` | toggles `persist.gammaos.nano.quick_resume`; see the finding below |
| Quick Resume (Quick Menu > Device) | `buildQuickDeviceSubmenu`, `NanoMenuPS3Menu.cpp:2118`, pushed with no gate | same |
| Keep Running in Background (app options) | `addKeepAlive`, `NanoMenuPS3Menu.cpp:13722-13735`, called at `:13897` and `:13922` | writes `persist.gammaos.nano.background_pkgs`; no Linux code keeps a game alive behind the home (`NanoBackHold.h:74`: "never yet on Linux") |
| Screen Orientation over a game (Quick Menu > Display) | `buildQuickDisplaySubmenu`, `NanoMenuPS3Menu.cpp:2102` (shown whenever `quickAppBehind()`) | `appOrientSet` writes `/data/system/nano_app_orient.json` and `sys.gammaos.nano.force_orientation` (`NanoMenuOverlay.cpp:3446`, `:4545`); nothing under `linux/` or `nano/platform/linux/` reads either |
| Screen Orientation (an app's options) | `NanoMenuPS3Menu.cpp:13874-13893` | same |
| Internet Browser, Internet Search (Network column) | `kNetworkItems`, `NanoMenuPS3Data.h:610-611` | `launchUrl` (`NanoMenuPS3Menu.cpp:6353`) calls `ensureBrowserList` (`NanoMenuState.cpp:573`), which reads `/data/system/nano_browsers.txt`, an Android framework file; the list is empty and the user sees "No browser is installed." Default Browser is already hidden: its binding `persist.gammaos.nano.browser_pkg` is unsupported on Linux (`platform/linux/Settings.cpp:64`) |
| Show Clock On Slide, Parallax, Parallax Strength, Parallax Direction (Slide Behaviour) | `kSlideCh`, `NanoMenuPS3Data.h:369-385` | the submenu opens on devices with no slide, because `themeSettingRowVisible` hides "Slide Behaviour" only on `ro.gammaos.nano.no_slide` (`NanoMenuPS3Menu.cpp` in `themeSettingRowVisible`, the `is("Slide Behaviour")` line), which nothing on Linux sets. Its `rotate.*` rows are already hidden (unsupported keys); the clock and parallax rows are Nano preferences, so they show |

The capabilities that should hide these exist but are never asked. `Cap::WebBrowser`, `Cap::QuickResume` and `Cap::KeepRunning` are defined (`nano/NanoPlatform.h:699`, `:717`, `:719`) and have Linux marker rules (`nano/platform/linux/Capabilities.cpp:148`, `:166`, `:168`), but no Nano code calls `has()` on them (grep over `nano/*.cpp`, `nano/*.h`). So their missing markers hide nothing. The firmware answers true for all three (`platform/firmware/Capabilities.cpp:84`, `:102`, `:104`).

**Finding beyond the parity review: Quick Resume is not just inert on Linux, it may relaunch the last game.** The review and FEATURE-GAPS Q-10 call it "unreachable (LibretroRunner stubbed)". Reading the code, only the in-process preview is unreachable:

- Every RetroArch launch from the XMB primes it when `mQuickResumeEnabled` (default true, `NanoMenu.cpp:240-241`; prefs.json default "1"): `NanoMenuXmb.cpp:4700-4703` writes `qr_rom`, `qr_core` and `persist.gammaos.nano.qr_prepared=1`. The overlay's launch does the same (`NanoMenuOverlay.cpp:3335-3340`).
- On Android, RootWindowContainer clears `qr_prepared` when the game exits normally. Nothing on Linux clears it (grep `qr_prepared` under `linux/` and `nano/platform/linux/`: no hit).
- The home's threadLoop runs the boot resume at every start (`NanoMenu.cpp:3220`, `mQuickResumeEnabled && !mOverlayMode`), and the home starts again after every launch on Linux. `handoff_fired` is set only by the resume handoffs themselves (`NanoMenu.cpp:3075`, `:3730`, `:4016`).
- The native preview needs files in `/data/system/nano_cache` (`:3335` onwards), which Linux never fills, so it is skipped (`:3439`), and the fallback runs (`:3879`): a "Quick Resuming..." splash for up to 1800 frames while it waits on `isQrRomStorageReady()`, whose first gate is `/storage/emulated/0/Android` (`NanoMenuUtils.h:250-262`), which Linux does not have, then `commitLaunch(rom, core)` and `do_launch`.

So after a RetroArch game ends normally, the home may show "Quick Resuming..." for about 30 s and start the same game again. This was found by reading, not run on a device (builds are paused, OA-36). This PR closes it, because the fix gates `mQuickResumeEnabled` itself.

Two review details are off: the review's row on the PSP clock says `ro.thimsy.device.slide` is not derived yet (`Capabilities.cpp:98-100`). It is: `libthimsy/tools/thimsy-prop.cpp:297` writes it for a `slide` block, and that comment in `Capabilities.cpp` is stale. The review's line numbers for the three Caps in NanoPlatform.h are right as a set (702 is CpuQuickMenu, 717 QuickResume, 719 KeepRunning).

## Goal

Every row listed above is hidden on a Linux image that has no backend for it, and shows on Android exactly as today. Quick Resume never primes or runs on Linux until its backend exists (plan item 7).

## Scope

- Nano shared code: ask `Cap::QuickResume`, `Cap::KeepRunning` and `Cap::WebBrowser` where their rows and code paths are, and `Cap::SlideSwitch` for Slide Behaviour.
- One new capability, `Cap::AppOrientation`, for the per-app Screen Orientation rows.
- Hide the Network column when the platform leaves it no row.
- Docs and registry tables.

## Not in scope

- Building any backend: Quick Resume is plan item 7; Keep Running and a browser are open questions below.
- Slide handling in padd for a future slide device (`Cap::SlideSwitch`'s rule says "padd acts on it", and padd has no slide code; no shipped Linux device has a slide). Noted in FEATURE-GAPS only.
- Other Caps that gate nothing (TypecRole, Bfi, UsbDebugging and the rest): plan items 12 to 15.
- ES-DE's own menus, which do not list these rows.

## Proposed fix

All changes are in shared Nano files plus the platform tables. The firmware answers true for every Cap used here, so Android builds the same rows as before.

1. **Quick Resume.**
   - `NanoMenu.cpp:240` and `:1548`: `mQuickResumeEnabled = GetBoolProperty("persist.gammaos.nano.quick_resume", true) && nanoplat::get().has(Cap::QuickResume)`. The launch primes (`NanoMenuXmb.cpp`, `NanoMenuOverlay.cpp:3335`, `NanoMenuInput.cpp:440`) and the boot resume (`NanoMenu.cpp:3220`) already test this flag, so all of them stop on Linux.
   - `prepareShutdown` re-arms with `property_get_bool("persist.gammaos.nano.quick_resume", true)` directly (`NanoMenuSystem.cpp:782` for RetroArch, `:810` for drastic-nano): change both reads to `mQuickResumeEnabled`.
   - With the Cap false, the home clears a prime left by an earlier image at its first start (`qr_prepared=0`, `qr_core=""`), so an upgraded card does not resume once.
   - Rows: `buildQuickDeviceSubmenu` pushes the Quick Resume row only when the Cap is true; `ps3FeatureRowAvailable` (`NanoMenuPS3Menu.cpp:965`) answers `has(Cap::QuickResume)` for "Quick Resume", which hides the Game Settings row through `buildDataSubmenu`'s existing `ps3DataRowAvailable` check; the R1 toggle in `NanoMenuInput.cpp:4423-4427` does nothing when the Cap is false.
2. **Keep Running in Background.** `addKeepAlive` returns at once when `!has(Cap::KeepRunning)`. `backgroundHas` (`NanoMenuPS3Menu.cpp:13569`) returns false then, so a stale `background_pkgs` from a card that came from Android never makes `overlayCloseRunningApp` (`NanoMenuOverlay.cpp:2152`, `:2163`) or the other readers (`:1771`, `:2398`, `:3962`) leave a game running.
3. **Per-app Screen Orientation.** Add `Cap::AppOrientation` ("the system turns an app to the orientation Nano picks for it"):
   - `NanoPlatform.h`: new enum value, appended before `Count`.
   - firmware `Capabilities.cpp`: true (WindowManagerService reads `force_orientation`).
   - Linux `Capabilities.cpp` kRules, in Cap order: `never()`, owner text "games turn by their own settings (CU-W40-D2-7, CU-DISPLAY-2-10)".
   - host `FakeCapabilities.cpp`: its name.
   - `docs/linux/IMPLEMENTATION.md` B.9 table: the row.
   - `buildQuickDisplaySubmenu` (`:2102`) and the app options block (`:13878`) offer the row only with the Cap; `ps3QaOpensSubmenu` is unchanged.
   - `orientationTick`'s writes stay as they are (a no-op on Linux without the rows).
4. **Internet Browser and Internet Search.** `ps3FeatureRowAvailable` answers `has(Cap::WebBrowser)` for "Internet Browser", "Internet Search" and "Default Browser". `launchUrl` returns at once without the Cap (a guard for any other caller; today it has only the three in `NanoMenuPS3Menu.cpp:6418-6445`).
5. **An empty Network column.** With all three rows gone, the Network column would be empty. In `buildPs3Cats` (`NanoMenuPS3Menu.cpp:1755-1792`), a static data category whose rows were all removed by the platform checks (`ps3DataRowAvailable`, `ps3BindingSupported`, `ps3DataSubmenuEmpty`), not by the user's Home Categories choices, is not pushed. Today only Network can end up so. `buildCatOrderList` (`:5546`) leaves that category out too, so the user is not offered a toggle for a column that cannot show. The stored `mCatOrder` keeps its entry, so nothing is lost if a later image adds a browser.
6. **Slide Behaviour.** `themeSettingRowVisible`: `is("Slide Behaviour")` returns `!no_slide && has(Cap::SlideSwitch)`. On Android the Cap is true, so `no_slide` decides as today. On Linux it follows device.json's `slide` block and padd's marker (`Capabilities.cpp:138`). This is preferred over setting `ro.gammaos.nano.no_slide` from thimsy-prop, because the Cap already says the same thing and needs no new property.
7. **Docs.**
   - `nano/platform/linux/Capabilities.cpp:98-100`: drop "until that lands they are unset".
   - `docs/linux/FEATURE-GAPS.md`: Q-10 "Hidden until QUICK-RESUME" with the relaunch finding; S-27 "Hidden by Cap" done; the Keep Running and orientation rows.
   - `docs/linux/PARITY.md`: the matching rows say "Hidden (no backend)".
   - `docs/linux/DECISIONS.md`: entries for the new Cap, the Network column rule and the stale-prime clear; correct linux-ux-3 and the Rejected line at `:993` (the fallback is reachable).

## Dependencies

- Plan item 7 (Quick Resume for RetroArch games) installs the `quick-resume` marker; with this PR merged first, its rows show only once item 7 lands.
- Plan item 4 (Launch games and apps from the Quick Menu over a game) touches `overlayCloseRunningApp`; step 2 changes only `backgroundHas`, so the two rebase cleanly.
- Open PRs: the SYNC54 stack (#110-#113) adds about 520 lines to `NanoMenuPS3Menu.cpp` and changes `Capabilities.cpp:137` (#96's accelerometer rule); expect line moves, not conflicts in logic. #96 (IIO-ACCEL) is unrelated to the slide rows.

## Risks

- **Hiding the Network column** shifts category indexes. Code that stores a category index (`mPs3QuickCatIdx`, the return-place props, `mPs3CatItemSel`) is filled after `buildPs3Cats`, from what was pushed; the host test below walks every theme to confirm.
- **A user who set Quick Resume or Keep Running on Linux** loses nothing visible: the rows were inert or harmful.
- **New Cap ordering.** `test_registries.py` requires kRules in Cap order and every platform to answer; appending before `Count` keeps it.
- **Android regression.** Every gate is `has()` of a Cap the firmware answers true for; the firmware build's rows are unchanged. A firmware host run of the same row tests proves it.

## Testing

### Host

- `nano/platform/linux/tests/capabilities_test.cpp` (via `platform.mk`): `AppOrientation` is false on Linux; `QuickResume`, `KeepRunning`, `WebBrowser` false without their markers, true with them.
- `tools/nano-tree/tests/test_registries.py` (`tests/run.sh nano`): the new Cap is answered by firmware, Linux and host, in order.
- `nano/test/host/headless/tests/host_platform_test.cpp` (or a new `rows_caps_test.cpp` in `check-headless-0`), with the fake capabilities: with each Cap false, the Quick Menu > Device level has no "Quick Resume", Game Settings has none, Quick Menu > Display over a game has no "Screen Orientation", an app's options have neither "Screen Orientation" nor "Keep Running in Background", Settings has no "Slide Behaviour" with `SlideSwitch` false, and the categories built have no "Network"; with every Cap true, each is back and the category list equals today's.
- Same test: with `QuickResume` false, a RetroArch launch leaves `qr_prepared` unset, a home start with `qr_prepared=1` clears it and launches nothing, and `prepareShutdown` does not re-arm.
- `nano/test/host/scenarios/launch_game.jsonl`: extend with a home restart after the game; the home stays at the XMB (no "Quick Resuming...").
- `make -C nano/test/host check-unit-0 check-headless-0` and `tests/run.sh cxx` pass.

### Device (RG ARC-D / ARC-S)

1. Settings > Game Settings: no Quick Resume row.
2. Over a RetroArch game, Quick Menu > Device: no Quick Resume row. Quick Menu > Display: Screen Brightness only (plus External Display where docked).
3. The Applications view, an app's options: no Keep Running in Background, no Screen Orientation.
4. The home has no Network column; Theme Settings > Home Categories does not list Network.
5. Settings: no Slide Behaviour submenu on ARC-D and ARC-S.
6. Launch a RetroArch game, quit it with its menu's Quit or the exit hotkey: the home comes back at once, with no "Quick Resuming..." splash, and the game does not start again.
7. On a card that was used on a linux-next image before this change, boot once: the home does not resume a game.

## Acceptance criteria

- [ ] `mQuickResumeEnabled` includes `has(Cap::QuickResume)`; `prepareShutdown` reads the flag, not the key.
- [ ] Quick Resume, Keep Running, both Screen Orientation rows, Internet Browser, Internet Search and Slide Behaviour are each gated as described, and nowhere else changed.
- [ ] `Cap::AppOrientation` exists in all three platforms and the B.9 table; `test_registries.py` passes.
- [ ] A platform-emptied data category is not pushed and not listed in Home Categories.
- [ ] Host tests above pass in `tests/run.sh cxx` and `tests/run.sh nano`; the firmware-side row list is unchanged.
- [ ] Device checks 1 to 7 pass on an ARC-D and an ARC-S.
- [ ] FEATURE-GAPS, PARITY, DECISIONS and the stale comment are updated.

## Success criteria

- On a Linux device, every row the user can pick does something.
- Quitting a RetroArch game always returns to the home.
- Android's menus are unchanged.

## Open questions

1. **Internet Browser and Internet Search on Linux.** Options: hide both (this doc); ship a small browser package and set the `web-browser` marker; make Internet Search search the local library (Nano's own search) instead of the web. Default: hide. Recommendation: hide for v1; a browser is a large package and a controller-driven browser on a 640x480 panel is a poor fit, and the library already has Search Games.
2. **Keep Running in Background on Linux.** Options: never (change the rule to `never()` with a reason); keep the `keep-running` marker rule so a later KEEPRUN package can turn it on (DECISIONS OQ-LEASES). Default: hidden, marker rule kept. Recommendation: keep the marker rule; with one game at a time on 1 GB to 2 GB of RAM it may never be worth it, but the rule costs nothing.
3. **Per-app Screen Orientation over a game.** Options: hide (this doc); wire it to each emulator's own rotation key per game. Default: hide. Recommendation: hide, since CU-W40-D2-7 already settles games' orientation in their own settings.
4. **Quick Resume until item 7.** Options: hidden until item 7 (this doc); leave the rows and fix only the relaunch. Default: hidden. Recommendation: hidden, since the rows promise a save the image cannot make yet.
