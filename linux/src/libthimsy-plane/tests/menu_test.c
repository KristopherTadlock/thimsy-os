/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's menu core tests (make check; docs/linux/overlay.md 11, phase O2): overlay.sock's
 * lines, the plane picker against each family's planes (4.3, the docked ARC with PLANE-DISPLAY), and the menu's state machine on an
 * injected clock: the path picker and its demotion, the release bookkeeping, `shown` and `hidden`,
 * the gate, the solo-commit timer, path (d)'s put-back before the gate lifts (and its time limit),
 * the mode set, path (c), and the heartbeat watchdog; rescue.sock's lines and the CPU Quick Menu over
 * the overlay's (W40-D13b). No libdrm, EGL or GL.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/menu.h"
#include "core/menu_plane.h"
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

static const int64_t MS = 1000000;

/* ---- overlay.sock's lines --------------------------------------------------------------------- */

static int parse(const char* s, tp_msg* m) { return tp_proto_parse(s, strlen(s), m); }

static void test_proto(void) {
    tp_msg m;
    char line[TP_PROTO_LINE_MAX];
    uint64_t mods[2] = {0x0800000000000071ull, 0x0800000000000051ull};

    CHECK(parse("frame 2\n", &m) && m.kind == TP_MSG_FRAME && m.idx == 2, "frame");
    CHECK(parse("frame 5", &m) && m.idx == 5, "frame in the linear set");
    CHECK(!parse("frame 6", &m) && m.kind == TP_MSG_UNKNOWN, "frame index out of range");
    CHECK(!parse("frame -1", &m), "negative index");
    CHECK(!parse("frame", &m) && !parse("frame 1 2", &m), "frame's word count");
    CHECK(parse("show", &m) && m.kind == TP_MSG_SHOW && parse("hide\n", &m) && m.kind == TP_MSG_HIDE, "show, hide");
    CHECK(parse("pause on", &m) && m.kind == TP_MSG_PAUSE_ON && parse("pause off", &m) && m.kind == TP_MSG_PAUSE_OFF,
          "pause");
    CHECK(!parse("pause maybe", &m) && !parse("pause", &m), "pause needs on or off");
    CHECK(parse("heartbeat", &m) && m.kind == TP_MSG_HEARTBEAT, "heartbeat");
    CHECK(parse("keep on", &m) && m.kind == TP_MSG_KEEP_ON && parse("keep off\n", &m) && m.kind == TP_MSG_KEEP_OFF &&
              !parse("keep", &m) && !parse("keep it", &m) && !parse("keep on on", &m),
          "keep");
    CHECK(!parse("show me", &m), "show takes no words");
    CHECK(!parse("", &m) && !parse("\n", &m), "empty");
    CHECK(!parse("frobnicate 1", &m), "an unknown verb is ignored");
    CHECK(tp_proto_parse("frame 1\nframe 2", 15, &m) == 0, "one line per message");

    tp_proto_buffers(line, sizeof(line), 0, 3, TP_FMT_ARGB8888, 0, 640, 480, 2560, TP_ALPHA_STRAIGHT);
    CHECK(strcmp(line, "buffers 0 3 0x34325241 0x0 640 480 2560 straight\n") == 0, "buffers line: '%s'", line);
    CHECK(parse(line, &m) && m.kind == TP_MSG_BUFFERS && m.first == 0 && m.n == 3 && m.format == TP_FMT_ARGB8888 &&
              m.modifier == 0 && m.w == 640 && m.h == 480 && m.pitch == 2560 && m.alpha == TP_ALPHA_STRAIGHT,
          "buffers round trip");
    CHECK(!parse("buffers 1 3 0x34325241 0x0 640 480 2560 premult", &m), "a set starts at 0 or 3");
    CHECK(!parse("buffers 3 4 0x34325241 0x0 640 480 2560 premult", &m), "at most three per set");
    CHECK(!parse("buffers 0 3 0x34325241 0x0 0 480 2560 premult", &m), "a zero size");
    CHECK(!parse("buffers 0 3 0x34325241 0x0 640 480 0 premult", &m), "a zero pitch");
    CHECK(!parse("buffers 0 3 0x34325241 0x0 640 480 2560 sideways", &m), "an unknown alpha form");
    CHECK(!parse("buffers 0 3 0x34325241 0x0 640 480 premult", &m), "the pitch is required");

    tp_proto_alloc(line, sizeof(line), 0, 3, TP_FMT_ARGB8888, 480, 640, TP_ALPHA_PREMULT, mods, 2);
    CHECK(strcmp(line, "alloc 0 3 0x34325241 480 640 premult 0x800000000000071,0x800000000000051\n") == 0,
          "alloc line: '%s'", line);
    CHECK(parse(line, &m) && m.kind == TP_MSG_ALLOC && m.mod_count == 2 && m.mods[0] == mods[0] && m.mods[1] == mods[1] &&
              m.w == 480 && m.h == 640,
          "alloc round trip");
    CHECK(!parse("alloc 0 3 0x34325241 480 640 premult 0x1,", &m), "a trailing comma");

    tp_proto_use(line, sizeof(line), 3);
    CHECK(strcmp(line, "use 3\n") == 0 && parse(line, &m) && m.kind == TP_MSG_USE && m.first == 3, "use: '%s'", line);
    tp_proto_release(line, sizeof(line), 4);
    CHECK(strcmp(line, "release 4\n") == 0 && parse(line, &m) && m.kind == TP_MSG_RELEASE && m.idx == 4, "release: '%s'",
          line);
    tp_proto_hello(line, sizeof(line), 1234);
    CHECK(strcmp(line, "hello 1 1234\n") == 0 && parse(line, &m) && m.kind == TP_MSG_HELLO && m.version == 1 &&
              m.pid == 1234,
          "hello: '%s'", line);
    tp_proto_path(line, sizeof(line), "d", "replace on the primary\n(no plane)");
    CHECK(strcmp(line, "path d replace on the primary (no plane)\n") == 0, "path line: '%s'", line);
    CHECK(parse(line, &m) && m.kind == TP_MSG_PATH && strcmp(m.text, "d replace on the primary (no plane)") == 0,
          "path's text: '%s'", m.text);
    CHECK(!parse("path e because", &m), "an unknown path");
    tp_proto_frozen(line, sizeof(line), TP_FMT_XRGB8888, 0x0800000000000071ull, 640, 480, 2560, 0);
    CHECK(strcmp(line, "frozen 0x34325258 0x800000000000071 640 480 2560 0\n") == 0 && parse(line, &m) &&
              m.kind == TP_MSG_FROZEN && m.pitch == 2560 && m.modifier == 0x0800000000000071ull &&
              m.format == TP_FMT_XRGB8888,
          "frozen round trip: '%s'", line);
    tp_proto_grid(line, sizeof(line), "x=320/2.250/bilinear y=unlocked(bob)");
    CHECK(strcmp(line, "grid x=320/2.250/bilinear y=unlocked(bob)\n") == 0, "grid line: '%s'", line);
    CHECK(parse(line, &m) && m.kind == TP_MSG_GRID && strcmp(m.text, "x=320/2.250/bilinear y=unlocked(bob)") == 0,
          "grid round trip");
    tp_proto_grid(line, sizeof(line), NULL);
    CHECK(strcmp(line, "grid x=off y=off\n") == 0, "grid with nothing to say: '%s'", line);
    tp_proto_target(line, sizeof(line), "composition");
    CHECK(strcmp(line, "target composition\n") == 0 && parse(line, &m) && m.kind == TP_MSG_TARGET, "target");
    tp_proto_target(line, sizeof(line), "weird");
    CHECK(strcmp(line, "target surface\n") == 0, "target's default");
    CHECK(!parse("target sideways", &m), "an unknown target");
    CHECK(parse("shader ok ", &m) && m.kind == TP_MSG_SHADER && strcmp(m.text, "ok") == 0, "shader: '%s'", m.text);
    tp_proto_verb("shader passes:12 too big\n", line, sizeof(line));
    CHECK(strcmp(line, "shader") == 0, "verb");
    /* Parity item 20's live turn lines. */
    tp_proto_turn(line, sizeof(line), 270);
    CHECK(strcmp(line, "turn 270\n") == 0 && parse(line, &m) && m.kind == TP_MSG_TURN && m.degrees == 270,
          "turn");
    tp_proto_rotation(line, sizeof(line), 90);
    CHECK(strcmp(line, "rotation 90\n") == 0 && parse(line, &m) && m.kind == TP_MSG_ROTATION &&
              m.degrees == 90,
          "rotation");
    tp_proto_turn(line, sizeof(line), 45);
    CHECK(strcmp(line, "turn 0\n") == 0, "turn's default");
    CHECK(!parse("turn 45", &m) && !parse("rotation 360", &m) && !parse("turn", &m), "bad turns");
}

/* Nano has its own copy of these words (DisplayOverlayPlane.cpp, OverlayRgbFollow.h): written out here,
 * so that a change on this side alone is seen. */
static void test_words_nano_reads(void) {
    char line[TP_PROTO_LINE_MAX];
    uint64_t mods[TP_PROTO_MODS_MAX];
    tp_msg m;
    int i;
    CHECK(strcmp(tp_menu_path_name(TP_MP_A), "a") == 0 && strcmp(tp_menu_path_name(TP_MP_B), "b") == 0 &&
              strcmp(tp_menu_path_name(TP_MP_C), "c") == 0 && strcmp(tp_menu_path_name(TP_MP_D), "d") == 0 &&
              strcmp(tp_menu_path_name(TP_MP_NONE), "none") == 0,
          "the paths' names");
    CHECK(strcmp(tp_alpha_name(TP_ALPHA_PREMULT), "premult") == 0 &&
              strcmp(tp_alpha_name(TP_ALPHA_STRAIGHT), "straight") == 0 &&
              strcmp(tp_alpha_name(TP_ALPHA_OPAQUE), "opaque") == 0,
          "the alpha forms' names");
    CHECK(TP_SAMPLE_MAGIC == 0x504d5354u, "the samples' magic");
    /* The ARC's Cluster0 offers more modifiers than a line takes: as many as the hook keeps go whole. */
    for (i = 0; i < TP_PROTO_MODS_MAX; i++) mods[i] = 0x08000000ffffff00ull + (uint64_t)i;
    i = tp_proto_alloc(line, sizeof(line), 0, 3, TP_FMT_ARGB8888, 1920, 1080, TP_ALPHA_PREMULT, mods, TP_PROTO_MODS_MAX);
    CHECK(i == (int)strlen(line) && line[i - 1] == '\n', "`alloc` with 8 modifiers fits its line (%d)", i);
    CHECK(parse(line, &m) && m.kind == TP_MSG_ALLOC && m.mod_count == 8 && m.mods[7] == mods[7], "and is read whole");
}

/* `shot` and its answers (the Screenshot tile, parity-09). */
static void test_shot(void) {
    tp_msg m;
    char line[TP_PROTO_LINE_MAX];
    CHECK(parse("shot 7\n", &m) && m.kind == TP_MSG_SHOT && m.shot_id == 7, "shot");
    CHECK(parse("shot 7 640 480 2560", &m) && m.kind == TP_MSG_SHOT_ANSWER && m.shot_id == 7 && m.w == 640 &&
              m.h == 480 && m.shot_stride == 2560 && m.text[0] == '\0',
          "shot answer");
    CHECK(parse("shot 7 fail no-frame", &m) && m.kind == TP_MSG_SHOT_ANSWER && strcmp(m.text, "no-frame") == 0,
          "shot fail");
    CHECK(parse("shot 7 fail no-context", &m) && parse("shot 7 fail memfd", &m), "shot fail whys");
    CHECK(!parse("shot", &m) && !parse("shot -1", &m) && !parse("shot 7 0 480 2560", &m) &&
              !parse("shot 7 640 480 100", &m) && !parse("shot 7 fail sideways", &m) && !parse("shot 7 640", &m),
          "shot's words refused");
    tp_proto_shot(line, sizeof(line), 9);
    CHECK(strcmp(line, "shot 9\n") == 0 && parse(line, &m) && m.kind == TP_MSG_SHOT, "shot round trip");
    tp_proto_shot_answer(line, sizeof(line), 9, 640, 480, 2560);
    CHECK(strcmp(line, "shot 9 640 480 2560\n") == 0 && parse(line, &m) && m.kind == TP_MSG_SHOT_ANSWER,
          "shot answer round trip");
    tp_proto_shot_fail(line, sizeof(line), 9, "no-frame");
    CHECK(strcmp(line, "shot 9 fail no-frame\n") == 0 && parse(line, &m), "shot fail round trip");
    tp_proto_shot_fail(line, sizeof(line), 9, "bogus");
    CHECK(strcmp(line, "shot 9 fail memfd\n") == 0, "an unknown why is memfd");
}

