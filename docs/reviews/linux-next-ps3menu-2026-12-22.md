# Single-file adversarial review: nano/NanoMenuPS3Menu.cpp (2026-12-22)

Base: origin/linux-next 373eaef6. File: 20,037 lines, largest source file in
linux-next (entries above it in the line-count list are catalog.json and
patches). Read in full in four ranges; callers/callees/guards checked.
Review only, no fixes. Deduped against the earlier PR #160 reports: Kill
All/BG false success, Quick Menu hotkey double-load, Keep Running
neverKept, session-request root verbs, and default root password are not
re-reported. Only new or materially extended, concrete issues below.

## How it is used / architecture verdict

- It is the PS3 XMB home: category bar, item lists, Quick Menu, Gamepad
  Settings editors, settings bindings/dialogs, shader browser, network/
  Bluetooth/date-time wizards, touch. `persist.gammaos.nano.ps3xmb`
  defaults on (NanoMenu.cpp:1605-1606); DSi/Minima/ES-DE homes ride its
  infrastructure. ~330 NanoMenu methods in one TU.
- Build: listed in nano/Android.bp and in [core] of nano/build/sources.txt,
  i.e. "shared, compiled on every platform". That claim is only partly
  true in substance: ~185 property_get/set sites, Android `am`/`cmd`/
  `dumpsys` shell-outs, Android Settings/QS concepts, gammapad identity,
  /data/system and /storage/emulated/0 paths live in the shared file,
  mostly gated at row-build time by Cap/binding support rather than
  behind platform seams, and several dispatch paths are not gated at all.
  Where seams exist they are used well (BtPairing, Clock, FactoryReset,
  Radios, ShaderCompile roots, Cap row gates); the findings below are
  where they were bypassed or never built.
- God-file structure has concrete costs, not just size: the wizard is
  painted three times (XMB/DSi/Minima) with visible drift; dialog
  construction is hand-reset ~10x with divergent field coverage;
  kPs3Bindings re-declares label/source/key/default/options already in
  NanoMenuSettingsTree.cpp; levels/dialogs are identified by English
  title strings; modal precedence is hand-duplicated per direction.
  Concrete refactors: one wizView() view-model + paint-only renderers;
  openPs3Dialog(DialogSpec) resetting all fields; one settings registry
  generating both front-ends; screenKind/enum identity instead of titles;
  one topModal() resolver; typed OptAction + one resolveOptRom().

## Findings

