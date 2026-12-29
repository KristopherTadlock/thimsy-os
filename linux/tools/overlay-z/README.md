# overlay-z: the overlay's Phase 0 test programs

Small programs for the device checks of `docs/linux/overlay.md` section 12 (Z0 to Z12, S2, S5 to
S8), which section 12.1 lists check by check with each invocation. They run on dev images only:
`linux/package/thimsy-devtools` builds them, and only `configs/fragments/features/devtools.fragment`
(`# tiers: dev`) selects it. MIT, C11, no Nano code. *`tests/run.sh cxx` compiles them
where their libraries' development files are, as on GitHub; not yet run on a device.*

| Program | What |
|---|---|
| `ovz-game` | The KMS test game: legacy flips or atomic commits, vsync on or off, CPU or GLES drawing; counts flip events, missed vblanks, EBUSY and foreign events. `--inject-menu MS` adds the menu plane the way the plane hook will (Z2, Z8): in the game's flips, and alone after 2 silent frame periods while `--freeze-for` holds the game (`--secs` does not count the freeze); `--input` and `--flash` time key presses to the flip (S2, S6); `--save` and `--baseline` compare two runs (exit 1 unless PASS); a run stopped early is NOT FINISHED, neither compared nor saved |
| `ovz-plane` | `dump`: planes, connectors and CRTCs (Z0). `commit`: one atomic two-plane commit, premultiplied or straight alpha, linear, AFBC or a dumb buffer drawn by EGL on the render node, watched in the kernel log (Z1) |
| `ovz-sdl` | An SDL2 test card through `SDL_Renderer` or raw GLES (Z3, Z5, Z7) |
| `ovz-sample` | BusyBox sh samplers: GPU engine time, devfreq and current (Z6); memory (S7); mapped libraries (Z4, Z7); the launch path (S5); ALSA streams (Z11, S8); kernel log patterns (Z5, Z9, Z12) |
| `ovz-run` | Runs a KMS program from SSH with the home stopped, and lets the session start it again afterwards |

Every program prints the check it serves and its pass rule first.

## Files

| Part | Files |
|---|---|
| Pure core (host-tested) | `src/ovz_core.[ch]`: the check table, flip statistics, the saved report and Z2's and S2's comparisons, modifier names and the IN_FORMATS parser, kernel log records, the test pictures |
| KMS | `src/kms.[ch]`: opening the card as DRM master, connector, CRTC and mode, properties by name, dumb buffers, atomic requests |
| GLES on GBM | `src/egl_gbm.[ch]`: a window surface on the KMS device (the GL game, AFBC buffers), a surfaceless context on the render node drawing into a dumb buffer's dma-buf |
| Programs | `src/ovz_game.c`, `src/ovz_plane.c`, `src/ovz_sdl.c`, `scripts/ovz-sample`, `scripts/ovz-run` |
| Tests | `tests/core_test.c` (`make check`); `linux/tests/test_devtools.py` (the package, the check table against section 12, the samplers on a fake `/proc` and `/sys`) |

## Build

```sh
nice -n 19 make -C linux/tools/overlay-z -j1 check   # the core's tests (no libdrm, GL or SDL)
make -C linux/tools/overlay-z                         # the programs (libdrm, gbm, EGL, GLES 2, SDL2)
```

## Running a check

From an SSH shell on a dev image: `ovz-run ovz-game --legacy --save /tmp/bare.txt`, then
`ovz-run ovz-game --legacy --inject-menu 500 --baseline /tmp/bare.txt`. `ovz-run` pauses
thimsy-session and stops Nano for the run; while it runs, Power and sleep do nothing. No program
writes to the eMMC; `ovz-game` writes two markers to the kernel log.
