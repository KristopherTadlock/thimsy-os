/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's shell tests (make check-shell; docs/linux/overlay.md 11, phase O2's host unit
 * tests, and global-shaders.md 18's open video-reinit test). The real hook, built as a shared
 * library, runs against the fake libdrm, GBM, EGL and GLES of tests/fake/ (loaded after it, so its
 * RTLD_NEXT lookups find them), with this program as the game and as `nano --overlay` on a real
 * overlay.sock. Each scenario runs in its own process: the hook's state is per process, and the
 * parent never calls into it, so no fork handler is armed.
 *
 *   hidden          a hidden menu leaves the game's flip byte-identical (the fake's log)
 *   path_a          shown, a legacy flip becomes one atomic commit: TEST_ONLY first, the same
 *                   user_data, NONBLOCK with the event, no ASYNC; `shown` after the next commit;
 *                   `release` only after the replacing commit completed; `hidden`; pass-through again
 *   gate_solo       `pause on` stops the game's render thread; the hook commits alone, blocking and
 *                   with no event; `pause off` lets the game go; the heartbeat watchdog lifts the
 *                   gate and takes the plane down 2 s after the last line
 *   demotion        three TEST_ONLY refusals demote to (c), whose quad is drawn at the swap
 *   demotion_b      RK3326's cursor plane refused: (d) by the atomic cap set only then, not by mode sets
 *   game_refused    an atomic game's own bad commits while a banner is up are not the menu plane's fault
 *   primary_refused the primary will not take Nano's frame: the game goes on and the menu is drawn into
 *                   its frame
 *   down_refused    the menu's plane will not go off: its buffers are removed, `hidden` is answered, and
 *                   the overlay gets new ones
 *   two_screens, two_screens_atomic
 *                   a game that flips on a second CRTC too: the menu stays on its own, in none of the
 *                   other's commits
 *   modeset_vblank  a mode set while path (b) waits for its vblank: the plane is down before it, and the
 *                   menu comes back after it
 *   flood           an overlay that never stops sending: the menu comes up all the same
 *   x_name          a process name starting with X: the atomic cap is refused, path (c)
 *   path_b          RK3326: the universal-planes cap and not the atomic cap; drmModeSetPlane on the
 *                   cursor plane; a vblank before `shown`
 *   path_d          S922X: `frozen` with the paused frame; Nano's frame on the primary; at hide the
 *                   game's frame is put back before `hidden` and before the game moves again
 *   modeset         a mode set while shown takes the plane down before the game's SetCrtc and sends
 *                   new buffers at the new size
 *   afbc            VOP2's Cluster0: `alloc`, Nano's AFBC buffers imported, the menu on Cluster0
 *                   above the primary with explicit zpos and the premultiplied blend
 *   sets_again      no memory for the menu's buffers when the overlay connects, nor at the summon: they
 *                   are made a second later, and the menu comes up
 *   afbc_refused, afbc_silent
 *                   Cluster0 with buffers of Nano's that cannot be added, or that never come: the
 *                   hook's own linear buffers, and the menu over the paused game on the primary
 *   rescue_no_memory  no memory for the CPU menu's buffers: its link starts again, and it gets them
 *   reinit          a global shader on, the game destroys its GBM device and terminates its EGL
 *                   display and starts again: nothing of the old device is used, and the new one is
 *                   shaded
 *   reinit_paused   the same with the menu up and the gate closed: the game reaches its first flip on
 *                   the new device, the overlay gets new buffers, the menu comes up and the gate holds
 *                   again; and with an overlay that has gone silent, the game is let go for good
 *   fork            the game forks under the closed gate with the menu up: the child's swap and flip go
 *                   straight through, and the parent's menu and gate are as they were
 *   loader          a library opened with dlopen gets the hook's functions from dlsym, for the names it
 *                   really has; thimsy_plane_ready, and THIMSY_HOOK=none
 *   junk            lines the hook cannot read, or with fds it did not ask for: every fd is closed, and
 *                   the link goes on
 *   reconnect       the overlay comes back: a hello, the kept lines, new buffers, the old ones freed
 *   gate_listener   Thimsy's SDL's gate listener (thimsy_plane_gate_listener, SDL-PATCH): told 1 at
 *                   `pause on`, nothing at a second one, 0 at `pause off`, on the hook's thread with
 *                   the hook's lock free; nothing once removed
 *   plane_rect      SHADE-CHAIN (slang-global-shaders.md 7.2): an atomic game whose plane scales
 *                   SRC (0,0,320,240) to CRTC (80,0,480,360), under a custom preset on Just Games:
 *                   the commit carries a 480x360 scanout buffer with SRC (0,0,480,360) and the
 *                   game's CRTC; with the shader off the first unshaded frame puts the game's SRC
 *                   back; after another rewrite, a built-in type while the game sends only FB_ID
 *                   puts it back with the first frame drawn at the game's size
 *   no_float        a custom preset on Just Games on a GPU without float colour buffers (the fake
 *                   GL has no extensions): the shader line says no_float_buffers (GRID-FLOATNOTE)
 *
 * PLANE-DISPLAY's display extras (DECISIONS.md CU-PLANE-DISPLAY):
 *   output_filter   THIMSY_OUTPUT=HDMI-A-1: the game's resources list only the TV's connector, the
 *                   panel's reads disconnected, the CRTCs are as they were, and the filter itself
 *                   never probes
 *   output_gone     THIMSY_OUTPUT names a connector that is unplugged: every connector shows
 *   output_none     nothing is named: every connector shows, untouched and not even read
 *   stack           THIMSY_OUTPUT_BELOW (Dual-Stack Display, CU-DUAL-PANEL-9): the top panel's
 *                   connector lists one 640x960 mode; its mode set lights both CRTCs, the lower at
 *                   y=480; each flip goes to both, the lower with no event; the atomic cap is refused
 *   stack_mismatch  panels of two widths: the top panel's own mode, and the atomic cap passes
 *   stack_mismatch_caps  the same for a game that asks for the atomic cap before it reads the device
 *   stack_caps_first  two panels that stack, the cap asked for first: refused, then the stacked mode
 *   stack_busy      a lower-panel flip refused as busy: sent again by the hook's thread once the game
 *                   has stopped flipping; not when the game flips on, or removes the framebuffer
 *   stack_turned    the turned copy at 180 degrees: not stacked, the top panel's own mode
 *   stack_colour    a stacked game's colour file goes on both CRTCs, and again on both when it changes
 *   colour          the colour file as DISPLAY-2 writes it (matrix, gains, dim): with a CTM and a
 *                   GAMMA_LUT, CTM = matrix and the gains as a ramp of GAMMA_LUT_SIZE, on the CRTC
 *                   after the game's first SetCrtc, once; a change during the game applied again;
 *                   the identity cleared; a file for another output, or without the header, left
 *                   alone; the hook's blobs given back
 *   colour_dim      a CRTC with a CTM alone: CTM = diag(gains * dim) x matrix
 *   colour_atomic   an atomic game's first modeset commit carries the colour and Refresh Rate
 *                   Lock's MODE_ID; a later commit, or a TEST_ONLY one, repeating the game's
 *                   MODE_ID gets the locked one; a refused one keeps the swap and its own error
 *   colour_docked   a file for the TV, with negative entries, on a game docked to it; one for the
 *                   panel is then left alone
 *   refresh_lock    Refresh Rate Lock on at 50 Hz: the game's 60 Hz SetCrtc becomes the
 *                   connector's 50 Hz mode
 *   refresh_missing the locked rate is not offered: the game's mode stays
 *   refresh_off     the lock is off: the game's mode stays, and no connector is read
 *   refresh_refused, refresh_refused_atomic
 *                   the kernel refuses the locked mode: the game's own mode set goes through instead
 *   docked          the docked ARC: the game on VP0 (HDMI), the panel's VP1 off: the menu on
 *                   Cluster0 for VP0 at the TV's size, Nano allocating the AFBC set
 *   docked_busy     Cluster0 still shown by the other CRTC: never taken, path (c)
 *   target          a custom preset: `target composition`, and `target surface` after Apply To
 *                   changes, on overlay.sock
 *   follow          Follow Screen over the game: `sample` answered with sealed shared samples, taken at
 *                   the rate asked for, stopped, started again, and made again at another size
 *   shot, shot_scaled, shot_turned
 *                   the Screenshot tile: one sealed picture at the panel's size, nothing put on screen;
 *                   of a scaled plane; of a turned game
 *   turn, turn_shaded, turn_landscape
 *                   the turned copy (ORIENT D4c): alone, with a shader, and the landscape view of a
 *                   portrait panel
 *   rescue_a, rescue_d
 *                   the CPU Quick Menu (rescue.sock) over an overlay that hangs and dies, on paths (a)
 *                   and (d)
 *   rescue_modeset, rescue_overlay_modeset, rescue_overlay_modeset_hidden
 *                   a new mode with the CPU menu connected: alone, with the overlay's menu up, and with
 *                   it hidden
 *   lease_open      the game's open of the card is a copy of its display lease, by every open there is
 *
 * Keep Running in Background (parity item 19, DECISIONS.md KEEPRUN-3):
 *   retarget        a kept game on its display lease (THIMSY_DRM_LEASE_FD, THIMSY_STAGE_SOCK): the
 *                   lease revoked while it was parked, its first flip after the resume fails; the hook
 *                   asks stage.sock for `lease`, puts the new lease at the game's descriptor, imports
 *                   its framebuffers there, lights the screen once with its last mode and frame, and
 *                   the flip is made again on the new ids; the next flip needs nothing more; kept
 *                   running a second time, the game's old ids still name its framebuffers
 *   retarget_moved  the new lease is of a TV: the game's CRTC, connector and mode become that screen's,
 *                   its frames go out as copies of the TV's size, and the stage hears `lease shown`; then
 *                   a lease of its own screen again: its own frames, and nothing of the copy left
 *   retarget_moved_panel
 *                   from a TV to a turned panel (`lease 90`): copies at the panel's size, turned
 *   retarget_moved_atomic
 *                   an atomic game: its frame shown by a flip, its test commits answered, its out-fence
 *                   written, a blocking commit a mode set
 *   retarget_moved_refused, retarget_moved_no_copy
 *                   the TV refuses its mode, or the hook cannot copy (no EGL display, as with Vulkan): the
 *                   stage hears `lease refused`
 *   retarget_other_tv
 *                   another TV on the same connector, which does not list the game's mode
 *   retarget_bfi    the same with Black Frame Insertion: the first flip after BFI starts again goes to
 *                   the kernel, so the lost lease is found, and BFI runs on the new one
 *   retarget_atomic the same from an atomic commit, twice: the game's atomic cap is set on each new
 *                   lease, and its request names the framebuffer's copy there; a stage that answers
 *                   without a lease leaves the game its own error
 *
 * Per-app Screen Orientation's live turn (parity item 20):
 *   turn_live       a program launched unturned: `turn 270` starts the hook's fitted copy, `turn 0`
 *                   stops it; `rotation <deg>` is thimsy_plane_rotation's answer; Thimsy's SDL's
 *                   thimsy_plane_turn_copy starts and stops the same copy
 *   turn_live_port  a hook port whose live delta cancels its launch turn keeps the fitted copy
 *   turn_live_geometry, turn_live_scaled
 *                   an atomic game whose plane scales its frame, with a custom shader and without: the
 *                   turned copy is the mode's size with its own rectangle, also when the hook shows it
 *                   again with the game paused, and `turn 0` puts the game's rectangle back
 *
 * Nano's keyboard (DECISIONS.md CU-KEYBOARD; the bridge itself is tests/osk_test.c's):
 *   osk_overlay_gone  the overlay goes away (overlay.sock closes) with its keyboard up for the game:
 *                   the next poll answers cancel, and the game can ask again
 *
 * Black Frame Insertion (parity item 15, shell/bfi_kms.c), on the fake's vblank clock with commits
 * refused while the last one has not landed (fk_strict_flips):
 *   bfi_off         bfi.enable false: the game's flips alone, no vblank wait, no buffer, no commit
 *   bfi_legacy      59.96 Hz, a legacy game, Mode layer, Black Floor 0.2: content and black
 *                   alternate, every other frame dropped, the game keeps its rate with one event per
 *                   flip, the black buffer filled with the floor's grey
 *   bfi_atomic_120  120 Hz, an atomic game at 60 fps: content and black alternate, no frame dropped
 *   bfi_ctm         Mode ctm: the black CTM alone, the colour file's CTM back with each frame, and on
 *                   the CRTC once BFI is turned off
 *   bfi_bypass      a game that never calls drmHandleEvent: its frames keep their own events, it is
 *                   never left waiting and runs at the shown rate
 *   bfi_toggle      bfi.enable written during the game: BFI starts and stops without a relaunch, the
 *                   game goes on
 *   bfi_stops_legacy, bfi_stops_atomic
 *                   bfi.enable off and on eight times under a running game (layer, ctm): neither the
 *                   hook's thread nor the game commits behind the other's pending commit
 *   bfi_menu        the Quick Menu over a game with BFI on: no black refresh while it is up, BFI again
 *                   once it is down
 *   bfi_rescue_link a connected rescue link with no menu shown leaves BFI running
 *   bfi_banner      a banner on its own plane over the running game leaves BFI running, its frames
 *                   carried by BFI's commits, a stalled game's repeats too; the pause gate stops BFI
 *   bfi_ctm_stalled, bfi_gamma_stalled
 *                   Modes ctm and gamma, the Black Floor 0.25 on the CRTC: a stalled game's frame comes
 *                   back between the black, and the colour is back once BFI is turned off
 *   bfi_ctm_modeset, bfi_ctm_legacy, bfi_ctm_reinit, bfi_ctm_device
 *                   ctm's black on the CRTC when the game sets a mode, goes on with legacy flips, or
 *                   destroys its GBM device or its EGL display: the colour comes back each time
 *   bfi_modeset     a new mode with no flip after it, and the CRTC off: no black commit is made there,
 *                   none is refused, and BFI runs again at the next flips
 *   bfi_mode_while_off
 *                   a 120 Hz mode set while BFI is off: turned on, every 60 fps frame is shown
 *   bfi_vblank_fails
 *                   drmWaitVBlank fails for a while under a running game: the game goes on, each flip
 *                   gets its event, and once the waits work again it has its own rate back
 *   bfi_parked      BFI turned off with a game that takes its last event only much later: the hook's
 *                   thread goes to sleep, and the game has its own rate once BFI is on again
 *   bfi_stale       a game that stops calling drmHandleEvent and reads the fd itself: the event it did
 *                   not take reaches it by a commit, and it goes on at the shown rate
 *   bfi_first_drop  the frame dropped at the game's first drmHandleEvent: its event waits for the vblank
 *   bfi_fence       an atomic game whose commits set OUT_FENCE_PTR: none is held (each fence is
 *                   written at the call), BFI stays off for the launch
 *   bfi_blob        the same for one that sets a CTM blob of its own and destroys it after the commit
 *   bfi_overlay_fb  a held frame whose second plane's framebuffer the game removes is not committed
 *
 * The game's own errors and teardowns:
 *   flip_busy       a shaded flip refused as busy is the game's answer, not tried again with its own
 *                   frame, and the shader goes on
 *   mode_refused    a mode set the kernel refuses is not the one set again for a re-shade; nor is
 *                   anything once the game turned its CRTC off
 *   shade_s2        no surfaceless contexts: the shader draws in the game's context at its swap (path
 *                   S2) and the game's own buffers are flipped; again in a new context after the game
 *                   destroyed its first; and a bundle that cannot be read leaves the one before it
 *   second_gbm      a second GBM device on the game's fd: the first one, which the shader's buffers are
 *                   on, is destroyed, and they go before it
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <dlfcn.h>
#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "fake/fake.h"
#include "../include/thimsy/plane.h"
#include "core/menu_proto.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        s_tests++;                                               \
        if (!(cond)) {                                           \
            s_failed++;                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
        }                                                        \
    } while (0)

#define UD ((void*)0x1234)
#define EVENT DRM_MODE_PAGE_FLIP_EVENT
#define ASYNC DRM_MODE_PAGE_FLIP_ASYNC
#define CRTC 40u
#define BFI_HANDLES 128 /* the memfd or file behind a game's fd covers this many dumb buffers' windows */

static char s_dir[512];

static int64_t mono_ns(void);

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* ---- The fake overlay ------------------------------------------------------------------------- */

typedef struct {
    int listen_fd, fd;
} overlay;

static char s_got[512];
static int s_got_fds[4];
static int s_got_nfds;
static char s_skipped[8192];

/* Serves s_dir/file and names it to the hook in env: the overlay's socket, or the rescue's. */
static void sock_listen(overlay* o, const char* file, const char* env) {
    struct sockaddr_un addr;
    char path[600];
    o->fd = -1;
    snprintf(path, sizeof(path), "%s/%s", s_dir, file);
    setenv(env, path, 1);
    o->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%.*s", (int)sizeof(addr.sun_path) - 1, path);
    unlink(path);
    if (o->listen_fd < 0 || bind(o->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(o->listen_fd, 4) != 0)
        CHECK(0, "cannot serve %s: %s", path, strerror(errno));
}

static void ov_listen(overlay* o) { sock_listen(o, "overlay.sock", "THIMSY_OVERLAY_SOCK"); }

static int ov_accept(overlay* o, int timeout_ms) {
    struct pollfd p;
    p.fd = o->listen_fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, timeout_ms) <= 0) return 0;
    o->fd = accept4(o->listen_fd, NULL, NULL, SOCK_CLOEXEC);
    return o->fd >= 0;
}

/* One message: its length, 0 when the hook closed, -1 on a timeout. */
static int ov_recv(overlay* o, char* line, size_t cap, int* fds, int* nfds, int timeout_ms) {
    struct pollfd p;
    struct msghdr msg;
    struct iovec iov;
    union {
        char b[CMSG_SPACE(sizeof(int) * 4)];
        struct cmsghdr a;
    } u;
    struct cmsghdr* c;
    ssize_t n;
    *nfds = 0;
    p.fd = o->fd;
    p.events = POLLIN;
    p.revents = 0;
    if (o->fd < 0 || poll(&p, 1, timeout_ms) <= 0) return -1;
    memset(&msg, 0, sizeof(msg));
    iov.iov_base = line;
    iov.iov_len = cap - 1;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = u.b;
    msg.msg_controllen = sizeof(u.b);
    n = recvmsg(o->fd, &msg, MSG_CMSG_CLOEXEC);
    if (n <= 0) return n == 0 ? 0 : -1;
    line[n] = '\0';
    CHECK((msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) == 0, "a line or its fds too long for the overlay: '%s'", line);
    for (c = CMSG_FIRSTHDR(&msg); c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            const int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            int i;
            for (i = 0; i < count && *nfds < 4; i++) memcpy(&fds[(*nfds)++], CMSG_DATA(c) + sizeof(int) * (size_t)i, sizeof(int));
        }
    }
    return (int)n;
}

/* line starts with prefix, whose last word is a whole word of it ("shown" is not "shownX"). */
static int line_begins(const char* line, const char* prefix) {
    const size_t n = strlen(prefix);
    if (n == 0 || strncmp(line, prefix, n) != 0) return 0;
    return prefix[n - 1] == ' ' || line[n] == '\0' || line[n] == '\n' || line[n] == ' ';
}

/* Reads until a line that begins with prefix; keeps it and its fds in s_got and s_got_fds. */
static int ov_expect(overlay* o, const char* prefix, int timeout_ms) {
    int waited = 0, i;
    for (i = 0; i < s_got_nfds; i++) close(s_got_fds[i]);
    s_got_nfds = 0;
    s_got[0] = '\0';
    while (waited < timeout_ms) {
        char line[512];
        int fds[4], nfds, n;
        n = ov_recv(o, line, sizeof(line), fds, &nfds, 50);
        if (n == 0) return 0;
        if (n < 0) {
            waited += 50;
            continue;
        }
        if (line_begins(line, prefix)) {
            snprintf(s_got, sizeof(s_got), "%s", line);
            memcpy(s_got_fds, fds, sizeof(int) * (size_t)nfds);
            s_got_nfds = nfds;
            return 1;
        }
        for (i = 0; i < nfds; i++) close(fds[i]);
        if (strlen(s_skipped) + strlen(line) + 2 < sizeof(s_skipped)) strcat(s_skipped, line);
    }
    fprintf(stderr, "no '%s' line; read instead:\n%s", prefix, s_skipped);
    return 0;
}

static void ov_send(overlay* o, const char* line) {
    if (send(o->fd, line, strlen(line), MSG_NOSIGNAL) < 0) fprintf(stderr, "send '%s': %s\n", line, strerror(errno));
}

static void ov_send_fds(overlay* o, const char* line, const int* fds, int n) {
    struct msghdr msg;
    struct iovec iov;
    union {
        char b[CMSG_SPACE(sizeof(int) * 4)];
        struct cmsghdr a;
    } u;
    struct cmsghdr* c;
    memset(&msg, 0, sizeof(msg));
    memset(&u, 0, sizeof(u));
    iov.iov_base = (void*)line;
    iov.iov_len = strlen(line);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = u.b;
    msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
    c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
    memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)n);
    if (sendmsg(o->fd, &msg, MSG_NOSIGNAL) < 0) fprintf(stderr, "sendmsg '%s': %s\n", line, strerror(errno));
}

/* ---- The devices ------------------------------------------------------------------------------ */

static fk_plane plane(uint32_t id, int type, int argb, int xrgb) {
    fk_plane p;
    memset(&p, 0, sizeof(p));
    p.id = id;
    p.type = type;
    p.possible_crtcs = 1;
    p.argb_linear = argb;
    p.xrgb_linear = xrgb;
    return p;
}

/* H700: UI0 the primary, UI1 an overlay; no pixel blend mode (straight alpha). */
static void dev_h700(void) {
    fk_plane p;
    fk_reset("sun4i-drm");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(30, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(31, 0, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.alpha = 1;
    fk_add_plane(&p);
}

/* S922X: OSD1 the only RGB plane (zpos fixed at 1); VD1 takes no ARGB. */
static void dev_s922x(void) {
    fk_plane p;
    fk_reset("meson");
    fk_add_crtc(CRTC, 480, 854, 60);
    p = plane(30, 1, 1, 1);
    p.zpos = 2;
    p.zpos_min = p.zpos_max = p.zpos_value = 1;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(33, 0, 0, 0);
    p.zpos = 2;
    fk_add_plane(&p);
}

/* RK3326 (px30 vopb): win0 primary, win1 overlay, win2 cursor; no zpos at all. */
static void dev_rk3326(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(30, 1, 1, 1);
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(35, 0, 1, 1);
    fk_add_plane(&p);
    p = plane(37, 2, 1, 0);
    fk_add_plane(&p);
}

/* The ARC (VOP2): Esmart0 the primary (linear), Cluster0 AFBC only with pixel blend mode. */
static void dev_arc(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(41, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(51, 0, 0, 0);
    p.argb_afbc = 1;
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 3;
    p.blend = 1;
    p.rotation = DRM_MODE_ROTATE_90; /* as a turned game before this one left it */
    fk_add_plane(&p);
}

/* The ARC docked (overlay.md 4.3): VP0 (index 0) drives HDMI-A-1 at 1920x1080 with Smart0 its
 * primary; VP1 (index 1, the panel's) is off; Cluster0 (AFBC only) may serve either. */
#define VP1 45u

static void dev_arc_docked(int cluster0_on_vp1) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 1920, 1080, 60);
    fk_add_crtc(VP1, 640, 480, 60);
    p = plane(31, 1, 1, 1); /* Smart0 */
    p.zpos = 1;
    p.zpos_max = 3;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(41, 1, 1, 1); /* Esmart0, VP1's primary */
    p.possible_crtcs = 2u;
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    fk_add_plane(&p);
    p = plane(51, 0, 0, 0); /* Cluster0 */
    p.possible_crtcs = 3u;
    p.argb_afbc = 1;
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 3;
    p.blend = 1;
    fk_add_plane(&p);
    if (cluster0_on_vp1) fk_set_plane_fb(51, VP1, 263); /* the panel still shows something on it */
}

/* The panel (DSI-1) and the TV (HDMI-A-1), each with its modes. The game_start helper's SetCrtc
 * names connector 70. */
static void add_outputs(int hdmi_connected) {
    fk_add_connector(70, DRM_MODE_CONNECTOR_DSI, 1, 1);
    fk_add_connector_mode(70, 640, 480, 60, 1);
    fk_add_connector_mode(70, 640, 480, 50, 0);
    fk_add_connector(71, DRM_MODE_CONNECTOR_HDMIA, 1, hdmi_connected);
    fk_add_connector_mode(71, 1920, 1080, 60, 1);
    fk_add_connector_mode(71, 1920, 1080, 50, 0);
}

static void write_file(const char* name, const char* text) {
    char path[600], tmp[620];
    FILE* f;
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (f == NULL) {
        CHECK(0, "cannot write %s: %s", tmp, strerror(errno));
        return;
    }
    fputs(text, f);
    fclose(f);
    if (rename(tmp, path) != 0) CHECK(0, "cannot rename %s: %s", tmp, strerror(errno));
}

/* ---- The game --------------------------------------------------------------------------------- */

typedef struct {
    int fd;
    struct gbm_device* gbm;
    uint32_t fbs[2];
    uint32_t w, h;
    volatile int run;
    int frames;  /* atomic: the flips that were taken */
    uint32_t flags;
    pthread_t thread;
} game;

static void game_buffers(game* g, uint32_t w, uint32_t h) {
    int i;
    memset(g, 0, sizeof(*g));
    g->fd = 10; /* the fake device answers any fd */
    g->w = w;
    g->h = h;
    g->gbm = gbm_create_device(g->fd);
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = 32;
        drmIoctl(g->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        drmModeAddFB2(g->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &g->fbs[i], 0);
    }
}

static void game_start(game* g, uint32_t w, uint32_t h) {
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int i;
    memset(g, 0, sizeof(*g));
    g->fd = 10; /* the fake device answers any fd */
    g->w = w;
    g->h = h;
    g->gbm = gbm_create_device(g->fd);
    fk_egl_make_game_current();
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface()); /* the hook learns the display */
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = 32;
        drmIoctl(g->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        drmModeAddFB2(g->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &g->fbs[i], 0);
    }
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = (uint16_t)w;
    mode.vdisplay = (uint16_t)h;
    mode.vrefresh = 60;
    drmModeSetCrtc(g->fd, CRTC, g->fbs[0], 0, 0, &conn, 1, &mode);
}

static int game_flip(game* g, int i, uint32_t flags) {
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface());
    return drmModePageFlip(g->fd, CRTC, g->fbs[i & 1], flags, UD);
}

static void* game_loop(void* arg) {
    game* g = (game*)arg;
    int i = 0;
    fk_egl_make_game_current();
    while (g->run) {
        if (game_flip(g, i++, g->flags) == 0) __atomic_add_fetch(&g->frames, 1, __ATOMIC_RELAXED);
        sleep_ms(8);
    }
    return NULL;
}

static void game_run(game* g, uint32_t flags) {
    g->flags = flags;
    g->run = 1;
    if (pthread_create(&g->thread, NULL, game_loop, g) != 0) {
        CHECK(0, "no thread for the game");
        g->run = 0;
    }
}

static void game_stop(game* g) {
    if (!g->run) return;
    g->run = 0;
    pthread_join(g->thread, NULL);
}

static int frames(game* g) { return __atomic_load_n(&g->frames, __ATOMIC_RELAXED); }

/* The game attaches, the hook connects and sends its first lines. */
static int connect_game(overlay* o, game* g, uint32_t w, uint32_t h) {
    ov_listen(o);
    game_start(g, w, h);
    game_flip(g, 1, EVENT);
    if (!ov_accept(o, 3000)) return 0;
    return ov_expect(o, "hello 1 ", 1000);
}

/* The first log line at or after from that starts with op and contains every needle. */
static int log_find(const char* op, int from, const char* n1, const char* n2) {
    int i = from;
    while ((i = fk_log_index(op, i)) >= 0) {
        const char* l = fk_log_line(i);
        if ((n1 == NULL || strstr(l, n1)) && (n2 == NULL || strstr(l, n2))) return i;
        i++;
    }
    return -1;
}

/* The plane shows the whole of a w x h buffer over the whole w x h mode, opaque. */
static int covers(uint32_t plane_id, uint32_t w, uint32_t h) {
    return fk_plane_fb(plane_id) != 0 && fk_plane_crtc(plane_id) == CRTC && fk_plane_prop(plane_id, "SRC_X") == 0 &&
           fk_plane_prop(plane_id, "SRC_Y") == 0 && fk_plane_prop(plane_id, "SRC_W") == ((uint64_t)w << 16) &&
           fk_plane_prop(plane_id, "SRC_H") == ((uint64_t)h << 16) && fk_plane_prop(plane_id, "CRTC_X") == 0 &&
           fk_plane_prop(plane_id, "CRTC_Y") == 0 && fk_plane_prop(plane_id, "CRTC_W") == w &&
           fk_plane_prop(plane_id, "CRTC_H") == h && fk_plane_prop(plane_id, "alpha") == 0xffff;
}

static void no_violations(void) { CHECK(fk_violations() == 0, "misuse of the fakes:\n%s", fk_violation_text()); }

