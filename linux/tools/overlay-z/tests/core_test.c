/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The overlay test programs' core tests (make check): the check table, the flip statistics, the
 * saved report and Z2's and S2's comparisons, modifier names and the IN_FORMATS parser, kernel
 * log records, and the test pictures. No libdrm, EGL, GL or SDL.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ovz_core.h"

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

static int near(double a, double b, double eps) {
    return fabs(a - b) <= eps;
}

static void test_checks(void) {
    static const char* const kIds[] = {"Z0", "Z1", "Z2", "Z3", "Z4", "Z5", "Z6", "Z7", "Z8", "Z9",
                                       "Z10", "Z11", "Z12", "S2", "S5", "S6", "S7", "S8"};
    size_t i;
    CHECK(ovz_check_count() == sizeof(kIds) / sizeof(kIds[0]), "one row per check of section 12");
    for (i = 0; i < sizeof(kIds) / sizeof(kIds[0]); i++) {
        const ovz_check* c = ovz_check_find(kIds[i]);
        CHECK(c && !strcmp(c->id, kIds[i]), "check %s", kIds[i]);
        CHECK(c && c->title[0] && c->pass[0] && c->program[0], "check %s has a title, a pass rule and a program", kIds[i]);
    }
    CHECK(ovz_check_find("z12") == ovz_check_find("Z12"), "ids are case-insensitive");
    CHECK(ovz_check_find("Z13") == NULL && ovz_check_find("S1") == NULL && ovz_check_find(NULL) == NULL,
          "unknown ids");
    CHECK(ovz_check_at(ovz_check_count()) == NULL, "past the end");
}

static void test_stats(void) {
    double buf[8];
    ovz_stats s;
    int i;
    ovz_stats_init(&s, buf, 8);
    CHECK(ovz_stats_mean(&s) == 0 && ovz_stats_stddev(&s) == 0 && ovz_stats_percentile(&s, 50) == 0, "empty");
    for (i = 1; i <= 5; i++) ovz_stats_add(&s, i);
    CHECK(near(ovz_stats_mean(&s), 3, 1e-9), "mean");
    CHECK(near(ovz_stats_stddev(&s), sqrt(2.5), 1e-9), "sample standard deviation");
    CHECK(ovz_stats_percentile(&s, 50) == 3 && ovz_stats_percentile(&s, 95) == 5, "nearest rank");
    CHECK(ovz_stats_percentile(&s, 0) == 1 && ovz_stats_percentile(&s, 100) == 5, "the ends");
    CHECK(s.min == 1 && s.max == 5, "min and max");
    /* past the buffer: the totals keep counting, the kept samples stay within it */
    for (i = 0; i < 20; i++) ovz_stats_add(&s, 100);
    CHECK(s.n == 25 && s.count == 8 && s.max == 100, "a full buffer");
}

static void test_flips(void) {
    double buf[64];
    ovz_flips f;
    ovz_flips_init(&f, 16.667, buf, 64);
    ovz_flips_event(&f, 100, 1000000, 0);
    ovz_flips_event(&f, 101, 1016667, 0);
    ovz_flips_event(&f, 103, 1050000, 0); /* one vblank with no flip */
    CHECK(f.events == 3 && f.intervals.n == 2, "two intervals from three events");
    CHECK(f.missed_vblanks == 1, "a sequence gap of two is one missed vblank");
    CHECK(f.late == 1, "a 33 ms interval at 60 Hz is late");
    ovz_flips_break(&f);
    ovz_flips_event(&f, 200, 9000000, 0); /* after a mode set: no interval, no gap */
    CHECK(f.intervals.n == 2 && f.missed_vblanks == 1, "a break starts a new chain");
    ovz_flips_event(&f, 200, 9002000, 1); /* ASYNC: the sequence does not move */
    CHECK(f.missed_vblanks == 1 && f.intervals.n == 3, "async flips count intervals, not gaps");
    ovz_flips_event(&f, 0xffffffffu, 9010000, 0);
    ovz_flips_event(&f, 0, 9026667, 0); /* the counter wraps */
    CHECK(f.missed_vblanks == 1, "a wrapped counter is not a gap");
}

