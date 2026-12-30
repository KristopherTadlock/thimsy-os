# Host scenarios for nano-headless

`docs/linux/IMPLEMENTATION.md` D.3. Each `*.jsonl` file here is one scenario: Nano's real code
(`nano_core` over the host platform and the GL stub) booted in a jail and driven like a user would,
checked through what Nano writes and does. `tests/run.sh scenarios` builds `nano-headless` (which
needs the libraries of `nano/test/host/DEPS.md`) and `thimsy-shade-settings`, then plays
every file but those of `pending.json` through `tests/e2e/test_nano_headless.py`; that mode never
skips, so a guard refusal, a missing library or a jail the machine cannot make fails it. It also runs that
file's tests of the runner itself, where a stand-in for Nano crashes, hangs or leaves. CI plays them
on every pull request (`host-tests.yml`, "Host scenarios"). (`slow` mode plays them too, skipping
while `nano-headless` is not built.) The parser and runner are `tests/e2e/nano_scenario.py`; the
jail is `tests/e2e/nano_jail.py`.

`pending.json` names the scenarios that cannot pass yet, each with the reason. They are parsed, and
played only when `THIMSY_SCENARIO=<name>.jsonl` names one.

The same scenarios run before and after each G7 step (the platform interfaces), so a move behind
`NanoPlatform.h` keeps Nano's observable behaviour (H.5).

## How a scenario runs

1. The runner builds a jail: a temporary root with the Linux image's layout (`/data`,
   `/system/etc`, `/sdcard`, the property store under `/run/thimsy/props` and
   `/storage/.config/thimsy/persist.props`, a fixture drive `/storage/1234-ABCD` with `ROMs/` and
   `ES-DE/`), and `/dev/input/eventN` FIFOs for the fake input devices. Assets come from
   `THIMSY_NANO_ASSETS` (the output of `nano_tree.py export-assets`), fonts from `THIMSY_NANO_FONTS`.
