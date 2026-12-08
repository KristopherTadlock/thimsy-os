/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's exported API for the programs that link it (Thimsy's SDL2 and SDL3, RetroArch's
 * drm_ctx). Games that get the hook through LD_PRELOAD never call it.
 */
#ifndef THIMSY_PLANE_H
#define THIMSY_PLANE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Thimsy's SDL under copy (i) (docs/linux/global-shaders.md 3.4): SDL runs the global shader as its
 * own rotation blit, so the hook must leave its flips alone. 1 to take the shading over, 0 to give
 * it back. Any thread. */
void thimsy_plane_shade_owned(int owned);

/* The hook's current global shader settings generation, so a host that shades itself can tell when
 * to re-read the store. Any thread. */
unsigned thimsy_plane_settings_generation(void);

/* Thimsy's SDL, with THIMSY_SDL_GATE_AUDIO set (check Z11's fix, docs/linux/overlay.md 2A.5): fn
 * is called with 1 when the pause gate closes and 0 when it lifts, on the hook's thread, outside the
 * hook's locks, once per change. One listener; NULL removes it. Any thread. SDL looks it up with
 * dlsym, so an older hook without it only leaves the audio running. */
void thimsy_plane_gate_listener(void (*fn)(int held, void* user), void* user);

/* Reserved for the fused copy (i) and shader pass (docs/linux/global-shaders.md 3.4; not written
 * yet: it needs the runner to take a source already in the picture's orientation, TODO.md
 * "SDL-PATCH"). Thimsy's SDL looks it up with dlsym and, when the hook offers it, calls
 * thimsy_plane_shade_owned(1) and then, for each frame, with its blit context current and the
 * panel-sized scanout surface bound as framebuffer 0:
 *   int thimsy_plane_shade_blit(EGLDisplay dpy, unsigned texture, int src_w, int src_h,
 *                               int dst_w, int dst_h, int rotation);
 * texture is the app's landscape frame (row 0 at t = 0), rotation the panel's clockwise turn; the
 * hook returns 1 when it drew the shaded, turned frame over the whole target (leaving the
 * context's GL state as it found it), 0 when no shader is on (SDL then draws its plain blit). */

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_H */