### MEDIUM-HIGH 1. Calibration wizard uses Android/gammapad axes on Linux
4095-4113, 4116-4135, 4155-4176. Right-stick codes come from
persist.gammaos.gamepad.device_pid via nanopadaxes (default ABS_Z/ABS_RZ,
gammapad's virtual-pad layout). On Linux thimsy-padd's right stick is
ABS_RX/ABS_RY and triggers are ABS_Z/ABS_RZ (Merger.cpp:22,124-148);
nothing on Linux writes device_pid. So "rotate the RIGHT stick" captures
triggers, gpCalibSave writes cal_axis2/5 which padd never reads (Linux
test asserts they are not padd settings, settings_xform_test.cpp:97-102),
and the trigger step's mGpCalTrigMax is captured, rendered against a
32767 scale (Linux triggers are 0-255), and never saved. Centre/span are
not validated; a centre at/beyond an extreme makes that direction
full-scale (NanoPadTransform.h:196-210). Fix: calibration seam returning
capture axes/save keys/trigger model per platform; validate centre/span;
only show "saved" after checked writes.

### MEDIUM-HIGH 2. Wizard branches are a facade: wired, AOSS/Rakuraku, EAP, PPPoE, DHCP-host, UPnP, speed/duplex, BT audio collect input, apply nothing, report success
Screens 17101-17181, 17246-17254; transitions 18061-18080; the only Save
work is Wi-Fi connect (17497-17515); connectWithWizardSettings consumes
only static-IP/DNS/MTU/proxy. mPs3WizPppoe*/DhcpHost/Eap*/Upnp/
SpeedDuplex have no consumer outside this file; persist.gammaos.nano.bt.
ad_in/ad_out/ad_mic (17400-17402, 17837-17842) have no reader anywhere,
and wizEnter resets selection so the stored BT-audio choice is not even
shown. Concrete: manual SSID -> EAP -> user/pass -> Save leaves
mPs3WizKey empty, wifiRefusesKey fires BadPassword and re-prompts for a
WPA key; enterprise Wi-Fi can never join and the error blames the
password. If a WPA key was typed earlier in the session and the user
switched to EAP, the stale key is silently tried as PSK. Wired Save is
unconditionally "Save completed" (17447-17449) with no backend call;
AOSS/Rakuraku are dwell timers ending in "Save completed." Credentials
are collected and discarded. Fix: gate each branch on a Cap/seam
(Cap::WiredNet, Cap::WifiEap, Cap::BtAudioRoute) and hide unsupported
rows, or implement via WifiConfig/NetConfig seams; Review must not list
settings that will not be applied.

### MEDIUM-HIGH 3. Free-text settings over 91 chars silently do not persist, UI shows them saved
Bindings 10850/10852 (IPTV/radio playlist URLs), 10859-10860
(ScreenScraper password, TheGamesDB API key), 10705-10712 (gamepad
Devices/Remap/Combo/Axis/Blacklist); commit 11275-11278. OSK allows 256
bytes (NanoOsk.cpp:61,592); callback calls writeSettingValue then
unconditionally caches the value. On firmware that is property_set with
return ignored (platform/firmware/Settings.cpp:82); Android property
values cap at 91 chars + NUL, so longer values fail outright. Readers
use 92-byte buffers (e.g. NanoMenuIptv.cpp:62), so Linux reads truncate
too. A playlist URL with token/query, a long API key, or a multi-entry
remap appears saved, then reverts on submenu re-entry/reboot; IPTV/radio
fall back to the default playlist. No error shown. Same silent-loss
shape in the pad-action editor: actSetSlot rejects specs >=91 bytes
silently (5210), actStoreRules truncates at 64 rules silently (5127),
combo/axis additions past the 91-byte cap fail silently (7888, 7914).
Fix: writeSettingValue returns bool, cache/toast only on success; store
long values via the existing indexed-prop list infra (NanoPkgList.h) or
a file-backed seam store; validate length in the OSK callback.

### MEDIUM 4. Per-app action profiles are consumed by browsing; no reclaim
7603 calls actProfileIndexForPkg(pkg, true) when a Per-App Actions row
is merely opened; 5168-5199 immediately writes pa<N>_pkg and increments
pa_count, capped at 20. Nothing ever decrements or deletes a profile.
Opening 20 apps' action pages permanently exhausts per-app actions; the
21st is a silent no-op with no message and no recovery short of clearing
props by hand. Related: actSetHold (5224-5230) creates an invisible
empty rule consuming one of 64 slots. Fix: create profile/rule lazily on
first real write; reuse/delete empty slots; message on exhaustion.

### MEDIUM 5. Notifications: unbounded, untimed dumpsys on UI thread; dismiss false success
readNotifications 5635-5679 popen("dumpsys notification --noredact")
synchronously from buildNotificationsSubmenu (5683) on the input/render
thread, no timeout, unbounded accumulation of every notification's
title/body. Contrast nanoCaptureCmd (3102) in the same file, whose
comment exists because a wedged binder call can outlast the 8s render
watchdog. Any installed app can post notifications; a wedged service or
flood stalls/OOMs the home on menu open. Dismiss 8073-8095 erases the
row locally even if the key validator rejects it or the detached snooze
fails. Shell injection is cleared (validator 5626-5633). Architecture:
Android-only machinery in shared code, gated only at row build
(Cap::Notifications); dispatch ungated. Seam: nanoseam::notifications
{list(), dismiss(key)}, firmware impl owns popen/parse/timeout.

### MEDIUM 6. Wallpaper retry never gives up
wallpaperRetryIfNeeded 10224-10239, failure paths 10191-10208. Comment
claims "self-limiting", but a still that fails decode has curPath
cleared, so every 2s the retry re-runs the synchronous 2048px decode on
the render thread, forever; a failed share wallpaper is re-queued and
re-fetched from the (possibly asleep) share every 2s; a refused video
still satisfies topNeeds = !mWpTopIsVideo (10235), re-entering
loadWallpaperTextures every 2s despite the "no re-open churn" comment.
One bad/deleted wallpaper = perpetual hitches, battery drain, NAS
wake-ups. Fix: latch failed path+mtime/size, bounded retries with
backoff for the cold-boot case, exclude refused path from topNeeds.

### MEDIUM 7. Linux: app Information / Refresh / Show All Apps / Uninstall are dead Android property IPC
Actions 15508-15587 set sys.gammaos.nano.appinfo_req / apps_refresh_req
/ persist...apps.showall; uninstall confirm routes to case 31
(13494-13523) setting sys.gammaos.nano.app_uninstall. Rows added ungated
(14545-14562). No consumer of these keys in nano/ or linux/src/. On
Linux loadInstalledApps returns before reading showall, Refresh never
bumps apps_generation, Information sits on "Loading..." to timeout,
Uninstall shows "Uninstalling..." to its ~10s timeout, app still
present. A destructive-action confirm that does nothing. Fix:
Cap::AppManagement gate, or Apps seam appInfo/refresh/uninstall
returning bool/unsupported and surface failure.

### MEDIUM 8. Date/time wizard reports success unconditionally
Set via Internet discards setClockFromInternet()'s bool (17579-17592;
Clock.h contract: true when set) and auto-advances after a fixed 2.6s
dwell to "The date and time have been set" (17192-17196) regardless of
NTP failure, after setAutoTimeZone already applied. Set Manually:
setTimeManually is void, epochMs <= 0 silently skips (17598-17606) yet
lands on the same success page; validation allows 1970-01-01, which is
<=0 epoch in positive-offset zones. Fix: wait on a published result like
wizSavePage does for Wi-Fi; failure page; bool return.