/* `sample` and `samples`, and the shared samples' seqlock (Follow Screen over the game, W40-D12b). */
static void test_samples(void) {
    tp_msg m;
    char line[TP_PROTO_LINE_MAX];
    static uint32_t map[(TP_SAMPLE_HEADER + 2 * 8 * 8 * 4) / 4 + 16];
    uint8_t out[8 * 8 * 4];
    const size_t bytes = tp_sample_bytes(8);
    int n = -1;
    uint8_t* slot;

    CHECK(parse("sample 16 30 1\n", &m) && m.kind == TP_MSG_SAMPLE && m.sample_n == 16 && m.sample_fps == 30 &&
              m.sample_prefx == 1,
          "sample");
    CHECK(parse("sample 8 60 0", &m) && m.sample_n == 8 && m.sample_fps == 60 && m.sample_prefx == 0, "sample's ends");
    CHECK(parse("sample off", &m) && m.kind == TP_MSG_SAMPLE && m.sample_n == 0, "sample off");
    CHECK(!parse("sample 7 30 1", &m) && !parse("sample 257 30 1", &m), "n from 8 to 256");
    CHECK(!parse("sample 16 0 1", &m) && !parse("sample 16 61 1", &m), "fps from 1 to 60");
    CHECK(!parse("sample 16 30 2", &m) && !parse("sample 16 30", &m) && !parse("sample", &m), "sample's words");
    CHECK(!parse("sample on", &m) && !parse("sample off now", &m), "only off");
    CHECK(parse("samples 16", &m) && m.kind == TP_MSG_SAMPLES && m.sample_n == 16, "samples");
    CHECK(!parse("samples 4", &m) && !parse("samples", &m) && !parse("samples 16 1", &m), "samples' words");
    tp_proto_sample(line, sizeof(line), 24, 30, 1);
    CHECK(strcmp(line, "sample 24 30 1\n") == 0 && parse(line, &m) && m.sample_n == 24, "sample round trip: '%s'", line);
    tp_proto_sample(line, sizeof(line), 0, 30, 1);
    CHECK(strcmp(line, "sample off\n") == 0, "sample off written: '%s'", line);
    tp_proto_samples(line, sizeof(line), 24);
    CHECK(strcmp(line, "samples 24\n") == 0 && parse(line, &m) && m.kind == TP_MSG_SAMPLES, "samples round trip");

    CHECK(tp_sample_bytes(8) == TP_SAMPLE_HEADER + 512u && tp_sample_bytes(7) == 0 && tp_sample_bytes(257) == 0,
          "the samples' size");
    CHECK(bytes <= sizeof(map), "the test's map holds 8 x 8");
    memset(map, 0, sizeof(map));
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 0, "no samples before init");
    tp_sample_init(map, 8);
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 0 && n == 8, "init: the size, no sample yet");
    slot = tp_sample_next_slot(map);
    memset(slot, 0x11, 8 * 8 * 4);
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 0, "a sample being written is not read");
    tp_sample_commit(map);
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 1 && out[0] == 0x11 && out[255] == 0x11, "sample 1");
    slot = tp_sample_next_slot(map);
    CHECK(slot == (uint8_t*)map + TP_SAMPLE_HEADER, "sample 2 goes in slot 0, sample 1 was in slot 1");
    memset(slot, 0x22, 8 * 8 * 4);
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 1 && out[0] == 0x11,
          "the writer works in the other slot: sample 1 still whole");
    tp_sample_commit(map);
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 2 && out[0] == 0x22, "sample 2");
    CHECK(tp_sample_read(map, bytes, out, 16, &n) == 0, "out too small");
    CHECK(tp_sample_read(map, TP_SAMPLE_HEADER + 100u, out, sizeof(out), &n) == 0, "a map too small for its n");
    ((uint32_t*)map)[0] = 0;
    CHECK(tp_sample_read(map, bytes, out, sizeof(out), &n) == 0, "not a samples map");
    tp_sample_init(map, 8);
    ((uint32_t*)map)[2] = 0xffffffffu;
    slot = tp_sample_next_slot(map);
    memset(slot, 0x33, 8 * 8 * 4);
    tp_sample_commit(map);
    CHECK(((uint32_t*)map)[2] == 2u && tp_sample_read(map, bytes, out, sizeof(out), &n) == 2 && out[0] == 0x33,
          "seq skips 0 on wrap, in the slot it wrote");
    ((uint32_t*)map)[1] = 300;
    CHECK(tp_sample_read(map, (size_t)1 << 30, out, sizeof(out), &n) == 0 && n == 0, "an n out of range");
}

/* A writer that never rests, each sample one byte value throughout, against a reader: no copy the
 * reader takes for whole may mix two samples. With a seq one higher taken for whole it did: the
 * writer, done with the other slot, was already filling the copied one again. The writer fills a
 * slot from its end, a byte at a time: over what a copy under way has yet to reach, and slower than
 * the copy, so most reads meet no new sample at all. */
#define TEAR_N 256
static uint8_t s_tear_map[TP_SAMPLE_HEADER + 2u * TEAR_N * TEAR_N * 4u];
static int s_tear_stop;

static void tear_write(uint8_t v) {
    uint8_t* slot = tp_sample_next_slot(s_tear_map);
    size_t i;
    for (i = (size_t)TEAR_N * TEAR_N * 4u; i-- > 0;) __atomic_store_n(&slot[i], v, __ATOMIC_RELAXED);
    tp_sample_commit(s_tear_map);
}

static void* tear_writer(void* arg) {
    uint8_t v = 2;
    (void)arg;
    while (!__atomic_load_n(&s_tear_stop, __ATOMIC_RELAXED)) {
        tear_write(v);
        v = (uint8_t)(v == 255 ? 1 : v + 1);
    }
    return NULL;
}

static void test_samples_never_torn(void) {
    static uint8_t out[TEAR_N * TEAR_N * 4];
    const size_t one = sizeof(out);
    pthread_t writer;
    int whole = 0, torn = 0, n = 0, reads;
    memset(s_tear_map, 0, sizeof(s_tear_map));
    tp_sample_init(s_tear_map, TEAR_N);
    tear_write(1);
    s_tear_stop = 0;
    if (pthread_create(&writer, NULL, tear_writer, NULL) != 0) {
        CHECK(0, "the writer's thread");
        return;
    }
    for (reads = 0; reads < 8000; reads++) {
        size_t i;
        if (tp_sample_read(s_tear_map, sizeof(s_tear_map), out, one, &n) == 0) continue;
        whole++;
        /* The writer fills from the end, so a mixed copy shows in its last byte; the rest in steps. */
        if (out[one - 1] != out[0]) {
            torn++;
            continue;
        }
        for (i = 61; i < one; i += 61)
            if (out[i] != out[0]) {
                torn++;
                break;
            }
    }
    __atomic_store_n(&s_tear_stop, 1, __ATOMIC_RELAXED);
    pthread_join(writer, NULL);
    CHECK(torn == 0, "%d of %d copies taken for whole mixed two samples", torn, whole);
    CHECK(whole > reads / 2, "the reader got %d samples in %d reads past a writer that never rests", whole, reads);
}

static int rparse(const char* s, tp_rmsg* m) { return tp_rescue_parse(s, strlen(s), m); }

static void test_rescue_proto(void) {
    tp_rmsg m;
    char line[TP_PROTO_LINE_MAX];
    CHECK(rparse("alloc\n", &m) && m.kind == TP_RMSG_ALLOC, "alloc");
    CHECK(rparse("frame 1", &m) && m.kind == TP_RMSG_FRAME && m.idx == 1, "frame 1");
    CHECK(rparse("frame 0", &m) && m.idx == 0, "frame 0");
    CHECK(!rparse("frame 2", &m) && m.kind == TP_RMSG_UNKNOWN, "two buffers: no frame 2");
    CHECK(!rparse("frame", &m) && !rparse("frame -1", &m), "frame needs its index");
    CHECK(rparse("show", &m) && m.kind == TP_RMSG_SHOW && rparse("hide\n", &m) && m.kind == TP_RMSG_HIDE, "show, hide");
    CHECK(!rparse("alloc 2", &m) && !rparse("show now", &m), "no extra words");
    CHECK(!rparse("pause on", &m) && !rparse("", &m), "overlay.sock's lines are not rescue.sock's");
    CHECK(tp_rescue_parse("show\nhide", 9, &m) == 0, "one line per message");
    tp_rescue_hello(line, sizeof(line), 480, 854, 90);
    CHECK(strcmp(line, "hello 480 854 90\n") == 0, "hello: '%s'", line);
    tp_rescue_hello(line, sizeof(line), 640, 480, 45);
    CHECK(strcmp(line, "hello 640 480 0\n") == 0, "a turn that is not a right angle is 0: '%s'", line);
    tp_rescue_buffers(line, sizeof(line), 640, 480, 2560);
    CHECK(strcmp(line, "buffers 640 480 2560\n") == 0, "buffers: '%s'", line);
    tp_rescue_presented(line, sizeof(line), 1);
    CHECK(strcmp(line, "presented 1\n") == 0, "presented: '%s'", line);
}

/* ---- The plane picker -------------------------------------------------------------------------- */

static tp_plane_info plane(uint32_t id, int type, uint32_t crtcs) {
    tp_plane_info p;
    memset(&p, 0, sizeof(p));
    p.id = id;
    p.type = type;
    p.possible_crtcs = crtcs;
    p.argb_linear = p.xrgb_linear = 1;
    return p;
}

static void zpos(tp_plane_info* p, int immutable, uint64_t lo, uint64_t hi, uint64_t value) {
    p->has_zpos = 1;
    p->zpos_immutable = immutable;
    p->zpos_min = lo;
    p->zpos_max = hi;
    p->zpos_value = value;
}

static void afbc_only(tp_plane_info* p) {
    p->argb_linear = 0;
    p->xrgb_linear = 0;
    p->argb_afbc = 1;
    p->afbc_count = 1;
    p->afbc_mods[0] = 0x0800000000000071ull;
}

