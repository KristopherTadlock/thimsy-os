# Subsystems

The source files group into 15 subsystems. Each file has a single clear role.
Deep-dive docs for individual subsystems live under `docs/` and are linked as they land.

## Core menu + rendering infrastructure

- `main.cpp` — process entry; arg parsing (`--overlay`), DRM/binder init, runner setup.
- `NanoMenu.h` / `NanoMenu.cpp` — the central `NanoMenu` class (all state) + the render
  thread and frame loop. See [ARCHITECTURE.md](ARCHITECTURE.md).
- `NanoMenuRender.cpp` — EGL/GLES2 frame assembly, the `render()` dispatcher, quad/text
  primitives, FBO management, and the DSi `renderNds*` family.
- `NanoMenuInput.cpp` — gamepad/touch dispatch, D-pad repeat/acceleration, per-theme nav
  routing, BT low-power gate.
- `NanoMenuState.cpp` — legacy text-menu state model (not part of the XMB theme dispatch).
- `NanoMenuSystem.cpp` — system polling (battery, time, volume, brightness), slider HUD.
- `NanoMenuDrm.cpp` / `NanoMenuDrm.h` — DRM/KMS presentation, rotation matrix, sleep.
- `NanoMenuRgbFollow.cpp` — GammaRGB LED ambient-follow sampler.
- `NanoMenuXmb.cpp` — XMB nav bindings + the `XmbSystem` model (systems/ROMs persistence).
- `NanoDisplayTarget.cpp` / `.h`, `NanoDisplayTargetSf.h` — the display Nano draws on:
  one screen at a time, display 0 (see ARCHITECTURE.md).
- `NanoScreenCal.cpp` / `.h`, `NanoBaseparam.h` — the RG DS's Screen Calibration, and its records in
  Rockchip's baseparameter partition.
- `NanoScummvmList.cpp` / `.h` — the one system not scanned from ROM folders: while ScummVM's
  player is the ScummVM app, its games are ScummVM's own game list (see ARCHITECTURE.md).
- `NanoMenuShaders.cpp` / `.h` — GLES2 program sources + compilation.
- `NanoMenuEffects.cpp` — procedural/particle wallpaper effects; `NanoEffectSteps.h`: how far the particles move in a frame.
- `NanoMenuOverlay.cpp` — in-game overlay lifecycle (blur capture, Z-order, translucency).
- `NanoMenuUtils.h` — path/storage inline helpers.

## PS3 XMB visuals + layout

- `NanoMenuPS3Layout.cpp` — the adaptive `LAYOUT_*` model (virtual space -> any panel).
- `NanoMenuPS3Bg.cpp` / `.h` — per-month gradient + cloth wave (cached FBO, tonemap).
- `NanoMenuPS3Particles.cpp` / `.h`, `NanoMenuPS3ParticleCloud.h` — glitter particle field.
- `NanoMenuPS3Icons.cpp` — glass icon relight (normal map, fresnel).
- `NanoMenuSbIcons.h` — the DSi status bar's five pictures, embedded.
- `NanoMenuPS3IconGrid.cpp` — the icon picker of a game system, its pictures decoded as they are shown; `NanoIconGrid.h` its cells, rows and highlight.
- `NanoMenuPS3Globe.cpp` / `.h` — 3D Earth for the timezone screen.
- `NanoMenuPS3Menu.cpp` — the XMB home render, the shared model builders, the nav verbs,
  the settings-binding table, the per-item Options menu. The largest file; the model heart.
- `NanoMenuPS3Data.h` — the static PS3 XMB category/item tree.
- `NanoMenuPS3Clock.cpp`, `NanoMenuPS3ClockGlyphs.h` — the PSP-style clock + timezone globe.
- `NanoMenuPS3Boot.cpp` — per-theme sfx dispatchers, DSi ambiance, early-boot audio hold/hand-off.
- `NanoMenuPS3EmuCatalog.cpp` — Daijishou platform catalog parser (emulator resolution).
- `NanoMenuPS3Folder.cpp` — folder picker (mounts, SMB, USB) for ROM/media import.