/* ---- Scenarios -------------------------------------------------------------------------------- */

static void scenario_hidden(void) {
    overlay o;
    game g;
    char want[128];
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "the hook connects");
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 straight", 1000) && s_got_nfds == 3,
          "three linear ARGB dumb buffers, straight alpha on sun4i: '%s' (%d fds)", s_got, s_got_nfds);
    CHECK(ov_expect(&o, "path a ", 1000), "path (a): '%s'", s_got);
    sleep_ms(50);
    fk_log_clear();
    game_flip(&g, 0, EVENT | ASYNC);
    snprintf(want, sizeof(want), "flip crtc=%u fb=%u flags=0x3 ud=%p", CRTC, g.fbs[0], UD);
    CHECK(fk_log_lines() == 2 && strcmp(fk_log_line(0), "swap") == 0 && strcmp(fk_log_line(1), want) == 0,
          "hidden: the game's flip passes through byte for byte:\n%s", fk_log());
    CHECK(fk_cap_atomic() == 0 && fk_cap_universal() == 0, "no cap is set before the first summon");
    no_violations();
}

static void scenario_path_a(void) {
    overlay o;
    game g;
    int i, mark, test, atomic;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    game_run(&g, EVENT | ASYNC);
    fk_log_clear();
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 2000), "shown");
    test = log_find("test", 0, "flags=0x100 ", "31.FB_ID=");
    atomic = log_find("atomic", 0, "flags=0x201 ", "31.FB_ID=");
    CHECK(fk_cap_universal() && fk_cap_atomic(), "the caps are set at the first summon");
    CHECK(test >= 0 && atomic > test, "a TEST_ONLY of the new configuration, then the commit:\n%s", fk_log());
    CHECK(atomic >= 0 && strstr(fk_log_line(atomic), "ud=0x1234") && strstr(fk_log_line(atomic), "31.CRTC_ID=40") &&
              strstr(fk_log_line(atomic), "31.zpos=3") && strstr(fk_log_line(atomic), "30.zpos=0") &&
              strstr(fk_log_line(atomic), "30.FB_ID="),
          "the converted flip: the game's user_data, the primary's frame, the menu plane above it: '%s'",
          atomic >= 0 ? fk_log_line(atomic) : "");
    CHECK(log_find("atomic", 0, "flags=0x203 ", NULL) < 0, "no ASYNC while the menu is up");
    CHECK(covers(31, 640, 480), "the menu covers the screen:\n%s", fk_log());
    mark = fk_log_lines();
    sleep_ms(60);
    CHECK(log_find("flip", mark, "flags=0x1 ", NULL) >= 0 && log_find("flip", mark, "flags=0x3 ", NULL) < 0,
          "flips with nothing new for the menu pass through, without ASYNC");
    ov_send(&o, "frame 1");
    CHECK(ov_expect(&o, "release 0", 1000), "buffer 0 back once the commit that replaced it completed");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    CHECK(fk_plane_fb(31) == 0, "the plane is disabled");
    sleep_ms(50);
    mark = fk_log_lines();
    sleep_ms(60);
    CHECK(log_find("atomic", mark, NULL, NULL) < 0 && log_find("flip", mark, "flags=0x3 ", NULL) >= 0,
          "pass-through again, ASYNC as the game asked");
    game_stop(&g);
    for (i = 0; i < s_got_nfds; i++) close(s_got_fds[i]);
    no_violations();
}

static void scenario_gate_solo(void) {
    overlay o;
    game g;
    int f, i;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&o, "pause on");
    sleep_ms(100);
    f = frames(&g);
    sleep_ms(150);
    CHECK(frames(&g) <= f + 1, "the gate holds the game's render thread (%d -> %d)", f, frames(&g));
    fk_log_clear();
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown over the paused game");
    CHECK(log_find("atomic", 0, "flags=0x0 ud=(nil)", "31.FB_ID=") >= 0,
          "the hook's own commit: blocking, no event, no user_data:\n%s", fk_log());
    for (i = 0; i < 3; i++) {
        ov_send(&o, "heartbeat");
        sleep_ms(200);
    }
    CHECK(frames(&g) <= f + 1, "still paused with the heartbeat coming");
    ov_send(&o, "pause off");
    sleep_ms(150);
    CHECK(frames(&g) > f + 2, "pause off lets the game go");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    /* The watchdog: shown and paused, then silence. */
    ov_send(&o, "pause on");
    ov_send(&o, "frame 1");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown again");
    sleep_ms(100);
    f = frames(&g);
    sleep_ms(1400);
    CHECK(frames(&g) <= f + 1, "1.5 s without a heartbeat: still held");
    sleep_ms(1000);
    CHECK(frames(&g) > f + 2, "2 s without a heartbeat: the gate lifts");
    CHECK(fk_plane_fb(31) == 0, "and the plane goes down");
    game_stop(&g);
    no_violations();
}

static void scenario_demotion(void) {
    overlay o;
    game g;
    dev_h700();
    fk_refuse_plane(31, 1);
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "path c ", 2000) && strstr(s_got, "refused"), "three refusals demote to (c): '%s'", s_got);
    CHECK(fk_log_count("test") >= 3, "each was a TEST_ONLY:\n%s", fk_log());
    CHECK(ov_expect(&o, "shown", 1000), "(c): shown once drawn into the game's frame");
    CHECK(fk_log_count("gl-draw") > 0, "the quad was drawn");
    game_stop(&g);
    no_violations();
}

/* The plane is refused with the menu already on it and the game running: it is turned off before the
 * menu is drawn into the game's frames, or its last picture would stay over the game for good. */
static void scenario_demotion_up(void) {
    overlay o;
    game g;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000) && fk_plane_fb(31) != 0, "up on its plane");
    fk_refuse_plane(31, 1);
    ov_send(&o, "frame 1");
    CHECK(ov_expect(&o, "path c ", 1000), "the next frame refused 3 times: (c)");
    CHECK(ov_expect(&o, "release 0", 1000), "the plane's buffer comes back");
    sleep_ms(100);
    CHECK(fk_plane_fb(31) == 0, "the plane is off:\n%s", fk_log());
    CHECK(fk_log_count("gl-draw") > 0, "the menu is drawn into the game's frames");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000) && fk_plane_fb(31) == 0, "hidden, and nothing left on the plane");
    game_stop(&g);
    no_violations();
}

static void scenario_demotion_b(void) {
    overlay o;
    game g;
    int mark;
    dev_rk3326();
    fk_refuse_plane(37, 1);
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path b ", 1000), "path (b)");
    mark = fk_log_lines();
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "path d ", 2000), "refused 3 times: (d)");
    CHECK(ov_expect(&o, "shown", 1000) && covers(30, 640, 480), "shown on the primary:\n%s", fk_log());
    CHECK(log_find("atomic", mark, "flags=0x0 ", "30.FB_ID=") >= 0 && fk_log_index("setcrtc", mark) < 0,
          "by an atomic commit, not a mode set for each frame:\n%s", fk_log());
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    no_violations();
}

static void scenario_down_refused(void) {
    overlay o;
    game g;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    fk_refuse_off(31, 1);
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 2000), "hidden, though every take-down is refused:\n%s", fk_log());
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 ", 1000), "new buffers: '%s'", s_got);
    CHECK(fk_plane_fb(31) == 0, "the plane went off with the old ones");
    fk_refuse_off(31, 0);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "and the menu comes back");
    no_violations();
}

/* Two lit CRTCs, each with its primary, and one overlay plane that either can have. */
static void dev_two_screens(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    fk_add_crtc(VP1, 640, 480, 60);
    p = plane(30, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(41, 1, 1, 1);
    p.possible_crtcs = 2u;
    p.zpos = 1;
    p.zpos_max = 3;
    fk_add_plane(&p);
    p = plane(31, 0, 1, 1);
    p.possible_crtcs = 3u;
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.alpha = 1;
    fk_add_plane(&p);
}

static void scenario_two_screens(void) {
    overlay o;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 71;
    int i;
    dev_two_screens();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = 60;
    CHECK(drmModeSetCrtc(g.fd, VP1, g.fbs[1], 0, 0, &conn, 1, &mode) == 0, "the second screen is lit");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    for (i = 0; i < 12; i++) {
        CHECK(drmModePageFlip(g.fd, VP1, g.fbs[1], EVENT, UD) == 0, "a flip on the second screen");
        CHECK(drmModePageFlip(g.fd, CRTC, g.fbs[0], EVENT, UD) == 0, "and one on the first");
        sleep_ms(8);
    }
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "the menu is on the first screen:\n%s", fk_log());
    CHECK(fk_plane_fb(30) == g.fbs[0] && fk_plane_fb(41) == g.fbs[1], "each screen shows its own frame");
    no_violations();
}

static void scenario_modeset_vblank(void) {
    overlay o;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int i, set, down;
    dev_rk3326();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    fk_crtc_refresh_mhz(CRTC, 1000); /* a vblank a second: the mode set comes before it */
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    for (i = 0; i < 200 && log_find("setplane", 0, "plane=37 crtc=40 ", NULL) < 0; i++) sleep_ms(2);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    down = log_find("setplane", 0, "plane=37 crtc=0 fb=0", NULL);
    set = log_find("setcrtc", 0, "800x600", NULL);
    CHECK(down >= 0 && set > down, "the plane goes down before the game's mode set:\n%s", fk_log());
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 800 600 3200 ", 2000), "new buffers at the new size: '%s'", s_got);
    ov_send(&o, "frame 0");
    for (i = 0; i < 100 && fk_plane_fb(37) == 0; i++) sleep_ms(20);
    CHECK(covers(37, 800, 600), "the menu is back at the new size:\n%s", fk_log());
    no_violations();
}

static overlay* s_flood;
static int s_flooding; /* atomic */

static void* flood_loop(void* arg) {
    (void)arg;
    while (__atomic_load_n(&s_flooding, __ATOMIC_ACQUIRE)) ov_send(s_flood, "heartbeat");
    return NULL;
}

static void scenario_flood(void) {
    overlay o;
    game g;
    pthread_t t[2];
    int i;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    s_flood = &o;
    __atomic_store_n(&s_flooding, 1, __ATOMIC_RELEASE);
    for (i = 0; i < 2; i++)
        if (pthread_create(&t[i], NULL, flood_loop, NULL) != 0) {
            CHECK(0, "no thread to send from");
            exit(1);
        }
    sleep_ms(50);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 3000), "shown, with lines still coming");
    __atomic_store_n(&s_flooding, 0, __ATOMIC_RELEASE);
    for (i = 0; i < 2; i++) pthread_join(t[i], NULL);
    no_violations();
}

static void scenario_x_name(void) {
    overlay o;
    game g;
    prctl(PR_SET_NAME, "Xgame", 0, 0, 0); /* before the hook's thread exists: it inherits the name */
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    CHECK(ov_expect(&o, "path c ", 1000) && strstr(s_got, "atomic"), "a name starting with X: path (c): '%s'", s_got);
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    CHECK(fk_log_count("cap atomic") == 0, "the hook does not ask for the atomic cap");
    game_stop(&g);
    no_violations();
}

static void scenario_path_b(void) {
    overlay o;
    game g;
    int set, vb;
    dev_rk3326();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 premult", 1000),
          "connected, premultiplied on the VOP");
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path b ", 1000), "path (b) at the first summon: '%s'", s_got);
    CHECK(fk_cap_universal() && !fk_cap_atomic() && fk_log_count("cap atomic") == 0,
          "the universal-planes cap, not the atomic cap");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    set = log_find("setplane", 0, "plane=37 crtc=40 ", "640x480");
    vb = fk_log_index("vblank", set);
    CHECK(set >= 0 && vb > set, "drmModeSetPlane on win2, then one vblank:\n%s", fk_log());
    CHECK(fk_log_count("atomic") == 0, "no atomic commit on (b)");
    CHECK(covers(37, 640, 480), "the menu covers the screen from its corner:\n%s", fk_log());
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    CHECK(log_find("setplane", 0, "plane=37 crtc=0 fb=0", NULL) >= 0, "win2 disabled");
    no_violations();
}

static void scenario_path_d(void) {
    overlay o;
    game g;
    int mark, put_back, swap;
    char fb0[32], fb1[32];
    dev_s922x();
    CHECK(connect_game(&o, &g, 480, 854) && ov_expect(&o, "buffers 0 3 0x34325241 0x0 480 854 1920 premult", 1000),
          "connected at the panel's size");
    CHECK(ov_expect(&o, "path c ", 1000), "no plane, the gate off: (c)");
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path d ", 1000), "paused: (d)");
    CHECK(ov_expect(&o, "frozen 0x34325258 0x0 480 854 1920 0", 1000) && s_got_nfds == 1,
          "the paused frame with its dma-buf: '%s' (%d fds)", s_got, s_got_nfds);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    CHECK(log_find("atomic", 0, "flags=0x0 ", "30.SRC_W=31457280") >= 0, "Nano's frame on the primary:\n%s", fk_log());
    CHECK(covers(30, 480, 854), "over the whole panel:\n%s", fk_log());
    sleep_ms(50);
    mark = fk_log_lines();
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    snprintf(fb0, sizeof(fb0), "30.FB_ID=%u ", g.fbs[0]);
    snprintf(fb1, sizeof(fb1), "30.FB_ID=%u ", g.fbs[1]);
    put_back = log_find("atomic", mark, "flags=0x0 ", "30.FB_ID=");
    CHECK(put_back >= 0 && (strstr(fk_log_line(put_back), fb0) || strstr(fk_log_line(put_back), fb1)),
          "the game's own frame goes back: '%s'", put_back >= 0 ? fk_log_line(put_back) : "");
    sleep_ms(100);
    swap = fk_log_index("swap", mark);
    CHECK(swap > put_back, "the game moves only after the put-back (put-back %d, swap %d)", put_back, swap);
    game_stop(&g);
    no_violations();
}

static void scenario_modeset(void) {
    overlay o;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int mark, down, set;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    game_stop(&g);
    mark = fk_log_lines();
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    down = log_find("atomic", mark, "flags=0x0 ", "31.FB_ID=0");
    set = fk_log_index("setcrtc", mark);
    CHECK(down >= 0 && set > down, "the plane goes down before the game's mode set:\n%s", fk_log());
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 800 600 3200 ", 1000), "new buffers at the new size: '%s'", s_got);
    no_violations();
}

static void scenario_afbc(void) {
    overlay o;
    game g;
    int fds[3], i, atomic;
    char line[256];
    dev_arc();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    CHECK(ov_expect(&o, "alloc 0 3 0x34325241 640 480 premult 0x800000000000071", 1000),
          "Cluster0 takes only AFBC: Nano allocates: '%s'", s_got);
    for (i = 0; i < 3; i++) {
        fds[i] = memfd_create("nano-afbc", MFD_CLOEXEC);
        if (fds[i] >= 0 && ftruncate(fds[i], 4096) != 0) fprintf(stderr, "ftruncate: %s\n", strerror(errno));
    }
    snprintf(line, sizeof(line), "buffers 0 3 0x34325241 0x%llx 320 240 1280 premult", (unsigned long long)FK_AFBC_MOD);
    ov_send_fds(&o, line, fds, 3); /* an answer to an `alloc` before the last: not taken */
    snprintf(line, sizeof(line), "buffers 0 3 0x34325241 0x%llx 640 480 2560 premult", (unsigned long long)FK_AFBC_MOD);
    ov_send_fds(&o, line, fds, 3);
    for (i = 0; i < 3; i++) close(fds[i]);
    sleep_ms(100);
    CHECK(fk_log_count("import") == 3 && log_find("addfb", 0, "mod=0x800000000000071", NULL) >= 0,
          "Nano's buffers imported and added with their modifier:\n%s", fk_log());
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    atomic = log_find("atomic", 0, "51.FB_ID=", "51.zpos=3");
    CHECK(atomic >= 0 && strstr(fk_log_line(atomic), "41.zpos=0") && strstr(fk_log_line(atomic), "51.pixel blend mode=1"),
          "on Cluster0 above Esmart0, premultiplied: '%s'", atomic >= 0 ? fk_log_line(atomic) : fk_log());
    CHECK(covers(51, 640, 480), "over the whole panel:\n%s", fk_log());
    CHECK(fk_plane_prop(51, "rotation") == DRM_MODE_ROTATE_0, "upright, whatever the plane was left at");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    CHECK(fk_plane_fb(51) == 0 && fk_plane_prop(41, "zpos") == 1, "the game's plane is back at its own zpos (%llu)",
          (unsigned long long)fk_plane_prop(41, "zpos"));
    no_violations();
}

static void scenario_sets_again(void) {
    overlay o;
    game g;
    dev_h700();
    fk_refuse_dumb(2, 2); /* after the game's own two */
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 ", 3000) && s_got_nfds == 3,
          "the buffers come without another summon: '%s'", s_got);
    CHECK(fk_log_count("no-dumb") == 2, "after two refusals:\n%s", fk_log());
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "and the menu is up");
    no_violations();
}

/* The menu on Cluster0's device without Nano's AFBC buffers. */
static void linear_instead(overlay* o) {
    int i;
    CHECK(ov_expect(o, "buffers 0 3 0x34325241 0x0 640 480 2560 premult", 4000) && s_got_nfds == 3,
          "the hook's own linear buffers: '%s'", s_got);
    for (i = 0; i < 3; i++) ov_send(o, i == 0 ? "heartbeat" : i == 1 ? "frame 0" : "show");
    CHECK(ov_expect(o, "shown", 1000) && covers(41, 640, 480), "the menu is on the primary:\n%s", fk_log());
    CHECK(fk_plane_fb(51) == 0, "and not on the plane that takes only AFBC");
    ov_send(o, "hide");
    CHECK(ov_expect(o, "hidden", 1000), "hidden");
    no_violations();
}

static void scenario_afbc_refused(void) {
    overlay o;
    game g;
    int fds[3], i;
    char line[256];
    dev_arc();
    fk_refuse_modifiers(1);
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "alloc 0 3 ", 1000), "connected, Nano asked");
    ov_send(&o, "pause on");
    for (i = 0; i < 3; i++) {
        fds[i] = memfd_create("nano-afbc", MFD_CLOEXEC);
        if (fds[i] >= 0 && ftruncate(fds[i], 4096) != 0) fprintf(stderr, "ftruncate: %s\n", strerror(errno));
    }
    snprintf(line, sizeof(line), "buffers 0 3 0x34325241 0x%llx 640 480 2560 premult", (unsigned long long)FK_AFBC_MOD);
    ov_send_fds(&o, line, fds, 3);
    for (i = 0; i < 3; i++) close(fds[i]);
    linear_instead(&o);
}

static void scenario_afbc_silent(void) {
    overlay o;
    game g;
    int i;
    dev_arc();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "alloc 0 3 ", 1000), "connected, Nano asked");
    ov_send(&o, "pause on");
    for (i = 0; i < 4; i++) {
        sleep_ms(500);
        ov_send(&o, "heartbeat");
    }
    CHECK(log_find("dumb", 0, "handle=3 ", NULL) < 0, "2 s: Nano still has time:\n%s", fk_log());
    linear_instead(&o);
}

static int shaded_flip_seen(const game* g, int from) {
    int i = from;
    while ((i = fk_log_index("flip", i)) >= 0) {
        unsigned crtc = 0, fb = 0;
        if (sscanf(fk_log_line(i), "flip crtc=%u fb=%u", &crtc, &fb) == 2 && fb != g->fbs[0] && fb != g->fbs[1]) return 1;
        i++;
    }
    return 0;
}

static void scenario_reinit(void) {
    game g;
    char path[600];
    FILE* f;
    int i, round;
    unsetenv("THIMSY_OVERLAY_SOCK"); /* the shader alone */
    snprintf(path, sizeof(path), "%s/persist.props", s_dir);
    f = fopen(path, "w");
    if (f) {
        fputs("persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=crt-simple\n", f);
        fclose(f);
    }
    dev_h700();
    for (round = 0; round < 2; round++) {
        int mark;
        game_start(&g, 640, 480);
        mark = fk_log_lines();
        for (i = 0; i < 100 && !shaded_flip_seen(&g, mark); i++) {
            game_flip(&g, i, EVENT);
            sleep_ms(20);
        }
        CHECK(shaded_flip_seen(&g, mark), "round %d: the shader's scanout buffer is flipped:\n%s", round, fk_log());
        /* RetroArch's video reinit: its framebuffers, its GBM device and its EGL display go. */
        drmModeRmFB(g.fd, g.fbs[0]);
        drmModeRmFB(g.fd, g.fbs[1]);
        gbm_device_destroy(g.gbm);
        eglTerminate(fk_egl_display());
        CHECK(fk_gbm_live_bos() == 0, "round %d: the ring was freed before the device", round);
        no_violations();
    }
}

/* The game's video goes while the Quick Menu is up and holds it. */
static void game_video_gone(game* g) {
    game_stop(g);
    drmModeRmFB(g->fd, g->fbs[0]);
    drmModeRmFB(g->fd, g->fbs[1]);
    gbm_device_destroy(g->gbm);
    eglTerminate(fk_egl_display());
}

static void scenario_reinit_paused(void) {
    overlay o;
    game g;
    int f;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown over the paused game");
    game_video_gone(&g);
    ov_send(&o, "heartbeat");
    game_start(&g, 640, 480); /* its swap and its mode set pass, or the scenario ends here */
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 ", 1000), "new buffers: '%s'", s_got);
    ov_send(&o, "frame 1");
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "the menu is up again:\n%s", fk_log());
    game_run(&g, EVENT);
    sleep_ms(150);
    CHECK(frames(&g) == 0, "and the gate holds (%d frames)", frames(&g));
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    sleep_ms(100);
    CHECK(frames(&g) > 2, "the game goes on");

    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown again");
    ov_send(&o, "pause off"); /* the game's thread has to end */
    sleep_ms(50);
    game_stop(&g);
    ov_send(&o, "pause on");
    sleep_ms(50);
    game_video_gone(&g);
    sleep_ms(2300); /* the overlay says nothing more */
    game_start(&g, 640, 480);
    game_run(&g, EVENT);
    sleep_ms(50);
    f = frames(&g);
    sleep_ms(150);
    CHECK(frames(&g) > f + 2 && fk_plane_fb(31) == 0, "a silent overlay does not hold the new display (%d -> %d)", f,
          frames(&g));
    game_stop(&g);
    no_violations();
}

/* The game forks (a helper program, a crash handler) with the menu up and the gate closed. The child
 * has no hook thread, so nothing could ever lift the gate there: its calls go straight to the real
 * functions. The parent's menu and gate are not touched. */
static void scenario_fork(void) {
    overlay o;
    game g;
    pid_t pid;
    int status = 0;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown over the paused game");
    sleep_ms(100); /* the hook's thread sleeps in its poll, holding no lock the child would inherit */
    pid = fork();
    if (pid == 0) {
        char want[128];
        const int failed = s_failed;
        alarm(5); /* a child held at the gate */
        fk_log_clear();
        CHECK(game_flip(&g, 0, EVENT | ASYNC) == 0, "the child flips");
        snprintf(want, sizeof(want), "flip crtc=%u fb=%u flags=0x3 ud=%p", CRTC, g.fbs[0], UD);
        CHECK(fk_log_lines() == 2 && strcmp(fk_log_line(0), "swap") == 0 && strcmp(fk_log_line(1), want) == 0,
              "the child's flip is its own, byte for byte, with no gate and no menu:\n%s", fk_log());
        fflush(stderr);
        _exit(s_failed == failed ? 0 : 1);
    }
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "the child passes through (status 0x%x)", (unsigned)status);
    CHECK(covers(31, 640, 480), "the parent's menu is still up");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "and goes down as asked");
    ov_send(&o, "pause off");
    sleep_ms(50);
    CHECK(game_flip(&g, 1, EVENT) == 0, "the parent's game goes on");
    no_violations();
}

/* SDL opens libdrm, GBM and EGL with dlopen and takes their functions with dlsym (SDL_LoadObject):
 * the hook's dlsym gives it the hook's. */
static void scenario_loader(void) {
    void* lib = dlopen("libtp-fakes.so", RTLD_NOW | RTLD_NOLOAD);
    void* libc = dlopen("libc.so.6", RTLD_NOW | RTLD_NOLOAD);
    void* next;
    CHECK(lib != NULL && libc != NULL, "the two libraries are loaded");
    if (lib == NULL || libc == NULL) return;
    CHECK(dlsym(lib, "drmModePageFlip") == (void*)drmModePageFlip, "a flip looked up in the library is the hook's");
    CHECK(dlsym(lib, "eglSwapBuffers") == (void*)eglSwapBuffers, "and the swap");
    next = dlsym(RTLD_NEXT, "drmModePageFlip");
    CHECK(next != NULL && next != (void*)drmModePageFlip, "RTLD_NEXT is the one behind the hook");
    CHECK(dlsym(lib, "fk_log") == (void*)fk_log, "any other name is the library's own");
    CHECK(dlsym(lib, "drmModeNoSuchCall") == NULL, "a name the library lacks is not found");
    CHECK(dlsym(libc, "drmModePageFlip") == NULL, "nor one of the hook's in a library without it");
    CHECK(thimsy_plane_ready() == 1, "every function the hook forwards to is there");
    setenv("THIMSY_HOOK", "none", 1);
    CHECK(thimsy_plane_ready() == 0, "turned off for this launch");
    unsetenv("THIMSY_HOOK");
    no_violations();
}

static int open_fds(void) {
    int i, n = 0;
    for (i = 0; i < 256; i++) n += fcntl(i, F_GETFD) != -1;
    return n;
}

/* An overlay that sends what the hook cannot read, or fds with a line that has none: each fd is
 * closed in the game, and the link goes on. */
static void scenario_junk(void) {
    overlay o;
    game g;
    char longer[TP_PROTO_LINE_MAX + 64];
    int fds[4], i, before;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    for (i = 0; i < 4; i++) fds[i] = memfd_create("junk", MFD_CLOEXEC);
    CHECK(fds[0] >= 0 && fds[3] >= 0, "four fds to send");
    memset(longer, 'a', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    sleep_ms(100);
    before = open_fds();
    for (i = 0; i < 4; i++) {
        ov_send_fds(&o, "no such line", fds, 3);
        ov_send_fds(&o, longer, fds, 1);
        ov_send_fds(&o, "heartbeat", fds, 2);
        ov_send_fds(&o, "heartbeat", fds, 4); /* more than a set */
        ov_send_fds(&o, "sample off", fds, 1);
        ov_send_fds(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 premult", fds, 3); /* the hook asked for none */
    }
    sleep_ms(200);
    CHECK(open_fds() == before, "no fd is left open in the game (%d, then %d)", before, open_fds());
    CHECK(fk_log_count("import") == 0, "buffers it did not ask for are not taken:\n%s", fk_log());
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "the menu still comes up");
    for (i = 0; i < 4; i++) close(fds[i]);
    no_violations();
}

/* The overlay dies and the stage starts another: the hook connects again by itself, tells it what
 * the first one was told, gives it buffers of its own and keeps none of the old ones. */
static void scenario_reconnect(void) {
    overlay o;
    game g;
    int fbs, handles;
    write_file("persist.props", "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\n"
                                "persist.gammaos.shader.custom.target=composition\n");
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "target composition", 1000), "connected: '%s'", s_got);
    sleep_ms(200);
    fbs = fk_fbs_live();
    handles = fk_handles_open();
    CHECK(fbs >= 5, "the game's two framebuffers and the menu's three (%d)", fbs);
    close(o.fd);
    o.fd = -1;
    CHECK(ov_accept(&o, 4000) && ov_expect(&o, "hello 1 ", 1000), "the hook connects again");
    CHECK(ov_expect(&o, "target composition", 1000), "the kept lines are sent again: '%s'", s_got);
    CHECK(ov_expect(&o, "path a", 1000), "the path too: '%s'", s_got);
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 straight", 1000) && s_got_nfds == 3,
          "buffers for the new overlay: '%s' (%d fds)", s_got, s_got_nfds);
    CHECK(fk_fbs_live() == fbs && fk_handles_open() == handles, "the old ones are freed (%d framebuffers, %d handles)",
          fk_fbs_live(), fk_handles_open());
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "its menu comes up");
    no_violations();
}

/* What the gate listener saw. Written on the hook's thread, read by the test after a wait. */
typedef struct {
    int calls; /* atomic */
    int held[8];
    int lock_busy;    /* atomic: calls during which another thread could not take the hook's lock */
    int on_game;      /* atomic: calls on the game's render thread */
    pthread_t game_thread;
} gate_seen;

static int s_lock_taken; /* atomic */