2. It writes the boot properties (`persist.gammaos.nano.mlockall=0`, `setup_done=1` so that Nano
   boots to the home and not into the setup wizard, then the scenario's), the boot files, and nano-headless's host config (`nano/platform/host/HostConfig.h`).
3. It starts `nano-headless` in the jail (user, mount and pid namespaces, chroot; ASan with
   address-space randomisation off), and plays the steps.
4. At the end it sends `quit`, waits for Nano to exit, and fails the scenario if Nano ran a shell
   command no rule answers, on its way out included (the host's shell gate never executes anything:
   it records the command and answers from the rules), if a `capture` was not written, or if
   nano-headless refused a control line (`control_error`: the step did nothing). If Nano does not
   exit, the runner lists its threads and aborts it, so the failure shows where the main thread waits.

Nano may end only where the scenario has it end: at a `quit`, before an `expect` with `"exited": true`,
or after a launch (not with `overlay`, whose Nano stays). Before every step and at the end the runner
fails a scenario whose Nano has ended anywhere else, with status 0 too: what it did before would go on
meeting the steps that follow. After such an end only checks can follow, no step Nano must take
(`press`, `events`, `feed`, `frames`, `barrier`, `capture`).

`sys.boot_completed` is 0 at the start and the host sets it at Nano's first frame, as Linux does; the
ROM scan starts after it, so a scenario waits a second or two before it opens a system.

Nano runs on real time; there is no fake clock. Deadlines are generous (`within_ms`, default
10 000 ms; `THIMSY_HEADLESS_TIME_SCALE` multiplies them), so a slow `-O0` ASan build does not flake.
A scenario that needs exact frames turns the frame barrier on and releases frames one by one.

## The format

JSON lines, one step per line. Blank lines and lines starting with `#` or `//` are comments. Each
step is an object with exactly one step key, plus optional modifiers: `within_ms` (the step's
deadline, on the steps that wait), `hold_ms` (`press`), `device` (`press` and `events`: the node, one of
`boot`'s, default the first) and `note` (ignored; says why). The first step is `boot`, and only the
first.

A typing mistake is refused when the file is read, since it could make a check pass: a member that a
step or one of `boot`'s objects does not have, one of the wrong type (`"false"` for `false`), one named
twice in an object, or an empty text to look for. A path is an absolute path in the jail without `..`;
the event log's and the property store's files are the runner's own (`props`, `set_prop`). The names in
an event condition are held to the host's sources by `test_nano_headless.py`.

A step that waits holds at once when the thing has already happened in this Nano process, so one that
means "again" or "afterwards" says after what (`after`, `expect_order`). A check that something did
not happen (`none`, `expect_no_event`, `expect_no_launch`, `expect_no_shell`) also holds at once: wait
before it.

| Step | Value | Does |
|---|---|---|
| `boot` | object, below | sets the jail up and starts Nano |
| `expect` | object: `present_count_at_least` N, `prop` {cond}, `event` {fields}, `after` {fields}, `none` {fields}, `exited` bool | waits until all of them hold; `after` (with `event`): the event comes later than the last event matching it, e.g. a show after a hide; `none`: no event of the current process matches it (holds at once: wait first) |
| `expect_prop` | {cond} | waits until the property's value (as the store keeps it) matches |
| `expect_persist` | {cond} on a `persist.*` key | waits until `persist.props` on disk holds it |
| `expect_file` | `{"path": "/data/..."}` with one of `"contains": text`, `"lacks": text`, `"equals": text` and `"exists": bool` (false: nothing of that name, a folder neither) | waits for a file in the jail (links followed as Nano sees them) |
| `expect_launch` | `{"kind": "Core"\|"Package", "core", "rom_endswith", "package"}` | waits until the fake launcher records a launch with those values (below) |
| `expect_no_shell` | list of command prefixes | fails if any shell command so far starts with one |
| `expect_order` | list of two or more event conditions (`{fields}`, each with `ev`) | waits until events of the current Nano process match them in that order, each after the one before; the next `expect_order` looks only past the last event this one matched |
| `expect_no_event` | event condition (`{fields}` with `ev`) | fails if an event of the current Nano process matches it, counting from the first event the last `expect_order` matched (from the process's start before any) |
| `expect_no_launch` | `true` | fails if the fake launcher recorded a launch since this Nano process started, or since the launch the last `expect_launch` matched (put a `wait_ms` before it) |
| `expect_shader` | `{"enabled": bool, "type": name\|"off"\|"unknown", "params": {suffix: number}, "orientation": "auto"\|"vertical"\|"horizontal"}` | waits until libthimsy-shade's runner reads these from the jail's store: `thimsy-shade-settings` (`make -C linux/src/libthimsy-shade tools`), named by `THIMSY_SHADE_SETTINGS`, on `persist.props` and the run dir |
| `press` | key name or code | key down, `hold_ms` (default 80), key up, each followed by `SYN_REPORT` |
| `events` | list of `[type, code, value]` | writes the events to `device` (default the first) as they are, no `SYN_REPORT` added: type `SYN`, `KEY` or `ABS`, code a key name (`BTN_TOUCH`), an axis (`MT_SLOT`, `MT_TRACKING_ID`, `MT_POSITION_X`, `MT_POSITION_Y`, `MT_PRESSURE`, `MT_TOUCH_MAJOR`), `REPORT` or `DROPPED`, or a number. A touchscreen's contacts (parity-13) |
| `feed` | list of `{"summon": 1\|2\|3}`, `{"press": key, "hold_ms": N}`, `{"event": [type, code, value]}` | writes the events into the menu feed (`nano/platform/host/FakeMenuFeed.h`), padd's tap on Linux: a summon record (type 0xF5, code the summon: 1 Quick Menu, 2 Applications, 3 button map), a key down and up each followed by `SYN_REPORT`, or any event. Nano reads them only while it holds the game's input (`drop_input`); before that they are dropped, as Linux's standby read drops them |
| `barrier` | bool | turns the frame barrier on (each present then waits for a grant) or off |
| `frames` | N | grants N presents and waits until they happened (barrier on) |
| `capture` | file name, `.ppm` | the next present is written to `<jail>/run/thimsy/headless/<name>` (binary PPM, top row first) |
| `wait_ms` | N | sleeps |
| `set_prop` | {key: value} | writes properties as another process would (the store watches) |
| `write_file` | `{"path": "/storage/...", "text": text}` | writes a file while Nano runs, as a computer copying a game does; not among the image's folders or the runner's files |
| `child_exit` | `{"status": 0, "after_ms": 500}` | the launched game ends (`status` can only be 0: Nano is not told it): waits for Nano to exit after a launch, then starts it again in the same jail, as the session would |
| `quit` | `true` | asks Nano to exit and waits for it |

A condition `{cond}` is `{"key": K}` with exactly one of `"equals": text`, `"contains": text`,
`"endswith": text` or `"nonempty": bool`. An `event` condition matches an event of the current
Nano process whose fields equal the given ones, e.g. `{"ev": "grab", "on": true}`.

`boot` takes:

- `props`: {key: value}. `persist.*` keys go to `persist.props`, `ro.*` to the run dir's `ro/`, the
  rest one file per key, as `thimsy-prop boot` and the store write them.
- `devices`: the fake input devices, default one pad: `{"node": "event0", "name": "Thimsy Gamepad",
  "bus": 6, "vendor": 21576, "product": 1, "version": 1, "keys": [names or codes], "abs": [{"code":
  "HAT0X", "min": -1, "max": 1}, ...]}`. FakeEvdev answers Nano's `EVIOCG*` ioctls from it.
- `display`: `{"width", "height", "refresh_hz", "count", "rotation", "pace", "late_ring"}` (default 1280x720 at
  60 Hz, one display; `late_ring`: the first picture is shown before the ring's other buffers are made, as
  on Linux).
- `shell`: `{"rules": [{"match": prefix, "exact": bool, "status": 0..255, "stdout": text}],
  "default_status": 127, "unexpected": "fail"|"allow"}`. A command matches the first rule whose
  `match` begins it (equals it, when `exact`). After a scenario's rules come the runner's own
  (`SETTINGS_RULES`), for the `settings` commands the shared code still runs (rotation, text size).
- `barrier`: start with the frame barrier on.
- `files`: {absolute jail path: text}, written before Nano starts (ROMs, ES-DE files, state files).
  A file under `/system/etc/` is added to the image's (mounted over the assets); the image's other
  folders (`/system`, `/usr`, `/etc`, `/opt/nano`) take none, and the parser refuses it.
- `record_props`: key prefixes logged as `prop` events (default every key).
- `emulators`: `{"cores": [...], "apps": [...], "defaults": [{"system", "core", "package",
  "intent"}]}`, the emulators that run here and the image's defaults (`FakeEmulators.h`, W8-EMU).
  Left out, no core and no app runs, so a scenario that launches lists its core. `"choices_ready":
  true` lets the split-off folders heal run (false by default); `"catalog_app_ready": true` counts a
  listed app as ready in the emulator catalog, as Linux does.
- `quick_resume`: `"firmware"` (the default) or `"linux"`: whose Quick Resume answers at boot the fake
  boot gives (`FakeBoot.h`, parity-07): the firmware's (a preview, always allowed, always ready) or
  Linux's (no preview, allowed only while `persist.thimsy.qr.closed` is `saved`, ready at once).
- `settings`: `{"values": {"<global|secure|system>:<key>": text}, "unsupported": ["<store>" or
  "<store>:<key>"]}`, the host's settings tables (`FakeSettings.h`), e.g. `"system:show_touches": "1"`.
- System Update (`nano/platform/host/Updater.cpp`) lists the `*.update.tar` of `files` at the top of the
  fixture drive; any text will do as one.
- `exit_status`: the status nano-headless must end with, 0 unless the scenario is a start that fails.
- `overlay_layer`: false makes the fake overlay layer (`FakeOverlayLayer.h`) fail to be made.
- `touch_viz_nano_draws`: false gives the firmware's answer to `platform/seams/TouchViz.h` (Android's
  framework draws Show Touches and Pointer Location, so Nano does not); true, Linux's, by default.
- A device's `props`: its `INPUT_PROP_*` numbers (1 is `INPUT_PROP_DIRECT`, a touchscreen).
- `caps`: `NanoPlatform.h`'s Caps as the host answers them, by their enumerator names
  (`FakeCapabilities.h`): `{"GlobalShaders": bool, "ShaderStatusEveryCustomType": bool,
  "CustomShaders": bool, "QuickResume": bool}`, or `"linux"` for Linux's shader answers (true, true, false). Unset Caps
  keep the firmware's answers (the shader ones true, false, true; every other true).
- `shader_bundles`: `[{"preset": a path of "files", "key": 32 hex digits, "target": "surface"|
  "composition", "target_from": "default"|"pragma"|"preset", "params": ["id|description|initial|min|
  max|step"]}]`: compiled bundles put in the shader cache (`/storage/.cache/thimsy/shaders`) as
  `thimsy-shaderc` leaves them, so a custom preset is reused at once; the host has no compiler, and a
  preset without one ends `compile_fail`. Manifest (its target alone), parameter list, file list,
  deps and index: what Nano reads, with no passes to draw. Goes with
  `"caps": {"CustomShaders": true, ...}`.
- `http`: `{"files": {"<host>/<path>": text}, "zips": {"<host>/<path>": {entry path: text}}}`, what
  the local HTTP fixture (`nano/test/host/fixtures/http/http_fixture.py`) serves. The host's fake
  Http (`nano/platform/host/Http.cpp`) sends every URL whose host is not a loopback address there,
  with the host as the first path segment, so `https://github.com/o/r/archive/refs/heads/main.zip`
  is `github.com/o/r/archive/refs/heads/main.zip`; any other path is a 404. Zips are stored (not
  compressed), with an entry for each folder. The runner serves them from `<work>/http-root` in its
  own process for the whole scenario and gives nano-headless the origin as `THIMSY_HTTP_FIXTURE`
  (the jail shares the host's network). Each fetch is an `http` event (`fn`, `url`, `to`, `status`
  as `Http.h`'s `statusName`, `code`, `bytes`), each FileOps call a `fileops` event (`fn`, `path`,
  `ok`, and `to`, `owner`, `recursive` where they apply).
- `overlay`: true starts nano-headless as `--overlay`, the instance Linux's stage starts over a game
  (W40-D3c, CU-W40-D3-6): no splash (the fake display's `start` event says `"overlay": true` and it
  hands nothing to a child), and the menu goes through the overlay layer seam
  (`nano/platform/host/FakeOverlayLayer.h`, `overlay` events). The game is RetroArch
  (`com.retroarch.aarch64`: `launch_app`, `fg_pkg`, `app_launched=1`) unless `props` name another.
  Drive it with `set_prop` as padd
  does (`sys.gammaos.nano.qs_summon`, `show_overlay`) and give it keys with `feed`, as padd's tap
  gives them on Linux, where padd holds the pads (`press` writes to the fake pads instead).

Key names: `DPAD_UP`, `DPAD_DOWN`, `DPAD_LEFT`, `DPAD_RIGHT` (the arrow keys, which Nano navigates
by), `A` (`BTN_SOUTH`), `B` (`BTN_EAST`), `X` (`BTN_WEST`), `Y` (`BTN_NORTH`), `L`, `R`, `L2`, `R2`,
`SELECT`, `START`, `MODE`, `L3`, `R3`, `ENTER`, `ESC`, `BACK`, `HOME`, `POWER`, `VOLUME_UP`,
`VOLUME_DOWN`; or a number.

**Launches.** Nano writes the firmware's handshake (`sys.gammaos.nano.launch_app`, `launch_core`,
`launch_rom`, `launch_intent` and the rest) through `commitLaunch`, which since G7-launch-b goes to
the platform's launcher. The host's fake launcher (`nano/platform/host/FakeLauncher.h`) writes the
keys as the firmware does and, at a write of the trigger (`do_launch=1` or
`service.bootanim.nano_retroarch=1`), reads the request from them and records it with a `launch`
event, as the Linux launcher starts a game there; `do_launch` and then `nano_retroarch` for the same
request is one launch. `expect_launch` waits for a `launch` event since the last one it matched:
`kind` is the event's, `core` is found in its core path's file name, `rom_endswith` ends its `rom`
(`launch_rom`, else `launch_game`), `package` equals its `package` (`launch_app`). The handshake's
keys alone, or Nano exiting after writing them, are no launch, and a crash never is. Nano's launch
sites still exit after a launch, so `child_exit` still restarts it.

## nano-headless's events and control lines

The runner talks to `nano-headless` through `/run/thimsy/headless/` (`nano/platform/host/HostControl.h`):

- `events.jsonl`: one JSON object per line, `{"ev": kind, "t_ms": monotonic ms, ...}`. Kinds:
  `start` (pid, config), `splash` (displays, w, h, rotation), `present` (n, slot, w, h, draws),
  `capture` (n, path, ok, w, h), `prop` (key, value: every property write Nano makes), `shell`
  (fn, cmd, rule, status), `grab` (path, on), `drm_stop`, `drm_release`, `ring` (op `first` or
  `rest`, ok: with `late_ring`), `pong`, `quit_requested`,
  `control_error`, `exit` (code), `display` (op, ...: the fake display), `launch` (kind, package,
  core, rom, system, intent, trigger: the fake launcher), `launch_quit`, `setting` (op `put` or
  `refused`, source, key, value: the fake settings dispatcher, `nano/platform/host/FakeSettings.h`),
  `http` (fn, url, to, status, code, bytes: `nano/platform/host/Http.cpp`), `fileops` (fn, path, ok,
  ...: `nano/platform/host/FileOps.cpp`), `overlay` (op `create`, `frame`, `show`, `hide`, `opaque`,
  `gate`, `destroy`, applied, ...: `nano/platform/host/FakeOverlayLayer.h`), `pause` (op, ...:
  `FakeGamePause`), `input` (op `silence` or `standby`, on: the fake input policy and menu feed),
  `feed` (type, code, value: each event written into the menu feed), `pack_ins` (op `bring`, `stopped`,
  `brought`, `listed`: `nano/platform/host/PackIns.cpp`).
- `ctl`, a FIFO: `barrier on|off`, `grant N`, `capture PATH`, `ping [TOKEN]`, `quit`, `feed TYPE
  CODE VALUE` (decimal or 0x hex: one event into the menu feed, `FakeMenuFeed.h`).

## Scenarios here

| File | Checks |
|---|---|
| `boot_home.jsonl` | boot to the home: the DRM path, presents, the pad opened and grabbed, a captured frame, no launch |
| `navigate.jsonl` | presses reach Nano; it keeps presenting; nothing launches |
| `launch_game.jsonl` | a system opened and a game launched with a core; the handshake and the ROM file; the game ends and Nano comes back with it in Recently Played, and stays at the XMB: with Linux's Quick Resume answers the launch's prime has no saved close, so it is cleared and nothing starts again (parity-07) |
| `quick_resume_linux.jsonl` | parity-07: armed with the session's record of a saved close, Linux's answers: no preview, the launch of the primed ROM and core with the one-shot `sys.thimsy.launch.resume`; the home after the game does not resume again |
| `quick_resume_stale.jsonl` | parity-07: armed with no record (a normal exit on an older image, a forced power-off): the prime is cleared, no launch, no one-shot flag |
| `quick_resume_cap_off.jsonl` | parity-07: no `Cap::QuickResume` (no RetroArch marker): armed with a record, no resume at boot; a game launched from the XMB primes nothing |
| `quick_resume_share_off.jsonl`, `quick_resume_share_missing.jsonl` | a resume whose game lies on a network share that is switched off (the home at once) or is never mounted (the home after the splash's 1800 frames, half a minute and more): no launch, and the prime and the record of the saved close stay |
| `quick_resume_share_tried.jsonl` | Nano starting again in a boot where that happened, with the game's file there by now: the home, no launch, and the prime and the record stay for the next boot |
| `older_image_state.jsonl` | what only an older image leaves, cleared once at the home's start with Quick Resume off: a prime whose core is no libretro core's file (no launch), and the performance mode a DS game's own setting had parked, applied again through the PerfMode seam (a `sys` event `perf powersave`, no setclock script); a Parametric EQ of the builds before the five bands, which had made every sound quieter, lowers Preamp instead, and the Widener values Android's fast mixer never played are 1.00 |
| `launch_recent_fallback.jsonl` | OA-38: a Recently Played game whose own core cannot run here starts with the image's default, and Recently Played still names its own core afterwards |
| `launch_recent_system_emulator.jsonl` | a Recently Played game whose system's emulator was changed since it was played starts with the system's, and Recently Played names that one afterwards |
| `games_moved_behind_quick_menu.jsonl`, `games_moved_in_collection.jsonl`, `games_moved_under_search.jsonl` | a game the periodic scan finds moves the others in their system's list: A still starts the game the highlight is on, in the list the Quick Menu covered, in an open collection and in the open search (35 s each: the scan's interval) |
| `esde_apps_moved.jsonl`, `esde_apps_moved_waiting.jsonl` | the Applications grid opened from the ES-DE menu while the list of apps changes: the highlight goes to an app that was just installed, and A starts it; a launch that waits for the boot still starts its own app, and one whose app is removed meanwhile starts nothing |
| `esde_startup_system.jsonl` | CU-ESDE-ROOT-7: a Startup Menu set to a game system starts the ES-DE home in its own list of that system's games; the home after a game is where that was started |
| `esde_root_menu.jsonl`, `esde_root_menu_kiosk.jsonl`, `esde_thimsy_settings.jsonl`, `overlay_esde_back.jsonl` | CU-ESDE-ROOT: Back at the ES-DE platforms list and THIMSY SETTINGS open Minima's root menu; Game and Start lead back; the Quick Menu and Applications opened there come back to it; nothing opens in Kiosk Mode; over a game Back at the platforms list resumes it |
| `back_to_games_xmb.jsonl`, `back_to_games_dsi.jsonl`, `back_to_games_minima.jsonl`, `back_to_games_esde.jsonl`, `back_to_games_held.jsonl` | CU-BACK-GAMES: Back at the top level of each home theme opens its games: the XMB's bar moves to Game, on the row it was left on; the DSi Menu and Minima open Game's list of systems, where Back is the categories again; the ES-DE home's root menu closes to the platforms list, where Back opens it again. The Back key held as long as the way home takes moves none of them, nor does Back in the XMB's Quick Menu after a power hold. Not played yet |
| `esde_recent_platform.jsonl`, `esde_apps_platform.jsonl`, `esde_platform_switches.jsonl`, `esde_recent_empty.jsonl` | CU-ESDE-PLATFORMS: Recently Played and Applications after the systems in the ES-DE platforms list: a game starts as from its own system and the next home is back on it; Applications opens the grid and Back returns to it, and a change of game list passes it over; both switched off in Game Systems, kept over a restart; no Recently Played without a game to show |
| `esde_page_list.jsonl`, `esde_page_grid.jsonl` | CU-ESDE-PAGE: L1 and R1 page through an ES-DE game list by the games it shows, a vertical carousel of three and a grid of three by three that keeps its column; they stop at the first and last game and do not change platform; the same in Recently Played |
| `esde_touch_list.jsonl` | review 766: in an ES-DE game list a button press ends a flick (L2, then A starts the first game), and a pull past the last game that comes back down goes one game up instead of leaving the list |
| `minima_touch_list.jsonl` | review 766: in a Minima game list a button press ends a flick: Left, then, after the game, L1, each back to the first game, which A starts |
| `setting_persisted.jsonl` | Font Size changed: a `setting` event for system `font_scale` from the fake settings dispatcher, `persist.gammaos.nano.fontscale` in `persist.props` (where Linux keeps it), still there after exit, and no `settings` command |
| `global_shaders.jsonl` | Quick Menu > Global Shaders: CRT picked, Scanline Size stepped twice, Reset to Defaults; each time `persist.props` holds Nano's text and the shader runner reads the same type and value (`expect_shader`) |
| `global_shader_parameters.jsonl` | a custom preset's saved values and target (`slang-global-shaders.md` 9, test 12.8): two presets in the cache; Apply To republishes the same bundle with nothing compiled; a slider writes `.shader_params` at each step and the override file on its confirm; another preset and back, each with its own values and target; Reset to Defaults; no preset file written |
| `global_shaders_linux.jsonl` | the same menu with Linux's Caps: no custom types, the star row selected, the row after 8:7 Cropped is Parameters and picks no custom type |
| `home_menu_ahead.jsonl`, `home_menu_ahead_before.jsonl`, `home_menu_ahead_during.jsonl`, `home_menu_ahead_low_ram.jsonl`, `home_menu_ahead_given_back.jsonl` | CU-ARCD-23: the Quick Menu built ahead at the ES-DE home: pressed once it is built it is found ready; pressed before or during the build it opens, and the build ends behind it; with 150 MB free a press is finished all the same, and with 100 MB an unopened menu is given back. In the Minima look the wave is not loaded. `sys.gammaos.nano.home_ahead_hold` (a kind of part the build waits before) and `home_ahead_ram` (MB said to be free) are for these alone |
| `no_wave_esde.jsonl`, `no_wave_esde_dialog.jsonl`, `no_wave_minima.jsonl`, `no_wave_dsi.jsonl`, `no_wave_setup.jsonl` | CU-LOOK-8: the looks without the XMB wave never load it (no event for `sys.gammaos.nano.wave`, written at each load): the home, the search, the Quick Menu, System Language and the Wi-Fi wizard in ES-DE; a dialog over the ES-DE home, with the keys going to it and then to the home; Minima; the DSi look; the first setup. Not played yet |
| `no_wave_overlay_esde.jsonl`, `no_wave_overlay_minima.jsonl`, `no_wave_overlay_dsi.jsonl` | CU-LOOK-8: the same for the Quick Menu over a game, made ready ahead and raised. Not played yet |
| `no_wave_music.jsonl` | CU-LOOK-8: the music player in the ES-DE look opens without the wave, and loads it when Square comes round to XMB Waves. Not played yet |
| `wave_kept_xmb.jsonl`, `wave_kept_dsi.jsonl` | CU-LOOK-8: the XMB look, and the DSi look with the Background Effect XMB Wave, load the wave. Not played yet |
| `esde_theme_download.jsonl` | CU-ESDE-THEMES: the ES-DE menu's THEME DOWNLOADER on the seams: the list and a set's zip from the HTTP fixture (`boot.http`), the master zip a 404 so the main one is used, the zip unpacked by nanoarc, the set moved into `/data/system/nano_esde_themes` (the image's `/data` link) with the owner fix-up asked for, the staging folder gone, no Android program run |
| `esde_store_cube_card.jsonl` | CU-ESDE-STORE: the Cube's card (its files name it `/storage/00000000-...-000000000001`) in store mode on drive 1234-ABCD: nothing rewritten at boot; after a game is added to a collection its Cube lines are kept as written; after a title edit `names.json` keeps the Cube entry, found on the card and written as the card is named here, and the gamelist the title went into keeps ES-DE's labels, a comment and a tag Nano does not know |
| `esde_store_card_checked.jsonl`, `esde_store_card_out.jsonl` | the store's card is still being checked while another drive with an ES-DE folder is in: the store stays the card's; with the card out, the other folder is the store after 10 s |
| `packins_kept.jsonl`, `packins_picture_later.jsonl` | CU-PACKINS-KEPT: a pack-in game the library never had (`sys.thimsy.host.pack_in`, the host's PackIns seam, `pack_ins` events): the copying stops while a computer writes over MTP and starts again after it; then the scan, the gamelist, Nano's art index, and `listed` only when they are written; the game starts. A game listed without its cover gets it later, and keeps its text |
| `overlay_quick_menu.jsonl` | W40-D3c: the `--overlay` instance: no splash, the layer made at start; a summon as padd writes it raises it (a first frame, then a show that is not stale, the game paused, its pad silenced); Back on the menu feed closes it (a hide, the game resumed, the pad let go) and the instance stays parked |
| `overlay_summon_late.jsonl` | CU-ARCD-20: the record of the summon that raised the Quick Menu reaches the feed after the raise: by its number it is no second press and the menu stays up; the next summon closes it |
| `overlay_lists_late.jsonl` | CU-QUICK-RAISE-2: over a game the lists of games are read after the Quick Menu's picture, in steps once it has faded in (`sys.gammaos.nano.raise_lists` `in steps`), at once when another category comes up first (`at once`), and before the picture with `persist.gammaos.nano.raise.lists_late` 0 |
| `overlay_rehearsal.jsonl`, `overlay_rehearsal_esde.jsonl`, `overlay_rehearsal_off.jsonl` | CU-QUICK-RAISE-3: with the menu built behind the app (`sys.thimsy.host.overlay_app_up` 1) the Quick Menu's first picture is drawn unseen (`sys.gammaos.nano.raise_ready` `drawn`): no frame, no show, no pause; the menu then opens on its own level and one Back closes it, in the XMB look and the ES-DE one; parked again in the same look it is not drawn again; not drawn with `persist.gammaos.nano.raise.rehearse` 0 |
| `overlay_small_set.jsonl`, `overlay_small_set_rest.jsonl`, `overlay_small_set_stays.jsonl`, `overlay_small_set_off.jsonl` | CU-QUICK-RAISE-4: with 160 MB free (`sys.gammaos.nano.raise_ram`, MB said to be free, is for these alone) the Quick Menu's small set is built behind the app and drawn, the rest is not (`sys.gammaos.nano.raise_rest` `built`), and under 120 MB it stays; with room the rest follows and is `given back` alone when the RAM runs short, and Applications open without it; the same in an overlay that outlives the app, as on Android (`sys.thimsy.host.overlay_stays` 1); nothing of it with `persist.gammaos.nano.raise.small_set` 0 |
| `overlay_rest_when_open.jsonl` | CU-QUICK-RAISE-8: behind a running app nothing is made but the Quick Menu's first picture, with any RAM free; the rest (`sys.gammaos.nano.raise_rest` `built`) comes while the menu is open, and is still there after it closed. `overlay_small_set_rest.jsonl` has the old way (`persist.gammaos.nano.raise.rest_behind` 1) |
| `overlay_early.jsonl` | CU-QUICK-RAISE-8: while the app loads (`sys.thimsy.host.overlay_app_up` 2) the small set is made but for its picture (`sys.gammaos.nano.raise_ready` `parts`), which is drawn only once the app's is up |
| `overlay_rest_game_runs.jsonl` | CU-QUICK-RAISE-8: with the pause switched off the game runs on under the menu, and the rest is not made over it |
| `overlay_memory_kept.jsonl` | CU-QUICK-RAISE-5: with `persist.gammaos.nano.raise.lock_mb` set the menu's memory is locked behind the app by threads, and `sys.gammaos.nano.raise_lock` says how it went (`kept`, `over` or, where a runner may lock nothing, `refused`); no frame for it, and the menu opens |
| `overlay_press.jsonl` | CU-QUICK-RAISE-6: the function button's press (`sys.thimsy.padd.fn`) reads in what of the menu is out of RAM (`raise_swap`, KB said to be out, is for this one alone): `sys.gammaos.nano.raise_press` `read`, nothing shown; the release opens the menu |
| `overlay_one_at_a_time.jsonl` | one overlay at a time over a game, the chords as summon records on the menu feed: function + Start opens nothing over the Quick Menu (one Back closes it), the function button nothing over Applications, whose own chord closes it |
| `overlay_dual_touch_only.jsonl` | Dual Screen with the panel as the second screen (`sys.thimsy.host.second_screen` `panel`): the Quick Menu and Applications are touch-only there, the game is neither paused nor silenced, each closes by its own chord (`qs_summon`, the feed being closed) and opens nothing over the other |
| `overlay_dual_no_touchscreen.jsonl` | the same on a handheld without a touchscreen (`sys.thimsy.host.touchscreen` 0): never touch-only; the menu is on the main screen, the game paused, Back on the feed closes it |
| `overlay_power_hold.jsonl` | parity-05 (CU-POWERHOLD): a power hold counted by the session raises the Quick Menu over the game (paused, no summon code), a second one hides it and resumes the game, a count from before the start opens nothing, and `sys.thimsy.shutdown_started` lets the held game go (an `abandon` with the exit key) so it can save |
| `overlay_shutdown_notice.jsonl` | CU-SHUTDOWN-4: a shutdown the session starts (`sys.thimsy.shutdown_started`) shows "Shutting down..." over the parked overlay's game as a notice: nothing is paused, the pad is not silenced, and it stays |
| `overlay_launch_switch.jsonl` | parity-04 (CU-PARITY-04): a launch over a game from the XMB, Recently Played, search and Applications: the old game closed first, then the new one started, Recently Played after the pick, the menu dropped once the new one has drawn and is in front; a refused close starts nothing, keeps the old game held, and leaves its launch record and the Quick Resume prime as they were |
| `overlay_launch_ended.jsonl` | parity-04: the old game ended with the session: nothing starts, every launch signal is cleared, the Quick Resume prime is left to the session |
| `overlay_launch_start_failed.jsonl` | parity-04: the old game closed and the new one could not start: every launch signal and the Quick Resume prime are cleared |
| `overlay_parked_banner.jsonl` | round 2 T2: a toast published as system_server publishes one (`toast.json`, then `sys.gammaos.prompt.toast`) over the parked overlay: one frame, the layer cropped to the banner and shown not stale, the game neither paused nor silenced (`expect_no_event`); when its duration ends the crop is lifted and the layer hidden, and the instance stays parked |
| `overlay_game_still_loading.jsonl` | a notice, then a volume step, while the game has no picture yet (`sys.thimsy.host.overlay_no_hook` 1: the layer takes no frame): the layer is not shown for the frame that did not go out, and each comes up once the game takes frames |
| `first_boot_setup.jsonl` | parity-01: an empty store runs the setup wizard to "You're all set!": the host's SetupInstall tails the jail's `setup.log` lines, `setup_done` is persisted, no `settings`/`locksettings` command, and the home presents afterwards |
| `systems_seed_linux.jsonl` | parity-02: the bundled systems list seeds `/data/system/nano_systems.json`, seeded systems take the image defaults (GBA mgba, NES fceumm), a system with no default here is `noEmulator` |
| `systems_autoadd_firmware.jsonl` | PARITY PA-313, as Android: the split-off folders heal adds four systems; each takes the default of the image's `nano_systems.json` when that core runs here, else the first that does, else the catalog's first; the device's store of defaults is not asked, no system is turned off, a user's pick is kept |
| `systems_autoadd_broken_image.jsonl` | the same with an image list that cannot be read: the first emulator that runs |
| `systems_autoadd_linux.jsonl` | the same with a platform table of defaults, as Linux: the table's, and a system nothing runs here is `noEmulator` |
| `hud_over_game.jsonl` | parity-08: the `--overlay` instance parked behind a game; a volume step as the session writes it draws a frame on the layer and shows it (not stale), the layer hides about 1.5 s after the last step, a brightness step the same, the game is neither paused nor silenced (`expect_no_event`), and the instance stays parked. The parked bar's frame count, the 30/s cap, banners and the wait are `test/unit/NanoHudPark_test.cpp`'s |
| `overlay_show_touches.jsonl` | parity-13: Show Touches on before the `--overlay` instance starts, parked from the start: the parked loop reads the setting itself; a finger on the touchscreen (read without a grab) gives a parked frame and the whole layer shown, the lift a hide after the fade; a toast with Show Touches on shares that frame (uncropped), and so does the volume bar; last, a finger down while the game takes no frame (`sys.thimsy.host.overlay_no_hook`) shows once it does |
| `overlay_pointer_location.jsonl` | parity-13: Pointer Location's bar shows the parked layer with no touch; the Quick Menu raised and closed over it, the next parked pass shows the layer again |
| `overlay_no_layer.jsonl` | CU-FIRST-IMAGE-6: the `--overlay` instance's layer cannot be made: the process ends (thimsy-stage then starts it again or gives up), it does not wait for SurfaceFlinger |
| `overlay_touch_viz_firmware.jsonl` | parity-13: with the firmware's TouchViz answer (`touch_viz_nano_draws` false) a finger gives no parked frame and no layer |
| `overlay_keep_running.jsonl` | parity item 19 (KEEPRUN-2, KEEPRUN-8): over a kept app, where the platform parks (`sys.thimsy.host.game_pause_park` `ok`): Back held 3 s parks it and the menu goes, nothing stopped; a game launched over it is started with the old app parked (`overlayLaunch parkOld`), never closed |
| `overlay_keep_running_failed.jsonl` | parity item 19: a refused launch over a kept app leaves it held and still the app that runs; one the stage cannot freeze (`game_pause_park` `fail`) is closed at Back held |
| `overlay_keep_running_retroarch.jsonl` | parity item 19: RetroArch in the list is never parked; it is let through to its stop |
| `overlay_app_orientation.jsonl` | parity item 20: Display > Screen Orientation over a program: Portrait is stored for its package and sent (`turn_live`); Default takes it out and sends Nano's own setting |
| `overlay_emu_menu.jsonl` | parity item 21 (CU-SEEDLESS-SCREENS-2): over a SeedlessDS game whose host profile says `menu_row`, the Quick Menu's SeedlessDS Menu row closes the Quick Menu (a hide, the game resumed) and then asks for the game's menu action once (a `sys` event `game-menu menu`, the host's GameMenu seam) |
| `overlay_emu_menu_raised_again.jsonl` | the function button pressed as that row closes the Quick Menu (`sys.thimsy.host.game_menu_raise`): the pad is let go for the game and taken again by the menu that comes up |
| `programs_menu.jsonl` | CU-PROGRAMS: Settings > Programs with the host's two programs (`sys.thimsy.host.programs` 1): one is removed after its question, Get All Back asks for all (`sys.thimsy.host.programs_asked` has the last request) |
| `menu_a_seams.jsonl` | CU-MENU-A: at start a calibrating key left at 1 is cleared and no setclock script runs; no key presses |

### Android command strings (to rewrite in OA-4 migration steps 3 and 6)

OA-4 (docs/linux/DECISIONS.md) says shared code expresses intent through `nanoplat` and no Android
command reaches Linux; the Linux shell gate refuses them all by default (migration step 1). These
scenarios still script or expect Android command strings; as the settings dispatcher (step 3, W6-caps:
`nanoplat::Settings`'s `read`, `write` and `supports`) and the area interfaces (step 6: Apps,
SystemSettings) land, each assertion becomes one on a platform event (the fake platform's `launch` or
`setting` event) instead. Step 3 has landed: `setting_persisted.jsonl`'s rows are done.

| File | Line | Android string | Becomes |
|---|---|---|---|
| `launch_game.jsonl` | 10 | shell rule `am start` | nothing: the launch already goes through the fake launcher's `launch` event |
| `launch_game.jsonl` | 23 | `expect_no_shell`: `settings put`, `pm uninstall` | no `shell` event at all |
| `launch_recent_fallback.jsonl` | 19 | `expect_no_shell`: `settings put`, `pm uninstall` | no `shell` event at all |
| `setting_persisted.jsonl` | 7 | (was: shell rules `settings put system font_scale `, `settings get `) | done (W6-caps): no shell rules; the fake `Settings` keeps the font scale |
| `setting_persisted.jsonl` | 18 | (was: `shell` event with rule 0, `settings put system font_scale`) | done (W6-caps): the fake `Settings` event `{"ev": "setting", "op": "put", "source": "system", "key": "font_scale"}`, and `expect_no_shell` `settings ` |
| `boot_home.jsonl` | 16 | `expect_no_shell`: `am start`, `am force-stop`, `pm uninstall`, `reboot` | no `shell` event at all |
| `navigate.jsonl` | 21 | `expect_no_shell`: `am start` | no `shell` event at all |
