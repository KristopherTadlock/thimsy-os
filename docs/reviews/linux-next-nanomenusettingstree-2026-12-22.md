# Adversarial review: `nano/NanoMenuSettingsTree.cpp`

Reviewed at queue base `373eaef6` (1,399 lines; 223 builder rows: 36
categories, 79 toggles, 84 free-text, 12 list, 7 info, 3 action, 2
screen). Byte-identical blob (`fd4a58ad2262`) at current linux-next
`975da983` and on PR #164 (`af0ddc04`, doesn't touch it), so every
finding stands at tip. Review only — no fixes. Static review; no code
executed, no device run. Deduped against the NanoMenuSettings and
PS3Menu reviews; extensions marked.

## Architecture verdict

`[core]` (`nano/build/sources.txt:44`, zero `#ifdef`) and mostly
seam-clean: reads/writes through `nanoplat::Settings` (`:1091-1147`),
visibility through `settingSupported` + Caps (`:811-839`),
radio/factory-reset through `platform/seams/{Radios,FactoryReset}.h`,
row value semantics extracted to host-testable `NanoSettingRows.h`.
But the 609-line tree definition (`:201-809`) is an Android catalog
(`persist.gammaos.*`, `ui_night_mode`, `adb_enabled`, Dual-Stack
packages, IME pin, QS tiles, Widevine L3, Unisoc/Allwinner HDMI,
LineageOS/baseband About rows) kept off Linux only by each platform's
`supports()` table — there is no per-row capability or value-semantics
declaration in the tree itself, which is how finding 2 happens. The
same keys are defined a second time as PS3 bindings (79 shared keys;
option value sets all match, defaults differ on exactly 3). Toggle
side effects are scattered by key-string comparison here (`:1206-1245`)
vs label dispatch there, so a row added to one front-end silently
lacks its effect in the other. One seam leak: the Parallax
recomposition (`:1107-1133`) uses raw `property_get`/`property_set`
in shared code. No compiled test links this TU (Tests below).

## High

1. **Factory Reset is a single unconfirmed Select.** Row `:779`,
   handler `:1334-1335`: `nanoseam::factoryreset::request()`
   immediately — no confirmation, no credential, no feedback. On
   Linux the session marks the data partition and reboots into a wipe
   (`platform/seams/FactoryReset.h:23-24`); on firmware it writes
   `sys.gammaos.nano.factory_reset=1` whose consumer is unverified
   (the seam's `restoreDefaultsErases()` is false there precisely
   because that path was never Cube-checked) — so firmware is either
   unconfirmed erase or a facade, and this file can't tell which. The
   PS3 equivalent (Restore Default Settings) requires a Yes/No dialog
   (`NanoMenuPS3Menu.cpp:6862-6869`). Reset Options opens with the
   cursor on Reset Wi-Fi & Bluetooth, so Down+Select — or one
   mis-aimed Select by anyone holding the pad — erases user data.
   Route it through the same confirm dialog.

2. **Synchronous, unbounded shell/file I/O on the input+render thread
   for every commit.** Toggle/list/text (`:1225`, `:1262`, `:1277`)
   call `writeSettingValue` inline from the input handlers, which run
   in `pollInput()` on the render loop. Firmware: 20 rows are
   `kGlobal/kSecure/kSystem`, and `platform/firmware/Settings.cpp`
   runs `system("settings put …")` — fork+exec, no timeout; a hung
   settings provider freezes input and rendering indefinitely.
   Screen Orientation recurses into a second `settings put`.
   Airplane Mode does the synchronous put *before* the correctly
   threaded radio work. Held L/R repeats the whole thing per repeat.
   Linux: every `persist.*` write is a whole-file read-modify-write
   of `persist.props` under an unbounded `flock` with
   temp+fsync(file)+fsync(dir) on the UI thread; gamepad rows pay it
   twice (value + `config_version` bump). Wireless Debugging can
   additionally block ~2 s in `adbWifiRefused`'s live Wi-Fi look
   before the write. The codebase knows this rule — reads, airplane
   radios, reset-radios, and time-format are all threaded; the commit
   path is the exception.

## Medium-high

