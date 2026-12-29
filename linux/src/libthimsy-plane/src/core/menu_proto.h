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
 *   keep on | keep off   on: what the menu shows from here on stays on its plane when the game ends,
 *                        until another program puts its own there (CU-ARCD-19). Sent while the overlay
 *                        is the launcher over a game that is being closed; off again at connect and
 *                        with `hide`
 *   heartbeat            every 500 ms while the menu is shown or `pause on` holds (section 8,
 *                        guard 2); any other line counts as one too
 *   shot <n>             the Control Center's Screenshot tile (parity-09): one picture of what the
 *                        game's panel shows, upright, answered below; n is the overlay's counter
 *   turn <delta>         per-app Screen Orientation's live turn (parity item 20): the hook's copy
 *                        turns the game's frames by delta (0, 90, 180, 270, in the session's
 *                        counter-clockwise convention, as THIMSY_PANEL_ROTATION) beyond its launch
 *                        turn, fitted into the panel with black bars; 0 turns the copy off again.
 *                        For programs that only take their turn at launch (config, hook, Cog)
 *   rotation <deg>       the same change for programs that turn themselves: the new launch
 *                        rotation (0, 90, 180, 270, the session's convention). Thimsy's SDL reads
 *                        it at its next swap through thimsy_plane_rotation; RetroArch, turned by
 *                        the stage's THIMSY_ROTATION, gets it too, so the shader follows the new
 *                        turn. The hook makes no copy for it
 *   sample <n> <fps> <prefx> | sample off   Follow Screen over the game (W40-D12b; DECISIONS.md
 *                        CU-W40-D12b-1): sample the game's frame fps times a second (1 to 60) as an
 *                        n x n picture (8 to 256), before the global shader (prefx 1) or as shown
 *                        (0), into the shared samples below; or stop. Sent at connect while Follow
 *                        Screen is on, and again whenever it changes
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
 *                                                  e.g. "grid x=320/2.250/bilinear y=unlocked(bob)",
 *                                                  with " border=held", "detail" or "same-size"
 *                                                  after it while an emulator's ring is known;
 *                                                  sent on each lock change while
 *                                                  persist.gammaos.shader.crop.debug is on;
 *                                                  mirrored in sys.gammaos.shader.crop.state
 *   target <surface|composition>                   a custom preset's resolved target; mirrored in
 *                                                  sys.gammaos.shader.custom.target_now
 *   shot <n> <w> <h> <stride>  + 1 fd              the answer to `shot`: a sealed memfd of RGBA8888
 *                                                  rows (R,G,B,A in memory), stride bytes a row, the
 *                                                  picture upright; or `shot <n> fail <why>` with why
 *                                                  no-frame, no-context or memfd and no fd
 *   samples <n>  + 1 fd                            the answer to `sample`: a sealed memfd of
 *                                                  tp_sample_bytes(n), the hook's to write, the
 *                                                  overlay's to read (tp_sample_read); sent again
 *                                                  when n changes and after every connect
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
#include <sys/types.h>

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
    TP_MSG_KEEP_ON,
    TP_MSG_KEEP_OFF,
    TP_MSG_HEARTBEAT,
    TP_MSG_SAMPLE,
    TP_MSG_SHOT, /* overlay -> hook: `shot <n>` */
    TP_MSG_TURN,
    TP_MSG_ROTATION,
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
    TP_MSG_TARGET,
    TP_MSG_SAMPLES,
    TP_MSG_SHOT_ANSWER /* hook -> overlay: `shot <n> <w> <h> <stride>` + fd, or `shot <n> fail <why>` */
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
    int sample_n;             /* sample (0: `sample off`), samples */
    int sample_fps;           /* sample */
    int sample_prefx;         /* sample: 1 before the global shader, 0 as shown */
    int shot_id;              /* shot, shot answer: the overlay's counter */
    uint32_t shot_stride;     /* shot answer: bytes a row (pitch holds it too) */
    int degrees;              /* turn, rotation: 0, 90, 180 or 270 */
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

/* `sample <n> <fps> <prefx>`, or `sample off` for n 0 (the overlay's line; written here for the tests),
 * and the hook's answer `samples <n>`. */
int tp_proto_sample(char* out, size_t cap, int n, int fps, int prefx);
/* `turn <delta>` / `rotation <deg>` (parity item 20); a value that is no quarter turn writes 0. */
int tp_proto_turn(char* out, size_t cap, int delta);
int tp_proto_rotation(char* out, size_t cap, int deg);
int tp_proto_samples(char* out, size_t cap, int n);

/* `shot <n>` (the overlay's line), its answer `shot <n> <w> <h> <stride>` (+ 1 fd) and the
 * failure `shot <n> fail <why>` (why: no-frame, no-context, memfd; anything else is memfd). */
int tp_proto_shot(char* out, size_t cap, int id);
int tp_proto_shot_answer(char* out, size_t cap, int id, uint32_t w, uint32_t h, uint32_t stride);
int tp_proto_shot_fail(char* out, size_t cap, int id, const char* why);

const char* tp_alpha_name(tp_alpha_form a);

/* ---- The shared samples (Follow Screen over the game, W40-D12b) ------------------------------------
 *
 * One memfd the hook makes and writes and the overlay maps read-only: a header of TP_SAMPLE_HEADER
 * bytes (u32 magic TP_SAMPLE_MAGIC, u32 n, u32 seq, the rest zero), then two slots of n x n pixels,
 * 4 bytes each, R, G, B, A in memory (GL_RGBA, GL_UNSIGNED_BYTE: the byte order Nano's sampler
 * reads), rows packed. seq counts the samples written; sample seq is in slot seq & 1. The writer
 * fills slot (seq + 1) & 1 and then stores seq + 1 (release), so a reader that loads seq (acquire),
 * copies its slot and finds seq unchanged has a whole sample: the writer was at most on the other
 * slot. A seq one higher does not show that: the writer may by then be filling the copied slot with
 * seq + 2. seq 0: nothing written yet. */
#define TP_SAMPLE_MAGIC 0x504d5354u /* 'TSMP' */
#define TP_SAMPLE_HEADER 64u
#define TP_SAMPLE_N_MIN 8
#define TP_SAMPLE_N_MAX 256
#define TP_SAMPLE_FPS_MAX 60
#define TP_SAMPLE_READ_TRIES 3 /* copies one read makes when the writer overtakes it */

/* The memfd's size for n, 0 for an n out of range. */
size_t tp_sample_bytes(int n);
/* The writer: init once on a zeroed map of tp_sample_bytes(n); next_slot is where the next sample
 * goes; commit publishes it. */
void tp_sample_init(void* map, int n);
uint8_t* tp_sample_next_slot(void* map);
void tp_sample_commit(void* map);
/* The reader: copies the newest whole sample (n * n * 4 bytes) into out. Returns its seq, or 0 when
 * there is none yet, the map is not a samples map of size bytes, out is too small, or the writer
 * overtook each of TP_SAMPLE_READ_TRIES copies (try again at the next tick). *n is the map's n. */
uint32_t tp_sample_read(const void* map, size_t size, uint8_t* out, size_t cap, int* n);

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

/* The user the overlay, the rescue screen and the stage run as: libthimsy's thimsy/users.h
 * THIMSY_UID_NANO, repeated here because this library is built without libthimsy (linux/tests/
 * test_users_table.py holds the two together). */
#define TP_NANO_UID 1000
/* Whether a server of this user may be behind overlay.sock, rescue.sock or stage.sock: Nano's, this
 * process's own, or root. Another game or app is neither (ROOT-ORDERS-1). */
static inline int tp_server_ok(uid_t server, uid_t self) {
    return server == TP_NANO_UID || server == self || server == 0;
}

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_MENU_PROTO_H */