static void test_summary(void) {
    ovz_summary a, b, base, run;
    char text[2048], why[512];
    FILE* f = tmpfile();
    size_t got;
    ovz_summary_clear(&a);
    a.frames = 1800;
    a.missed = 2;
    a.stddev_ms = 0.31;
    a.p95_ms = 16.9;
    a.fps = 59.94;
    a.latency_median_ms = 21.5;
    a.latency_count = 20;
    CHECK(f != NULL, "tmpfile");
    if (!f) return;
    ovz_summary_write(f, "Z2", &a);
    rewind(f);
    got = fread(text, 1, sizeof(text) - 1, f);
    text[got] = 0;
    fclose(f);
    CHECK(strstr(text, "check=Z2\n") != NULL, "the check id is saved");
    CHECK(ovz_summary_parse(text, &b) == 12, "every field read back");
    CHECK(b.frames == 1800 && b.missed == 2 && near(b.stddev_ms, 0.31, 1e-4) && near(b.fps, 59.94, 1e-4) &&
              near(b.latency_median_ms, 21.5, 1e-4),
          "round trip");
    CHECK(ovz_summary_parse("nothing here\n", &b) == -1, "no fields");
    CHECK(ovz_summary_parse("frames=12\r\nbogus=3\nmissed=x\n", &b) == 1 && b.frames == 12, "CRLF, unknown keys, bad numbers");

    ovz_summary_clear(&base);
    base.frames = 1800;
    base.missed = 1;
    base.stddev_ms = 0.4;
    base.p95_ms = 17.0;
    run = base;
    CHECK(ovz_compare_z2(&base, &run, why, sizeof(why)) && !strcmp(why, "same as the baseline"), "identical runs pass");
    run.stddev_ms = 0.4 * OVZ_Z2_STDDEV_RATIO + OVZ_Z2_STDDEV_SLACK_MS - 0.001;
    CHECK(ovz_compare_z2(&base, &run, why, sizeof(why)), "spread inside the tolerance passes");
    run.stddev_ms = 0.4 * OVZ_Z2_STDDEV_RATIO + OVZ_Z2_STDDEV_SLACK_MS + 0.01;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "spread"), "more spread fails");
    run = base;
    run.ebusy = 1;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "EBUSY"), "EBUSY fails");
    run = base;
    run.foreign = 1;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "did not ask for"), "a foreign event fails");
    run = base;
    run.missed = 2;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "dropped"), "a dropped flip fails");
    run = base;
    run.p95_ms = 17.0 + OVZ_Z2_P95_SLACK_MS + 0.1;
    run.errors = 2;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "95th") && strstr(why, "failed") &&
              strchr(why, '\n'),
          "every finding is listed, one per line");
    run = base;
    run.frames = 0;
    run.missed = run.stddev_ms = run.p95_ms = 0;
    CHECK(!ovz_compare_z2(&base, &run, why, sizeof(why)) && strstr(why, "no flips"), "a run with no flips fails");
    CHECK(!ovz_compare_z2(&run, &base, why, sizeof(why)) && strstr(why, "no flips"), "so does a baseline with none");

    base.latency_median_ms = 20;
    base.latency_count = 20;
    run = base;
    run.latency_median_ms = 20 + OVZ_S2_MEDIAN_SLACK_MS - 0.1;
    CHECK(ovz_compare_s2(&base, &run, why, sizeof(why)), "S2: under 1 ms added passes");
    run.latency_median_ms = 20 + OVZ_S2_MEDIAN_SLACK_MS + 0.5;
    CHECK(!ovz_compare_s2(&base, &run, why, sizeof(why)) && strstr(why, "median"), "S2: more fails");
    run.latency_count = 0;
    CHECK(!ovz_compare_s2(&base, &run, why, sizeof(why)) && strstr(why, "no key presses"), "S2: nothing measured fails");
}

static void put32(unsigned char* p, uint32_t v) {
    memcpy(p, &v, 4);
}

static void put64(unsigned char* p, uint64_t v) {
    memcpy(p, &v, 8);
}