static void test_planes(void) {
    tp_plane_info pl[6];
    tp_plane_pick k;

    /* The ARC on mainline: the DSI CRTC (index 1) has Esmart0 (primary) and Cluster0 (AFBC only).
     * Smart0 is VP0's primary and never the menu's on VP1. */
    pl[0] = plane(31, TP_PLANE_PRIMARY, 1u << 0); /* Smart0 */
    zpos(&pl[0], 0, 0, 3, 0);
    pl[1] = plane(41, TP_PLANE_PRIMARY, 1u << 1); /* Esmart0 */
    zpos(&pl[1], 0, 0, 3, 1);
    pl[1].crtc_id = 80;
    pl[2] = plane(51, TP_PLANE_OVERLAY, 3u); /* Cluster0 */
    zpos(&pl[2], 0, 0, 3, 3);
    afbc_only(&pl[2]);
    pl[2].has_blend = pl[2].blend_premult_ok = 1;
    pl[2].blend_premult = 1;
    tp_plane_pick_menu(pl, 3, 1, 80, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 2 && k.primary == 1 && k.game == 1, "ARC: Cluster0 over Esmart0 (%s)",
          k.reason);
    CHECK(k.nano_allocates && k.alpha == TP_ALPHA_PREMULT && k.set_blend && k.blend == 1, "ARC: AFBC from Nano, premultiplied");
    CHECK(k.set_zpos && k.zpos == 3 && k.set_game_zpos && k.game_zpos == 0, "ARC: zpos set explicitly on both planes");

    /* ROCKNIX's reorder puts the primary's default above Cluster0: the explicit zpos still lifts it. */
    pl[1].zpos_value = 3;
    pl[2].zpos_value = 1;
    tp_plane_pick_menu(pl, 3, 1, 80, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 2 && k.zpos == 3 && k.game_zpos == 0, "ARC (reorder): still above");

    /* A game Thimsy's SDL put on Cluster0 (Z5): the menu goes on the free primary Esmart0, linear. */
    pl[2].game_uses = 1;
    pl[2].zpos_value = 3;
    tp_plane_pick_menu(pl, 3, 1, 80, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 1 && k.menu_on_primary && k.game == 2 && !k.nano_allocates,
          "Z5: menu on Esmart0 (%s)", k.reason);
    pl[2].game_uses = 0;

    /* Immutable zpos below the game's: no plane. */
    pl[2].zpos_immutable = 1;
    pl[2].zpos_value = 0;
    pl[1].zpos_immutable = 1;
    pl[1].zpos_value = 2;
    tp_plane_pick_menu(pl, 3, 1, 80, "rockchip", &k);
    CHECK(k.kind == TP_PICK_NONE && k.menu < 0, "a plane fixed below the game's is never the menu's");

    /* RK3326 (px30 vopb): no zpos anywhere; win2 the cursor is preferred (path b), win1 the backup. */
    pl[0] = plane(30, TP_PLANE_PRIMARY, 1u);
    pl[0].crtc_id = 60;
    pl[1] = plane(35, TP_PLANE_OVERLAY, 1u);
    pl[2] = plane(40, TP_PLANE_CURSOR, 1u);
    tp_plane_pick_menu(pl, 3, 0, 60, "rockchip", &k);
    CHECK(k.kind == TP_PICK_CURSOR && k.menu == 2 && !k.set_zpos && k.alpha == TP_ALPHA_PREMULT, "RK3326: win2 (%s)",
          k.reason);
    tp_plane_pick_menu(pl, 2, 0, 60, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 1, "RK3326 without its cursor: win1");

    /* H700 (sun4i-drm): UI0 primary, UI1 an overlay, no pixel blend mode: straight alpha. */
    pl[0] = plane(30, TP_PLANE_PRIMARY, 1u);
    zpos(&pl[0], 0, 0, 3, 1);
    pl[0].crtc_id = 60;
    pl[1] = plane(36, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[1], 0, 0, 3, 2);
    pl[1].has_alpha = 1;
    pl[1].alpha_max = 0xffff;
    tp_plane_pick_menu(pl, 2, 0, 60, "sun4i-drm", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 1 && k.alpha == TP_ALPHA_STRAIGHT && !k.set_blend, "H700: straight on UI1");
    CHECK(k.set_alpha && k.alpha_value == 0xffff, "H700: plane alpha opaque");

    /* S922X: OSD1 is the only RGB plane, VD1 takes no ARGB: no menu plane, paths (c) and (d). */
    pl[0] = plane(30, TP_PLANE_PRIMARY, 1u);
    zpos(&pl[0], 1, 1, 1, 1);
    pl[0].crtc_id = 60;
    pl[1] = plane(33, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[1], 1, 0, 0, 0);
    pl[1].argb_linear = pl[1].xrgb_linear = 0;
    tp_plane_pick_menu(pl, 2, 0, 60, "meson", &k);
    CHECK(k.kind == TP_PICK_NONE && k.primary == 0, "S922X: no menu plane (%s)", k.reason);

    /* A plane of another CRTC is never picked. */
    pl[1] = plane(33, TP_PLANE_OVERLAY, 2u);
    zpos(&pl[1], 0, 0, 3, 3);
    pl[0].zpos_immutable = 0;
    tp_plane_pick_menu(pl, 2, 0, 60, "meson", &k);
    CHECK(k.kind == TP_PICK_NONE, "another CRTC's plane");
    tp_plane_pick_menu(pl, 2, 40, 60, NULL, &k);
    CHECK(k.kind == TP_PICK_NONE && k.menu < 0, "no CRTC");
}

/* The ARC docked (PLANE-DISPLAY, overlay.md 4.3): the game on VP0 (HDMI, index 0), whose primary
 * is Smart0; the panel's VP1 off. Cluster0 serves VP0 then, and never while VP1 shows it. */
static void test_planes_docked(void) {
    tp_plane_info pl[3];
    tp_plane_pick k;
    pl[0] = plane(31, TP_PLANE_PRIMARY, 1u << 0); /* Smart0 */
    zpos(&pl[0], 0, 0, 3, 0);
    pl[0].crtc_id = 70;
    pl[1] = plane(41, TP_PLANE_PRIMARY, 1u << 1); /* Esmart0, VP1's, off */
    zpos(&pl[1], 0, 0, 3, 1);
    pl[2] = plane(51, TP_PLANE_OVERLAY, 3u); /* Cluster0 */
    zpos(&pl[2], 0, 0, 3, 3);
    afbc_only(&pl[2]);
    pl[2].has_blend = pl[2].blend_premult_ok = 1;
    pl[2].blend_premult = 1;
    tp_plane_pick_menu(pl, 3, 0, 70, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 2 && k.primary == 0 && k.game == 0 && k.nano_allocates,
          "docked: Cluster0 over Smart0 on VP0 (%s)", k.reason);
    CHECK(k.set_zpos && k.zpos == 3 && k.set_game_zpos && k.game_zpos == 0, "docked: zpos on both");
    CHECK(!tp_plane_busy_elsewhere(&pl[2], 70), "a plane on no CRTC is free");

    /* Cluster0 still on VP1 (the panel lit beside the TV): not the menu's. */
    pl[2].crtc_id = 80;
    pl[2].fb_id = 300;
    CHECK(tp_plane_busy_elsewhere(&pl[2], 70) && !tp_plane_busy_elsewhere(&pl[2], 80), "busy on the other CRTC only");
    tp_plane_pick_menu(pl, 3, 0, 70, "rockchip", &k);
    CHECK(k.kind == TP_PICK_NONE && k.menu < 0 && k.primary == 0, "VP1's Cluster0 is never taken (%s)", k.reason);

    /* The menu's own plane on the game's CRTC (a re-pick while it is up) is still a candidate. */
    pl[2].crtc_id = 70;
    tp_plane_pick_menu(pl, 3, 0, 70, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 2, "on the game's own CRTC it stays the menu's");
}

/* More than one plane could carry the menu, and planes whose order is fixed or half known. */
static void test_planes_compete(void) {
    tp_plane_info pl[3];
    tp_plane_pick k;
    pl[0] = plane(30, TP_PLANE_PRIMARY, 1u);
    zpos(&pl[0], 0, 0, 3, 0);
    pl[0].crtc_id = 60;
    pl[1] = plane(35, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[1], 0, 0, 3, 1);
    afbc_only(&pl[1]);
    pl[2] = plane(36, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[2], 0, 0, 2, 2);
    tp_plane_pick_menu(pl, 3, 0, 60, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 2 && !k.nano_allocates,
          "linear before AFBC, though it reaches less high (%s)", k.reason);
    pl[1] = plane(35, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[1], 0, 0, 3, 1);
    tp_plane_pick_menu(pl, 3, 0, 60, "rockchip", &k);
    CHECK(k.menu == 1 && k.zpos == 3, "of two alike the one that reaches higher (%s)", k.reason);

    /* An atomic game on two planes: the menu goes above the upper one, on neither. */
    pl[0].game_uses = pl[1].game_uses = 1;
    zpos(&pl[2], 0, 0, 3, 2);
    tp_plane_pick_menu(pl, 3, 0, 60, "rockchip", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.game == 1 && k.menu == 2, "over the game's upper plane (%s)", k.reason);

    /* A fixed order: nothing to set, and only a plane above the game's will do. */
    pl[0] = plane(30, TP_PLANE_PRIMARY, 1u);
    zpos(&pl[0], 1, 1, 1, 1);
    pl[0].crtc_id = 60;
    pl[1] = plane(35, TP_PLANE_OVERLAY, 1u);
    zpos(&pl[1], 1, 2, 2, 2);
    tp_plane_pick_menu(pl, 2, 0, 60, "meson", &k);
    CHECK(k.kind == TP_PICK_PLANE && k.menu == 1 && !k.set_zpos && !k.set_game_zpos, "fixed above the game's (%s)",
          k.reason);
    zpos(&pl[1], 1, 1, 1, 1);
    tp_plane_pick_menu(pl, 2, 0, 60, "meson", &k);
    CHECK(k.kind == TP_PICK_NONE, "level with the game's is not above it");
    pl[1].has_zpos = 0;
    tp_plane_pick_menu(pl, 2, 0, 60, "meson", &k);
    CHECK(k.kind == TP_PICK_NONE, "nor is a plane whose place is unknown");
}

/* An IN_FORMATS blob: XR24 and AR24, linear for both, one AFBC modifier for AR24 only. */
static void test_in_formats(void) {
    unsigned char blob[24 + 8 + 2 * 24];
    uint32_t head[6] = {1, 0, 2, 24, 2, 32};
    uint32_t formats[2] = {TP_FMT_XRGB8888, TP_FMT_ARGB8888};
    struct {
        uint64_t formats;
        uint32_t offset, pad;
        uint64_t modifier;
    } mods[2] = {{3, 0, 0, 0}, {2, 0, 0, 0x0800000000000071ull}};
    tp_plane_info p;
    memset(blob, 0, sizeof(blob));
    memcpy(blob, head, sizeof(head));
    memcpy(blob + 24, formats, sizeof(formats));
    memcpy(blob + 32, mods, sizeof(mods));
    memset(&p, 0, sizeof(p));
    CHECK(tp_plane_read_in_formats(blob, sizeof(blob), TP_FMT_ARGB8888, &p) && p.argb_linear && p.argb_afbc &&
              p.afbc_count == 1 && p.afbc_mods[0] == 0x0800000000000071ull,
          "AR24: linear and one AFBC modifier");
    CHECK(tp_plane_read_in_formats_xrgb(blob, sizeof(blob), &p) && p.xrgb_linear, "XR24 linear");
    memset(&p, 0, sizeof(p));
    CHECK(tp_plane_read_in_formats(blob, sizeof(blob), 0x3231564e /* NV12 */, &p) && !p.argb_linear && !p.argb_afbc,
          "a format not offered");
    p.argb_linear = 1;
    CHECK(!tp_plane_read_in_formats(blob, 40, TP_FMT_ARGB8888, &p) && p.argb_linear,
          "a truncated blob: what was known of the plane stays");
    CHECK(TP_MOD_IS_AFBC(0x0800000000000071ull) && !TP_MOD_IS_AFBC(0) && !TP_MOD_IS_AFBC(0x0810000000000001ull),
          "AFBC modifiers");
}

/* VOP2's Cluster0 offers more AFBC modifiers than the plane info keeps: the first 8, and no more. */
static void test_in_formats_many(void) {
    struct {
        uint64_t formats;
        uint32_t offset, pad;
        uint64_t modifier;
    } mods[10];
    unsigned char blob[32 + sizeof(mods)];
    uint32_t head[6] = {1, 0, 1, 24, 10, 32};
    uint32_t format = TP_FMT_ARGB8888;
    tp_plane_info p;
    int i;
    memset(mods, 0, sizeof(mods));
    for (i = 0; i < 10; i++) {
        mods[i].formats = 1;
        mods[i].modifier = 0x0800000000000001ull + (uint64_t)i;
    }
    memset(blob, 0, sizeof(blob));
    memcpy(blob, head, sizeof(head));
    memcpy(blob + 24, &format, sizeof(format));
    memcpy(blob + 32, mods, sizeof(mods));
    memset(&p, 0, sizeof(p));
    CHECK(tp_plane_read_in_formats(blob, sizeof(blob), TP_FMT_ARGB8888, &p) && !p.argb_linear && p.argb_afbc &&
              p.afbc_count == TP_PLANE_MODS && p.afbc_mods[0] == mods[0].modifier &&
              p.afbc_mods[TP_PLANE_MODS - 1] == mods[TP_PLANE_MODS - 1].modifier,
          "10 offered, %d kept", p.afbc_count);
}

/* ---- The path picker -------------------------------------------------------------------------- */

static tp_menu_facts facts_plane(void) {
    tp_menu_facts f;
    memset(&f, 0, sizeof(f));
    f.menu_plane = 1;
    f.atomic_ok = f.universal_ok = 1;
    f.primary_ok = 1;
    f.have_display = 1;
    f.set0_linear = 1;
    snprintf(f.plane_reason, sizeof(f.plane_reason), "overlay plane 51");
    return f;
}