/* thimsy_plane_shade_owned takes the hook's lock (tp_g.lock); 0 is its state already. */
static void* take_hook_lock(void* arg) {
    (void)arg;
    thimsy_plane_shade_owned(0);
    __atomic_store_n(&s_lock_taken, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void on_gate(int held, void* user) {
    gate_seen* s = (gate_seen*)user;
    const int n = __atomic_load_n(&s->calls, __ATOMIC_ACQUIRE);
    pthread_t t;
    int i;
    if (n < 8) s->held[n] = held;
    if (pthread_equal(pthread_self(), s->game_thread)) __atomic_add_fetch(&s->on_game, 1, __ATOMIC_RELAXED);
    /* The hook's lock is free during the call: another thread takes it while this one waits. It is
     * detached, so a held lock shows as a failure here, not as a deadlock. */
    __atomic_store_n(&s_lock_taken, 0, __ATOMIC_RELEASE);
    if (pthread_create(&t, NULL, take_hook_lock, NULL) == 0) {
        pthread_detach(t);
        for (i = 0; i < 100 && !__atomic_load_n(&s_lock_taken, __ATOMIC_ACQUIRE); i++) sleep_ms(5);
        if (!__atomic_load_n(&s_lock_taken, __ATOMIC_ACQUIRE)) __atomic_add_fetch(&s->lock_busy, 1, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&s->calls, n + 1, __ATOMIC_RELEASE);
}

static int gate_calls(gate_seen* s) { return __atomic_load_n(&s->calls, __ATOMIC_ACQUIRE); }

static void scenario_gate_listener(void) {
    overlay o;
    game g;
    gate_seen seen;
    memset(&seen, 0, sizeof(seen));
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    seen.game_thread = g.thread;
    thimsy_plane_gate_listener(on_gate, &seen);
    sleep_ms(50);
    CHECK(gate_calls(&seen) == 0, "no call while the gate is open");
    ov_send(&o, "pause on");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 1 && seen.held[0] == 1, "pause on: told held=1 once (%d calls)", gate_calls(&seen));
    ov_send(&o, "pause on");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 1, "a second pause on: no call (%d calls)", gate_calls(&seen));
    ov_send(&o, "pause off");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 2 && seen.held[1] == 0, "pause off: told held=0 (%d calls)", gate_calls(&seen));
    CHECK(__atomic_load_n(&seen.lock_busy, __ATOMIC_RELAXED) == 0, "the listener runs with the hook's lock free");
    CHECK(__atomic_load_n(&seen.on_game, __ATOMIC_RELAXED) == 0, "never on the game's render thread");
    thimsy_plane_gate_listener(NULL, NULL);
    ov_send(&o, "pause on");
    sleep_ms(300);
    ov_send(&o, "pause off");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 2, "removed: no more calls (%d calls)", gate_calls(&seen));
    game_stop(&g);
    no_violations();
}

/* ---- A plane's rectangle (SHADE-CHAIN, slang-global-shaders.md 7.2) ---------------------------- */

#define PRIMARY 30u
/* The fake's property ids (tests/fake/fake_kms.c): FB_ID 1, CRTC_ID 2, SRC_X 3 ... CRTC_H 10. */
#define PROP_FB_ID 1u
#define PROP_CRTC_ID 2u
#define PROP_SRC_X 3u
#define BUNDLE_KEY "0123456789abcdef0123456789abcdef"

static const char kCustomOn[] =
    "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\npersist.gammaos.shader.custom.target=surface\n";
static const char kShaderOff[] = "persist.gammaos.shader.enable=0\npersist.gammaos.shader.type=custom-gl\n";
static const char kBuiltinOn[] = "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=crt-simple\n";

/* A one-pass format-1 copy (the fake GL compiles anything; this is what a real one would run). */
static const char kCopyPass[] =
    "#if defined(VERTEX)\n"
    "TS_ATTR vec2 aPosition;\n"
    "TS_ATTR vec2 TexCoord;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    vTex = TexCoord;\n"
    "    gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n"
    "#elif defined(FRAGMENT)\n"
    "uniform sampler2D Source;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    TS_FRAG_COLOR = TS_TEX(Source, vTex);\n"
    "}\n"
    "#endif\n";

/* Written whole and renamed into place, so the hook's inotify watch reads it once, complete. */
static void write_text_file(const char* path, const char* text) {
    char tmp[800];
    FILE* f;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (f == NULL) {
        CHECK(0, "cannot write %s: %s", tmp, strerror(errno));
        return;
    }
    fputs(text, f);
    fclose(f);
    if (rename(tmp, path) != 0) CHECK(0, "cannot rename %s: %s", tmp, strerror(errno));
}

static void write_settings(const char* text) {
    char path[600];
    snprintf(path, sizeof(path), "%s/persist.props", s_dir);
    write_text_file(path, text);
}

/* A one-pass format-1 bundle in the scenario's own shader cache, published for target. */
static void write_custom_bundle(const char* target) {
    char dir[600], path[700], value[64];
    snprintf(dir, sizeof(dir), "%s/cache", s_dir);
    mkdir(dir, 0700);
    setenv("THIMSY_SHADER_CACHE", dir, 1);
    snprintf(dir, sizeof(dir), "%s/cache/%s", s_dir, BUNDLE_KEY);
    mkdir(dir, 0700);
    snprintf(path, sizeof(path), "%s/manifest", dir);
    write_text_file(path, "needs es100\npass 0 copy.glsl scale=viewport:1 filter=nearest wrap=clamp\n");
    snprintf(path, sizeof(path), "%s/copy.glsl", dir);
    write_text_file(path, kCopyPass);
    snprintf(path, sizeof(path), "%s/run/sys.thimsy.shader.bundle", s_dir);
    snprintf(value, sizeof(value), "%s:%s", target, BUNDLE_KEY);
    write_text_file(path, value);
}

/* An atomic game: its buffers at w x h on the 640x480 mode the device starts with (no mode set of
 * its own), the atomic cap set. */
static void atomic_game_start(game* g, uint32_t w, uint32_t h) {
    int i;
    memset(g, 0, sizeof(*g));
    g->fd = 10;
    g->w = w;
    g->h = h;
    g->gbm = gbm_create_device(g->fd);
    fk_egl_make_game_current();
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface()); /* the hook learns the display */
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = 32;
        drmIoctl(g->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        drmModeAddFB2(g->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &g->fbs[i], 0);
    }
    drmSetClientCap(g->fd, DRM_CLIENT_CAP_ATOMIC, 1);
}

/* One frame: FB_ID and CRTC_ID on the primary and, with rect (SRC x y w h in pixels, CRTC x y w h),
 * the plane's rectangle as SDL3-style plane scaling sets it. */
static int atomic_flip(game* g, int i, const uint32_t* rect) {
    drmModeAtomicReqPtr req;
    int k, r;
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface());
    req = drmModeAtomicAlloc();
    if (req == NULL) return -ENOMEM;
    drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, g->fbs[i & 1]);
    drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
    for (k = 0; rect != NULL && k < 8; k++)
        drmModeAtomicAddProperty(req, PRIMARY, PROP_SRC_X + (uint32_t)k, k < 4 ? (uint64_t)rect[k] << 16 : (uint64_t)rect[k]);
    r = drmModeAtomicCommit(g->fd, req, EVENT | DRM_MODE_ATOMIC_NONBLOCK, UD);
    drmModeAtomicFree(req);
    return r;
}

/* The overlay with an atomic game. */
static int connect_atomic(overlay* o, game* g, uint32_t w, uint32_t h) {
    ov_listen(o);
    atomic_game_start(g, w, h);
    atomic_flip(g, 1, NULL);
    return ov_accept(o, 3000) && ov_expect(o, "hello 1 ", 1000);
}

static void scenario_two_screens_atomic(void) {
    overlay o;
    game g;
    int i;
    dev_two_screens();
    CHECK(connect_atomic(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    for (i = 0; i < 24; i++) {
        drmModeAtomicReqPtr req = drmModeAtomicAlloc();
        if (i == 6 || i == 12 || i == 18) { /* a new frame just before the other screen's commit */
            ov_send(&o, i == 12 ? "frame 0" : "frame 1");
            sleep_ms(5);
        }
        drmModeAtomicAddProperty(req, 41, PROP_FB_ID, g.fbs[1]);
        drmModeAtomicAddProperty(req, 41, PROP_CRTC_ID, VP1);
        CHECK(drmModeAtomicCommit(g.fd, req, EVENT | DRM_MODE_ATOMIC_NONBLOCK, UD) == 0, "the second screen's commit");
        drmModeAtomicFree(req);
        atomic_flip(&g, 0, NULL);
        sleep_ms(8);
    }
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480), "the menu is on the first screen:\n%s", fk_log());
    CHECK(log_find("atomic", 0, "41.FB_ID=", "31.FB_ID=") < 0, "and in none of the second one's commits:\n%s", fk_log());
    CHECK(log_find("atomic", 0, "30.FB_ID=", "31.FB_ID=") >= 0, "but in the first one's");
    no_violations();
}

static void scenario_primary_refused(void) {
    overlay o;
    game g;
    int i;
    dev_s922x();
    CHECK(connect_atomic(&o, &g, 480, 854) && ov_expect(&o, "path c ", 1000), "connected");
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path d ", 1000), "paused: (d)");
    fk_refuse_plane(PRIMARY, 1);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "path c ", 2000) && strstr(s_got, "not held"), "refused 3 times: (c): '%s'", s_got);
    fk_refuse_plane(PRIMARY, 0);
    for (i = 0; i < 5; i++) { /* the game is let go, or the scenario ends here */
        atomic_flip(&g, i, NULL);
        sleep_ms(16);
    }
    CHECK(ov_expect(&o, "shown", 1000) && fk_log_count("gl-draw") > 0, "the menu is drawn into its frames:\n%s", fk_log());
    ov_send(&o, "hide");
    sleep_ms(50);
    atomic_flip(&g, 0, NULL);
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    no_violations();
}

static void scenario_game_refused(void) {
    overlay o;
    game g;
    uint32_t good;
    int i, refused = 0, mark;
    dev_h700();
    CHECK(connect_atomic(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    ov_send(&o, "frame 0");
    good = g.fbs[0];
    atomic_flip(&g, 0, NULL); /* flipping, so the hook leaves the menu to the game's commits */
    mark = fk_log_lines();
    ov_send(&o, "show");
    g.fbs[0] = 9999; /* no such framebuffer */
    for (i = 0; i < 30; i++) {
        refused += atomic_flip(&g, 0, NULL) != 0;
        sleep_ms(5);
    }
    g.fbs[0] = good;
    CHECK(refused == 30, "the game gets its own error (%d of 30)", refused);
    CHECK(log_find("test", mark, "30.FB_ID=9999", "31.FB_ID=") >= 0, "also with the menu in its commit:\n%s", fk_log());
    for (i = 0; i < 5; i++) {
        atomic_flip(&g, i, NULL);
        sleep_ms(16);
    }
    CHECK(ov_expect(&o, "shown", 1000) && covers(31, 640, 480) && strstr(s_skipped, "path c") == NULL,
          "the menu's plane is still used: '%s'", s_skipped);
    no_violations();
}

static int shows_game(const game* g) {
    const uint32_t fb = fk_plane_fb(PRIMARY);
    return fb == g->fbs[0] || fb == g->fbs[1];
}

/* The size of the buffer the primary shows, 0x0 for none. */
static void shown_size(uint32_t* w, uint32_t* h) {
    *w = *h = 0;
    if (!fk_fb_size(fk_plane_fb(PRIMARY), w, h)) *w = *h = 0;
}

/* The primary's rectangle: SRC (0, 0, sw, sh) and CRTC (cx, cy, cw, ch). */
static int plane_rect_is(uint32_t sw, uint32_t sh, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch) {
    return fk_plane_prop(PRIMARY, "SRC_X") == 0 && fk_plane_prop(PRIMARY, "SRC_Y") == 0 &&
           fk_plane_prop(PRIMARY, "SRC_W") == ((uint64_t)sw << 16) && fk_plane_prop(PRIMARY, "SRC_H") == ((uint64_t)sh << 16) &&
           fk_plane_prop(PRIMARY, "CRTC_X") == cx && fk_plane_prop(PRIMARY, "CRTC_Y") == cy &&
           fk_plane_prop(PRIMARY, "CRTC_W") == cw && fk_plane_prop(PRIMARY, "CRTC_H") == ch;
}

static const char* plane_rect_text(void) {
    static char text[160];
    snprintf(text, sizeof(text), "fb %u SRC (%llu,%llu,%llu,%llu) CRTC (%llu,%llu,%llu,%llu)", fk_plane_fb(PRIMARY),
             (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_X") >> 16), (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_Y") >> 16),
             (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_W") >> 16), (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_H") >> 16),
             (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_X"), (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_Y"),
             (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_W"), (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_H"));
    return text;
}

static void scenario_plane_rect(void) {
    static const uint32_t kRect[8] = {0, 0, 320, 240, 80, 0, 480, 360};
    game g;
    uint32_t w = 0, h = 0;
    int i = 0, n, ok;
    unsetenv("THIMSY_OVERLAY_SOCK"); /* the shader alone */
    write_custom_bundle("surface");
    write_settings(kCustomOn);
    dev_h700();
    atomic_game_start(&g, 320, 240);

    /* (a) The preset draws the plane's scaling: a CRTC-sized buffer, SRC its whole, the game's CRTC. */
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        CHECK(atomic_flip(&g, i++, kRect) == 0, "frame %d is committed", i);
        ok = !shows_game(&g) && fk_plane_fb(PRIMARY) != 0;
        if (!ok) sleep_ms(20);
    }
    shown_size(&w, &h);
    CHECK(ok && w == 480 && h == 360, "the custom preset's scanout buffer is CRTC-sized: %ux%u\n%s", w, h, fk_log());
    CHECK(plane_rect_is(480, 360, 80, 0, 480, 360), "SRC (0,0,480,360) and the game's CRTC: %s", plane_rect_text());

    /* (b) Shader off; the game now sends only FB_ID: its first unshaded frame has its own SRC back. */
    write_settings(kShaderOff);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        ok = shows_game(&g);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "the shader goes off");
    CHECK(plane_rect_is(320, 240, 80, 0, 480, 360), "the first unshaded frame carries the game's rectangle: %s",
          plane_rect_text());
    atomic_flip(&g, i++, NULL);
    CHECK(shows_game(&g) && plane_rect_is(320, 240, 80, 0, 480, 360), "and it stays: %s", plane_rect_text());

    /* (c) The preset again (the hook still knows the rectangle), then a built-in type, FB_ID alone. */
    write_settings(kCustomOn);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        shown_size(&w, &h);
        ok = !shows_game(&g) && w == 480 && h == 360 && plane_rect_is(480, 360, 80, 0, 480, 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "the rewrite again with FB_ID alone: %s", plane_rect_text());
    write_settings(kBuiltinOn);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        shown_size(&w, &h);
        ok = !(w == 480 && h == 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok && w == 320 && h == 240, "a frame at the game's size: %ux%u", w, h);
    CHECK(plane_rect_is(320, 240, 80, 0, 480, 360), "its commit put the game's rectangle back: %s", plane_rect_text());
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        ok = !shows_game(&g) && fk_plane_fb(PRIMARY) != 0;
        if (!ok) sleep_ms(20);
    }
    shown_size(&w, &h);
    CHECK(ok && w == 320 && h == 240 && plane_rect_is(320, 240, 80, 0, 480, 360),
          "shaded at the game's size on the game's rectangle: %ux%u, %s", w, h, plane_rect_text());
    no_violations();
}

static void scenario_no_float(void) {
    overlay o;
    game g;
    write_custom_bundle("surface");
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    write_settings(kCustomOn);
    game_run(&g, EVENT);
    CHECK(ov_expect(&o, "shader no_float_buffers ", 5000), "a preset on Just Games without float colour buffers: '%s'",
          s_got);
    game_stop(&g);
    no_violations();
}

/* ---- PLANE-DISPLAY ------------------------------------------------------------------------------ */

static void scenario_output_filter(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    setenv("THIMSY_OUTPUT", "HDMI-A-1", 1);
    dev_arc_docked(0);
    add_outputs(1);
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 1 && res->connectors[0] == 71,
          "docked: only HDMI-A-1 is listed (%d connectors)", res ? res->count_connectors : -1);
    CHECK(res != NULL && res->count_crtcs == 2 && res->crtcs[0] == CRTC && res->crtcs[1] == VP1,
          "the CRTCs are left as they are (the game's encoder pick and the menu's CRTC index read them)");
    drmModeFreeResources(res);
    CHECK(fk_connector_probes() == 0, "the filter reads the connectors without a probe");
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->connection == DRM_MODE_DISCONNECTED && c->count_modes == 0 && c->encoder_id == 0,
          "the panel's connector reads disconnected, with no modes");
    CHECK(c != NULL && c->count_encoders == 0, "and no encoders");
    drmModeFreeConnector(c);
    c = drmModeGetConnectorCurrent(10, 70);
    CHECK(c != NULL && c->connection == DRM_MODE_DISCONNECTED, "the same without a probe");
    drmModeFreeConnector(c);
    c = drmModeGetConnector(10, 71);
    CHECK(c != NULL && c->connection == DRM_MODE_CONNECTED && c->count_modes == 2 && c->count_encoders == 1 &&
              c->encoder_id != 0,
          "the TV's connector as it is");
    drmModeFreeConnector(c);
    CHECK(fk_connector_probes() == 2, "only the game's own calls probed");
    no_violations();
}

/* Dual-Stack Display (DUAL-PANEL-c2, CU-DUAL-PANEL-9): the session leased both of an RG DS's
 * panels, DSI-1 (connector 70, on CRTC) on top and DSI-2 (72, on VP1) below. */
static void dev_two_panels(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    fk_add_crtc(VP1, 640, 480, 60);
    p = plane(31, 1, 1, 1);
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(41, 1, 1, 1);
    p.possible_crtcs = 2u;
    fk_add_plane(&p);
    fk_add_connector(70, DRM_MODE_CONNECTOR_DSI, 1, 1);
    fk_add_connector_mode(70, 640, 480, 60, 1);
    fk_add_connector(72, DRM_MODE_CONNECTOR_DSI, 2, 1);
    fk_add_connector_mode(72, 640, 480, 60, 1);
    fk_check_viewport(1);
}

static void scenario_stack(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    drmModeModeInfo mode;
    game g;
    uint32_t conn;
    int at;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-2", 1);
    dev_two_panels();
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 1 && res->connectors[0] == 70, "the game sees the top panel's connector alone");
    CHECK(res != NULL && res->count_crtcs == 2, "and both CRTCs");
    drmModeFreeResources(res);
    memset(&mode, 0, sizeof(mode));
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].hdisplay == 640 && c->modes[0].vdisplay == 960,
          "one mode, both panels stacked (%d modes, %ux%u)", c ? c->count_modes : -1, c ? c->modes[0].hdisplay : 0,
          c ? c->modes[0].vdisplay : 0);
    CHECK(c != NULL && c->modes[0].vtotal == 1005 && c->modes[0].vrefresh == 60 && strcmp(c->modes[0].name, "640x960") == 0,
          "its timing keeps the panels' refresh rate (vtotal %u, %u Hz, '%s')", c ? c->modes[0].vtotal : 0,
          c ? c->modes[0].vrefresh : 0, c ? c->modes[0].name : "");
    if (c != NULL) mode = c->modes[0];
    drmModeFreeConnector(c);
    c = drmModeGetConnector(10, 72);
    CHECK(c != NULL && c->connection == DRM_MODE_DISCONNECTED, "the lower panel's connector is hidden");
    drmModeFreeConnector(c);
    /* A later read that lists no modes has no entry for the stacked one (review of #85, round 2: it
     * was written into the read's first mode whatever the read held). */
    fk_connector_no_modes(70, 1);
    c = drmModeGetConnectorCurrent(10, 70);
    CHECK(c != NULL && c->count_modes == 0 && c->modes == NULL, "a read with no modes is left as it is");
    drmModeFreeConnector(c);
    fk_connector_no_modes(70, 0);
    c = drmModeGetConnectorCurrent(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].vdisplay == 960, "and the next read shows the stacked mode again");
    drmModeFreeConnector(c);
    errno = 0;
    CHECK(drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1) == -1 && errno == EOPNOTSUPP && !fk_cap_atomic(),
          "the atomic cap is refused: the stacked view is legacy");

    fk_log_clear();
    game_buffers(&g, 640, 960);
    conn = 70;
    CHECK(drmModeSetCrtc(10, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode) == 0, "the game's mode set of the stacked mode");
    at = log_find("setcrtc", 0, "crtc=40 ", "640x480");
    CHECK(at >= 0 && strstr(fk_log_line(at), " y=") == NULL, "the top panel shows the frame's top half: '%s'", fk_log());
    CHECK(log_find("setcrtc", 0, "crtc=45 ", "640x480 @60 y=480") >= 0, "the lower panel its bottom half: '%s'", fk_log());
    fk_log_clear();
    CHECK(drmModePageFlip(10, CRTC, g.fbs[1], EVENT, UD) == 0, "a flip");
    CHECK(log_find("flip", 0, "crtc=40 ", "flags=0x1") >= 0, "the top flips with the game's event: '%s'", fk_log());
    CHECK(log_find("flip", 0, "crtc=45 ", "flags=0x0 ud=(nil)") >= 0, "the lower one too, with no event: '%s'", fk_log());
    fk_log_clear();
    CHECK(drmModeSetCrtc(10, CRTC, 0, 0, 0, NULL, 0, NULL) == 0, "the game turns its CRTC off");
    CHECK(log_find("setcrtc", 0, "crtc=45 ", "fb=0") >= 0, "and the lower panel's goes off with it: '%s'", fk_log());
    no_violations();
}

/* Stacking needs two panels of one width: a lower panel 480 wide leaves the game the top one, and
 * its atomic cap. caps_first: the game asks for the cap straight after opening the card, before it
 * has read anything (review of #85, round 2: the cap was then refused on THIMSY_OUTPUT_BELOW alone,
 * though the panels never stacked). */
static void stack_mismatch(int caps_first) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-3", 1);
    dev_two_panels();
    fk_add_connector(73, DRM_MODE_CONNECTOR_DSI, 3, 1);
    fk_add_connector_mode(73, 480, 640, 60, 1);
    if (caps_first)
        CHECK(drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1) == 0 && fk_cap_atomic(),
              "the atomic cap is the game's before it has read the device: the panels do not stack");
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 1 && res->connectors[0] == 70, "the game sees the top panel's connector");
    drmModeFreeResources(res);
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].vdisplay == 480, "the top panel's own mode (%ux%u)",
          c ? c->modes[0].hdisplay : 0, c ? c->modes[0].vdisplay : 0);
    drmModeFreeConnector(c);
    CHECK(drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1) == 0 && fk_cap_atomic(), "the atomic cap is the game's again");
    no_violations();
}

static void scenario_stack_mismatch(void) { stack_mismatch(0); }
static void scenario_stack_mismatch_caps(void) { stack_mismatch(1); }

/* Two panels that do stack, and a game that asks for the atomic cap first: the stack is decided at
 * the cap, which is refused, and the game's own reads then show the stacked mode. */
static void scenario_stack_caps_first(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-2", 1);
    dev_two_panels();
    errno = 0;
    CHECK(drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1) == -1 && errno == EOPNOTSUPP && !fk_cap_atomic(),
          "the atomic cap is refused before the game has read the device: its panels stack");
    CHECK(fk_connector_probes() == 0, "decided without a probe: the panels' modes were there");
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 1 && res->connectors[0] == 70, "the game sees the top panel's connector alone");
    drmModeFreeResources(res);
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].hdisplay == 640 && c->modes[0].vdisplay == 960,
          "with the stacked mode (%ux%u)", c ? c->modes[0].hdisplay : 0, c ? c->modes[0].vdisplay : 0);
    drmModeFreeConnector(c);
    no_violations();
}

/* A lower-panel flip the kernel refuses as busy (review of #85, round 2: it was dropped, so a game
 * that then stopped flipping, held at the gate under the Quick Menu, kept its two halves a frame
 * apart). The hook's thread sends the frame again once the game has not flipped for 2 frame
 * periods; a game that goes on flipping, or removes the framebuffer, gets nothing sent again. */
static void scenario_stack_busy(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    drmModeModeInfo mode;
    game g;
    uint32_t conn = 70, third = 0;
    uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
    struct drm_mode_create_dumb cd;
    char fb0[32], fb1[32];
    int i, at;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-2", 1);
    dev_two_panels();
    res = drmModeGetResources(10);
    drmModeFreeResources(res);
    memset(&mode, 0, sizeof(mode));
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].vdisplay == 960, "the stacked mode");
    if (c != NULL && c->count_modes == 1) mode = c->modes[0];
    drmModeFreeConnector(c);
    game_buffers(&g, 640, 960);
    memset(&cd, 0, sizeof(cd)); /* a third buffer, as a game with a longer swap chain has */
    cd.width = 640;
    cd.height = 960;
    cd.bpp = 32;
    drmIoctl(10, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
    handles[0] = cd.handle;
    pitches[0] = cd.pitch;
    drmModeAddFB2(10, 640, 960, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &third, 0);
    snprintf(fb0, sizeof(fb0), "fb=%u ", (unsigned)g.fbs[0]);
    snprintf(fb1, sizeof(fb1), "fb=%u ", (unsigned)g.fbs[1]);
    CHECK(drmModeSetCrtc(10, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode) == 0, "the game's mode set of the stacked mode");
    CHECK(fk_plane_fb(41) == g.fbs[0], "both panels show the first frame");

    /* The game goes on flipping: its next frame goes to both panels, and the refused one is never
     * put back over it. */
    fk_log_clear();
    fk_flip_busy(VP1, 1);
    CHECK(drmModePageFlip(10, CRTC, g.fbs[1], EVENT, UD) == 0, "the game's flip goes through: the refusal is the hook's to deal with");
    CHECK(drmModePageFlip(10, CRTC, g.fbs[0], EVENT, UD) == 0, "the game's next flip");
    sleep_ms(200);
    CHECK(fk_plane_fb(41) == g.fbs[0], "the lower panel keeps the newer frame: '%s'", fk_log());

    /* The game stops after a refused flip: the frame is sent again, and again when that try is
     * refused too, with no event and without touching the top CRTC. */
    fk_log_clear();
    fk_flip_busy(VP1, 2);
    CHECK(drmModePageFlip(10, CRTC, g.fbs[1], EVENT, UD) == 0, "a flip whose lower half is refused");
    for (i = 0; i < 150 && fk_plane_fb(41) != g.fbs[1]; i++) sleep_ms(20);
    CHECK(fk_plane_fb(41) == g.fbs[1], "the lower panel gets the frame once the game has stopped: '%s'", fk_log());
    sleep_ms(200);
    at = log_find("flip", 0, "crtc=45 ", fb1);
    at = at < 0 ? -1 : log_find("flip", at + 1, "crtc=45 ", fb1);
    at = at < 0 ? -1 : log_find("flip", at + 1, "crtc=45 ", fb1);
    CHECK(at >= 0 && strstr(fk_log_line(at), "flags=0x0 ud=(nil)") != NULL, "sent with no event: '%s'", fk_log());
    CHECK(at >= 0 && log_find("flip", at + 1, "crtc=45 ", NULL) < 0, "and not again once it went through: '%s'", fk_log());
    CHECK(fk_log_count("flip") == 4 && log_find("flip", 0, "crtc=40 ", fb1) >= 0,
          "the top CRTC had the game's one flip alone: '%s'", fk_log());

    /* Two flips refused in a row, then the game stops: the frame sent again is the newer one. */
    CHECK(drmModePageFlip(10, CRTC, g.fbs[0], EVENT, UD) == 0 && fk_plane_fb(41) == g.fbs[0], "a flip that reaches both panels");
    fk_flip_busy(VP1, 2);
    CHECK(drmModePageFlip(10, CRTC, g.fbs[1], EVENT, UD) == 0, "a flip whose lower half is refused");
    CHECK(third != 0 && drmModePageFlip(10, CRTC, third, EVENT, UD) == 0, "and the next one's too");
    for (i = 0; i < 150 && fk_plane_fb(41) != third; i++) sleep_ms(20);
    sleep_ms(200);
    CHECK(fk_plane_fb(41) == third, "the lower panel ends on the newer frame: '%s'", fk_log());

    /* The game removes the framebuffer of a refused flip: its id is not sent again (the kernel may
     * give the id to another buffer). */
    fk_log_clear();
    fk_flip_busy(VP1, 1);
    CHECK(drmModePageFlip(10, CRTC, g.fbs[0], EVENT, UD) == 0, "another flip whose lower half is refused");
    CHECK(drmModeRmFB(10, g.fbs[0]) == 0, "the game removes that framebuffer");
    sleep_ms(200);
    at = log_find("rmfb", 0, "fb=", NULL);
    CHECK(at >= 0 && log_find("flip", at, "crtc=45 ", fb0) < 0, "a removed framebuffer is not sent again: '%s'", fk_log());
    no_violations();
}

static void scenario_output_gone(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    setenv("THIMSY_OUTPUT", "HDMI-A-1", 1);
    dev_arc_docked(0);
    add_outputs(0); /* the TV went between the launch and the game's start */
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 2, "an unplugged output hides nothing (%d)", res ? res->count_connectors : -1);
    drmModeFreeResources(res);
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->connection == DRM_MODE_CONNECTED && c->count_modes == 2, "the panel shows: the game lights it");
    drmModeFreeConnector(c);
    no_violations();
}

static void scenario_output_none(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    unsetenv("THIMSY_OUTPUT");
    dev_arc_docked(0);
    add_outputs(1);
    fk_log_clear();
    res = drmModeGetResources(10);
    CHECK(res != NULL && res->count_connectors == 2, "no THIMSY_OUTPUT: every connector");
    drmModeFreeResources(res);
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->connection == DRM_MODE_CONNECTED, "untouched");
    drmModeFreeConnector(c);
    CHECK(fk_log_count("getconnector-current") == 0, "and not even read: '%s'", fk_log());
    no_violations();
}

