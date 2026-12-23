# AL-06: Staying open after a game starts

- **Stage:** 1, Proof
- **Depends on:** [AL-05](05-window-surface.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 5, 11 (R2)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
A home app stays alive while a game runs and comes back quickly. Thimsy OS keeps exiting as it does now.

## Today
- Shared code calls `commitLaunch()` in 70 places in 7 files. Each is followed by its own steps that end Nano.
- `Launcher::nanoExitsOnLaunch()` exists, answers true everywhere, and nothing reads it.
- After a game, Nano starts again from saved state.

## Design
### One path after every launch
```cpp
enum class LaunchResult { Started, Failed };
void NanoMenu::afterLaunch(LaunchResult result, const std::string& message);
```
- Every launch site calls it in place of its own ending.
- **Failed:** Nano stays and shows the message. This is new on every platform only where the platform can report a failure.
- **Started, platform exits:** exactly today's steps.
- **Started, platform stays:** enter the **Game Running** state.

### Game Running
1. Save the return place, as today.
2. Stop drawing, timers, video and sound. Release the surface.
3. Drop large caches. Keep the library in memory unless Android reports low memory.
4. Wait on one event: return to front, low memory, or end.

### Return
- Take the surface back, then refresh only what can have changed: play time and last played, saves, cards, battery, network, installed apps.
- Return to the same place, with the game selected.
- If the game may still be running, the first row is **Resume**.

### Finding what relied on a fresh start
- A host run launches and returns 100 times. It compares the drawn home, open files, threads and memory with the first return.
- Each static that has to be reset is moved into one `resetForReturn()` function.

## Files
- `nano/NanoLaunchCommit.h/.cpp`, `nano/NanoGameRunning.h/.cpp` (new)
- the seven files with launch sites
- `nano/platform/host/FakeLauncher.cpp`: a "stays" mode

## Tests
- For each launch site, a host test that the keys written and their order are unchanged on the firmware and Linux.
- Staying: launch, return, launch fails, card removed while away, low memory while away, language changed while away.

## Done when
- No launch site ends Nano itself.
- 100 launches and returns show no growth and no difference in the picture.

## Risks
- A missed site would end the launcher when a game starts. A test lists every `commitLaunch()` call and requires `afterLaunch()` after it.