3. **Dark Theme toggle has inverted/broken value semantics
   (firmware).** Row `:254-255`: `kSecure ui_night_mode`, default
   `"2"`, as a `kToggle`. `settingrows::toggleValues/toggleIsOn`
   special-case only `time_12_24` and `stay_on_while_plugged_in`;
   everything else is `1/0` or `true/false` by default string. `"2"`
   is neither, so the row writes `1`/`0` and reads on only for
   `"1"`/`"true"`. Android's values are `1`=night-no, `2`=night-yes,
   `0`=auto — as the PS3 binding correctly encodes (`"1:Off,2:On"`,
   `NanoMenuPS3Menu.cpp:10450`). Stored `2` (dark on, also the tree's
   own default) displays **Off**; pressing writes `1` (dark off) and
   displays **On**; next press writes `0` (auto). The row can never
   write `2`, its pill is inverted for the two real values, and
   unlike the PS3 path it never runs `cmd uimode night …`, so even
   the stored value wouldn't reconfigure running apps. Hidden on
   Linux; on firmware a fully inverted facade. This is the only
   toggle besides `time_12_24` with a non-`0/1/true/false` default —
   the class is otherwise clean. Fix: special-case `ui_night_mode`
   in `settingrows`, or make it a two-entry list row.

4. **Value-refresh thread: no generation, stale overwrites,
   plain-bool race, lifetime.** `startSettingsValueRefresh`
   (`:1153-1173`) detaches a thread per navigation (open/push/pop),
   capturing `this`, with no generation, coalescing, or cancellation.
   It copies all ~223 nodes (7 strings each, ~500–700 allocations) on
   the UI thread, then the lambda capture copies the vector again —
   to read only the visible page's ~13 rows. Failures:
   - **Optimistic-write clobber:** toggle a row before the refresh
     reads it (firmware: one `settings get` shell-out per provider
     row, so Developer Options takes seconds) and the refresh
     publishes the pre-toggle value over the cache entry the toggle
     just set; the pill flips back and the next press re-writes the
     same direction — a dead press. Same for list/text. Two
     refreshes for the same page can publish out of order.
   - **Data race:** the worker writes plain `bool
     mSettingsValuesDirty` (`:1170`) while the UI thread writes it
     (`:860/875/895`); the flag is otherwise write-only (read
     nowhere), so nothing blocks input on stale values.
   - **Lifetime:** `~NanoMenu` runs on every app hand-off and does
     not join or cancel this thread; a refresh still in its shell-out
     loop writes `mSettingsValueCache`/mutex into a
     destroying/destroyed object. `std::thread` construction failure
     under rapid navigation throws uncaught in the input handler.
   - Index-keyed cache entries survive External Controllers row
     rebuilds at the same indices (those rows are `kNone` and
     skipped, but their indices alias whatever was cached there).

5. **Apply path acts on the cache, not the store — and never checks
   the write** *(extension of PS3Menu M-H3/M-L12)*.
   `settingsToggleValue`/`settingsCycleListValue`/
   `settingsSetTextValue` (`:1199-1283`) compute the new value from
   `getSettingsCachedValue` — the previous visit's cache or the row
   default until a refresh lands, never invalidated when the PS3
   menus, framework, or another Nano process change the same key.
   The PS3 path re-reads fresh at commit; the tree does not. Trigger:
   Airplane Mode actually on + cache default `0` → press writes `1`
   again and calls `airplaneModeApply(true)` — user intended off,
   radios stay off, UI now agrees with the wrong state. The debug
   credential gate likewise receives the wrong `oldVal`.
   Compounding it, `writeSettingValue` (`:1096-1099`) returns `void`
   and discards the platform's success bool; firmware `write()`
   returns true unconditionally while ignoring
   `system()`/`property_set` failure. Cache and side effects are
   unconditional — airplane radios cycle, ROM rescan fires, locale
   rebuilds, developer-option note applies — even if the store
   refused. Tree instance of the filed >91-char loss: 84 `kText`
   rows include `gp_devices`, `gp_remap_btn/axis`, `gp_combo_map`,
   `ds_pkgs`, `lg_callers/targets`, `qs_blacklist`; the OSK allows
   256 bytes, property values cap at 91, so a long value shows saved
   in cache and silently reverts on refresh/reboot. Only action rows
   re-check availability at select time (`:1328`); toggle/list/text
   don't re-check `settingSupported`, so a cap withdrawn after the
   visible list was built is still actuated.

## Medium