static void test_pick_path(void) {
    char why[TP_MENU_REASON_MAX];
    tp_menu_facts f = facts_plane();
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_A && strcmp(why, "overlay plane 51") == 0, "(a)");
    CHECK(tp_menu_pick_path(&f, 1, 0, why, sizeof(why)) == TP_MP_A, "(a) under the gate too (solo commits)");
    CHECK(tp_menu_pick_path(&f, 0, 1, why, sizeof(why)) == TP_MP_C && strstr(why, "refused"), "demoted, gate off: (c)");
    CHECK(tp_menu_pick_path(&f, 1, 1, why, sizeof(why)) == TP_MP_D, "demoted, gated: (d)");
    f.atomic_ok = 0; /* a process name starting with X */
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_C && strstr(why, "atomic"), "no atomic cap: (c): %s", why);
    CHECK(tp_menu_pick_path(&f, 1, 0, why, sizeof(why)) == TP_MP_C && strstr(why, "not held"),
          "no atomic cap and no mode set kept: (c), and the game goes on");
    f.legacy_solo = 1;
    CHECK(tp_menu_pick_path(&f, 1, 0, why, sizeof(why)) == TP_MP_D, "no atomic cap, gated: (d) by the mode set");
    f = facts_plane();
    f.menu_plane = 0;
    f.cursor_plane = 1;
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_B, "(b)");
    CHECK(tp_menu_pick_path(&f, 0, 1, why, sizeof(why)) == TP_MP_C &&
              tp_menu_pick_path(&f, 1, 1, why, sizeof(why)) == TP_MP_D,
          "(b) demoted: (c), and (d) under the gate");
    f.universal_ok = 0;
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_C, "(b) without its cap: (c)");
    f = facts_plane();
    f.menu_plane = 0;
    f.have_display = 0;
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_NONE, "no plane, no display: none");
    f.forced = TP_MP_D;
    CHECK(tp_menu_pick_path(&f, 0, 0, why, sizeof(why)) == TP_MP_D, "forced");
    CHECK(tp_menu_forced_path("a") == TP_MP_A && tp_menu_forced_path("b") == TP_MP_B &&
              tp_menu_forced_path("c") == TP_MP_C && tp_menu_forced_path("d") == TP_MP_D &&
              tp_menu_forced_path("e") == TP_MP_NONE && tp_menu_forced_path("") == TP_MP_NONE &&
              tp_menu_forced_path("ab") == TP_MP_NONE && tp_menu_forced_path(NULL) == TP_MP_NONE,
          "THIMSY_MENU_PATH");
}

/* ---- The state machine ------------------------------------------------------------------------ */

/* The events as a string, e.g. "path release:0 shown". */
static const char* events(tp_menu* m) {
    static char out[512];
    tp_menu_ev e[TP_MENU_EV_MAX];
    int n = tp_menu_take_events(m, e, TP_MENU_EV_MAX), i;
    size_t len = 0;
    out[0] = '\0';
    for (i = 0; i < n; i++) {
        const char* name = "?";
        switch (e[i].kind) {
            case TP_EV_RELEASE: name = "release"; break;
            case TP_EV_SHOWN: name = "shown"; break;
            case TP_EV_HIDDEN: name = "hidden"; break;
            case TP_EV_PATH: name = "path"; break;
            case TP_EV_FROZEN: name = "frozen"; break;
            case TP_EV_USE: name = "use"; break;
            case TP_EV_GATE: name = "gate"; break;
            case TP_EV_LINEAR: name = "linear"; break;
            case TP_EV_PRESENTED: name = "presented"; break;
        }
        if (e[i].kind == TP_EV_RELEASE || e[i].kind == TP_EV_USE || e[i].kind == TP_EV_GATE ||
            e[i].kind == TP_EV_PRESENTED)
            len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%s:%d", len ? " " : "", name, e[i].idx);
        else
            len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%s", len ? " " : "", name);
        if (len >= sizeof(out)) break;
    }
    return out;
}

static void start(tp_menu* m, const tp_menu_facts* f, int64_t now) {
    tp_menu_init(m);
    tp_menu_set_facts(m, f);
    tp_menu_connected(m, now);
    tp_menu_set_made(m, 0, 3);
    events(m);
}

/* A game commit, as the shell reports it: the plan, accepted, non-blocking. */
static void game_commit(tp_menu* m, int64_t now, tp_menu_plan* p) {
    tp_menu_plan_game(m, p);
    tp_menu_committed(m, p, 1, 0, 1, now);
}

static void test_hidden_and_path_a(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 1000 * MS;
    tp_menu_init(&m);
    tp_menu_set_facts(&m, &f);
    CHECK(strcmp(events(&m), "path") == 0 && m.path == TP_MP_A, "the path is reported");
    tp_menu_connected(&m, t);
    tp_menu_set_made(&m, 0, 3);
    CHECK(!tp_menu_busy(&m) && !tp_menu_gate(&m), "hidden: not busy, no gate");
    tp_menu_plan_game(&m, &p);
    CHECK(!p.touch, "hidden: the game's flip passes through");
    tp_menu_plan_solo(&m, t, &p);
    CHECK(!p.touch, "hidden: the hook commits nothing");

    /* Summon with the gate off (a game recorded as running with it, Z8): the flips carry the menu. */
    tp_menu_frame(&m, 0, t);
    tp_menu_show(&m, t);
    CHECK(tp_menu_busy(&m) && strcmp(events(&m), "") == 0, "shown is not answered before a commit");
    tp_menu_plan_game(&m, &p);
    CHECK(p.touch && p.mech == TP_MECH_PLANE && p.idx == 0 && p.test_first, "the first enable is tested first");
    tp_menu_committed(&m, &p, 1, 0, 1, t);
    CHECK(strcmp(events(&m), "") == 0, "a non-blocking commit: not known complete yet");
    game_commit(&m, t + 16 * MS, &p);
    CHECK(!p.touch && strcmp(events(&m), "shown") == 0, "the next commit proves it: shown");
    tp_menu_frame(&m, 1, t + 20 * MS);
    game_commit(&m, t + 33 * MS, &p);
    CHECK(p.touch && p.idx == 1 && !p.test_first, "a new frame rides the next flip, no test");
    CHECK(strcmp(events(&m), "") == 0, "buffer 0 is still being replaced");
    game_commit(&m, t + 50 * MS, &p);
    CHECK(strcmp(events(&m), "release:0") == 0, "released only after the replacing commit completed");
    /* Two frames before a flip: the older goes back at once. */
    tp_menu_frame(&m, 0, t + 55 * MS);
    tp_menu_frame(&m, 2, t + 60 * MS);
    CHECK(strcmp(events(&m), "release:0") == 0, "a superseded frame is released at once");
    tp_menu_frame(&m, 1, t + 61 * MS);
    CHECK(strcmp(events(&m), "") == 0 && m.ready == 2, "a frame into a held buffer is ignored");

    /* Hide: the next flip takes it down; hidden when that commit completes. */
    tp_menu_hide(&m, t + 70 * MS);
    CHECK(strcmp(events(&m), "release:2") == 0, "hide gives back the frame never shown");
    game_commit(&m, t + 83 * MS, &p);
    CHECK(p.touch && p.idx == -1, "the flip carries the plane disabled");
    game_commit(&m, t + 100 * MS, &p);
    CHECK(!p.touch && strcmp(events(&m), "release:1 hidden") == 0, "hidden, and the last buffer back");
    CHECK(!tp_menu_busy(&m), "pass-through again");
}

/* The caller's array is as long as it says: what does not fit is there the next time, in order. */
static void test_events_in_parts(void) {
    tp_menu m;
    tp_menu_ev e[2];
    tp_menu_facts f = facts_plane();
    tp_menu_init(&m);
    tp_menu_set_facts(&m, &f);
    tp_menu_pause(&m, 1, 0);
    tp_menu_hide(&m, 0);
    e[1].kind = TP_EV_LINEAR;
    e[1].idx = -7;
    CHECK(tp_menu_take_events(&m, e, 1) == 1 && e[0].kind == TP_EV_PATH, "the oldest");
    CHECK(e[1].kind == TP_EV_LINEAR && e[1].idx == -7, "nothing past the caller's one");
    CHECK(strcmp(events(&m), "gate:1 hidden gate:0") == 0, "then the rest");
}

/* RK3326 (path (b)): every change goes out on the hook's thread at once, whatever the game does. */
static void test_path_b(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 1000 * MS;
    f.menu_plane = 0;
    f.cursor_plane = 1;
    start(&m, &f, t);
    game_commit(&m, t, &p);
    tp_menu_frame(&m, 0, t + 1 * MS);
    tp_menu_show(&m, t + 1 * MS);
    tp_menu_plan_game(&m, &p);
    CHECK(!p.touch, "the game's flips go as they are");
    tp_menu_plan_solo(&m, t + 1 * MS, &p);
    CHECK(p.touch && p.idx == 0 && p.mech == TP_MECH_CURSOR, "up 1 ms after the game's flip, on the cursor plane");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 2 * MS);
    CHECK(strcmp(events(&m), "shown") == 0, "shown");
    game_commit(&m, t + 16 * MS, &p);
    tp_menu_hide(&m, t + 17 * MS);
    tp_menu_plan_solo(&m, t + 17 * MS, &p);
    CHECK(p.touch && p.idx == -1 && p.mech == TP_MECH_CURSOR && !p.put_back, "down as soon");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 18 * MS);
    CHECK(strcmp(events(&m), "release:0 hidden") == 0 && !tp_menu_busy(&m), "hidden");
}

/* Shown again before the flip that would have taken it down: it never left the screen. */
static void test_shown_again_while_up(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 0, &p);
    game_commit(&m, 16 * MS, &p);
    events(&m);
    tp_menu_hide(&m, 20 * MS);
    tp_menu_show(&m, 21 * MS);
    CHECK(strcmp(events(&m), "shown") == 0, "answered at once");
    game_commit(&m, 33 * MS, &p);
    CHECK(!p.touch && m.plane == 0 && strcmp(events(&m), "") == 0, "the game's flip leaves it up");
}

/* The game's flip as the hook reports it when the kernel refused it, and one that beat the gate. */
static void test_game_flips_reported(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_committed(&m, NULL, 0, 0, 1, 100 * MS);
    tp_menu_plan_solo(&m, 110 * MS, &p);
    CHECK(!p.touch, "a game whose flip was refused is not silent: its next one carries the menu");
    tp_menu_plan_solo(&m, 134 * MS, &p);
    CHECK(p.touch && p.idx == 0, "2 periods later it is");

    f.menu_plane = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    events(&m);
    tp_menu_committed(&m, NULL, 0, 0, 1, 1 * MS);
    CHECK(strcmp(events(&m), "") == 0, "a refused flip changes no picture");
    tp_menu_committed(&m, NULL, 1, 0, 1, 2 * MS);
    CHECK(strcmp(events(&m), "frozen") == 0, "(d): the picture under the menu is the last one the game showed");
}

static void test_demotion(void) {
    tp_menu m;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_refused(&m);
    tp_menu_refused(&m);
    CHECK(m.path == TP_MP_A && strcmp(events(&m), "") == 0, "two refusals keep (a)");
    tp_menu_refused(&m);
    CHECK(m.path == TP_MP_C && strcmp(events(&m), "path") == 0 && strstr(m.reason, "refused"), "the third demotes to (c)");
    tp_menu_pause(&m, 1, 0);
    CHECK(m.path == TP_MP_D && tp_menu_gate(&m), "under the gate, a demoted launch uses (d)");
    CHECK(strcmp(events(&m), "path frozen gate:1") == 0, "the paused frame goes to Nano");
    tp_menu_refused(&m);
    CHECK(m.path == TP_MP_D, "never back up");
    tp_menu_display_gone(&m);
    tp_menu_set_facts(&m, &f);
    CHECK(m.path == TP_MP_A, "but on the next display");
}

/* The path changes with the menu on screen. The old mechanism takes it down before the new one shows
 * it: drawn into the game's frame first, the core would forget the plane, and the plane would keep the
 * menu's last picture over the game for good. */
