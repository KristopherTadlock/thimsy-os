# Linux: a web browser (WPE WebKit with Cog, with tabs)
> Implemented in #139 (DECISIONS.md CU-BROWSER, CU-BROWSER-R1; Y, Select + Y, the memory limits, the pointer and the wheel are changed by CU-BROWSER-SPEED); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 18 of 21).

> **Owner decisions, 2026-12-20.** Ship a browser. Android uses Brave, and Fulguris on devices with 1.3 GB of RAM or less; Fulguris has no Linux build, so Linux ships WPE WebKit with Cog. Internet Browser and Internet Search show only on images that have the browser (`Cap::WebBrowser`, a marker the browser package installs). Round 2: Cog is patched with tabs in the first release. Low-memory rule: on a device with MemTotal at or below Android's cutoff (1300000 kB) there are no tabs, one page only.

## Problem

On Android (nano-144) the Network column's Internet Browser opens the default browser at the search engine's home page, Internet Search opens Nano's keyboard and searches, X or Triangle on Internet Browser opens a Go to URL keyboard, Default Browser picks among installed browsers, and the browser is also an app in Applications. Both of Android's browsers have tabs. Over a browser, gammapad turns the controller into a mouse and the browser's shortcuts, tabs included. On Linux the Internet Browser and Internet Search rows show and both end in "No browser is installed."

Android:

- `mods/15-update-apps.sh:34, 38-42`: Brave 1.99.55; setup skips Brave at 1.3 GB or less (`LOW_MEM_KB=1300000`, line 42) and installs Fulguris 2.1.2 there (`apps_list ... "maxmem:$LOW_MEM_KB"`, line 113). The same file is on linux-next at the same lines.
- Nano (shared code, also on linux-next): `openInternetBrowser` and `openInternetSearch` (`nano/NanoMenuPS3Menu.cpp:6417-6427`) call `launchUrl` with the engine's home or `nanoSearchUrl(query)`; the engine table (`:6310-6317`, `persist.gammaos.nano.search_engine`, default Google); `openGoToUrl` (`:6431-6449`); `launchUrl` (`:6353-6405`) takes `persist.gammaos.nano.browser_pkg`, else the only browser, else asks Android (`nanoResolveDefaultBrowser`, `:2895-2900`), and `nanoWriteUrlLaunch` (`:6339-6351`) writes a tab-separated VIEW intent to `/data/system/nano_launch_intent.txt`. Over a game it calls `overlayLaunchUrl` (`nano/NanoMenuOverlay.cpp:2518-2528`). The list comes from `/data/system/nano_browsers.txt` (`loadInstalledBrowsers`, `ensureBrowserList`, `nano/NanoMenuState.cpp:529-578`). Default Browser: `buildDefaultBrowserSubmenu` (`NanoMenuPS3Menu.cpp:4504-4527`).
- Text fields: Nano's keyboard over the app through the OSK bridge (`NanoMenuOverlay.cpp:2530-2543`), which Linux's KEYBOARD work already serves to SDL games through libthimsy-plane (CU-KEYBOARD-1 to 4).
- Controls: gammapad's `BrowserMode.cpp` (`wt-android/patches/thimsy/0001-thimsy.patch`, from line 294637), on while a package in `persist.gammaos.gamepad.browser_pkgs` is in front with Controller Enable and Controller Bindings on. The table is in `README.md:1215-1232`. The tab keys, read from the patch: L1 Ctrl+Shift+Tab and R1 Ctrl+Tab (lines 295084-295089), L3 Ctrl+W and R3 Ctrl+T, on the release while L3 + R3 is the hotkey combo (295101-295120), Select + L1 Ctrl+W and Select + R1 Ctrl+T (295031-295035). The rest: Start Ctrl+L, Y Ctrl+D (Ctrl+B for Fulguris), Select's tap Ctrl+Shift+B, X Ctrl+R, B `KEY_BACK`. The Button Map shows it through `isBrowserPackage` (`nano/NanoButtonMap.cpp:718-731, 779, 832`) and `nano/ps3xmb/buttonmap/browser.json`.

Linux on linux-next 6355ac24:

- `Cap::WebBrowser` is `marker("web-browser")` (`nano/platform/linux/Capabilities.cpp:148`); no package installs it and no row reads it. Plan item 6 makes the rows follow it.
- `/data/system` is a link root to `/storage/.config/thimsy/data/system` (`tools/nano-tree/path-roots.json:27`); nothing writes the browser list.
- `browser_pkg` is left out of Linux's settings (`nano/platform/linux/Settings.cpp:64`), so Default Browser stays hidden.
- `nanoResolveDefaultBrowser` runs `cmd package resolve-activity`, which ShellGate refuses (`nano/platform/linux/ShellGate.h:35`).
- The Linux launcher reads `launch_intent` (`nano/platform/linux/Launcher.cpp:234`) and uses nothing from it.
- FEATURE-GAPS S-27 and S-31 (`docs/linux/FEATURE-GAPS.md:259, 263`) mark the browser and its controls "Not planned". This PR replaces both.
- The ARC-D has 2048 MB and the ARC-S 1024 MB (`ram_mb`, the ARC-S value marked a guess, `linux/board/rk3566/devices/anbernic-rg-arc-{d,s}.json:12`). Only the ARC-S is at or below 1300000 kB, so it is a low-memory device and the ARC-D is not. Nothing on Linux reads MemTotal today.

Buildroot 2026.08.2 (`linux/build.sh:78`): cog 0.18.5 (MIT; DRM platform needs udev, EGL and GBM), wpewebkit 2.50.5 (LGPL-2.1+, BSD-2-Clause), libwpe 1.16.3, wpebackend-fdo 1.16.1. The image has what DRM needs (GCC 14, libudev-zero, Mesa GBM/EGL/GLES, `CONFIG_USER_NS=y`). One conflict: wpewebkit's multimedia option selects `gst1-libav`, which selects Buildroot's `ffmpeg`, and `thimsy-ffmpeg` `depends on !BR2_PACKAGE_FFMPEG` (`linux/gpl/package/thimsy-ffmpeg/Config.in:6`).

Parity review item 8 ("shown and fail ... nothing reads Cap::WebBrowser") is correct.

## Goal

Internet Browser, Internet Search, Go to URL, Default Browser and Applications open a real browser on both ARC models. On the ARC-D it has tabs, driven by the same buttons as Brave's and Fulguris's on Android; on the ARC-S it shows one page. The controller drives it as on Android, Nano's keyboard fills text fields, the Quick Menu works over it and Back leaves it; and all of it only on images that carry the browser.

## Scope

- Packages for WPE WebKit and Cog with the DRM platform, video included.
- A browser app definition launched through thimsy-session like any app.
- Linux's side of `launchUrl` and `ensureBrowserList`, keeping the shared code as it is.
- Default Browser, Internet Browser and Internet Search on Linux; the `web-browser` marker.
- Tabs in Cog: a tab bar, open, close and switch, links that open a new window, tab restore, and memory limits.
- The low-memory rule: one shared MemTotal test, no tabs at or below the cutoff.
- padd's browser controls (Android's BrowserMode rules, tab keys included) and the Button Map's browser page.
- Nano's keyboard in web text fields; the Quick Menu over the browser; Back and home.

## Not in scope

- Bookmarks, a history list and downloads: Cog has none and the owner's answer added only tabs. Y and Select's tap send nothing; a download shows "Downloads are not supported". A later item may add them.
- Keeping the browser running when the user goes home: plan item 19 (and never on a low-memory device).
- Per-app Screen Orientation: plan item 20.
- Launching over a game's Quick Menu: plan item 4's `start` seam; this PR only gives it a URL.
- Brave's first-run answers (`mods/16-brave-first-run.sh`): Cog has no first run.

## Proposed fix

### 1. Packages

Buildroot's own `wpewebkit` cannot have video on this image (the FFmpeg conflict), so the browser is built from Thimsy recipes ported from Buildroot 2026.08.2's, as `thimsy-ffmpeg` was (`linux/gpl/package/`, decision I9):