6. **List cycling destroys valid out-of-list current values.**
   `settingsCycleListValue` (`:1254-1261`): no option match →
   `curIdx=-1`, so Right/Select jumps to option 0 and Left to the
   last. Real cases: `persist.sys.locale=en-GB` (any locale outside
   the 21 offered) → one Right rewrites language to `en-US`, Left to
   `nb-NO`; `screen_off_timeout=2147483647` → `15000`;
   `font_scale=1.3` vs option `1.30`, animation scales stored `1` vs
   `1.0` → reset to first entry; `display_mode=dual` where Dual is
   cap-filtered out of `settingsListOptions` (`:1136-1143`) cycles
   straight to `docked`. Render shows the raw value, so the user
   gets no warning the next press is a reset rather than a step.

7. **84 free-text rows: no validation, length, or charset — into
   privileged consumers.** `settingsSetTextValue` (`:1274-1283`)
   writes the OSK string verbatim; empty is allowed (the PS3 `@text`
   path refuses blank), so blanking `gp_devices`,
   `shader_custom_preset`, or `fan_mode` is one confirm. Rows include
   device paths (`gp_devices`, `gp_ff_device`), package lists
   (`ds_pkgs`, `secondary_home`, launch-guard callers/targets),
   enum-as-text (`fan_mode`, `performance_mode`, `rgb_effect`,
   `shader_type`, BFI preset/pattern), and raw numerics
   (`vsync_period_ns`, `bg_process_limit`, shader/BFI floats)
   consumers `atoi`/`atof` to 0/garbage. Linux consumers mostly
   clamp safely (checked); firmware consumers (SurfaceFlinger,
   gammapad, vendor daemons) are outside this tree. Concrete
   in-tree cases: `qs_blacklist` edits only the base key while the
   reader concatenates base + `_0.._4`, so the row neither shows the
   effective list nor can clear chunk-hidden tiles (and a realistic
   list exceeds 91 bytes, hitting finding 5); `rgb_effect` lacks the
   PS3 chooser's coupling writes, so typing an effect while control
   is `off` does nothing.

8. **Parallax recomposition bypasses the platform seam, with
   UB-prone parsing.** `writeSettingValue:1107-1132` is the one place
   `[core]` code calls `property_get/set` directly, writing
   `persist.gammaos.nano.pspclock.tilt.cal` — a key absent from
   Linux's allowlist — on prefix match of any key starting
   `persist.gammaos.nano.pspclock.parallax` (including
   `…parallaxXYZ`), after any successful write by any caller. It
   reads the three inputs raw, ignoring encoding/cap. `atoi` on
   up-to-91-digit stored values and `sscanf %d` for `rot` are
   overflow-UB on untrusted stored text; the on-check
   `pv[0]=='1'||'t'||'o'` reads stored `"off"` as **on**.
   `property_set` result unchecked. `applyTimeFormat` (from `:1224`)
   similarly direct-`property_set`s a key not in Linux's table. The
   Linux allowlist is therefore not a complete trust boundary for
   writes originating in this file.

9. **Legacy page renders at 60 fps forever, re-parsing list options
   every frame.** The idle-skip/settled logic requires `mPs3Xmb`,
   and `mXmbMode` forces 16.7 ms frames, so the legacy settings page
   redraws at full rate indefinitely over a full `renderXmb()`
   underneath the 92%-alpha modal. Per frame (~13 visible rows):
   breadcrumb build + `trDyn` per level, per-row cached-value mutex
   + string copy, and for every visible list row
   `parseListOptions(settingsListOptions(node))` — Display page
   3 lists/17 options, Language 21 options → ~34–42 string
   constructions + vector + three cap queries per frame (~2,000+/s)
   for data that changes only on navigation.

10. **External Controllers page goes stale while shown.**
    `settingsExtPadsTick` (`:1045-1069`) rebuilds only when the
    controller *list* changed. The Merge Controllers pill comes from
    the value cache, refreshed only on navigation — toggle merge in
    the PS3 menus while this page is open and the pill stays wrong
    indefinitely, despite the comment at `:924-926` claiming "the
    toggle changed shows". An open Player Number page likewise keeps
    a stale offered range (starts at 1 vs 2) when merge state
    changes. Sibling: `settingsExtPadAssign` (`:1030-1039`) closes
    the picker and returns to the list even when `assign()` refused,
    presenting a completed assignment that didn't happen.

## Medium-low / low

11. **Wi-Fi/Bluetooth screen rows are ungated.** `settingsHintAvailable`
    (`:820-824`) gates only `apps_info`; `kScreen` rows (`wifi`,
    `bt`) always show — there is no Wi-Fi/Bluetooth cap at all. On a
    Bluetooth-less device Connected Devices > Bluetooth still opens
    the legacy BT screen and scans. Shader categories are decided
    once at `buildSettingsTree()` (`:386-387`), unlike every other
    cap re-evaluated per `getChildren` — a cap appearing after
    startup never shows until restart, and a visible list never
    refreshes while sitting in a category (External Controllers
    tick excepted).
