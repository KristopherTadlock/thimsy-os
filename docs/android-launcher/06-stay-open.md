# AL-06: Staying open after a game starts

- **Stage:** 1, Proof
- **Depends on:** [AL-05](05-window-surface.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 5, 11 (R2)
- **Status:** built and tested on GitHub. Not run on a device, and the firmware is not compiled with it. "As built" below lists what differs from the design.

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

## As built
- **One end for every launch:** the six places that ended Nano after a launch call `NanoMenu::afterLaunch()`. The other launches from the home play the launch effect, and the end of that effect is one of the six. On the firmware and Linux `afterLaunch()` sets the same flag as before, at the same moment.
- **Staying is a feature,** `stays-open` in the feature table: on in the launcher, off on the firmware and Linux, whose Nano holds nothing of it.
- **Waiting:** `platform/android/GameRunning.cpp`. Nano stops its video, sound and music, writes what is unsaved, lets the window go and waits. It wakes when the app is in front again, and once a second to say that it is alive.
- **Return:** the window is taken back, `resetForReturn()` sets back what a fresh start would have, Recently Played is read again, and the cards and games are looked through in the background. Battery, network and installed apps are followed by the main loop as always.
- **What the system says** comes through `platform/seams/AppState.h`: in front, away, short of memory. The app's Kotlin side calls `nanoapp::appFront()`, `appAway()` and `appLowMemory()`.
- **Failed:** the launcher's platform code says why a start failed, and Nano shows that. If a start was accepted but nothing came in front of the launcher within ten seconds, Nano comes back with "The game did not start".

### Different from the design
- **`afterLaunch()` replaces the endings, not each of the 70 calls.** Most of those calls write a part of one launch.
- **The code is in `platform/android/`,** not in `nano/NanoGameRunning.cpp`: only the launcher has it.
- **Pictures are given back** when Android reports low memory, and at once on a device with less than 3 GB. The library lists stay in memory in both cases. They are small beside the pictures, and reading them again would slow the return.
- **Resume is the first row of the Quick Menu,** which is there in every theme but may be a few presses away.
- The DS player ends Nano in a way of its own. The launcher has no DS player, so that is unchanged.

### What is left
- The launcher cannot start games yet: the first one is AL-08, all emulators AL-10. Until then a start fails with "Starting games is not available yet."
- Nothing calls `appFront()`, `appAway()` and `appLowMemory()` yet: that is AL-08 too.

## Checks
On GitHub, for this pull request:
- **Every launch, before and after,** on the firmware's and Linux's features, against the pull request's base: the keys that change, their order and values, the launch itself, the end of the display, the exit and the files written are the same. Covered: a game from a system's list and from Recently Played, each with a core and with an emulator's app; the Minima theme; an app; Android's settings; the browser, chosen and asked for; the old menu's RetroArch and app; and Linux's Quick Resume. The first four, Minima and the app ran on both; settings, browser and the old menu on the firmware's features only.
- **A test lists every `commitLaunch()` call** and what follows it. A new one fails until it is entered there. Nothing but `afterLaunch()` may end the main loop.
- **Staying open,** once with counted and once with drawn graphics: a game and back in the four themes, Recently Played after the return, a start that fails, a start that never shows, Resume, low memory (and another window size), a card removed, another language, and the app closed while the game runs.
- **100 games in a row,** without the sanitizers:

  | After | Open files | Threads | GL objects | Memory in use | Size of the process |
  |---|---|---|---|---|---|
  | 1 game | 14 | 13 | 119 | 1,221,808 bytes | 50,424 KiB |
  | 10 games | 14 | 12 | 119 | 1,232,064 bytes | 50,112 KiB |
  | 100 games | 14 | 11 | 119 | 1,277,104 bytes | 49,796 KiB |

  Memory in use grows by about 500 bytes a game. The test's own launcher keeps a record of each start, which is about that size; it was not measured apart. The picture after 100 games differs from the first in 0.01 % of its area.
- **Linux before and after:** start 252 ms in both, processor time for a frame 208.1 and 207.3 µs, 50 draw calls in both.

Not tested:
- the launches this host cannot reach: the DS player, and Quick Resume's previews on the firmware. Their lines were read, and the list of calls covers them.
- a video, music or the setup screens open when a game starts
- anything on a real device: how long the return takes there, and what Android does with the memory

### To check in the first firmware build
1. It compiles.
2. A game from a system's list, from Recently Played and from Quick Resume, and an app: Nano leaves, the game shows, and Nano is back at its place afterwards.
3. A DS game with each DS player.