## Home themes (skins over the shared model)

- XMB — in `NanoMenuPS3Menu.cpp` (canonical).
- DSi — in `NanoMenuRender.cpp` (`renderNds*`).
- Minima — `NanoMenuMinima.cpp`.
- ES-DE engine — `NanoThemeEngine.cpp` (renderer + nav) / `NanoEsdeTheme.h` / `.cpp`
  (GL-free parse model; the parser is `rust/crates/nano-core/src/esde_theme.rs`). See [THEME_SYSTEM.md](THEME_SYSTEM.md),
  [THEME_ENGINE.md](THEME_ENGINE.md), and [theme-engine/IMPLEMENTATION.md](theme-engine/IMPLEMENTATION.md).

## Media library + playback

- `NanoMenuMusic.cpp`, `NanoMenuMedia.cpp` — music library + generic async media scanner.
- `NanoMediaKeys.h` — what a Bluetooth remote is told of the player, and how its buttons are taken (used by `NanoMenuMedia.cpp`, `NanoMenuInput.cpp` and `NanoMenuMusic.cpp`).
- `NanoM3u.h`, `NanoM3uFile.h` — a music playlist that is the player's `.m3u` file, read and changed (Rust: `m3u.rs`, `m3u_file.rs`).
- `NanoMenuMusicCanyon.cpp` / `.h`, `NanoMenuMusicGlobe.cpp` / `.h`,
  `NanoMenuMusicGlobeScenes.h` — music visualizers.
- `NanoCanyonGround.h` — how wide Canyon's ground is and how it moves while landscapes fade.
- `NanoMenuAudioBands.cpp` / `.h` — FFT band tap for visualizers.
- `NanoMenuPhotos.cpp` — photo library + full-screen viewer.
- `NanoMenuVideo.cpp` — video library UI + playback screen.
- `NanoMenuRadio.cpp`, `NanoMenuIptv.cpp` — internet radio + IPTV.
- `NanoMenuSearch.cpp` — global search across library/media/settings.

## Audio + video engines

- `NanoAudio.cpp` / `.h` — standalone audio decode (AMediaCodec worker + AAudio, FFT).
- `NanoAudioCore.h` — its plain parts: sample ring, position clock, callback gate, menu sound voices, WAV (host-tested).
- `NanoVideo.cpp` / `.h` — hardware video decode (AMediaCodec -> GLConsumer surface).

## Demuxers + codecs

- `NanoTsPacket.h`, `NanoTsRead.h`, `NanoTsDemux.cpp` / `.h`, `NanoTsDescramble.cpp` / `.h` — MPEG-TS demux + CA masking (the reading in Rust: `ts_read.rs`, `ts_read/`).
- `NanoAviFile.cpp` / `.h` — RIFF/AVI container parser (Rust: `avi_file.rs`; host-tested); `NanoAviDemux.cpp` / `.h` — plays from it.
- `NanoHls.cpp` / `.h`, `NanoIcyDemux.cpp` / `.h` — HLS fetch (Rust: `hls.rs`, `hls/ring.rs`; the thread and the connections in C++) + raw stream demux.
- `NanoDvbSub.cpp` / `.h`, `NanoCea608.cpp` / `.h` — subtitle/caption decoders (Rust: `dvb_sub.rs`, `cea608.rs`); `NanoMkvText.h`, `NanoVidContainer.h` — a film's own subtitles and the bounds of its tables (Rust: `mkv_text.rs`, `vid_container.rs`).
- `NanoMediaFetch.h`, `NanoStreamList.h`, `NanoHttpAddress.h`, `NanoLogUrl.h` — what a stream, a station or a list is asked for, and how its answer is read (Rust: `media_fetch.rs`, `stream_list.rs`, `http_address.rs`).
- `NanoAc3.cpp` / `.h` (over vendored `liba52`), `NanoAacDec.cpp` / `.h` — audio codecs.

## On-screen keyboard

