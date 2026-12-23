# AL-11: First-run setup, storage and the library

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-08](08-app-shell.md), [AL-10](10-emulator-launch.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 9, 10
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
A new user goes from install to a working library in one short setup. A card from Thimsy OS works at once.

## Design
### Setup pages
1. Language and text size
2. **Games folder:** asks for All files access, says why, then finds ROM folders on internal storage and cards
3. **Library:** see below
4. Theme
5. Emulators for the systems found: installed, or missing (installing comes in 27)
6. **Make Thimsy Launcher your home app:** Android's own question; can be skipped
7. Extra access (Accessibility) is offered later, when it is first needed

Each page can be skipped and reached again from Settings. Setup continues where it stopped if Android closes the app.

### Which library
| Found | Asked |
|---|---|
| A card with Thimsy data (`ES-DE`, `emulator_config`) | **Use the files on this storage device?** Nothing is read from or written to it before the answer |
| An ES-DE folder from the ES-DE app | use it as it is, or start a new one |
| Nothing | where to keep it: the card when there is one, else internal storage |

- The formats are those of `LIBRARY-FORMAT.md`. Data the launcher does not know is kept.
- If the ES-DE app is installed and running, both could write the same files. The launcher reads a file again when it has changed and never writes back an old copy.

### Without All files access
The launcher still works for Applications and Android games. The library page says what is missing.

### Device identity
Apps cannot read the serial number that Thimsy OS uses for its per-device folders. The launcher makes a random id once: `android-app-` with 16 hexadecimal digits, stored in the app and written to the card's device record with `"source": "app"`. A reinstall makes a new id and offers to take over the old one, by name and date.

### Cards
- A card has a volume id. A missing card marks its games unavailable; it never removes them or their details.
- Cards that come and go use Android's storage events through the Volumes class.

## Files
- `nano/platform/android/Volumes.cpp`, `StorePaths.cpp`, `SetupInstall.cpp`
- `android/app/.../Setup*.kt` only for Android's own permission screens
- `LIBRARY-FORMAT.md` 4.24: the new device id form

## Tests
- A card written by Thimsy OS read by the launcher and the reverse, with no change in files that were not edited.
- Permission refused, removed later, and given again.
- Two cards, a card pulled during a scan, a read-only card, a full card.
- Setup stopped on every page and continued.

## Done when
- A Thimsy OS card shows its games, artwork, favourites and names on a stock device, and still does back in Thimsy OS after edits on both.
