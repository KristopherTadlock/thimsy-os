# AL-26: Saves and settings on a card

- **Stage:** 5, Emulator setup
- **Depends on:** [AL-11](11-setup-and-library.md), [AL-24](24-emulator-files.md), [AL-25](25-settings-undo.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 9
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Saves and per-device settings on a card work between the launcher and Thimsy OS, and no save is ever lost.

## Decisions
Emulators that cannot use the card directly are copied by hand at first (D-6). No links (D-7). Full design: `android_launcher_storage_plan.md`, sections 3, 4 and 7 to 11.

## Design
### Three kinds of emulator
| Kind | What happens |
|---|---|
| Can use a card folder by its own setting | the launcher sets it or shows the step |
| Cannot, but its files can be reached | **Copy Saves to Card**, **Copy Saves from Card** |
| Files cannot be reached | says so, and names the emulator's own export if it has one |

Which emulator is which is in section 4 of the storage plan and must be confirmed by checks C6 and C8.

### Moving to a card folder
Copy, compare every file, change the setting, start the emulator, let the user confirm the saves are there. The old copy stays until the user removes it.

### Copying by hand
- Shows both sides with date, size and device, and marks what is newer.
- If a file changed on both sides since the last copy, the user chooses. The other version is kept with its date in the name.
- The emulator must be closed (AL-24).
- Save states are marked as possibly not working in another version of the emulator.

The rules come from `NanoEmuSync`, which decides what to do without touching files. The part of `NanoSdMove` that decides is separated from the part that acts, and the acting part goes through AL-24.

### Settings per device
- Kept under the device's id on the card, in the existing format (`LIBRARY-FORMAT.md` 4.24).
- Settings of another device are offered, never applied by themselves.
- Settings that only fit one device, such as folders and screen size, are left out, by the existing list of local settings.

### Card missing
An emulator that is set to use a card folder is not started while the card is out. The launcher says which card it needs. Otherwise the emulator could start with an empty folder and the user would think the saves are gone.

## Files
- `nano/NanoEmuSync.*`, `nano/NanoSdMove.*`, `nano/NanoSavePlan.*` (new)
- `nano/NanoMenuEmulators.cpp`, `LIBRARY-FORMAT.md`

## Tests
These come first, before any code that writes:
- card full, pulled at every step, read-only, damaged file, two cards
- both sides changed; a clock that is wrong; same name in another case
- emulator running; access lost halfway
- after each one, every original file is still there and readable

Then a round trip: play in Thimsy OS, in the launcher, and back, for each emulator of the first two kinds.

## Done when
- The round trip passes on the RG Cube and both stock devices with no lost save.
