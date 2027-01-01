# Emulator definitions

One JSON file per emulator: what it is, the Android packages it stands for, the
systems and file types it opens, how Linux starts it, which devices show it,
where its BIOS files go and where its settings are. The format is
`linux/schema/emulator-def.schema.json` (schema 1); Nano reads the files with
`nano/NanoEmuDefs.cpp` (docs/linux/DECISIONS.md CU-EMU-DEFS,
per_device_config_plan.md phase 0b, user_emulators_plan.md 1a).

- These are the shipped definitions. The Linux image installs them in
  `/usr/share/thimsy/emulators/` (package thimsy-emulators). A user's own
  definitions go in `/storage/.config/thimsy/emulators/`; one with a
  shipped id is used in the shipped one's place (never RetroArch's, which starts
  the cores), and safe mode sets them all aside, with every port.
- The Android build does not install these files yet. Android's hotkey profiles
  stay in `mods/hotkeys/`; the two merge when Android reads definitions
  (user_emulators_plan.md phase 1).
- `notes` holds guesses still to check on a device.
- `storage.card_folder` and `files.shared` (an image definition's only) name what the
  emulator keeps in the card's `emulator_config/`: saves, states, BIOS files. Nano moves
  them there before a start and links the folders (docs/linux/DECISIONS.md CU-CARD-FILES).
- `defaults` (an image definition's only) names the image's default emulator per system
  for Linux: a core in RetroArch's definition, the emulator itself in any other, with an
  optional `devices` block for a device-specific default. Linux's platform reads them at
  Nano's first start (OA-38; docs/linux/DECISIONS.md CU-CORES-1), and only for an emulator
  installed on that image (parity-03): a core default whose core is not shipped is skipped
  for the standalone default after it (dreamcast, naomi, atomiswave). Today they are
  OA-67's light defaults as the owner settled them 2026-12-20, on every device.
  What all of them together come to on each device, with the cores hidden there, is
  `linux/tests/fixtures/shipped-emulators.json`: `test_emulator_defs.py` and Nano's own
  `emulators_test.cpp` both check it, so a changed default changes that file too.
- Each of Android's other RetroArch cores has a definition of its own (`bsnes.json`,
  `doublecherrygb.json`, `gpsp.json`, `mednafen-psx-hw.json`, `mednafen-saturn.json`,
  `swanstation.json`): its systems and the devices that show it (OA-22). A core its
  definition hides on a device is not offered there. `core_options` holds option values
  per device that provisioning writes where the user has not set them (CU-CORES-4).
- `flycast.json` and `mupen64plus.json` are the Flycast and Mupen64Plus standalones,
  standing for Android's Flycast and M64Plus FZ apps (CU-CORES-7, -8).
- `joey64.json` is Joey64's Linux build (Kristopher's fork, package `joey64`), standing for
  Android's Joey64 and the n64 and n64dd default on every device; its `app` entry lists Joey64's own
  library in Applications. Both start
  `/usr/share/thimsy/joey64/joey64-run`, which answers Joey64's first-run questions as the game's
  user (`mods/joey64/seed.sh`, shared with Android's setup) and execs `/usr/bin/joey64`
  (docs/linux/DECISIONS.md CU-JOEY64-LINUX).
- `hakux.json` is hakuX's Linux build (Kristopher's fork, package `hakux`), standing for Android's
  hakuX and the xbox default where the device has a Vulkan driver and 2 GB of memory; its `app` entry
  lists hakuX's own library in Applications. Both start `/usr/share/thimsy/hakux/hakux-run`
  (docs/linux/DECISIONS.md CU-HAKUX-LINUX).
- `pocket-native.json` is Pocket Native (our fork, package `pocket-native`), which translates 3DS
  games on the device: the n3ds default on RK3566 (docs/linux/DECISIONS.md CU-POCKET-NATIVE).
- `yabasanshiro2.json` is the YabaSanshiro 2 standalone (Thimsy's fork with an SDL2 frontend,
  package `yabasanshiro2`), standing for Android's app and Saturn's default on every device
  (docs/linux/DECISIONS.md CU-YABA2-LINUX-1); `seedlessds.json` is SeedlessDS's, the DS default.
- `portmaster.json` runs a port from the PortMaster playlist, and `portmaster-gui.json`
  (kind `app`) is PortMaster's own browser, which Nano lists in Applications with every
  other definition of kind `app` that runs on the device (W40-D10; docs/linux/DECISIONS.md
  CU-W40-D10-1, -2). Both start through package thimsy-portmaster's scripts.