12. **Firmware `supports()` = always true ⇒ dead/vendor rows on every
    Android device.** Fan Mode on fanless units, RGB LED on LED-less,
    BFI, Dual-Stack, IME pin, both Unisoc **and** Allwinner HDMI
    toggles (`:532-535`) all render and accept writes nothing
    consumes. Encoding divergences vs PS3: `rgb.scale_with_brightness`
    tree default `false` vs PS3/Linux default on — unset shows Off
    here, On there, first press is a no-op encoding change;
    `split_brightness`, `rgb.fade.enable`, `rgb.sample.pre_fx`,
    `rgb.split` write `true/false` where PS3 writes `0/1`, and
    `split_brightness`'s other consumer reads `property_get_int32`,
    for which `"true"` is 0. `fan_mode` tree default `""` vs PS3
    `auto`, free-text here vs 4-choice list there.
13. **USB MTP action: no state, no way back, dead branch.**
    `usb_charge` is handled and cap-gated (`:815`, `:1338-1339`) but
    no row is ever built for it, so once File Transfer is on this
    tree offers no charge-only return and no indication MTP is
    active; repeated presses re-issue `setUsbMode("mtp")`. Storage
    exposure to a connected computer persists until unplug/reboot,
    invisibly. Reset actions likewise give no result feedback;
    `reset_wifi_bt` only power-cycles the radios (no forget) and
    pressing it twice queues two cycles.
14. **External Controllers: untrusted device name as translated,
    untruncated label.** Made rows carry the controller's name as
    `label`, rendered through `trDyn(node.label)` and into the
    breadcrumb: a pad named e.g. `Factory Reset` is translated/
    spoofed as UI chrome, and labels aren't truncated (values are),
    so a long name overdraws the Player value/arrow. `ownValue` rows
    bypass `settingSupported` entirely (`:830`) — currently only
    ext-pad rows, but the bypass is by flag, not by id.
