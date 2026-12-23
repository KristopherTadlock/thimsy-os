# Linux: Black Frame Insertion
> Part of the Linux parity plan of 2026-12-20 (plan item 15 of 20). Implemented in the same PR (written, uncompiled on the host; CI compiles and runs the host suites); "As built" below records where the code differs from this design and why.

## Problem

On Android, Toolbox > Black Frame Insertion and two Settings categories (BFI, and BFI Flip Transition) turn on and tune SurfaceFlinger's black frames, which cut motion blur on a fast output. On Linux none of these rows shows, and nothing would act on them.

What Android has (nano-144 614ef51b and the shared Nano code):

- Toolbox: one on/off row, "Black Frame Insertion", `persist.gammaos.bfi.enable`, `false:Off,true:On` (`nano/NanoMenuPS3Menu.cpp:10395`).
- Settings > BFI: 11 rows (`nano/NanoMenuSettingsTree.cpp:324-350`, `gos_bfi`): Enable, Mode (`ctm|gamma|layer`), Preset, Pattern, Black Floor, Polarity Period (ms), Subframe Enable, Subframe Phase Step, Subframe Cadence Min, Seam Brightness, Seam Follow Brightness.
- Settings > BFI Flip Transition: 14 rows (`:351-380`, `gos_bfi_flip`, all `persist.gammaos.bfi.flip.*`).
- `Cap::Bfi` is true on every firmware device (`nano/platform/firmware/Capabilities.cpp:91`, in the block that returns true at `:112`), with no refresh gate: the rows show on every Android device, whatever its panel.
- The engine is GammaOS's SurfaceFlinger and CompositionEngine work, which this repository does not carry. Only context lines of it are in nano-144's patch (`patches/thimsy/0001-thimsy.patch`). They show that Android reads the keys on every composite: `Display.cpp` reads `persist.gammaos.bfi.subframe.enable`, `persist.gammaos.bfi.enable` and `persist.gammaos.bfi.mode` inside each composite (patch lines 303502-303504), and `SurfaceFlinger::composite` reads `persist.gammaos.bfi.enable` (line 305251). So a change on Android applies at once, over a running game. The same lines show a mode `re` that Nano's Mode list does not offer.

Evidence on linux-next 6355ac24:

- No Linux fragment supports the keys. `nano/platform/linux/Settings.cpp:221-222` includes `settings.d/bfi.inc` by `__has_include`; the file does not exist, so every row hides.
- `Cap::Bfi` is `marker("bfi")` (`nano/platform/linux/Capabilities.cpp:155`), installed by no package, and no Nano row reads the cap.
- `linux/src/libthimsy-plane` has no BFI code. Its flip interposers are `drmModePageFlip` (`src/shell/interpose.c:1390`), `drmModeSetCrtc` (`:1461`) and `drmModeAtomicCommit` (`:1819`); its own thread already makes solo commits (`src/shell/hook.c:213`, `:337-347`). It already watches the store live: an inotify watch on `persist.props`' folder re-reads settings on each change (`hook.c:139-175`, `W_SETTINGS`), which the shader keys use.
- Project docs call BFI Android-only: `docs/linux/FEATURE-GAPS.md:21` lists "SurfaceFlinger features (BFI, dual-stack)" under "Never on Linux", S-25 marks BFI "Not planned", and `docs/linux/global-shaders.md:75` says there is no BFI on Linux.

The panel. Both shipped devices have one Sitronix ST7701 panel with one mode, `rg_arc_mode` (480x640; ROCKNIX patch 0014, a copy under `linux/tests/fixtures/expected/gpl/generated/rk3566/linux/patches/04-device/`). The patch says it runs at 59.96 Hz, and the driver lists no other mode. The only other output is mini-HDMI (`HDMI-A-1`), whose modes depend on the monitor.

Owner decision (2026-12-20, after the first draft of this doc): "Always show it", like Android. The rows show on every Linux device, including the ARC's 59.96 Hz panel, with no refresh check, as `Cap::Bfi` does on Android. When BFI is on, the hook inserts black frames on whatever output is active. At 59.96 Hz this halves the shown frame rate and flickers at about 30 Hz; that is the user's choice, as on Android.

## Goal

On every Linux device, a player turns on Black Frame Insertion from the same rows as on Android, the change applies at once as on Android, and the plane hook shows black refreshes between content frames on the active output, whatever its refresh.

## Scope