static void test_path_changes_while_up(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f;
    int64_t next = 0;
    int i, b;
    for (b = 0; b < 2; b++) { /* the menu plane, RK3326's cursor plane; the game not held */
        f = facts_plane();
        f.menu_plane = !b;
        f.cursor_plane = b;
        start(&m, &f, 0);
        tp_menu_frame(&m, 0, 0);
        tp_menu_show(&m, 0);
        tp_menu_plan_solo(&m, 0, &p);
        tp_menu_committed(&m, &p, 1, 1, 0, 0);
        tp_menu_frame(&m, 1, 1 * MS);
        events(&m);
        for (i = 0; i < 3; i++) tp_menu_refused(&m);
        CHECK(m.path == TP_MP_C && strcmp(events(&m), "path") == 0, "refused with the menu up: (c)");
        CHECK(tp_menu_quad_idx(&m) == -1, "no quad while the plane is up");
        tp_menu_quad_drawn(&m, -1); /* as the shell reports a swap without one */
        CHECK(!tp_menu_tick(&m, 2 * MS, &next) && next == 2 * MS, "the hook's thread has work at once");
        tp_menu_plan_solo(&m, 2 * MS, &p);
        CHECK(p.touch && p.idx == -1 && p.mech == (b ? TP_MECH_CURSOR : TP_MECH_PLANE) && !p.put_back,
              "down by what put it up");
        tp_menu_committed(&m, &p, 1, 1, 0, 3 * MS);
        CHECK(strcmp(events(&m), "release:0") == 0, "its buffer back");
        CHECK(tp_menu_quad_idx(&m) == 1, "now the waiting frame is drawn");
        tp_menu_quad_drawn(&m, 1);
        tp_menu_hide(&m, 20 * MS);
        tp_menu_quad_drawn(&m, tp_menu_quad_idx(&m));
        CHECK(strcmp(events(&m), "release:1 hidden") == 0 && !tp_menu_busy(&m), "and hidden");
    }

    /* The game held: the plane comes down, then the frame goes on the primary. */
    f = facts_plane();
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    tp_menu_frame(&m, 1, 1 * MS);
    events(&m);
    for (i = 0; i < 3; i++) tp_menu_refused(&m);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path frozen") == 0, "held: (d)");
    tp_menu_plan_solo(&m, 2 * MS, &p);
    CHECK(p.touch && p.idx == -1 && p.mech == TP_MECH_PLANE && !p.put_back, "the plane first");
    tp_menu_committed(&m, &p, 1, 1, 0, 2 * MS);
    tp_menu_plan_solo(&m, 3 * MS, &p);
    CHECK(p.touch && p.idx == 1 && p.mech == TP_MECH_PRIMARY && p.test_first, "then the primary, tested first");

    /* The primary takes no more frames: the game's picture goes back on it, in the game's own
     * rectangle, before the menu is drawn into the game's frames. */
    f.menu_plane = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    tp_menu_frame(&m, 1, 1 * MS);
    events(&m);
    for (i = 0; i < 3; i++) {
        tp_menu_plan_solo(&m, (1 + i) * MS, &p);
        tp_menu_solo_failed(&m, &p, (1 + i) * MS);
    }
    CHECK(m.path == TP_MP_C && strcmp(events(&m), "path gate:0") == 0, "(d) refused with the menu up: (c)");
    CHECK(tp_menu_quad_idx(&m) == -1, "no quad while Nano's frame is on the primary");
    tp_menu_plan_solo(&m, 5 * MS, &p);
    CHECK(p.touch && p.put_back && p.idx == -1 && p.mech == TP_MECH_PRIMARY, "the put-back");
    tp_menu_committed(&m, &p, 1, 1, 0, 5 * MS);
    CHECK(strcmp(events(&m), "release:0") == 0 && tp_menu_quad_idx(&m) == 1, "then the quad");
}

/* Refusals far apart, with the menu up in between, say nothing about the plane. */
static void test_refusals_in_a_row(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int i;
    start(&m, &f, 0);
    tp_menu_show(&m, 0);
    for (i = 0; i < 6; i++) {
        tp_menu_refused(&m);
        tp_menu_refused(&m);
        tp_menu_frame(&m, i & 1, i * 40 * MS);
        game_commit(&m, i * 40 * MS, &p);
        game_commit(&m, i * 40 * MS + 16 * MS, &p);
    }
    CHECK(m.path == TP_MP_A && !m.demoted, "two at a time never demote");
}

static void test_solo_and_gate(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 5000 * MS, next = 0;
    start(&m, &f, t);
    /* The game flips at 60 Hz; the overlay pauses it and shows. */
    game_commit(&m, t, &p);
    tp_menu_pause(&m, 1, t);
    CHECK(tp_menu_gate(&m) && strcmp(events(&m), "gate:1") == 0, "pause on closes the gate");
    tp_menu_frame(&m, 0, t + 5 * MS);
    tp_menu_show(&m, t + 5 * MS);
    tp_menu_plan_solo(&m, t + 5 * MS, &p);
    CHECK(p.touch && p.idx == 0 && p.test_first, "gated: the hook commits at once");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 6 * MS);
    CHECK(strcmp(events(&m), "shown") == 0, "a blocking commit answers on return");
    tp_menu_frame(&m, 1, t + 30 * MS);
    tp_menu_plan_solo(&m, t + 30 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, t + 31 * MS);
    CHECK(strcmp(events(&m), "release:0") == 0, "blocking: the old buffer back on return");
    /* Hide: the gate lifts at once on (a), and the game's next flip takes the plane down. */
    tp_menu_hide(&m, t + 40 * MS);
    CHECK(!tp_menu_gate(&m) && strcmp(events(&m), "gate:0") == 0, "the gate lifts on hide");
    game_commit(&m, t + 45 * MS, &p);
    CHECK(p.touch && p.idx == -1, "the game flips again: its flip takes the plane down");
    game_commit(&m, t + 62 * MS, &p);
    CHECK(strcmp(events(&m), "release:1 hidden") == 0, "hidden");
    /* The solo timer with the gate off: a frame waits until the game has been silent 2 periods. */
    tp_menu_frame(&m, 2, t + 70 * MS);
    tp_menu_show(&m, t + 70 * MS);
    tp_menu_plan_solo(&m, t + 80 * MS, &p);
    CHECK(!p.touch, "the game flipped 18 ms ago: its next flip carries the frame");
    tp_menu_tick(&m, t + 80 * MS, &next);
    CHECK(next == t + 62 * MS + 2 * 16666667LL, "the solo timer: %lld", (long long)(next - t));
    tp_menu_plan_solo(&m, t + 96 * MS, &p);
    CHECK(p.touch && p.idx == 2, "silent for 2 frame periods: the hook commits alone");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 97 * MS);
    CHECK(strcmp(events(&m), "shown") == 0, "shown");
}

static void test_path_d_put_back(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 0;
    f.menu_plane = 0;
    snprintf(f.plane_reason, sizeof(f.plane_reason), "no plane above the game's on this CRTC");
    start(&m, &f, t);
    CHECK(m.path == TP_MP_C, "S922X with the gate off: (c)");
    tp_menu_pause(&m, 1, t);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path frozen gate:1") == 0, "gated: (d), the frozen frame sent");
    tp_menu_frame(&m, 0, t);
    tp_menu_show(&m, t);
    tp_menu_plan_solo(&m, t, &p);
    CHECK(p.touch && p.mech == TP_MECH_PRIMARY && p.idx == 0 && !p.put_back, "Nano's frame on the primary");
    tp_menu_committed(&m, &p, 1, 1, 0, t);
    CHECK(strcmp(events(&m), "shown") == 0, "shown");
    /* A re-shade under the pause changes the frozen frame. */
    tp_menu_frozen_changed(&m);
    CHECK(strcmp(events(&m), "frozen") == 0, "re-shade: frozen again");
    /* Hide: the gate stays until the game's frame is back. */
    tp_menu_hide(&m, t + 10 * MS);
    CHECK(tp_menu_gate(&m) && strcmp(events(&m), "") == 0, "the gate holds through the put-back");
    tp_menu_plan_solo(&m, t + 10 * MS, &p);
    CHECK(p.touch && p.put_back && p.idx == -1 && p.mech == TP_MECH_PRIMARY, "the put-back");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 11 * MS);
    CHECK(strcmp(events(&m), "release:0 hidden path gate:0") == 0, "hidden first, then the gate lifts: '%s'",
          events(&m));
    CHECK(!tp_menu_gate(&m) && m.path == TP_MP_C, "the gate is open");
}

/* (d)'s put-back keeps failing (a removed framebuffer, no atomic cap and no mode set kept): after 3
 * tries, or 2 s, it counts as done and the gate lifts. A put-back must never hold the game, after a
 * hide or after the overlay is lost (section 8 guard 2). */
static void test_path_d_put_back_refused(void) {
    tp_menu m;
    tp_menu_plan p, up;
    tp_menu_facts f = facts_plane();
    char got[512];
    int64_t t = 0;
    f.menu_plane = 0;
    start(&m, &f, t);
    tp_menu_pause(&m, 1, t);
    tp_menu_frame(&m, 0, t);
    tp_menu_show(&m, t);
    tp_menu_plan_solo(&m, t, &up);
    CHECK(up.touch && up.idx == 0 && !tp_menu_solo_failed(&m, &up, t), "a refused enable is only tried again");
    tp_menu_committed(&m, &up, 1, 1, 0, t + 1 * MS);
    events(&m);
    tp_menu_hide(&m, t + 10 * MS);
    tp_menu_plan_solo(&m, t + 10 * MS, &p);
    CHECK(p.touch && p.put_back && p.idx == -1, "the put-back");
    CHECK(!tp_menu_solo_failed(&m, &p, t + 10 * MS) && tp_menu_gate(&m), "refused once: tried again, the gate holds");
    tp_menu_plan_solo(&m, t + 110 * MS, &p);
    CHECK(!tp_menu_solo_failed(&m, &p, t + 110 * MS) && tp_menu_gate(&m), "refused twice: the gate holds");
    CHECK(strcmp(events(&m), "") == 0, "nothing answered yet");
    tp_menu_plan_solo(&m, t + 210 * MS, &p);
    CHECK(p.touch && p.put_back && tp_menu_solo_failed(&m, &p, t + 210 * MS), "refused 3 times: counts as done");
    snprintf(got, sizeof(got), "%s", events(&m));
    CHECK(!tp_menu_gate(&m) && m.plane < 0 && strcmp(got, "release:0 hidden path gate:0") == 0,
          "hidden, and the gate lifts: '%s'", got);
    CHECK(!tp_menu_busy(&m), "pass-through again");

    /* The overlay is lost while (d) shows: the 2 s limit ends it too, before 3 tries. */
    tp_menu_pause(&m, 1, t + 1000 * MS);
    tp_menu_frame(&m, 1, t + 1000 * MS);
    tp_menu_show(&m, t + 1000 * MS);
    tp_menu_plan_solo(&m, t + 1000 * MS, &up);
    tp_menu_committed(&m, &up, 1, 1, 0, t + 1001 * MS);
    events(&m);
    tp_menu_lost(&m);
    CHECK(tp_menu_gate(&m), "a loss under (d) waits for the put-back");
    tp_menu_plan_solo(&m, t + 1002 * MS, &p);
    CHECK(p.touch && p.put_back && !tp_menu_solo_failed(&m, &p, t + 1002 * MS), "refused once");
    tp_menu_plan_solo(&m, t + 3002 * MS, &p);
    CHECK(p.touch && p.put_back && tp_menu_solo_failed(&m, &p, t + 3002 * MS), "refused for 2 s: counts as done");
    CHECK(!tp_menu_gate(&m) && !tp_menu_busy(&m), "the gate lifts with no overlay left");
    tp_menu_plan_solo(&m, t + 3003 * MS, &p);
    CHECK(!p.touch, "nothing more is tried");
}

