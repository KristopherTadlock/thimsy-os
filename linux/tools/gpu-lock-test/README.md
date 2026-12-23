# GPU Lock Test (Linux)

A test program that locks up the graphics on purpose, for `docs/linux/overlay.md` 8.1 and check
Z12: what the Quick Menu over a game does when the game wedges the GPU, and later the CPU Quick Menu
(`thimsy-rescue`). The Linux counterpart of the Android tool in `tools/gpu-lock-test` (nano-144, with
f50cadc9's probe mode): the same five modes, numbers and log lines, reimplemented in C (MIT) from
that tool's README. Dev images only (`linux/package/thimsy-devtools`). *`tests/run.sh cxx` compiles it
where SDL2's development files are, as on GitHub; not yet run on a device.*

GLES 3 through Thimsy's SDL2 on KMSDRM, so the plane hook attaches as it does to a game.

The context is the Android tool's: ES 3, lost on a GPU reset (`EGL_LOSE_CONTEXT_ON_RESET_EXT`).
SDL2's EGL code never passes a reset strategy to `eglCreateContext`, so the program makes this
context through EGL itself, on SDL's display, config and surface, and makes it current there;
`SDL_GL_SwapWindow` still swaps SDL's surface. A lost context is destroyed and made again. If the
driver lacks `EGL_EXT_create_context_robustness`, the program logs `no reset notification` and draws
on SDL's plain context, so it cannot see a reset on that driver: `hang` and `stall` go on, and
`probe` stops only on a short draw (`docs/linux/PARITY.md` section 3). The context line in the log
says which one it got.

## Modes

| Mode | What it does |
|---|---|
| `hog` | A full-screen draw whose fragment loop runs N times. N is doubled (timed with `glFinish`) until one draw takes about 300 ms, then scaled once; after that draws go back to back without waiting, so the GPU queue stays full. |
| `hang` | Every frame a draw with a loop bound of 2^31 - 1 and a data-dependent exit the compiler cannot remove, so the job runs until the driver stops or resets it. A lost context is made again and it goes on. A fence follows every draw; about every second the log says how soon the last draw was seen finished and how many are pending, and the status line shows the age of the oldest pending draw. A fence signals when its job ends for any reason, so an "endless" draw seen finished within milliseconds had its job ended early. |
| `stall` | One `hang` draw, then the drawing thread waits on its fence with `GL_TIMEOUT_IGNORED` and reads no events: the program never answers. If the wait returns, the log says whether the draw wrote the centre pixel, a lost context is made again, and it starts again. |
| `ui-freeze` | The program sleeps for ever. No GPU work. The baseline unresponsive game. |
| `probe` | Offscreen (64x64), one draw per frame with a loop bound that doubles from 1024 to 2^31 - 1, each waited on and read back: how long it took and how many of its pixels it wrote. A draw that wrote fewer pixels, or a context reset, was cut short: the probe stops and says so (`probe: the draw of N=... stopped after ... ms with ... of ... pixels written`). A complete draw that is only quicker than the smaller draws predict is noted, not taken as a stop. Missing pixels with a GL error and no reset are `no answer`, not a stop. The clock starts when the draws of an earlier mode have ended. A draw still running after 30 s is a real lock (`... is still running: a real lock`), and it is waited on. |

Every draw writes its own tag (1 to 250) in blue, so a pixel an earlier draw left is never counted
as this draw's. A second thread prints `status:` every second: the mode, frames, the last draw's
time, N, contexts and context losses, GL errors, the time since the last frame began, and the
probe's result. Log lines start with `gpu-lock-test:`.

## Run

```sh
ovz-run gpu-lock-test --mode probe    # from SSH on a dev image (ovz-run stops the home for the run)
ovz-sample kmsg gpu --secs 120        # beside it: the driver's job timeouts and resets
```

Without `--mode` it shows five columns (hog red, hang orange, stall magenta, ui-freeze blue, probe
green): pick one with left, right and South (A), or the keys 1 to 5, which start at once. Unlike
the Android app it asks no Start or Cancel first: only dev images carry it, and only someone at a
shell starts it (`docs/linux/PARITY.md` section 3).

Close it from the Quick Menu (Close Game, `close now`), or kill it from the shell.

## Build

```sh
nice -n 19 make -C linux/tools/gpu-lock-test -j1 check   # the core's tests (no SDL or GL)
make -C linux/tools/gpu-lock-test                         # the program (SDL2, EGL, GLES 3)
```

`src/glt_core.[ch]` is the pure core (modes, hog's tuning, probe's verdicts, the hang watch, the tag,
the written-pixel count), tested by `tests/core_test.c`. `linux/tests/test_devtools.py` pins its
numbers to the Android tool's.
