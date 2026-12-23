# AL-05: Window and graphics surface behind the platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 6, 11 (R1)
- **Status:** built. Checked on GitHub (see [Checks](#checks)); not yet run on a device, and the firmware has not been compiled with it.

## Goal
Shared code draws into a surface the platform gives it, and survives that surface being taken away.

## Today
- `NanoMenu.cpp` creates the EGL display, context and window surface itself, from SurfaceFlinger objects, near lines 319, 675 to 821 and 1212. `NanoMenuOverlay.cpp` does the same near 4342.
- SurfaceFlinger types appear 146 times in 11 shared files.
- The `OverlayLayer` seam already hides the overlay's layer, but its `Spec` still carries a compositor pointer and `Created` returns Android objects.
- `nanoplat::Display` covers only scan-out: `startScanout`, `releaseForChild`, `reacquire`.
- Decision OA-11 already allows moving this code.

## Design
A seam, `platform/seams/Window.h`:

```cpp
struct Size { int width, height, turnDeg; };
enum class Event { None, SurfaceLost, SurfaceBack, Resized };

bool open(const Options& options, Size* size);  // display, context and surface, made current
Event poll();                                   // between frames
bool present();                                 // false: the surface has gone
void releaseSurface();                          // keeps the context where possible
bool restoreSurface(Size* size);
void close();
```

- **Firmware:** today's code, moved without change, keeps SurfaceFlinger to itself.
- **Linux:** its existing display code behind the same functions.
- **Launcher:** an `ANativeWindow` handed over from Kotlin.
- **Host:** a script can take the surface away at any frame.

### Losing the surface or the context
1. `SurfaceLost`: stop drawing at once. The Kotlin callback waits until Nano has let go, because Android frees the window when it returns. The wait has a limit.
2. `SurfaceBack`: make the surface again and lay out for the new size.
3. Context lost: every texture, buffer and shader is made again. Nano already loads these at start, so the same path runs with the state kept. Each owner of GL objects gets a `glLost()` call that forgets its handles without deleting them.

### Order of commits
1. The seam, with firmware, Linux and host implementations, and the home moved to it
2. The overlay
3. The remaining SurfaceFlinger types leave shared headers
4. Loss and return

## Files
- `nano/platform/seams/Window.h` and implementations
- `nano/NanoMenu.cpp`, `NanoMenuOverlay.cpp`, `NanoMenuRender.cpp`, `NanoMenuPS3Clock.cpp`, `NanoMenu.h`, `NanoDisplayTargetSf.h`

## Tests
- Host: lose the surface in every kind of screen, return at another size, and compare the picture with a fresh start.
- Host: lose the context 100 times and check that memory does not grow.
- Frame time and start time on Linux before and after.
- The firmware needs an AOSP build and a smoke test. That runs only when the owner asks for a build.

## Done when
- No shared file includes a SurfaceFlinger header.
- Frame times are the same as before within normal variation.

## Risks
- This is the drawing path of the main product. Steps 1 to 3 move code without changing it, and each is its own commit so a fault can be found.

## As built
- **Three ways to a window**, each a feature: a layer of SurfaceFlinger's (`compositor`, the firmware), a window the system gives the app (`app-window`, the launcher), or none (Linux, which draws to the display).
- **Firmware:** its SurfaceFlinger code is in `platform/firmware/SfWindow.cpp`, `SfOverlay.cpp`, `SfSecondScreens.cpp` and `SfClockCapture.cpp`. What `NanoMenu` holds of SurfaceFlinger is one struct, `SfState`, that only those files know.
- **Launcher:** `platform/android/WindowGate.h` passes the window between the system's thread and the render thread. While nothing happens it costs one atomic read a frame. `WindowSurface.cpp` has the EGL part and `WindowMenu.cpp` what Nano does about it.
- **Loss:** the system waits until Nano has let the window go. Nano then stands still without drawing. A window of the same size gets a new surface and Nano goes on. Another size, or a lost context, gets a new context with everything in it made again. The screen and what was chosen in it stay.
- **Host:** `window lost`, `window back W H` and `context lost` are lines a test sends at any frame.

| Launcher | Before | After |
|---|---|---|
| Generated stubs | 41 | **0** |
| Hand-written stand-in headers | 66 | **34** |
| Hand-written stand-ins for the display and `libgui` (`DrmState.cpp`, `gui.cpp`, `NoDisplay`) | 3 | **0** |
| Seams answered in `platform/android/Seams.cpp` | 28 | **27** |

### Different from the design
- **The firmware and Linux do not go through the seam.** They have no window that can be taken away, and one `open()` for all would have changed the order of the firmware's calls. The seam has an implementation in the launcher and on the host only.
- **Objects are deleted, not only forgotten.** The old context is usually still there when Nano lets go, so the ordinary clean-up runs and there is no second list of owners (`glLost()`) to keep. A test checks that every GL object Nano keeps is named in that clean-up.
- **The events are** `SurfaceLost`, `Resized` and `ContextLost`. Nano waits for the window's return with `waitBack()`, so there is no `SurfaceBack`.
- **A new size makes a new context.** Much of Nano's layout is worked out while its textures are made.
- **The display code is left out of the launcher**, by two new lines in the feature table: drawing to the display itself, and video straight from the decoder's memory. That is what removed the stubs. The launcher's video always takes the path that copies each frame.
- **Linux's overlay ends with an error** when it cannot make its layer, and its service starts it again. Before, it waited for ever for a SurfaceFlinger that Linux does not have.
- `onFirstRef` went: it ran before there was a connection and did nothing. `initSurfaceFlingerPath` has no callers; it was moved as it was.

### What is left
- Handing over the window from Kotlin is in [AL-08](https://github.com/KristopherTadlock/thimsy-os/pull/181), through `nanoapp::windowReady()` and `windowGone()`.
- After a new context the music visualiser and the particles start over, and a video's chapter pictures come back only as it plays.
- If the size and the context change at the same moment, the context is made twice.
- `NanoVideo` still includes `libgui` headers for the firmware's and Linux's video, and `NanoMenuMtp.cpp` and `NanoMenuPS3Boot.cpp` include binder's. None of them is SurfaceFlinger's.
- 27 seams still have an empty or simple answer in the launcher, those of the bottom screen among them.

## Checks
On GitHub, for this pull request:
- **Android core:** the launcher's library builds and links with no generated stub.
- **Loss and return, with pictures** (Mesa's software renderer): 14 screens lose the window and return at the same size, lose the context, and return at 960x720 and 720x1280. Each picture is compared with a fresh start at that size. At most 0.06 % of a picture differs. The first setup screen has a moving background, so there the test only checks that it draws.
- **Loss and return, counted** (GL stub): the same screens; no object of a lost context is used again.
- **100 lost contexts:** always 111 GL objects. In a build without the sanitizers the process has 58 804 KiB after the first loss and 58 872 KiB after the hundredth.
- **Linux before and after**, 15 rounds in turns on one machine, optimised, with the GL stub, so this is Nano's own work and not the graphics chip's:

  | Median | Before | After |
  |---|---|---|
  | Start to first frame | 213 ms | 211 ms |
  | Processor time for a frame (middle half of the rounds) | 256.5 µs (230 to 268) | 245.6 µs (238 to 258) |
  | Time between frames | 16.81 ms | 16.81 ms |
  | Draw calls in a frame | 50 | 50 |

  The difference is no larger than between two rounds of the same build.

  Nano's own loop keeps to 60 frames a second, so the frame time only shows late frames. The processor time is what a frame costs.
- **Host tests:** all pass: every scenario that is played today (with the firmware's features), the C++ suites, the tests of the Nano tree, and Linux's program built with CMake.

Not tested:
- a loss while a video plays, in the music visualiser, the photo viewer, the PSP clock or the menu over a game
- anything on a real device, with a real graphics driver
- **the firmware:** it was not compiled. The moved lines were compared with the old ones by a script (home 204 of 204 and overlay 291 of 291 the same, in the same order); the other differences were read.

### To check in the first firmware build
1. It compiles, `drastic-nano` too, which now also builds `NanoMenuTurn.cpp`.
2. The home on the panel, drawn straight to the display and on SurfaceFlinger's layer.
3. The menu over a game: opening it, the picture behind it, turning the screen, plugging a monitor in and out.
4. The second screen on devices that have one.
5. The PSP clock over an app.
6. Video in the player and as wallpaper.
