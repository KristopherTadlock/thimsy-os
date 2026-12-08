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

Licence: Apache-2.0, as the rest of this repository (LICENSE, NOTICE).