#define CTM_ONE 0x100000000ull /* 1.0 in S31.32 */

static void scenario_colour(void) {
    game g;
    uint64_t m[9];
    uint16_t lut[3 * 8];
    int i, n, sets, applied;
    /* As DISPLAY-2's Linux Display writes it (display-colour.md "The file for the plane hook"):
     * a cross-channel matrix, Night Light's gains, no dim. */
    write_file("colour",
               "thimsy-colour 1\n"
               "# a comment, and a line of a later version, are skipped\n"
               "matrix 1.000000000 0.000000000 0.000000000 0.000000000 0.750000000 0.000000000 "
               "0.000000000 0.000000000 0.500000000\n"
               "gains 1.000000000 0.600000000 0.200000000\n"
               "dim 1.000000000\n"
               "later 1 2 3\n");
    dev_h700();
    fk_crtc_colour(CRTC, 4);
    add_outputs(1);
    game_start(&g, 640, 480);
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == CTM_ONE && m[4] == 0xc0000000ull && m[8] == 0x80000000ull,
          "with a CTM and a GAMMA_LUT the CTM is the matrix, on the CRTC after the first mode set:\n%s", fk_log());
    n = fk_crtc_gamma(CRTC, lut, 8);
    CHECK(n == 4 && lut[0] == 0 && lut[3] == 21845 && lut[6] == 43690 && lut[9] == 65535 && lut[10] == 39321 &&
              lut[11] == 13107,
          "the gains as a ramp of GAMMA_LUT_SIZE 4 (%d entries: red %u %u %u %u, last green %u blue %u)", n, lut[0],
          lut[3], lut[6], lut[9], lut[10], lut[11]);
    sets = fk_log_count("setprop");
    CHECK(sets == 2 && log_find("setprop", 0, "refused", NULL) < 0, "two property sets, both taken:\n%s", fk_log());
    CHECK(fk_blobs_live() == 0, "the hook's blobs are given back once the CRTC holds them");
    for (i = 0; i < 3; i++) game_flip(&g, i, EVENT);
    {
        drmModeModeInfo mode;
        uint32_t conn = 70;
        memset(&mode, 0, sizeof(mode));
        mode.hdisplay = 640;
        mode.vdisplay = 480;
        mode.vrefresh = 60;
        drmModeSetCrtc(g.fd, CRTC, g.fbs[1], 0, 0, &conn, 1, &mode);
    }
    CHECK(fk_log_count("setprop") == sets, "a later mode set adds nothing");

    /* Made for the TV (the optional `output` line): left alone while the game is on the panel. */
    write_file("colour", "thimsy-colour 1\noutput HDMI-A-1\nmatrix 1 0 0 0 1 0 0 0 1\n");
    sleep_ms(300);
    CHECK(fk_log_count("setprop") == sets && fk_crtc_ctm(CRTC, m), "a file for another output is not applied");

    /* Saturation back to normal during the game: applied again on the hook's thread. An identity
     * matrix clears the CTM; the gains are set again as they were. */
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 0.6 0.2\ndim 1\n");
    for (i = 0, applied = 0; i < 40 && !applied; i++) {
        sleep_ms(25);
        applied = !fk_crtc_ctm(CRTC, m);
    }
    CHECK(applied, "the CTM cleared within a second of the change:\n%s", fk_log());
    sleep_ms(100); /* the GAMMA_LUT's set follows the CTM's */
    n = fk_crtc_gamma(CRTC, lut, 8);
    CHECK(n == 4 && lut[10] == 39321 && lut[11] == 13107, "the gains stay on the GAMMA_LUT (%d)", n);
    sets = fk_log_count("setprop");
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 0.6 0.2\ndim 1\n"); /* the same text */
    sleep_ms(300);
    CHECK(fk_log_count("setprop") == sets, "the same colour is not set twice");

    /* Everything off: the identity everywhere clears both. */
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 1\n");
    for (i = 0, applied = 0; i < 40 && !applied; i++) {
        sleep_ms(25);
        applied = fk_crtc_gamma(CRTC, lut, 8) == 0;
    }
    CHECK(applied && !fk_crtc_ctm(CRTC, m), "the GAMMA_LUT and the CTM cleared:\n%s", fk_log());

    /* A file without the `thimsy-colour 1` header is not read at all. */
    sets = fk_log_count("setprop");
    write_file("colour", "not-a-colour-file\nmatrix 0 0 0 0 0 0 0 0 0\n");
    sleep_ms(300);
    CHECK(fk_log_count("setprop") == sets, "no header: nothing set");
    CHECK(fk_blobs_live() == 0, "no blob left behind");
    no_violations();
}

/* A CRTC with a CTM alone (no GAMMA_LUT_SIZE): the gains and the DC dim go into the CTM too. */
static void scenario_colour_dim(void) {
    game g;
    uint64_t m[9];
    uint16_t lut[3 * 8];
    /* On a CRTC with a CTM and no GAMMA_LUT_SIZE: CTM = diag(gains * dim) x matrix. */
    write_file("colour",
               "thimsy-colour 1\n"
               "matrix 1.000000000 0.000000000 0.000000000 0.000000000 1.000000000 0.000000000 "
               "0.250000000 0.000000000 0.750000000\n"
               "gains 1.000000000 0.500000000 1.000000000\n"
               "dim 0.500000000\n");
    dev_h700();
    fk_crtc_colour(CRTC, 0);
    add_outputs(1);
    game_start(&g, 640, 480);
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x80000000ull && m[4] == 0x40000000ull && m[6] == 0x20000000ull &&
              m[8] == 0x60000000ull && m[1] == 0,
          "each row times its channel's gain and the dim (%llx %llx %llx %llx):\n%s", (unsigned long long)m[0],
          (unsigned long long)m[4], (unsigned long long)m[6], (unsigned long long)m[8], fk_log());
    CHECK(fk_crtc_gamma(CRTC, lut, 8) == 0, "a GAMMA_LUT without a size is not touched");
    CHECK(fk_blobs_live() == 0, "no blob left behind");
    no_violations();
}

/* Docked: the colour file is for the TV the game is on (its `output` line names the connector), and a
 * matrix with negative entries, as Saturation above 1 makes, goes in DRM's sign-magnitude form. */
static void scenario_colour_docked(void) {
    game g;
    uint64_t m[9];
    int sets;
    memset(m, 0, sizeof(m));
    write_file("colour", "thimsy-colour 1\noutput HDMI-A-1\nmatrix 1.5 -0.25 -0.25 0 1 0 0 0 1\ngains 1 1 1\ndim 1\n");
    setenv("THIMSY_OUTPUT", "HDMI-A-1", 1);
    dev_arc_docked(0);
    fk_crtc_colour(CRTC, 0);
    add_outputs(1);
    game_start(&g, 1920, 1080);
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x180000000ull && m[1] == 0x8000000040000000ull && m[2] == m[1] && m[3] == 0 &&
              m[4] == CTM_ONE && m[8] == CTM_ONE,
          "the TV's colour, row by row (%llx %llx %llx %llx):\n%s", (unsigned long long)m[0], (unsigned long long)m[1],
          (unsigned long long)m[2], (unsigned long long)m[3], fk_log());
    sets = fk_log_count("setprop");
    write_file("colour", "thimsy-colour 1\noutput panel\nmatrix 0.5 0 0 0 0.5 0 0 0 0.5\ngains 1 1 1\ndim 1\n");
    sleep_ms(300);
    CHECK(fk_log_count("setprop") == sets, "the panel's file is not the TV's:\n%s", fk_log());
    no_violations();
}

static void scenario_colour_atomic(void) {
    game g;
    drmModeConnectorPtr c;
    drmModeAtomicReqPtr req;
    drmModeModeInfo mode;
    uint32_t mblob = 0;
    uint64_t m[9];
    int r, line;
    write_file("persist.props", "persist.gammaos.refresh.lock=1\npersist.gammaos.refresh.rate=50\n");
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 0.5\n"); /* CTM alone: 0.5 */
    dev_h700();
    fk_crtc_colour(CRTC, 0);
    add_outputs(1);
    drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1); /* the game is an atomic one */
    game_buffers(&g, 640, 480);
    c = drmModeGetConnector(g.fd, 70); /* the game picks the panel's preferred mode */
    CHECK(c != NULL && c->count_modes == 2 && c->modes[0].vrefresh == 60, "the panel's 60 Hz mode");
    if (c == NULL || c->count_modes < 1) return;
    mode = c->modes[0];
    drmModeFreeConnector(c);
    drmModeCreatePropertyBlob(g.fd, &mode, sizeof(mode), &mblob);
    fk_log_clear();
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_ACTIVE, 1);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[0]);
    drmModeAtomicAddProperty(req, 30, FK_PROP_CRTC_ID, CRTC);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    drmModeAtomicFree(req);
    line = log_find("atomic", 0, "40.CTM=", "40.MODE_ID=");
    CHECK(r == 0 && line >= 0, "one modeset commit with the colour and the mode:\n%s", fk_log());
    CHECK(fk_crtc_vrefresh(CRTC) == 50, "Refresh Rate Lock: 50 Hz (%u)", fk_crtc_vrefresh(CRTC));
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x80000000ull, "the CTM with it");
    CHECK(fk_blobs_live() == 2, "the game's mode blob and the hook's locked one stay; the colour's went (%d)",
          fk_blobs_live());
    /* The game's next commit repeats its own MODE_ID with no ALLOW_MODESET. */
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[1]);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_NONBLOCK, NULL);
    drmModeAtomicFree(req);
    CHECK(r == 0 && fk_crtc_vrefresh(CRTC) == 50 && fk_plane_fb(30) == g.fbs[1],
          "the locked mode is named again, so the kernel sees no mode change:\n%s", fk_log());
    CHECK(log_find("atomic", 0, "flags=0x200 ", "40.CTM=") < 0, "the colour only in the first mode set");

    /* A TEST_ONLY commit repeating the game's MODE_ID without ALLOW_MODESET: the locked mode too. */
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[0]);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_TEST_ONLY, NULL);
    drmModeAtomicFree(req);
    CHECK(r == 0, "the game's test of its configuration passes under the locked mode (%d):\n%s", r, fk_log());
    CHECK(fk_plane_fb(30) == g.fbs[1] && fk_crtc_vrefresh(CRTC) == 50, "a test changes nothing");
    CHECK(log_find("test", 0, "40.CTM=", NULL) < 0, "no colour in a test");

    /* One commit refused for a reason of the game's own (here its plane): the error is the game's,
     * the game's own request is not tried, and the swap stays for the next commit. */
    fk_refuse_plane(30, 1);
    fk_log_clear();
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[0]);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_NONBLOCK, NULL);
    drmModeAtomicFree(req);
    CHECK(r == -EINVAL && fk_log_count("atomic") == 1, "refused once, not tried again (%d):\n%s", r, fk_log());
    fk_refuse_plane(30, 0);
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[0]);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_NONBLOCK, NULL);
    drmModeAtomicFree(req);
    CHECK(r == 0 && fk_crtc_vrefresh(CRTC) == 50 && fk_plane_fb(30) == g.fbs[0],
          "the next commit still carries the locked mode (%d):\n%s", r, fk_log());
    CHECK(fk_blobs_live() == 2, "the hook's locked blob is kept (%d)", fk_blobs_live());
    no_violations();
}

static void scenario_refresh_lock(void) {
    game g;
    write_file("persist.props", "persist.gammaos.refresh.lock=1\npersist.gammaos.refresh.rate=50\n");
    dev_h700();
    add_outputs(1);
    game_start(&g, 640, 480);
    CHECK(log_find("setcrtc", 0, "640x480 @50", NULL) >= 0 && fk_crtc_vrefresh(CRTC) == 50,
          "the game's 60 Hz mode set at the panel's 50 Hz mode:\n%s", fk_log());
    CHECK(fk_connector_probes() == 0, "the connector read without a probe");
    game_flip(&g, 1, EVENT);
    {
        drmModeModeInfo mode; /* the game sets its 60 Hz mode again (a video reinit) */
        uint32_t conn = 70;
        memset(&mode, 0, sizeof(mode));
        mode.hdisplay = 640;
        mode.vdisplay = 480;
        mode.vrefresh = 60;
        CHECK(drmModeSetCrtc(g.fd, CRTC, g.fbs[1], 0, 0, &conn, 1, &mode) == 0, "the mode set again");
    }
    CHECK(log_find("setcrtc", 0, "640x480 @60", NULL) < 0, "never the game's 60 Hz:\n%s", fk_log());
    no_violations();
}

/* The connector lists the locked mode and the kernel refuses it: the game's own mode set goes
 * through, so it never sees an error it would not have got, and the lock is not tried again. */
static void scenario_refresh_refused(void) {
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    write_file("persist.props", "persist.gammaos.refresh.lock=1\npersist.gammaos.refresh.rate=50\n");
    dev_h700();
    add_outputs(1);
    fk_refuse_refresh(50);
    game_buffers(&g, 640, 480);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = 60;
    CHECK(drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode) == 0 && fk_crtc_vrefresh(CRTC) == 60,
          "the game's 60 Hz mode:\n%s", fk_log());
    CHECK(log_find("setcrtc", 0, "640x480 @50", NULL) >= 0, "after the locked one was tried:\n%s", fk_log());
    fk_log_clear();
    CHECK(drmModeSetCrtc(g.fd, CRTC, g.fbs[1], 0, 0, &conn, 1, &mode) == 0, "the mode set again");
    CHECK(log_find("setcrtc", 0, "640x480 @50", NULL) < 0, "and the refused mode is not tried again:\n%s", fk_log());
    no_violations();
}

/* The same for an atomic game's modeset commit. */
static void scenario_refresh_refused_atomic(void) {
    game g;
    drmModeConnectorPtr c;
    drmModeAtomicReqPtr req;
    drmModeModeInfo mode;
    uint32_t mblob = 0;
    int r;
    write_file("persist.props", "persist.gammaos.refresh.lock=1\npersist.gammaos.refresh.rate=50\n");
    dev_h700();
    add_outputs(1);
    fk_refuse_refresh(50);
    drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1);
    game_buffers(&g, 640, 480);
    c = drmModeGetConnector(g.fd, 70);
    CHECK(c != NULL && c->count_modes == 2 && c->modes[0].vrefresh == 60, "the panel's 60 Hz mode");
    if (c == NULL || c->count_modes < 1) return;
    mode = c->modes[0];
    drmModeFreeConnector(c);
    drmModeCreatePropertyBlob(g.fd, &mode, sizeof(mode), &mblob);
    fk_log_clear();
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_ACTIVE, 1);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, g.fbs[0]);
    drmModeAtomicAddProperty(req, 30, FK_PROP_CRTC_ID, CRTC);
    r = drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    drmModeAtomicFree(req);
    CHECK(r == 0 && fk_log_count("refused") == 1, "the locked mode refused, then the game's own commit taken (%d):\n%s", r,
          fk_log());
    CHECK(fk_crtc_vrefresh(CRTC) == 60 && fk_plane_fb(30) == g.fbs[0], "at the game's 60 Hz (%u)", fk_crtc_vrefresh(CRTC));
    no_violations();
}

static void scenario_refresh_missing(void) {
    game g;
    /* 75 Hz is not offered: the game's mode stays. */
    write_file("persist.props", "persist.gammaos.refresh.lock=1\npersist.gammaos.refresh.rate=75\n");
    dev_h700();
    add_outputs(1);
    game_start(&g, 640, 480);
    CHECK(log_find("setcrtc", 0, "640x480 @60", NULL) >= 0 && fk_crtc_vrefresh(CRTC) == 60,
          "no 75 Hz mode: 60 Hz as the game asked:\n%s", fk_log());
    no_violations();
}

static void scenario_refresh_off(void) {
    game g;
    write_file("persist.props", "persist.gammaos.refresh.lock=0\npersist.gammaos.refresh.rate=50\n");
    dev_h700();
    add_outputs(1);
    fk_log_clear();
    game_start(&g, 640, 480);
    CHECK(fk_crtc_vrefresh(CRTC) == 60 && fk_log_count("getconnector-current") == 0,
          "the lock off: the rate is not honoured and no connector is read:\n%s", fk_log());
    no_violations();
}

static void scenario_docked(void) {
    overlay o;
    game g;
    int fds[3], i, atomic;
    char line[256];
    setenv("THIMSY_OUTPUT", "HDMI-A-1", 1);
    dev_arc_docked(0);
    add_outputs(1);
    CHECK(connect_game(&o, &g, 1920, 1080), "connected on the TV");
    CHECK(ov_expect(&o, "alloc 0 3 0x34325241 1920 1080 premult 0x800000000000071", 1000),
          "Cluster0 for VP0, at the TV's size: Nano allocates: '%s'", s_got);
    for (i = 0; i < 3; i++) {
        fds[i] = memfd_create("nano-afbc", MFD_CLOEXEC);
        if (fds[i] >= 0 && ftruncate(fds[i], 4096) != 0) fprintf(stderr, "ftruncate: %s\n", strerror(errno));
    }
    snprintf(line, sizeof(line), "buffers 0 3 0x34325241 0x%llx 1920 1080 7680 premult", (unsigned long long)FK_AFBC_MOD);
    ov_send_fds(&o, line, fds, 3);
    for (i = 0; i < 3; i++) close(fds[i]);
    sleep_ms(100);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    atomic = log_find("atomic", 0, "51.CRTC_ID=40", "51.CRTC_W=1920");
    CHECK(atomic >= 0 && strstr(fk_log_line(atomic), "51.zpos=3") && strstr(fk_log_line(atomic), "31.zpos=0"),
          "on Cluster0 above Smart0 on VP0, full TV size: '%s'", atomic >= 0 ? fk_log_line(atomic) : fk_log());
    CHECK(covers(51, 1920, 1080), "over the whole TV:\n%s", fk_log());
    CHECK(fk_plane_crtc(41) == 0, "VP1's primary untouched");
    no_violations();
}

static void scenario_docked_busy(void) {
    overlay o;
    game g;
    dev_arc_docked(1);
    CHECK(connect_game(&o, &g, 1920, 1080), "connected");
    CHECK(ov_expect(&o, "path c ", 1000), "Cluster0 is the panel's now: no plane for VP0, path (c): '%s'", s_got);
    CHECK(strstr(s_skipped, "alloc") == NULL, "no AFBC set asked for: '%s'", s_skipped);
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path ", 1000) && strstr(s_got, "plane 51") == NULL, "never on Cluster0: '%s'", s_got);
    CHECK(fk_plane_crtc(51) == VP1, "Cluster0 stays with VP1");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    sleep_ms(300);
    CHECK(fk_plane_crtc(51) == VP1 && fk_plane_fb(51) == 263 && log_find("atomic", 0, "51.", NULL) < 0 &&
              log_find("test", 0, "51.", NULL) < 0,
          "nor is it taken when the menu shows:\n%s", fk_log());
    no_violations();
}

static void scenario_target(void) {
    overlay o;
    game g;
    write_file("persist.props", "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\n"
                                "persist.gammaos.shader.custom.target=composition\n");
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    CHECK(ov_expect(&o, "target composition", 1000), "the custom preset's target, Apply To's: '%s'", s_got);
    write_file("persist.props", "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\n"
                                "persist.gammaos.shader.custom.target=surface\n");
    CHECK(ov_expect(&o, "target surface", 1500), "and again when it changes: '%s'", s_got);
    no_violations();
}

/* ---- Follow Screen over the game (W40-D12b) ----------------------------------------------------- */

/* The newest sample's seq in a samples map of 16 x 16, and its first pixel. */
static uint32_t sample_seq(const void* map, size_t bytes, uint32_t* first) {
    static uint8_t px[16 * 16 * 4];
    int n = 0;
    uint32_t seq = tp_sample_read(map, bytes, px, sizeof(px), &n);
    if (first) *first = seq ? ((uint32_t)px[0] << 24 | (uint32_t)px[1] << 16 | (uint32_t)px[2] << 8 | px[3]) : 0;
    return seq;
}

static uint32_t wait_seq_above(const void* map, size_t bytes, uint32_t above, int timeout_ms) {
    int waited;
    for (waited = 0; waited < timeout_ms; waited += 10) {
        uint32_t seq = sample_seq(map, bytes, NULL);
        if (seq > above) return seq;
        sleep_ms(10);
    }
    return sample_seq(map, bytes, NULL);
}

static void scenario_follow(void) {
    overlay o;
    game g;
    struct stat st;
    void* map = MAP_FAILED;
    size_t bytes = 0;
    uint32_t seq, first = 0, still;
    int fd = -1;
    dev_h700();
    fk_gl_read_fill(0x11223344u);
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "sample 16 30 1\n");
    CHECK(ov_expect(&o, "samples 16", 1500) && s_got_nfds == 1, "the shared samples, one fd: '%s' (%d fds)", s_got,
          s_got_nfds);
    if (s_got_nfds == 1) {
        fd = dup(s_got_fds[0]);
        CHECK(fstat(fd, &st) == 0 && (size_t)st.st_size == tp_sample_bytes(16), "its size");
        CHECK((fcntl(fd, F_GET_SEALS) & (F_SEAL_SHRINK | F_SEAL_GROW)) == (F_SEAL_SHRINK | F_SEAL_GROW),
              "sealed: the overlay can trust its size");
        bytes = tp_sample_bytes(16);
        map = mmap(NULL, bytes, PROT_READ, MAP_SHARED, fd, 0);
    }
    CHECK(map != MAP_FAILED, "the overlay maps it");
    if (map == MAP_FAILED) {
        game_stop(&g);
        return;
    }
    seq = wait_seq_above(map, bytes, 2, 2000);
    sample_seq(map, bytes, &first);
    CHECK(seq > 2 && first == 0x11223344u, "the game's frame, sampled over and over: seq %u, first pixel %08x",
          (unsigned)seq, (unsigned)first);
    ov_send(&o, "sample 16 30 0\n");
    CHECK(!ov_expect(&o, "samples", 300), "the same size: no new samples line");
    seq = sample_seq(map, bytes, NULL);
    CHECK(wait_seq_above(map, bytes, seq + 1, 2000) > seq + 1, "as shown, still sampling");
    {
        const uint32_t before = sample_seq(map, bytes, NULL);
        const int64_t t = mono_ns();
        uint32_t taken;
        int64_t most;
        sleep_ms(500);
        taken = sample_seq(map, bytes, NULL) - before;
        most = (mono_ns() - t) * 30 / 1000000000LL + 3;
        CHECK((int64_t)taken <= most, "no more than the 30 a second asked for (%u, at most %lld)", (unsigned)taken,
              (long long)most);
    }
    ov_send(&o, "sample off\n");
    sleep_ms(200);
    seq = sample_seq(map, bytes, NULL);
    sleep_ms(400);
    still = sample_seq(map, bytes, NULL);
    CHECK(still == seq, "off: no more samples (%u, then %u)", (unsigned)seq, (unsigned)still);
    ov_send(&o, "sample 16 30 1\n");
    CHECK(wait_seq_above(map, bytes, still, 2000) > still, "on again, in the same map");
    ov_send(&o, "sample 24 30 1\n");
    CHECK(ov_expect(&o, "samples 24", 1500) && s_got_nfds == 1, "a new size, a new map: '%s'", s_got);
    CHECK(s_got_nfds == 1 && fstat(s_got_fds[0], &st) == 0 && (size_t)st.st_size == tp_sample_bytes(24),
          "of the new size");
    game_stop(&g);
    munmap(map, bytes);
    close(fd);
    no_violations();
}

/* The Screenshot tile (parity-09): a shot is answered with one sealed fd at the panel's size, the
 * picture's bytes R, G, B, A in memory as the protocol has them. The readback is the hook's own,
 * between the game's flips and never in one: the shot puts nothing on screen, and the game's next
 * flip passes through as its own, with no readback in it. */
static void scenario_shot(void) {
    overlay o;
    game g;
    struct stat st;
    void* map;
    int mark, rd;
    char want[96];
    dev_h700();
    fk_gl_read_fill(0x11223344u);
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected, the hook's setup done");
    sleep_ms(50);
    game_flip(&g, 1, EVENT);
    mark = fk_log_lines();
    ov_send(&o, "shot 3\n");
    CHECK(ov_expect(&o, "shot 3 640 480 2560", 1500) && s_got_nfds == 1, "the picture, one fd: '%s' (%d fds)", s_got,
          s_got_nfds);
    rd = log_find("gl-read", mark, "640x480", NULL);
    CHECK(rd >= 0, "one readback of the whole frame:\n%s", fk_log());
    CHECK(fk_log_index("flip", mark) < 0 && fk_log_index("atomic", mark) < 0 && fk_log_index("setcrtc", mark) < 0,
          "the shot puts nothing on screen:\n%s", fk_log());
    if (s_got_nfds == 1) {
        const int fd = dup(s_got_fds[0]);
        CHECK(fstat(fd, &st) == 0 && st.st_size == 640 * 480 * 4, "its size: %lld", (long long)st.st_size);
        CHECK((fcntl(fd, F_GET_SEALS) & (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE)) ==
                  (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE),
              "sealed");
        map = mmap(NULL, 640 * 480 * 4, PROT_READ, MAP_SHARED, fd, 0);
        CHECK(map != MAP_FAILED && ((const uint8_t*)map)[0] == 0x11 && ((const uint8_t*)map)[1] == 0x22 &&
                  ((const uint8_t*)map)[2] == 0x33 && ((const uint8_t*)map)[3] == 0x44,
              "the frame's pixels, R, G, B, A in memory");
        if (map != MAP_FAILED) munmap(map, 640 * 480 * 4);
        close(fd);
    }
    mark = fk_log_lines();
    game_flip(&g, 0, EVENT); /* the game flips on, unheld */
    snprintf(want, sizeof(want), "flip crtc=%u fb=%u flags=0x1 ud=%p", CRTC, g.fbs[0], UD);
    CHECK(log_find("flip", mark, want, NULL) >= 0 && fk_log_index("gl-read", mark) < 0,
          "the game's next flip is its own, with no readback in it:\n%s", fk_log());
    ov_send(&o, "shot 4\n");
    CHECK(ov_expect(&o, "shot 4 640 480 2560", 1500) && s_got_nfds == 1, "a second shot: '%s'", s_got);
    /* The game's frames gone (its teardown): nothing is shown, so nothing to take. */
    drmModeRmFB(g.fd, g.fbs[0]);
    drmModeRmFB(g.fd, g.fbs[1]);
    ov_send(&o, "shot 7\n");
    CHECK(ov_expect(&o, "shot 7 fail no-frame", 1500) && s_got_nfds == 0, "no frame, no picture: '%s'", s_got);
    no_violations();
}

/* A game whose plane the display engine scales (SDL3-style plane scaling, an atomic game's own
 * rectangle): the shot is the panel's whole 640x480 picture, as Android's screencap of the display
 * is, not the game's 320x240 buffer. */
static void scenario_shot_scaled(void) {
    static const uint32_t kRect[8] = {0, 0, 320, 240, 80, 0, 480, 360};
    overlay o;
    game g;
    int mark;
    dev_h700();
    fk_gl_read_fill(0x11223344u);
    ov_listen(&o);
    atomic_game_start(&g, 320, 240);
    CHECK(atomic_flip(&g, 0, kRect) == 0, "the first frame is committed");
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "hello 1 ", 1000), "connected");
    CHECK(atomic_flip(&g, 1, kRect) == 0 && plane_rect_is(320, 240, 80, 0, 480, 360),
          "the game's rectangle is on the plane: %s", plane_rect_text());
    mark = fk_log_lines();
    ov_send(&o, "shot 6\n");
    CHECK(ov_expect(&o, "shot 6 640 480 2560", 1500) && s_got_nfds == 1, "the panel's size: '%s' (%d fds)", s_got,
          s_got_nfds);
    CHECK(log_find("gl-read", mark, "640x480", NULL) >= 0 && log_find("gl-draw", mark, NULL, NULL) >= 0,
          "the frame drawn into the panel's picture, then read once:\n%s", fk_log());
    no_violations();
}

/* ---- Running them ----------------------------------------------------------------------------- */


/* ---- The turned copy (ORIENT D4c) --------------------------------------------------------------- */

/* The ARC-D's panel: a 480x640 portrait mode on DSI-1, Esmart0 its primary. */
static void dev_arc_portrait(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 480, 640, 60);
    p = plane(41, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    fk_add_connector(70, DRM_MODE_CONNECTOR_DSI, 1, 1);
    fk_add_connector_mode(70, 480, 640, 60, 1);
}

/* The session's variables for a port whose SDL cannot be replaced, on the ARC-D (its --rotation is 90,
 * which the hook reads as a 270 turn: tests/fixtures/panel_rotation.txt). */
static void turn_env(const char* rotation) {
    unsetenv("THIMSY_OVERLAY_SOCK");
    setenv("THIMSY_TURN_COPY", "1", 1);
    setenv("THIMSY_PANEL_ROTATION", rotation, 1);
}

static int is_game_fb(const game* g, uint32_t fb) { return fb == g->fbs[0] || fb == g->fbs[1]; }

/* Flips (or mode sets) from line from on that showed a hook buffer of w x h: how many, and how many
 * different buffers. */