static void test_modifiers(void) {
    const uint64_t afbc = (0x08ull << 56) | 0x1 | OVZ_AFBC_SPARSE | OVZ_AFBC_YTR; /* 16x16, sparse, YTR */
    char name[96], fc[5];
    unsigned char blob[24 + 3 * 4 + 2 * 24];
    uint64_t mods[4];
    uint32_t fmts[4];
    CHECK(ovz_mod_is_afbc(afbc) && !ovz_mod_is_afbc(OVZ_MOD_LINEAR) && !ovz_mod_is_afbc(OVZ_MOD_INVALID), "AFBC");
    CHECK(!ovz_mod_is_afbc((0x08ull << 56) | (0x1ull << 52)), "another ARM type is not AFBC");
    ovz_mod_name(afbc, name, sizeof(name));
    CHECK(!strcmp(name, "AFBC(16x16|YTR|SPARSE)"), "AFBC name: %s", name);
    ovz_mod_name(OVZ_MOD_LINEAR, name, sizeof(name));
    CHECK(!strcmp(name, "LINEAR"), "linear");
    ovz_mod_name(0x0100000000000001ull, name, sizeof(name));
    CHECK(!strcmp(name, "0x0100000000000001"), "another vendor's: %s", name);
    ovz_mod_name(afbc, name, 8);
    CHECK(strlen(name) == 7, "a short buffer truncates");
    ovz_fourcc_name(OVZ_FMT_ARGB8888, fc);
    CHECK(!strcmp(fc, "AR24"), "fourcc");
    ovz_fourcc_name(0x00313233u, fc);
    CHECK(!strcmp(fc, "321?"), "a non-printable byte");

    /* IN_FORMATS: three formats (XR24, AR24, NV12); LINEAR for all three, AFBC for AR24 only */
    memset(blob, 0, sizeof(blob));
    put32(blob + 0, 1);
    put32(blob + 8, 3);
    put32(blob + 12, 24);
    put32(blob + 16, 2);
    put32(blob + 20, 36);
    put32(blob + 24, OVZ_FMT_XRGB8888);
    put32(blob + 28, OVZ_FMT_ARGB8888);
    put32(blob + 32, OVZ_FOURCC('N', 'V', '1', '2'));
    put64(blob + 36, 0x7);
    put32(blob + 44, 0);
    put64(blob + 52, OVZ_MOD_LINEAR);
    put64(blob + 60, 0x2);
    put32(blob + 68, 0);
    put64(blob + 76, afbc);
    CHECK(ovz_in_formats_list(blob, sizeof(blob), fmts, 4) == 3 && fmts[1] == OVZ_FMT_ARGB8888, "the formats");
    CHECK(ovz_in_formats_mods(blob, sizeof(blob), OVZ_FMT_ARGB8888, mods, 4) == 2 && mods[0] == OVZ_MOD_LINEAR &&
              mods[1] == afbc,
          "AR24: linear and AFBC");
    CHECK(ovz_in_formats_mods(blob, sizeof(blob), OVZ_FMT_XRGB8888, mods, 4) == 1, "XR24: linear only");
    CHECK(ovz_in_formats_mods(blob, sizeof(blob), OVZ_FMT_ABGR8888, mods, 4) == 0, "a format it lacks");
    CHECK(ovz_in_formats_mods(blob, sizeof(blob), OVZ_FMT_ARGB8888, mods, 1) == 2, "the count past MAX");
    CHECK(ovz_in_formats_mods(blob, sizeof(blob) - 1, OVZ_FMT_ARGB8888, mods, 4) == -1, "a short blob");
    CHECK(ovz_in_formats_mods(blob, 10, OVZ_FMT_ARGB8888, mods, 4) == -1, "no header");
    /* Offsets shift the masks: LINEAR now covers formats 1 + (1, 2), that is NV12 only; AFBC
     * covers format 1 + 0, AR24. */
    put32(blob + 44, 1);
    put64(blob + 36, 0x6);
    put32(blob + 68, 1);
    put64(blob + 60, 0x1);
    CHECK(ovz_in_formats_mods(blob, sizeof(blob), OVZ_FMT_ARGB8888, mods, 4) == 1 && mods[0] == afbc,
          "an entry's offset shifts its mask");
}

