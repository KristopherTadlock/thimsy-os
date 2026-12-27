/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's core tests (make check): the framebuffer table, the shader's decisions, turned and
 * stacked panels, Black Frame Insertion, the display lease and its re-target, on an injected clock. No
 * libdrm, EGL or GL: the hook itself runs against a fake KMS in shell_test.c.
 */
#define _GNU_SOURCE /* O_CLOEXEC and O_PATH, for the lease test */
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bfi.h"
#include "core/fbtable.h"
#include "core/lease.h"
#include "core/retarget.h"
#include "core/shadestate.h"
#include "core/turn.h"
#include "core/turn_plane.h"
#include "core/stack.h"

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

static tp_fb fb_of(uint32_t id) {
    tp_fb fb;
    memset(&fb, 0, sizeof(fb));
    fb.fb_id = id;
    fb.width = 640;
    fb.height = 480;
    fb.format = 0x34325258; /* XR24 */
    fb.handles[0] = id + 100;
    fb.pitches[0] = 2560;
    return fb;
}

static void test_fbtable(void) {
    tp_fbtable t;
    tp_fb dropped, removed, in;
    tp_fb* rec;
    uint32_t gen1;
    int i;
    tp_fbtable_init(&t);
    in = fb_of(5);
    rec = tp_fbtable_add(&t, &in, &dropped);
    CHECK(rec && !dropped.in_use && rec->generation != 0, "add");
    gen1 = rec->generation;
    rec->cookie = 7; /* the shell imported it */
    /* The kernel reuses ids: re-adding 5 hands back the old import and starts a new generation. */
    rec = tp_fbtable_add(&t, &in, &dropped);
    CHECK(dropped.in_use && dropped.cookie == 7, "a reused id gives the stale import back to free");
    CHECK(rec->cookie == 0 && rec->generation != gen1, "a reused id is never served from the old import");
    CHECK(tp_fbtable_find(&t, 5) == rec && tp_fbtable_find(&t, 6) == NULL, "find");
    CHECK(tp_fbtable_remove(&t, 5, &removed) && removed.fb_id == 5 && tp_fbtable_find(&t, 5) == NULL, "remove");
    CHECK(!tp_fbtable_remove(&t, 5, &removed), "remove twice");
    /* Full: the least recently used goes. */
    for (i = 1; i <= TP_FB_MAX; i++) {
        in = fb_of((uint32_t)i);
        tp_fbtable_add(&t, &in, &dropped);
        CHECK(!dropped.in_use, "room for %d", i);
    }
    tp_fbtable_find(&t, 1); /* 1 is used again; 2 is now the oldest */
    in = fb_of(99);
    tp_fbtable_add(&t, &in, &dropped);
    CHECK(dropped.in_use && dropped.fb_id == 2, "LRU eviction drops %u", dropped.fb_id);
    in = fb_of(0);
    CHECK(tp_fbtable_add(&t, &in, &dropped) == NULL, "id 0 is not a framebuffer");
    CHECK(tp_legacy_format(24, 32) == 0x34325258 && tp_legacy_format(16, 16) == 0x36314752 && tp_legacy_format(8, 8) == 0,
          "legacy formats");
}

static ts_settings settings_on(gs_type type) {
    ts_settings s;
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.type = type;
    return s;
}

static void test_actions(void) {
    tp_shade_state st;
    ts_settings s = settings_on(GS_TYPE_CRT_SIMPLE);
    const char* why;
    tp_shade_init(&st, 0);
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_SHADE, "S1 shades at the flip");
    CHECK(tp_shade_swap_action(&st, &s) == TP_DO_PASS, "S1 leaves the swap alone");
    CHECK(tp_shade_flip_action(&st, &s, 0, 1) == TP_DO_PASS, "no display known yet: pass through");
    s.enabled = 0;
    s.type = GS_TYPE_OFF;
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_PASS && !tp_shade_wanted(&s, &why), "off passes through");
    s = settings_on(GS_TYPE_CUSTOM_VK);
    CHECK(!tp_shade_wanted(&s, &why) && strstr(why, "no custom preset"), "custom with nothing chosen");
    strcpy(s.custom_preset, "/x.slangp");
    CHECK(!tp_shade_wanted(&s, &why) && strstr(why, "not compiled"), "custom not compiled yet");
    strcpy(s.bundle, "/storage/.cache/thimsy/shaders/abc");
    CHECK(tp_shade_wanted(&s, &why), "custom with a bundle");
    s = settings_on(GS_TYPE_4X3_CROPPED);
    s.crop_skipped = 1;
    CHECK(!tp_shade_wanted(&s, &why), "an excluded package");
    s = settings_on(GS_TYPE_UNKNOWN);
    CHECK(!tp_shade_wanted(&s, &why), "an unknown type");
    s = settings_on(GS_TYPE_CRT_SIMPLE);
    st.owned_by_sdl = 1;
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_PASS, "SDL shades itself under copy (i)");
    st.owned_by_sdl = 0;
    tp_shade_demote(&st, TP_PATH_S2, "refused");
    CHECK(st.path == TP_PATH_S2 && strcmp(st.reason, "refused") == 0, "demoted to S2");
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_PASS && tp_shade_swap_action(&st, &s) == TP_DO_SHADE,
          "S2 shades at the swap");
    tp_shade_demote(&st, TP_PATH_S1, "never up");
    CHECK(st.path == TP_PATH_S2, "a launch never moves back up");
    tp_shade_demote(&st, TP_PATH_NONE, "gone");
    CHECK(tp_shade_swap_action(&st, &s) == TP_DO_PASS, "none shades nothing");
}