- `thimsy-wpewebkit` (2.50.5): multimedia on with GStreamer core, base (alsa, app, audioconvert, audioresample, gio, ogg, opus, playback, videoconvertscale, volume, vorbis), good (audiofx, audioparsers, autodetect, icydemux, id3demux, interleave, isomp4, matroska, vpx), bad (debugutils, mpegtsdemux, opus, subenc, videoparsers) and `USE_GSTREAMER_GL` (the list below, CU-IMAGE-MEDIA-2); media stream, WebRTC, WebDriver, speech, AVIF, JPEG XL, libbacktrace and sysprof off; `USE_WOFF2` and `ENABLE_BUBBLEWRAP_SANDBOX` on.
- `thimsy-gst1-libav`: `gst1-libav` linked against `thimsy-ffmpeg`, which gains the decoders web video needs (H.264, VP8, VP9, AAC, Opus, Vorbis).
- `thimsy-cog` (0.18.5): `-Dplatforms=drm,headless`, `-Dlibmanette=disabled`, `-Dcog_dbus_control=user`. It installs `/usr/libexec/thimsy/cog-start`, the patches below and the marker `/usr/share/thimsy/features/web-browser`.
- Buildroot's `libwpe` and `wpebackend-fdo` as they are.
- `linux/configs/fragments/features/web-browser.fragment` selects them in every tier (both ARC models ship the browser, as every Android device gets Brave or Fulguris).

**The GStreamer set.** WebKit makes its elements by name at run time and only logs a missing one, so the set is read from 2.50.5's sources (every `makeGStreamerElement`, `gst_element_factory_make` and `gst_element_factory_find`, and the names its codec tables pass on; and the types it gives a stream itself, which decodebin finds an element for), with this recipe's options. The recipe stops the build when a plugin of it is not in the image.

| Element | Plugin (set) | Without it |
|---|---|---|
| `giostreamsrc`, `deinterleave` | gio (base), interleave (good) | WebAudio's `decodeAudioData` never answers: web games stay on their loading screen |
| `opusparse`, `vorbisparse` | opus (bad), vorbis (base) | Media Source reports Opus and Vorbis unsupported |
| `aacparse`, `mpegaudioparse`, `flacparse` | audioparsers (good) | MP3 through Media Source has no framing; no FLAC file, no FLAC in WebCodecs |
| `id3demux`; `oggdemux`, `oggparse` | id3demux (good); ogg (base) | MP3 files with a tag; Ogg files, Vorbis in WebCodecs |
| `icydemux` | icydemux (good) | internet radio (Icecast, Shoutcast) is silent: WebKit asks every server for the titles in the stream, and calls the answer `application/x-icy` |
| `h264parse`, `h265parse`, `vp9parse` | videoparsers (bad) | wrong seeks in streams that do not mark their key frames; no VP9 in WebCodecs |
| `opusenc` (and `opusdec`) | opus (base) | no Opus encoding in WebCodecs |
| `scaletempo` | audiofx (good) | the pitch changes with the playback speed |
| `webvttenc` | subenc (bad) | a video's own text subtitles are not shown |
| `fakevideosink` | debugutils (bad) | falls back to `fakesink`, with a line in the log |

Left out, with the reason: `hlsdemux` and `dashdemux` (WebKit turns both off unless `WEBKIT_GST_ENABLE_HLS_SUPPORT=1` or `WEBKIT_GST_ENABLE_DASH_SUPPORT=1` is set, so that a page uses Media Source with its own player, hls.js or dash.js; a bare link to an `.m3u8` or `.mpd` file does not play), `ccconverter` and `cea608tott` (CEA-608 captions: the second is in gst-plugins-rs, which Buildroot does not have, and WebKit asks for both), `interaudiosink`, `interaudiosrc` and `audiomixer` (only with `WEBKIT_GST_ENABLE_AUDIO_MIXER=1`), `videorate`, `autovideoflip`, `webrtcbin`, the RTP elements, `uritranscodebin` and `pitch` (media stream, WebRTC, MediaRecorder and speech are off), `isofmp4mux` (MediaRecorder), `rawaudioparse` (WebKit only sets a property on it), the VP8/VP9 alpha decoders (WebKit only skips them), H.264, H.265, AV1, AAC and FLAC encoders (WebCodecs encodes VP8, VP9 and Opus), and other makers' sinks (Westeros, Rialto, Broadcom, Amlogic, Realtek).

Size: none of this has been built (OA-36). The first build records the root's size in `docs/linux/firmware-sizes.md` against the 1 GiB EROFS slot that plan item 3 also fills. If the root does not fit, the fallback is Buildroot's own recipes with multimedia off, recorded as a parity gap.

### 2. The low-memory test (shared with plan item 19)