### MEDIUM 9. DSi return-path replay can execute leaf actions, including Power Off
611-693, dispatch 8042-8043. Comment claims replay can NEVER re-launch,
but the guard only snapshots launch state; the loop calls real
ps3XmbSelect() for every step except the final focused item and does
not require a drill/submenu row. A crafted sys.gammaos.nano.nds_return
"0|14:5:0,14:7:0,0" drills Power then selects Power Off;
prepareShutdown has run before the loop breaks. Same shape reaches
Restart, Kill All, settings leaves. On Android sys.* should be
privileged, so not claimed as an ordinary-app exploit there; on Linux
props are game-writable (already in PR #160), making this incremental.
A corrupt/stale prop should not become an action script. Fix: replay
only whitelisted drill kinds, stop before any leaf.

### MEDIUM 10. Both PNG icon loaders decode unbounded images before any size cap (extension of A3)
298-358, 364-402: read dimensions, allocate rowbytes*h, decode full
image, only then downscale. No png_set_user_limits, dimension or
decoded-byte cap, no bad_alloc guard. Inputs: /data/system/nano_xmb/
icons override (301-306), app icons /data/system/nano_app_icons/<pkg>.png
(1310, 1347, 4897; writer outside tree, resize unverified),
loadColorIconTexAbs also used for ES-DE theme element paths
(NanoThemeEngine.cpp:2828, downloaded themes). Highly compressed huge
PNG = huge allocation/OOM in Nano. Fix in one shared icon-decode seam:
cap dimensions/decoded bytes before allocation. Related: Applications/
Launch Target synchronously decode every app icon on the menu thread,
only successes cached so missing icons retry every rebuild (1288-1360,
4874-4906); lazy/async + negative caching keyed by apps_generation.

### MEDIUM 11. .shader_param_meta read unbounded, unlike every sibling shader file
loadShaderParamMeta 12652-12678: fopen+fgets, no size/line-count limit,
every parseable line becomes a ShaderParam; values overlay is
O(values x params), buildShaderParamsSubmenu creates an item per param,
writes rewrite all per confirm. Contrast shaderReadSmallFile cap
12432-12445 used for adjacent files. GammaShader/ is shared storage and
meta is generated from a preset's #pragma parameter lines, i.e.
preset-author-controlled: 100k parameter lines hangs/OOMs the menu on
Parameters entry and every rebuild. A line >1023 bytes splits and the
remainder parses as a fresh line. gs_param_meta_parse itself is safe;
the missing guard is count/size in this loader. Cap via
shaderReadSmallFile + param-count limit, dedupe ids.

### MEDIUM-LOW 12. False-success cluster: toast on refused/deferred/cancelled commits; stale mirror rows; combo editor creates discarded combos
- "Setting changed" toast 14074-14077 fires after Wireless Debugging
  refused for no Wi-Fi (13821-13825), after the debug-credential gate
  defers to password entry (13826-13836), and on Cancel of the
  custom-shader disclaimer (case 42 not in no-toast list). Commit
  success is never propagated to the toast (same root as finding 3).
- Mirror writes do not invalidate the bound-value cache: DPAD/Analog
  Swap (14007-14008) leaves "D-Pad to Analog" stale; RGB Effect
  (13764-13779) leaves "RGB LED" stale, both co-located rows.
- Combo editor 7881-7892 accepts same-button and duplicate combos;
  padremap::parseCombos skips a==b, so a self-combo shows in the editor
  but never fires. Editor hand-rolls gpSplit/strtol instead of sharing
  padremap parse/serialize grammar with the daemon. Same duplication:
  NanoPadActions.h already provides scope/key helpers and limits; the
  editor re-implements them with literals 64/20 (5120-5199), so editor
  and thimsy-padd can diverge silently.

### MEDIUM-LOW 13. Identity by title/label; pickers preselect destructive defaults; absent-current-value loss
- Levels identified by user-visible title: extPadsTick treats any level
  titled "Player Number" as the controller picker and can pop a Game
  Options level for a game so named; a system titled "External
  Controllers" can be rebuilt as the controller list; ES-DE level
  titled "Quick Menu" makes quickMenuOpen() true and refresh replaces
  its items (2213-2248, 2331-2332, 2450-2528, 2532-2656). Ps3Level
  already has screenKind; App Information uses it correctly.
- Pickers preselect a destructive/default row when current value is
  absent: remap target -> "Default (no remap)" (4382-4400), FF device
  -> Auto-detect, slide device -> Any device, Default Browser ->
  System default, boot target -> Default; pressing A overwrites the
  stored value. Slide Launch Target has no "Not Set" row at all
  (4874-4930): once set in this UI it cannot be cleared in this UI.
- Startup Menu can boot into a disabled or ROM-less builtin system:
  picker filters, applyBootToTarget (4802-4870) does not recheck.
- Slide event picker with "Any device" lists only the first input
  node's codes (4694-4774); the real switch may be on another node, and
  a code picked from an unrelated node can match on any device.
- Devices to Capture joins names with ';' (4614-4639): a device name
  containing ';' or edge spaces cannot round-trip; toggling appends
  duplicates and fragments can capture a different device. Android
  substring vs Linux exact matching also makes checkbox state lie.

### LOW-MEDIUM 14. Smaller concrete items
- Wizard progress screens stick forever across the 500s mEffectTime
  wrap: auto-advance 18141-18145 has no wrap correction (siblings at
  18151, 18432, 19650 do); entering a timed screen just before a wrap
  strands it for the cycle, only Back escapes.
- Bluetooth discoverable: detached threads, no ordering/generation,
  bool discarded (17411-17428); screen asserts discoverable even on
  failure; quick Back can run stop-then-start leaving discoverable
  120s; Linux stop never undoes pairable on.
- ROM Information re-wraps an unbounded synopsis every frame
  (16766-16798); desc uncapped at load, scrape index ceiling 128MB, so
  one card entry can carry multi-MB text wrapped at frame rate. Local
  wrapper never breaks over-wide words. Cap desc, cache wrapped lines,
  reuse wrapTextToWidth (fourth hand-rolled wrapper in range).
- Delete Collection has no confirmation (15430-15444), unlike playlist/
  media deletes and uninstall, all confirm with Cancel default.
- Wi-Fi AP selection is bare index across live re-sorts (17879-17894);
  highlight can move to another SSID and confirm selects it. XMB scan
  painter never clamps selection when list shrinks (18542-18591),
  unlike BT list, choosers, and both other theme painters.
- writeUrlIntent 6642-6651: single unchecked write, no tokenSafe
  validation (tab/CR/LF injects intent tokens; reachability limited,
  defense-in-depth), file left world-readable at a known path, on Linux
  under card-backed /storage. launchAndroidSettings 3171-3242 has no
  Cap check in the function, hardcodes the intent path despite the Apps
  seam, unchecked non-atomic write, commits trigger even if write
  failed.
- EQ preview ignores stream start() failure and latches "on" silent
  (11138-11142, 11175-11180); WAV header fields unvalidated, allocation
  from chunk header uncapped (11027-11064). Privileged asset, robustness.
- actionFilterMatch tolower UB on non-ASCII (5358-5359, signed char;
  correct cast exists at 6122); key picker starts on a header row
  (5395). UI scale NaN slips through atof check (776-779) and poisons
  layout. Emulator Support claims hotkeys work for missing/unknown
  driver (3516-3540), sibling defaults missing to "none".

## Architecture refactors, in leverage order
1. Calibration seam (finding 1) and notifications seam (5): remove
   gammapad identity, dumpsys/cmd/am from shared code; gate in dispatch,
   not only row build. Same for Android shell-outs at 8063-8069,
   13545, 13958, 14025-14061 (Wi-Fi/Bluetooth already applied by the
   Linux settings seam, so the cmd is a duplicate that just fails there;
   Dark Theme/DND/Location/Screen Map rows hidden on Linux, leakage
   latent), QS tile blacklist names (3352-3360), __system_property_*
   (12298-12303), hardcoded ES-DE//data/system paths (13437, 11089).
2. Capability-gate or implement the wizard facade branches (2) and
   Linux-dead app rows (7): shared UI must not offer what the platform
   cannot do. This is the file's main architecture failure mode:
   rows/actions exist because Android has them, Caps hide some, the
   rest lie.
3. One settings registry + bool-returning commit (3, 12): kills the
   false-success class and binding-table drift.
4. wizView() view-model, openPs3Dialog(DialogSpec), screenKind identity,
   topModal(), typed OptAction (god-file drift, findings 12-13).
5. Shared capped icon decode/cache (10); shared pad-action/padremap
   grammar from the existing headers (12); shared picker builder with
   absent-value policy (13).

## Checked and cleared
Format-string handling (i18nFormatSafe + printf attribute); PNG loader
cleanup on libpng error; DSi save truncation/bounds (leaf execution is
the issue); Cap gating present for many rows (Applications, Kiosk,
External Display, System Update, Network Shares, Notifications,
Performance, App Button Mappings, Pad Actions, Global Shaders, Power
modes, empty DATA submenus); extPads null/assign/identity checks;
pinned-apps path traversal; app-icon cache invalidation on generation
change; Game Options ROM re-resolution by path; App Information
screenKind/nonce; slide bitmap sizing; theme index clamping; binding
path-suffix matching and duplicate-label scan; shader atomic write
O_NOFOLLOW+rename, small-file caps, canonical override naming, preset
identity checks; legacy fake dialog pages unreachable with
NANO_XMB_HIDE_LEGACY=1; dual-screen prompt serial handling; hotkey
cache invalidation; wallpaper GL state save/restore; touch bounds;
item-hide anti-lockout; gsEdit index capture (append-only + reset on
removal); QA_GAME_OPT bounds via gameOptResolve; app perm/clear-data
verb injection; launchUrl browser validation and overlay quoting;
capture debounce/latch; render index guards and ticker math; actStore
orphan clearing and count-last ordering; scraper credentials in props
(known design, only length is finding 3); touch/slider/picker bounds in
15001-20037; destructive confirms default Cancel except finding 14;
media delete symlink safety; locale/timezone bounds; Wi-Fi Save failure
handling; OSK 256-byte cap.

## Gaps
No device run; Linux calibration and dead-row conclusions are from
code/test contracts. Android SystemServer app-icon writer, gammapad
calibration consumer, and sys.* property ACLs are outside this tree.