static void test_reshade_and_free(void) {
    tp_shade_state st;
    const int64_t ms = 1000000;
    tp_shade_init(&st, 1);
    CHECK(st.reshade_interval_ns == 50 * ms, "G31's menu cap is 20 Hz");
    CHECK(!tp_shade_should_reshade(&st, 1000 * ms, 2, 1), "no game frame yet");
    tp_shade_note_flip(&st, 1000 * ms, 1);
    st.settings_shown = 1;
    CHECK(st.frame_count == 1 && st.ring_on_screen, "a shaded flip counts a frame");
    CHECK(!tp_shade_should_reshade(&st, 1010 * ms, 2, 1), "the game is flipping: its next flip shows it");
    CHECK(tp_shade_should_reshade(&st, 1040 * ms, 2, 1), "paused for two frame periods: re-shade");
    CHECK(!tp_shade_should_reshade(&st, 1040 * ms, 1, 1), "the screen already shows these settings");
    st.last_reshade_ns = 1040 * ms;
    CHECK(!tp_shade_should_reshade(&st, 1060 * ms, 3, 1), "the menu's cap limits re-shades");
    CHECK(tp_shade_should_reshade(&st, 1100 * ms, 3, 1), "after the cap");
    st.settings_shown = 3; /* the re-shade that asked for the new shader drew with the one before */
    CHECK(!tp_shade_should_reshade(&st, 1100 * ms, 3, 1), "while it compiles there is nothing new to show");
    tp_shade_note_compiled(&st, 3);
    CHECK(tp_shade_should_reshade(&st, 1100 * ms, 3, 1), "compiled while the game is paused: re-shade with it");
    CHECK(!tp_shade_should_reshade(&st, 1010 * ms, 3, 1), "compiled while the game flips: its next flip takes it");
    st.settings_shown = 1;
    CHECK(tp_shade_should_reshade(&st, 1100 * ms, 3, 0), "off with a hook buffer on screen: the game's frame goes back");
    st.ring_on_screen = 0;
    CHECK(!tp_shade_should_reshade(&st, 1100 * ms, 3, 0), "off with the game's own frame on screen: no modeset");
    CHECK(tp_shade_should_reshade(&st, 1100 * ms, 3, 1), "on with the game's frame on screen: shade it");
    st.ring_on_screen = 1;
    /* Freeing: 10 s after off, and only once no hook buffer is on screen. */
    st.resources_live = 1;
    tp_shade_note_settings(&st, 2000 * ms, 0);
    CHECK(!tp_shade_should_free(&st, 13000 * ms), "a hook buffer is still on screen");
    tp_shade_note_flip(&st, 2100 * ms, 0);
    CHECK(!tp_shade_should_free(&st, 11000 * ms), "not 10 s yet");
    CHECK(tp_shade_should_free(&st, 12000 * ms), "10 s after off");
    CHECK(!tp_shade_should_free_s2(&st, 11000 * ms, 0) && tp_shade_should_free_s2(&st, 12000 * ms, 0),
          "S2's chain: 10 s after off");
    CHECK(!tp_shade_should_free_s2(&st, 12000 * ms, 1), "S2's chain: not while on");
    tp_shade_note_settings(&st, 12500 * ms, 1);
    CHECK(!tp_shade_should_free(&st, 30000 * ms), "back on");
    CHECK(!tp_shade_should_free_s2(&st, 30000 * ms, 0), "S2's chain: back on resets the clock");
    /* The game reinitialises video: everything the hook held is gone, nothing is re-shaded until
     * the game flips a frame of its new set, and the path is kept. */
    st.ring_on_screen = 1;
    tp_shade_note_teardown(&st);
    CHECK(st.path == TP_PATH_S1 && !st.resources_live && !st.ring_on_screen, "teardown frees, keeps the path");
    CHECK(!tp_shade_should_reshade(&st, 40000 * ms, 9, 1), "teardown: no re-shade of a frame from the old device");
    tp_shade_note_flip(&st, 41000 * ms, 0);
    CHECK(tp_shade_should_reshade(&st, 41100 * ms, 9, 1), "a frame of the new set can be re-shaded");
}

static void test_report_and_rotation(void) {
    tp_shade_state st;
    char line[256];
    tp_shade_init(&st, 0);
    tp_shade_report_line(&st, line, sizeof(line));
    CHECK(strcmp(line, "shader ok \n") == 0, "ok line: '%s'", line);
    st.status = GS_STATUS_PASSES;
    st.status_passes = 12;
    strcpy(st.reason, "too\nbig");
    tp_shade_report_line(&st, line, sizeof(line));
    CHECK(strcmp(line, "shader passes:12 too big\n") == 0, "passes line: '%s'", line);
    CHECK(tp_panel_rotation(NULL) == 0, "THIMSY_PANEL_ROTATION unset");
    CHECK(tp_plane_rotation_cw(1) == 0 && tp_plane_rotation_cw(2) == 270 && tp_plane_rotation_cw(8) == 90 &&
              tp_plane_rotation_cw(4) == 180 && tp_plane_rotation_cw(0x31) == 180 && tp_plane_rotation_cw(0x11) == 0,
          "DRM's counter-clockwise rotation as the clockwise picture-to-panel turn");
    CHECK(ts_shader_rotation(90, tp_plane_rotation_cw(8)) == 0, "a plane that rotates the picture leaves the shader unrotated");
}

/* tests/fixtures/panel_rotation.txt (THIMSY_PLANE_FIXTURES names the folder): the environment's
 * counter-clockwise value as shade_core's clockwise rotation, anchored on real panels. */
static void test_panel_rotation_fixture(void) {
    char path[1024], line[256];
    const char* dir = getenv("THIMSY_PLANE_FIXTURES");
    FILE* f;
    int lineno = 0, envs = 0, panels = 0;
    snprintf(path, sizeof(path), "%s/panel_rotation.txt", dir && *dir ? dir : "tests/fixtures");
    f = fopen(path, "r");
    CHECK(f != NULL, "cannot read %s", path);
    if (f == NULL) return;
    while (fgets(line, sizeof(line), f)) {
        char value[32], name[32];
        int want, pw, ph, dt, env, x, y;
        lineno++;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "env %31s -> %d", value, &want) == 2) {
            envs++;
            CHECK(tp_panel_rotation(value) == want, "panel_rotation.txt:%d: '%s' gave %d", lineno, value,
                  tp_panel_rotation(value));
        } else if (sscanf(line, "panel %31s %d %d %d -> %d %d %d", name, &pw, &ph, &dt, &env, &x, &y) == 7) {
            char env_text[16];
            int rot, lw, lh;
            ts_vec2 corner;
            panels++;
            snprintf(env_text, sizeof(env_text), "%d", env);
            rot = tp_panel_rotation(env_text);
            CHECK(rot == dt, "panel_rotation.txt:%d: %s shades at %d, not its device tree's %d", lineno, name, rot, dt);
            ts_logical_size(rot, pw, ph, &lw, &lh);
            corner = ts_affine_apply(ts_logical_to_panel(rot, lw, lh), 0.0f, 0.0f);
            CHECK(corner.x == (float)x && corner.y == (float)y, "panel_rotation.txt:%d: %s: the picture's corner at %g %g",
                  lineno, name, corner.x, corner.y);
        } else {
            CHECK(0, "panel_rotation.txt:%d: unreadable", lineno);
        }
    }
    fclose(f);
    CHECK(envs > 0 && panels > 0, "panel_rotation.txt has env and panel lines");
}

/* tests/fixtures/turn_planes.txt: the rules Thimsy's SDL has a copy of. */
static void test_turn_plane_fixture(void) {
    static const uint32_t kXrgb = 0x34325258;
    char path[1024], line[512];
    const char* dir = getenv("THIMSY_PLANE_FIXTURES");
    FILE* f;
    int lineno = 0, n[3] = {0, 0, 0};
    snprintf(path, sizeof(path), "%s/turn_planes.txt", dir && *dir ? dir : "tests/fixtures");
    f = fopen(path, "r");
    CHECK(f != NULL, "cannot read %s", path);
    if (f == NULL) return;
    while (fgets(line, sizeof(line), f)) {
        unsigned supported, want, pitch;
        unsigned long long mod;
        int cw, crtc, at = 0;
        const char* l = line;
        lineno++;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(l, "rotation %d %x -> %x", &cw, &supported, &want) == 3 ||
            sscanf(l, "rotation hook %d %x -> %x", &cw, &supported, &want) == 3) {
            n[0]++;
            CHECK(tp_tp_rotation(cw, supported) == want, "turn_planes.txt:%d: %x", lineno, tp_tp_rotation(cw, supported));
        } else if (sscanf(l, "modifier %llx %d %u -> %u", &mod, &cw, &pitch, &want) == 4) {
            n[1]++;
            CHECK(tp_tp_modifier_ok(mod, cw, pitch) == (int)want, "turn_planes.txt:%d", lineno);
        } else if (sscanf(l, "planes %d %d :%n", &crtc, &cw, &at) == 2 && at > 0) {
            tp_tp_plane p[8];
            int count = 0, order[8], got, i, step = 0;
            char list[128] = "", expect[128] = "";
            size_t len = 0;
            memset(p, 0, sizeof(p));
            for (l += at; count < 8 && sscanf(l, " %u/%d/%x/%x/%llu%n", &p[count].id, &p[count].type, &p[count].possible_crtcs,
                                               &p[count].rotations, &mod, &step) == 5;
                 l += step) {
                p[count].zpos = mod;
                p[count].formats = &kXrgb;
                p[count].format_count = 1;
                count++;
            }
            n[2]++;
            got = tp_tp_rank(p, count, crtc, 40, cw, kXrgb, 0, 0, 640, order, 8);
            for (i = 0; i < got; i++) len += (size_t)snprintf(list + len, sizeof(list) - len, " %u", p[order[i]].id);
            if (got == 0) snprintf(list, sizeof(list), " none");
            l = strstr(line, "->");
            snprintf(expect, sizeof(expect), "%s", l != NULL ? l + 2 : "");
            expect[strcspn(expect, "\r\n")] = '\0';
            CHECK(strcmp(list, expect) == 0, "turn_planes.txt:%d: got%s", lineno, list);
        } else {
            CHECK(0, "turn_planes.txt:%d: unreadable", lineno);
        }
    }
    fclose(f);
    CHECK(n[0] > 0 && n[1] > 0 && n[2] > 0, "turn_planes.txt has rotation, modifier and planes lines");
}

