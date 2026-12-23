# AL-12: System rows, Applications, and Access & Features

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-03](03-feature-switches.md), [AL-08](08-app-shell.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 3, 10, 11 (R6)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Settings and system rows use Android's own functions. The user can see what works, what does not and why.

## Today
- `Platform::has(Cap)` gives one answer for a run. Menus are built from it when a category is rebuilt.
- System rows on Thimsy OS run commands as root.

## Design
### Capabilities that change
- `Capabilities::version()` is a number that goes up when an answer may have changed. Menus compare it when they open and when the launcher returns to the front, and rebuild if it differs. Never per frame.
- `Capabilities::reason(Cap)` returns why something is unavailable: a permission, root, the Android version or the device.
- The firmware and Linux return a constant version, so nothing changes there.

### System rows
| Row | How |
|---|---|
| Brightness | Android's setting, after its permission; otherwise Android's brightness screen |
| Volume | the media volume |
| Wi-Fi, Bluetooth, Internet | Android's panels |
| Battery, time, network state | broadcasts and callbacks, no polling |
| Do Not Disturb, dark theme, location, keyboards | Android's screens |
| System Information | what apps may read |
| Change Home App, Android Settings | always there |

### Applications
- Lists apps that have a launcher icon, with hiding, sorting and per-app emulator marks as today.
- App info and uninstall open Android's own screens.
- Icons are loaded in the background and cached.

### Access & Features
A page in Settings:

| Section | Shows |
|---|---|
| Access | each permission: on, off, or blocked, with one button to change it |
| Features | works, needs access, needs a step in an emulator, not possible on this device |
| Root | **Check for Root Access**; nothing is asked before it is pressed |

**Export Report** saves this page as text for a bug report, without names, games or identifiers.

After an app update the launcher compares access with the last known state and shows one message if something was switched off.

## Files
- `nano/NanoPlatform.h` (Capabilities), `nano/NanoMenuAccess.cpp` (new)
- `nano/platform/android/{Capabilities,Settings,SystemActions,Network,Audio,Power,Apps}.cpp`
- `android/app/.../SystemBridge.kt`

## Tests
- Every answer in the launcher's capability list has a test for on and off.
- Access lost while a menu is open: the menu stays usable and the row goes at the next rebuild.
- Rows of features that are off do not exist, checked against the feature table.
- Host scenarios for firmware and Linux show the same rows as before.

## Done when
- No row in Settings leads nowhere, on a device with nothing granted and on one with everything granted.
