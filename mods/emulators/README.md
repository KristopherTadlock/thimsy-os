# Emulator definitions

One JSON file per emulator: what it is, the Android packages it stands for, the
systems and file types it opens, how Linux starts it, which devices show it,
where its BIOS files go and where its settings are. The format is
`linux/schema/emulator-def.schema.json` (schema 1); Nano reads the files with
`nano/NanoEmuDefs.cpp` (docs/linux/DECISIONS.md CU-EMU-DEFS,
per_device_config_plan.md phase 0b, user_emulators_plan.md 1a).

- These are the shipped definitions. The Linux image installs them in
  `/usr/share/thimsy/emulators/` (package thimsy-emulators). A user's own
  definitions go in `/storage/.config/thimsy/emulators/`; they never replace a
  shipped one, and safe mode sets them aside with every port.
- The Android build does not install these files yet. Android's hotkey profiles
  stay in `mods/hotkeys/`; the two merge when Android reads definitions
  (user_emulators_plan.md phase 1).
- `notes` holds guesses still to check on a device.
- `defaults` (an image definition's only) names the image's default emulator per system
  for Linux: a core in RetroArch's definition, the emulator itself in any other, with an
  optional `devices` block for a device-specific default. Linux's platform reads them at
  Nano's first start (OA-38; docs/linux/DECISIONS.md CU-CORES-1), and only for an emulator
  installed on that image (parity-03): a core default whose core is not shipped is skipped
  for the standalone default after it (n64, dreamcast, naomi, atomiswave). Today they are
  OA-67's light defaults as the owner settled them 2026-12-20, on every device.
- Each of Android's other RetroArch cores has a definition of its own (`bsnes.json`,
  `doublecherrygb.json`, `gpsp.json`, `mednafen-psx-hw.json`, `mednafen-saturn.json`,
  `swanstation.json`): its systems and the devices that show it (OA-22). A core its
  definition hides on a device is not offered there. `core_options` holds option values
  per device that provisioning writes where the user has not set them (CU-CORES-4).
- `flycast.json` and `mupen64plus.json` are the Flycast and Mupen64Plus standalones,
  standing for Android's Flycast and M64Plus FZ apps (CU-CORES-7, -8).
- `joey64.json` is Joey64's Linux build (Kristopher's fork, package `joey64`), standing for
  Android's Joey64 and the n64 and n64dd default on every device; `joey64-app.json` (kind `app`, no
  packages) lists Joey64's own library in Applications. Both start
  `/usr/share/thimsy/joey64/joey64-run`, which answers Joey64's first-run questions as the game's
  user (`mods/joey64/seed.sh`, shared with Android's setup) and execs `/usr/bin/joey64`
  (docs/linux/DECISIONS.md CU-JOEY64-LINUX).
- `yabasanshiro2.json` is the YabaSanshiro 2 standalone (Thimsy's fork with an SDL2 frontend,
  package `yabasanshiro2`), standing for Android's app and Saturn's default on every device
  (docs/linux/DECISIONS.md CU-YABA2-LINUX-1); `seedlessds.json` is SeedlessDS's, the DS default.
- `portmaster.json` runs a port from the PortMaster playlist, and `portmaster-gui.json`
  (kind `app`) is PortMaster's own browser, which Nano lists in Applications with every
  other definition of kind `app` that runs on the device (W40-D10; docs/linux/DECISIONS.md
  CU-W40-D10-1, -2). Both start through package thimsy-portmaster's scripts.

## DraStic is not shipped (parity-03)

<<<<<<< C:\Users\krist\AppData\Local\Temp\claude\a05db0c91d486b22\216a381f-418c-48c8-9542-04375b17814b\scratchpad\fif\tmphmqnaatk
Thimsy has no grant to redistribute DraStic, so no `drastic.json` ships. The DS
default is SeedlessDS (`seedlessds.json`, plan item 17); the melonDS DS core is a pick.
=======
Thimsy has no grant to redistribute DraStic, so no `drastic.json` ships and
the DS default is SeedlessDS (`seedlessds.json`, parity-17).
>>>>>>> C:\Users\krist\AppData\Local\Temp\claude\a05db0c91d486b22\216a381f-418c-48c8-9542-04375b17814b\scratchpad\fif\tmppg3qynp6
A user who owns DraStic can still run their own copy: put the aarch64 binary
under `/storage/.config/thimsy/emulators/drastic/`, DraStic's `config/` and
`system/` (BIOS) folders under `/storage/.config/drastic/` (DraStic reads
them, and writes `backup/` and `savestates/`, in the folder it starts in, as
on ROCKNIX), and a definition beside the binary at
`/storage/.config/thimsy/emulators/drastic.json`:

    {
      "schema": 1,
      "id": "drastic",
      "name": "DraStic",
      "kind": "standalone",
      "packages": ["com.dsemu.drastic"],
      "systems": ["nds"],
      "extensions": [".nds", ".zip"],
      "config": {"home": "/storage/.config/drastic",
                 "main": "/storage/.config/drastic/config/drastic.cfg"},
      "folders": {"data": "/storage/.config/drastic",
                  "cheats": "/storage/.config/drastic/cheats"},
      "bios": [{"slot": "drastic", "dir": "{home}/system"}],
      "launch": {"linux": [{
        "id": "drastic",
        "argv": ["/storage/.config/thimsy/emulators/drastic/drastic", "{file.path}"],
        "cwd": "/storage/.config/drastic",
        "env": {"HOME": "/storage", "SDL_TOUCH_MOUSE_EVENTS": "0"},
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
(the session preloads the hook itself, `hook: preload`). A user definition's
`defaults` are never read, so pick DraStic for Nintendo DS in Game Systems
once. With the `bios` target, Install Your Own BIOS Files puts the DS BIOS
files in DraStic's `system/` folder. Thimsy's `drastic.cfg` seeding does not
apply to this route: the program keeps its own settings under its config
home. The DraStic Data and Cheats Folder rows do not apply to a
user-supplied DraStic (only the removed drastic-run linked DraStic's folders
to them), so Nano does not show them for it; DraStic keeps its saves under
`/storage/.config/drastic`.

Licence: Apache-2.0, as the rest of this repository (LICENSE, NOTICE).