/* The turn by a plane (core/turn_plane.h): what the fixture does not hold. */
static void test_turn_plane(void) {
    static const uint32_t kXr = 0x34325258, kAr = 0x34325241, kAb = 0x34324241;
    static const uint64_t kAfbc = 0x0800000000000041ULL;
    const tp_tp_pair pairs[] = {{kAr, kAfbc}, {kAb, kAfbc}, {kXr, 0}, {kAr, 0}};
    uint64_t blob[64], own[8], out[8], mods[8];
    uint32_t formats[8];
    tp_tp_plane p[3];
    int order[3], n;
    size_t size;
    CHECK(tp_tp_path_from(NULL) == TP_TP_PATH_AUTO && tp_tp_path_from("plane") == TP_TP_PATH_PLANE &&
              tp_tp_path_from("overlay") == TP_TP_PATH_OVERLAY && tp_tp_path_from("copy") == TP_TP_PATH_COPY &&
              tp_tp_path_from("other") == TP_TP_PATH_AUTO,
          "THIMSY_TURN_PATH");
    /* The blob the program is told, read back. */
    size = tp_tp_in_formats(pairs, 4, NULL, 0);
    CHECK(size > 0 && size <= sizeof(blob), "the blob's size: %zu", size);
    memset(blob, 0xff, sizeof(blob));
    CHECK(tp_tp_in_formats(pairs, 4, blob, size - 1) == size && blob[0] == ~0ULL, "nothing written into too little");
    CHECK(tp_tp_in_formats(pairs, 4, blob, sizeof(blob)) == size, "written");
    memset(p, 0, sizeof(p));
    p[0].in_formats = blob;
    p[0].in_formats_len = size;
    CHECK(tp_tp_accepts(&p[0], kAr, kAfbc, 1) && tp_tp_accepts(&p[0], kXr, 0, 1) && tp_tp_accepts(&p[0], kXr, 0, 0) &&
              !tp_tp_accepts(&p[0], kXr, kAfbc, 1) && !tp_tp_accepts(&p[0], kAb, 0, 1) && !tp_tp_accepts(&p[0], 1, 0, 1),
          "the pairs, and no others");
    n = tp_tp_formats(&p[0], formats, 8);
    CHECK(n == 3 && formats[0] == kAr && formats[1] == kAb && formats[2] == kXr, "its formats: %d", n);
    n = tp_tp_modifiers(&p[0], kAr, 0, 0, mods, 8);
    CHECK(n == 2 && mods[0] == kAfbc && mods[1] == 0, "a format's modifiers: %d", n);
    n = tp_tp_modifiers(&p[0], kAr, 90, 720, mods, 8);
    CHECK(n == 1 && mods[0] == 0, "at a quarter turn of 720 pixels, without AFBC: %d", n);
    p[1] = p[0];
    p[1].in_formats_len = size - 8;
    CHECK(!tp_tp_accepts(&p[1], kAr, 0, 1) && tp_tp_formats(&p[1], formats, 8) == 0, "a blob cut short lists nothing");
    p[1].in_formats = NULL;
    p[1].formats = &kXr;
    p[1].format_count = 1;
    CHECK(tp_tp_accepts(&p[1], kXr, 0, 1) && !tp_tp_accepts(&p[1], kXr, kAfbc, 1) &&
              tp_tp_modifiers(&p[1], kXr, 0, 0, mods, 8) == 1 && mods[0] == 0,
          "a plane without IN_FORMATS: linear");
    /* A plane that shows another CRTC's picture, and one that does not take the buffer. */
    p[0].id = 51;
    p[1].id = 52;
    p[2] = p[0];
    p[2].id = 53;
    p[0].possible_crtcs = p[1].possible_crtcs = p[2].possible_crtcs = 3;
    p[0].rotations = p[1].rotations = p[2].rotations = 0xf;
    p[2].crtc_id = 45;
    CHECK(tp_tp_rank(p, 3, 0, 40, 90, kAr, kAfbc, 1, 640, order, 3) == 1 && order[0] == 0,
          "neither the busy plane nor the linear one for an AFBC buffer");
    CHECK(tp_tp_rank(p, 3, 0, 45, 90, kAr, kAfbc, 1, 640, order, 3) == 2, "busy only for another CRTC");
    CHECK(tp_tp_rank(p, 3, 0, 40, 90, kAr, kAfbc, 1, 720, order, 3) == 0 &&
              tp_tp_rank(p, 3, 0, 40, 180, kAr, kAfbc, 1, 720, order, 3) == 1,
          "720 pixels of AFBC: half a turn, never a quarter");
    CHECK(tp_tp_rank(p, 3, 32, 40, 90, kAr, kAfbc, 1, 640, order, 3) == 0, "no such CRTC");
    /* Where the picture goes: a full 640x480 frame on the 480x640 panel. */
    tp_tp_rects(270, 0, 640, 480, 480, 640, NULL, 0, out);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == (uint64_t)640 << 16 && out[3] == (uint64_t)480 << 16 && out[4] == 0 &&
              out[5] == 0 && out[6] == 480 && out[7] == 640,
          "the whole frame on the whole panel: %llu %llu", (unsigned long long)out[6], (unsigned long long)out[7]);
    /* The program's own rectangle, 320x240 at 80,0 of the 640x480 it sees, 480x360 large. */
    memset(own, 0, sizeof(own));
    own[2] = (uint64_t)320 << 16;
    own[3] = (uint64_t)240 << 16;
    own[4] = 80;
    own[6] = 480;
    own[7] = 360;
    tp_tp_rects(270, 0, 640, 480, 480, 640, own, 1, out);
    CHECK(out[2] == own[2] && out[3] == own[3] && out[4] == 0 && out[5] == 80 && out[6] == 360 && out[7] == 480,
          "its rectangle turned with it: %llu %llu %llu %llu", (unsigned long long)out[4], (unsigned long long)out[5],
          (unsigned long long)out[6], (unsigned long long)out[7]);
    tp_tp_rects(90, 0, 640, 480, 480, 640, own, 1, out);
    CHECK(out[4] == 120 && out[5] == 80 && out[6] == 360 && out[7] == 480, "the other quarter turn");
    tp_tp_rects(180, 0, 640, 480, 640, 480, own, 1, out);
    CHECK(out[4] == 80 && out[5] == 120 && out[6] == 480 && out[7] == 360, "half a turn");
    /* A live turn back to the panel's own orientation: fitted, 480x360 in the middle. */
    tp_tp_rects(270, 90, 640, 480, 480, 640, NULL, 0, out);
    CHECK(out[4] == 0 && out[5] == 140 && out[6] == 480 && out[7] == 360, "live: %llu %llu %llu %llu",
          (unsigned long long)out[4], (unsigned long long)out[5], (unsigned long long)out[6], (unsigned long long)out[7]);
}

