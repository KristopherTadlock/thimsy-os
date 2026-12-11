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
- `actions`: actions that replace the shared ones on Linux, or are added
  (`menu`, which thimsy-padd runs when no Nano menu reaches the game).
- `provision`: the rules on Linux's settings files (the shared rules name
  Android's files and are dropped).
- `name`, `note`: replace the shared text.

A user's own profile goes in `/storage/.config/thimsy/hotkeys/`, as a whole
profile; inside an action, a `"linux"` object replaces the action on Linux.

Licensed under the Apache License, Version 2.0, as the rest of `mods/`.