A definition Applications lists (kind `app`, a standalone with an `app` launch entry, or
RetroArch's own, `"frontend": "libretro"`, which opens RetroArch's menu; the definitions of
single cores are not listed) names its picture in `icon`: `/usr/share/thimsy/app-icons/<id>.png`, which the program's own
package installs from its own source with `linux/tools/app_icon.py`. The image's build stops
at one without it, and `linux/tests/test_app_icons.py` finds it first; credit the picture in
`ATTRIBUTION.md` (docs/linux/DECISIONS.md CU-APP-ICONS).

## An emulator you install yourself

An emulator Thimsy does not ship runs like any other from a definition of its
own. Put its aarch64 program (executable: `chmod +x`) in a folder of its own under
`/storage/.config/thimsy/emulators/<id>/` and the definition beside that folder,
`/storage/.config/thimsy/emulators/<id>.json` (the file's name is the definition's
`id`). For a program called `exampleds`:

    {
      "schema": 1,
      "id": "exampleds",
      "name": "Example DS",
      "kind": "standalone",
      "packages": ["me.magnum.melonds"],
      "systems": ["nds"],
      "extensions": [".nds", ".zip"],
      "config": {"home": "/storage/.config/exampleds",
                 "main": "/storage/.config/exampleds/exampleds.cfg"},
      "launch": {"linux": [{
        "id": "exampleds",
        "argv": ["/storage/.config/thimsy/emulators/exampleds/exampleds", "{file.path}"],
        "cwd": "/storage/.config/exampleds",
        "env": {"HOME": "/storage"},
        "hook": "preload",
        "display": "kms",
        "sdl": true,
        "rotation": {"mode": "sdl"},
        "first_frame_timeout_s": 20,
        "close": {"step": "sigterm", "grace_ms": 3000},
        "exit_key": "hotkey+start"
      }]}
    }

A user definition runs a program under its own folder
(`/storage/.config/thimsy/emulators/<id>/`); it may not set `LD_PRELOAD`
(the session preloads the hook itself, `hook: preload`). `cwd` is the folder
the program starts in, for one that reads and writes beside itself. Its
`defaults` are never read (one in a shipped definition's place keeps the
shipped `defaults`), so pick the emulator in Game Systems once: a standalone is
listed there under its own `name` for each of its `systems`, after Nano has
started again. `packages` may be left out: it is the Android app the program
stands for in the library's files (melonDS's `me.magnum.melonds` for `nds`), and
your row then takes that app's place. A name a
shipped emulator already stands for stays that one's. The program keeps
its settings and saves under its own `config.home`: a folder directly in
`/storage/.config`, which is made at the first launch, or one in
`/storage/.local/share`. It can write those, its program folder,
`/storage/.cache` and the games' storage; anywhere else in `/storage` it cannot
make a file. Over SSH you are root. A settings folder in `/storage/.config` that
you made yourself is given to `nano` at the next launch, with what is in it, so
the program can write there. Files you copy into it later, and those in the
program folder, stay root's: the program can read them but not change them until
you run `chown -R nano:nano` on the folder.
BIOS files an emulator needs are yours to put in its folder: Install Your Own
BIOS Files knows the shipped emulators' folders only.

A web browser of your own has `"kind": "app"` and `"browser": true`, and an
entry whose `argv` has the item `"{url}"`: Internet Browser and Internet Search
open their page in that entry. An entry with the id `app` is its start from
Applications, with no page.

One that opens without a game (kind `app`, or a standalone with a second launch
entry of id `app`) is in Applications too. `"icon"` gives it a picture there: a
PNG of at most 1024 x 1024 in its own folder,
`/storage/.config/thimsy/emulators/exampleds/icon.png`. Without one, Nano draws
its own placeholder. A definition of kind `port` is not listed there: its icon is
the picture of the ports that bring no cover or screenshot.

`close.clean: true` is for a program that writes the end of a finished save
only as it ends (Flycast's memory card). Close Game stops every other program
at once; this one is asked to end and waited for while it works, 6 s at most.

If it does not show up, or a shipped emulator stays where yours should be, look
for `emulator definition` in `/run/thimsy/log/nano/nano.log` after Nano has
started: each file that was refused is there with the reason, and so is
anything in it that has no effect.

Licence: Apache-2.0, as the rest of this repository (LICENSE, NOTICE).
