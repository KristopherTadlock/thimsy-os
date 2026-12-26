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

/* 1 when the hook can forward every call it interposes to the library behind it, and the session
 * has not turned it off for this launch (THIMSY_HOOK=none: the definition's "hook: none", or safe
 * mode). A program that links the hook (Thimsy's SDL hands out the interposers from
 * SDL_LoadFunction) uses it only then; at 0 it uses the libraries directly, as without the hook. A
 * linked hook finds the real functions by handle where RTLD_NEXT cannot reach them (libc and the
 * libraries come before it in the search order). Any thread. */
int thimsy_plane_ready(void);

/* Thimsy's SDL under copy (i) (docs/linux/global-shaders.md 3.4): SDL runs the global shader as its
 * own rotation blit, so the hook must leave its flips alone. 1 to take the shading over, 0 to give
 * it back. Any thread. */
void thimsy_plane_shade_owned(int owned);

/* The hook's current global shader settings generation, so a host that shades itself can tell when
 * to re-read the store. Any thread. */
unsigned thimsy_plane_settings_generation(void);

/* Thimsy's SDL, with THIMSY_SDL_GATE_AUDIO set (check Z11's fix, docs/linux/overlay.md 2A.5): fn
 * is called with 1 when the pause gate closes and 0 when it lifts, on the hook's thread, outside the
 * hook's locks (after the hook's thread released them; never on the game's render thread), once per
 * change; a listener set while the gate holds is told 1. One listener; NULL removes it, and a
 * replaced or removed listener is not running when this returns (unless it is the caller). Any
 * thread. SDL looks it up with dlsym, so an older hook without it only leaves the audio running. */
void thimsy_plane_gate_listener(void (*fn)(int held, void* user), void* user);

/* Per-app Screen Orientation's live turn for Thimsy's SDL (parity item 20): the new launch
 * rotation (0, 90, 180, 270) the overlay sent on overlay.sock (`rotation <deg>`), in the session's
 * convention, as THIMSY_PANEL_ROTATION holds it (counter-clockwise), or -1 when it sent none this
 * launch. SDL reads it at each swap and, when it changed, turns itself and tells the window its new
 * size (SDL2's SDL_WINDOWEVENT_RESIZED, then SIZE_CHANGED; SDL3's SDL_EVENT_WINDOW_RESIZED). Any
 * thread; look it up with dlsym, so an older hook without it leaves SDL at its launch rotation. */
int thimsy_plane_rotation(void);

/* For a window SDL cannot turn while it runs (an SDL_Renderer window that turns its own projection
 * by the rotation it read when it was made): the hook's copy turns SDL's panel-sized frames by
 * `clockwise` (0, 90, 180, 270; anything else is 0, the copy off), fitted to the panel with black
 * bars, until the next launch passes the new rotation at start. Any thread. */
void thimsy_plane_turn_copy(int clockwise);

/* Nano's keyboard over the game (KEYBOARD; docs/linux/DECISIONS.md CU-KEYBOARD): Thimsy's SDL calls
 * these for a game's SDL_StartTextInput, as SDL on Android shows Nano Keyboard. The hook asks Nano
 * through nano-144's keyboard bridge (the store's sys.gammaos.nano.osk_* keys and two files in
 * /run/thimsy/osk); `nano --overlay` shows its keyboard over the game, which keeps running, and
 * answers with the text or a cancel. None of the three waits for Nano. Any thread. SDL looks them
 * up with dlsym, so an older hook without them leaves SDL with no screen keyboard, as upstream. */
#define THIMSY_PLANE_OSK_TEXT 0
#define THIMSY_PLANE_OSK_PASSWORD 1 /* Nano masks what is typed */

/* Asks for the keyboard: 1 when asked, 0 when the folder could not be written or a request is still
 * out (asked or up): its answer goes to the caller that made it, so only a caller told 1 polls and
 * closes. */