New pure header `nano/NanoLowMem.h`: `kLowMemKb = 1300000` (Android's `LOW_MEM_KB`, `mods/15-update-apps.sh:42`), `memTotalKb(text)` parsing `/proc/meminfo`, and `lowMemory(kb)`, true at or below the cutoff. MemTotal is read at run time, never taken from `ram_mb`. Users:

- Capabilities: a new condition source `memAbove(kLowMemKb)` in `nano/platform/linux/Capabilities.cpp` (reads `/proc/meminfo` once; `THIMSY_MEMINFO` points elsewhere for tests, as the file already lets `THIMSY_PLANE_LIB` do). A new `Cap::BrowserTabs`: firmware true (both Android browsers have tabs); Linux `marker("web-browser")` and `memAbove(kLowMemKb)`, owner "BROWSER".
- thimsy-padd's BrowserMode, through the same header.
- Cog patch 0001 (C, `cog-browser.h`'s `COG_BROWSER_LOW_MEM_KB`), which carries the same number; a host test (`linux/tests/test_cog_patches.py`, `test_lowmem_constant_agrees`) checks that it matches `kLowMemKb` and `mods/15-update-apps.sh`.

### 3. The app definition and the launch

`mods/emulators/cog.json`: `id` `cog`, `name` `Cog`, `kind` `app`, a new top-level `"browser": true`, and one `launch.linux` entry `browser`: argv `["/usr/libexec/thimsy/cog-start", "{url}"]`, env `HOME=/storage`, `hook: preload`, `display: kms`, `sdl: false`, `rotation: {mode: none}` (Cog turns its own output, section 6), `first_frame_timeout_s: 30`, `close: {step: sigterm, grace_ms: 5000}`, `exit_key: hotkey+start`. Applications lists it; `mods/hotkeys/linux/fallback.json` adds `cog`.

Schema and `NanoEmuDefs`: `browser` (boolean, kind `app` only) and a `{url}` placeholder allowed only in such a definition's argv, as a whole item, filled with the URL as one argument (never through a shell), or dropped when the launch has no URL.

`cog-start` (shell, MIT): `exec dbus-run-session -- cog --platform=drm --platform-params=renderer=gles,rotation=<THIMSY_PANEL_ROTATION / 90>` with the URL, or none from Applications (patch 0004 then restores the tabs, or opens the default engine's home); data under `/storage/.local/share/cog`, cache under `/storage/.cache/cog`, a persistent cookie store.

### 4. Nano's side (shared code unchanged where possible)

- **The browser list.** At start, beside `sys.thimsy.apps.listed` (`nano/platform/linux/Emulators.cpp:469`), Linux writes `/data/system/nano_browsers.txt` from the browser definitions that can run here (`emu:cog|Cog|emu:cog/browser`) and bumps `sys.gammaos.nano.browsers_generation`. `loadInstalledBrowsers` and `ensureBrowserList` read it unchanged.
- **The launch.** `launchUrl` and `nanoWriteUrlLaunch` stay as they are. The Linux launcher, for a browser definition with `launch_intent` `file`, reads the intent file, splits it as `parseAmIntent` does, takes the `-d` value, accepts only `http`, `https` and `about` URLs of at most 8 KB with no control character, and fills `{url}`.
- **System default.** `nanoResolveDefaultBrowser` is skipped when the platform lists the browsers itself (`Emulators::listsBrowsers()`: false on the firmware, true on Linux).
- **Over a game.** `overlayLaunchUrl` goes through plan item 4's `start` seam with the same intent file.
- **Default Browser.** `persist.gammaos.nano.browser_pkg` joins Linux's supported settings.
- **Search.** The engine table moves to `nano/NanoSearchEngines.h` so the launch can pass the current query template to Cog (`THIMSY_SEARCH_URL`).
- **Button Map.** `isBrowserPackage`'s default list comes from the platform (firmware: Android's; Linux: `emu:cog`). The L1/R1 and L3/R3 rows show greyed with "Not on this device" when `Cap::BrowserTabs` is false; the Y and Select rows show greyed with "Not in this browser" on every Linux device.

### 5. Controller: padd's BrowserMode

New `linux/src/thimsy-padd/src/core/BrowserMode.{h,cpp}` (MIT), written to gammapad `BrowserMode.cpp`'s rules and constants, reusing `MouseMode`'s virtual mouse (CU-PADD-MOUSE-4) and "Thimsy Keys".

- **On** while the launch in front is a browser and Controller Bindings is on (`sys.gammaos.bindings.enabled`). Linux has no Controller Enable switch (padd always runs, `docs/linux/controls.md:71`). It steps aside under Nano's overlay and keyboard, and Mouse Mode turns off while it runs, as on Android.
- **Outputs, as Android's:** A Enter; B `KEY_BACK`; X Ctrl+R; D-pad arrows; R2/L2 clicks; left stick scroll; right stick cursor; Start Ctrl+L; L1 Ctrl+Shift+Tab; R1 Ctrl+Tab; L3 Ctrl+W; R3 Ctrl+T (on the release while L3 + R3 is the hotkey combo); Select + L1 Ctrl+W; Select + R1 Ctrl+T. The ARC has no sticks (DECISIONS G3a-2), so Select + D-pad scrolling and Select + A cursor mode are its paths, and Select + L1/R1 are its close and new tab; a controller plugged into it has both sticks as above. Where the device's one stick is the left, that one moves the cursor too.
- **Speeds, as gammapad's:** the right stick 12 pixels a tick at full tilt on a square curve past a dead zone of 4096; the left stick half a wheel step a tick, squared, past 6000; the held D-pad's cursor from 2 to 12 pixels a tick and its scroll from 0.15 to 0.5 steps over a second; the triggers press and release where Nano's own trigger keys do (`NanoTriggerGate.h`). Cursor mode outlives the menu over the browser, and the session shows "Cursor mode on" or "off" as Android's banner does.
- **Low-memory devices:** the tab outputs (L1, R1, L3, R3, Select + L1/R1) send nothing, as `lowMemory(memTotalKb(...))` decides once at padd's start. Y and Select's tap send nothing everywhere (no bookmarks).

### 6. The Cog patch set (`linux/gpl/patches/thimsy-cog/0.18.5/`, MIT)

- **0001 keys.** `KEY_BACK`: go back, or, when the current tab has no page to go back to, close the tab, and quit when it was the last one (on a low-memory device: quit); `KEY_FORWARD`; Ctrl+R reload; Ctrl+L opens Nano's keyboard with the current address and loads what is typed (a host-like word gets `https://`, anything else is searched with `THIMSY_SEARCH_URL`, the rule of `openGoToUrl`).
- **0002 keyboard.** A `WebKitInputMethodContext` that calls libthimsy-plane's `thimsy_plane_osk_open_text` (prefilled with the field's text, never a password field's), `_poll` and `_close` (found with `dlsym`, CU-KEYBOARD-2) when an editable field takes focus, masked for password fields (CU-KEYBOARD-3).
- **0003 process and memory.** `unsetenv("LD_PRELOAD")` once Cog has started, so WebKit's helper processes do not load the plane hook; WebKit's memory pressure settings for each web process (first guess 300 MB on the ARC-S, 450 MB on the ARC-D *(guess, set from device check 6)*); no back/forward page cache on low-memory devices.
- **0004 tabs.** Several `CogView`s in Cog's `CogViewport`, one visible *(guess: the API names are read from 0.18.5's `cog-viewport.h` when the patch is written; if it holds one view only, the patch keeps its own list of `WebKitWebView`s and swaps the one the platform shows)*. All tabs share one `WebKitWebContext` and network session, so cookies and logins are shared, as in a desktop browser.
  - Ctrl+T opens a new tab at the default engine's home and makes it current; Ctrl+W closes the current tab (the last one quits Cog, which returns home); Ctrl+Tab and Ctrl+Shift+Tab switch, wrapping round. A page's `window.open` or a `target=_blank` link (the view's `create` signal) opens a new tab beside the current one.
  - A launch with a URL (Internet Browser, Internet Search, Go to URL) opens it in a new tab beside the restored ones, as Brave opens a VIEW intent in a new tab.
  - **Tab bar.** A strip along the top of the screen, drawn by Cog's GLES renderer as a second quad over the page (the page is already a texture in that pass): up to four tab titles around the current one, the current one highlighted, and "n of m". It shows for 2 s after any tab action and while Select is held, and never otherwise, so the page keeps the whole screen. Titles are drawn on the CPU with FreeType and HarfBuzz (already in the image for WebKit) into a texture when they change.
  - **Limits above the cutoff (the ARC-D)** *(guesses, set from device check 6)*: at most 8 open tabs (Ctrl+T at the limit shows the tab bar with "Tab limit reached" and opens nothing; a `window.open` then loads in the current tab); at most 3 loaded tabs, the current one and the two most recently shown. An older tab is discarded: its view is destroyed and its address, title and scroll position kept; switching to it loads it again, as Chrome discards tabs. When MemAvailable falls below 200 MB (polled once a second) every background tab is discarded. Background tabs that stay loaded are hidden views, so WebKit throttles their timers and stops drawing them; a frame one still sends is given back and completed, never painted, so an animated page goes on when it is shown again.
  - **The scroll position** is asked of the page (`window.scrollY`) as its tab is left and, for at most 300 ms, as the browser is closed by a signal; it is put back once, when the page loaded again for that tab has finished loading. Another page in the tab starts at its top.
  - **A closed or discarded tab's frames** are forgotten by the renderer, the page flip on its way and the input's fallback before they are destroyed (`cog_browser_frames_remove`); one page flip is on its way at a time.
  - **Restore.** At quit the open tabs' addresses, titles, scroll positions and the current one are written to `/storage/.local/share/cog/tabs.json`; a start without a URL opens them, only the current one loaded, as Brave and Fulguris restore their tabs.
  - **Low-memory devices (the ARC-S)**, by the patch's own MemTotal test (section 2): one view only. Tab keys do nothing, a `window.open` loads in the current view, no tab bar is drawn, and only the last page is restored.
- **Rotation.** `cog-start` passes the launch's turn to Cog's GLES renderer (its `rotation` platform parameter), which turns the picture and the touch input in the pass it already does for the tab bar *(guess: checked against the 0.18.5 DRM platform; if the parameter does not turn touch, patch 0004 maps it; if the renderer cannot turn at all, cog.json falls back to `rotation: {mode: hook}`, the plane hook's turned copy, CU-W40-D4-3, at one more GPU copy a frame)*.

### 7. Quick Menu, Back and home

The preloaded hook gives the Quick Menu and Button Map over Cog. Close App in the Quick Menu, `hotkey+start`, B at the first page of the last tab and Ctrl+W on the last tab all end Cog and return home; the session's ladder (`sigterm`, then `cgroup.kill`) also ends the WebKit helper processes in the launch's cgroup. Patch 0004 writes `tabs.json` on SIGTERM before it exits.

## Dependencies

- Plan item 6 (hide rows with no backend): the `Cap::WebBrowser` gate on the rows.
- Plan item 4 (launch from the Quick Menu over a game): the `start` seam for `overlayLaunchUrl`.
- Plan item 3 (light profile emulators): shares the root's size budget.
- Plan item 19 (Keep Running in Background) uses `nano/NanoLowMem.h` and `memAbove`; whichever lands first adds them. Plan item 20 (Per-app Screen Orientation) changes the turn `cog-start` passes.
- Built work it relies on: KEYBOARD, PADD-MOUSE, APPS (CU-W40-D10-1), the turned copy (CU-W40-D4-3) as the rotation fallback.

## Risks

- **Memory with several tabs on the ARC-D (2 GB).** Each loaded tab can have its own web process of a few hundred MB on a real site, beside Nano's parked overlay (60 MB, check S7) and WebKit's network and GPU processes. Three loaded tabs of heavy sites may reach the kernel's OOM killer before the 200 MB MemAvailable floor reacts. Mitigations: the loaded-tab cap, discarding, per-process memory pressure limits, and swap where the image has it (`Cap::Swap`). Device check 6 sets the numbers; if three loaded tabs are too many, the cap drops to two before release.
- **Memory on the ARC-S (1 GB)** with one page: patch 0003's limits and no page cache; Android moved such devices to Fulguris for this reason.
- **The patch's size.** Tabs, a tab bar and restore are the largest Cog change in the set; following Cog upstream means carrying it forward by hand, as with the three recipes.
- **Root size** with WebKit, ICU, Skia and GStreamer.
- **Rotation and touch** in Cog's GLES renderer (section 6's guess).
- **Software video decode** on the Cortex-A55: 480p is the realistic ceiling *(guess)*.
- **Sandbox** under libudev-zero with a private session bus: WebKit refuses to start if bubblewrap fails (device check 1).

## Testing

### Host

- `nano/test/unit/NanoLowMem_test.cpp` (new): MemTotal parsing (missing line, bad number); 1300000 counts as low, 1300001 does not.
- `nano/platform/linux/tests/capabilities_test.cpp`: `WebBrowser` follows the marker; `BrowserTabs` needs the marker and a fake meminfo above the cutoff.
- `nano/platform/linux/tests/emulators_test.cpp`: the browser list file is written for an installed browser definition, empty without one, and the generation key changes.
- `nano/platform/linux/tests/launcher_test.cpp`: `UrlLaunchFillsTheUrlArgument`, `AppLaunchWithoutUrlDropsThePlaceholder`, `UrlLaunchRefusesOtherSchemes`, `UrlLaunchWritesBrowserIntoLaunchJson`.
- `nano/test/unit/NanoEmuDefs_test.cpp`: `{url}` accepted only in a `browser` app definition, as a whole item.
- `nano/platform/linux/tests/settings_test.cpp`: `browser_pkg` supported.
- `nano/test/unit/NanoButtonMap_test.cpp`: the browser context for `emu:cog`; tab rows greyed when `BrowserTabs` is false.
- `linux/src/thimsy-padd/tests/browser_mode_test.cpp` (new): every row of Android's table gives the listed output, tab keys included; Select chords and cursor mode; tab outputs silent with a low-memory meminfo; off with Controller Bindings off or no browser in front; steps aside under the lease.
- A Cog patch test run by the recipe against the headless platform (`linux/gpl/patches/thimsy-cog/tests/tabs_test.c`, through `tests/run.sh linux`): open, close, switch and wrap; the 8-tab and 3-loaded limits; a discarded tab keeps its address; restore from `tabs.json`; one view only with a low-memory meminfo.
- `linux/tests/test_emulator_defs.py` (cog.json), `test_hotkey_profiles.py`, `test_defconfig.py` (`BR2_PACKAGE_FFMPEG` unset), `test_packages.py` and `lint_packages.py`; `test_cog_patches.py` (`test_lowmem_constant_agrees`) checks that `NanoLowMem.h`, patch 0001 and `mods/15-update-apps.sh` agree on 1300000.

### Device (RG ARC-D / ARC-S)

1. Internet Browser opens Google's home within the first-frame timeout; Applications lists Cog and opens it.
2. Internet Search: a word opens the results page; Go to URL with a bare host opens it over https.
3. Controls: every row of the table, Select + D-pad scroll, Select + A cursor mode; Button Map over Cog shows the Linux table (tab rows live on the ARC-D, greyed on the ARC-S).
4. ARC-D tabs: Select + R1 opens a tab, R1 and L1 switch with the tab bar shown, Select + L1 closes, a `target=_blank` link opens a tab, the ninth tab is refused; quitting and starting again from Applications restores the tabs.
5. Picture upright on the panel; on the ARC-D touch lands where the finger is.
6. Peak memory (`/proc/meminfo`, the cgroup's `memory.peak`): on the ARC-D with 1, 3 and 8 tabs of heavy sites; on the ARC-S with one page. No OOM kill of Nano's overlay; the limits are set from these numbers.
7. ARC-S: Select + R1 and a `target=_blank` link open no tab; no tab bar.
8. A login field opens Nano's keyboard masked; text arrives. A 480p video plays with sound.
9. Quick Menu over a page and Close App return home; B on the first page of the last tab returns home.
10. Without the package (a test image), the rows are gone.
11. Two tabs with a running animation: switching away and back, each goes on moving; closing the shown one, then the first one opened, crashes nothing and the pad still drives the page left.
12. Scrolled halfway down a long page: another tab and back, a discard (three more tabs) and back, and Close App and a start from Applications each return to the same place; following a link starts at the top.
13. A login is still there after a restart (the cookie jar, `text:/storage/.local/share/cog/cookies.txt`).
14. Sound (CU-IMAGE-MEDIA-2): a page that calls `decodeAudioData` on a WAV, an MP3 and an Ogg file (a web game that loads its sounds will do) gets past loading and plays them. In a page's console or a test page, `MediaSource.isTypeSupported('audio/webm; codecs="opus"')` and `...codecs="vorbis"` are true, and an Opus stream has sound. Links to an MP3 file with an ID3 tag, an Ogg Vorbis, an Opus and a FLAC file each play and seek. An internet radio stream (an Icecast or Shoutcast MP3 or AAC address in a page's `<audio>`) plays. A video at 1.5 speed keeps its pitch. The log has no "GStreamer element ... not found".

## Acceptance criteria

- [ ] The fragment and the three recipes exist; `BR2_PACKAGE_FFMPEG` stays off; `thimsy-cog` installs the marker.
- [ ] `cog.json` validates; `{url}` and `browser` are in the schema and `NanoEmuDefs`.
- [ ] `nano/NanoLowMem.h`, the `memAbove` condition and `Cap::BrowserTabs` exist with tests; `test_cog_patches.py`'s `test_lowmem_constant_agrees` passes.
- [ ] Linux writes `nano_browsers.txt`; the shared `launchUrl`, `ensureBrowserList` and `loadInstalledBrowsers` are unchanged; Android's build is unchanged.
- [ ] padd's BrowserMode sends Android's tab keys above the cutoff and none at or below it.
- [ ] Cog patches 0001-0005 carry SPDX lines and their host test passes.
- [ ] DECISIONS gets CU-BROWSER entries (tabs, the low-memory rule); FEATURE-GAPS S-27 and S-31 and PARITY updated; `firmware-sizes.md` records the size.
- [ ] `tests/run.sh cxx` and `tests/run.sh linux` pass; device checks 1 to 10 pass.

## Success criteria

- The Network column's browser rows open a usable browser on both ARC models instead of "No browser is installed."
- On the ARC-D the user opens, switches and closes tabs with the same buttons as on Android, and the tabs come back at the next start.
- On the ARC-S the browser shows one page and stays within memory.
- Images without the browser show none of its rows.

## Open questions

None open. Tabs are in the first release (Round 2, Q3) and follow the low-memory rule. Bookmarks, history and downloads stay out, as the earlier default had them; the owner's answer added tabs only.

### The whole plan (Linux parity, 2026-12-20, with the owner's answers)
| Item | PR | Design |
|---|---|---|
| 1 | #122 | Linux: first-boot setup finishes |
| 2 | #123 | Linux: ship the full systems list |
| 3 | #124 | Linux: build the light profile's emulator set in release images, and default only to installed emulators |
| 4 | #125 | Linux: launch games and apps from the Quick Menu over a game |
| 5 | #126 | Linux: power-hold menu at home and over a game |
| 6 | #127 | Linux: rows show only where their backend is in the image |
| 7 | #128 | Linux: Quick Resume for RetroArch games |
| 8 | #129 | Linux: volume and brightness bar over a game |
| 9 | #130 | Linux: the Control Center Screenshot tile |
| 10 | #131 | padd: block analog triggers during hotkey chords, and L2/R2 keys for unmerged axis-only pads |
| 11 | #132 | Linux: Button Map for the Flycast and Mupen64Plus standalones |
| 12 | #133 | Linux: turn on monitor modes and charging sounds; no screen lock sounds, as on Android |
| 13 | #134 | Linux: developer options (Stay Awake While Charging, Show Touches, Pointer Location) |
| 14 | #135 | Linux: USB debugging and the Type-C role switch |
| 15 | #136 | Linux: Black Frame Insertion |
| 16 | #137 | Linux: sharp bilinear set once (owner54), after SYNC54 |
| 17 | #138 | Linux: SeedlessDS as the DS emulator |
| 18 | #139 | Linux: a web browser (WPE WebKit with Cog, with tabs) |
| 19 | #140 | Linux: Keep Running in Background |
| 20 | #141 | Linux: per-app Screen Orientation |
| 21 | #142 | SeedlessDS: port the app's own screens to Linux |

Build order: #122, then #127; #123 with #124; #125; #126; #128; #131 and #132; #129, #133 and #130; #138 (SeedlessDS replaces the interim melonDS DS default), then #142; #139; #140 and #141; #134, #135 and #136; #137 once SYNC54 (#110 to #113) has merged. SeedlessDS's Linux code (#138, #142) lands in the owner's SeedlessDS forks; thimsy-os only packages it.

Low-memory devices (Android's cutoff, MemTotal of 1.3 GB or less; the ARC-S): no browser tabs and no Keep Running; going home closes the app.

Left to open PRs, with no new PR:
- Right-stick calibration after the SYNC54 merge: one added commit in the #110 to #113 stack, in which Linux reports the right-stick axes to the shared code (owner's choice, 2026-12-20). Planned, not pushed yet.
- Saturn (#119), the Linux installer (#115 to #118, #120), the CPU Quick Menu hold and text (#97, #100), auto-rotate (#96).
