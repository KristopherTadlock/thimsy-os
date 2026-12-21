# Linux: rows show only where their backend is in the image
> Part of the Linux parity plan of 2026-12-20 (plan item 6 of 20). Implemented in this PR (CU-ROWS, PA-232).

## Problem

Several rows show on Linux whether or not the image has anything behind them. On Android each of them works. On a Linux image without the backend the user picks one and nothing happens, or sees "No browser is installed." The owner has chosen to build each backend (plan items 7, 18, 19 and 20), so these rows are not to be hidden for good: each must show exactly when its backend is in the image, and not before.

| Row | Where | Backend (plan item) | What happens on Linux today |
|---|---|---|---|
| Quick Resume (Game Settings switch) | `kGameSettingsCh`, `NanoMenuPS3Data.h:89`; bound at `NanoMenuPS3Menu.cpp:10192` | Quick Resume for RetroArch games (7) | toggles `persist.gammaos.nano.quick_resume`; nothing saves or resumes |
| Quick Resume (Quick Menu > Device) | `buildQuickDeviceSubmenu`, `NanoMenuPS3Menu.cpp:2118`, pushed with no gate | 7 | same |
| Keep Running in Background (app options) | `addKeepAlive`, `NanoMenuPS3Menu.cpp:13722-13735`, called at `:13897` and `:13922` | Keep Running in Background (19) | writes `persist.gammaos.nano.background_pkgs`; no Linux code keeps a game alive behind the home (`NanoBackHold.h:74`: "never yet on Linux") |
| Screen Orientation over a game (Quick Menu > Display) | `buildQuickDisplaySubmenu`, `NanoMenuPS3Menu.cpp:2102` (shown whenever `quickAppBehind()`) | Per-app Screen Orientation (20) | `appOrientSet` writes `/data/system/nano_app_orient.json` and `sys.gammaos.nano.force_orientation` (`NanoMenuOverlay.cpp:3446`, `:4545`); nothing under `linux/` or `nano/platform/linux/` reads either |
| Screen Orientation (an app's options) | `NanoMenuPS3Menu.cpp:13874-13893` | 20 | same |
| Internet Browser, Internet Search (Network column) | `kNetworkItems`, `NanoMenuPS3Data.h:610-611` | Web browser, WPE WebKit with Cog (18) | `launchUrl` (`NanoMenuPS3Menu.cpp:6353`) calls `ensureBrowserList` (`NanoMenuState.cpp:573`), which reads `/data/system/nano_browsers.txt`, an Android framework file; the list is empty and the user sees "No browser is installed." Default Browser (`:612`) is already hidden: its binding `persist.gammaos.nano.browser_pkg` is unsupported on Linux (`platform/linux/Settings.cpp:64`) |
| Show Clock On Slide, Parallax, Parallax Strength, Parallax Direction (Slide Behaviour) | `kSlideCh`, `NanoMenuPS3Data.h:369-385` | none: a slide switch is hardware | the submenu opens on devices with no slide, because `themeSettingRowVisible` hides "Slide Behaviour" only on `ro.gammaos.nano.no_slide` (`NanoMenuPS3Menu.cpp:923`), which nothing on Linux sets. Its `rotate.*` rows are already hidden (unsupported keys); the clock and parallax rows are Nano preferences, so they show |

The capabilities that should decide this exist but are never asked. `Cap::WebBrowser`, `Cap::QuickResume` and `Cap::KeepRunning` are defined (`nano/NanoPlatform.h:699`, `:717`, `:719`) and have Linux marker rules (`nano/platform/linux/Capabilities.cpp:148` `marker("web-browser")`, `:166` `marker("quick-resume")`, `:168` `marker("keep-running")`), but no Nano code calls `has()` on them (grep over `nano/*.cpp`, `nano/*.h`). A marker is a file in `/usr/share/thimsy/features/` that the backend's package installs (`Capabilities.cpp:326-330`, `markerPath`). The firmware answers true for all three (`platform/firmware/Capabilities.cpp:84`, `:102`, `:104`). Per-app orientation has no Cap at all.

The stray Quick Resume relaunch that this doc first described (the home's boot resume relaunching the last RetroArch game after a normal exit, because nothing on Linux clears `qr_prepared`) now belongs to plan item 7, which builds Quick Resume and fixes that path with it. This item only gates the rows.

Two review details are off: the review's row on the PSP clock says `ro.thimsy.device.slide` is not derived yet (`Capabilities.cpp:98-100`). It is: `libthimsy/tools/thimsy-prop.cpp:297` writes it for a `slide` block, and that comment in `Capabilities.cpp` is stale. The review's line numbers for the three Caps in NanoPlatform.h are right as a set (702 is CpuQuickMenu, 717 QuickResume, 719 KeepRunning).

## Goal

Each row above shows on a Linux image exactly when its backend is in that image (its package installed the marker), shows on Android exactly as today, and Slide Behaviour shows only on a device with a slide switch.

## Scope

- Nano shared code: ask `Cap::QuickResume`, `Cap::KeepRunning` and `Cap::WebBrowser` where their rows and entry points are, and `Cap::SlideSwitch` for Slide Behaviour.
- One new capability, `Cap::AppOrientation`, for the per-app Screen Orientation rows, with a marker rule that plan item 20's package satisfies.
- Hide the Network column on an image whose platform leaves it no row (an image without the browser).
- Docs and registry tables.

## Not in scope

- Building any backend or installing any marker: Quick Resume is plan item 7, the browser 18, Keep Running 19, per-app orientation 20. Each of those PRs installs its marker and updates its Cap's owner text.
- Quick Resume's stale-prime and relaunch fix: plan item 7. (`mQuickResumeEnabled`'s gate and `prepareShutdown`'s re-arm moved into this item at review: without `Cap::QuickResume` the hidden switch must not stay on, CU-ROWS-2.)
- Default Browser's row: stays hidden by its unsupported binding; whether it shows with one browser is item 18's.
- Slide handling in padd for a future slide device (`Cap::SlideSwitch`'s rule says "padd acts on it", and padd has no slide code). The owner's rule is to assume the ARC has no slide switch; a hardware probe is a later follow-up. Noted in FEATURE-GAPS only.
- Other Caps that gate nothing (TypecRole, Bfi, UsbDebugging and the rest): plan items 12 to 15.
- ES-DE's own menus, which do not list these rows.

## Proposed fix

All changes are in shared Nano files plus the platform tables. The firmware answers true for every Cap used here, so Android builds the same rows as before.

1. **Quick Resume rows.** `buildQuickDeviceSubmenu` pushes the Quick Resume row only when `has(Cap::QuickResume)`. `ps3FeatureRowAvailable` (`NanoMenuPS3Menu.cpp:965`) answers `has(Cap::QuickResume)` for "Quick Resume", which hides the Game Settings row through `buildDataSubmenu`'s existing `ps3DataRowAvailable` check. The R1 toggle in `NanoMenuInput.cpp:4423-4427` does nothing when the Cap is false. Nothing else about Quick Resume changes here.
2. **Keep Running in Background.** `addKeepAlive` returns at once when `!has(Cap::KeepRunning)`. `backgroundHas` (`NanoMenuPS3Menu.cpp:13569`) returns false then, so a stale `background_pkgs` from a card that came from Android never makes `overlayCloseRunningApp` (`NanoMenuOverlay.cpp:2152`, `:2163`) or the other readers (`:1771`, `:2398`, `:3962`) leave a game running on an image that cannot keep one. With item 19's marker both behave as on Android.
3. **Per-app Screen Orientation.** Add `Cap::AppOrientation` ("the system turns an app's output to the orientation Nano picks for it"):
   - `NanoPlatform.h`: new enum value, appended before `Count`.
   - firmware `Capabilities.cpp`: true (WindowManagerService reads `force_orientation`).
   - Linux `Capabilities.cpp` kRules, in Cap order: `marker("app-orientation")`, owner text "ORIENT: per-app output rotation (plan item 20)". Item 20's package installs the marker.
   - host `FakeCapabilities.cpp`: its name.
   - `docs/linux/IMPLEMENTATION.md` B.9 table: the row.
   - `buildQuickDisplaySubmenu` (`:2102`) and the app options block (`:13878`) offer the row only with the Cap; `ps3QaOpensSubmenu` is unchanged.
   - `appOrientSet` and `orientationTick` are unchanged: they keep writing the shared file and key, which item 20's backend reads.
4. **Internet Browser and Internet Search.** `ps3FeatureRowAvailable` answers `has(Cap::WebBrowser)` for "Internet Browser", "Internet Search" and "Default Browser" (the last stays hidden on Linux by its binding regardless). `launchUrl` returns at once without the Cap (a guard for any other caller; today it has only the three in `NanoMenuPS3Menu.cpp:6418-6445`). How the browser is listed and started on Linux (`ensureBrowserList`) is item 18's.
5. **An empty Network column.** On an image without the browser all three rows are gone, and the Network column would be empty. In `buildPs3Cats` (`NanoMenuPS3Menu.cpp:1755-1792`), a static data category whose rows were all removed by the platform checks (`ps3DataRowAvailable`, `ps3BindingSupported`, `ps3DataSubmenuEmpty`), not by the user's Home Categories choices, is not pushed. Today only Network can end up so. `buildCatOrderList` (`:5546`) leaves that category out too, so the user is not offered a toggle for a column that cannot show. The stored `mCatOrder` keeps its entry, so the column comes back in its old place on an image with the browser. The rule is needed until item 18 lands and on any image that leaves the browser out; if every image ships it, the rule never fires and costs nothing.
6. **Slide Behaviour.** `themeSettingRowVisible` (`NanoMenuPS3Menu.cpp:923`): `is("Slide Behaviour")` returns `!no_slide && has(Cap::SlideSwitch)`. On Android the Cap is true, so `no_slide` decides as today. On Linux it follows device.json's `slide` block and padd's marker (`Capabilities.cpp:138`); the ARC's device files have no `slide` block, so the submenu is hidden there. This is preferred over setting `ro.gammaos.nano.no_slide` from thimsy-prop, because the Cap already says the same thing and needs no new property.
7. **Docs.**
   - `nano/platform/linux/Capabilities.cpp:98-100`: drop "until that lands they are unset".
   - `docs/linux/FEATURE-GAPS.md`: S-27 "Rows follow their Caps" done; Q-10, the Keep Running and the orientation rows point at items 7, 19 and 20; the browser row at item 18.
   - `docs/linux/PARITY.md`: the matching rows say "Shown with the backend (item N)".
   - `docs/linux/DECISIONS.md`: entries for the new Cap and its marker, the Network column rule and the Slide Behaviour gate.

## Dependencies

- Plan items 7 (Quick Resume for RetroArch games), 18 (Web browser, WPE WebKit and Cog), 19 (Keep Running in Background) and 20 (Per-app Screen Orientation) each install the marker that makes their rows show. This item can land before or after any of them. Before: the rows hide until the backend lands. After: the backend's rows already show (they show today), and this item only hides them on images built without that package.
- Plan item 4 (Launch games and apps from the Quick Menu over a game) touches `overlayCloseRunningApp`; step 2 changes only `backgroundHas`, so the two rebase cleanly.
- Open PRs: the SYNC54 stack (#110-#113) adds about 520 lines to `NanoMenuPS3Menu.cpp` and changes `Capabilities.cpp:137` (#96's accelerometer rule); expect line moves, not conflicts in logic. #96 (IIO-ACCEL) is unrelated to the slide rows.

## Risks

- **Hiding the Network column** shifts category indexes. Code that stores a category index (`mPs3QuickCatIdx`, the return-place props, `mPs3CatItemSel`) is filled after `buildPs3Cats`, from what was pushed; the host test below walks every theme to confirm.
- **A marker installed without a working backend** shows rows that do nothing. Each backend PR installs its marker in the same package as the code, and its own tests cover the rows.
- **New Cap ordering.** `test_registries.py` requires kRules in Cap order and every platform to answer; appending before `Count` keeps it.
- **Android regression.** Every gate is `has()` of a Cap the firmware answers true for; the firmware build's rows are unchanged. A firmware host run of the same row tests proves it.

## Testing

### Host

- `nano/platform/linux/tests/capabilities_test.cpp` (via `platform.mk`): `AppOrientation`, `QuickResume`, `KeepRunning` and `WebBrowser` are false without their markers and true with them (`THIMSY_FEATURES_DIR` pointed at a temp folder).
- `tools/nano-tree/tests/test_registries.py` (`tests/run.sh nano`): the new Cap is answered by firmware, Linux and host, in order, and its owner text names item 20.
- `nano/test/unit/menu_rows_caps_test.cpp` (`check-unit-0`, and ctest in CI's Nano CMake build), as built: the decisions are `nano/NanoMenuRowRules.h`'s (header only, plain C++, as `NanoMenuSysRules.h` for MENU-A), and the menus fill its `RowCaps` from the platform (`NanoMenu::platformRowCaps`, cached in `mRowCaps` at construction). The test covers each Cap false hiding only its own rows and all true showing every row (the firmware's answers), Quick Resume's stored switch ignored without the Cap, `backgroundHas` false for a listed app without `KeepRunning`, Network platform-empty only when every row is gone and Game, music, photo and video never, an unlisted category not counted as a visible column, and the Home Categories reorder stepping over an unlisted category both ways and stopping at either end. `tests/unit/test_rows_caps.py` holds the wiring: every call site asks the rules and none asks the five Caps itself.
- `nano/test/host/headless/tests/fake_settings_test.cpp` (`RowCapsFrom`, `check-headless-0`), as built: `menurows::rowCapsFrom`, which `platformRowCaps` uses, read from the host's fake capabilities with each of the five Caps false clears only its own field (and the stored Quick Resume switch, the browser row and `backgroundKept` follow), and from the firmware's capabilities shows every row.
- Planned, not built: `nano/test/host/headless/tests/host_platform_test.cpp` (or a new `rows_caps_test.cpp` in `check-headless-0`), with the fake capabilities: with each Cap false, the Quick Menu > Device level has no "Quick Resume", Game Settings has none, Quick Menu > Display over a game has no "Screen Orientation", an app's options have neither "Screen Orientation" nor "Keep Running in Background", Settings has no "Slide Behaviour" with `SlideSwitch` false, and the categories built have no "Network"; with each Cap true, its rows are back, and with all true the category list equals today's. With `KeepRunning` false and `background_pkgs` set, closing a game from the overlay stops it.
- `make -C nano/test/host check-unit-0 check-headless-0` and `tests/run.sh cxx` pass.

### Device (RG ARC-D / ARC-S)

On an image built without items 7, 18, 19 and 20:

1. Settings > Game Settings: no Quick Resume row.
2. Over a RetroArch game, Quick Menu > Device: no Quick Resume row. Quick Menu > Display: Screen Brightness only (plus External Display where docked).
3. The Applications view, an app's options: no Keep Running in Background, no Screen Orientation.
4. The home has no Network column; Theme Settings > Home Categories does not list Network.
5. Settings: no Slide Behaviour submenu on ARC-D and ARC-S.

On an image built with each backend (repeat as each of items 7, 18, 19 and 20 lands):

6. The rows for that backend are back where checks 1 to 4 looked, and each does what it does on Android.
7. With the browser image, the Network column is back in the place it had before.

## Acceptance criteria

- [ ] Quick Resume, Keep Running, both Screen Orientation rows, Internet Browser, Internet Search and Slide Behaviour are each gated on their Cap as described, and nowhere else changed.
- [ ] `Cap::AppOrientation` exists in all three platforms with Linux's `marker("app-orientation")` rule and the B.9 row; `test_registries.py` passes.
- [ ] A platform-emptied data category is not pushed and not listed in Home Categories.
- [ ] Host tests above pass in `tests/run.sh cxx` and `tests/run.sh nano`; the firmware-side row list is unchanged.
- [ ] Device checks 1 to 5 pass on an ARC-D and an ARC-S; checks 6 and 7 pass as each backend lands.
- [ ] FEATURE-GAPS, PARITY, DECISIONS and the stale comment are updated.

## Success criteria

- On a Linux device, every row the user can pick does something, and every feature the image has shows its row.
- Android's menus are unchanged.

## Settled (owner, 2026-12-20)

1. Internet Browser and Internet Search: a browser ships (WPE WebKit with Cog, plan item 18; Android uses Fulguris on low-memory devices and Brave otherwise, and Fulguris has no Linux build). The rows show only on images that have it, through `Cap::WebBrowser` and the marker the browser package installs.
2. Keep Running in Background: built (plan item 19). The row reads `Cap::KeepRunning`; item 19 installs `keep-running`.
3. Per-app Screen Orientation: built (plan item 20, rotate the output per app). The rows read the new `Cap::AppOrientation`; item 20 installs `app-orientation`.
4. Quick Resume: built in one go (plan item 7), with no hide step; the stale-relaunch fix moves to item 7. This item only makes the rows follow `Cap::QuickResume`.
5. Slide Behaviour: the ARC is assumed to have no slide switch, so the submenu is hidden there by `Cap::SlideSwitch`; a hardware probe is a later follow-up.

None open.
