/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's core tests (make check): the framebuffer table and the shader's decisions, on
 * an injected clock. No libdrm, EGL or GL. The fake-KMS shell tests (shader off is byte-identical
 * pass-through; a substituted flip keeps flags and user_data; a refused one re-issues the game's
 * call) come with phase O2's fake KMS (overlay.md 12, global-shaders.md 12).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/fbtable.h"
#include "core/shadestate.h"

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

static ts_settings settings_on(ts_type type) {
    ts_settings s;
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.type = type;
    return s;
}

static void test_actions(void) {
    tp_shade_state st;
    ts_settings s = settings_on(TS_TYPE_CRT_SIMPLE);
    const char* why;
    tp_shade_init(&st, 0);
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_SHADE, "S1 shades at the flip");
    CHECK(tp_shade_swap_action(&st, &s) == TP_DO_PASS, "S1 leaves the swap alone");
    CHECK(tp_shade_flip_action(&st, &s, 0, 1) == TP_DO_PASS, "no display known yet: pass through");
    s.enabled = 0;
    s.type = TS_TYPE_OFF;
    CHECK(tp_shade_flip_action(&st, &s, 1, 1) == TP_DO_PASS && !tp_shade_wanted(&s, &why), "off passes through");
    s = settings_on(TS_TYPE_CUSTOM_VK);
    CHECK(!tp_shade_wanted(&s, &why) && strstr(why, "no custom preset"), "custom with nothing chosen");
    strcpy(s.custom_preset, "/x.slangp");
    CHECK(!tp_shade_wanted(&s, &why) && strstr(why, "not compiled"), "custom not compiled yet");
    strcpy(s.bundle, "/storage/.cache/thimsy/shaders/abc");
    CHECK(tp_shade_wanted(&s, &why), "custom with a bundle");
    s = settings_on(TS_TYPE_4X3_CROPPED);
    s.crop_skipped = 1;
    CHECK(!tp_shade_wanted(&s, &why), "an excluded package");
    s = settings_on(TS_TYPE_UNKNOWN);
    CHECK(!tp_shade_wanted(&s, &why), "an unknown type");
    s = settings_on(TS_TYPE_CRT_SIMPLE);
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
    st.status = TS_STATUS_PASSES;
    st.status_passes = 12;
    strcpy(st.reason, "too\nbig");
    tp_shade_report_line(&st, line, sizeof(line));
    CHECK(strcmp(line, "shader passes:12 too big\n") == 0, "passes line: '%s'", line);
    CHECK(tp_panel_rotation(NULL) == 0, "THIMSY_PANEL_ROTATION unset");
    CHECK(tp_plane_rotation_cw(1) == 0 && tp_plane_rotation_cw(2) == 270 && tp_plane_rotation_cw(8) == 90 &&
              tp_plane_rotation_cw(4) == 180,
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

int main(void) {
    test_fbtable();
    test_actions();
    test_reshade_and_free();
    test_report_and_rotation();
    test_panel_rotation_fixture();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
