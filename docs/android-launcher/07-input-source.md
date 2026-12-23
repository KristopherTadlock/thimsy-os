# AL-07: One source for controller and touch input

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 6, 11 (R4)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Shared code reads input from one source that each platform fills, so the app can feed it Android's key and motion events.

## Today
- Shared code opens `/dev/input` devices and reads them directly: 126 mentions in 19 files, 51 of them in `NanoMenuInput.cpp`.
- The **MenuFeed** seam already lets Linux supply `input_event` records from another process. `pollInput` treats it as one more device.
- `NanoPadStandard.h` and `mods/device-keys.json` turn a device's buttons into positions and printed labels.

## Design
A seam, `platform/seams/InputSource.h`:

```cpp
struct DeviceInfo { int id; std::string name; int vendor, product; Kind kind; Buttons buttons; Axes axes; };

int waitFd();                          // for the main loop to sleep on
size_t read(std::vector<Event>* out);  // event with device id and time
std::vector<DeviceInfo> devices();     // read when it changes
```

- **Firmware and Linux:** today's device reading, moved behind it. MenuFeed becomes one of its devices.
- **Launcher:** Kotlin writes records to a pipe. Nano sleeps on the pipe, so there is no polling.
- **Host:** the scripted source, without fake device files.
- Raw reading that is about hardware and not menus (calibration, vibration, player lights) stays in the platform and is a feature of its own (AL-03).

### Android events
| Android gives | Nano gets |
|---|---|
| key down and up | the key's position code, from the scan code where the device has one, else from the key code |
| key repeat | dropped; Nano makes its own repeat |
| stick, trigger and D-pad axes | axis events, scaled with the range the device reports |
| touch | position in window pixels, pointer id, down, move, up |
| window loses focus | release of everything held |

- Back is a key like the others. Home never reaches an app.
- A controller that is removed releases what it held.

### Matching a device
Apps know the maker and model names, not the firmware name. `device-keys.json` gains an optional `android` match with maker and model. An unknown controller uses the standard layout.

## Files
- `nano/platform/seams/InputSource.h` and implementations
- `nano/NanoMenuInput.cpp` and the other files that read events
- `mods/device-keys.json` and its schema

## Tests
- Recorded event sequences give the same menu actions before and after on Linux and the host.
- A table test from Android events to positions for a standard pad, an Xbox pad and each known device.
- Lost focus, removed controller and two controllers at once.
- Input delay on Linux before and after.

## Done when
- No shared menu file opens an input device.

## Risks
- Player slots (up to 16 controllers) are being added in open pull request 162. This work starts from the code after that merge, or it would be done twice.