/* Every other commit of the hook's own that keeps failing ends too: the game may be held for it. */
static void test_solo_refused(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int i;

    /* (d) cannot show the menu: (c), with the game let go so it swaps, until the next raise. */
    f.menu_plane = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    events(&m);
    for (i = 0; i < 3; i++) {
        CHECK(m.path == TP_MP_D && tp_menu_gate(&m), "tried %d times: still (d)", i);
        tp_menu_plan_solo(&m, i * 100 * MS, &p);
        CHECK(p.touch && p.idx == 0 && !tp_menu_solo_failed(&m, &p, i * 100 * MS), "Nano's frame");
    }
    CHECK(m.path == TP_MP_C && strcmp(events(&m), "path gate:0") == 0, "refused 3 times: (c)");
    CHECK(tp_menu_quad_idx(&m) == 0, "the frame that is waiting is drawn at the game's swap");
    tp_menu_quad_drawn(&m, 0);
    CHECK(strcmp(events(&m), "shown") == 0, "shown");
    tp_menu_hide(&m, 400 * MS);
    tp_menu_quad_drawn(&m, tp_menu_quad_idx(&m));
    CHECK(strcmp(events(&m), "path release:0 hidden") == 0 && !tp_menu_busy(&m), "and hidden");
    tp_menu_pause(&m, 1, 500 * MS);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path frozen gate:1") == 0, "the next raise tries (d) again");

    /* A take-down of the menu's plane. */
    f = facts_plane();
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    tp_menu_hide(&m, 10 * MS);
    events(&m);
    for (i = 0; i < 3; i++) {
        tp_menu_plan_solo(&m, (10 + i * 100) * MS, &p);
        CHECK(p.touch && p.idx == -1 && !p.put_back, "down");
        CHECK(tp_menu_solo_failed(&m, &p, (10 + i * 100) * MS) == (i == 2), "refused %d times", i + 1);
    }
    CHECK(strcmp(events(&m), "release:0 hidden") == 0 && !tp_menu_busy(&m), "counts as done");

    /* The menu's plane, for reasons that are no refusal of it. */
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    events(&m);
    for (i = 0; i < 20; i++) {
        tp_menu_plan_solo(&m, i * 100 * MS, &p);
        tp_menu_solo_failed(&m, &p, i * 100 * MS);
    }
    CHECK(m.path == TP_MP_A, "1.9 s: the plane is still tried");
    tp_menu_solo_failed(&m, &p, 2000 * MS);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path frozen") == 0, "2 s: another way");
}

/* A set that goes with a buffer on screen takes the plane down: a hide or a lift is not left waiting. */
static void test_set_gone_on_screen(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int d;
    for (d = 0; d < 2; d++) {
        f.menu_plane = !d;
        start(&m, &f, 0);
        tp_menu_pause(&m, 1, 0);
        tp_menu_frame(&m, 0, 0);
        tp_menu_show(&m, 0);
        tp_menu_plan_solo(&m, 0, &p);
        tp_menu_committed(&m, &p, 1, 1, 0, 0);
        tp_menu_hide(&m, 10 * MS);
        events(&m);
        tp_menu_set_dropped(&m, 0);
        CHECK(strcmp(events(&m), d ? "hidden path gate:0" : "hidden") == 0 && !tp_menu_busy(&m) && !tp_menu_gate(&m),
              "answered on (%s)", d ? "d" : "a");
    }
}

static void test_watchdog_and_loss(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 100 * MS, next = 0;
    start(&m, &f, t);
    tp_menu_pause(&m, 1, t);
    tp_menu_frame(&m, 0, t);
    tp_menu_show(&m, t);
    tp_menu_plan_solo(&m, t, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, t);
    events(&m);
    CHECK(!tp_menu_tick(&m, t + 1999 * MS, &next) && next == t + 2000 * MS, "the watchdog waits 2 s");
    tp_menu_heartbeat(&m, t + 1500 * MS);
    CHECK(!tp_menu_tick(&m, t + 3000 * MS, &next), "a heartbeat resets it");
    CHECK(tp_menu_tick(&m, t + 3500 * MS, &next), "2 s without one: it fires");
    CHECK(!tp_menu_gate(&m) && strstr(events(&m), "gate:0") != NULL, "the gate lifts");
    tp_menu_plan_solo(&m, t + 3500 * MS, &p);
    CHECK(p.touch && p.idx == -1, "the plane goes down");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 3501 * MS);
    CHECK(!tp_menu_busy(&m), "pass-through again");

    /* The socket closes while shown. */
    tp_menu_pause(&m, 1, t + 4000 * MS);
    tp_menu_frame(&m, 1, t + 4000 * MS);
    tp_menu_show(&m, t + 4000 * MS);
    tp_menu_plan_solo(&m, t + 4000 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, t + 4000 * MS);
    events(&m);
    tp_menu_lost(&m);
    CHECK(!tp_menu_gate(&m) && strcmp(events(&m), "gate:0") == 0, "a loss lifts the gate");
    tp_menu_plan_solo(&m, t + 4001 * MS, &p);
    CHECK(p.touch && p.idx == -1, "and takes the plane down");
    tp_menu_show(&m, t + 4002 * MS);
    CHECK(!m.want_shown, "no show without an overlay");
    CHECK(!tp_menu_tick(&m, t + 9000 * MS, &next), "no watchdog without an overlay");
}

static void test_modeset(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 0, &p);
    game_commit(&m, 16 * MS, &p);
    events(&m);
    tp_menu_plan_modeset(&m, &p);
    CHECK(p.touch && p.idx == -1 && p.keep, "down before the game's mode set");
    tp_menu_committed(&m, &p, 1, 1, 0, 20 * MS);
    CHECK(strcmp(events(&m), "") == 0 && m.ready == 0, "its frame is kept, not released");
    tp_menu_new_config(&m);
    game_commit(&m, 40 * MS, &p);
    CHECK(p.touch && p.idx == 0 && p.test_first, "up again after it, tested again");
}

/* The game sets a mode after the hide and before the flip that would take the menu down: the mode set's
 * own take-down is the answer. Kept as a frame for later, the hide was never answered and the hook
 * stayed busy with a menu that is not there. */
static void test_modeset_after_hide(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 0, &p);
    game_commit(&m, 16 * MS, &p);
    events(&m);
    tp_menu_hide(&m, 20 * MS);
    tp_menu_plan_modeset(&m, &p);
    CHECK(p.touch && p.idx == -1 && !p.keep, "down before the mode set, for good");
    tp_menu_committed(&m, &p, 1, 1, 0, 21 * MS);
    CHECK(strcmp(events(&m), "release:0 hidden") == 0, "its buffer back, the hide answered");
    CHECK(!tp_menu_busy(&m) && m.ready < 0, "pass-through again, no old picture kept for the next menu");
}

/* Black Frame Insertion goes on under what does not pause the game and has a plane of its own. */
static void test_what_stops_bfi(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    CHECK(!tp_menu_stops_bfi(&m), "nothing up");
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    CHECK(tp_menu_busy(&m) && !tp_menu_stops_bfi(&m), "a banner on its way, on its own plane");
    game_commit(&m, 16 * MS, &p);
    CHECK(m.plane == 0 && !tp_menu_stops_bfi(&m), "the banner on screen");
    tp_menu_pause(&m, 1, 20 * MS);
    CHECK(tp_menu_stops_bfi(&m), "the Quick Menu pauses the game");
    tp_menu_pause(&m, 0, 30 * MS);
    CHECK(!tp_menu_stops_bfi(&m), "the game goes on, whatever is left on the plane");
    tp_menu_hide(&m, 31 * MS);
    CHECK(tp_menu_busy(&m) && !tp_menu_stops_bfi(&m), "the banner going");
    tp_menu_rescue_connected(&m);
    CHECK(!tp_menu_stops_bfi(&m), "a rescue link alone");
    tp_menu_rescue_show(&m, 40 * MS);
    CHECK(tp_menu_stops_bfi(&m), "the CPU Quick Menu");

    f.menu_plane = 0; /* path (c): the banner is drawn into the game's own frame */
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    CHECK(m.path == TP_MP_C && tp_menu_stops_bfi(&m), "no plane of its own");

    f = facts_plane(); /* the plane refused with the banner on it: path (c), its plane still to come down */
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 16 * MS, &p);
    tp_menu_refused(&m);
    tp_menu_refused(&m);
    tp_menu_refused(&m);
    CHECK(m.path == TP_MP_C && tp_menu_stops_bfi(&m), "demoted");
}

static void test_path_c(void) {
    tp_menu m;
    tp_menu_facts f = facts_plane();
    int64_t next;
    f.menu_plane = 0;
    start(&m, &f, 0);
    CHECK(tp_menu_quad_idx(&m) == -1, "hidden: no quad");
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    CHECK(tp_menu_quad_idx(&m) == 0, "the ready frame is drawn");
    tp_menu_quad_drawn(&m, 0);
    CHECK(strcmp(events(&m), "shown") == 0, "shown at the first draw");
    tp_menu_frame(&m, 1, 5 * MS);
    tp_menu_quad_drawn(&m, tp_menu_quad_idx(&m));
    CHECK(strcmp(events(&m), "release:0") == 0, "the old one back when a new one is drawn");
    CHECK(tp_menu_quad_idx(&m) == 1, "redrawn each swap");
    {
        tp_menu_plan p;
        tp_menu_plan_modeset(&m, &p);
        CHECK(!p.touch, "no plane to take down before a mode set");
    }
    tp_menu_hide(&m, 10 * MS);
    tp_menu_quad_drawn(&m, tp_menu_quad_idx(&m));
    CHECK(strcmp(events(&m), "release:1 hidden") == 0, "hidden at the first swap without it");
    /* No swap after a hide: settled 2 periods later. */
    tp_menu_frame(&m, 2, 20 * MS);
    tp_menu_show(&m, 20 * MS);
    tp_menu_quad_drawn(&m, tp_menu_quad_idx(&m));
    tp_menu_committed(&m, NULL, 1, 0, 1, 20 * MS); /* the game's flip after that swap */
    tp_menu_hide(&m, 21 * MS);
    events(&m);
    tp_menu_tick(&m, 60 * MS, &next);
    CHECK(strcmp(events(&m), "release:2 hidden") == 0, "settled without a swap");
}

static void test_linear_set_and_stale(void) {
    tp_menu m;
    tp_menu_facts f = facts_plane();
    f.set0_linear = 0; /* Cluster0: Nano's AFBC set */
    start(&m, &f, 0);
    tp_menu_refused(&m);
    tp_menu_refused(&m);
    tp_menu_refused(&m);
    tp_menu_pause(&m, 1, 0);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path path frozen linear gate:1") == 0, "(d) asks for the linear set");
    tp_menu_frame(&m, 0, 0);
    CHECK(strcmp(events(&m), "") == 0 && m.ready == 0, "set 0 still Nano's until the linear set is made");
    tp_menu_set_made(&m, TP_MENU_LINEAR_SET, 3);
    CHECK(m.active_first == TP_MENU_LINEAR_SET && strcmp(events(&m), "release:0 use:3") == 0,
          "use the linear set; the AFBC frame goes back");
    tp_menu_frame(&m, 1, 1 * MS);
    CHECK(strcmp(events(&m), "release:1") == 0, "a frame drawn into the old set goes straight back");
    tp_menu_frame(&m, 4, 1 * MS);
    CHECK(m.ready == 4, "the linear set's frame is ready");
    /* A new mode drops both sets: the linear one is asked for again once set 0 is made. */
    tp_menu_set_dropped(&m, TP_MENU_LINEAR_SET);
    tp_menu_set_dropped(&m, 0);
    CHECK(m.active_first == 0 && strcmp(events(&m), "use:0") == 0, "Nano is told the linear set is gone");
    tp_menu_set_made(&m, 0, 3);
    CHECK(strcmp(events(&m), "linear") == 0, "and it is made again");
    tp_menu_set_made(&m, TP_MENU_LINEAR_SET, 3);
    CHECK(m.active_first == TP_MENU_LINEAR_SET && strcmp(events(&m), "use:3") == 0, "and used");
    tp_menu_display_gone(&m);
    CHECK(m.active_first == 0 && strcmp(events(&m), "use:0 gate:0") == 0, "the display gone: set 0 again");
}