/* The turned copy (ORIENT D4c, core/turn.h). */
static void test_turn(void) {
    static const int kDeg[] = {90, 180, 270};
    char name[32];
    uint64_t in[8], out[8];
    tp_turn_box b;
    size_t k;
    /* Only on the session's ask, and only on a turned panel. */
    CHECK(tp_turn_degrees("1", 270) == 270 && tp_turn_degrees("1", 90) == 90 && tp_turn_degrees("1", 180) == 180,
          "THIMSY_TURN_COPY=1 turns by the panel's rotation");
    CHECK(tp_turn_degrees("auto", 270) == 270 && tp_turn_degrees("auto", 0) == 0, "auto turns like 1");
    CHECK(tp_turn_degrees("1", 0) == 0 && tp_turn_degrees(NULL, 270) == 0 && tp_turn_degrees("0", 270) == 0 &&
              tp_turn_degrees("yes", 270) == 0 && tp_turn_degrees("1", 45) == 0,
          "no turn on a landscape panel, without the variable, or for anything but 1");
    CHECK(tp_turn_swaps(90) && tp_turn_swaps(270) && !tp_turn_swaps(180) && !tp_turn_swaps(0), "quarter turns swap");
    /* The ARC-D: a 640x480 picture on its 480x640 panel at 270 (tests/fixtures/panel_rotation.txt): the
     * picture's top-left corner is the panel's bottom-left. */
    b.x = 0;
    b.y = 0;
    b.w = 1;
    b.h = 1;
    b = tp_turn_box_map(270, 640, 480, b);
    CHECK(b.x == 0 && b.y == 639 && b.w == 1 && b.h == 1, "270: the picture's first pixel is the panel's bottom-left");
    for (k = 0; k < sizeof(kDeg) / sizeof(kDeg[0]); k++) {
        const int d = kDeg[k];
        int lw, lh, pw, ph, x, y, bad = 0;
        float m[9];
        ts_affine to_panel;
        lw = 640;
        lh = 480;
        pw = tp_turn_swaps(d) ? lh : lw;
        ph = tp_turn_swaps(d) ? lw : lh;
        to_panel = ts_logical_to_panel(d, lw, lh);
        tp_turn_uv(d, (uint32_t)pw, (uint32_t)ph, m);
        /* Every logical pixel centre lands on a panel pixel centre whose sample is that pixel. */
        for (y = 0; y < lh; y += 37) {
            for (x = 0; x < lw; x += 41) {
                const ts_vec2 p = ts_affine_apply(to_panel, (float)x + 0.5f, (float)y + 0.5f);
                const float u = m[0] * p.x + m[3] * p.y + m[6];
                const float v = m[1] * p.x + m[4] * p.y + m[7];
                if (fabsf(u - ((float)x + 0.5f) / (float)lw) > 1e-5f || fabsf(v - ((float)y + 0.5f) / (float)lh) > 1e-5f)
                    bad++;
            }
        }
        CHECK(bad == 0, "%d: the copy samples the picture pixel the panel shows (%d misses)", d, bad);
        /* A box agrees with the point map on its corners. */
        b.x = 10;
        b.y = 20;
        b.w = 300;
        b.h = 200;
        b = tp_turn_box_map(d, lw, lh, b);
        {
            const ts_vec2 c0 = ts_affine_apply(to_panel, 10.0f, 20.0f);
            const ts_vec2 c1 = ts_affine_apply(to_panel, 310.0f, 220.0f);
            const float x0 = c0.x < c1.x ? c0.x : c1.x, y0 = c0.y < c1.y ? c0.y : c1.y;
            CHECK((float)b.x == x0 && (float)b.y == y0 && (float)b.w == fabsf(c1.x - c0.x) &&
                      (float)b.h == fabsf(c1.y - c0.y),
                  "%d: the box map is the point map's bounding box", d);
        }
    }
    /* A game's full-screen plane on the ARC-D: SRC the whole 640x480 frame, CRTC the whole landscape
     * mode. Turned: the whole 480x640 buffer on the whole real mode. */
    in[0] = 0;
    in[1] = 0;
    in[2] = (uint64_t)640 << 16;
    in[3] = (uint64_t)480 << 16;
    in[4] = 0;
    in[5] = 0;
    in[6] = 640;
    in[7] = 480;
    tp_turn_rect(270, 640, 480, 640, 480, in, out);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == (uint64_t)480 << 16 && out[3] == (uint64_t)640 << 16 && out[4] == 0 &&
              out[5] == 0 && out[6] == 480 && out[7] == 640,
          "the whole frame on the whole panel");
    /* A 320x240 frame scaled to a centred 4:3 box in a 800x480 landscape view (an 800x480 panel at 90):
     * SRC stays the whole turned frame, CRTC goes to the turned box. */
    in[2] = (uint64_t)320 << 16;
    in[3] = (uint64_t)240 << 16;
    in[4] = 80;
    in[5] = 0;
    in[6] = 640;
    in[7] = 480;
    tp_turn_rect(90, 320, 240, 800, 480, in, out);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == (uint64_t)240 << 16 && out[3] == (uint64_t)320 << 16 && out[4] == 0 &&
              out[5] == 80 && out[6] == 480 && out[7] == 640,
          "a pillarboxed frame is letterboxed on the turned panel: %lld %lld %lld %lld", (long long)out[4],
          (long long)out[5], (long long)out[6], (long long)out[7]);
    /* A negative CRTC_X keeps its sign through the map. */
    in[4] = (uint64_t)(int64_t)-16;
    tp_turn_rect(270, 320, 240, 800, 480, in, out);
    CHECK((int64_t)out[5] == 800 - (-16 + 640) && (int64_t)out[4] == 0, "a plane hanging off the left edge");
    /* The Screenshot tile's picture (parity-09): the panel as it shows the plane, turned upright. A
     * 320x240 source cropped to 300x200 at (8,4), scaled to 600x400 at (80,10) of an 800x480 mode. */
    {
        static const int kAll[] = {0, 90, 180, 270};
        const uint64_t rect[8] = {(uint64_t)8 << 16, (uint64_t)4 << 16, (uint64_t)300 << 16, (uint64_t)200 << 16,
                                  80, 10, 600, 400};
        uint64_t off[8];
        for (k = 0; k < sizeof(kAll) / sizeof(kAll[0]); k++) {
            const int d = kAll[k];
            const ts_affine to_shot = ts_logical_to_panel(d, 800, 480);
            float m[9];
            int fx, fy, bad = 0;
            tp_turn_shot_uv(d, 800, 480, 320, 240, rect, m);
            /* Each source pixel's centre, where the plane puts it on the panel, then turned upright,
             * samples that pixel. */
            for (fy = 4; fy < 204; fy += 29) {
                for (fx = 8; fx < 308; fx += 37) {
                    const float px = 80.0f + ((float)fx + 0.5f - 8.0f) * 2.0f;
                    const float py = 10.0f + ((float)fy + 0.5f - 4.0f) * 2.0f;
                    const ts_vec2 p = ts_affine_apply(to_shot, px, py);
                    const float u = m[0] * p.x + m[3] * p.y + m[6];
                    const float v = m[1] * p.x + m[4] * p.y + m[7];
                    if (fabsf(u - ((float)fx + 0.5f) / 320.0f) > 1e-4f || fabsf(v - ((float)fy + 0.5f) / 240.0f) > 1e-4f)
                        bad++;
                }
            }
            CHECK(bad == 0, "shot %d: each shot pixel samples the source pixel the panel shows there (%d misses)", d, bad);
            CHECK(tp_turn_shot_box(d, 800, 480, rect, &b), "shot %d: the plane's box is on the panel", d);
            {
                tp_turn_box want;
                want.x = 80;
                want.y = 10;
                want.w = 600;
                want.h = 400;
                want = tp_turn_box_map(d, 800, 480, want);
                CHECK(b.x == want.x && b.y == want.y && b.w == want.w && b.h == want.h,
                      "shot %d: the box turns with the picture: %lld %lld %lld %lld", d, (long long)b.x, (long long)b.y,
                      (long long)b.w, (long long)b.h);
            }
        }
        /* Unturned, the whole frame on the whole mode: the identity, the source's own size. */
        in[0] = 0;
        in[1] = 0;
        in[2] = (uint64_t)640 << 16;
        in[3] = (uint64_t)480 << 16;
        in[4] = 0;
        in[5] = 0;
        in[6] = 640;
        in[7] = 480;
        {
            float m[9];
            tp_turn_shot_uv(0, 640, 480, 640, 480, in, m);
            CHECK(fabsf(m[0] - 1.0f / 640.0f) < 1e-7f && fabsf(m[4] - 1.0f / 480.0f) < 1e-7f && m[3] == 0.0f &&
                      m[1] == 0.0f && fabsf(m[6]) < 1e-7f && fabsf(m[7]) < 1e-7f,
                  "a full-screen frame is copied as it is");
        }
        /* A plane hanging off the left edge is clipped to the panel; one wholly off it shows nothing. */
        memcpy(off, in, sizeof(off));
        off[4] = (uint64_t)(int64_t)-16;
        CHECK(tp_turn_shot_box(0, 640, 480, off, &b) && b.x == 0 && b.y == 0 && b.w == 624 && b.h == 480,
              "clipped to the panel: %lld %lld %lld %lld", (long long)b.x, (long long)b.y, (long long)b.w, (long long)b.h);
        off[4] = 640;
        CHECK(!tp_turn_shot_box(0, 640, 480, off, &b), "a plane off the panel shows nothing");
    }
    /* The game reads "640x480" for the ARC-D's "480x640" mode; other names stay. */
    CHECK(tp_turn_mode_name("480x640", name, sizeof(name)) && strcmp(name, "640x480") == 0, "a mode's name is swapped");
    CHECK(tp_turn_mode_name("1080x1920i", name, sizeof(name)) && strcmp(name, "1920x1080i") == 0, "interlaced too");
    CHECK(!tp_turn_mode_name("panel-mode", name, sizeof(name)) && strcmp(name, "panel-mode") == 0,
          "a name that is not WxH is kept");
    CHECK(!tp_turn_mode_name("480x640x", name, sizeof(name)) && strcmp(name, "480x640x") == 0, "nor WxH with more after");
    /* The live turn's fit (parity item 20): a portrait 480x640 frame turned 90 into the same
     * panel is 480x360 centred (black bars top and bottom); 180 fills it; 0 fills it. */
    b = tp_turn_fit(90, 480, 640, 480, 640);
    CHECK(b.x == 0 && b.y == 140 && b.w == 480 && b.h == 360, "live fit 90: %lld %lld %lld %lld",
          (long long)b.x, (long long)b.y, (long long)b.w, (long long)b.h);
    b = tp_turn_fit(270, 480, 640, 480, 640);
    CHECK(b.x == 0 && b.y == 140 && b.w == 480 && b.h == 360, "live fit 270");
    b = tp_turn_fit(180, 480, 640, 480, 640);
    CHECK(b.x == 0 && b.y == 0 && b.w == 480 && b.h == 640, "live fit 180 fills");
    b = tp_turn_fit(90, 640, 480, 480, 640); /* a hook port's landscape frame, total 90: fills */
    CHECK(b.x == 0 && b.y == 0 && b.w == 480 && b.h == 640, "live fit of a landscape frame");
    /* uv_fit: the box's centre maps to the frame's centre; a bar pixel maps outside [0,1]. */
    {
        float mm[9];
        float u, v;
        tp_turn_uv_fit(90, 480, 640, 480, 640, mm);
        u = mm[0] * 240.0f + mm[3] * 320.0f + mm[6];
        v = mm[1] * 240.0f + mm[4] * 320.0f + mm[7];
        CHECK(u > 0.49f && u < 0.51f && v > 0.49f && v < 0.51f, "uv_fit centre %f %f", u, v);
        u = mm[0] * 240.0f + mm[3] * 10.0f + mm[6];
        v = mm[1] * 240.0f + mm[4] * 10.0f + mm[7];
        CHECK(u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f, "uv_fit bar is outside: %f %f", u, v);
        /* The box's corner pixels map inside [0,1]: the copy draws only the box (its viewport). */
        u = mm[0] * 0.5f + mm[3] * 140.5f + mm[6];
        v = mm[1] * 0.5f + mm[4] * 140.5f + mm[7];
        CHECK(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f, "uv_fit first box pixel inside: %f %f", u, v);
        u = mm[0] * 479.5f + mm[3] * 499.5f + mm[6];
        v = mm[1] * 479.5f + mm[4] * 499.5f + mm[7];
        CHECK(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f, "uv_fit last box pixel inside: %f %f", u, v);
    }
    /* A hook port's landscape frame whose live delta cancels its launch turn (total 0): letterboxed
     * in the portrait panel, not passed through sideways. */
    b = tp_turn_fit(0, 640, 480, 480, 640);
    CHECK(b.x == 0 && b.y == 140 && b.w == 480 && b.h == 360, "live fit 0 of a landscape frame");
    /* overlay.sock's session degrees (counter-clockwise) as the copy's clockwise turn. */
    CHECK(tp_turn_clockwise(0) == 0 && tp_turn_clockwise(90) == 270 && tp_turn_clockwise(180) == 180 &&
              tp_turn_clockwise(270) == 90,
          "session to clockwise");
    CHECK(tp_turn_clockwise(45) == 0 && tp_turn_clockwise(360) == 0 && tp_turn_clockwise(-90) == 0,
          "anything else is no turn");
    {
        /* The same conversion tp_panel_rotation makes from THIMSY_PANEL_ROTATION's text. */
        static const char* const kSession[] = {"0", "90", "180", "270"};
        for (k = 0; k < 4; k++)
            CHECK(tp_turn_clockwise(atoi(kSession[k])) == tp_panel_rotation(kSession[k]), "as the panel's: %s",
                  kSession[k]);
    }
}