- The hook's black frames for Enable, Mode and Black Floor, on any output.
- The rows on every Linux device, behind the `bfi` marker only, with no refresh check.
- Live application over a running game, as Android does.
- The Linux keys, the marker, tests, and the docs that say "Never on Linux".

## Not in scope

- Preset, Pattern and Polarity Period, the three subframe rows, the two seam rows and the fourteen BFI Flip Transition rows. Their meaning is defined by GammaOS's SurfaceFlinger code, which this repository does not carry, so they stay hidden until someone reads that source. This is the one gap from Android in this item.
- Mode `re`, which the Android engine knows and Nano's list does not offer.
- A refresh gate, a 2x rule or a photosensitivity warning: Android has none of them.
- Any change to Android's BFI.
- A Quick Menu or Control Center BFI tile (Android's SystemUI `GlobalBFITile` is Android's own).
- Nano's home: a menu needs no BFI.

## Proposed fix

### 1. What BFI does at each refresh

BFI shows a content frame for one refresh, then black for at least one refresh. On an output of at least twice the content rate (120 Hz with a 60 fps game) every game frame is shown, each followed by black. On an output near the content rate (the ARC panel at 59.96 Hz with a 60 fps game) only every other game frame can be shown: the picture runs at about 30 fps and flickers at about 30 Hz. Android shows the rows on every device and lets the user make that trade; Linux does the same.

### 2. The cap

- `Cap::Bfi` stays `marker("bfi")` (`nano/platform/linux/Capabilities.cpp:155`), with no runtime key and no refresh check, as on Android (`nano/platform/firmware/Capabilities.cpp:91`).
- No `sys.thimsy.display.bfi` key. Nano's Linux display (`nano/platform/linux/display/DisplayKms.cpp`) does not change.
- The hook logs the CRTC's refresh and the measured content rate once when BFI starts, for bug reports. It does not act on them.

### 3. The keys that port

New `nano/platform/linux/settings.d/bfi.inc`, every row behind `Cap::Bfi`:

- `persist.gammaos.bfi.enable` (Prop, as is). The Toolbox row and the BFI category's Enable.
- `persist.gammaos.bfi.mode`: on Linux `layer` is a black dumb buffer on the primary plane; `ctm` and `gamma` zero the CRTC's CTM or GAMMA_LUT for the black refresh where `sys.thimsy.display.colour` says the CRTC has them (DISPLAY-2). A Nano list row cannot hide single choices today, so a value the CRTC lacks falls back to `layer`, logged.
- `persist.gammaos.bfi.black_floor`: the black refresh's level, 0.0 to 1.0, as a grey fill of the dumb buffer (`layer`) or a scaled CTM (`ctm`).

| Keys | Rows | On Linux |
|---|---|---|
| `bfi.enable` | Toolbox, BFI > Enable | ported |
| `bfi.mode` | BFI > Mode | ported (`layer`, `ctm`, `gamma`) |
| `bfi.black_floor` | BFI > Black Floor | ported |
| `bfi.preset`, `bfi.pattern`, `bfi.polarity_period_ms` | BFI | hidden until GammaOS's source is read |
| `bfi.subframe.*` (3), `bfi.seam_*` (2) | BFI | hidden until GammaOS's source is read |
| `bfi.flip.*` (14) | BFI Flip Transition | hidden until GammaOS's source is read |

A hidden key reads as unsupported, so a value stored on Android is never half-applied. With the pattern unported, the hook uses one pattern: one content refresh, then black refreshes until the next content frame is due, and always at least one black refresh.

### 4. The hook (libthimsy-plane, MIT)