/* After (d) Nano draws into its own set again, before the gate lets the game go. */
static void test_linear_set_left(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    f.menu_plane = 0;
    f.set0_linear = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_set_made(&m, TP_MENU_LINEAR_SET, 3);
    CHECK(strcmp(events(&m), "path frozen linear gate:1 use:3") == 0, "(d) in the linear set");
    tp_menu_frame(&m, 3, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    CHECK(p.touch && p.idx == 3 && p.mech == TP_MECH_PRIMARY, "its frame on the primary");
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    tp_menu_hide(&m, 10 * MS);
    events(&m);
    tp_menu_plan_solo(&m, 10 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 11 * MS);
    CHECK(strcmp(events(&m), "release:3 hidden path use:0 gate:0") == 0, "and back");
}

/* The game on the AFBC plane, the menu on the linear primary (Z5): in the linear set, on path (a). */
static void test_menu_on_linear_primary(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    f.set0_linear = 0;
    f.want_linear_set = 1;
    tp_menu_init(&m);
    tp_menu_set_facts(&m, &f);
    tp_menu_connected(&m, 0);
    tp_menu_set_made(&m, 0, 3);
    CHECK(m.path == TP_MP_A && strcmp(events(&m), "path linear") == 0, "the linear set is asked for, once");
    tp_menu_set_made(&m, TP_MENU_LINEAR_SET, 3);
    CHECK(strcmp(events(&m), "use:3") == 0, "and used");
    tp_menu_frame(&m, 4, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    CHECK(p.touch && p.idx == 4 && p.mech == TP_MECH_PLANE, "its frame on the plane");
    f.want_linear_set = 0;
    tp_menu_set_facts(&m, &f);
    CHECK(strcmp(events(&m), "release:4 use:0") == 0, "the menu on the AFBC plane again: Nano's own set");
}

static void test_gate_needs_a_path(void) {
    tp_menu m;
    tp_menu_facts f = facts_plane();
    f.menu_plane = 0;
    f.primary_ok = 0;
    f.legacy_solo = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    CHECK(m.path == TP_MP_C && !tp_menu_gate(&m), "drawn at the game's swap: a held game makes none");
    f.have_display = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    CHECK(m.path == TP_MP_NONE && !tp_menu_gate(&m), "nothing can show over a paused game: it is never held");
    CHECK(strcmp(events(&m), "path") == 0, "path none is reported");
}

static void test_inflight_settles(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t next;
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 0, &p);
    CHECK(m.inflight, "in flight");
    tp_menu_tick(&m, 50 * MS, &next);
    CHECK(m.inflight && next == 4 * 16666667LL, "not yet");
    tp_menu_tick(&m, 67 * MS, &next);
    CHECK(!m.inflight && strcmp(events(&m), "shown") == 0, "settled 4 periods after the game's last commit");
}

/* The game reinitialises its video while the menu shows (a game with the gate off). */
static void test_display_gone(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    game_commit(&m, 0, &p);
    game_commit(&m, 16 * MS, &p);
    events(&m);
    tp_menu_display_gone(&m);
    CHECK(m.plane < 0 && m.buf[0] == TP_BUF_ABSENT && m.want_shown && strcmp(events(&m), "") == 0,
          "everything of the old device is forgotten, the show kept");
    tp_menu_frame(&m, 1, 20 * MS);
    CHECK(m.ready < 0, "no frame into a set not made again");
    tp_menu_set_made(&m, 0, 3);
    tp_menu_frame(&m, 1, 30 * MS);
    game_commit(&m, 40 * MS, &p);
    CHECK(p.touch && p.idx == 1 && p.test_first, "the new set goes up, tested");
    game_commit(&m, 56 * MS, &p);
    CHECK(strcmp(events(&m), "shown") == 0, "shown again for the new device");
}

/* The same with the game paused: the gate opens, or the game could never reach the first flip that
 * brings the menu back, and closes again at that flip. The watchdog runs in between. */
static void test_display_gone_paused(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t next;
    start(&m, &f, 0);
    tp_menu_display_back(&m);
    CHECK(strcmp(events(&m), "") == 0, "no display went: nothing");
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    events(&m);
    tp_menu_display_gone(&m);
    CHECK(!tp_menu_gate(&m) && m.pause_on && m.want_shown && strcmp(events(&m), "gate:0") == 0,
          "the game may run, the pause and the show are kept");
    tp_menu_pause(&m, 1, 10 * MS);
    CHECK(!tp_menu_gate(&m), "no pause holds a game without a display");
    tp_menu_display_back(&m);
    CHECK(tp_menu_gate(&m) && strcmp(events(&m), "gate:1") == 0, "held again at its first flip");
    tp_menu_set_made(&m, 0, 3);
    tp_menu_frame(&m, 1, 20 * MS);
    tp_menu_plan_solo(&m, 20 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 21 * MS);
    CHECK(strcmp(events(&m), "shown") == 0, "and the menu is up");

    tp_menu_display_gone(&m);
    CHECK(tp_menu_tick(&m, 2020 * MS, &next) && !m.want_shown && !m.pause_on, "a silent overlay is given up");
    events(&m);
    tp_menu_display_back(&m);
    CHECK(!tp_menu_gate(&m) && strcmp(events(&m), "") == 0, "and the new display is not held");

    f.menu_plane = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    events(&m);
    tp_menu_display_gone(&m);
    events(&m);
    tp_menu_display_back(&m);
    CHECK(strcmp(events(&m), "frozen gate:1") == 0, "(d): Nano gets the new display's frame");
}

/* The menu on the primary, hidden, and the game's picture not back on it yet. */
static void start_put_back(tp_menu* m) {
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    f.menu_plane = 0;
    start(m, &f, 0);
    tp_menu_pause(m, 1, 0);
    tp_menu_frame(m, 0, 0);
    tp_menu_show(m, 0);
    tp_menu_plan_solo(m, 0, &p);
    tp_menu_committed(m, &p, 1, 1, 0, 0);
    tp_menu_hide(m, 10 * MS);
    events(m);
}

/* The display goes away before the put-back: there is nothing to put back any more, and the pause the
 * hide ended must not hold the game's first frame on the next display. */
static void test_display_gone_before_put_back(void) {
    tp_menu m;
    start_put_back(&m);
    CHECK(tp_menu_gate(&m), "the gate waits for the put-back");
    tp_menu_lost(&m); /* and no overlay left whose silence would end it */
    tp_menu_display_gone(&m);
    CHECK(strcmp(events(&m), "hidden path gate:0") == 0, "the hide and the lift are answered");
    tp_menu_display_back(&m);
    CHECK(!tp_menu_gate(&m) && strcmp(events(&m), "") == 0 && !tp_menu_busy(&m), "the next display is not held");
}

/* The menu opened again before the put-back. Nano dropped the game's picture at its hide, so it needs
 * it again, or the menu lies over black. */
static void test_raised_before_put_back(void) {
    tp_menu m;
    tp_menu_plan p;
    start_put_back(&m);
    tp_menu_pause(&m, 1, 11 * MS);
    CHECK(tp_menu_gate(&m) && strcmp(events(&m), "frozen") == 0, "the game's picture again");
    tp_menu_pause(&m, 1, 12 * MS);
    CHECK(strcmp(events(&m), "") == 0, "once");
    tp_menu_frame(&m, 1, 12 * MS);
    tp_menu_show(&m, 12 * MS);
    tp_menu_plan_solo(&m, 12 * MS, &p);
    CHECK(p.touch && p.idx == 1 && !p.put_back && tp_menu_gate(&m), "the new menu, no put-back in between");
}

/* ---- The CPU Quick Menu (W40-D13b) -------------------------------------------------------------- */

static int rescue_slot(int i) { return TP_MENU_RESCUE_FIRST + i; }

/* The overlay's menu is up and paused, then the overlay stops: the CPU menu takes the screen. */
static void test_rescue_over_overlay(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 100 * MS, next = 0;
    start(&m, &f, t);
    tp_menu_pause(&m, 1, t);
    tp_menu_frame(&m, 0, t);
    tp_menu_show(&m, t);
    tp_menu_plan_solo(&m, t, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, t);
    tp_menu_frame(&m, 1, t + 10 * MS); /* a frame the overlay finished, not yet put out */
    events(&m);
    tp_menu_rescue_connected(&m);
    tp_menu_rescue_made(&m);
    tp_menu_rescue_frame(&m, 0); /* its first frame comes before its show */
    CHECK(m.ready == 1, "a rescue frame before its show leaves the overlay's alone");
    tp_menu_rescue_show(&m, t + 900 * MS);
    CHECK(strcmp(events(&m), "release:1") == 0, "the overlay's waiting frame goes back: '%s'", events(&m));
    CHECK(m.rescue && m.ready == rescue_slot(0) && tp_menu_gate(&m), "the rescue's frame is next, the gate holds");
    tp_menu_plan_solo(&m, t + 900 * MS, &p);
    CHECK(p.touch && p.mech == TP_MECH_PLANE && p.idx == rescue_slot(0) && p.test_first,
          "a solo commit of the rescue's buffer, tested first (another format)");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 901 * MS);
    {
        const char* ev = events(&m);
        CHECK(strcmp(ev, "presented:0 release:0") == 0, "the overlay's buffer back, `presented 0`, no `shown`: '%s'", ev);
    }
    /* The overlay is silent: its watchdog sleeps under the CPU menu. */
    CHECK(!tp_menu_tick(&m, t + 5000 * MS, &next) && tp_menu_gate(&m) && m.plane == rescue_slot(0),
          "no heartbeat for 5 s: the CPU menu stays up");
    /* What the overlay says meanwhile is kept. */
    tp_menu_frame(&m, 2, t + 5000 * MS);
    CHECK(strcmp(events(&m), "release:2") == 0, "an overlay frame goes back at once");
    tp_menu_show(&m, t + 5000 * MS);
    tp_menu_hide(&m, t + 5001 * MS);
    CHECK(strcmp(events(&m), "hidden") == 0 && m.rescue && m.plane == rescue_slot(0),
          "the overlay's hide is answered; the CPU menu stays");
    /* Painted again: buffer 1, then buffer 0. */
    tp_menu_rescue_frame(&m, 1);
    tp_menu_plan_solo(&m, t + 5010 * MS, &p);
    CHECK(p.touch && p.idx == rescue_slot(1) && !p.test_first, "the next frame, configuration tested");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 5011 * MS);
    CHECK(strcmp(events(&m), "presented:1") == 0, "no `release` for the rescue's buffer: '%s'", events(&m));
    CHECK(m.buf[rescue_slot(0)] == TP_BUF_FREE, "buffer 0 is free to paint");
    /* The stage kills the stuck overlay: the CPU menu stays. */
    tp_menu_lost(&m);
    CHECK(m.rescue && tp_menu_gate(&m) && strcmp(events(&m), "") == 0, "the overlay's loss leaves the CPU menu up");
    /* Resume: the CPU menu goes down, the gate lifts and the plane comes down at the game's flip. */
    tp_menu_rescue_hide(&m, t + 6000 * MS);
    CHECK(!m.rescue && !tp_menu_gate(&m) && strcmp(events(&m), "gate:0") == 0, "hide lifts the gate");
    game_commit(&m, t + 6005 * MS, &p);
    CHECK(p.touch && p.idx == -1, "the game's flip takes the rescue's buffer down");
    game_commit(&m, t + 6022 * MS, &p);
    CHECK(strcmp(events(&m), "") == 0 && m.plane < 0 && !tp_menu_busy(&m), "pass-through again, no line for the overlay");
}

/* The CPU menu closes over an overlay that still wants its own menu up: the screen and the pause go
 * back to it as it left them. paused 0: a banner over the running game. */
static void test_rescue_gives_back(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int paused;
    for (paused = 0; paused < 2; paused++) {
        start(&m, &f, 0);
        if (paused) tp_menu_pause(&m, 1, 0);
        tp_menu_frame(&m, 0, 0);
        tp_menu_show(&m, 0);
        tp_menu_plan_solo(&m, 0, &p);
        tp_menu_committed(&m, &p, 1, 1, 0, 0);
        tp_menu_rescue_connected(&m);
        tp_menu_rescue_made(&m);
        tp_menu_rescue_frame(&m, 0);
        tp_menu_rescue_show(&m, 1 * MS);
        tp_menu_plan_solo(&m, 1 * MS, &p);
        tp_menu_committed(&m, &p, 1, 1, 0, 1 * MS);
        CHECK(m.plane == rescue_slot(0) && tp_menu_gate(&m), "the CPU menu up, the game held");
        events(&m);
        tp_menu_rescue_hide(&m, 10 * MS);
        CHECK(tp_menu_gate(&m) == paused && strcmp(events(&m), paused ? "" : "gate:0") == 0, "held only if it was (%d)",
              paused);
        tp_menu_plan_modeset(&m, &p);
        CHECK(p.touch && !p.keep, "a mode set now does not bring the CPU menu back");
        tp_menu_plan_solo(&m, 11 * MS, &p);
        CHECK(p.touch && p.idx == -1, "the CPU menu comes down");
        tp_menu_committed(&m, &p, 1, 1, 0, 11 * MS);
        tp_menu_frame(&m, 2, 12 * MS);
        tp_menu_plan_solo(&m, 12 * MS, &p);
        CHECK(p.touch && p.idx == 2 && p.test_first, "the overlay's next frame goes up without another show");
        tp_menu_committed(&m, &p, 1, 1, 0, 12 * MS);
        CHECK(strcmp(events(&m), "shown") == 0, "shown");
    }

    /* On the primary: Nano needs the game's picture again, and the game stays held. */
    f.menu_plane = 0;
    start(&m, &f, 0);
    tp_menu_pause(&m, 1, 0);
    tp_menu_frame(&m, 0, 0);
    tp_menu_show(&m, 0);
    tp_menu_rescue_connected(&m);
    tp_menu_rescue_made(&m);
    tp_menu_rescue_frame(&m, 0);
    tp_menu_rescue_show(&m, 1 * MS);
    tp_menu_plan_solo(&m, 1 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 1 * MS);
    CHECK(m.plane == rescue_slot(0) && m.plane_mech == TP_MECH_PRIMARY, "the CPU menu on the primary");
    events(&m);
    tp_menu_rescue_hide(&m, 10 * MS);
    CHECK(strcmp(events(&m), "frozen") == 0, "(d): the frozen picture again");
    tp_menu_plan_solo(&m, 10 * MS, &p);
    CHECK(p.touch && p.idx == -1 && p.put_back, "the game's picture back");
    tp_menu_committed(&m, &p, 1, 1, 0, 11 * MS);
    CHECK(tp_menu_gate(&m) && m.want_shown, "still held, the overlay's menu is next");
}

