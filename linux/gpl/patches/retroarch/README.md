# RetroArch 1.22.2: Thimsy's patches

GPL-3.0-or-later, as RetroArch (decision I9). Buildroot applies them in file-name order through
`BR2_GLOBAL_PATCH_DIR` (`gpl/patches/README.md`). The recipe is `package/retroarch/retroarch.mk`;
the design is `docs/linux/overlay.md` 2A.2, 3.3 and 5.3, and the decisions are
`docs/linux/DECISIONS.md` CU-RA-PATCH-1 to 10.

| Patch | File | What |
|---|---|---|
| `0001` | `Makefile` | The link line takes `$(THIMSY_PLANE_LIBS)` right after the objects, so the plane hook comes before libdrm, libgbm and libEGL in `DT_NEEDED` and its interposers win. The recipe sets it to `/usr/lib/thimsy/libthimsy-plane.so` with `--no-as-needed` and the rpath. This is "the hook linked into `drm_ctx`": `drm_ctx`'s `drmModePageFlip` and `drmModeSetCrtc`, and `gl`'s and `glcore`'s `eglSwapBuffers`, reach the hook with no `LD_PRELOAD`. |
| `0002` | `runloop.c` | A core's `RETRO_ENVIRONMENT_SET_ROTATION` keeps `video_rotation` (the panel's turn) under the core's rotation, as video init already does through `retroarch_get_rotation()`. Without it a core that turns its picture after the video driver is up shows sideways on a portrait panel. |
| `0003` | `gfx/common/drm_common.c` | `drm_get_connector()` takes the connector `THIMSY_OUTPUT` names (`HDMI-A-1` while docked, the kernel's spelling) when it is connected and has modes; otherwise the monitor index picks, as upstream. |
| `0004` | `frontend/drivers/platform_unix.c` | The default shader folder is `$(ASSETS_DIR)/shaders` (`/usr/share/retroarch/shaders`) when it exists, as the assets and filters already are. The image's one shader set lives there (OA-75 Q7). |

Nothing here is per frame: `0001` changes the link, `0002` runs when a core sets its rotation,
`0003` once at video init, `0004` once at start.

**Not compiled (OA-36).** Each hunk's context lines were read from RetroArch's `v1.22.2` tag
through a web reader, line by line, not from a checkout, and the line numbers are estimates.
The first `make retroarch-patch` checks that every hunk applies with no fuzz; a hunk that needs
an offset is fine, a hunk that needs fuzz or fails is fixed then (TODO.md, "Catch-up RA-PATCH").