15. Cursor amnesia: push and pop both reset selection/scroll to 0
    (`:873-874`, `:890-894`), except the ext-pads picker return —
    backing out of a deep Thimsy subcategory loses your place in a
    ~20-row parent list every time. Text-edit callback
    (`:1312-1317`) trusts mutable `mSettingsEditNodeIdx` without the
    key check the debug-gate callback does (`:1215-1217`); inert
    today because builder indices never move. `apps_info` is a
    non-actionable hint that doesn't open the Android Settings it
    names. Header comment (`:7-13`) is stale ("built once at
    startup", "future translation layer" — `trDyn` is live).

## Tests

No test executes this TU's logic; green CI is compile/link plus
substring pins. Headless scenarios boot real Nano (so
`buildSettingsTree()` runs) but no scenario enables the legacy tree —
it is never opened, zero assertions on the built tree.
`NanoSettingRows_test.cpp` (7 tests) executes the extracted header
only. `fake_settings_test.cpp` explicitly excludes the Parallax
recomposition, which is untested anywhere. Linux settings-table tests
never cross-check tree rows' keys/defaults. The rest is source-text:
`test_settings_airplane.py` order pins (would pass if the helper were
dead code reachable only from the pinned line);
`test_wifi_password.py:204` reads the **patch copy**, not `nano/`, and
no CI step checks patch↔`nano/` freshness, so a Linux-side regression
with a stale patch stays green; `test_controls_linux.py` regex pins;
`test_nano_ratchets.py` ceilings/literal-presence (nothing about
reachability, defaults, or shown-filtering); one-row regexes in
`test_nano_rescue.py`/`test_dolphin_wii.py`; `shellgate_test.cpp`
cites `SettingsTree` lines for commands that no longer exist in the
TU — dead shapes kept alive in the "audited" list. Navigation,
filtering, breadcrumb, `parseListOptions`, toggle/list/text commits,
ext-pads lifecycle, refresh threading, and all 223 rows'
id/key/default/options consistency have no executable coverage
(manually verified clean at this base: no duplicate ids or
(source,key), category balance, every list default ∈ its options —
but nothing guards it). Compile coverage is real on Linux/headless;
the Soong build is not in CI, so firmware-only compile breakage here
would not be caught. i18n: builder labels are plain strings translated
later via `trDyn(node.label)`, invisible to `i18n_check.py` — and
"External Controllers" is already missing from every
`nano/ps3xmb/i18n/*.json`, shipping English in all locales; any
future legacy-only label does the same silently. Latent silent-skip
surface in the pin tests (none triggered in current CI).

## Checked and cleared

Builder integrity: category balance, no duplicate ids/keys
(script-checked), every list default among its options,
`endCategory` underflow guarded, all `SettingNode` fields initialized
on every builder path and by `settingsExtPadsNode`. Navigation
bounds: Select/Left/Right validate visible and node indices, Up/Down
clamp without wrap, nav depth bounded by tree depth + one picker
level, breadcrumb bounds-checks. Ext-pads index discipline: made rows
only after `mSettingsBuiltNodes`, erased on pop/open/rebuild, picker
re-pointed to the controller's new row, cursor restored by id with
clamped fallback, picker closes when its controller disappears or is
renamed; input and render are one thread, so tick-vs-input is
sequential. `airplaneModeApply` ordering (generation + order mutex,
latest-toggle-win; static state, no `this` lifetime issue), same for
the `resetRadios` thread. `parseListOptions`: no overflow, malformed
pairs skipped, inputs are compile-time constants or the caps-filtered
variant, filtering can never empty the two affected lists.
`settingsNodeShown` recursion only descends direct children; the
O(n²) child scan at n≈223 is not a perf issue; empty categories hide,
ext-pads always shows. Debug-credential gate and wireless-debugging
refusal honored before any write; held-write lambda re-validates index
and key. Toggle encodings other than Dark Theme spot-checked against
consumers/PS3 bindings — `time_12_24`/`stay_on_while_plugged_in`
special cases correct, gamepad/RGB `0/1`-vs-`true/false` splits match
their readers. `platformSource` cast guarded by the four-way
`static_assert`; `ps3BindingSupported` null-safe. No shell/file/
symlink surface in the file; all keys reaching `writeSettingValue`
from tree/PS3 callers are compile-time constants (the exported write
primitive is safe only by caller discipline). Locale values are a
fixed list mapped through an enum — no traversal via a planted
`persist.sys.locale`. Linux hiding verified for the long tail (About
Android/Lineage/baseband, animation scales, launch-guard, dual-stack,
IME, desktop/taskbar, BFI flip collapse correctly). Ext-pads 2 Hz
poll rebuilds only on change; render draws only visible rows, values
truncated before measuring.

## Refactors, leverage order

1. One row definition shared by both front-ends: key, encoding/
   value-semantics, default, options, side effect, capability —
   generated tree rows and PS3 bindings from it. Kills findings 3, 6,
   12 and the divergence class; add a consistency test over
   ids/defaults/options/labels (incl. i18n keys) in the same pass.
2. Commit path off the UI thread with a result: single-flight
   serialized writer, cache/side effects only on success, fresh
   re-read at commit (or block input until the page's refresh lands).
   Single-flight generation-tagged refresh reading only visible rows
   without copying the tree. (Findings 2, 4, 5.)
3. Confirmation for destructive actions (Factory Reset first), state
   + charge-only return for MTP, result feedback for reset actions.
   (Findings 1, 13.)
4. Typed text rows (numeric range / enum / path / package-list
   validators, length cap at the property limit, blank policy) so
   the 84 free-text rows stop being verbatim writes into privileged
   consumers. (Finding 7.)
5. Move Parallax recomposition behind the settings seam (or into the
   platform store's post-write hooks, where firmware already keeps
   them); parse with bounded conversions. Cache parsed list options
   per node; let the legacy page idle-settle like the PS3 one.
   (Findings 8, 9.)
6. One executable test: headless scenario with the legacy tree
   enabled driving open→category→toggle/list→back, plus ext-pads
   page lifecycle; delete or refresh the stale shellgate citations
   and point `test_wifi_password.py` at `nano/`.

## Gaps

Static only: no code executed, no device/host run. Firmware
`settings get/put` latency, Android `ui_night_mode` semantics, and
property-length failure are from in-tree consumers/comments and prior
reviews, not measured. Firmware consumers of the ~150
`persist.gammaos.*` keys (SurfaceFlinger, gammapad, vendor daemons,
framework factory-reset handler) are outside this tree, so finding
7's firmware impact and finding 1's firmware branch are unverifiable
rather than asserted. Whether `~NanoMenu`'s process exit reliably
outruns a mid-flight refresh thread is timing-dependent. Dedupe by
prior report text.
