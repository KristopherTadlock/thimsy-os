/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The menu plane's decisions inside the hook (docs/linux/overlay.md 2A.4 to 2A.6, section 8 guard
 * 2), on an injected clock: which path the menu takes (a, b, c, d or none), the plane-refusal
 * demotion counter, the menu buffers' release bookkeeping, `shown` and `hidden`, the pause gate's
 * state, when the hook's thread commits alone, (d)'s put-back time limit, and the heartbeat
 * watchdog. Pure: the shell
 * (shell/menu_kms.c, shell/menu_quad.c, shell/overlay_link.c) does every call into libdrm, EGL, GL
 * and the socket, and drains the events this queues into lines for overlay.sock.
 *
 * Release rule. A buffer goes back to Nano when the commit that replaced it on the plane has
 * completed. The kernel refuses a non-blocking commit on a CRTC whose previous commit has not
 * completed (EBUSY), so the next commit accepted on the CRTC, the game's or the hook's, proves the
 * previous one complete; the hook's own commits are blocking, so they complete when they return.
 * No drmHandleEvent interposer is needed, and 2A.2's list stays the whole list (CU-PLANE-MENU-3).
 *
 * The CPU Quick Menu (RESCUE, overlay.md 8.1; W40-D13b). thimsy-rescue's two buffers are two more
 * slots beside the overlay's six, and its frames go through the same plans and commits. While it
 * is shown it owns the menu: its frames replace the overlay's on every path but (c) (the GPU may be
 * wedged, and (c) draws with it; under the gate (c) is the last resort), the gate holds the game
 * (nano-144's CPU menu always suspends the app), and the overlay's watchdog sleeps, since a stuck
 * overlay is why it is up. The overlay's `show`, `hide` and `pause` meanwhile are kept and applied
 * at the rescue's `hide`; its frames are released at once.
 */
#ifndef THIMSY_PLANE_MENU_H
#define THIMSY_PLANE_MENU_H

#include <stddef.h>
#include <stdint.h>

#include "core/menu_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { TP_MP_NONE = 0, TP_MP_A, TP_MP_B, TP_MP_C, TP_MP_D } tp_menu_path;

/* "a", "b", "c", "d" or "none", as `path` lines and sys.thimsy.overlay.path spell them. */
const char* tp_menu_path_name(tp_menu_path p);

/* THIMSY_MENU_PATH's value as a forced path (a debug and device-check switch, Z2 and Z10), or
 * TP_MP_NONE when unset or not one of a, b, c, d. */
tp_menu_path tp_menu_forced_path(const char* env_value);

#define TP_MENU_REFUSALS_MAX 3                       /* menu plane refusals before the demotion */
#define TP_MENU_HEARTBEAT_NS (2LL * 1000 * 1000 * 1000) /* guard 2 */
#define TP_MENU_SILENT_PERIODS 2                     /* game periods before the hook commits alone */
#define TP_MENU_SOLO_TRIES 3                         /* a solo commit refused in a row: tp_menu_solo_failed */
#define TP_MENU_REASON_MAX 128

#define TP_MENU_RESCUE_FIRST TP_MENU_BUFS                 /* thimsy-rescue's buffers' first slot */
#define TP_MENU_SLOTS (TP_MENU_BUFS + TP_RESCUE_BUFS)     /* the overlay's six, then the rescue's two */

/* What the shell found. */
typedef struct {
    int menu_plane;    /* a plane above the game's on its CRTC: path (a) */
    int cursor_plane;  /* the CRTC's cursor plane on a fixed-order CRTC: path (b) */
    int atomic_ok;     /* DRM_CLIENT_CAP_ATOMIC accepted, or not tried yet and not known to fail */
    int universal_ok;  /* DRM_CLIENT_CAP_UNIVERSAL_PLANES likewise */
    int legacy_solo;   /* the game's own mode set is kept: path (d) by a repeated drmModeSetCrtc */
    int primary_ok;    /* the primary takes a linear XRGB8888 frame: path (d) */
    int have_display;  /* the game's EGLDisplay is known: path (c) */
    int set0_linear;   /* set 0 is the hook's linear dumb buffers (not Nano's AFBC ones) */
    int want_linear_set; /* the menu plane is the linear primary while set 0 is AFBC (Z5) */
    tp_menu_path forced;
    char plane_reason[96]; /* tp_plane_pick's reason */
} tp_menu_facts;

/* The path for these facts: (b) or (a) while not demoted; else, under a pause, (d), and without one
 * (c). A pause (d) cannot serve gets (c) too, and does not hold the game (tp_menu_gate). why gets
 * the reason for the `path` line. */
tp_menu_path tp_menu_pick_path(const tp_menu_facts* f, int gated, int demoted, char* why, size_t cap);

typedef enum {
    TP_BUF_ABSENT = 0,
    TP_BUF_FREE,  /* Nano may draw into it */
    TP_BUF_READY, /* a finished frame, not yet put out */
    TP_BUF_HELD   /* on the plane, in flight, or replaced by a commit not yet known complete */
} tp_buf_state;

typedef enum {
    TP_EV_RELEASE = 1, /* idx */
    TP_EV_SHOWN,
    TP_EV_HIDDEN,
    TP_EV_PATH,   /* the path or its reason changed */
    TP_EV_FROZEN, /* path (d) under the gate: send the paused game's frame */
    TP_EV_USE,    /* idx: the set Nano draws into now */
    TP_EV_GATE,   /* the gate opened or closed: the shell wakes or blocks the game */
    TP_EV_LINEAR,   /* path (d) or a menu on the primary needs VOP2's linear set made */
    TP_EV_PRESENTED /* idx: thimsy-rescue's buffer (0 or 1) is on screen (rescue.sock's `presented`) */
} tp_menu_ev_kind;

typedef struct {
    tp_menu_ev_kind kind;
    int idx;
} tp_menu_ev;

#define TP_MENU_EV_MAX 32

/* How a commit carries the menu. */
typedef enum {
    TP_MECH_PLANE = 0, /* (a): the menu plane's properties in an atomic commit */
    TP_MECH_CURSOR,    /* (b): drmModeSetPlane on the cursor plane, then one vblank */
    TP_MECH_PRIMARY,   /* (d): the primary's FB_ID (atomic, or the game's mode set repeated) */
    TP_MECH_QUAD       /* (c): drawn into the game's frame at its swap; nothing to commit */
} tp_menu_mech;

typedef struct {
    int touch;        /* the commit carries the menu at all; 0 is pure pass-through */
    tp_menu_mech mech;
    int idx;          /* the buffer to show, -1 to take the menu down */
    int put_back;     /* (d): the game's last frame goes back on the primary */
    int keep;         /* a disable around the game's mode set: the buffer stays Nano's frame */
    int test_first;   /* a new configuration: a TEST_ONLY commit first */
} tp_menu_plan;

typedef struct {
    tp_menu_path path;
    char reason[TP_MENU_REASON_MAX];
    tp_menu_path reported;
    char reported_reason[TP_MENU_REASON_MAX];
    tp_menu_facts facts;
    int refusals, demoted;

    tp_buf_state buf[TP_MENU_SLOTS];
    int active_first;  /* 0, or TP_MENU_LINEAR_SET */
    int ready;         /* the newest finished frame not yet put out; -1 */
    int plane;         /* the buffer the last accepted commit put on screen; -1: the menu is down */
    tp_menu_mech plane_mech; /* how it is there */
    int inflight;      /* a non-blocking commit was accepted and is not known complete */
    int inflight_old;  /* the buffer that commit replaced, released when it completes; -1 */
    int inflight_answer; /* TP_EV_SHOWN or TP_EV_HIDDEN to answer when it completes; 0 */
    int64_t inflight_ns;
    int config_gen, tested_gen;
    int linear_asked;  /* TP_EV_LINEAR queued; not again until the set is made */

    int want_shown;    /* between `show` and `hide` */
    int shown_sent;
    int hide_pending;  /* `hide` arrived, `hidden` not answered yet */
    int pause_on;      /* the gate holds */
    int lift_wanted;   /* a lift waits for (d)'s put-back */
    int solo_fails;    /* the hook's own commits refused in a row, all of the same kind: */
    int solo_fail_down;
    tp_menu_mech solo_fail_mech;
    int64_t solo_fail_since_ns; /* the first of them */
    int primary_refused; /* (d) could not show this raise's menu: not offered again before the next */
    int gate_last;     /* tp_menu_gate as last reported (TP_EV_GATE) */
    int display_gone;  /* torn down, and the game's next one not seen yet: nothing to hold it for */

    int connected;
    int64_t alive_ns;  /* the overlay's last line */

    /* The CPU Quick Menu (see the top). */
    int rescue_connected;
    int rescue;        /* between the rescue's `show` and `hide` */
    int rescue_ready;  /* the rescue's newest frame painted before its `show`; -1 */
    int ov_shown, ov_pause; /* the overlay's show and pause asked while the rescue is up */
    int64_t frame_period_ns;
    int64_t last_game_ns; /* the game's last flip or commit; 0: none yet */

    tp_menu_ev ev[TP_MENU_EV_MAX];
    int ev_count;
} tp_menu;

void tp_menu_init(tp_menu* m);

/* New facts (after a probe, a cap refused, the display learnt): re-picks the path. */
void tp_menu_set_facts(tp_menu* m, const tp_menu_facts* f);

/* The overlay connected (now) or went away. A loss takes the menu down: the gate lifts (after (d)'s
 * put-back), Nano's frames are forgotten, and the shell must disable the plane (tp_menu_plan_solo
 * asks for it). */
void tp_menu_connected(tp_menu* m, int64_t now);
void tp_menu_lost(tp_menu* m);

/* The messages from the overlay. Any of them counts as a heartbeat. */
void tp_menu_frame(tp_menu* m, int idx, int64_t now);
void tp_menu_show(tp_menu* m, int64_t now);
void tp_menu_hide(tp_menu* m, int64_t now);
void tp_menu_pause(tp_menu* m, int on, int64_t now);
void tp_menu_heartbeat(tp_menu* m, int64_t now);

/* A set of buffers was made (the hook's, or Nano's answer to `alloc`) or dropped. Replace a set
 * only while none of its buffers is on screen; if one is all the same, its plane went off with it,
 * and a `hide` or a lift that waited for that is answered. */
void tp_menu_set_made(tp_menu* m, int first, int n);
void tp_menu_set_dropped(tp_menu* m, int first);
/* Nano draws into the set that starts at first from now on (queues a `use`). */
void tp_menu_use(tp_menu* m, int first);

/* The game tore its display down (gbm_device_destroy or eglTerminate, its video reinit): the shell
 * freed every buffer and framebuffer of the menu, so nothing is on screen and no set exists. `show`
 * and the pause stay as the overlay asked, but the gate opens: the game has to run up to its first
 * flip on the new display before the menu can come back over it. */
void tp_menu_display_gone(tp_menu* m);
/* That flip came: the gate holds again if the pause still stands, and (d) wants the frozen frame
 * again. The shell sends the buffers again. Nothing when no display went. */
void tp_menu_display_back(tp_menu* m);

/* The game's mode set changed the picture's size or mode: a new configuration (TEST_ONLY again). */
void tp_menu_new_config(tp_menu* m);

/* 1 while the gate holds the game. Never on (c), which draws at the game's own swap. */
int tp_menu_gate(const tp_menu* m);

/* 1 while the menu needs the flips looked at: shown, on screen, being taken down, or gated. While
 * 0 every interposer is pure pass-through (2A.2). */
int tp_menu_busy(const tp_menu* m);

/* 1 while Black Frame Insertion must stop for the menu: the game is paused under it, it is the CPU
 * Quick Menu, or it is not on a plane of its own (paths (b) to (d)). A banner, the volume bar or Show
 * Touches over the running game on path (a) is a plane the frames BFI shows carry, so it goes on. */
int tp_menu_stops_bfi(const tp_menu* m);

/* At a game flip or commit (path (a) only touches it), and at a frame BFI shows again: what to add. */
void tp_menu_plan_game(tp_menu* m, tp_menu_plan* p);

/* On the hook's thread: a commit of its own that is due now, or p->touch 0. Path (b) applies each
 * change at once; (a) and (d) once the game has been silent for 2 frame periods or is gated. */
void tp_menu_plan_solo(tp_menu* m, int64_t now, tp_menu_plan* p);

/* Before the game's mode set while the menu is on screen: take it down, and keep its frame for after
 * it unless the menu was going away already. */
void tp_menu_plan_modeset(tp_menu* m, tp_menu_plan* p);

/* A commit was accepted (ok 1) or refused. blocking: the hook's own commit, complete on return.
 * game: it was the game's flip or commit (its time stamps the solo timer). Every accepted commit
 * on the CRTC, touching the menu or not, must be reported: it completes the previous one. */
void tp_menu_committed(tp_menu* m, const tp_menu_plan* p, int ok, int blocking, int game, int64_t now);

/* The menu plane was refused: a TEST_ONLY of a new configuration, or a real commit putting the menu
 * up refused for a reason other than EBUSY or EINTR (never a take-down). After TP_MENU_REFUSALS_MAX
 * with the menu never up in between, the launch is demoted to (c) or (d), until the game makes its
 * display again. */
void tp_menu_refused(tp_menu* m);

/* A solo commit of plan p was refused (the shell retries it a little later). None is retried for
 * ever, since the game may be held meanwhile (section 8 guard 2). Refused TP_MENU_SOLO_TRIES times in
 * a row, or for TP_MENU_HEARTBEAT_NS:
 *   (d)'s put-back, or a take-down, counts as done (as tp_menu_committed reports it), and this
 *   returns 1: after a put-back the game's next flip replaces Nano's frame on the primary; after a
 *   take-down the shell has to remove the buffer that was on screen, which turns its plane off;
 *   (d) putting the menu up is not offered again for this raise.
 * The menu plane is given up after TP_MENU_HEARTBEAT_NS alone: the refusals that are its own
 * tp_menu_refused counts. Returns 0 in every other case. */
int tp_menu_solo_failed(tp_menu* m, const tp_menu_plan* p, int64_t now);

/* Path (c), at the game's swap: the buffer to draw (-1 for none, and while a plane still shows the
 * menu from before the path became (c)), then what was drawn. */
int tp_menu_quad_idx(const tp_menu* m);
void tp_menu_quad_drawn(tp_menu* m, int idx);

/* A re-shade under the gate changed the frame on the primary: (d) sends it as the frozen frame. */
void tp_menu_frozen_changed(tp_menu* m);

/* On the hook's thread: runs the watchdog, and settles a non-blocking commit the game never followed
 * with another (4 frame periods later it has completed; path (c)'s hide likewise after 2). Returns
 * 1 when the watchdog fired (the menu then goes down as at a loss, but the connection stays).
 * *next_ns gets the next time anything here is due, or 0. */
int tp_menu_tick(tp_menu* m, int64_t now, int64_t* next_ns);

/* The CPU Quick Menu's link (rescue.sock). made and dropped are its two buffers (slots
 * TP_MENU_RESCUE_FIRST and the next); drop them only while neither is on screen. frame is the
 * rescue's index, 0 or 1. show raises the CPU menu over the overlay's (the gate holds the game);
 * hide, and a lost link, take it down and give the screen and the gate back to what the overlay
 * asked meanwhile. */
void tp_menu_rescue_connected(tp_menu* m);
void tp_menu_rescue_lost(tp_menu* m, int64_t now);
void tp_menu_rescue_made(tp_menu* m);
void tp_menu_rescue_dropped(tp_menu* m);
void tp_menu_rescue_frame(tp_menu* m, int idx);
void tp_menu_rescue_show(tp_menu* m, int64_t now);
void tp_menu_rescue_hide(tp_menu* m, int64_t now);
/* 1 while a rescue buffer is on screen or in a commit not yet known complete. */
int tp_menu_rescue_on_screen(const tp_menu* m);

/* Takes the queued events, oldest first; returns how many were copied (at most cap). */
int tp_menu_take_events(tp_menu* m, tp_menu_ev* out, int cap);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_MENU_H */