static int hook_frames(const game* g, int from, uint32_t w, uint32_t h, int* distinct) {
    uint32_t seen[8];
    int n = 0, nseen = 0, i, j;
    for (i = from; i < fk_log_lines(); i++) {
        const char* l = fk_log_line(i);
        unsigned crtc = 0, fb = 0;
        uint32_t fw = 0, fh = 0;
        if (sscanf(l, "flip crtc=%u fb=%u", &crtc, &fb) != 2 && sscanf(l, "setcrtc crtc=%u fb=%u", &crtc, &fb) != 2) continue;
        if (is_game_fb(g, fb) || !fk_fb_size(fb, &fw, &fh) || fw != w || fh != h) continue;
        n++;
        for (j = 0; j < nseen && seen[j] != fb; j++) {
        }
        if (j == nseen && nseen < 8) seen[nseen++] = fb;
    }
    if (distinct) *distinct = nseen;
    return n;
}

static int log_count_with(const char* op, const char* needle) {
    int i, n = 0;
    for (i = 0; i < fk_log_lines(); i++) {
        const char* l = fk_log_line(i);
        if (strncmp(l, op, strlen(op)) == 0 && l[strlen(op)] == ' ' && strstr(l, needle)) n++;
    }
    return n;
}

static void scenario_turn(void) {
    game g;
    drmModeConnectorPtr c;
    drmModeCrtcPtr crtc;
    drmModePropertyBlobPtr b;
    drmModeModeInfo back;
    uint32_t blob = 0;
    int i, distinct = 0, mark;
    char want[96];
    turn_env("90");
    dev_arc_portrait();
    /* The game's view: a landscape panel, with the mode's own refresh. */
    c = drmModeGetConnector(10, 70);
    CHECK(c && c->count_modes == 1 && c->modes[0].hdisplay == 640 && c->modes[0].vdisplay == 480 &&
              c->modes[0].htotal == 640 + 45 && c->modes[0].vtotal == 480 + 160 && c->modes[0].vrefresh == 60 &&
              strcmp(c->modes[0].name, "640x480") == 0,
          "the connector lists the panel's mode turned: %ux%u '%s'", c ? c->modes[0].hdisplay : 0,
          c ? c->modes[0].vdisplay : 0, c ? c->modes[0].name : "");
    crtc = drmModeGetCrtc(10, CRTC);
    CHECK(crtc && crtc->mode.hdisplay == 640 && crtc->mode.vdisplay == 480 && crtc->width == 640 && crtc->height == 480,
          "the CRTC's mode reads landscape too");
    if (crtc) drmModeFreeCrtc(crtc);
    /* An atomic game's MODE_ID blob from that mode holds the real one. */
    if (c && drmModeCreatePropertyBlob(10, &c->modes[0], sizeof(c->modes[0]), &blob) == 0 &&
        (b = drmModeGetPropertyBlob(10, blob)) != NULL) {
        memcpy(&back, b->data, sizeof(back));
        CHECK(b->length == sizeof(back) && back.hdisplay == 480 && back.vdisplay == 640 && strcmp(back.name, "480x640") == 0,
              "the kernel gets the real mode: %ux%u", back.hdisplay, back.vdisplay);
        drmModeFreePropertyBlob(b);
        drmModeDestroyPropertyBlob(10, blob);
    } else {
        CHECK(0, "a mode blob is made");
    }
    if (c) drmModeFreeConnector(c);
    /* The game sets its 640x480 mode with a 640x480 frame: the panel gets its own mode and a turned
     * 480x640 frame. */
    mark = fk_log_lines();
    game_start(&g, 640, 480);
    snprintf(want, sizeof(want), "setcrtc crtc=%u fb=", CRTC);
    i = fk_log_index("setcrtc", mark);
    CHECK(i >= 0 && strstr(fk_log_line(i), " 480x640 @60") != NULL, "the mode set names the real mode: '%s'",
          i >= 0 ? fk_log_line(i) : fk_log());
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 1, "the first frame goes out turned:\n%s", fk_log());
    mark = fk_log_lines();
    for (i = 0; i < 6; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, &distinct) == 6 && distinct == 3,
          "every flip shows one of three turned buffers (%d distinct):\n%s", distinct, fk_log());
    CHECK(log_count_with("addfb", " 480x640") == 3, "three turned buffers, made once:\n%s", fk_log());
    /* The game's teardown frees the turn's buffers with the rest. */
    drmModeRmFB(g.fd, g.fbs[0]);
    drmModeRmFB(g.fd, g.fbs[1]);
    gbm_device_destroy(g.gbm);
    eglTerminate(fk_egl_display());
    CHECK(fk_gbm_live_bos() == 0, "the turn's buffers were freed before the device");
    no_violations();
}

/* A shader on a turned game: the shader draws the landscape frame unturned, and the turn comes after. */
static void scenario_turn_shaded(void) {
    game g;
    int i, mark;
    write_file("persist.props", "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=crt-simple\n");
    turn_env("90");
    dev_arc_portrait();
    game_start(&g, 640, 480);
    mark = fk_log_lines();
    for (i = 0; i < 100 && log_count_with("addfb", " 640x480") < 2 + 3; i++) {
        game_flip(&g, i, EVENT);
        sleep_ms(20);
    }
    for (i = 0; i < 4; i++) game_flip(&g, i, EVENT);
    CHECK(log_count_with("addfb", " 640x480") == 2 + 3, "the shader's three buffers at the game's landscape size:\n%s",
          fk_log());
    CHECK(hook_frames(&g, mark, 480, 640, NULL) >= 4, "its frames go out turned:\n%s", fk_log());
    CHECK(hook_frames(&g, mark, 640, 480, NULL) == 0, "never the shader's own landscape buffer");
    no_violations();
}

/* Parity item 20's live turn on a program that took no turn at launch (a config program, ScummVM, on
 * the ARC-D): `turn <delta>` (the session's counter-clockwise degrees) starts the hook's fitted copy
 * into panel-sized buffers and `turn 0` stops it; `rotation <deg>` is what thimsy_plane_rotation
 * answers Thimsy's SDL, and a line that is no quarter turn changes nothing; Thimsy's SDL's
 * thimsy_plane_turn_copy starts and stops the same copy. */
static void scenario_turn_live(void) {
    overlay o;
    game g;
    int i, mark, distinct = 0;
    unsetenv("THIMSY_TURN_COPY");
    setenv("THIMSY_PANEL_ROTATION", "90", 1);
    dev_arc_portrait();
    CHECK(connect_game(&o, &g, 480, 640), "the hook connects");
    CHECK(thimsy_plane_rotation() == -1, "no live rotation before the overlay sends one (%d)", thimsy_plane_rotation());
    mark = fk_log_lines();
    for (i = 0; i < 3; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 0, "launched unturned: the game's own frames go out:\n%s", fk_log());
    ov_send(&o, "turn 270");
    sleep_ms(300);
    mark = fk_log_lines();
    for (i = 0; i < 6; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, &distinct) == 6 && distinct == 3,
          "turn 270: every flip shows one of three panel-sized copies (%d distinct):\n%s", distinct, fk_log());
    ov_send(&o, "shot 9\n");
    CHECK(ov_expect(&o, "shot 9 640 480 2560", 1500) && s_got_nfds == 1,
          "a screenshot takes the live turn back too: '%s' (%d fds)", s_got, s_got_nfds);
    ov_send(&o, "turn 0");
    sleep_ms(300);
    mark = fk_log_lines();
    for (i = 0; i < 3; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 0, "turn 0: the copy is off again:\n%s", fk_log());
    ov_send(&o, "rotation 270");
    sleep_ms(300);
    CHECK(thimsy_plane_rotation() == 270, "rotation 270 for Thimsy's SDL (%d)", thimsy_plane_rotation());
    ov_send(&o, "rotation 45");
    sleep_ms(300);
    CHECK(thimsy_plane_rotation() == 270, "no quarter turn: kept (%d)", thimsy_plane_rotation());
    thimsy_plane_turn_copy(90);
    mark = fk_log_lines();
    for (i = 0; i < 3; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 3, "SDL's turn_copy: the copy runs:\n%s", fk_log());
    thimsy_plane_turn_copy(0);
    mark = fk_log_lines();
    for (i = 0; i < 3; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 0, "turn_copy 0: off:\n%s", fk_log());
    no_violations();
}

/* The live turn on an atomic game whose plane scales its frame, under a custom shader, turned from the
 * Quick Menu: the turned copy is the size of the mode, not of the game's buffer, and it goes on screen
 * with a rectangle of its own, also when the hook shows it itself with the game paused. */
static void scenario_turn_live_geometry(void) {
    static const uint32_t kRect[8] = {0, 0, 640, 480, 80, 60, 480, 360};
    overlay o;
    game g;
    char changed[512];
    uint32_t w = 0, h = 0;
    int i = 0, n, ok;
    write_custom_bundle("surface");
    write_settings(kCustomOn);
    dev_h700();
    ov_listen(&o);
    atomic_game_start(&g, 640, 480);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, kRect);
        ok = !shows_game(&g) && plane_rect_is(480, 360, 80, 60, 480, 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "the preset draws the plane's scaling: %s", plane_rect_text());
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "path a", 1000), "the overlay's link: '%s'", s_got);

    ov_send(&o, "pause on");
    ov_send(&o, "turn 270");
    sleep_ms(200);
    snprintf(changed, sizeof(changed), "%spersist.gammaos.shader.changed=1\n", kCustomOn);
    write_settings(changed);
    for (n = 0, ok = 0; n < 75 && !ok; n++) {
        ok = plane_rect_is(640, 480, 0, 0, 640, 480);
        if (n % 20 == 0) ov_send(&o, "heartbeat");
        if (!ok) sleep_ms(20);
    }
    shown_size(&w, &h);
    CHECK(ok && !shows_game(&g) && w == 640 && h == 480, "paused: the turned frame over the whole mode: %ux%u, %s", w, h,
          plane_rect_text());

    ov_send(&o, "pause off");
    sleep_ms(200);
    atomic_flip(&g, i++, NULL);
    shown_size(&w, &h);
    CHECK(!shows_game(&g) && w == 640 && h == 480 && plane_rect_is(640, 480, 0, 0, 640, 480),
          "the game's own flips the same: %ux%u, %s", w, h, plane_rect_text());

    ov_send(&o, "turn 0");
    sleep_ms(200);
    for (n = 0, ok = 0; n < 50 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        shown_size(&w, &h);
        ok = !shows_game(&g) && w == 480 && h == 360 && plane_rect_is(480, 360, 80, 60, 480, 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "turn 0: the preset's own rectangle again: %ux%u, %s", w, h, plane_rect_text());
    no_violations();
}

/* A game whose plane scales a small frame (no shader): turned, it fills the mode as far as its shape
 * allows, not a corner the size of its buffer. */
static void scenario_turn_live_scaled(void) {
    static const uint32_t kRect[8] = {0, 0, 320, 240, 80, 60, 480, 360};
    overlay o;
    game g;
    uint32_t w = 0, h = 0;
    int i = 0, n;
    dev_h700();
    ov_listen(&o);
    atomic_game_start(&g, 320, 240);
    for (n = 0; n < 3; n++) atomic_flip(&g, i++, kRect);
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "path a", 1000), "the overlay's link: '%s'", s_got);
    CHECK(shows_game(&g) && plane_rect_is(320, 240, 80, 60, 480, 360), "unturned: %s", plane_rect_text());
    ov_send(&o, "turn 90");
    sleep_ms(200);
    atomic_flip(&g, i++, NULL);
    shown_size(&w, &h);
    CHECK(!shows_game(&g) && w == 640 && h == 480 && plane_rect_is(640, 480, 0, 0, 640, 480),
          "turned: a buffer of the mode's size over the whole panel: %ux%u, %s", w, h, plane_rect_text());
    ov_send(&o, "turn 0");
    sleep_ms(200);
    atomic_flip(&g, i++, NULL);
    CHECK(shows_game(&g) && plane_rect_is(320, 240, 80, 60, 480, 360), "turn 0: the game's frame and rectangle: %s",
          plane_rect_text());
    no_violations();
}

/* A hook port (its frames at the swapped landscape mode) whose live delta cancels its launch turn:
 * the copy keeps running, the landscape frame fitted into the portrait panel, never passed through
 * sideways. */
static void scenario_turn_live_port(void) {
    overlay o;
    game g;
    int i, mark, own = 0;
    turn_env("90");
    dev_arc_portrait();
    CHECK(connect_game(&o, &g, 640, 480), "the hook connects");
    ov_send(&o, "turn 270"); /* 90 clockwise on top of the launch's 270: a whole turn */
    sleep_ms(300);
    mark = fk_log_lines();
    for (i = 0; i < 4; i++) game_flip(&g, i, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 4, "the fitted copy still goes out:\n%s", fk_log());
    for (i = mark; i < fk_log_lines(); i++) {
        unsigned crtc = 0, fb = 0;
        if (sscanf(fk_log_line(i), "flip crtc=%u fb=%u", &crtc, &fb) == 2 && is_game_fb(&g, fb)) own++;
    }
    CHECK(own == 0, "never the game's landscape frame (%d flips of it):\n%s", own, fk_log());
    no_violations();
}

/* THIMSY_TURN_COPY on a landscape panel changes nothing: the view and every flip pass through. */
static void scenario_turn_landscape(void) {
    game g;
    drmModeConnectorPtr c;
    int mark;
    char want[128];
    turn_env("0");
    dev_h700();
    add_outputs(0);
    c = drmModeGetConnector(10, 70);
    CHECK(c && c->modes[0].hdisplay == 640 && c->modes[0].vdisplay == 480 && strcmp(c->modes[0].name, "640x480") == 0,
          "the mode reads as it is");
    if (c) drmModeFreeConnector(c);
    game_start(&g, 640, 480);
    mark = fk_log_lines();
    game_flip(&g, 0, EVENT);
    snprintf(want, sizeof(want), "flip crtc=%u fb=%u flags=0x1 ud=%p", CRTC, g.fbs[0], UD);
    CHECK(log_find("flip", mark, want, NULL) >= 0, "the game's flip passes through:\n%s", fk_log());
    CHECK(log_count_with("addfb", " 480x640") == 0, "no turned buffers");
    no_violations();
}

/* The Screenshot tile on a turned panel (parity-09): the ARC-D's 480x640 panel shows the game's
 * 640x480 frame turned; the shot draws that turned copy turned back, after the turn's own draw for
 * the frame, so the picture comes back upright at the game's 640x480. */
static void scenario_shot_turned(void) {
    overlay o;
    game g;
    int mark, shown, turn_draw, shot_draw, rd;
    turn_env("90");
    dev_arc_portrait();
    fk_gl_read_fill(0x11223344u);
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    mark = fk_log_lines();
    game_flip(&g, 1, EVENT);
    CHECK(hook_frames(&g, mark, 480, 640, NULL) == 1, "the frame goes out turned:\n%s", fk_log());
    shown = fk_log_index("flip", mark);
    turn_draw = fk_log_index("gl-draw", mark);
    ov_send(&o, "shot 5\n");
    CHECK(ov_expect(&o, "shot 5 640 480 2560", 1500) && s_got_nfds == 1,
          "the panel-shaped 480x640 copy comes back as the game's upright 640x480: '%s' (%d fds)", s_got, s_got_nfds);
    rd = log_find("gl-read", mark, "640x480", NULL);
    shot_draw = shown >= 0 ? fk_log_index("gl-draw", shown) : -1;
    CHECK(turn_draw >= 0 && shown > turn_draw && shot_draw > shown && rd > shot_draw,
          "the turn's draw, its flip, then the shot's draw and its one readback (%d %d %d %d):\n%s", turn_draw, shown,
          shot_draw, rd, fk_log());
    no_violations();
}

/* The turned copy keeps a Dual-Stack Display game on the top panel at a half turn too: the frame
 * shown is then the hook's copy at one panel's size, which the lower CRTC cannot show the rest of
 * (CU-DUAL-PANEL-9; review of #85, where only a quarter turn was held back and a stacked game on a
 * panel mounted upside down showed unturned). */
static void scenario_stack_turned(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-2", 1);
    turn_env("180");
    dev_two_panels();
    res = drmModeGetResources(10);
    drmModeFreeResources(res);
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].hdisplay == 640 && c->modes[0].vdisplay == 480,
          "the top panel's own mode under a half turn (%ux%u)", c ? c->modes[0].hdisplay : 0, c ? c->modes[0].vdisplay : 0);
    drmModeFreeConnector(c);
    CHECK(drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1) == 0, "the atomic cap is the game's: not stacked");
    no_violations();
}

/* A stacked game's colour goes on both CRTCs, at its mode set and when the file changes during the
 * game (review of #85: the lower panel kept whatever the last client left on it). Both CRTCs have
 * a CTM alone, so the DC dim reads in the CTM's first entry. */
static void scenario_stack_colour(void) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    drmModeModeInfo mode;
    game g;
    uint32_t conn = 70;
    uint64_t m[9];
    int i, applied, sets;
    setenv("THIMSY_OUTPUT", "DSI-1", 1);
    setenv("THIMSY_OUTPUT_BELOW", "DSI-2", 1);
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 0.5\n");
    dev_two_panels();
    fk_crtc_colour(CRTC, 0);
    fk_crtc_colour(VP1, 0);
    res = drmModeGetResources(10);
    drmModeFreeResources(res);
    memset(&mode, 0, sizeof(mode));
    memset(m, 0, sizeof(m));
    c = drmModeGetConnector(10, 70);
    CHECK(c != NULL && c->count_modes == 1 && c->modes[0].vdisplay == 960, "the stacked mode");
    if (c != NULL && c->count_modes == 1) mode = c->modes[0];
    drmModeFreeConnector(c);
    game_buffers(&g, 640, 960);
    CHECK(drmModeSetCrtc(10, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode) == 0, "the game's mode set of the stacked mode");
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x80000000ull, "the top CRTC has the colour (%llx):\n%s",
          (unsigned long long)m[0], fk_log());
    memset(m, 0, sizeof(m));
    CHECK(fk_crtc_ctm(VP1, m) && m[0] == 0x80000000ull && m[4] == 0x80000000ull && m[8] == 0x80000000ull,
          "and the lower CRTC the same (%llx):\n%s", (unsigned long long)m[0], fk_log());
    sets = fk_log_count("setprop");
    CHECK(drmModeSetCrtc(10, CRTC, g.fbs[1], 0, 0, &conn, 1, &mode) == 0, "a later mode set");
    CHECK(fk_log_count("setprop") == sets, "sets no colour again");

    /* The DC dim moves during the game: both panels follow. The hook's thread started at the mode
     * set; it has its watch on the file's folder a moment later. */
    sleep_ms(300);
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 0.25\n");
    for (i = 0, applied = 0; i < 40 && !applied; i++) {
        sleep_ms(25);
        memset(m, 0, sizeof(m));
        applied = fk_crtc_ctm(VP1, m) && m[0] == 0x40000000ull;
    }
    CHECK(applied, "the lower CRTC follows the file within a second (%llx):\n%s", (unsigned long long)m[0], fk_log());
    memset(m, 0, sizeof(m));
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x40000000ull, "with the top one (%llx)", (unsigned long long)m[0]);
    CHECK(fk_blobs_live() == 0, "no blob left behind");
    no_violations();
}

/* ---- The CPU Quick Menu (rescue.sock, W40-D13b) ----------------------------------------------- */

/* thimsy-rescue's side of a link: the hook's hello at the mode's size, then its two buffers for the
 * rescue's alloc. */
static int rescue_connect(overlay* r, uint32_t w, uint32_t h) {
    char want[64];
    if (!ov_accept(r, 3000)) return 0;
    snprintf(want, sizeof(want), "hello %u %u 0", w, h);
    if (!ov_expect(r, want, 1000)) return 0;
    ov_send(r, "alloc");
    snprintf(want, sizeof(want), "buffers %u %u %u", w, h, w * 4);
    return ov_expect(r, want, 1000) && s_got_nfds == 2;
}

/* The fb of the nth framebuffer added whose log line holds needle (from the log's start); 0 none. */
static uint32_t added_fb(const char* needle, int nth) {
    int i, k = 0;
    for (i = 0; i < fk_log_lines(); i++) {
        const char* l = fk_log_line(i);
        unsigned v = 0;
        if (strncmp(l, "addfb ", 6) != 0 || strstr(l, needle) == NULL) continue;
        if (k++ == nth && sscanf(l, "addfb fb=%u", &v) == 1) return v;
    }
    return 0;
}

/* H700, path (a): the overlay's menu is up and paused when the overlay stops answering. The CPU
 * menu takes the plane, the gate holds through the overlay's silence and its death, and Resume
 * gives the game back. */
static void scenario_rescue_a(void) {
    overlay o, r;
    game g;
    uint32_t fb0, fb1;
    int f, mark;
    dev_h700();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "the overlay connects");
    CHECK(rescue_connect(&r, 640, 480), "the rescue: hello at the mode's size, then two buffers: '%s' (%d fds)", s_got,
          s_got_nfds);
    fb0 = added_fb("fmt=XB24", 0);
    fb1 = added_fb("fmt=XB24", 1);
    CHECK(fb0 && fb1 && added_fb("fmt=XB24", 2) == 0, "two linear XBGR8888 framebuffers:\n%s", fk_log());
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "the overlay's menu is up");
    sleep_ms(900); /* the overlay is silent: thimsy-rescue's watchdog shows its menu */
    f = frames(&g);
    mark = fk_log_lines();
    ov_send(&r, "frame 0");
    ov_send(&r, "show");
    CHECK(ov_expect(&r, "presented 0", 1000), "presented 0");
    CHECK(fk_plane_fb(31) == fb0 && log_find("atomic", mark, "flags=0x0 ", "31.FB_ID=") >= 0,
          "the CPU menu's buffer on the plane by a solo commit:\n%s", fk_log());
    CHECK(log_find("test", mark, "31.FB_ID=", NULL) >= 0, "tested first: another format on the plane");
    sleep_ms(1800);
    CHECK(frames(&g) <= f + 1 && fk_plane_fb(31) == fb0,
          "2.7 s without the overlay's heartbeat: the CPU menu stays up, the game held (%d -> %d)", f, frames(&g));
    ov_send(&r, "frame 1");
    CHECK(ov_expect(&r, "presented 1", 1000) && fk_plane_fb(31) == fb1, "the next frame");
    close(o.fd); /* the stage stops the hung overlay */
    o.fd = -1;
    sleep_ms(150);
    CHECK(fk_plane_fb(31) == fb1 && frames(&g) <= f + 1, "the overlay's loss leaves the CPU menu up");
    ov_send(&r, "hide");
    sleep_ms(250);
    CHECK(frames(&g) > f + 2, "Resume: the game goes (%d -> %d)", f, frames(&g));
    CHECK(fk_plane_fb(31) == 0, "the CPU menu's buffer comes down");
    game_stop(&g);
    no_violations();
}

/* S922X, path (d): the CPU menu's frame replaces the game's on the primary (XBGR8888 is its own
 * opaque frame), and at Resume the game's frame goes back before the game moves. */
static void scenario_rescue_d(void) {
    overlay o, r;
    game g;
    uint32_t fb0;
    int mark, put_back, swap;
    char want[48], fbg0[32], fbg1[32];
    dev_s922x();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    CHECK(connect_game(&o, &g, 480, 854) && ov_expect(&o, "path c ", 1000), "the overlay connects: (c)");
    CHECK(rescue_connect(&r, 480, 854), "the rescue's buffers: '%s'", s_got);
    fb0 = added_fb("fmt=XB24", 0);
    game_run(&g, EVENT);
    sleep_ms(50);
    mark = fk_log_lines();
    ov_send(&r, "frame 0");
    ov_send(&r, "show");
    CHECK(ov_expect(&r, "presented 0", 1000), "presented 0");
    snprintf(want, sizeof(want), "30.FB_ID=%u ", fb0);
    CHECK(log_find("atomic", mark, "flags=0x0 ", want) >= 0, "the CPU menu's own framebuffer on the primary:\n%s",
          fk_log());
    CHECK(log_find("addfb", mark, "fmt=XR24", NULL) < 0, "no second, opaque framebuffer for it");
    sleep_ms(50);
    mark = fk_log_lines();
    ov_send(&r, "hide");
    sleep_ms(200);
    snprintf(fbg0, sizeof(fbg0), "30.FB_ID=%u ", g.fbs[0]);
    snprintf(fbg1, sizeof(fbg1), "30.FB_ID=%u ", g.fbs[1]);
    put_back = log_find("atomic", mark, "flags=0x0 ", "30.FB_ID=");
    CHECK(put_back >= 0 && (strstr(fk_log_line(put_back), fbg0) || strstr(fk_log_line(put_back), fbg1)),
          "the game's own frame goes back: '%s'", put_back >= 0 ? fk_log_line(put_back) : "");
    swap = fk_log_index("swap", mark);
    CHECK(swap > put_back, "the game moves only after the put-back (put-back %d, swap %d)", put_back, swap);
    game_stop(&g);
    no_violations();
}

/* No overlay at all (the stage stopped it): the CPU menu alone; then a new mode while it is hidden
 * starts the link again at the new size, and the old buffers are freed. */
static void scenario_rescue_modeset(void) {
    overlay r;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70, fb0, fb1;
    char line[128], rm[32];
    int fds[4], nfds, n, f, i;
    dev_h700();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    game_start(&g, 640, 480);
    game_flip(&g, 1, EVENT);
    CHECK(rescue_connect(&r, 640, 480), "the rescue connects without an overlay: '%s'", s_got);
    fb0 = added_fb("fmt=XB24", 0);
    fb1 = added_fb("fmt=XB24", 1);
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&r, "frame 0");
    ov_send(&r, "show");
    CHECK(ov_expect(&r, "presented 0", 1000) && fk_plane_fb(31) == fb0, "the CPU menu up:\n%s", fk_log());
    sleep_ms(50);
    f = frames(&g);
    sleep_ms(150);
    CHECK(frames(&g) <= f + 1, "the game held");
    ov_send(&r, "hide");
    sleep_ms(200);
    CHECK(frames(&g) > f + 2 && fk_plane_fb(31) == 0, "Resume");
    game_stop(&g);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    for (i = 0; i < 40 && (n = ov_recv(&r, line, sizeof(line), fds, &nfds, 50)) != 0; i++) {
    }
    CHECK(i < 40, "the hook hangs the link up at the new mode");
    close(r.fd);
    r.fd = -1;
    CHECK(rescue_connect(&r, 800, 600), "and connects again with a hello at 800x600: '%s'", s_got);
    snprintf(rm, sizeof(rm), "fb=%u", fb0);
    CHECK(log_find("rmfb", 0, rm, NULL) >= 0, "the old buffers are freed");
    snprintf(rm, sizeof(rm), "fb=%u", fb1);
    CHECK(log_find("rmfb", 0, rm, NULL) >= 0, "both of them");
    no_violations();
}

static void scenario_rescue_no_memory(void) {
    overlay r;
    game g;
    char line[128];
    int fds[4], nfds, i, n = -1;
    dev_h700();
    fk_refuse_dumb(2, 1);
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    game_start(&g, 640, 480);
    game_flip(&g, 1, EVENT);
    CHECK(ov_accept(&r, 3000) && ov_expect(&r, "hello 640 480 0", 1000), "the rescue's link");
    ov_send(&r, "alloc");
    for (i = 0; i < 40 && (n = ov_recv(&r, line, sizeof(line), fds, &nfds, 50)) != 0; i++) {
    }
    CHECK(n == 0 && fk_log_count("no-dumb") == 1, "no memory: the hook starts the link again");
    close(r.fd);
    r.fd = -1;
    CHECK(rescue_connect(&r, 640, 480), "and the buffers are made: '%s'", s_got);
    no_violations();
}

/* A Vulkan game (atomic, no EGL display) gives its atomic cap back when its window goes, as SDL does
 * for it: the menu's buffers are freed, and over the OpenGL ES window made next the menu comes up
 * with a cap and buffers of its own. */
static void scenario_vulkan_gone(void) {
    overlay o, r;
    game v, g;
    drmModeConnectorPtr c;
    drmModeAtomicReqPtr req;
    drmModeModeInfo mode;
    uint32_t mblob = 0, fb0;
    char rm[32];
    int mark;
    dev_h700();
    add_outputs(1);
    ov_listen(&o); /* its connection finds the CRTC of a game that only commits; the CPU menu waits for that */
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    drmSetClientCap(10, DRM_CLIENT_CAP_ATOMIC, 1);
    game_buffers(&v, 640, 480);
    c = drmModeGetConnector(v.fd, 70);
    CHECK(c != NULL && c->count_modes > 0, "the panel's modes");
    if (c == NULL || c->count_modes < 1) return;
    mode = c->modes[0];
    drmModeFreeConnector(c);
    drmModeCreatePropertyBlob(v.fd, &mode, sizeof(mode), &mblob);
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_MODE_ID, mblob);
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_ACTIVE, 1);
    drmModeAtomicAddProperty(req, 30, FK_PROP_FB_ID, v.fbs[0]);
    drmModeAtomicAddProperty(req, 30, FK_PROP_CRTC_ID, CRTC);
    CHECK(drmModeAtomicCommit(v.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL) == 0, "the Vulkan game's mode set");
    drmModeAtomicFree(req);
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "hello 1 ", 1000), "the overlay connects");
    CHECK(rescue_connect(&r, mode.hdisplay, mode.vdisplay), "the menu's buffers over it: '%s'\n%s", s_got, fk_log());
    fb0 = added_fb("fmt=XB24", 0);
    mark = fk_log_lines();
    drmSetClientCap(v.fd, DRM_CLIENT_CAP_ATOMIC, 0);
    snprintf(rm, sizeof(rm), "fb=%u", fb0);
    CHECK(fb0 != 0 && log_find("rmfb", mark, rm, NULL) >= 0 && log_find("destroy-dumb", mark, NULL, NULL) >= 0,
          "freed when the cap goes back:\n%s", fk_log());
    close(r.fd);
    r.fd = -1;
    mark = fk_log_lines();
    game_start(&g, 640, 480);
    game_flip(&g, 1, EVENT);
    CHECK(rescue_connect(&r, 640, 480), "an OpenGL ES window next: '%s'", s_got);
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&r, "frame 0");
    ov_send(&r, "show");
    CHECK(ov_expect(&r, "presented 0", 1000), "the menu comes up over it:\n%s", fk_log());
    CHECK(log_find("cap", mark, "atomic", NULL) >= 0, "with the atomic cap asked for again:\n%s", fk_log());
    ov_send(&r, "hide");
    sleep_ms(100);
    game_stop(&g);
    no_violations();
}

