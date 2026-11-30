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

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_H */