- `NanoOsk.cpp` / `.h`, `NanoOskTypes.h`, `NanoOskInput.h`, `NanoOskLayouts.h`,
  `NanoOskLayoutsExtra.h` — engine + layouts.
- `NanoOskHangul.h`, `NanoOskKana.h`, `NanoOskKanji.h`,
  `NanoOskPinyin.h` — per-script input methods.

## Game runners

- `LibretroRunner.cpp` / `.h`, `libretro.h` — libretro core driver.
- `NanoPreviewRules.h` — what Quick Resume's preview may load, and when it may write over the player's state and battery save (`LibretroRunner`).

## Content scraper

- `NanoScraper.cpp` / `.h` — scraper engine (ScreenScraper / TheGamesDB fetch, cache).
- `NanoMenuScraper.cpp` — scraper UI + manifest (`ScrapeEntry`, index.json, art textures).
- `NanoScraperDevCreds.h` / `.gen.h` — compiled-in obfuscated credentials.

## Network, shares, OTA

- `NanoMenuNet.cpp` — Wi-Fi/BT status + icons.
- `NanoWizText.h` — where the texts of the Wi-Fi and Bluetooth setup pages go: wrapping, row heights, scrolling (its painters are in `NanoMenuPS3Menu.cpp`).
- `NanoMenuShares.cpp` — network shares editor (delegates to gammaos-sharefs).
- `NanoMenuOta.cpp`, `NanoOtaRules.h`, `NanoOtaCheck.cpp` / `.h` — OTA check + update UI.

## Settings

- `NanoMenuSettings.cpp`, `NanoMenuSettingsTree.cpp` / `.h`, `NanoMenuSettingsRender.cpp`
  — settings tree, bindings, and rendering (the legacy tree; the XMB path reuses the
  read/write primitives).

## File management + setup

- `NanoMenuFileExplorer.cpp`, `NanoFileExplorerRules.h` — the File Explorer, and its rules for what is never deleted and where a paste goes (host-tested).
- `NanoMenuSetupWizard.cpp` — first-boot wizard.
- `NanoMenuPrograms.cpp` — Settings > Programs: the programs that are files on the games drive, to remove or get back (Linux only; `platform/seams/Programs.h`).
- `NanoScanRules.h` — the folders of a drive that no scan for games, pictures, music or videos enters (host-tested).

## Strings + i18n

- `NanoMenuStrings.cpp` / `.h` — UI string table.
- `NanoI18n.cpp` / `.h` — runtime translation loader (per-language JSON; the reading is `rust/crates/nano-core/src/i18n.rs`).

## Hardware audio

- `NanoBootChime.cpp` / `.h` — direct-ALSA early menu audio (before boot completes).
- `NanoEarlyAudio.h` — when that audio may have the sound card (on the ES-DE home only until the audio service is up, never in the overlay) and how loud it is.
- `NanoMenuSounds.h` — when the DSi home's Menu Music opens and closes, and when an ES-DE theme's sound is loaded.
- `NanoBtStable.cpp` / `.h` — A2DP stability monitor.
- `NanoBacklight.h`, `NanoSliderHud.h` — backlight + slider HUD helpers.

## Support + vendored

- `NanoJson.cpp` / `.h` — lightweight JSON parser (no-throw).
- `stb_image.h` — single-header PNG/JPG decoder.
- `xmb_icons.h` — XMB icon atlas metadata.
- `liba52/` — vendored AC-3 decoder (static `liba52_nano`).

## Build

`Android.bp` defines the `gammaos-nano` binary (ThinLTO, Cortex-A55 tuning, `-O3`
`-ffast-math`), the vendored static libs and
~20 `prebuilt_etc` asset packages (fonts, wave/gradient/icon/normalmap/glass
textures, globe maps, RetroArch + UI icons, DSi assets, Daijishou catalogs, i18n JSON,
player/photo icons, backgrounds). Assets install to `/system/etc/nano_xmb/` and
`/system/etc/gammaos-nano/`; loaders check `/data/system/nano_xmb/` first for dev pushes.