/* The overlay and the CPU menu both connected, as the stage starts them. A new mode while the
 * overlay's menu is up still gives the overlay buffers at the new size: the CPU menu's own look at
 * the mode (tp_menu_mode_changed_locked) comes first and must not be the only one to see the change. */
static void scenario_rescue_overlay_modeset(void) {
    overlay o, r;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    dev_h700();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "the overlay connects");
    CHECK(rescue_connect(&r, 640, 480), "the rescue connects: '%s'", s_got);
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    game_stop(&g);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 800 600 3200 ", 1000),
          "the overlay's new buffers at the new size, with the CPU menu connected: '%s'", s_got);
    no_violations();
}

/* The same with the menu hidden: the new mode is found at the next summon (the first one here, so
 * the planes' probe reads the mode before the summon's own look). */
static void scenario_rescue_overlay_modeset_hidden(void) {
    overlay o, r;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    dev_h700();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "the overlay connects");
    CHECK(rescue_connect(&r, 640, 480), "the rescue connects: '%s'", s_got);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 800 600 3200 ", 1000),
          "the summon after a mode set while hidden: new buffers at the new size: '%s'", s_got);
    ov_send(&o, "pause off");
    no_violations();
}

typedef struct {
    const char* name;
    void (*run)(void);
} scenario;

/* DUAL-1: the preloaded hook's open() gives the game a copy of its display lease for the card, and
 * leaves every other open alone; thimsy_plane_open_card is the same for the hook's linked users. */
int thimsy_plane_open_card(const char* path, int flags);
int __open_2(const char* path, int flags);
int __open64_2(const char* path, int flags);
static int same_file(int a, int b);
static void scenario_lease_open(void) {
    char lease_path[700], other[700];
    struct stat a, b;
    int lease, fd, fd2;
    snprintf(lease_path, sizeof(lease_path), "%s/lease", s_dir);
    snprintf(other, sizeof(other), "%s/other", s_dir);
    lease = open(lease_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    CHECK(lease >= 0, "a stand-in for the lease");
    /* No lease: the card is opened as ever (here it is absent, so ENOENT from the real open). */
    unsetenv("THIMSY_DRM_LEASE_FD");
    errno = 0;
    fd = thimsy_plane_open_card("/dev/dri/card0", O_RDWR);
    CHECK(fd == -1 && errno == ENOENT, "no lease: the caller opens the card itself");
    {
        char var[16];
        snprintf(var, sizeof(var), "%d", lease);
        setenv("THIMSY_DRM_LEASE_FD", var, 1);
    }
    fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0 && fd != lease, "open gives a copy of the lease");
    CHECK(fstat(fd, &a) == 0 && fstat(lease, &b) == 0 && a.st_ino == b.st_ino && a.st_dev == b.st_dev,
          "the copy is the lease");
    CHECK((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0, "O_CLOEXEC is kept");
    close(fd);
    CHECK(fcntl(lease, F_GETFD) != -1, "closing the copy leaves the lease open");
    fd = openat(AT_FDCWD, "/dev/dri/card0", O_RDWR);
    CHECK(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC) == 0, "openat, without O_CLOEXEC");
    close(fd);
    fd = open64("/dev/dri/card0", O_RDWR);
    fd2 = thimsy_plane_open_card("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0 && fd2 >= 0, "open64 and the linked users' call");
    close(fd);
    close(fd2);
    fd = openat64(AT_FDCWD, "/dev/dri/card0", O_RDWR);
    CHECK(fd >= 0 && same_file(fd, lease), "openat64");
    close(fd);
    /* What a program built with _FORTIFY_SOURCE calls instead. */
    fd = __open_2("/dev/dri/card0", O_RDWR);
    fd2 = __open64_2("/dev/dri/card0", O_RDWR);
    CHECK(fd >= 0 && fd2 >= 0 && same_file(fd, lease) && same_file(fd2, lease), "the fortified opens");
    close(fd);
    close(fd2);
    /* Every other path is the real open, O_CREAT's mode included. */
    umask(022);
    fd = open(other, O_WRONLY | O_CREAT | O_EXCL, 0640);
    CHECK(fd >= 0 && fstat(fd, &a) == 0 && (a.st_mode & 0777) == 0640 && a.st_ino != b.st_ino,
          "another file: the real open with its mode");
    close(fd);
    errno = 0;
    CHECK(open("/dev/dri/renderD128-not-here", O_RDWR) == -1 && errno == ENOENT, "the real open's error");
    /* A lease the game did not inherit: the card is opened as ever. */
    setenv("THIMSY_DRM_LEASE_FD", "987", 1);
    errno = 0;
    CHECK(thimsy_plane_open_card("/dev/dri/card0", O_RDWR) == -1, "a descriptor that is not open");
    close(lease);
}

/* ---- Keep Running's re-target ---------------------------------------------------------------- */

/* The stage's side of `lease` (thimsy-stage's stage.sock): one request, answered `lease` (or answer) with
 * the new lease's descriptor, or without one when lease_fd is -1. With hears, then the hook's word about
 * the screen, into told. */
typedef struct {
    int listen_fd;
    int lease_fd;
    char got[64];
    const char* answer;
    int hears;
    char told[64];
} stage_lease;

static void stage_lease_hear(stage_lease* s) {
    struct pollfd p;
    ssize_t n;
    int conn;
    p.fd = s->listen_fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 5000) <= 0 || (conn = accept(s->listen_fd, NULL, NULL)) < 0) return;
    p.fd = conn;
    p.revents = 0;
    if (poll(&p, 1, 5000) > 0 && (n = recv(conn, s->told, sizeof(s->told) - 1, 0)) > 0) s->told[n] = '\0';
    close(conn);
}

static void* stage_lease_serve(void* arg) {
    stage_lease* s = (stage_lease*)arg;
    struct pollfd p;
    struct msghdr msg;
    struct iovec iov;
    union {
        char b[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } u;
    struct cmsghdr* c;
    char text[32];
    ssize_t n;
    int conn;
    snprintf(text, sizeof(text), "%s", s->answer != NULL ? s->answer : "lease");
    p.fd = s->listen_fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 5000) <= 0) return NULL;
    conn = accept(s->listen_fd, NULL, NULL);
    if (conn < 0) return NULL;
    p.fd = conn;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 5000) > 0 && (n = recv(conn, s->got, sizeof(s->got) - 1, 0)) > 0) {
        s->got[n] = '\0';
        memset(&msg, 0, sizeof(msg));
        memset(&u, 0, sizeof(u));
        iov.iov_base = text;
        iov.iov_len = strlen(text);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (s->lease_fd >= 0) {
            msg.msg_control = u.b;
            msg.msg_controllen = sizeof(u.b);
            c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(c), &s->lease_fd, sizeof(int));
        }
        if (sendmsg(conn, &msg, MSG_NOSIGNAL) < 0) fprintf(stderr, "stage.sock: %s\n", strerror(errno));
    }
    close(conn);
    if (s->hears) stage_lease_hear(s);
    return NULL;
}

static int same_file(int a, int b) {
    struct stat sa, sb;
    return fstat(a, &sa) == 0 && fstat(b, &sb) == 0 && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

/* A kept game on its lease: the two leases' stand-ins, stage.sock, the card opened, two framebuffers
 * and the mode set. Returns the game's descriptor. */
static int retarget_start(stage_lease* s, int* old_lease_out, uint32_t fbs[2]) {
    char old_path[700], new_path[700], sock_path[700], var[16];
    struct sockaddr_un addr;
    stage_lease st;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int old_lease, fd, i;
    dev_h700();
    add_outputs(0);
    snprintf(old_path, sizeof(old_path), "%s/lease-old", s_dir);
    snprintf(new_path, sizeof(new_path), "%s/lease-new", s_dir);
    snprintf(sock_path, sizeof(sock_path), "%s/stage.sock", s_dir);
    old_lease = open(old_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    memset(&st, 0, sizeof(st));
    st.lease_fd = open(new_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    CHECK(old_lease >= 0 && st.lease_fd >= 0, "stand-ins for the two leases");
    snprintf(var, sizeof(var), "%d", old_lease);
    setenv("THIMSY_DRM_LEASE_FD", var, 1);
    setenv("THIMSY_STAGE_SOCK", sock_path, 1);
    st.listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    CHECK(strlen(sock_path) < sizeof(addr.sun_path), "stage.sock's path fits: %s", sock_path);
    memcpy(addr.sun_path, sock_path, strlen(sock_path) < sizeof(addr.sun_path) ? strlen(sock_path) : 0);
    CHECK(st.listen_fd >= 0 && bind(st.listen_fd, (struct sockaddr*)&addr, sizeof(addr)) == 0 &&
              listen(st.listen_fd, 4) == 0,
          "the stage's stage.sock");

    /* The game opens the card: the hook hands it a copy of its lease. */
    fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0 && same_file(fd, old_lease), "the game's card is its lease");
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = 640;
        cd.height = 480;
        cd.bpp = 32;
        drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        fbs[i] = 0;
        drmModeAddFB2(fd, 640, 480, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fbs[i], 0);
    }
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = 60;
    CHECK(drmModeSetCrtc(fd, CRTC, fbs[0], 0, 0, &conn, 1, &mode) == 0, "the game's mode set");
    *s = st;
    *old_lease_out = old_lease;
    return fd;
}

static void scenario_retarget(void) {
    char want[128], third_path[700];
    stage_lease st;
    pthread_t t;
    uint32_t fbs[2];
    int old_lease, third, fd, r, imports, flip;
    fd = retarget_start(&st, &old_lease, fbs);
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0, "a flip on its lease");

    /* Parked: the session revoked the lease. Resumed: the first flip fails, and is made again. */
    fk_revoke_file(old_lease);
    fk_log_clear();
    pthread_create(&t, NULL, stage_lease_serve, &st);
    r = drmModePageFlip(fd, CRTC, fbs[0], EVENT, UD);
    pthread_join(t, NULL);
    CHECK(strcmp(st.got, "lease") == 0, "the hook asked stage.sock for `lease`: '%s'", st.got);
    CHECK(r == 0, "the flip works on the new lease (%d):\n%s", r, fk_log());
    CHECK(same_file(fd, st.lease_fd) && !same_file(fd, old_lease), "the new lease is at the game's descriptor");
    CHECK((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0, "its close-on-exec kept");
    imports = fk_log_count("import");
    CHECK(imports >= 2, "the game's two framebuffers imported again (%d):\n%s", imports, fk_log());
    {
        const int failed = log_find("revoked", 0, "flip", NULL);
        const int lit = log_find("setcrtc", failed < 0 ? 0 : failed, "640x480", NULL);
        CHECK(failed >= 0 && lit > failed, "the failing flip, then the screen lit with the game's last mode:\n%s",
              fk_log());
    }
    flip = log_find("flip", 0, NULL, NULL);
    snprintf(want, sizeof(want), "flip crtc=%u fb=%u ", CRTC, fbs[0]);
    CHECK(flip >= 0 && strncmp(fk_log_line(flip), want, strlen(want)) != 0,
          "the flip made again names the framebuffer's new id: '%s'", flip >= 0 ? fk_log_line(flip) : "");
    /* The next flip, with the game's old id, goes to the new one and asks nothing more. */
    fk_log_clear();
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0, "the next flip");
    CHECK(fk_log_count("import") == 0 && fk_log_count("revoked") == 0, "no second re-target:\n%s", fk_log());

    /* Kept running once more: the game still calls its framebuffers by the ids it got on its first
     * lease, and they name the ones of the third. */
    sleep_ms(1100); /* TP_RETARGET_RETRY_NS */
    snprintf(third_path, sizeof(third_path), "%s/lease-third", s_dir);
    third = open(third_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    fk_revoke_file(st.lease_fd);
    close(st.lease_fd);
    st.lease_fd = third;
    fk_log_clear();
    pthread_create(&t, NULL, stage_lease_serve, &st);
    r = drmModePageFlip(fd, CRTC, fbs[0], EVENT, UD);
    pthread_join(t, NULL);
    CHECK(r == 0 && same_file(fd, third), "the flip works on the third lease (%d):\n%s", r, fk_log());
    CHECK(log_find("setcrtc", 0, "640x480", NULL) >= 0, "the screen lit again:\n%s", fk_log());
    CHECK(fk_log_count("import") >= 2, "both framebuffers made again:\n%s", fk_log());
    fk_log_clear();
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0, "the other buffer, by its first id");
    CHECK(fk_log_count("revoked") == 0 && fk_log_count("import") == 0, "nothing more:\n%s", fk_log());
    /* A framebuffer removed and made again works by the id the game gets. */
    CHECK(drmModeRmFB(fd, fbs[0]) == 0, "the game removes one by its first id");
    close(fd);
    close(old_lease);
    close(third);
    close(st.listen_fd);
    no_violations();
}

/* ---- The new lease is of another screen (a TV unplugged or plugged in while the game was parked) ---- */

#define TV 71u
#define PANEL 72u

/* retarget_start's game, on connector 70 of CRTC 40, with another screen on VP1 beside it: a 1920x1080 TV
 * or a 480x640 panel. swapped: it draws by EGL, so the hook can copy its frames. */
static int moved_start(stage_lease* s, int* old_lease, uint32_t fbs[2], uint32_t other, int swapped) {
    fk_plane p;
    int fd = retarget_start(s, old_lease, fbs);
    fk_add_crtc(VP1, other == TV ? 1920 : 480, other == TV ? 1080 : 640, 60);
    p = plane(41, 1, 1, 1);
    p.possible_crtcs = 2u;
    fk_add_plane(&p);
    fk_set_connector_connected(TV, other == TV);
    if (other == PANEL) {
        fk_add_connector(PANEL, DRM_MODE_CONNECTOR_DSI, 2, 1);
        fk_add_connector_mode(PANEL, 480, 640, 60, 1);
    }
    fk_lease_objects(*old_lease, CRTC, 70);
    fk_lease_objects(s->lease_fd, VP1, other);
    if (swapped) {
        fk_egl_make_game_current();
        eglSwapBuffers(fk_egl_display(), fk_egl_game_surface());
    }
    return fd;
}

/* The resume: old is gone, the stage answers with its lease, and the game flips fbs[0]. */
static int moved_flip(stage_lease* s, int old, int fd, uint32_t fb, const char* answer, int hears) {
    pthread_t t;
    int r;
    fk_revoke_file(old);
    memset(s->got, 0, sizeof(s->got));
    memset(s->told, 0, sizeof(s->told));
    s->answer = answer;
    s->hears = hears;
    fk_log_clear();
    CHECK(pthread_create(&t, NULL, stage_lease_serve, s) == 0, "the stage's thread");
    r = drmModePageFlip(fd, CRTC, fb, EVENT, UD);
    pthread_join(t, NULL);
    CHECK(strcmp(s->got, "lease") == 0, "the hook asked stage.sock for `lease`: '%s'", s->got);
    return r;
}

/* The hook's frames of w x h the log says were shown. */
static int shown_frames(uint32_t w, uint32_t h) {
    game none;
    memset(&none, 0, sizeof(none));
    return hook_frames(&none, 0, w, h, NULL);
}

