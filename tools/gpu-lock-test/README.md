# GPU Lock Test

A test app (package `org.thimsy.gpulocktest`) that locks up the graphics on purpose. It is for
testing Nano's overlay suspend and the CPU Quick Menu fallback (`nano-rescue`), PLAN.md §4-§6 and
the device checks in §9. It is **not** part of the image: build it and install it by hand on a
test unit.

## Modes

| Mode | What it does |
|---|---|
| `hog` | Every frame draws a full-screen quad whose fragment shader loops N times. N is tuned up (doubled, timed with `glFinish`) until one draw takes about 300 ms; after that it submits back to back without waiting, so the GPU queue stays full. |
| `hang` | Every frame draws with a loop bound of 2^31 - 1 and a data-dependent exit the compiler can't remove, so the job runs until the driver hard-stops or resets the GPU. On a lost context it makes a new one, rebuilds the program and does it again. |
| `stall` | One `hang` draw, then the GL thread waits on its fence with `glClientWaitSync(…, GL_TIMEOUT_IGNORED)`, and the UI thread waits on the GL thread (`queueEvent` and a latch, no timeout). The app never answers. |
| `ui-freeze` | The UI thread sleeps forever. No GPU work. The baseline unresponsive app. |

While it can still draw it shows the mode, the frame counter, the last per-draw time, N, and the
context count and losses. It logs under the tag `GpuLockTest` (the mode, the tuned N, the per-draw
time about every second, context losses). In `hang` the UI thread can also block when the activity
is paused, since `GLSurfaceView` waits for the GL thread to take the pause.

Close it from the Quick Menu: press the function button and choose Close App, then Yes. When the
overlay can't draw because the GPU is stuck, the CPU Quick Menu (`nano-rescue`) appears instead within
about a second, with the same Close App row. If system_server is stuck too, holding the function
button for 2 s opens the CPU Quick Menu. Or `adb shell am force-stop org.thimsy.gpulocktest`.

## Build, install, run

Needs JDK 11 or later (`javac`, `keytool`), `aapt2`, `d8`, `zipalign`, `apksigner` and `zip` on
PATH, and `ANDROID_JAR` set to an API 34 `android.jar`.

```sh
ANDROID_JAR=/path/to/android-34/android.jar bash scripts/build_gpu_lock_test.sh out/gpu-lock-test.apk
adb install -r out/gpu-lock-test.apk
adb shell am start -n org.thimsy.gpulocktest/.Main --es mode hog
adb logcat -s GpuLockTest
```

`--es mode` takes `hog`, `hang`, `stall` or `ui-freeze`. The app then asks on the device first:
choose Start (Cancel has the focus; in touch mode the first pad key only puts it there). The activity is exported, as the launcher's must be, so any app
could send a mode; a lock-up only starts when someone at the device says yes. Without `--es mode`
the app opens on its buttons: pick one with the D-pad and A, by touch, or with the keys 1 to 4
(these start at once).

Each build is signed with a throwaway key unless you pass a keystore as the second argument
(made if missing). To install over a build signed with another key, `adb uninstall
org.thimsy.gpulocktest` first.