static void test_plane_order(void) {
    /* VOP2 with the window-reorder patch: the menu's Cluster0 starts under the game's plane */
    ovz_zpos game = {41, 1, 1, 4, 0, 5}, menu = {51, 1, 1, 2, 0, 5};
    ovz_order o = ovz_plane_order(&game, &menu, -1);
    CHECK(o.menu == 5 && o.game == 0 && o.above == 1, "just above the game, which goes to the bottom");
    game.now = 5;
    o = ovz_plane_order(&game, &menu, -1);
    CHECK(o.menu == 5 && o.game == 0 && o.above == 1, "the game at the top makes room");
    o = ovz_plane_order(&game, &menu, 3);
    CHECK(o.menu == 3 && o.game == 0 && o.above == 1, "an explicit zpos");
    o = ovz_plane_order(&game, &menu, 0);
    CHECK(o.menu == 0 && o.game == -1 && o.above == 0, "an explicit zpos under the game");

    /* fixed planes, as mixers have them: nothing to set, the numbers decide */
    game.settable = menu.settable = 0;
    game.now = 1;
    menu.now = 2;
    o = ovz_plane_order(&game, &menu, -1);
    CHECK(o.menu == -1 && o.game == -1 && o.above == 1, "a fixed plane above the game");
    menu.now = 0;
    o = ovz_plane_order(&game, &menu, 7);
    CHECK(o.menu == -1 && o.above == 0, "a fixed plane under the game stays there, whatever was asked");
    menu.now = 1;
    CHECK(ovz_plane_order(&game, &menu, -1).above == 1, "the same zpos: the higher id is on top");
    menu.plane_id = 31;
    CHECK(ovz_plane_order(&game, &menu, -1).above == 0, "the same zpos: the lower id is under it");

    menu.has = 0;
    o = ovz_plane_order(&game, &menu, 3);
    CHECK(o.menu == -1 && o.game == -1 && o.above == -1, "no zpos property: the driver's own order");
}

static void test_kmsg(void) {
    uint64_t us = 0;
    const char* msg = NULL;
    CHECK(ovz_kmsg_parse("3,1234,5678901,-;rockchip-drm display-subsystem: [drm] *ERROR* POST_BUF_EMPTY irq err\n",
                         &us, &msg) &&
              us == 5678901 && !strncmp(msg, "rockchip-drm", 12),
          "a record");
    CHECK(!ovz_kmsg_parse("no semicolon", &us, &msg) && !ovz_kmsg_parse("3,x,5;m", &us, &msg) &&
              !ovz_kmsg_parse(NULL, &us, &msg),
          "bad records");
    CHECK(ovz_kmsg_parse("6,2,3,-,caller=T1;text", &us, &msg) && us == 3 && !strcmp(msg, "text"), "extra flags");
    CHECK(ovz_kmsg_is_display_error("[drm] *ERROR* POST_BUF_EMPTY irq err at vp0"), "POST_BUF_EMPTY");
    CHECK(ovz_kmsg_is_display_error("sun4i-drm: UI1 underflow"), "underflow");
    CHECK(ovz_kmsg_is_display_error("[CRTC:32:crtc-0] flip_done timed out"), "flip_done");
    CHECK(!ovz_kmsg_is_display_error("panfrost fde60000.gpu: js fault"), "a GPU fault is not a display error");
    CHECK(ovz_kmsg_is_gpu_reset("panfrost fde60000.gpu: gpu sched timeout, js=1"), "panfrost timeout");
    CHECK(ovz_kmsg_is_gpu_reset("lima 1c40000.gpu: gp task timeout"), "lima timeout");
    CHECK(ovz_kmsg_is_gpu_reset("panfrost ff9a0000.gpu: GPU soft reset"), "reset");
    CHECK(!ovz_kmsg_is_gpu_reset("usb 1-1: reset high-speed USB device"), "another driver's reset");
}

static uint32_t at(const ovz_image* im, int x, int y) {
    return im->px[(size_t)y * im->stride + (size_t)x];
}