static void scenario_retarget_moved(void) {
    char third_path[700];
    drmModeModeInfo mode;
    stage_lease st;
    uint32_t fbs[2], conn = 70;
    int old_lease, tv_lease, fd, r;
    fd = moved_start(&st, &old_lease, fbs, TV, 1);
    tv_lease = st.lease_fd;
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0 && shown_frames(1920, 1080) == 0, "a flip on its own screen");
    r = moved_flip(&st, old_lease, fd, fbs[0], "lease 0", 1);
    CHECK(r == 0 && same_file(fd, tv_lease), "the flip works on the TV's lease (%d):\n%s", r, fk_log());
    CHECK(log_find("setcrtc", 0, "crtc=45", "1920x1080") >= 0 && log_find("flip", 0, "crtc=45", NULL) >= 0,
          "the TV is lit with its own mode, then the flip is made there:\n%s", fk_log());
    CHECK(shown_frames(1920, 1080) == 2, "both with copies of the TV's size:\n%s", fk_log());
    CHECK(strcmp(st.told, "lease shown") == 0, "the stage hears it: '%s'", st.told);

    fk_log_clear();
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0 && shown_frames(1920, 1080) == 1, "the next flip:\n%s", fk_log());
    CHECK(fk_log_count("import") == 0 && fk_log_count("unleased") == 0, "asks nothing more:\n%s", fk_log());
    /* The game sets its mode again, as it knows it. */
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = 60;
    fk_log_clear();
    CHECK(drmModeSetCrtc(fd, CRTC, fbs[0], 0, 0, &conn, 1, &mode) == 0 && log_find("setcrtc", 0, "crtc=45", "1920x1080") >= 0,
          "its mode set is the TV's:\n%s", fk_log());

    /* Parked again, the TV unplugged: its own screen, its own frames. */
    sleep_ms(1100); /* TP_RETARGET_RETRY_NS */
    snprintf(third_path, sizeof(third_path), "%s/lease-third", s_dir);
    st.lease_fd = open(third_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    fk_lease_objects(st.lease_fd, CRTC, 70);
    r = moved_flip(&st, tv_lease, fd, fbs[0], "lease 0", 1);
    CHECK(r == 0 && same_file(fd, st.lease_fd), "back on its own screen (%d):\n%s", r, fk_log());
    CHECK(log_find("setcrtc", 0, "crtc=40", "640x480") >= 0 && log_find("flip", 0, "crtc=40", NULL) >= 0,
          "lit with the game's last mode there:\n%s", fk_log());
    CHECK(strcmp(st.told, "lease shown") == 0, "the stage hears that too: '%s'", st.told);
    fk_log_clear();
    CHECK(drmModePageFlip(fd, CRTC, fbs[1], EVENT, UD) == 0 && fk_log_count("flip") == 1 && fk_log_count("addfb") == 0 &&
              shown_frames(1920, 1080) == 0,
          "then a flip is one flip of the game's own frame:\n%s", fk_log());
    close(fd);
    close(old_lease);
    close(tv_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

static void scenario_retarget_moved_panel(void) {
    stage_lease st;
    uint32_t fbs[2];
    int old_lease, fd, r;
    setenv("THIMSY_PANEL_ROTATION", "0", 1);
    fd = moved_start(&st, &old_lease, fbs, PANEL, 1);
    r = moved_flip(&st, old_lease, fd, fbs[0], "lease 90", 1);
    CHECK(r == 0 && log_find("setcrtc", 0, "crtc=45", "480x640") >= 0, "the panel is lit with its own mode (%d):\n%s", r,
          fk_log());
    CHECK(shown_frames(480, 640) == 2 && strcmp(st.told, "lease shown") == 0, "with turned copies ('%s'):\n%s", st.told,
          fk_log());
    close(fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

static void scenario_retarget_moved_atomic(void) {
    stage_lease st;
    game g;
    drmModeAtomicReqPtr req;
    pthread_t t;
    int32_t out_fence = -2;
    int old_lease, r;
    memset(&g, 0, sizeof(g));
    g.fd = moved_start(&st, &old_lease, g.fbs, TV, 1);
    CHECK(drmSetClientCap(g.fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0, "the game's atomic cap");
    CHECK(atomic_flip(&g, 1, NULL) == 0 && fk_plane_fb(PRIMARY) == g.fbs[1], "a commit on its own screen:\n%s", fk_log());
    fk_revoke_file(old_lease);
    st.answer = "lease 0";
    st.hears = 1;
    fk_log_clear();
    CHECK(pthread_create(&t, NULL, stage_lease_serve, &st) == 0, "the stage's thread");
    r = atomic_flip(&g, 0, NULL);
    pthread_join(t, NULL);
    CHECK(r == 0 && log_find("setcrtc", 0, "crtc=45", "1920x1080") >= 0 && log_find("flip", 0, "crtc=45", "ud=0x1234") >= 0,
          "the commit is a flip on the TV, with the game's event (%d):\n%s", r, fk_log());
    CHECK(shown_frames(1920, 1080) == 2 && strcmp(st.told, "lease shown") == 0, "copies of its size ('%s'):\n%s", st.told,
          fk_log());
    /* A test, and a blocking commit with an out-fence. */
    fk_log_clear();
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, g.fbs[1]);
    drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
    drmModeAtomicAddProperty(req, CRTC, FK_PROP_OUT_FENCE_PTR, (uint64_t)(uintptr_t)&out_fence);
    CHECK(drmModeAtomicCommit(g.fd, req, DRM_MODE_ATOMIC_TEST_ONLY, NULL) == 0 && fk_log_count("test") == 0,
          "a test is answered:\n%s", fk_log());
    CHECK(out_fence == -2, "and writes no fence (%d)", (int)out_fence);
    CHECK(drmModeAtomicCommit(g.fd, req, 0, NULL) == 0 && log_find("setcrtc", 0, "crtc=45", "1920x1080") >= 0,
          "a blocking commit is a mode set:\n%s", fk_log());
    CHECK(out_fence == -1, "its out-fence is written (%d)", (int)out_fence);
    drmModeAtomicFree(req);
    close(g.fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

static void scenario_retarget_moved_refused(void) {
    stage_lease st;
    uint32_t fbs[2];
    int old_lease, fd, r;
    fd = moved_start(&st, &old_lease, fbs, TV, 1);
    fk_refuse_refresh(60);
    r = moved_flip(&st, old_lease, fd, fbs[0], "lease 0", 1);
    CHECK(r == -ENOENT && fk_log_count("flip") == 0, "nothing of it is shown there (%d):\n%s", r, fk_log());
    CHECK(strcmp(st.told, "lease refused") == 0, "the stage hears it, and closes the game: '%s'", st.told);
    close(fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

static void scenario_retarget_moved_no_copy(void) {
    stage_lease st;
    uint32_t fbs[2];
    int old_lease, fd, r;
    fd = moved_start(&st, &old_lease, fbs, TV, 0);
    r = moved_flip(&st, old_lease, fd, fbs[0], "lease 0", 1);
    CHECK(r == -ENOENT && fk_log_count("setcrtc") == 0, "nothing of it is shown there (%d):\n%s", r, fk_log());
    CHECK(strcmp(st.told, "lease refused") == 0, "the stage hears it, and closes the game: '%s'", st.told);
    close(fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

static void scenario_retarget_other_tv(void) {
    drmModeModeInfo mode;
    stage_lease st;
    uint32_t fbs[2], conn = 70;
    int old_lease, fd, r;
    fd = moved_start(&st, &old_lease, fbs, TV, 1);
    fk_lease_objects(st.lease_fd, CRTC, 70);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    CHECK(drmModeSetCrtc(fd, CRTC, fbs[0], 0, 0, &conn, 1, &mode) == 0, "a mode the next screen there does not list");
    r = moved_flip(&st, old_lease, fd, fbs[0], NULL, 0);
    CHECK(r == 0 && log_find("setcrtc", 0, "crtc=40", "640x480") >= 0 && log_find("setcrtc", 0, "800x600", NULL) < 0,
          "it is lit with its preferred mode (%d):\n%s", r, fk_log());
    fk_log_clear();
    CHECK(drmModeSetCrtc(fd, CRTC, fbs[1], 0, 0, &conn, 1, &mode) == 0 && log_find("setcrtc", 0, "640x480", NULL) >= 0,
          "and stays in it when the game sets its own:\n%s", fk_log());
    close(fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

/* Keep Running with Black Frame Insertion (batch parity-3): BFI answers every held flip with 0, so a lost
 * lease would never be seen by the game's calls; the first flip after BFI starts again is the kernel's. */
static void scenario_retarget_bfi(void) {
    static const char* const kOn =
            "persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n";
    static const char* const kOff =
            "persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n";
    stage_lease st;
    pthread_t t;
    uint32_t fbs[2];
    int old_lease, fd, i, r;
    write_settings(kOn);
    fd = retarget_start(&st, &old_lease, fbs);
    /* BFI fills its black buffer through a map of the lease's file: the stand-ins cover the fake's
     * windows, as bfi_game_start's memfd does. */
    CHECK(ftruncate(old_lease, (off_t)(FK_DUMB_MAP_STRIDE * BFI_HANDLES)) == 0 &&
              ftruncate(st.lease_fd, (off_t)(FK_DUMB_MAP_STRIDE * BFI_HANDLES)) == 0,
          "room for the dumb buffers' windows");
    sleep_ms(50);
    fk_log_clear();
    for (i = 0; i < 40; i++) {
        CHECK(drmModePageFlip(fd, CRTC, fbs[i & 1], 0, NULL) == 0, "flip %d", i);
        sleep_ms(33);
    }
    CHECK(fk_log_count("dumb") > 0, "BFI runs on the first lease:\n%s", fk_log());
    /* BFI stops (here by its key; in use, under the menu Keep Running is chosen from), and the game is
     * parked: its lease goes. */
    write_settings(kOff);
    sleep_ms(400);
    fk_revoke_file(old_lease);
    write_settings(kOn);
    sleep_ms(400);
    fk_log_clear();
    pthread_create(&t, NULL, stage_lease_serve, &st);
    r = drmModePageFlip(fd, CRTC, fbs[0], 0, NULL);
    pthread_join(t, NULL);
    CHECK(strcmp(st.got, "lease") == 0, "the first flip found the lost lease: '%s'\n%s", st.got, fk_log());
    CHECK(r == 0 && same_file(fd, st.lease_fd), "the game is on its new lease (%d):\n%s", r, fk_log());
    fk_log_clear();
    for (i = 0; i < 40; i++) {
        CHECK(drmModePageFlip(fd, CRTC, fbs[i & 1], 0, NULL) == 0, "flip %d on the new lease", i);
        sleep_ms(33);
    }
    CHECK(fk_log_count("dumb") > 0 && fk_log_count("revoked") == 0, "BFI runs on the new lease:\n%s", fk_log());
    write_settings(kOff);
    sleep_ms(300);
    close(fd);
    close(old_lease);
    close(st.lease_fd);
    close(st.listen_fd);
    no_violations();
}

/* Nano's keyboard is up for the game when the overlay goes away (it exits, or the stage kills it to
 * start it again): the overlay started in its place knows nothing of the request, so the link's
 * close ends it with a cancel (core/osk.h, tp_osk_lost). */
static void scenario_osk_overlay_gone(void) {
    overlay o;
    game g;
    char osk_dir[600], req[700], text[32];
    int i, r = THIMSY_PLANE_OSK_SHOWN;
    snprintf(osk_dir, sizeof(osk_dir), "%s/osk", s_dir);
    setenv("THIMSY_OSK_DIR", osk_dir, 1);
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "the hook connects");
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "the game asks for the keyboard");
    snprintf(req, sizeof(req), "%s/run/sys.gammaos.nano.osk_req", s_dir);
    CHECK(unlink(req) == 0, "Nano takes the request");
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "its keyboard is up");
    sleep_ms(100);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "and stays up while the overlay lives");
    close(o.fd); /* the overlay goes away with its keyboard up */
    o.fd = -1;
    for (i = 0; i < 80 && r == THIMSY_PLANE_OSK_SHOWN; i++) {
        sleep_ms(25);
        r = thimsy_plane_osk_poll(text, sizeof(text));
    }
    CHECK(r == THIMSY_PLANE_OSK_CANCEL, "the request is cancelled once overlay.sock closes (%d)", r);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "down: the game can ask again");
    no_violations();
}

/* ---- Black Frame Insertion (parity item 15, bfi_kms.c) ------------------------------------------- */

#define BFI_FLIPS 4096

/* A game in the way SDL's and RetroArch's KMS backends run: each flip asks for its event, and the
 * next flip waits for it, read through drmHandleEvent (or, bypass, by the game itself). period_ns
 * paces it to its own frame rate on top of that (0: as fast as its events come). */
typedef struct {
    game g;
    int atomic, bypass, fence, blob;
    int64_t period_ns;
    int run; /* atomic */
    int park; /* atomic: it waits after its next flip, before it reads that flip's event */
    int flips, errors, events, dups, unknown; /* atomic */
    int late_fences; /* atomic: commits whose OUT_FENCE_PTR was not written by the time the call returned */
    unsigned char got[BFI_FLIPS];
    pthread_t thread;
} bfi_game;

static bfi_game* s_bfi;

static int64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void bfi_on_flip(int fd, unsigned int seq, unsigned int sec, unsigned int usec, void* ud) {
    const uintptr_t i = (uintptr_t)ud;
    (void)fd;
    (void)seq;
    (void)sec;
    (void)usec;
    if (i == 0 || i > BFI_FLIPS) {
        __atomic_add_fetch(&s_bfi->unknown, 1, __ATOMIC_RELAXED);
        return;
    }
    if (__atomic_load_n(&s_bfi->got[i - 1], __ATOMIC_ACQUIRE)) __atomic_add_fetch(&s_bfi->dups, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&s_bfi->got[i - 1], 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&s_bfi->events, 1, __ATOMIC_RELAXED);
}

static void* bfi_game_loop(void* arg) {
    bfi_game* b = (bfi_game*)arg;
    drmEventContext ctx;
    const int64_t start = mono_ns();
    const int first = __atomic_load_n(&b->flips, __ATOMIC_ACQUIRE); /* run again: the flips go on counting */
    int i = first;
    memset(&ctx, 0, sizeof(ctx));
    ctx.version = 2;
    ctx.page_flip_handler = bfi_on_flip;
    while (__atomic_load_n(&b->run, __ATOMIC_ACQUIRE) && i < BFI_FLIPS) {
        void* ud = (void*)(uintptr_t)(i + 1);
        int r;
        if (b->atomic) {
            int32_t out_fence = -2;
            uint32_t blob = 0;
            drmModeAtomicReqPtr req = drmModeAtomicAlloc();
            drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, b->g.fbs[i & 1]);
            drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
            if (b->fence) drmModeAtomicAddProperty(req, CRTC, FK_PROP_OUT_FENCE_PTR, (uint64_t)(uintptr_t)&out_fence);
            if (b->blob) {
                const uint64_t m[9] = {0x80000000ull, 0, 0, 0, 0x80000000ull, 0, 0, 0, 0x80000000ull};
                drmModeCreatePropertyBlob(b->g.fd, m, sizeof(m), &blob);
                drmModeAtomicAddProperty(req, CRTC, FK_PROP_CTM, blob);
            }
            r = drmModeAtomicCommit(b->g.fd, req, EVENT | DRM_MODE_ATOMIC_NONBLOCK, ud);
            drmModeAtomicFree(req);
            if (blob != 0) drmModeDestroyPropertyBlob(b->g.fd, blob);
            if (b->fence && r == 0 && __atomic_load_n(&out_fence, __ATOMIC_ACQUIRE) != -1)
                __atomic_add_fetch(&b->late_fences, 1, __ATOMIC_RELAXED);
        } else {
            r = drmModePageFlip(b->g.fd, CRTC, b->g.fbs[i & 1], EVENT, ud);
        }
        if (r != 0) {
            __atomic_add_fetch(&b->errors, 1, __ATOMIC_RELAXED);
            sleep_ms(1);
            continue;
        }
        __atomic_add_fetch(&b->flips, 1, __ATOMIC_RELAXED);
        while (__atomic_load_n(&b->run, __ATOMIC_ACQUIRE) && __atomic_load_n(&b->park, __ATOMIC_ACQUIRE)) sleep_ms(1);
        while (__atomic_load_n(&b->run, __ATOMIC_ACQUIRE) && !__atomic_load_n(&b->got[i], __ATOMIC_ACQUIRE)) {
            if (__atomic_load_n(&b->bypass, __ATOMIC_RELAXED))
                fk_read_events(b->g.fd, &ctx);
            else
                drmHandleEvent(b->g.fd, &ctx);
            if (!__atomic_load_n(&b->got[i], __ATOMIC_ACQUIRE)) usleep(200);
        }
        i++;
        if (b->period_ns > 0) {
            const int64_t next = start + (int64_t)(i - first) * b->period_ns, now = mono_ns();
            if (next > now) usleep((useconds_t)((next - now) / 1000));
        }
    }
    return NULL;
}

/* The game on the panel's 640x480 mode at mhz, its fd a memfd (the fake answers any fd), so what
 * the hook writes into a dumb buffer it maps can be read back. */
static void bfi_game_start(bfi_game* b, int atomic, uint32_t mhz) {
    int fd;
    memset(b, 0, sizeof(*b));
    s_bfi = b;
    b->atomic = atomic;
    if (atomic)
        atomic_game_start(&b->g, 640, 480);
    else
        game_start(&b->g, 640, 480);
    fk_crtc_refresh_mhz(CRTC, mhz); /* after the legacy game's mode set, which gives the CRTC whole Hz */
    fd = memfd_create("tp-game-fd", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)(FK_DUMB_MAP_STRIDE * BFI_HANDLES)) != 0)
        CHECK(0, "no memfd for the game's fd: %s", strerror(errno));
    else
        b->g.fd = fd;
}

static void bfi_run(bfi_game* b) {
    __atomic_store_n(&b->run, 1, __ATOMIC_RELEASE);
    if (pthread_create(&b->thread, NULL, bfi_game_loop, b) != 0) {
        CHECK(0, "no thread for the game");
        __atomic_store_n(&b->run, 0, __ATOMIC_RELEASE);
    }
}

static void bfi_stop(bfi_game* b) {
    if (!__atomic_load_n(&b->run, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&b->run, 0, __ATOMIC_RELEASE);
    pthread_join(b->thread, NULL);
}

static int bfi_count(int* v) { return __atomic_load_n(v, __ATOMIC_RELAXED); }

/* The black buffer's framebuffer: the one dumb buffer the hook maps, to fill it with the Black Floor
 * (the scenarios that look for it set a floor above 0), then adds; 0 while there is none. A frame
 * BFI shows is a copy in one of the hook's own buffers, so black is told apart by this id. */
static unsigned bfi_black_fb(void) {
    int i, lines = fk_log_lines();
    unsigned mapped = 0, h = 0, fb = 0;
    for (i = 0; i < lines; i++) {
        const char* l = fk_log_line(i);
        const char* p;
        if (sscanf(l, "map-dumb handle=%u", &h) == 1) {
            mapped = h;
            continue;
        }
        if (mapped == 0 || strncmp(l, "addfb ", 6) != 0 || (p = strstr(l, " handle=")) == NULL) continue;
        if (sscanf(p, " handle=%u", &h) == 1 && h == mapped && sscanf(l, "addfb fb=%u", &fb) == 1) return fb;
    }
    return 0;
}

/* What the hook put on the primary from log line from on, in order: 'b' the black buffer, 'c'
 * anything else (a game frame, or the hook's copy of one). busy counts the commits the fake refused
 * as busy (fk_strict_flips). */
static int bfi_sequence(const bfi_game* b, int from, char* out, int cap, int* busy) {
    int i, n = 0, lines = fk_log_lines();
    const unsigned black = bfi_black_fb();
    *busy = 0;
    for (i = from; i < lines && n < cap - 1; i++) {
        const char* l = fk_log_line(i);
        const char* f;
        unsigned fb = 0;
        if (strncmp(l, "busy ", 5) == 0) {
            (*busy)++;
            continue;
        }
        if (b->atomic) {
            if (strncmp(l, "atomic ", 7) != 0 || (f = strstr(l, " 30.FB_ID=")) == NULL || sscanf(f, " 30.FB_ID=%u", &fb) != 1)
                continue;
        } else {
            if (strncmp(l, "flip crtc=40 ", 13) != 0 || (f = strstr(l, "fb=")) == NULL || sscanf(f, "fb=%u", &fb) != 1)
                continue;
        }
        out[n++] = black != 0 && fb == black ? 'b' : 'c';
    }
    out[n] = '\0';
    return n;
}

static int count_char(const char* s, char c) {
    int n = 0;
    for (; *s; s++) n += *s == c;
    return n;
}

/* Each flip got its event, once: the game was never left waiting, and never got one twice. */
static void bfi_events_ok(bfi_game* b, const char* what) {
    const int flips = bfi_count(&b->flips), events = bfi_count(&b->events);
    CHECK(events == flips || events == flips - 1, "%s: one event per flip (%d flips, %d events)", what, flips, events);
    CHECK(bfi_count(&b->dups) == 0 && bfi_count(&b->unknown) == 0, "%s: no event twice (%d), none unknown (%d)", what,
          bfi_count(&b->dups), bfi_count(&b->unknown));
    CHECK(bfi_count(&b->errors) == 0, "%s: no flip refused (%d)", what, bfi_count(&b->errors));
}

/* bfi.enable false: the game's flips pass through alone; no vblank wait, no black buffer, no
 * commit of the hook's (the hidden-costs-nothing rule). */
static void scenario_bfi_off(void) {
    game g;
    int i, ok = 1;
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.2\n");
    dev_h700();
    game_start(&g, 640, 480);
    sleep_ms(50);
    fk_log_clear();
    for (i = 0; i < 20; i++) {
        ok = ok && drmModePageFlip(g.fd, CRTC, g.fbs[i & 1], EVENT, UD) == 0;
        sleep_ms(5);
    }
    sleep_ms(150);
    CHECK(ok && fk_log_count("flip") == 20, "the game's 20 flips, each passed through:\n%s", fk_log());
    CHECK(fk_log_count("vblank") == 0 && fk_log_count("vblank-event") == 0 && fk_log_count("dumb") == 0 &&
              fk_log_count("atomic") == 0 && fk_log_count("addfb") == 0,
          "BFI off: no vblank wait, no black buffer, no commit of the hook's:\n%s", fk_log());
    no_violations();
}

/* The ARC's panel: 59.96 Hz, a legacy game, Mode layer with a Black Floor of 0.2. Content and black
 * refreshes alternate, every other game frame is dropped, and the game keeps its own rate: one
 * event per flip, at the vblank where the flip would have shown. */
static void scenario_bfi_legacy(void) {
    bfi_game b;
    char seq[512];
    int busy = 0, n, mark, line;
    unsigned handle = 0, w = 0, h = 0;
    uint32_t px = 0;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.2\n");
    dev_h700();
    bfi_game_start(&b, 0, 59960);
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(1500);
    mark = fk_log_lines();
    bfi_stop(&b);
    n = bfi_sequence(&b, 0, seq, sizeof(seq), &busy);
    CHECK(n >= 40 && count_char(seq, 'b') >= 20 && count_char(seq, 'c') >= 20,
          "content and black refreshes (%d: %s):\n%s", n, seq, fk_log());
    CHECK(strstr(seq, "cc") == NULL && strstr(seq, "bb") == NULL, "they alternate: %s", seq);
    CHECK(busy == 0, "no commit lands on a vblank still pending (%d refused)", busy);
    CHECK(bfi_count(&b.flips) >= 60, "the game keeps its rate at 59.96 Hz: %d flips in 1.5 s", bfi_count(&b.flips));
    CHECK(count_char(seq, 'c') < bfi_count(&b.flips), "every other frame is dropped (%d shown of %d)",
          count_char(seq, 'c'), bfi_count(&b.flips));
    CHECK(fk_log_count("vblank-event") > 0, "the game's fd is woken by vblank events");
    CHECK(fk_plane_fb(PRIMARY) != b.g.fbs[0] && fk_plane_fb(PRIMARY) != b.g.fbs[1],
          "the frames BFI shows are the hook's copies, never the game's own buffers (fb %u)", fk_plane_fb(PRIMARY));
    bfi_events_ok(&b, "59.96 Hz legacy");
    /* The black buffer, filled with the Black Floor's grey: the one dumb buffer mapped. */
    line = fk_log_index("map-dumb", 0);
    CHECK(line >= 0 && sscanf(fk_log_line(line), "map-dumb handle=%u", &handle) == 1, "the black buffer is filled");
    for (line = 0; line < mark && handle != 0; line++) {
        unsigned hh = 0;
        if (sscanf(fk_log_line(line), "dumb handle=%u %ux%u", &hh, &w, &h) == 3 && hh == handle) break;
    }
    CHECK(line < mark && w >= 640 && h >= 480, "the black buffer at the mode's size (%ux%u)", w, h);
    CHECK(fk_log_count("map-dumb") == 1, "made once");
    CHECK(handle > 0 && handle < BFI_HANDLES &&
              pread(b.g.fd, &px, sizeof(px), (off_t)(handle * FK_DUMB_MAP_STRIDE)) == (ssize_t)sizeof(px) &&
              px == 0xff333333u,
          "the Black Floor 0.2 as an opaque grey of 51: 0x%08x", px);
    no_violations();
}

/* A 120 Hz output and an atomic game at 60 fps: content, black, content, black, no frame dropped,
 * one event per commit. */
static void scenario_bfi_atomic_120(void) {
    bfi_game b;
    char seq[512];
    int busy = 0, n;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 1, 120000);
    b.period_ns = 16666667;
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(1500);
    bfi_stop(&b);
    n = bfi_sequence(&b, 0, seq, sizeof(seq), &busy);
    CHECK(n >= 60 && count_char(seq, 'b') >= 30, "content and black refreshes (%d: %s):\n%s", n, seq, fk_log());
    CHECK(strstr(seq, "cc") == NULL, "never two content refreshes in a row: %s", seq);
    CHECK(busy == 0, "no commit lands on a vblank still pending (%d refused)", busy);
    CHECK(count_char(seq, 'c') + 3 >= bfi_count(&b.flips),
          "at 120 Hz every 60 fps frame is shown (%d shown of %d)", count_char(seq, 'c'), bfi_count(&b.flips));
    CHECK(fk_log_count("map-dumb") == 1, "one black buffer, made and filled once");
    bfi_events_ok(&b, "120 Hz atomic");
    no_violations();
}

/* Mode ctm on a CRTC with a CTM, an atomic game: the black refresh is the CRTC's CTM at the Black
 * Floor, alone; the content refresh after it carries the colour file's CTM with the frame; turned
 * off, the colour stays on the CRTC (never black). */
static void scenario_bfi_ctm(void) {
    bfi_game b;
    uint64_t m[9];
    int i, black = 0, content = 0, lines;
    memset(m, 0, sizeof(m));
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 0.5\n"); /* CTM alone: 0.5 */
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=ctm\n");
    dev_h700();
    fk_crtc_colour(CRTC, 0);
    bfi_game_start(&b, 1, 60000);
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(1000);
    lines = fk_log_lines();
    for (i = 0; i < lines; i++) {
        const char* l = fk_log_line(i);
        if (strncmp(l, "atomic ", 7) != 0) continue;
        if (strstr(l, " 40.CTM=") != NULL && strstr(l, ".FB_ID=") == NULL) black++;
        if (strstr(l, " 40.CTM=") != NULL && strstr(l, " 30.FB_ID=") != NULL) content++;
    }
    CHECK(black >= 15 && content >= 15, "black CTMs alone (%d), frames with the colour back (%d):\n%s", black, content,
          fk_log());
    CHECK(fk_log_count("busy") == 0, "no commit lands on a vblank still pending");
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=ctm\n");
    sleep_ms(400);
    bfi_stop(&b);
    sleep_ms(100);
    CHECK(fk_crtc_ctm(CRTC, m) && m[0] == 0x80000000ull && m[4] == 0x80000000ull,
          "BFI off: the colour file's CTM on the CRTC, not the black one (%llx)", (unsigned long long)m[0]);
    bfi_events_ok(&b, "ctm");
    no_violations();
}

/* A game that reads the DRM fd itself and never calls drmHandleEvent: its flips keep their own
 * events, so it is never left waiting; it runs at the shown rate (the slowed fallback). */
static void scenario_bfi_bypass(void) {
    bfi_game b;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\n");
    dev_h700();
    bfi_game_start(&b, 0, 59960);
    b.bypass = 1;
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(1500);
    bfi_stop(&b);
    CHECK(bfi_count(&b.flips) >= 15, "the game is never left waiting: %d flips in 1.5 s", bfi_count(&b.flips));
    CHECK(bfi_count(&b.flips) <= 60, "it runs at the shown rate, about 30 fps: %d flips in 1.5 s", bfi_count(&b.flips));
    CHECK(fk_log_count("vblank-event") == 0, "no wake-up event goes to a game that does not read them through "
                                             "drmHandleEvent:\n%s",
          fk_log());
    CHECK(log_find("flip", 0, "flags=0x1 ", NULL) >= 0, "its frames carry their own events:\n%s", fk_log());
    bfi_events_ok(&b, "bypass");
    no_violations();
}

/* bfi.enable written during the game through the store: the cadence starts without a relaunch, and
 * when it is turned off the held frame and its event go at once, the black goes, and the game goes
 * on. */
static void scenario_bfi_toggle(void) {
    bfi_game b;
    char seq[512];
    int busy = 0, flips, mark, i;
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 59960);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    CHECK(fk_log_count("vblank") == 0 && fk_log_count("dumb") == 0, "off: no BFI");
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    for (i = 0; i < 50 && fk_log_count("dumb") == 0; i++) sleep_ms(20);
    sleep_ms(500);
    bfi_sequence(&b, 0, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 10, "turned on during the game: black refreshes (%s)", seq);
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    sleep_ms(300);
    mark = fk_log_lines();
    flips = bfi_count(&b.flips);
    sleep_ms(400);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') == 0 && fk_log_index("vblank", mark) < 0, "turned off: no black, no vblank wait (%s)", seq);
    CHECK(bfi_count(&b.flips) >= flips + 10, "the game goes on (%d -> %d flips)", flips, bfi_count(&b.flips));
    bfi_stop(&b);
    CHECK(fk_plane_fb(PRIMARY) == b.g.fbs[0] || fk_plane_fb(PRIMARY) == b.g.fbs[1], "a game frame on screen");
    bfi_events_ok(&b, "toggle");
    no_violations();
}

/* A connected rescue link (thimsy-session gives every staged launch one) is not a menu: BFI runs. */
/* BFI turned off and on again and again under a game that flips as fast as its events come, with the
 * kernel's own rule (a commit behind one still pending is refused): at the hand-over between the
 * hook's thread and the game neither ever meets the other's commit, and no flip is left without its
 * event. */
static void bfi_stops(int atomic, const char* mode, const char* what) {
    bfi_game b;
    char on[160], off[160];
    int i, flips;
    snprintf(on, sizeof(on), "persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=%s\npersist.gammaos.bfi.black_floor=0.1\n", mode);
    snprintf(off, sizeof(off), "persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=%s\npersist.gammaos.bfi.black_floor=0.1\n", mode);
    write_settings(on);
    dev_h700();
    fk_crtc_colour(CRTC, 0);
    bfi_game_start(&b, atomic, 60000);
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    for (i = 0; i < 8; i++) {
        sleep_ms(150 + 5 * i); /* another place in the refresh each time */
        write_settings(off);
        sleep_ms(120 + 3 * i);
        write_settings(on);
    }
    sleep_ms(200);
    write_settings(off);
    sleep_ms(300);
    flips = bfi_count(&b.flips);
    sleep_ms(200);
    CHECK(bfi_count(&b.flips) >= flips + 6, "%s: the game goes on (%d -> %d flips)", what, flips, bfi_count(&b.flips));
    bfi_stop(&b);
    CHECK(fk_log_count("busy") == 0, "%s: no commit behind a pending one:\n%s", what, fk_log());
    CHECK(fk_plane_fb(PRIMARY) == b.g.fbs[0] || fk_plane_fb(PRIMARY) == b.g.fbs[1], "%s: a game frame on screen", what);
    bfi_events_ok(&b, what);
    no_violations();
}

static void scenario_bfi_stops_legacy(void) { bfi_stops(0, "layer", "legacy, layer"); }

static void scenario_bfi_stops_atomic(void) {
    write_file("colour", "thimsy-colour 1\nmatrix 1 0 0 0 1 0 0 0 1\ngains 1 1 1\ndim 0.5\n");
    bfi_stops(1, "ctm", "atomic, ctm");
}

static void scenario_bfi_rescue_link(void) {
    overlay r;
    bfi_game b;
    char seq[512], want[64];
    int busy = 0;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    sock_listen(&r, "rescue.sock", "THIMSY_RESCUE_SOCK");
    bfi_game_start(&b, 0, 60000);
    drmModePageFlip(b.g.fd, CRTC, b.g.fbs[1], 0, NULL); /* the game attaches */
    snprintf(want, sizeof(want), "hello 640 480 0");
    CHECK(ov_accept(&r, 3000) && ov_expect(&r, want, 1000), "the rescue link connects: '%s'", s_got);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(800);
    bfi_stop(&b);
    bfi_sequence(&b, 0, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 10, "BFI runs with the rescue link up and no menu shown (%s)", seq);
    bfi_events_ok(&b, "rescue link");
    no_violations();
}

/* The Quick Menu over a game with BFI on: it pauses the game, no black refresh behind it, and BFI comes
 * back once it is down. */
static void scenario_bfi_menu(void) {
    overlay o;
    bfi_game b;
    char seq[512];
    int busy = 0, mark;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    ov_listen(&o);
    bfi_game_start(&b, 0, 60000);
    drmModePageFlip(b.g.fd, CRTC, b.g.fbs[1], 0, NULL); /* the game attaches */
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "path a", 1000), "connected: '%s'", s_got);
    mark = fk_log_lines(); /* not cleared: bfi_black_fb reads how the black buffer was made */
    bfi_run(&b);
    sleep_ms(600);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 5, "BFI runs (%s)", seq);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 2000) && covers(31, 640, 480), "the menu comes up over it:\n%s", fk_log());
    sleep_ms(100);
    mark = fk_log_lines();
    sleep_ms(300);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') == 0, "no black behind the menu (%s)", seq);
    ov_send(&o, "hide");
    ov_send(&o, "pause off");
    CHECK(ov_expect(&o, "hidden", 1000) && fk_plane_fb(31) == 0, "the menu goes down");
    mark = fk_log_lines();
    sleep_ms(800);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 5, "and BFI runs again (%s)", seq);
    bfi_stop(&b);
    bfi_events_ok(&b, "menu");
    no_violations();
}

/* A banner, the volume bar or Show Touches: shown over the running game, on a plane of its own. */
static void scenario_bfi_banner(void) {
    overlay o;
    bfi_game b;
    char seq[512];
    int busy = 0, mark;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    ov_listen(&o);
    bfi_game_start(&b, 1, 120000);
    b.period_ns = 16666667;
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    CHECK(ov_accept(&o, 3000) && ov_expect(&o, "path a", 1000), "the overlay's link: '%s'", s_got);
    sleep_ms(200);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "the banner is shown");
    CHECK(fk_plane_fb(31) != 0, "on its own plane");
    mark = fk_log_lines();
    sleep_ms(400);
    ov_send(&o, "frame 1");
    CHECK(ov_expect(&o, "release 0", 1000), "its next frame rides BFI's commits");
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 10 && count_char(seq, 'c') >= 10, "BFI goes on under the banner: %s", seq);
    CHECK(busy == 0, "no commit lands on a vblank still pending (%d refused)", busy);
    /* The game stalls: the frame BFI shows again takes the banner down. */
    bfi_stop(&b);
    sleep_ms(100);
    mark = fk_log_lines();
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden with the game stalled");
    CHECK(fk_plane_fb(31) == 0, "the plane is off");
    CHECK(log_find("atomic", mark, "flags=0x0 ", NULL) < 0, "no commit of the menu's own between BFI's:\n%s", fk_log());
    CHECK(fk_log_count("busy") == 0, "none refused");
    /* The Quick Menu: the pause stops BFI. */
    fk_strict_flips(0);
    ov_send(&o, "pause on");
    ov_send(&o, "frame 2");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "the Quick Menu is shown");
    sleep_ms(100);
    mark = fk_log_lines();
    sleep_ms(300);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') == 0, "no black refresh over the paused game: %s", seq);
    bfi_events_ok(&b, "banner");
    no_violations();
}

/* 1 while the CRTC's CTM or GAMMA_LUT is at the Black Floor of 0.25 the scenarios below set. */
static int bfi_dark(void) {
    static uint16_t lut[256 * 3];
    uint64_t m[9];
    const int n = fk_crtc_gamma(CRTC, lut, 256);
    if (fk_crtc_ctm(CRTC, m) && m[0] == 0x40000000ull && m[4] == m[0] && m[8] == m[0] && m[1] == 0) return 1;
    return n == 256 && lut[0] == 0 && lut[255 * 3] == 16384 && lut[255 * 3 + 2] == 16384;
}

/* Waits until bfi_dark() is want, up to ms. */
static int bfi_wait_dark(int want, int ms) {
    const int64_t end = mono_ns() + (int64_t)ms * 1000000LL;
    while (bfi_dark() != want) {
        if (mono_ns() > end) return 0;
        usleep(500);
    }
    return 1;
}

/* An atomic game with BFI in Mode ctm or gamma, no colour file, at 20 Hz (each refresh is long enough
 * to act within it); it runs until its first black refreshes, and then shows nothing new. */
static void bfi_colour_start(bfi_game* b, const char* mode) {
    char text[160];
    snprintf(text, sizeof(text),
             "persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=%s\npersist.gammaos.bfi.black_floor=0.25\n", mode);
    write_settings(text);
    dev_h700();
    fk_crtc_colour(CRTC, strcmp(mode, "gamma") == 0 ? 256 : 0);
    bfi_game_start(b, 1, 20000);
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(b);
    sleep_ms(300);
    CHECK(bfi_wait_dark(1, 1000), "%s: the black refresh is the CRTC's colour at the Black Floor:\n%s", mode, fk_log());
    bfi_stop(b);
}

static void bfi_colour_stalled(const char* mode) {
    bfi_game b;
    char off[160];
    bfi_colour_start(&b, mode);
    CHECK(bfi_wait_dark(0, 1000) && bfi_wait_dark(1, 1000) && bfi_wait_dark(0, 1000) && bfi_wait_dark(1, 1000),
          "%s: a stalled game's frame comes back between the black:\n%s", mode, fk_log());
    snprintf(off, sizeof(off),
             "persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=%s\npersist.gammaos.bfi.black_floor=0.25\n", mode);
    write_settings(off);
    sleep_ms(400);
    CHECK(!bfi_dark(), "%s: turned off, the colour is back:\n%s", mode, fk_log());
    bfi_events_ok(&b, mode);
    no_violations();
}

static void scenario_bfi_ctm_stalled(void) { bfi_colour_stalled("ctm"); }

static void scenario_bfi_gamma_stalled(void) { bfi_colour_stalled("gamma"); }

/* The game sets a mode during a ctm black refresh, and shows that one frame for a while (loading, say). */
static void scenario_bfi_ctm_modeset(void) {
    bfi_game b;
    drmModeAtomicReqPtr req;
    int mark;
    bfi_colour_start(&b, "ctm");
    CHECK(bfi_wait_dark(1, 1000), "black");
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, b.g.fbs[0]);
    drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
    CHECK(drmModeAtomicCommit(b.g.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL) == 0, "the mode set");
    drmModeAtomicFree(req);
    CHECK(!bfi_dark(), "its frame is not shown at the Black Floor:\n%s", fk_log());
    mark = fk_log_lines();
    sleep_ms(400);
    CHECK(!bfi_dark() && log_find("atomic", mark, "40.CTM=", NULL) < 0, "nor later, with no flip after it:\n%s", fk_log());
    bfi_run(&b);
    CHECK(bfi_wait_dark(1, 1000), "BFI runs again at its next flips:\n%s", fk_log());
    bfi_stop(&b);
    bfi_events_ok(&b, "a mode set");
    no_violations();
}

/* The game goes on with legacy flips, which cannot carry the colour: black is made by layer from then
 * on, and ctm's does not stay on the CRTC. */
static void scenario_bfi_ctm_legacy(void) {
    bfi_game b;
    int i, dark = 0;
    bfi_colour_start(&b, "ctm");
    CHECK(bfi_wait_dark(1, 1000), "black");
    b.atomic = 0;
    bfi_run(&b);
    CHECK(bfi_wait_dark(0, 500), "the first legacy frame takes the black CTM away:\n%s", fk_log());
    for (i = 0; i < 40; i++) {
        dark |= bfi_dark();
        sleep_ms(10);
    }
    CHECK(!dark && fk_log_count("map-dumb") == 1, "black is the black buffer from now on:\n%s", fk_log());
    bfi_stop(&b);
    bfi_events_ok(&b, "legacy after atomic");
    no_violations();
}

/* The game reinitialises its video during a ctm black refresh: the next device's frames are on the
 * same CRTC, and with no colour file nothing else would ever set its CTM. The EGL display first, which
 * takes the hook's buffers with it, then the device. */
static void scenario_bfi_ctm_reinit(void) {
    bfi_game b;
    int mark;
    bfi_colour_start(&b, "ctm");
    CHECK(bfi_wait_dark(1, 1000), "black");
    eglTerminate(fk_egl_display());
    CHECK(!bfi_dark(), "the colour is back before the display goes:\n%s", fk_log());
    mark = fk_log_lines();
    sleep_ms(150);
    CHECK(!bfi_dark() && fk_log_index("atomic", mark) < 0, "nothing of BFI's after it:\n%s", fk_log());
    gbm_device_destroy(b.g.gbm);
    no_violations();
}

