# AL-05: Window and graphics surface behind the platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 6, 11 (R1)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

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