/* DUAL-1: which opens get the game's display lease, and the variable that names it. */
static void test_lease(void) {
    CHECK(tp_lease_parse_fd("9") == 9 && tp_lease_parse_fd("0") == 0 && tp_lease_parse_fd("123") == 123, "numbers");
    CHECK(tp_lease_parse_fd(NULL) == -1 && tp_lease_parse_fd("") == -1, "none");
    CHECK(tp_lease_parse_fd("-1") == -1 && tp_lease_parse_fd("9 ") == -1 && tp_lease_parse_fd("x9") == -1 &&
              tp_lease_parse_fd("99999999999") == -1,
          "anything but a number");
    CHECK(tp_lease_wants("/dev/dri/card0", O_RDWR | O_CLOEXEC) && tp_lease_wants("/dev/dri/card0", O_RDONLY),
          "the card the lease was made on");
    CHECK(!tp_lease_wants("/dev/dri/renderD128", O_RDWR), "a render node is the GPU's, not the display's");
    CHECK(!tp_lease_wants("/dev/dri/card1", O_RDWR) && !tp_lease_wants("/dev/dri/card00", O_RDWR) &&
              !tp_lease_wants("/dev/dri/card", O_RDWR),
          "another card");
    CHECK(!tp_lease_wants("card0", O_RDWR) && !tp_lease_wants(NULL, O_RDWR), "a relative path or none");
#ifdef O_PATH
    CHECK(!tp_lease_wants("/dev/dri/card0", O_PATH), "O_PATH opens no device");
#endif
}