/* The same with the device alone, as a game without an EGL display of its own has it. */
static void scenario_bfi_ctm_device(void) {
    bfi_game b;
    bfi_colour_start(&b, "ctm");
    drmModeRmFB(b.g.fd, b.g.fbs[0]);
    drmModeRmFB(b.g.fd, b.g.fbs[1]);
    CHECK(bfi_wait_dark(1, 1000), "black");
    gbm_device_destroy(b.g.gbm);
    CHECK(!bfi_dark(), "the colour is back before the device goes:\n%s", fk_log());
    CHECK(fk_blobs_live() == 0, "and the hook's blobs are gone (%d)", fk_blobs_live());
    sleep_ms(150);
    CHECK(!bfi_dark(), "no black refresh after it");
    no_violations();
}

static int bfi_set_mode(const bfi_game* b, uint32_t hz) {
    drmModeModeInfo mode;
    uint32_t conn = 70;
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = hz;
    return drmModeSetCrtc(b->g.fd, CRTC, b->g.fbs[0], 0, 0, &conn, 1, &mode);
}

/* A legacy game sets a mode and flips nothing for a while, then turns its CRTC off and on again. A
 * black flip refused there would count as a miss, and three turn BFI off for the launch. */
static void scenario_bfi_modeset(void) {
    bfi_game b;
    char seq[512];
    int busy = 0, mark;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 60000);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    bfi_stop(&b);
    CHECK(bfi_set_mode(&b, 50) == 0, "a new mode");
    mark = fk_log_lines();
    sleep_ms(300);
    CHECK(fk_log_index("flip", mark) < 0, "nothing is flipped over its frame until the game does:\n%s", fk_log());
    bfi_run(&b);
    sleep_ms(400);
    bfi_stop(&b);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 4, "BFI runs in the new mode (%s)", seq);
    CHECK(drmModeSetCrtc(b.g.fd, CRTC, 0, 0, 0, NULL, 0, NULL) == 0, "the CRTC off");
    mark = fk_log_lines();
    sleep_ms(300);
    CHECK(fk_log_index("flip", mark) < 0, "nothing is flipped on a CRTC that is off:\n%s", fk_log());
    CHECK(bfi_set_mode(&b, 50) == 0, "and on again");
    mark = fk_log_lines();
    bfi_run(&b);
    sleep_ms(500);
    bfi_stop(&b);
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 4, "BFI runs again (%s)", seq);
    bfi_events_ok(&b, "mode sets");
    no_violations();
}

/* The mode the cadence goes by is the one on the CRTC when BFI starts, not the one it stopped in. */
static void scenario_bfi_mode_while_off(void) {
    bfi_game b;
    char seq[512];
    int busy = 0, mark, flips;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 60000);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    sleep_ms(300);
    bfi_stop(&b);
    CHECK(bfi_set_mode(&b, 120) == 0, "a 120 Hz mode while BFI is off");
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    sleep_ms(100);
    mark = fk_log_lines();
    flips = bfi_count(&b.flips);
    b.period_ns = 16666667;
    bfi_run(&b);
    sleep_ms(1000);
    bfi_stop(&b);
    flips = bfi_count(&b.flips) - flips;
    bfi_sequence(&b, mark, seq, sizeof(seq), &busy);
    CHECK(count_char(seq, 'b') >= 10 && count_char(seq, 'c') * 10 >= flips * 8,
          "at 120 Hz the 60 fps frames are shown (%d of %d): %s", count_char(seq, 'c'), flips, seq);
    bfi_events_ok(&b, "a mode set while off");
    no_violations();
}

/* The vblank waits fail under a running game, its last event still to come: no wake-up event comes
 * either, so its events go with the commits until a wait works again. */
static void scenario_bfi_vblank_fails(void) {
    bfi_game b;
    int flips, mark;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 60000);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    fk_refuse_vblank(1);
    sleep_ms(100);
    flips = bfi_count(&b.flips);
    sleep_ms(500);
    CHECK(bfi_count(&b.flips) >= flips + 8, "no vblank to wait for: the game goes on (%d -> %d flips)", flips,
          bfi_count(&b.flips));
    fk_refuse_vblank(0);
    sleep_ms(1000); /* the next try is a second after the first failure */
    mark = fk_log_lines();
    flips = bfi_count(&b.flips);
    sleep_ms(1000);
    CHECK(fk_log_index("vblank", mark) >= 0, "the waits are tried again:\n%s", fk_log());
    CHECK(bfi_count(&b.flips) >= flips + 40, "the game has its own rate back, not the shown one: %d flips in 1 s",
          bfi_count(&b.flips) - flips);
    bfi_stop(&b);
    bfi_events_ok(&b, "vblank waits refused");
    no_violations();
}

/* RetroArch with triple buffering waits at the pause gate before it reads its last flip's event. The
 * time under the Quick Menu is not a sign that it reads the fd itself, and needs no thread awake. */
static void scenario_bfi_parked(void) {
    bfi_game b;
    int flips, mark;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 60000);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    __atomic_store_n(&b.park, 1, __ATOMIC_RELEASE);
    sleep_ms(100);
    write_settings("persist.gammaos.bfi.enable=false\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    sleep_ms(1200);
    mark = fk_log_lines();
    sleep_ms(200);
    CHECK(fk_log_index("vblank", mark) < 0 && fk_log_index("vblank-event", mark) < 0,
          "the thread sleeps while the event waits for the game:\n%s", fk_log());
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    sleep_ms(200);
    flips = bfi_count(&b.flips);
    __atomic_store_n(&b.park, 0, __ATOMIC_RELEASE);
    sleep_ms(1000);
    CHECK(bfi_count(&b.flips) >= flips + 40, "the game has its own rate, not the shown one: %d flips in 1 s",
          bfi_count(&b.flips) - flips);
    bfi_stop(&b);
    bfi_events_ok(&b, "parked");
    no_violations();
}

static void scenario_bfi_stale(void) {
    bfi_game b;
    int flips;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 60000);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(300);
    __atomic_store_n(&b.bypass, 1, __ATOMIC_RELAXED);
    sleep_ms(1000); /* 30 refreshes until the event counts as not taken, and time to spare */
    flips = bfi_count(&b.flips);
    sleep_ms(1000);
    flips = bfi_count(&b.flips) - flips;
    CHECK(flips >= 10 && flips <= 40, "it goes on, at the shown rate, about 30 fps: %d flips in 1 s", flips);
    bfi_stop(&b);
    bfi_events_ok(&b, "stale");
    no_violations();
}

/* The frame held when the game first calls drmHandleEvent has its own event; replaced before the vblank,
 * that event is still for the vblank, not for the next call. 10 Hz, right after a vblank: 0.1 s to go. */
static void scenario_bfi_first_drop(void) {
    bfi_game b;
    drmEventContext ctx;
    drmVBlank v;
    int64_t start, first = 0;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 0, 10000);
    memset(&ctx, 0, sizeof(ctx));
    ctx.version = 2;
    ctx.page_flip_handler = bfi_on_flip;
    sleep_ms(50);
    memset(&v, 0, sizeof(v));
    v.request.type = DRM_VBLANK_RELATIVE;
    v.request.sequence = 1;
    CHECK(drmWaitVBlank(b.g.fd, &v) == 0, "a vblank");
    start = mono_ns();
    CHECK(drmModePageFlip(b.g.fd, CRTC, b.g.fbs[0], EVENT, (void*)(uintptr_t)1) == 0, "the first flip");
    drmHandleEvent(b.g.fd, &ctx); /* nothing to read yet */
    CHECK(drmModePageFlip(b.g.fd, CRTC, b.g.fbs[1], EVENT, (void*)(uintptr_t)2) == 0, "the second, in its place");
    while (bfi_count(&b.events) < 2 && mono_ns() - start < 2000000000LL) {
        drmHandleEvent(b.g.fd, &ctx);
        if (first == 0 && bfi_count(&b.events) > 0) first = mono_ns() - start;
        usleep(200);
    }
    CHECK(first >= 50000000LL, "the dropped flip's event comes at the vblank (%.1f ms)", (double)first / 1e6);
    CHECK(b.got[0] && b.got[1] && bfi_count(&b.dups) == 0, "both flips have their events, once each");
    no_violations();
}

/* An atomic game whose commits set OUT_FENCE_PTR (the kernel writes the fence's fd into the game's
 * memory at the commit): a held copy would write it later, into memory the game may have reused, so
 * no such commit is held and BFI stays off for the launch. */
static void scenario_bfi_fence(void) {
    bfi_game b;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\n");
    dev_h700();
    bfi_game_start(&b, 1, 60000);
    b.fence = 1;
    b.period_ns = 16666667;
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(600);
    bfi_stop(&b);
    CHECK(bfi_count(&b.flips) >= 20, "the game runs: %d commits in 0.6 s", bfi_count(&b.flips));
    CHECK(bfi_count(&b.late_fences) == 0, "each commit's out-fence written at the call, never held (%d late)",
          bfi_count(&b.late_fences));
    CHECK(fk_log_count("dumb") == 0 && fk_log_count("vblank") == 0 && fk_log_count("vblank-event") == 0,
          "BFI off for the launch: no black buffer, no vblank wait:\n%s", fk_log());
    bfi_events_ok(&b, "fence");
    no_violations();
}

/* An atomic game that gives each frame a CTM of its own and destroys the blob at once, as the kernel
 * allows: a commit made later would name a blob that is gone. */
static void scenario_bfi_blob(void) {
    bfi_game b;
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\n");
    dev_h700();
    fk_crtc_colour(CRTC, 0);
    bfi_game_start(&b, 1, 60000);
    b.blob = 1;
    b.period_ns = 16666667;
    fk_strict_flips(1);
    sleep_ms(50);
    fk_log_clear();
    bfi_run(&b);
    sleep_ms(600);
    bfi_stop(&b);
    CHECK(bfi_count(&b.flips) >= 20, "the game runs: %d commits in 0.6 s", bfi_count(&b.flips));
    CHECK(fk_log_count("refused") == 0, "no commit names a blob that is gone:\n%s", fk_log());
    CHECK(fk_log_count("dumb") == 0 && fk_log_count("vblank") == 0, "BFI off for the launch:\n%s", fk_log());
    bfi_events_ok(&b, "blob");
    no_violations();
}

/* A held frame with a second plane (a video under the picture, say), whose framebuffer the game removes
 * before the frame is shown. 10 Hz, right after a vblank: the frame is held for 0.1 s. */
static void scenario_bfi_overlay_fb(void) {
    bfi_game b;
    drmModeAtomicReqPtr req;
    drmVBlank v;
    struct drm_mode_create_dumb cd;
    uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0}, fb = 0;
    char text[32];
    write_settings("persist.gammaos.bfi.enable=true\npersist.gammaos.bfi.mode=layer\npersist.gammaos.bfi.black_floor=0.1\n");
    dev_h700();
    bfi_game_start(&b, 1, 10000);
    memset(&cd, 0, sizeof(cd));
    cd.width = 640;
    cd.height = 480;
    cd.bpp = 32;
    drmIoctl(b.g.fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
    handles[0] = cd.handle;
    pitches[0] = cd.pitch;
    CHECK(drmModeAddFB2(b.g.fd, 640, 480, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0) == 0, "its buffer");
    sleep_ms(50);
    fk_log_clear();
    memset(&v, 0, sizeof(v));
    v.request.type = DRM_VBLANK_RELATIVE;
    v.request.sequence = 1;
    CHECK(drmWaitVBlank(b.g.fd, &v) == 0, "a vblank");
    req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, b.g.fbs[0]);
    drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
    drmModeAtomicAddProperty(req, 31, PROP_FB_ID, fb);
    drmModeAtomicAddProperty(req, 31, PROP_CRTC_ID, CRTC);
    CHECK(drmModeAtomicCommit(b.g.fd, req, EVENT | DRM_MODE_ATOMIC_NONBLOCK, (void*)(uintptr_t)1) == 0, "the frame");
    drmModeAtomicFree(req);
    drmModeRmFB(b.g.fd, fb);
    sleep_ms(400);
    snprintf(text, sizeof(text), "31.FB_ID=%u ", fb);
    CHECK(log_find("atomic", 0, text, NULL) < 0 && fk_log_count("refused") == 0,
          "the removed framebuffer is not committed:\n%s", fk_log());
    no_violations();
}

/* One frame of the kept atomic game while the stage serves one `lease` request. */
static int retarget_atomic_frame(game* g, stage_lease* st, int i) {
    pthread_t t;
    int r;
    memset(st->got, 0, sizeof(st->got));
    fk_log_clear();
    CHECK(pthread_create(&t, NULL, stage_lease_serve, st) == 0, "the stage's thread");
    r = atomic_flip(g, i, NULL);
    pthread_join(t, NULL);
    CHECK(strcmp(st->got, "lease") == 0, "the hook asked stage.sock for `lease`: '%s'", st->got);
    return r;
}

static void scenario_retarget_atomic(void) {
    char third_path[700];
    stage_lease st;
    game g;
    uint32_t second, w = 0, h = 0;
    int old_lease, new_lease, third, r;
    memset(&g, 0, sizeof(g));
    g.fd = retarget_start(&st, &old_lease, g.fbs);
    new_lease = st.lease_fd;
    fk_lease_file(old_lease);
    fk_lease_file(new_lease);
    CHECK(drmSetClientCap(g.fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0, "the game's atomic cap");
    fk_egl_make_game_current();
    CHECK(atomic_flip(&g, 1, NULL) == 0 && fk_plane_fb(PRIMARY) == g.fbs[1], "a commit on its lease:\n%s", fk_log());

    /* The lease is gone, and the stage has none to give: the game gets its own error, on its own fd. */
    fk_revoke_file(old_lease);
    st.lease_fd = -1;
    r = retarget_atomic_frame(&g, &st, 0);
    CHECK(r == -ENOENT && same_file(g.fd, old_lease), "no lease in the answer: the kernel's error (%d):\n%s", r, fk_log());

    sleep_ms(1100); /* TP_RETARGET_RETRY_NS */
    st.lease_fd = new_lease;
    r = retarget_atomic_frame(&g, &st, 0);
    CHECK(r == 0 && same_file(g.fd, new_lease), "the commit works on the new lease (%d):\n%s", r, fk_log());
    second = fk_plane_fb(PRIMARY);
    CHECK(second != g.fbs[0] && second != g.fbs[1] && fk_fb_size(second, &w, &h) && w == 640 && h == 480,
          "it shows the framebuffer made again there (%u):\n%s", second, fk_log());
    fk_log_clear();
    CHECK(atomic_flip(&g, 1, NULL) == 0 && fk_log_count("revoked") == 0 && fk_log_count("import") == 0,
          "the next commit asks nothing more:\n%s", fk_log());

    /* Kept running once more: the request made again names the third lease's copy, not the second's. */
    sleep_ms(1100);
    snprintf(third_path, sizeof(third_path), "%s/lease-third", s_dir);
    third = open(third_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    fk_lease_file(third);
    fk_revoke_file(new_lease);
    st.lease_fd = third;
    r = retarget_atomic_frame(&g, &st, 0);
    CHECK(r == 0 && same_file(g.fd, third), "the commit works on the third lease (%d):\n%s", r, fk_log());
    CHECK(fk_plane_fb(PRIMARY) != second && fk_plane_fb(PRIMARY) != g.fbs[0] && fk_plane_fb(PRIMARY) != 0,
          "and shows that lease's copy (%u, was %u):\n%s", fk_plane_fb(PRIMARY), second, fk_log());
    close(g.fd);
    close(old_lease);
    close(new_lease);
    close(third);
    close(st.listen_fd);
    no_violations();
}

/* The shader alone over a legacy game, until one of its buffers is flipped. */
static void shaded_game_start(game* g) {
    int i, mark;
    unsetenv("THIMSY_OVERLAY_SOCK");
    write_settings(kBuiltinOn);
    game_start(g, 640, 480);
    mark = fk_log_lines();
    for (i = 0; i < 100 && !shaded_flip_seen(g, mark); i++) {
        game_flip(g, i, EVENT);
        sleep_ms(20);
    }
    CHECK(shaded_flip_seen(g, mark), "the shader's scanout buffer is flipped:\n%s", fk_log());
}

static void scenario_flip_busy(void) {
    game g;
    int r;
    dev_h700();
    shaded_game_start(&g);
    fk_log_clear();
    fk_flip_busy(CRTC, 1);
    r = game_flip(&g, 0, EVENT);
    CHECK(r == -EBUSY && fk_log_count("flip") == 1, "refused as busy once, and the game told so (%d):\n%s", r, fk_log());
    fk_log_clear();
    CHECK(game_flip(&g, 0, EVENT) == 0 && shaded_flip_seen(&g, 0), "the frame sent again is shaded:\n%s", fk_log());
    no_violations();
}

static void scenario_mode_refused(void) {
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int n;
    dev_h700();
    shaded_game_start(&g);
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 640;
    mode.vdisplay = 480;
    mode.vrefresh = 75;
    fk_refuse_refresh(75);
    CHECK(drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode) != 0, "a mode set the kernel refuses");
    /* The game stands still, and the shader is turned off: its last frame is put back with the last
     * mode that worked. */
    fk_log_clear();
    write_settings(kShaderOff);
    for (n = 0; n < 150 && fk_log_count("setcrtc") == 0; n++) sleep_ms(20);
    CHECK(log_find("setcrtc", 0, "640x480 @60", NULL) >= 0 && log_find("setcrtc", 0, "@75", NULL) < 0,
          "the mode set again is the one that runs:\n%s", fk_log());

    /* The game turns its CRTC off: a settings change lights nothing. */
    CHECK(drmModeSetCrtc(g.fd, CRTC, 0, 0, 0, NULL, 0, NULL) == 0, "the CRTC off");
    fk_log_clear();
    write_settings(kBuiltinOn);
    sleep_ms(600);
    CHECK(fk_log_count("setcrtc") == 0 && fk_plane_fb(PRIMARY) == 0, "and it stays off:\n%s", fk_log());
    no_violations();
}

static void scenario_second_gbm(void) {
    game g;
    struct gbm_device* second;
    int i, mark;
    dev_h700();
    shaded_game_start(&g); /* the ring is on the first device */
    second = gbm_create_device(g.fd);
    CHECK(second != NULL, "a second device on the same fd");
    gbm_device_destroy(g.gbm);
    CHECK(fk_gbm_live_bos() == 0, "the ring was freed before its device (%d left)", fk_gbm_live_bos());
    /* The game goes on with the second one: its frames are shaded again, from buffers made there. */
    mark = fk_log_lines();
    for (i = 0; i < 100 && !shaded_flip_seen(&g, mark); i++) {
        game_flip(&g, i, EVENT);
        sleep_ms(20);
    }
    CHECK(shaded_flip_seen(&g, mark), "shaded on the second device:\n%s", fk_log());
    gbm_device_destroy(second);
    CHECK(fk_gbm_live_bos() == 0, "and freed before it too (%d left)", fk_gbm_live_bos());
    no_violations();
}

/* Swaps and flips until a swap was drawn over (path S2: the pass before the real swap). */
static int s2_drawn(game* g, int tries) {
    int i;
    for (i = 0; i < tries; i++) {
        int draw;
        fk_log_clear();
        CHECK(game_flip(g, i, EVENT) == 0, "the game flips");
        draw = log_find("gl-draw", 0, NULL, NULL);
        if (draw >= 0 && log_find("swap", draw, NULL, NULL) > draw) return 1;
        sleep_ms(20);
    }
    return 0;
}

static void scenario_shade_s2(void) {
    game g;
    char dir[600], path[600];
    int i, still = 1;
    unsetenv("THIMSY_OVERLAY_SOCK"); /* the shader alone */
    snprintf(dir, sizeof(dir), "%s/cache", s_dir);
    mkdir(dir, 0700);
    setenv("THIMSY_SHADER_CACHE", dir, 1);
    write_settings(kBuiltinOn);
    dev_h700();
    fk_egl_no_surfaceless();
    game_start(&g, 640, 480);
    CHECK(s2_drawn(&g, 100), "the shader draws before the game's swap:\n%s", fk_log());
    CHECK(!shaded_flip_seen(&g, 0) && fk_gbm_live_bos() == 0, "and the game's own buffer is flipped:\n%s", fk_log());

    /* The game makes its context again (a new window): the chain is built in that one. */
    eglDestroyContext(fk_egl_display(), eglGetCurrentContext());
    fk_egl_make_game_current();
    CHECK(s2_drawn(&g, 100), "shaded in the new context:\n%s", fk_log());

    /* A custom preset whose bundle is not there: the shader before it goes on. */
    snprintf(path, sizeof(path), "%s/run/sys.thimsy.shader.bundle", s_dir);
    write_text_file(path, "surface:" BUNDLE_KEY);
    write_settings(kCustomOn);
    sleep_ms(400);
    for (i = 0; i < 10; i++) still = s2_drawn(&g, 1) && still;
    CHECK(still, "each frame is still drawn over:\n%s", fk_log());
    no_violations();
}

static const scenario kScenarios[] = {
    {"hidden", scenario_hidden},   {"path_a", scenario_path_a}, {"gate_solo", scenario_gate_solo},
    {"demotion", scenario_demotion}, {"x_name", scenario_x_name}, {"path_b", scenario_path_b},
    {"demotion_up", scenario_demotion_up},
    {"path_d", scenario_path_d},   {"modeset", scenario_modeset}, {"afbc", scenario_afbc},
    {"reinit", scenario_reinit},   {"gate_listener", scenario_gate_listener},
    {"reinit_paused", scenario_reinit_paused}, {"sets_again", scenario_sets_again},
    {"afbc_refused", scenario_afbc_refused},   {"afbc_silent", scenario_afbc_silent},
    {"rescue_no_memory", scenario_rescue_no_memory}, {"demotion_b", scenario_demotion_b},
    {"down_refused", scenario_down_refused},   {"primary_refused", scenario_primary_refused},
    {"game_refused", scenario_game_refused},   {"two_screens", scenario_two_screens},
    {"two_screens_atomic", scenario_two_screens_atomic},
    {"modeset_vblank", scenario_modeset_vblank}, {"flood", scenario_flood},
    {"plane_rect", scenario_plane_rect}, {"no_float", scenario_no_float},
    {"output_filter", scenario_output_filter}, {"output_gone", scenario_output_gone},
    {"output_none", scenario_output_none},     {"colour", scenario_colour},
    {"stack", scenario_stack},                 {"stack_mismatch", scenario_stack_mismatch},
    {"stack_mismatch_caps", scenario_stack_mismatch_caps}, {"stack_caps_first", scenario_stack_caps_first},
    {"stack_busy", scenario_stack_busy},
    {"stack_turned", scenario_stack_turned},   {"stack_colour", scenario_stack_colour},
    {"colour_dim", scenario_colour_dim},       {"colour_atomic", scenario_colour_atomic},
    {"refresh_lock", scenario_refresh_lock},
    {"refresh_missing", scenario_refresh_missing}, {"refresh_off", scenario_refresh_off},
    {"docked", scenario_docked},               {"docked_busy", scenario_docked_busy},
    {"target", scenario_target},               {"follow", scenario_follow},
    {"shot", scenario_shot},                   {"shot_scaled", scenario_shot_scaled},
    {"shot_turned", scenario_shot_turned},
    {"turn", scenario_turn},                   {"turn_shaded", scenario_turn_shaded},
    {"turn_landscape", scenario_turn_landscape},
    {"turn_live", scenario_turn_live},         {"turn_live_port", scenario_turn_live_port},
    {"turn_live_geometry", scenario_turn_live_geometry}, {"turn_live_scaled", scenario_turn_live_scaled},
    {"rescue_a", scenario_rescue_a},           {"rescue_d", scenario_rescue_d},
    {"rescue_modeset", scenario_rescue_modeset}, {"vulkan_gone", scenario_vulkan_gone},
    {"rescue_overlay_modeset", scenario_rescue_overlay_modeset},
    {"rescue_overlay_modeset_hidden", scenario_rescue_overlay_modeset_hidden},
    {"lease_open", scenario_lease_open},       {"osk_overlay_gone", scenario_osk_overlay_gone},
    {"bfi_off", scenario_bfi_off},             {"bfi_legacy", scenario_bfi_legacy},
    {"bfi_atomic_120", scenario_bfi_atomic_120}, {"bfi_ctm", scenario_bfi_ctm},
    {"bfi_stops_legacy", scenario_bfi_stops_legacy}, {"bfi_stops_atomic", scenario_bfi_stops_atomic},
    {"bfi_bypass", scenario_bfi_bypass},       {"bfi_toggle", scenario_bfi_toggle},
    {"bfi_rescue_link", scenario_bfi_rescue_link}, {"bfi_banner", scenario_bfi_banner},
    {"bfi_fence", scenario_bfi_fence},
    {"bfi_blob", scenario_bfi_blob},         {"bfi_overlay_fb", scenario_bfi_overlay_fb},
    {"bfi_ctm_stalled", scenario_bfi_ctm_stalled}, {"bfi_gamma_stalled", scenario_bfi_gamma_stalled},
    {"bfi_ctm_modeset", scenario_bfi_ctm_modeset}, {"bfi_ctm_legacy", scenario_bfi_ctm_legacy},
    {"bfi_ctm_reinit", scenario_bfi_ctm_reinit}, {"bfi_ctm_device", scenario_bfi_ctm_device},
    {"bfi_modeset", scenario_bfi_modeset}, {"bfi_mode_while_off", scenario_bfi_mode_while_off},
    {"bfi_vblank_fails", scenario_bfi_vblank_fails}, {"bfi_parked", scenario_bfi_parked},
    {"bfi_stale", scenario_bfi_stale},       {"bfi_first_drop", scenario_bfi_first_drop},
    {"retarget", scenario_retarget},         {"retarget_bfi", scenario_retarget_bfi},
    {"fork", scenario_fork},                 {"loader", scenario_loader},
    {"junk", scenario_junk},                 {"reconnect", scenario_reconnect},
    {"colour_docked", scenario_colour_docked}, {"refresh_refused", scenario_refresh_refused},
    {"refresh_refused_atomic", scenario_refresh_refused_atomic}, {"bfi_menu", scenario_bfi_menu},
    {"retarget_atomic", scenario_retarget_atomic}, {"flip_busy", scenario_flip_busy},
    {"retarget_moved", scenario_retarget_moved}, {"retarget_moved_panel", scenario_retarget_moved_panel},
    {"retarget_moved_atomic", scenario_retarget_moved_atomic},
    {"retarget_moved_refused", scenario_retarget_moved_refused},
    {"retarget_moved_no_copy", scenario_retarget_moved_no_copy},
    {"retarget_other_tv", scenario_retarget_other_tv},
    {"mode_refused", scenario_mode_refused},   {"second_gbm", scenario_second_gbm},
    {"shade_s2", scenario_shade_s2},
};

/* Every THIMSY_* variable of the caller's goes: run from inside a staged game, the scenarios would
 * find its overlay, its lease and its output. What the Makefile and a debugging run set stays. */
static void scrub_env(void) {
    char** e = environ;
    while (e != NULL && *e != NULL) {
        const char* eq = strchr(*e, '=');
        char name[64];
        const size_t n = eq != NULL ? (size_t)(eq - *e) : 0;
        if (strncmp(*e, "THIMSY_", 7) != 0 || n == 0 || n >= sizeof(name)) {
            e++;
            continue;
        }
        memcpy(name, *e, n);
        name[n] = '\0';
        if (strcmp(name, "THIMSY_SHADERS_DIR") == 0 || strcmp(name, "THIMSY_PLANE_DEBUG") == 0 || unsetenv(name) != 0)
            e++;
    }
}

int main(int argc, char** argv) {
    char base[] = "/tmp/tp-shell-XXXXXX";
    size_t i;
    int failed = 0, run = 0;
    scrub_env();
    if (mkdtemp(base) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    for (i = 0; i < sizeof(kScenarios) / sizeof(kScenarios[0]); i++) {
        pid_t pid;
        int status = 0;
        if (argc > 1 && strcmp(argv[1], kScenarios[i].name) != 0) continue;
        run++;
        pid = fork();
        if (pid == 0) {
            char run_dir[600], persist[600], colour[600];
            snprintf(s_dir, sizeof(s_dir), "%s/%s", base, kScenarios[i].name);
            mkdir(s_dir, 0700);
            snprintf(run_dir, sizeof(run_dir), "%s/run", s_dir);
            mkdir(run_dir, 0700);
            snprintf(persist, sizeof(persist), "%s/persist.props", s_dir);
            setenv("THIMSY_RUN_DIR", run_dir, 1);
            setenv("THIMSY_PERSIST_FILE", persist, 1);
            snprintf(colour, sizeof(colour), "%s/colour", s_dir);
            setenv("THIMSY_COLOUR_FILE", colour, 1);
            alarm(30);
            kScenarios[i].run();
            fprintf(stderr, "%s: %d checks, %d failed\n", kScenarios[i].name, s_tests, s_failed);
            fflush(stderr);
            _exit(s_failed || s_tests == 0 ? 1 : 0);
        }
        if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            failed++;
            fprintf(stderr, "scenario %s FAILED (status 0x%x)\n", kScenarios[i].name, (unsigned)status);
        }
    }
    if (run == 0) {
        fprintf(stderr, "no scenario is called '%s'\n", argc > 1 ? argv[1] : "");
        return 2;
    }
    printf("%d scenarios, %d failed\n", run, failed);
    return failed ? 1 : 0;
}
