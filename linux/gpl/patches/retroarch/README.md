# RetroArch 1.22.2: Thimsy's patches

GPL-3.0-or-later, as RetroArch (decision I9). Buildroot applies them in file-name order through
`BR2_GLOBAL_PATCH_DIR` (`gpl/patches/README.md`). The recipe is `package/retroarch/retroarch.mk`;
the design is `docs/linux/overlay.md` 2A.2, 3.3 and 5.3, and the decisions are
`docs/linux/DECISIONS.md` CU-RA-PATCH-1 to 10 and CU-DUAL-8.

| Patch | File | What |
|---|---|---|
| `0001` | `Makefile` | The link line takes `$(THIMSY_PLANE_LIBS)` right after the objects, so the plane hook comes before libdrm, libgbm and libEGL in `DT_NEEDED` and its interposers win. The recipe sets it to `/usr/lib/thimsy/libthimsy-plane.so` with `--no-as-needed` and the rpath. This is "the hook linked into `drm_ctx`": `drm_ctx`'s `drmModePageFlip` and `drmModeSetCrtc`, and `gl`'s and `glcore`'s `eglSwapBuffers`, reach the hook with no `LD_PRELOAD`. |
| `0002` | `runloop.c` | A core's `RETRO_ENVIRONMENT_SET_ROTATION` keeps `video_rotation` (the panel's turn) under the core's rotation, as video init already does through `retroarch_get_rotation()`. Without it a core that turns its picture after the video driver is up shows sideways on a portrait panel. |
| `0003` | `gfx/common/drm_common.c` | `drm_get_connector()` takes the connector `THIMSY_OUTPUT` names (`HDMI-A-1` while docked, the kernel's spelling) when it is connected and has modes; otherwise the monitor index picks, as upstream. |
| `0004` | `frontend/drivers/platform_unix.c` | The default shader folder is `$(ASSETS_DIR)/shaders` (`/usr/share/retroarch/shaders`) when it exists, as the assets and filters already are. The image's one shader set lives there (OA-75 Q7). |
| `0005` | `gfx/common/drm_common.c`, `.h`; `gfx/drivers_context/drm_ctx.c`; `gfx/drivers/drm_gfx.c` | Dual Screen (DUAL-1b1, CU-DUAL-8): the KMS context and the DRM driver open the card with `drm_thimsy_open_card()`, which asks the linked hook's `thimsy_plane_open_card()` first. In Dual Screen that is a copy of the game's display lease, master of its own screen alone; otherwise, or without the hook, the card is opened as upstream. The hook's own `open()` answers only while patch `0001` keeps the hook ahead of libc in `DT_NEEDED`; the explicit call does not depend on the link order. |
| `0006` | `command.c` | Per-app Screen Orientation's live turn (parity item 20, DECISIONS.md ORIENT-APP-3): `THIMSY_ROTATION <0-3>` on stdin sets `video_rotation` and re-applies `retroarch_get_rotation()` through `video_driver_set_rotation()`, so a Quick Menu orientation change turns a running game as the menu closes. Nano sends it through thimsy-stage's `ra` verb. |
| `0007` | `gfx/common/drm_common.c`, `.h`; `gfx/drivers_context/drm_ctx.c`; `command.c`; `configuration.c`; `retroarch.c`; `gfx/video_driver.c`; `input/input_driver.c` | A panel mounted sideways (DECISIONS.md CU-TURN-5): where a display plane can turn a buffer, the KMS context gives the plane hook the turn (`thimsy_plane_turn_fd`, `PLANE_ONLY`) before it reads the connector. RetroArch then sees a landscape panel with `video_rotation` 0, and its own menu, widgets, messages and input overlays are upright too. Its buffers take the modifiers that plane can turn. If the buffers or the first mode set are refused, or no plane turns, `video_rotation` turns the picture as before, and RetroArch leaves its widgets, messages and input overlays out while it does, whatever the user's settings say. `THIMSY_ROTATION` goes to the hook while the hook has the turn. An override saved from the menu keeps the user's own `video_rotation`, never the 0 in memory nor a turn made while playing. |
| `0008` | `input/drivers_joypad/udev_joypad.c` | A pad RetroArch's user may read and not write is opened for reading (ROOT-ORDERS-5: only padd's pads are writable, for their rumble), and one connected during a game is tried for 300 ms until the session has opened its node to the input group. |
| `0009` | `command.c`, `command.h`, `content.h`, `retroarch.c`, `tasks/task_save.c` | Quick Resume with Auto Save State off (DECISIONS.md CU-AUTOSAVE-OFF-2): `THIMSY_SAVE_ON_QUIT` on stdin sets a flag, and the quit that follows writes `<content>.state.auto` as if `savestate_auto_save` were on. The setting is never touched, so nothing of it reaches the user's `retroarch.cfg`. The quit prints `THIMSY_STATE saved` once the file is closed and reads back whole, `THIMSY_STATE none` for a core without states, no game, a failed write, a game other than the one on the command line or a state that was still loading and did not reach the core, and nothing when no state was asked for. thimsy-stage sends the command at a power off and reads the answer. |
| `0010` | `command.c` | `GET_STATUS` answers with the core's library name when RetroArch has no information on the core (DECISIONS.md CU-ARCD-7). Upstream copied the missing system id, a NULL, and crashed; thimsy-stage asks at every Quick Menu, and the question was read as the menu closed. |
| `0011` | `input/drivers/udev_input.c` | A mouse that joins while RetroArch runs (Mouse Mode turned on in a game, CU-ARCD-PAD-MENUS-4) is numbered before the touch screens, as at RetroArch's start; behind them it was the second pointer, which no port reads. |

Nothing here is per frame: `0001` changes the link, `0002` runs when a core sets its rotation,
`0003`, `0005` and `0007` once at video init, `0004` once at start, and `0006` only when the overlay sends
`THIMSY_ROTATION`. `0008` runs once for each pad connected, and `0009` once as a game starts, at a state load and at a quit that writes a state. `0011` runs when an input device joins or leaves. With `video_rotation` 0 (every output that
is not turned) `0007` changes nothing.

**What was built.** On GitHub Actions on 2026-12-22 RetroArch with `0001` to `0007` was cross-built for
aarch64 by Buildroot, and run on the kernel's virtual display with `0007` as it is now (DECISIONS.md
CU-TURN-10). On 2026-12-23 `0001` to `0009` were applied in order to `v1.22.2`'s own copies of the files they
change; `test_retroarch.py` compiles `0009`'s new functions with stand-ins for RetroArch. The image that
first ran on an RG ARC-D (2026-12-26, CU-ARCD-7) had `0001` to `0009`. Buildroot applies a patch with an offset but never with
fuzz, so a hunk whose context is wrong stops the build (`make retroarch-patch` tries the series alone).
On 2026-12-26 `0010` was applied to the image's own patched source with no fuzz, and that
RetroArch was built and run on a PC with a stand-in core: with the RG ARC-D's `retroarch.cfg` it
crashed at `GET_STATUS` without the patch and answers with it.

All patches lie in this folder. Buildroot reads a folder named after the version (`1.22.2/`) in place of it,
not beside it: a patch put there alone would leave these out, and the recipe's check of the hook's place
in `DT_NEEDED` would then stop the build.