/* Dual-Stack Display's stacked view (CU-DUAL-PANEL-9): the RG DS's two 640x480 panels make one
 * 640x960 mode at the top panel's refresh rate. */
static void test_stack(void) {
    tp_stack_timing top = {24000, 640, 656, 720, 800, 0, 480, 490, 492, 500, 0, 60};
    tp_stack_timing below = top, out;
    char name[16], buf[8];
    CHECK(tp_stack_mode(&top, &below, &out), "two panels of one width stack");
    CHECK(out.hdisplay == 640 && out.htotal == 800, "the top's horizontal timing");
    CHECK(out.vdisplay == 960 && out.vsync_start == 970 && out.vsync_end == 972 && out.vtotal == 980,
          "the lower panel's lines added to the active part: %u %u %u %u", out.vdisplay, out.vsync_start,
          out.vsync_end, out.vtotal);
    CHECK(out.clock == 47040, "the clock grows with the total (%u)", out.clock);
    CHECK(out.vrefresh == 60, "the top's refresh rate");
    CHECK(tp_stack_below_y(0, &top) == 480 && tp_stack_below_y(8, &top) == 488, "the lower part starts under the top's");
    /* A refused lower-panel flip is sent again once the game has not flipped for 2 frame periods. */
    CHECK(tp_stack_retry_at(1000, 20000000) == 40001000, "a refused frame is tried again 2 frame periods on");
    CHECK(tp_stack_retry_at(1000, 0) == 33334334, "with no period known, 60 Hz's");
    CHECK(TP_STACK_RETRY_TRIES >= 2, "and more than once");
    below.hdisplay = 854;
    CHECK(!tp_stack_mode(&top, &below, &out) && out.vdisplay == 960, "other widths do not stack");
    below = top;
    below.vdisplay = 0;
    CHECK(!tp_stack_mode(&top, &below, &out), "an empty mode does not stack");
    below = top;
    below.vdisplay = 65500;
    CHECK(!tp_stack_mode(&top, &below, &out), "a total past 16 bits does not stack");
    tp_stack_mode_name(640, 960, name, sizeof(name));
    CHECK(strcmp(name, "640x960") == 0, "the name '%s'", name);
    CHECK(tp_stack_below("DSI-2", buf, sizeof(buf)) && strcmp(buf, "DSI-2") == 0, "the lower panel's name");
    CHECK(!tp_stack_below("", buf, sizeof(buf)) && buf[0] == '\0', "empty names none");
    CHECK(!tp_stack_below(NULL, buf, sizeof(buf)), "unset names none");
    CHECK(!tp_stack_below("HDMI-A-1x", buf, sizeof(buf)), "too long names none");
    /* The turned copy (THIMSY_TURN_COPY on a rotated panel) and the stacked view do not go together:
     * a half turn is a copy as much as a quarter turn is (review of #85). */
    CHECK(tp_stack_with_turn(tp_turn_degrees(NULL, 180)) && tp_stack_with_turn(tp_turn_degrees("1", 0)),
          "no turn: the panels stack");
    CHECK(!tp_stack_with_turn(tp_turn_degrees("1", 90)) && !tp_stack_with_turn(tp_turn_degrees("1", 270)),
          "a quarter turn does not stack");
    CHECK(!tp_stack_with_turn(tp_turn_degrees("1", 180)), "a half turn does not stack either");
}

/* Black Frame Insertion (parity item 15): the cadence on an injected clock. The shell holds every
 * game flip while BFI runs, asks at each vblank, and says what it put on screen (tp_bfi_shown). */