- A pure core module, `src/core/bfi.c` and `bfi.h`: given the output refresh, the vblank sequence and the time of each game flip, it says what each vblank shows (content or black) and which game frame, if any, is dropped. Host-tested in `tests/core_test.c` with an injected clock, as `shadestate` and `menu` are.
- `src/shell/bfi_kms.c`: one black dumb buffer per CRTC size, made the first time BFI turns on (`menu_kms.c` already makes dumb buffers on the game's fd). After each content refresh, the hook's thread queues a solo commit of the black buffer (or the zero CTM) for the next vblank. With the atomic cap the commit carries only the primary plane's `FB_ID` (or the CRTC's `CTM`); without it, `drmModePageFlip` of the black buffer.
- Pacing, so the game keeps its speed. A game flip that arrives while a black refresh is due is held as the pending frame; a newer flip replaces it, and the replaced frame is dropped. The pending frame is shown at the next content refresh. A dropped frame's page-flip event is delivered to the game at the vblank where it would have shown, through an interposed `drmHandleEvent` (new: the hook delivers no events of its own today), so the game is not slowed and its audio does not stretch. RetroArch's and SDL's KMS backends read events through `drmHandleEvent`; each shipped emulator is confirmed in device check 4. A game that reads the DRM fd itself falls back to the pause gate's hold (`hook.c`), which slows it to the shown rate, logged once.
- Live, as on Android: the three keys join what the settings watch re-reads (`hook.c:139-175`). Turning BFI on mid-game starts the cadence at the next content flip; turning it off or changing Mode or Black Floor takes effect at the next vblank. The dumb buffer is made lazily on first use and kept for the launch.
- With a menu that pauses the game, BFI stops (the menu plane is drawn on a still frame) and resumes when it closes; a banner or the volume bar over the running game does not stop it ("As built"). With a global shader on, the black refresh replaces the shaded copy, so the shader runs once per shown content frame.
- Marker: `linux/package/libthimsy-plane/libthimsy-plane.mk` installs `/usr/share/thimsy/features/bfi` beside `refresh-lock` (lines 71-78), so `Cap::Bfi` is true on every image that ships the hook.

## Dependencies

- Plan item 6 (Hide rows that have no Linux backend): with this item the BFI rows have a backend and show on every device once the marker is installed.
- Plan item 12 (monitor modes): not needed. With it, a monitor's 100 Hz or faster mode gives BFI with every game frame shown; without it, BFI runs on whatever mode is active.
- Plan item 19 (Keep Running in Background): a game sent to the background stops flipping; the hook stops BFI while its game has no CRTC and starts again when it is in front.
- Plan item 20 (Per-app Screen Orientation): a rotated output changes the CRTC's size; the black buffer is made at the CRTC's size, so rotation needs no extra rule, but its tests cover a rotated mode.
- Open PRs: none touch libthimsy-plane's flip path. SYNC54 (#110-#113) brings no BFI change.

## Risks

- Flicker and photosensitivity: at 59.96 Hz BFI flickers at about 30 Hz, a rate that can trouble photosensitive players. Android shows no warning and no gate, so Linux matches Android: no warning, and BFI is off by default (`bfi.enable` false). PARITY records that Linux adds no warning by the owner's rule.
- Brightness halves or worse with BFI; Android has the same trade-off, and Black Floor softens it.
- At the panel's rate half of the game's frames are dropped, so motion looks less smooth. That is the documented trade, as on Android.
- Event delivery: an interposed `drmHandleEvent` that delivers an event late or twice can stall or confuse a game. The core module decides each event's vblank, and the shell tests cover both flip kinds. A game outside that path falls back to the hold, which slows it.
- Timing: a solo commit that misses its vblank shows the content frame twice, a visible stutter. The core module counts misses and turns BFI off for the launch after 3 in one second, logged.
- Mode `ctm` needs a property blob per black refresh; on VOP2 a CTM change may not take effect at the next vblank (unverified). `layer` is the safe default on Linux.
- Live changes add one re-read per store change; the watch already filters events to the keys the hook reads.

## Testing

### Host

