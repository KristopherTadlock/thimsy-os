# Linux's hotkey profiles

The profiles in `mods/hotkeys/` are the universal hotkey profiles of nano-144
(HOTKEYS.md): `mods/55-hotkeys.sh` installs every `*.json` there, unchanged,
in Android's `/system/etc/gammaos/hotkeys`. It never reads this folder.

Each file here is one profile the Linux image ships, named for its `id`. The
`thimsy-hotkeys` package runs `linux/tools/hotkey_profiles.py`, which writes
the shared profile with this file's changes into `/usr/share/thimsy/hotkeys/`
(docs/linux/DECISIONS.md CU-W40-D2-1). A shared profile with no file here is
an Android emulator's and is not installed on Linux.

- `definitions`: the Linux emulator definitions (`mods/emulators/<id>.json`)
  the profile serves. thimsy-padd picks a game's profile by its definition.
- `actions`: actions that replace the shared ones on Linux, or are added. `menu`
  is the emulator's own menu: L1 + R1 + Start + Select runs it when it is a key,
  and thimsy-padd also when no Nano menu reaches the game. The shared profile's
  `menu` is Android's key and is never taken over; a Linux file names its own.
  `own_button` in it (`BUTTON_SELECT` for Flycast) is Start or Select, where it
  opens and closes the menu in the emulator by itself: the key goes out only when that button was
  the last of the four, which the emulator did not get (HOTKEYS.md, "An
  emulator's own menu").
- `provision`: the rules on Linux's settings files (the shared rules name
  Android's files and are dropped).
- `provision_paths`: `{Android folder: Linux folder}`, for an emulator whose
  Linux build reads the same settings files as its Android app (SeedlessDS,
  parity-17): the shared rules are kept, each rule's file moved to the Linux
  folder, so their values live in one file. Every shared rule must start with
  one of the folders, and the Linux folder must be under `/storage/.config/`
  (and, checked by the tests, under the served definitions' `config.home`).
  Not together with `provision`.
- `name`, `note`: replace the shared text.
- `menu_row`: `true` adds a "`<name>` Menu" row to Nano's Quick Menu over the
  profile's games, which closes the Quick Menu and runs the profile's `menu`
  action (parity item 21, `nano/NanoQuickEmuMenu.h`; thimsy-padd runs it once
  the game has resumed), over a game and over the emulator opened from
  Applications. For an emulator whose own menu opens with a key the
  handheld lacks (SeedlessDS: Android's Back). A JSON boolean, and only with a
  `menu` action in this file. Linux only: a shared profile
  never has it, so Android's Quick Menu is unchanged.
- `no_menu`: `{definition: why}`, for a program with no menu of its own to open
  (Mupen64Plus). Not in the image's profiles.
- `menu_elsewhere`: `{definition: how}`, for a program with a menu that the
  handheld's buttons open without Nano: the Quick Menu has no row for it.
  RetroArch's opens with its own L1 + R1 + Start + Select, over a game and in
  RetroArch started from Applications (docs/linux/DECISIONS.md CU-ARCD-RA-MENU).
  Not in the image's profiles.

Every definition has `menu_row` or a line in `no_menu` or `menu_elsewhere`, which
`linux/tests/test_hotkey_profiles.py` checks (CU-ARCD-PAD-MENUS-2).

A Linux rule may carry `"always"` (applied with Universal Hotkeys off too) or
`"requires"` only when it is set once (`"mode": "once"` or `"onceIfDefault"`,
or `"onceFile": true`): the border shader as the default (owner54-6,
docs/linux/DECISIONS.md CU-SYNC56-7 and CU-BORDER-DEFAULT), PPSSPP's own update check turned off
(CU-IMAGE-APPS-4), PPSSPP's shoulder buttons (CU-ARCD-PAD-MENUS-3) and the
players' bindings (OA-86).
Its `requires` names a file the image installs under `/usr/share/`, Thimsy's
shaders in `/usr/share/retroarch/shaders/shaders_glsl/thimsy/` (the retroarch
package's copy of `mods/shaders/thimsy`), never a user's file;
`linux/tests/test_hotkey_profiles.py` holds both. A once rule's record is the
`<file>#once` entry of Nano's ownership sidecar (`/data/system/nano_pads_owned.json`,
under `/storage/.config/thimsy/data`), which a factory reset clears.

The players' bindings (`"mode": "onceIfDefault"`) name thimsy-padd's devices,
`Thimsy Gamepad` for player 1 and `Thimsy Player 2` to `16`: each setting is
written once, and only where it is still one of the emulator's own `defaults`.
An emulator that plays with player 1 alone, or reads the player from the device
(YabaSanshiro 2's frontend), has none.

A user's own profile goes in `/storage/.config/thimsy/hotkeys/`, as a whole
profile; inside an action, a `"linux"` object replaces the action on Linux.
thimsy-padd reads regular files there, no links, up to 256 KB each and 256 in all.
One with a shipped `id` replaces that profile, and without `definitions` of its
own serves the games the shipped one does. Of two files with one `id` the later
name counts (`retroarch.json`, not `retroarch-old.json`); padd's log names the
other.

Licensed under the Apache License, Version 2.0, as the rest of `mods/`.
