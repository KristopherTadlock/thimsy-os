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

A Linux rule may carry `"always"` (applied with Universal Hotkeys off too) or
`"requires"` only when it is set once (`"mode": "once"`, or `"onceFile": true`):
the sharp bilinear defaults (owner54-6, docs/linux/DECISIONS.md CU-SYNC56-7).
Its `requires` names a file the image installs under `/usr/share/`, Thimsy's
shaders in `/usr/share/retroarch/shaders/shaders_glsl/thimsy/` (the retroarch
package's copy of `mods/shaders/thimsy`), never a user's file;
`linux/tests/test_hotkey_profiles.py` holds both. A once rule's record is the
`<file>#once` entry of Nano's ownership sidecar (`/data/system/nano_pads_owned.json`,
under `/storage/.config/thimsy/data`), which a factory reset clears.

A user's own profile goes in `/storage/.config/thimsy/hotkeys/`, as a whole
profile; inside an action, a `"linux"` object replaces the action on Linux.

Licensed under the Apache License, Version 2.0, as the rest of `mods/`.