static void test_bfi(void) {
    const int64_t p120 = 1000000000LL / 120, p5996 = 16677785LL, p60 = 16666667LL;
    tp_bfi b;
    uint64_t frame = 0, dropped = 0, f1, f2, f3;
    int64_t dropped_at = 0;
    tp_bfi_show show;
    tp_bfi_settings s = tp_bfi_parse("true", "layer", "0.2");
    CHECK(s.enabled && s.mode == TP_BFI_MODE_LAYER && s.black_floor > 0.19 && s.black_floor < 0.21, "bfi parse");
    s = tp_bfi_parse(NULL, NULL, "7");
    CHECK(!s.enabled && s.mode == TP_BFI_MODE_CTM && s.black_floor == 1.0, "bfi defaults, and the floor clamped");
    s = tp_bfi_parse("false", "re", "-1");
    CHECK(!s.enabled && s.mode == TP_BFI_MODE_CTM && s.black_floor == 0.0, "an unknown mode reads as ctm");
    s = tp_bfi_parse("1", "gamma", "nan");
    CHECK(s.enabled && s.mode == TP_BFI_MODE_GAMMA && s.black_floor == 0.0, "gamma; NaN floor is 0");

    /* 120 Hz output, 60 fps content: content, black, content, black; no frame dropped. */
    tp_bfi_init(&b, p120);
    tp_bfi_set_periods(&b, p120, p60);
    tp_bfi_set_enabled(&b, 1);
    CHECK(tp_bfi_vblank(&b, 0, &frame) == TP_BFI_SHOW_NOTHING && frame == 0, "120Hz: nothing before the first flip");
    f1 = tp_bfi_flip(&b, 1000, &dropped, &dropped_at);
    CHECK(tp_bfi_vblank(&b, p120, &frame) == TP_BFI_SHOW_CONTENT && frame == f1, "120Hz first content");
    tp_bfi_shown(&b, frame, p120);
    f2 = tp_bfi_flip(&b, p120 + p60, &dropped, &dropped_at);
    CHECK(dropped == 0, "120Hz no drop");
    CHECK(tp_bfi_vblank(&b, 2 * p120, &frame) == TP_BFI_SHOW_BLACK && frame == 0, "120Hz black");
    CHECK(tp_bfi_vblank(&b, 3 * p120, &frame) == TP_BFI_SHOW_CONTENT && frame == f2, "120Hz second content");
    tp_bfi_shown(&b, frame, 3 * p120);
    CHECK(b.pending_id == 0 && b.shown_id == f2, "120Hz the held frame is the shown one");
    CHECK(tp_bfi_vblank(&b, 4 * p120, &frame) == TP_BFI_SHOW_BLACK, "120Hz black again");
    f3 = tp_bfi_flip(&b, 3 * p120 + p60, &dropped, &dropped_at);
    CHECK(tp_bfi_vblank(&b, 5 * p120, &frame) == TP_BFI_SHOW_CONTENT && frame == f3 && b.dropped_count == 0,
          "120Hz third content, nothing dropped");

    /* 59.96 Hz, 60 fps: every other frame dropped; a dropped frame's event belongs to the vblank
     * it would have shown at without BFI, the first after its flip. */
    tp_bfi_init(&b, p5996);
    tp_bfi_set_periods(&b, p5996, p60);
    tp_bfi_set_enabled(&b, 1);
    f1 = tp_bfi_flip(&b, 0, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 0, &frame) == TP_BFI_SHOW_CONTENT && frame == f1, "59.96 first");
    tp_bfi_shown(&b, frame, 0);
    f2 = tp_bfi_flip(&b, p60, &dropped, &dropped_at);
    CHECK(tp_bfi_vblank(&b, p5996, &frame) == TP_BFI_SHOW_BLACK, "59.96 black");
    f3 = tp_bfi_flip(&b, 2 * p60, &dropped, &dropped_at);
    CHECK(dropped == f2 && dropped_at == p5996, "59.96 frame 2 dropped, its event at the vblank after its flip (%lld)",
          (long long)dropped_at);
    CHECK(tp_bfi_next_vblank(&b, 2 * p60) == 2 * p5996, "59.96 the vblank after the third flip");
    CHECK(tp_bfi_vblank(&b, 2 * p5996, &frame) == TP_BFI_SHOW_CONTENT && frame == f3, "59.96 third shown");
    /* A refused content commit: the same frame is asked for again at the next vblank. */
    CHECK(tp_bfi_vblank(&b, 3 * p5996, &frame) == TP_BFI_SHOW_CONTENT && frame == f3, "59.96 a refused frame is retried");
    tp_bfi_shown(&b, frame, 3 * p5996);
    CHECK(tp_bfi_vblank(&b, 4 * p5996, &frame) == TP_BFI_SHOW_BLACK, "59.96 black after the retried frame");
    f1 = tp_bfi_flip(&b, 4 * p5996 + 1000, NULL, NULL);
    tp_bfi_drop_pending(&b);
    CHECK(b.pending_id == 0 && b.dropped_id == f1, "a frame that cannot be shown is dropped");
    CHECK(tp_bfi_vblank(&b, 5 * p5996, &frame) == TP_BFI_SHOW_BLACK, "59.96 nothing held: black stays");

    /* 100 Hz, 60 fps: at least one black refresh after each shown frame. */
    tp_bfi_init(&b, 10000000LL);
    tp_bfi_set_periods(&b, 10000000LL, p60);
    tp_bfi_set_enabled(&b, 1);
    tp_bfi_flip(&b, 0, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 0, &frame) == TP_BFI_SHOW_CONTENT, "100Hz content");
    tp_bfi_shown(&b, frame, 0);
    f2 = tp_bfi_flip(&b, p60, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 10000000LL, &frame) == TP_BFI_SHOW_BLACK, "100Hz black 1");
    CHECK(tp_bfi_vblank(&b, 20000000LL, &frame) == TP_BFI_SHOW_CONTENT && frame == f2, "100Hz next content");
    tp_bfi_shown(&b, frame, 20000000LL);
    CHECK(tp_bfi_vblank(&b, 30000000LL, &frame) == TP_BFI_SHOW_BLACK, "100Hz black after");

    /* A flip that passed through (never held) starts the cadence too: the next vblank is black and
     * the next held flip shows once it is due. */
    tp_bfi_init(&b, p5996);
    tp_bfi_set_periods(&b, p5996, p60);
    tp_bfi_set_enabled(&b, 1);
    tp_bfi_content_shown(&b, 0);
    CHECK(b.shown_id != 0, "content_shown names a shown frame");
    CHECK(tp_bfi_vblank(&b, p5996, &frame) == TP_BFI_SHOW_BLACK, "after a passed-through frame: black");
    f1 = tp_bfi_flip(&b, p60, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 2 * p5996, &frame) == TP_BFI_SHOW_CONTENT && frame == f1, "then the held flip shows");

    /* A stalled game: its last frame is shown again, then black, as long as it stays stalled. */
    tp_bfi_shown(&b, frame, 2 * p5996);
    CHECK(tp_bfi_vblank(&b, 3 * p5996, &frame) == TP_BFI_SHOW_BLACK, "stall: black first");
    CHECK(tp_bfi_vblank(&b, 4 * p5996, &frame) == TP_BFI_SHOW_BLACK, "stall: not yet two intervals without a flip");
    show = tp_bfi_vblank(&b, 5 * p5996, &frame);
    CHECK(show == TP_BFI_SHOW_REPEAT && frame == f1, "stall: the last frame again (%d)", (int)show);
    tp_bfi_shown(&b, frame, 5 * p5996);
    CHECK(tp_bfi_vblank(&b, 6 * p5996, &frame) == TP_BFI_SHOW_BLACK, "stall: black after the repeat");
    CHECK(tp_bfi_vblank(&b, 7 * p5996, &frame) == TP_BFI_SHOW_REPEAT, "stall: repeated each content interval");

    /* The menu stops BFI; when it closes the cadence starts again at the next flip. */
    tp_bfi_set_menu_up(&b, 1);
    CHECK(tp_bfi_vblank(&b, 8 * p5996, &frame) == TP_BFI_SHOW_NOTHING, "menu stops bfi");
    f2 = tp_bfi_flip(&b, 8 * p5996 + 1000, NULL, NULL);
    CHECK(b.pending_id == 0, "a flip under the menu is not held");
    tp_bfi_set_menu_up(&b, 0);
    CHECK(tp_bfi_vblank(&b, 9 * p5996, &frame) == TP_BFI_SHOW_NOTHING, "menu closed: nothing until a flip");
    f3 = tp_bfi_flip(&b, 9 * p5996 + 1000, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 10 * p5996, &frame) == TP_BFI_SHOW_CONTENT && frame == f3 && f3 != f2,
          "menu close resumes with the first flip");

    /* A mode set: nothing, not even black, until the next flip, which shows at once. */
    tp_bfi_shown(&b, frame, 10 * p5996);
    tp_bfi_flip(&b, 10 * p5996 + 1000, NULL, NULL);
    tp_bfi_restart(&b);
    CHECK(tp_bfi_vblank(&b, 11 * p5996, &frame) == TP_BFI_SHOW_NOTHING && b.pending_id == 0, "restart: nothing held");
    f1 = tp_bfi_flip(&b, 11 * p5996 + 1000, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 12 * p5996, &frame) == TP_BFI_SHOW_CONTENT && frame == f1, "restart: the next flip shows");

    /* Turned off: nothing; on again: the cadence starts afresh. */
    tp_bfi_set_enabled(&b, 0);
    CHECK(tp_bfi_vblank(&b, 13 * p5996, &frame) == TP_BFI_SHOW_NOTHING && b.pending_id == 0, "off: nothing held");
    tp_bfi_set_enabled(&b, 1);
    CHECK(b.shown_id == 0 && tp_bfi_vblank(&b, 14 * p5996, &frame) == TP_BFI_SHOW_NOTHING, "on again: a fresh start");

    /* Misses: three within one second turn BFI off for the launch; spread out they do not. */
    CHECK(!tp_bfi_note_miss(&b, 50000000LL) && !tp_bfi_note_miss(&b, 60000000LL), "two misses keep bfi");
    CHECK(!tp_bfi_note_miss(&b, 1200000000LL), "a third miss more than a second after the first keeps bfi");
    CHECK(!tp_bfi_note_miss(&b, 1300000000LL), "the window starts again: two misses within it");
    CHECK(tp_bfi_note_miss(&b, 1400000000LL) && b.disabled_for_launch, "a third miss within one second disables");
    tp_bfi_flip(&b, 1400000000LL, NULL, NULL);
    CHECK(tp_bfi_vblank(&b, 1410000000LL, &frame) == TP_BFI_SHOW_NOTHING && b.pending_id == 0,
          "disabled shows nothing and holds nothing");
}