static void test_pictures(void) {
    enum { W = 320, H = 240, S = 336 };
    uint32_t* px = calloc((size_t)S * H, 4);
    ovz_image im;
    ovz_band b;
    ovz_rect r[OVZ_GAME_RECTS_MAX];
    int i, n;
    CHECK(px != NULL, "alloc");
    if (!px) return;
    im.px = px;
    im.stride = S;
    im.w = W;
    im.h = H;
    ovz_fill(&im, -5, -5, 10, 10, 0xff123456u);
    CHECK(at(&im, 0, 0) == 0xff123456u && at(&im, 4, 4) == 0xff123456u && at(&im, 5, 5) == 0, "clipped fill");
    ovz_fill(&im, W - 2, H - 2, 50, 50, 0xffabcdefu);
    CHECK(at(&im, W - 1, H - 1) == 0xffabcdefu && px[(size_t)(H - 1) * S + W] == 0, "the stride's padding stays");

    ovz_game_frame(&im, 0, 0);
    CHECK(at(&im, 1, 1) == 0xffff0000u && at(&im, W - 2, 1) == 0xff00ff00u, "red top left, green top right");
    CHECK(at(&im, 1, H - 2) == 0xff0000ffu && at(&im, W - 2, H - 2) == 0xffffffffu, "blue bottom left, white bottom right");
    ovz_game_frame(&im, 7, 1);
    CHECK(at(&im, W / 2, H / 2) == 0xffffffffu && at(&im, 1, 1) == 0xffffffffu, "the flash frame is white");
    n = ovz_game_rects(W, H, 1234567890u, 0, r, OVZ_GAME_RECTS_MAX);
    CHECK(n <= OVZ_GAME_RECTS_MAX && n > 8, "the longest frame number fits: %d rects", n);
    CHECK(ovz_game_rects(W, H, 88, 0, NULL, 0) == ovz_game_rects(W, H, 88, 0, r, OVZ_GAME_RECTS_MAX),
          "counting without a buffer");
    CHECK(ovz_game_rects(W, H, 88, 0, r, 3) == ovz_game_rects(W, H, 88, 0, NULL, 0), "a short buffer is not overrun");

    b = ovz_band_for(W, H);
    ovz_game_z1(&im);
    CHECK(at(&im, b.x + 1, b.y + 1) == 0xff000000u, "the black strip");
    CHECK(at(&im, b.x + 1, b.y + b.step + 1) == 0xff000000u, "the reference starts at black");
    CHECK(at(&im, b.x + (OVZ_RAMP_STEPS - 1) * b.step + 1, b.y + b.step + 1) == 0xffffffffu, "and ends at white");

    ovz_menu_frame(&im, 1, 230, 0);
    CHECK(at(&im, 1, 1) == ovz_argb(230, 0, 0, 0, 1), "the scrim");
    CHECK(at(&im, 1, H - 2) == 0, "transparent below the scrim");
    CHECK(at(&im, b.x + 1, b.y + b.step + 1) == 0, "transparent over the reference ramp");
    for (i = 0; i < OVZ_RAMP_STEPS; i++) {
        uint32_t p = at(&im, b.x + i * b.step + 1, b.y + 1);
        uint32_t a = p >> 24, red = (p >> 16) & 0xff;
        uint32_t ref = at(&im, b.x + i * b.step + 1, b.y + b.step + 1); /* menu: 0 there */
        CHECK(ref == 0, "reference area clear");
        CHECK(red == a, "premultiplied white: colour equals alpha (step %d: %u, %u)", i, red, a);
    }
    ovz_menu_frame(&im, 0, 230, 0);
    CHECK(((at(&im, b.x + 2 * b.step + 1, b.y + 1) >> 16) & 0xff) == 0xff, "straight white keeps full colour");
    CHECK(ovz_argb(128, 255, 0, 0, 1) == 0x80800000u && ovz_argb(128, 255, 0, 0, 0) == 0x80ff0000u, "ovz_argb");
    free(px);
}

static void test_parse(void) {
    uint32_t u = 7;
    double d = 0;
    CHECK(ovz_parse_u32("42", &u) && u == 42, "decimal");
    CHECK(ovz_parse_u32("0x2a", &u) && u == 42, "hex");
    CHECK(!ovz_parse_u32("-1", &u) && !ovz_parse_u32("4x", &u) && !ovz_parse_u32("", &u) && u == 42, "bad");
    CHECK(ovz_parse_double("0.5", &d) && d == 0.5, "a fraction");
    CHECK(!ovz_parse_double("1.5s", &d) && !ovz_parse_double("nan", &d), "bad doubles");
}

int main(void) {
    test_checks();
    test_stats();
    test_flips();
    test_summary();
    test_modifiers();
    test_plane_order();
    test_kmsg();
    test_pictures();
    test_parse();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