/* The CPU menu's `show` before any frame of its own (its buffers came later than it waits for them), over
 * the overlay's menu: that picture stays, not a gap, until the first frame replaces it. When the rescue
 * goes away without one, and the stuck overlay was killed, the picture comes down and the game goes on. */
static void test_rescue_shown_without_a_frame(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int d, dies;
    for (d = 0; d < 2; d++) { /* on the menu's plane, on the primary */
        f.menu_plane = !d;
        for (dies = 0; dies < 2; dies++) {
            start(&m, &f, 0);
            tp_menu_pause(&m, 1, 0);
            tp_menu_frame(&m, 0, 0);
            tp_menu_show(&m, 0);
            tp_menu_plan_solo(&m, 0, &p);
            tp_menu_committed(&m, &p, 1, 1, 0, 0);
            tp_menu_rescue_connected(&m);
            tp_menu_rescue_made(&m);
            tp_menu_rescue_show(&m, 1 * MS);
            events(&m);
            tp_menu_plan_solo(&m, 1 * MS, &p);
            CHECK(!p.touch && m.plane == 0 && tp_menu_gate(&m), "the overlay's picture stays, the game held");
            if (!dies) {
                tp_menu_rescue_frame(&m, 0);
                tp_menu_plan_solo(&m, 2 * MS, &p);
                CHECK(p.touch && p.idx == rescue_slot(0), "the late frame takes its place");
                tp_menu_committed(&m, &p, 1, 1, 0, 2 * MS);
                CHECK(strcmp(events(&m), "presented:0 release:0") == 0, "presented");
                continue;
            }
            tp_menu_lost(&m);
            tp_menu_rescue_lost(&m, 2 * MS);
            tp_menu_plan_solo(&m, 2 * MS, &p);
            CHECK(p.touch && p.idx == -1 && p.put_back == d, "the overlay's picture comes down");
            tp_menu_committed(&m, &p, 1, 1, 0, 2 * MS);
            CHECK(strcmp(events(&m), d ? "release:0 path gate:0" : "gate:0 release:0") == 0, "it goes on (%d)", d);
            CHECK(!tp_menu_gate(&m) && !tp_menu_busy(&m), "and a new overlay can connect");
        }
    }
}

/* With the overlay healthy (System Settings > CPU Quick Menu): the CPU menu alone, then its link
 * closes while it is up. The overlay's pause asked meanwhile holds after. */
static void test_rescue_alone_and_lost(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 0;
    start(&m, &f, t);
    tp_menu_rescue_show(&m, t);
    CHECK(!m.rescue && !tp_menu_gate(&m), "no show without the rescue's link");
    tp_menu_rescue_connected(&m);
    tp_menu_rescue_made(&m);
    tp_menu_rescue_show(&m, t);
    CHECK(m.rescue && tp_menu_gate(&m) && strcmp(events(&m), "gate:1") == 0, "the gate holds the game");
    tp_menu_plan_solo(&m, t, &p);
    CHECK(!p.touch, "nothing painted yet");
    tp_menu_rescue_frame(&m, 0);
    tp_menu_plan_solo(&m, t + 1 * MS, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, t + 1 * MS);
    CHECK(strcmp(events(&m), "presented:0") == 0, "presented");
    tp_menu_pause(&m, 1, t + 2 * MS); /* the overlay pauses too (it is healthy) */
    tp_menu_rescue_lost(&m, t + 3 * MS);
    CHECK(!m.rescue && tp_menu_gate(&m) && m.pause_on, "a lost link: the overlay's pause still holds");
    tp_menu_plan_solo(&m, t + 3 * MS, &p);
    CHECK(p.touch && p.idx == -1, "the rescue's buffer comes down at once");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 4 * MS);
    CHECK(!tp_menu_rescue_on_screen(&m), "nothing of the rescue's on screen: its buffers can go");
    tp_menu_rescue_dropped(&m);
    CHECK(m.buf[rescue_slot(0)] == TP_BUF_ABSENT && m.buf[rescue_slot(1)] == TP_BUF_ABSENT, "dropped");
    tp_menu_rescue_frame(&m, 0);
    CHECK(m.rescue_ready < 0, "no frame without buffers");
    tp_menu_pause(&m, 0, t + 5 * MS);
    CHECK(!tp_menu_gate(&m), "the overlay's pause off lifts it");
}

/* The stage ends both menus before it asks the game to end (CU-CLOSE58-6). Whichever socket closes first,
 * the game is let go once both have: its swap returns, and it can read the request. */
static void test_both_menus_end_and_the_game_runs(void) {
    int overlay_first;
    for (overlay_first = 0; overlay_first < 2; overlay_first++) {
        tp_menu m;
        tp_menu_facts f = facts_plane();
        int64_t t = 100 * MS;
        start(&m, &f, t);
        tp_menu_pause(&m, 1, t); /* the overlay's raise got this far, then it stopped */
        tp_menu_rescue_connected(&m);
        tp_menu_rescue_made(&m);
        tp_menu_rescue_frame(&m, 0);
        tp_menu_rescue_show(&m, t + 900 * MS);
        CHECK(tp_menu_gate(&m), "held under both menus");
        if (overlay_first) {
            tp_menu_lost(&m);
            CHECK(tp_menu_gate(&m), "the CPU menu still holds it");
            tp_menu_rescue_lost(&m, t + 1000 * MS);
        } else {
            tp_menu_rescue_lost(&m, t + 1000 * MS);
            CHECK(tp_menu_gate(&m), "the stuck overlay still holds it");
            tp_menu_lost(&m);
        }
        CHECK(!tp_menu_gate(&m) && !m.pause_on, "both gone (overlay first: %d): the game runs", overlay_first);
    }
}

/* S922X: no spare plane, so the CPU menu replaces the game's frame on the primary, and the game's
 * frame goes back before the gate lifts. No `frozen` line: the overlay does not draw. */
static void test_rescue_path_d(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    int64_t t = 0;
    f.menu_plane = 0;
    start(&m, &f, t);
    CHECK(m.path == TP_MP_C, "(c) with the gate off");
    tp_menu_rescue_connected(&m);
    tp_menu_rescue_made(&m);
    tp_menu_rescue_frame(&m, 0);
    tp_menu_rescue_show(&m, t);
    CHECK(m.path == TP_MP_D && strcmp(events(&m), "path gate:1") == 0, "gated: (d), no frozen frame: '%s'", events(&m));
    CHECK(tp_menu_quad_idx(&m) == -1, "never drawn with GL");
    tp_menu_plan_solo(&m, t, &p);
    CHECK(p.touch && p.mech == TP_MECH_PRIMARY && p.idx == rescue_slot(0), "the rescue's frame on the primary");
    tp_menu_committed(&m, &p, 1, 1, 0, t);
    CHECK(strcmp(events(&m), "presented:0") == 0, "presented");
    tp_menu_rescue_hide(&m, t + 10 * MS);
    CHECK(tp_menu_gate(&m), "the gate holds through the put-back");
    tp_menu_plan_solo(&m, t + 10 * MS, &p);
    CHECK(p.touch && p.put_back && p.idx == -1 && p.mech == TP_MECH_PRIMARY, "the put-back");
    tp_menu_committed(&m, &p, 1, 1, 0, t + 11 * MS);
    CHECK(strcmp(events(&m), "path gate:0") == 0 && !tp_menu_gate(&m), "then the gate lifts: '%s'", events(&m));
}

/* The rescue paints into the buffer on screen (it paints its two in turn and does not wait): the
 * plane scans it out as it is, so it hears `presented` at once. */
static void test_rescue_painted_in_place(void) {
    tp_menu m;
    tp_menu_plan p;
    tp_menu_facts f = facts_plane();
    start(&m, &f, 0);
    tp_menu_rescue_connected(&m);
    tp_menu_rescue_made(&m);
    tp_menu_rescue_show(&m, 0);
    tp_menu_rescue_frame(&m, 1);
    tp_menu_plan_solo(&m, 0, &p);
    tp_menu_committed(&m, &p, 1, 1, 0, 0);
    events(&m);
    tp_menu_rescue_frame(&m, 1);
    CHECK(strcmp(events(&m), "presented:1") == 0, "painted in place: presented at once");
    tp_menu_plan_solo(&m, 0, &p);
    CHECK(!p.touch, "nothing to commit");
    /* Two quick keys before the hook commits: the first goes into the other buffer, the second into
     * the one on screen, which is then the newest. The first must not go up over it. */
    tp_menu_rescue_frame(&m, 0);
    CHECK(m.ready == rescue_slot(0), "the first key's frame waits");
    tp_menu_rescue_frame(&m, 1);
    CHECK(strcmp(events(&m), "presented:1") == 0, "the second key's frame is on screen");
    CHECK(m.ready == -1 && m.buf[rescue_slot(0)] == TP_BUF_FREE, "the older one is dropped, free to paint");
    tp_menu_plan_solo(&m, 0, &p);
    CHECK(!p.touch, "and never put out");
    tp_menu_rescue_frame(&m, 0);
    tp_menu_plan_solo(&m, 0, &p);
    CHECK(p.touch && p.idx == rescue_slot(0), "the third key's frame goes up as usual");
}

/* Which server the hook speaks to: a game (1001) or an app (1002) is not Nano's user. */
static void test_server_user(void) {
    CHECK(tp_server_ok(TP_NANO_UID, 1001), "a game speaks to Nano's overlay");
    CHECK(tp_server_ok(TP_NANO_UID, 1002), "an app too");
    CHECK(tp_server_ok(0, 1001), "root's rescue screen");
    CHECK(tp_server_ok(1234, 1234), "a server of its own, as in a test");
    CHECK(!tp_server_ok(1002, 1001), "never an app that took the name");
    CHECK(!tp_server_ok(1001, 1002), "nor a game");
    CHECK(!tp_server_ok(1003, 1001), "nor anyone else");
}

int main(void) {
    test_server_user();
    test_proto();
    test_words_nano_reads();
    test_samples();
    test_shot();
    test_samples_never_torn();
    test_rescue_proto();
    test_planes();
    test_planes_docked();
    test_planes_compete();
    test_in_formats();
    test_in_formats_many();
    test_pick_path();
    test_hidden_and_path_a();
    test_events_in_parts();
    test_path_b();
    test_shown_again_while_up();
    test_game_flips_reported();
    test_demotion();
    test_path_changes_while_up();
    test_refusals_in_a_row();
    test_solo_and_gate();
    test_path_d_put_back();
    test_path_d_put_back_refused();
    test_solo_refused();
    test_set_gone_on_screen();
    test_watchdog_and_loss();
    test_modeset();
    test_modeset_after_hide();
    test_what_stops_bfi();
    test_path_c();
    test_linear_set_and_stale();
    test_linear_set_left();
    test_menu_on_linear_primary();
    test_gate_needs_a_path();
    test_inflight_settles();
    test_display_gone();
    test_display_gone_paused();
    test_display_gone_before_put_back();
    test_raised_before_put_back();
    test_rescue_over_overlay();
    test_rescue_gives_back();
    test_rescue_shown_without_a_frame();
    test_rescue_alone_and_lost();
    test_both_menus_end_and_the_game_runs();
    test_rescue_path_d();
    test_rescue_painted_in_place();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
