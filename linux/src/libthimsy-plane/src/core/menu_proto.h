/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * overlay.sock's lines (docs/linux/overlay.md 2A.3), the one definition both ends follow: the hook
 * here, `nano --overlay` (OVERLAY-NANO's DisplayOverlayPlane.cpp) on the other side. Pure: no
 * sockets, no libdrm.
 *
 * The socket is SOCK_SEQPACKET: one message is one line, ASCII, at most TP_PROTO_LINE_MAX bytes,
 * words separated by one space, an optional trailing newline. A message that carries buffers
 * carries their dma-buf fds as SCM_RIGHTS, in index order. Numbers are decimal, except a DRM
 * fourcc and a format modifier, which are hexadecimal with 0x (any base strtoull reads is
 * accepted). Unknown verbs are ignored by both ends, so either side can grow.
 *
 * Buffer indices. The menu has up to two sets of three buffers: set 0 (indices 0 to 2) is the
 * menu plane's own set, the hook's dumb buffers or, on VOP2's Cluster0, Nano's AFBC buffers;
 * set 1 (indices 3 to 5) is VOP2's linear set (2A.3), made only when path (d) or a game on
 * Cluster0 first needs it. `use` names the set Nano draws into; set 0 until told otherwise.
 *
 * overlay -> hook
 *   buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>  + n fds   Nano's buffers,
 *                        the answer to `alloc` (Cluster0's AFBC); every buffer of a set has the same
 *                        layout, at offset 0
 *   frame <idx>          buffer idx holds a finished frame; sent only after Nano's GPU fence for it
 *                        has signalled
 *   show | hide          enable or disable the menu
 *   pause on | pause off the pause gate (2A.5)
 *   heartbeat            every 500 ms while the menu is shown or `pause on` holds (section 8,
 *                        guard 2); any other line counts as one too
 *
 * hook -> overlay
 *   hello <version> <pid>                          at connect; TP_PROTO_VERSION
 *   buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>  + n fds   the hook's dumb
 *                                                  buffers (linear, offset 0)
 *   alloc <first> <n> <format> <w> <h> <alpha> <mod>[,<mod>...]   please allocate set <first>
 *                                                  yourself with one of these modifiers (Cluster0)
 *   use <first>                                    draw into the set that starts at <first>
 *   release <idx>                                  the commit that replaced idx has completed
 *   shown | hidden                                 the commit that enabled or disabled the menu
 *                                                  has completed
 *   path <a|b|c|d|none> <reason...>                how the menu reaches the screen (2A.4); the
 *                                                  overlay mirrors it in sys.thimsy.overlay.path.
 *                                                  The form Nano renders in follows it: (a) and
 *                                                  (b) the buffers' <alpha>; (c) premultiplied
 *                                                  (the quad blends ONE, ONE_MINUS_SRC_ALPHA);
 *                                                  (d) opaque, over the frozen frame
 *   frozen <format> <modifier> <w> <h> <pitch> <offset>  + 1 fd   path (d)'s picture of the paused
 *                                                  game: the last frame on the primary, shaded
 *                                                  when a global shader is on (2A.7); sent at the
 *                                                  pause and again when a re-shade changes it
 *   shader <status> <reason...>                    the global shader's state (2A.7); mirrored in
 *                                                  sys.gammaos.shader.status and
 *                                                  sys.thimsy.shader.reason
 *   grid <state...>                                the pixel grid's locks, pg_format_state's text,
 *                                                  e.g. "grid x=320/2.250/bilinear y=unlocked(bob)";
 *                                                  sent on each lock change while
 *                                                  persist.gammaos.shader.crop.debug is on;
 *                                                  mirrored in sys.gammaos.shader.crop.state
 *   target <surface|composition>                   a custom preset's resolved target; mirrored in
 *                                                  sys.gammaos.shader.custom.target_now
 *
 * The hook re-sends its last `shader`, `grid`, `target` and `path` lines after every connect, so a
 * respawned overlay learns them.
 *
 * rescue.sock (the CPU Quick Menu, overlay.md 8.1; W40-D13): the same rules (SOCK_SEQPACKET, one
 * ASCII line per message, fds as SCM_RIGHTS), with thimsy-rescue as the server. Its other end is
 * nano/platform/linux/rescue/RescueSocket.h.
 *
 * hook -> rescue
 *   hello <w> <h> <rot>        at connect: the menu buffer's size in panel pixels (the game's mode)
 *                              and the clockwise turn from the menu's picture to the panel
 *   buffers <w> <h> <stride>   + 2 fds   the answer to `alloc`: two linear dumb buffers in
 *                              XBGR8888 (NanoCpuRaster's RGBX bytes), stride in bytes
 *   presented <idx>            the commit that put buffer idx on screen returned
 *
 * rescue -> hook
 *   alloc                      make the two buffers (once per connection)
 *   frame <idx>                buffer idx (0 or 1) is painted
 *   show | hide                the CPU menu over the game, the game held by the gate (2A.5), or the
 *                              game again
 *
 * A new connection is a display change for thimsy-rescue, so the hook reconnects when the game's
 * mode changes or its display is torn down.
 */
#ifndef THIMSY_PLANE_MENU_PROTO_H
#define THIMSY_PLANE_MENU_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TP_PROTO_VERSION 1
#define TP_PROTO_LINE_MAX 256
#define TP_PROTO_MAX_FDS 3 /* one set */
#define TP_PROTO_MODS_MAX 8

#define TP_MENU_SET_SIZE 3
#define TP_MENU_SETS 2
#define TP_MENU_BUFS (TP_MENU_SET_SIZE * TP_MENU_SETS)
#define TP_MENU_LINEAR_SET TP_MENU_SET_SIZE /* the first index of VOP2's linear set */

typedef enum { TP_ALPHA_PREMULT = 0, TP_ALPHA_STRAIGHT, TP_ALPHA_OPAQUE } tp_alpha_form;

typedef enum {
    TP_MSG_UNKNOWN = 0,
    /* overlay -> hook */
    TP_MSG_BUFFERS,
    TP_MSG_FRAME,
    TP_MSG_SHOW,
    TP_MSG_HIDE,
    TP_MSG_PAUSE_ON,
    TP_MSG_PAUSE_OFF,
    TP_MSG_HEARTBEAT,
    /* hook -> overlay (parsed too, for the tests and for the overlay's own copy of the rules) */
    TP_MSG_HELLO,
    TP_MSG_ALLOC,
    TP_MSG_USE,
    TP_MSG_RELEASE,
    TP_MSG_SHOWN,
    TP_MSG_HIDDEN,
    TP_MSG_PATH,
    TP_MSG_FROZEN,
    TP_MSG_SHADER,
    TP_MSG_GRID,
    TP_MSG_TARGET
} tp_msg_kind;

typedef struct {
    tp_msg_kind kind;
    int first, n;             /* buffers, alloc, use (first) */
    int idx;                  /* frame, release */
    uint32_t format;          /* buffers, alloc, frozen */
    uint64_t modifier;        /* buffers, frozen */
    uint32_t w, h;            /* buffers, alloc, frozen */
    uint32_t pitch, offset;   /* buffers (pitch), frozen */
    tp_alpha_form alpha;      /* buffers, alloc */
    uint64_t mods[TP_PROTO_MODS_MAX]; /* alloc */
    int mod_count;
    int version, pid;         /* hello */
    char text[TP_PROTO_LINE_MAX]; /* path's name and reason, shader's, grid's and target's words */
} tp_msg;

/* Parses one message (len bytes, not NUL-terminated; a trailing newline is dropped). Returns 1 and
 * fills *m for a well-formed line, 0 for a malformed one (m->kind is then TP_MSG_UNKNOWN) or an
 * unknown verb. Indices are checked against TP_MENU_BUFS and counts against TP_MENU_SET_SIZE. */
int tp_proto_parse(const char* line, size_t len, tp_msg* m);

/* The writers. Each returns the length written (snprintf's), with a trailing newline. */
int tp_proto_hello(char* out, size_t cap, int pid);
int tp_proto_buffers(char* out, size_t cap, int first, int n, uint32_t format, uint64_t modifier, uint32_t w,
                     uint32_t h, uint32_t pitch, tp_alpha_form alpha);
int tp_proto_alloc(char* out, size_t cap, int first, int n, uint32_t format, uint32_t w, uint32_t h,
                   tp_alpha_form alpha, const uint64_t* mods, int mod_count);
int tp_proto_use(char* out, size_t cap, int first);
int tp_proto_release(char* out, size_t cap, int idx);
int tp_proto_path(char* out, size_t cap, const char* path_name, const char* reason);
int tp_proto_frozen(char* out, size_t cap, uint32_t format, uint64_t modifier, uint32_t w, uint32_t h,
                    uint32_t pitch, uint32_t offset);
/* `grid <state>`: state is pg_format_state's text; newlines become spaces. For PLANE-DISPLAY. */
int tp_proto_grid(char* out, size_t cap, const char* state);
/* `target <surface|composition>`; any other value is written as `surface`. For PLANE-DISPLAY. */
int tp_proto_target(char* out, size_t cap, const char* target);

const char* tp_alpha_name(tp_alpha_form a);

/* ---- rescue.sock -------------------------------------------------------------------------------- */

#define TP_RESCUE_BUFS 2
#define TP_RESCUE_FORMAT 0x34324258u /* DRM_FORMAT_XBGR8888 ('XB24'): R, G, B, X in memory */

typedef enum { TP_RMSG_UNKNOWN = 0, TP_RMSG_ALLOC, TP_RMSG_FRAME, TP_RMSG_SHOW, TP_RMSG_HIDE } tp_rmsg_kind;

typedef struct {
    tp_rmsg_kind kind;
    int idx; /* frame: 0 or 1 */
} tp_rmsg;

/* One message from thimsy-rescue, as tp_proto_parse reads overlay.sock's: 1 for a well-formed line,
 * 0 for anything else (m->kind TP_RMSG_UNKNOWN). */
int tp_rescue_parse(const char* line, size_t len, tp_rmsg* m);

/* The hook's lines to thimsy-rescue, with a trailing newline. rot is 0, 90, 180 or 270 (any other
 * value is written as 0). */
int tp_rescue_hello(char* out, size_t cap, uint32_t w, uint32_t h, int rot);
int tp_rescue_buffers(char* out, size_t cap, uint32_t w, uint32_t h, uint32_t stride);
int tp_rescue_presented(char* out, size_t cap, int idx);

/* The first word of a line ("shader", "path", ...), for the sticky lines kept across reconnects:
 * copies at most cap - 1 bytes into out. */
void tp_proto_verb(const char* line, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_MENU_PROTO_H */
