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
| `stall` | One `hang` draw, then the GL thread waits on its fence with `glClientWaitSync(…, GL_TIMEOUT_IGNORED)`, and the UI thread waits on the GL thread (`queueEvent` and a latch, no timeout). The app never answers. If a reset costs it the context, it stalls again on the next one. |
| `ui-freeze` | The UI thread sleeps forever. No GPU work. The baseline unresponsive app. |
| `probe` | Measures what the driver does with long draws, instead of assuming it. Offscreen (64x64), one draw per frame with a loop bound that doubles from 1024 to 2^31 - 1. Each draw is waited on and read back: how long it took and how many of its pixels it wrote. The smaller draws give the GPU's rate; a draw that writes fewer of its pixels, or the context reports a reset, was cut short: the probe ends there and says so (`probe: the draw of N=… stopped after … ms with … of … pixels written`). A complete draw that is only quicker than predicted is noted, not taken as a stop (the GPU clock may have risen). Missing pixels with a GL error and no reset are `no answer`, not a stop. The clock starts when the draws submitted before (another mode's, or one a pause left) have ended. A draw still running after 30 s is a real lock (`probe: … still running: a real lock`); the GL thread keeps waiting on it. |

`hang` also puts a fence after every draw and logs, about every second, how soon the last draw
was seen finished and how many are pending; the status line shows the age of the oldest pending
draw. A fence signals when its job ends for any reason, so an "endless" draw seen finished within
milliseconds had its job ended early (by the driver, or a fault), not run to its end. When the GPU is
really stuck, the screen and the GL thread stop with it; a thread of its own then goes on logging
`hang: the GL thread has been held in frame #… for … s`, and from 30 s on `a real lock`. `stall` logs,
when its fence wait returns, whether its draw wrote the centre pixel. Every draw writes its own tag
in blue, so a pixel an earlier draw left is never counted as this draw's. On the RG Cube (test 47)
`hang` and `stall` draws ended within milliseconds and the Quick Menu opened normally over them.
That app left the shader's integers at `mediump`, which a driver may make 16 bits wide, so its loop
may never have been longer than 32767 steps. The result says nothing about the driver: measure again
with a build whose shader has `precision highp int;` (`probe` says where a draw stops).

Choosing the mode that is running starts it afresh: a finished `probe` runs again, `hog` tunes again.
A mode begins when the GL thread is free for its next frame; until then the status line says `not begun`
and which mode still holds it. `stall` takes the buttons away only once its draw is submitted. `ui-freeze`
freezes once the mode before has ended, or after 10 s if a hang still holds the GL thread: a frozen screen
that says `not begun` is not the baseline.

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

`--es mode` takes `hog`, `hang`, `stall`, `ui-freeze` or `probe`. The app then asks on the device first:
choose Start (Cancel has the focus; in touch mode the first pad key only puts it there). The activity is exported, as the launcher's must be, so any app
could send a mode; a lock-up only starts when someone at the device says yes. Without `--es mode`
the app opens on its buttons: pick one with the D-pad and A, by touch, or with the keys 1 to 5
(these start at once).

Each build is signed with a throwaway key unless you pass a keystore as the second argument
(made if missing). To install over a build signed with another key, `adb uninstall
org.thimsy.gpulocktest` first.