- `linux/src/libthimsy-plane/tests/core_test.c`: cadence at 120 Hz with 60 fps content (content, black, content, black, no frame dropped); at 59.96 Hz with 60 fps content (content, black, content, black, every other game frame dropped, each dropped frame's event at the vblank it would have shown); at 100 Hz with 60 fps content (always at least one black refresh after each shown frame); the miss counter turns it off; the menu stops it and its close resumes it.
- `tests/shell_test.c` with `tests/fake/fake_kms.c` (`make check-shell`): at a fake 59.96 Hz mode and a fake 120 Hz mode, a legacy game and an atomic game each get one flip event per flip, on time, with black commits between shown frames; a game that bypasses `drmHandleEvent` falls back to the hold; with `bfi.enable` false no extra commit is made and no thread wake (the hidden-costs-nothing rule); writing `bfi.enable` mid-run through the fake store starts and stops the cadence without a relaunch.
- `nano/platform/linux/tests/settings_bfi_test.cpp` (via `tests/mk.d/bfi.mk`): the three ported keys are supported with the marker alone, whatever the display reports; every other `bfi.*` key is not.
- `capabilities_test.cpp`: `Cap::Bfi` is the marker alone.
- `tools/nano-tree/tests/test_registries.py` and `settings_reg_nano_test` stay green.

### Device (RG ARC-D / ARC-S)

1. ARC-D and ARC-S on the panel: the Toolbox row and Settings > BFI (Enable, Mode, Black Floor) show; no other BFI row shows.
2. On the panel, BFI on, a 60 fps 2D game: black refreshes show between frames, the picture flickers and runs at about 30 fps as expected, the game runs at full speed and RetroArch's audio does not crackle. Repeat with Mode `layer` and with Black Floor at 0.2.
3. With the game running, turn BFI off and on from the Quick Menu's Toolbox row: the change shows at once, with no relaunch.
4. On the panel with BFI on, one game in each shipped emulator: the game keeps its speed; record any that logs the fallback hold.
5. Docked to a monitor that offers 120 Hz, if a 100 Hz or faster mode lights (record what `modetest -c` lists): the same rows show; a scrolling test shows less blur and no tearing.
6. Open the Quick Menu with BFI on: the menu shows steadily; closing it brings BFI back.

## Acceptance criteria

- [ ] `settings.d/bfi.inc` has only `bfi.enable`, `bfi.mode` and `bfi.black_floor`; `Cap::Bfi` is `marker("bfi")` alone; there is no `sys.thimsy.display.bfi` and no refresh check anywhere.
- [ ] `src/core/bfi.c` and `src/shell/bfi_kms.c` exist with host tests that run the cadence at 59.96 Hz and 120 Hz; `bfi.enable` off adds no commit and no thread wake.
- [ ] Dropped frames get their flip events on time through the interposed `drmHandleEvent`, with the hold as the logged fallback.
- [ ] The three keys apply live through the hook's settings watch.
- [ ] libthimsy-plane installs the `bfi` marker.
- [ ] DECISIONS records "Always show it" (2026-12-20); FEATURE-GAPS S-25 and line 21, PARITY and `global-shaders.md` 75 say the same; PARITY records the hidden keys as the one gap and that neither build warns.
- [ ] Host suites pass (`tests/run.sh cxx`, including libthimsy-plane's `check` and `check-shell`); device checks on the ARC panel recorded.

## Success criteria

- On the ARC panel, the Toolbox row and Settings > BFI show as on Android; turning BFI on inserts black frames at once, with the flicker and halved shown frame rate that 59.96 Hz implies, and the game keeps its speed.
- Docked to a faster output, the same rows give BFI with less motion blur.

## Open questions

- Settled (owner, 2026-12-20, same as Android): "Always show it". The rows show on every Linux device, including the ARC panel, with no refresh gate, no 2x rule and no warning; the hook inserts black frames on whatever output is active.
- Settled (owner, 2026-12-20, same as Android): changes apply live over a running game, because Android's SurfaceFlinger reads the keys on every composite (patch lines 303502-303504 and 305251).
- Settled: Enable, Mode and Black Floor first. The other 22 keys stay hidden until someone reads GammaOS's SurfaceFlinger source, which this repository does not carry; that is the one gap from Android.

None open.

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

## As built (2026-12-21)

The code follows the design above, with these differences, each for a reason the review of the first implementation found (PR #136):

- **Every flip is held while BFI runs, and the hook's thread alone commits.** The thread waits for each vblank (`drmWaitVBlank`, without the hook's lock) and commits the next refresh right after it, so each commit lands on the next vblank and never on one still pending (a NONBLOCK commit made while another is pending is refused with EBUSY). A cadence kept by `poll()`'s millisecond timeout drifted against the real refresh. The core (`src/core/bfi.c`) decides per vblank; the shell reports what it actually put on screen (`tp_bfi_shown`, `tp_bfi_content_shown` for a frame that passed through, such as a set-CRTC game's), so a refused content commit is tried again at the next vblank and dropped (its event still sent) after two refusals.
- **The hand-over when BFI stops.** Turned off (or the menu up), the thread's next tick sends the held frame or takes the black away, and that commit is pending until the vblank after. The game's flips are still held until it has landed, or, when a frame was sent, its event comes only then; so the game's first flip of its own never meets the hook's commit (it would be refused with EBUSY for a whole refresh). The interposers' fast check goes off once the thread has nothing left.
- **Held frames go through the interposers' own frame paths** (`tp_flip_game_frame_locked`, `tp_commit_game_req_locked` in `interpose.c`): the global shader, the turned copy, the plane's rectangle and the menu apply to every frame shown and to no frame dropped.
- **Pacing.** A held flip's event is synthetic: queued for the first vblank after the flip (where the frame would have shown without BFI) and given by the interposed `drmHandleEvent`. To wake a game blocked in `poll()` on its DRM fd, the hold asks for a vblank event carrying the hook's own cookie (`DRM_VBLANK_EVENT`); `drmHandleEvent` swallows it. The frame itself is then committed with no event. Until the game has called `drmHandleEvent` once (its first frames), a held frame keeps its own event, so a game that reads the fd itself is never sent an event it does not know: it runs at the shown rate (the slowed fallback, logged once). An event owed to a game that calls `drmHandleEvent` and left untaken for 30 refreshes (not 3: a slow frame is not a bypass) turns the same fallback on for the launch, and the events still owed ride on the hook's next commits. The refreshes while BFI is stopped do not count (a game gated under the Quick Menu takes its event when it goes on), and after 30 of them with nothing else left the thread sleeps; the event stays queued for the game.
- **A vblank wait that fails** (the CRTC off, a driver without working vblanks) leaves the cadence to the clock. No wake-up event comes then either, so the synthetic events still queued ride on the hook's next commits and held frames keep their own. The wait is tried again after a second, then after twice as long each time, up to a minute.
- **A stalled game** (no flip for two content intervals: paused, loading) has its last frame shown again, then black, as SurfaceFlinger's BFI keeps compositing it, instead of a black screen. While BFI runs, the shader's re-shade of a paused game becomes the frame the next repeat shows, so the thread stays the only committer.
- **Modes ctm and gamma** need an atomic game (the black refresh and the colour's return are atomic commits); a legacy game gets layer, logged. The content refresh after a ctm or gamma black carries the colour file's CTM and GAMMA_LUT in the same commit as the frame (`tp_colour_add_locked`, a plan kept until the file changes), and turning BFI off puts them back in one commit (a blocking one when the non-blocking one is refused behind the game's own commits, since the game's commits never carry the colour). Where no commit of the hook's is to carry it (a frame that was not held, a mode set, a legacy flip of a game that was atomic, the EGL display or GBM device destroyed), the colour goes back at once by blocking property sets (`tp_colour_set_locked`).
- **A mode set, or the CRTC turned off**, starts the cadence again at the next held flip: nothing, not even black, is committed until then. The mode's size and refresh are read again there, and each time BFI starts.
- **Shown frames are copies.** The synthetic event tells the game its frame was shown at the vblank where it would have been without BFI, and the game then reuses its previous buffer (GBM hands back the oldest free one), which BFI may still have on screen. So BFI never scans out a game's own buffer: a held frame is shown from the shader's output, the turned copy, or else a plain copy into the turn's scanout buffers (`tp_bfi_copy_frame_locked`, one GPU copy per shown frame, none for a dropped one). If the copy cannot be made (logged once), BFI shows the game's buffers.
- **Fences.** An atomic game whose commits set `IN_FENCE_FD` or `OUT_FENCE_PTR` is never held: the fence fd may be closed once the call returns, and the kernel writes the out-fence into the game's memory at the commit. BFI is off for that launch (logged; shell scenario `bfi_fence`). The same goes for a frame that sets a property blob of the game's own (a CTM or GAMMA_LUT), which the game may destroy once the call returns (`bfi_blob`); clearing one (0) is held as usual. A held frame is dropped when the game removes a framebuffer it puts on any plane (`bfi_overlay_fb`).
- **The black buffer** is at least the mode's size and the shown frame's, in the shown frame's format (a legacy flip may not change the format), made again only when too small or of another floor.
- **Off costs nothing**: the interposers pay one atomic load, `drmHandleEvent` two, the thread is never woken. A menu that pauses the game, the CPU Quick Menu between its show and hide, or an overlay with no plane of its own (`tp_menu_stops_bfi`; a connected rescue link alone is not a menu) and Dual-Stack Display's stacked view stop BFI (PARITY section 2).
- **Over the running game** (banners, the volume bar, Show Touches; overlay.md path (a)) BFI goes on: the frames it shows carry the menu plane's changes as the game's own flips do, a stalled game's repeats too (`tp_menu_bfi_repeat_locked`), so the thread stays the only committer. In Modes ctm and gamma the overlay's plane goes black with the CRTC, as a composited one does on Android.
- **Misses** are refused black commits (3 in a second turn BFI off for the launch); a commit that latches a vblank late is not detected.
- Host tests: `tests/core_test.c` (`test_bfi`) and `tests/shell_test.c`'s `bfi_*` scenarios over the fake's new vblank clock and events (`fk_crtc_refresh_mhz`, `fk_strict_flips`, `fk_read_events`).

---
_Generated by [Claude Code](https://claude.ai/code)_