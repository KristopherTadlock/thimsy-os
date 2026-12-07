# libthimsy-plane

The plane hook that runs inside each game (`docs/linux/overlay.md` 2A, section 10). C11 with no
libstdc++, MIT, built for aarch64 and armhf. It is linked into Thimsy's SDL2, SDL3 and RetroArch's
`drm_ctx`, and given to other games as `LD_PRELOAD=/usr/lib/thimsy/libthimsy-plane.so`.

This is the library's skeleton with the **global shader** part written (OA-70,
`docs/linux/global-shaders.md` 3): the menu plane, the pause gate and the rest of the overlay protocol
are phase O2's and are not here yet.

| Part | Files | What |
|---|---|---|
| Core (pure, host-tested) | `src/core/fbtable.*`, `src/core/shadestate.*` | the game's framebuffers by id (ids are reused, so a stale import is never served); the shader path per launch (S1, S2, none), when a flip is shaded, the re-shade while the game is paused, the 10 s free, the `shader` line for overlay.sock |
| Real functions | `src/shell/real.c` | `RTLD_NEXT` lookups, and `dlsym` itself so libraries loaded with `dlopen` reach the hook |
| Interposers | `src/shell/interpose.c` | `drmModePageFlip`, `drmModeSetCrtc`, `drmModeAtomicCommit` (with `drmModeAtomicAddProperty` and `drmModeAtomicFree` to find the primary plane's `FB_ID`), `eglSwapBuffers`; record-only `gbm_create_device`, `drmModeAddFB`, `drmModeAddFB2`, `drmModeAddFB2WithModifiers`, `drmModeRmFB`, `drmModeCloseFB` |
| The shader pass | `src/shell/shade_pass.c` | the hook's surfaceless GLES context on the game's display, framebuffer import by dma-buf, three scanout buffers on the game's GBM device (or dumb buffers), path S1 at the flip, path S2 at the swap with the game's GL state saved and restored |
| The hook's thread | `src/shell/hook.c` | inotify on the store, compiles in a shared context, the re-shade while paused, freeing |
| The pixel grid's worker | `src/shell/grid_worker.c` | a second thread at normal priority that runs the shared tracker on the profiles path S1 reads back, and hands the locks back; the flip never waits for it |
| overlay.sock | `src/shell/overlay_link.c` | the `shader <status> <reason>` message only, until O2 |

With the shader off every interposer is a pass-through: a call, a flag check and the real function.

Tests: `make check` builds `tests/core_test.c` (no libdrm or GL needed). Builds are paused (OA-36):
the C is written, not compiled.
