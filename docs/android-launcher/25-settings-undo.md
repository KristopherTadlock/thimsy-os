# AL-25: Emulator settings: keep, preview, back up, undo

- **Stage:** 5, Emulator setup
- **Depends on:** [AL-24](24-emulator-files.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 9
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The launcher can set up an emulator without ever surprising the user. What was there before can always be brought back.

## Decisions
An emulator that was already installed keeps its settings. Thimsy settings are offered (D-5). RetroArch keeps its own config (D-4). Details: `android_launcher_storage_plan.md`, sections 1, 2, 5 and 6.

## Design
### Whose emulator
| State | When | What the launcher may do |
|---|---|---|
| **Yours** | installed before the launcher, or not known | nothing until the user agrees |
| **New** | installed by the launcher and never opened | offers Thimsy settings, ticked |
| **Managed** | the user agreed | the settings the user agreed to |
| **Thimsy build** | our own signed copy | the same rules, through its interface (AL-22) |

The state is stored per device with the package's certificate and install time. A reinstall sets it back to Yours.

### Changing settings
1. **Preview:** a list with the setting's name, the value now and the new value. Each can be unticked.
2. **Back up** the whole file to `Thimsy Backups/<emulator>/<date>/` in internal storage, with a small description.
3. Write through AL-24.
4. **Result:** what changed, what could not be, and why.

- Only the listed settings change. Comments, order and unknown entries stay.
- If a file does not have the expected form, for example after an update of the emulator, nothing is written.
- A value the user later changes in the emulator belongs to the user and is not set again. This rule exists in Thimsy's provisioning (the ownership file) and is reused.

### Undo
- **Undo Last Change** and **Restore Backup** per emulator.
- If the file has changed since, the launcher shows both and asks.
- The last five backups per emulator are kept, and always the first one.

### When files cannot be reached
A checklist: the menu path in the emulator, the value to choose, and a tick by the user. Steps that can be tested have a **Check** button.

### The setup card
Settings > Emulators > *name*: Installed, Configured, Storage, Game Functions, each with its state and one action.

## Files
- `nano/NanoEmuOwnership.*`, `nano/NanoSettingsPlan.*`, `nano/NanoMenuEmulators.cpp` (new)
- `mods/emulators/*.json`: `settings` with names, values and the versions tested
- shared provisioning code in `NanoHotkeys` and `NanoProvisionFile`

## Tests
- For every emulator: real settings files from tested versions, changed and undone, with an identical result.
- Every row of the state table, including reinstall and another signature.
- Unknown file form: nothing written.
- Provisioning on the firmware and Linux gives the same files as before.

## Done when
- A user's own PPSSPP and Dolphin settings survive setup, change and undo, byte for byte.