/* The Black Floor is read inside the game, which may have taken the System Language's decimal comma. */
static void test_bfi_comma_locale(void) {
    static const char* const kNames[] = {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8"};
    const char* loc = NULL;
    size_t i;
    for (i = 0; i < sizeof(kNames) / sizeof(kNames[0]) && loc == NULL; i++)
        if (setlocale(LC_NUMERIC, kNames[i]) != NULL && strcmp(localeconv()->decimal_point, ",") == 0) loc = kNames[i];
    if (loc != NULL) {
        const tp_bfi_settings s = tp_bfi_parse("true", "ctm", "0.25");
        CHECK(s.black_floor == 0.25, "%s: a Black Floor of 0.25 gave %g", loc, s.black_floor);
    } else {
        /* scripts/ci_host_libraries.sh makes German for GitHub's runners: there the case must run. */
        const char* ci = getenv("GITHUB_ACTIONS");
        CHECK(ci == NULL || strcmp(ci, "true") != 0, "no locale with a decimal comma on a CI runner");
        printf("core_test: no locale with a decimal comma is installed; the Black Floor's locale case was not run\n");
    }
    setlocale(LC_NUMERIC, "C");
}

/* Keep Running's re-target (parity item 19): the id maps, the errors a revoked lease's call fails
 * with, and the stage's answer. */
static void test_retarget(void) {
    tp_idmap m;
    int i;
    tp_idmap_clear(&m);
    CHECK(tp_idmap_get(&m, 7) == 7 && tp_idmap_get(&m, 0) == 0, "unmapped ids are themselves");
    CHECK(tp_idmap_put(&m, 7, 70) && tp_idmap_put(&m, 8, 80) && tp_idmap_get(&m, 7) == 70, "mapped");
    CHECK(tp_idmap_put(&m, 7, 71) && tp_idmap_get(&m, 7) == 71 && m.n == 2, "a put replaces");
    for (i = 0; i < TP_IDMAP_MAX; i++) tp_idmap_put(&m, 100 + (uint64_t)i, 200 + (uint64_t)i);
    CHECK(m.n == TP_IDMAP_MAX && !tp_idmap_put(&m, 9999, 1) && tp_idmap_get(&m, 9999) == 9999, "full");
    CHECK(tp_idmap_get(&m, 8) == 80, "earlier entries stay");
    {
        /* Kept running twice: the game's id follows the object through both leases; an object made in
         * between is known by its own id. */
        tp_idmap one, two;
        uint32_t own = 0, a, b;
        tp_idmap_clear(&one);
        tp_idmap_put(&one, 50, 61);
        tp_idmap_clear(&two);
        tp_idmap_moved(&two, &one, 61, 72);
        tp_idmap_moved(&two, &one, 63, 74);
        CHECK(two.n == 2 && tp_idmap_get(&two, 50) == 72 && tp_idmap_get(&two, 63) == 74 && !tp_idmap_has(&two, 61),
              "a second re-target keeps the game's ids");
        /* The new lease hands out 50 again while the game still holds its old 50. */
        a = tp_idmap_give(&two, 50, &own);
        b = tp_idmap_give(&two, 51, &own);
        CHECK(a == TP_IDMAP_OWN && tp_idmap_get(&two, a) == 50 && tp_idmap_get(&two, 50) == 72 && b == 51,
              "a number the game holds is not given twice (%u, %u)", (unsigned)a, (unsigned)b);
        tp_idmap_drop(&two, 50);
        CHECK(!tp_idmap_has(&two, 50) && tp_idmap_get(&two, a) == 50 && tp_idmap_give(&two, 50, &own) == 50,
              "a removed id is the kernel's again");
        CHECK(tp_idmap_give(&two, 0, &own) == 0, "0 is no object");
    }
    CHECK(tp_retarget_lost(EACCES) && tp_retarget_lost(ENOENT) && tp_retarget_lost(EINVAL) && tp_retarget_lost(EPERM),
          "a revoked lease's errors");
    CHECK(!tp_retarget_lost(EBUSY) && !tp_retarget_lost(EINTR) && !tp_retarget_lost(0), "other errors are not");
    {
        int turn = 5;
        CHECK(tp_retarget_answer_ok("lease", 5, &turn) && turn == -1 && tp_retarget_answer_ok("lease\n", 6, &turn),
              "the lease");
        CHECK(!tp_retarget_answer_ok("error no lease", 14, &turn) && !tp_retarget_answer_ok("leases", 6, &turn) &&
                  !tp_retarget_answer_ok(NULL, 0, &turn) && !tp_retarget_answer_ok("", 0, &turn),
              "anything else");
        CHECK(tp_retarget_answer_ok("lease 0", 7, &turn) && turn == 0, "of a TV (%d)", turn);
        CHECK(tp_retarget_answer_ok("lease 270\n", 10, &turn) && turn == 270, "of a turned screen (%d)", turn);
        CHECK(!tp_retarget_answer_ok("lease 45", 8, &turn) && !tp_retarget_answer_ok("lease ", 6, &turn) && turn == -1,
              "no rotation of a screen");
    }
    {
        /* Which screen the new lease is of. */
        const uint32_t conn = 71, crtc = 68, both[2] = {70, 71}, vps[2] = {85, 68};
        CHECK(tp_retarget_same_screen(71, 68, &conn, 1, &crtc, 1), "the game's own");
        CHECK(tp_retarget_same_screen(71, 68, both, 2, vps, 2), "among two");
        CHECK(tp_retarget_same_screen(0, 0, &conn, 1, &crtc, 1), "not known: the game's own");
        CHECK(!tp_retarget_same_screen(70, 68, &conn, 1, &crtc, 1), "another connector");
        CHECK(!tp_retarget_same_screen(71, 85, &conn, 1, &crtc, 1), "the same through another CRTC");
        CHECK(!tp_retarget_same_screen(71, 68, &conn, 0, &crtc, 0), "an empty lease");
    }
    {
        int base, delta;
        /* Clockwise. A program that turned itself for a 270 panel, on a TV: its picture turned back. */
        tp_retarget_turn(270, 270, 0, 0, &base, &delta);
        CHECK(base == 0 && delta == 90, "from a turned panel to a TV (%d, %d)", base, delta);
        /* From a TV to that panel. */
        tp_retarget_turn(0, 0, 0, 270, &base, &delta);
        CHECK(base == 0 && delta == 270, "from a TV to a turned panel (%d, %d)", base, delta);
        /* Launched at 270, turned live by itself to 0 since: upright already on a TV, and back on the panel
         * at its launch rotation the copy makes the whole turn. */
        tp_retarget_turn(270, 0, 0, 0, &base, &delta);
        CHECK(base == 270 && delta == 0, "after a live turn of its own (%d, %d)", base, delta);
        tp_retarget_turn(270, 0, 0, 270, &base, &delta);
        CHECK(base == 270 && delta == 270, "and home again (%d, %d)", base, delta);
        /* Its plane turned the picture: that turn stays behind with the plane. */
        tp_retarget_turn(270, 270, 270, 0, &base, &delta);
        CHECK(base == 270 && delta == 0, "a plane that turned (%d, %d)", base, delta);
        tp_retarget_turn(180, 180, 0, 180, &base, &delta);
        CHECK(base == 0 && delta == 0, "nothing changed (%d, %d)", base, delta);
    }
}

int main(void) {
    test_retarget();
    test_lease();
    test_fbtable();
    test_actions();
    test_reshade_and_free();
    test_report_and_rotation();
    test_panel_rotation_fixture();
    test_turn();
    test_turn_plane_fixture();
    test_turn_plane();
    test_stack();
    test_bfi();
    test_bfi_comma_locale();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