int thimsy_plane_osk_open(int type);
/* The same with the field's text for the keyboard to open on (Android's bridge prefills it the same
 * way: nano_osk_in.txt): Cog's text fields and its address prompt (CU-BROWSER). NULL or "" opens
 * it empty; text past 8 KB is cut on a UTF-8 character. */
int thimsy_plane_osk_open_text(int type, const char* text);

#define THIMSY_PLANE_OSK_NONE (-1)  /* nothing asked */
#define THIMSY_PLANE_OSK_SHOWN 0    /* asked or up: poll again */
#define THIMSY_PLANE_OSK_COMMIT 1   /* the user's text is in text (NUL-terminated, cut to cap - 1 bytes
                                     * on a UTF-8 boundary); the keyboard is down */
#define THIMSY_PLANE_OSK_CANCEL 2   /* backed out, Nano did not take the request in 3 s, or the overlay
                                     * went away with its keyboard up; down */

/* Where the request stands; text is written only on a commit. */
int thimsy_plane_osk_poll(char* text, unsigned long cap);

/* Withdraws the request (the game stopped its text input): Nano closes its keyboard. */
void thimsy_plane_osk_close(void);

/* Dual Screen's display lease (DUAL-1; docs/linux/DECISIONS.md CU-DUAL): the session leases the
 * game's screen and the game inherits the lease, named by THIMSY_DRM_LEASE_FD. For path
 * "/dev/dri/card0", the card the lease was made on, this returns a new descriptor for the lease
 * (close-on-exec when flags hold O_CLOEXEC), on which the game is DRM master of its own screen; for
 * any other path, or with no lease, -1 with errno ENOENT, and the caller opens path itself. A
 * preloaded hook does this in its open(); Thimsy's SDL and RetroArch, which link the hook and so
 * reach libc's open first, ask here before they open the card. Any thread; look it up with dlsym. */
int thimsy_plane_open_card(const char* path, int flags);

/* The turn of a panel mounted sideways, for a DRM descriptor the program shows its frames on
 * (docs/linux/DECISIONS.md CU-TURN-1; docs/linux/overlay.md 3.3). THIMSY_TURN_ON: the hook turns them;
 * the program is shown a landscape panel, draws upright, and its commits are rewritten so that a display
 * plane turns its own buffers, or, where none does, a copy of each one. THIMSY_TURN_PLANE_ONLY: only
 * where a plane turns them. THIMSY_TURN_SELF: the program turns this descriptor's frames itself, so
 * THIMSY_TURN_COPY=auto leaves them alone. THIMSY_TURN_OFF: the descriptor is about to be closed, or the
 * program takes the turn back; the rotating plane goes off. Called before the program reads the
 * connector's modes.
 *
 * Returns, for ON and PLANE_ONLY: 1 when the hook has the turn (also on a panel that is not turned, where
 * the program's calls go on unchanged until a live orientation turns the picture); 0 when it declines, and
 * the program must turn its picture or say it cannot; -1 when the hook cannot see the program's calls. A
 * second ON for the same descriptor returns 1 only once a mode was read through the hook on that file, else
 * -1: whoever reads the modes then goes past the hook. 0 for SELF and OFF. Any thread. */
#define THIMSY_TURN_OFF 0
#define THIMSY_TURN_ON 1
#define THIMSY_TURN_PLANE_ONLY 2
#define THIMSY_TURN_SELF 3
int thimsy_plane_turn_fd(int fd, int how);
/* The modifiers a program registered so may give its buffers of this DRM format for a plane to turn them,
 * the widest choice; returns how many of up to max were written. */
int thimsy_plane_turn_modifiers(int fd, unsigned format, unsigned long long* out, int max);
/* The live orientation, in the session's counter-clockwise degrees (THIMSY_PANEL_ROTATION's convention),
 * for a program that is told of it itself (RetroArch); else overlay.sock's `rotation` brings it. */
void thimsy_plane_set_rotation(int session_degrees);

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
