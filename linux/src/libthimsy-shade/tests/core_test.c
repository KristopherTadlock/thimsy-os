/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's core tests (make check). Since SHADE-CHAIN also the manifest through the shared
 * parser (format 2, its own target, a comma locale), the published "<target>:<key>", the effective
 * target's order, and the shared planner (ShadeChainPlan.h: variants, fallbacks, sizes, the budget,
 * the history ring, the timing, the MVP, a plane's geometry). The fixture cases live in tests/fixtures/, which
 * linux/tests/test_global_shaders.py also reads against its Python reference, so the C core and
 * the reference are held to the same numbers. THIMSY_SHADE_FIXTURES names the fixtures folder and
 * THIMSY_SHADE_BUILTIN the built-in bundles (linux/src/thimsy-shaders/builtin).
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"
#include "thimsy/shade_grid.h"
#include "thimsy/shade_store.h"
#include "border_frame.h"
#include "core/text.h"
#include "io/bundle_internal.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                     \
    do {                                                     \
        s_tests++;                                           \
        if (!(cond)) {                                       \
            s_failed++;                                      \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                    \
            fputc('\n', stderr);                             \
        }                                                    \
    } while (0)

/* A float's rounding and the fixtures' seven digits, far under a tenth of a pixel on any screen. */
static int near(float a, float b) { return fabsf(a - b) <= 1e-3f + 1e-5f * fabsf(b); }

static const char* dir_env(const char* name, const char* fallback) {
    const char* v = getenv(name);
    return v && *v ? v : fallback;
}

static char* fixture(const char* name, size_t* len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir_env("THIMSY_SHADE_FIXTURES", "tests/fixtures"), name);
    return ts_read_file(path, 1L << 20, len);
}

/* Splits text into lines in place; calls fn for each line that is not blank or a comment, without the
 * spaces around it and with its number in the file. Returns how many there were. */
static int each_line(char* text, void (*fn)(char* line, int lineno)) {
    char* line = text;
    int n = 0, rows = 0;
    while (line != NULL) {
        char* end = strchr(line, '\n');
        size_t len;
        if (end != NULL) *end++ = '\0';
        n++;
        while (*line == ' ' || *line == '\t') line++;
        len = strlen(line);
        while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len > 0 && *line != '#') {
            fn(line, n);
            rows++;
        }
        line = end;
    }
    return rows;
}

static int read_floats(const char** cur, float* out, int n) {
    char tok[64];
    int i;
    for (i = 0; i < n; i++) {
        while (**cur == ' ' || **cur == '|') (*cur)++;
        if (!ts_text_token(cur, tok, sizeof(tok)) || !ts_text_float(tok, &out[i])) return 0;
    }
    return 1;
}

/* Whether the row's next word is word; *cur moves past it only then. */
static int next_is(const char** cur, const char* word) {
    const char* p = *cur;
    char tok[16];
    if (!ts_text_token(&p, tok, sizeof(tok)) || strcmp(tok, word) != 0) return 0;
    *cur = p;
    return 1;
}

static int at_end(const char* cur) { return cur[strspn(cur, " \t")] == '\0'; }

/* ---- Crop ------------------------------------------------------------------------------------- */

static void crop_line(char* line, int lineno) {
    char kind[8], crop[8], size[16];
    float in[4], want[16] = {0};
    const char* cur = line;
    ts_crop c;
    ts_crop_size sz;
    int proj, none, ok, i;
    if (!ts_text_token(&cur, kind, sizeof(kind)) || !ts_text_token(&cur, crop, sizeof(crop)) ||
        !ts_text_token(&cur, size, sizeof(size)) || !read_floats(&cur, in, 4) || !next_is(&cur, "->")) {
        CHECK(0, "crop_cases.txt:%d: unreadable", lineno);
        return;
    }
    proj = strcmp(kind, "proj") == 0;
    if ((!proj && strcmp(kind, "unif") != 0) || (strcmp(crop, "4x3") != 0 && strcmp(crop, "8x7") != 0) ||
        (strcmp(size, "android") != 0 && strcmp(size, "output") != 0)) {
        CHECK(0, "crop_cases.txt:%d: no such case: %s %s %s", lineno, kind, crop, size);
        return;
    }
    c = strcmp(crop, "8x7") == 0 ? TS_CROP_8X7 : TS_CROP_4X3;
    sz = strcmp(size, "output") == 0 ? TS_CROP_SIZE_OUTPUT : TS_CROP_SIZE_ANDROID;
    none = next_is(&cur, "none");
    if ((!none && !read_floats(&cur, want, proj ? 6 : 16)) || !at_end(cur)) {
        CHECK(0, "crop_cases.txt:%d: unreadable after ->", lineno);
        return;
    }
    if (proj) {
        ts_projection p;
        ok = ts_crop_projection(c, sz, in[0], in[1], in[2], in[3], &p);
        CHECK(ok == !none, "crop_cases.txt:%d: %s projection", lineno, ok ? "a" : "no");
        if (!ok || none) return;
        CHECK(near(p.game_x, want[0]) && near(p.game_y, want[1]) && near(p.game_w, want[2]) && near(p.game_h, want[3]) &&
                  near(p.width, want[4]) && near(p.height, want[5]),
              "crop_cases.txt:%d: got %g %g %g %g %g %g", lineno, p.game_x, p.game_y, p.game_w, p.game_h, p.width,
              p.height);
    } else {
        ts_crop_uniforms u;
        int ok2 = 1;
        ok = ts_crop_uniforms_make(c, sz, in[0], in[1], in[2], in[3], &u);
        CHECK(ok == !none, "crop_cases.txt:%d: %s to draw", lineno, ok ? "something" : "nothing");
        if (!ok || none) return;
        for (i = 0; i < 4; i++) ok2 &= near(u.dst[i], want[i]);
        for (i = 0; i < 6; i++) ok2 &= near(u.display_to_texel.m[i], want[4 + i]);
        ok2 &= near(u.scale[0], want[10]) && near(u.scale[1], want[11]);
        for (i = 0; i < 4; i++) ok2 &= near(u.tex_clamp[i], want[12 + i]);
        CHECK(ok2, "crop_cases.txt:%d: uniforms differ (dst %g %g %g %g, m %g %g %g %g %g %g)", lineno, u.dst[0],
              u.dst[1], u.dst[2], u.dst[3], u.display_to_texel.m[0], u.display_to_texel.m[1], u.display_to_texel.m[2],
              u.display_to_texel.m[3], u.display_to_texel.m[4], u.display_to_texel.m[5]);
    }
}

/* ---- Rotation --------------------------------------------------------------------------------- */

static void rotation_line(char* line, int lineno) {
    static const struct {
        const char* kind;
        int in, out; /* the numbers before and after the arrow */
    } kKinds[] = {{"size", 3, 2}, {"l2p", 5, 2}, {"uv", 5, 2}, {"final", 6, 2}, {"shader", 2, 1}};
    const size_t kinds = sizeof(kKinds) / sizeof(kKinds[0]);
    char kind[8] = "";
    float v[8] = {0};
    const char* cur = line;
    size_t k = 0;
    ts_vec2 p;
    if (ts_text_token(&cur, kind, sizeof(kind)))
        while (k < kinds && strcmp(kKinds[k].kind, kind) != 0) k++;
    else
        k = kinds;
    if (k == kinds) {
        CHECK(0, "rotation_cases.txt:%d: unknown kind %s", lineno, kind);
        return;
    }
    if (!read_floats(&cur, v, kKinds[k].in) || !next_is(&cur, "->") ||
        !read_floats(&cur, v + kKinds[k].in, kKinds[k].out) || !at_end(cur)) {
        CHECK(0, "rotation_cases.txt:%d: unreadable", lineno);
        return;
    }
    if (strcmp(kind, "size") == 0) {
        int lw, lh;
        ts_logical_size((int)v[0], (int)v[1], (int)v[2], &lw, &lh);
        CHECK(lw == (int)v[3] && lh == (int)v[4], "rotation_cases.txt:%d: got %dx%d", lineno, lw, lh);
    } else if (strcmp(kind, "l2p") == 0) {
        p = ts_affine_apply(ts_logical_to_panel((int)v[0], (int)v[1], (int)v[2]), v[3], v[4]);
        CHECK(near(p.x, v[5]) && near(p.y, v[6]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else if (strcmp(kind, "uv") == 0) {
        p = ts_affine_apply(ts_logical_to_source_uv((int)v[0], (int)v[1], (int)v[2]), v[3], v[4]);
        CHECK(near(p.x, v[5]) && near(p.y, v[6]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else if (strcmp(kind, "final") == 0) {
        p = ts_affine_apply(ts_target_to_logical_final((int)v[0], (int)v[1], (int)v[2], (int)v[3]), v[4], v[5]);
        CHECK(near(p.x, v[6]) && near(p.y, v[7]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else {
        CHECK(ts_shader_rotation((int)v[0], (int)v[1]) == (int)v[2], "rotation_cases.txt:%d: got %d", lineno,
              ts_shader_rotation((int)v[0], (int)v[1]));
    }
}

static void test_affines(void) {
    int r;
    for (r = 0; r < 360; r += 90) {
        /* panel -> logical -> panel is the identity, for every rotation */
        ts_affine l2p = ts_logical_to_panel(r, 640, 480), inv;
        ts_vec2 a, b;
        CHECK(ts_affine_invert(l2p, &inv), "rotation %d is invertible", r);
        a = ts_affine_apply(l2p, 123.5f, 45.25f);
        b = ts_affine_apply(inv, a.x, a.y);
        CHECK(near(b.x, 123.5f) && near(b.y, 45.25f), "rotation %d round trip", r);
    }
    {
        float m[9];
        ts_affine a;
        a.m[0] = 1;
        a.m[1] = 2;
        a.m[2] = 3;
        a.m[3] = 4;
        a.m[4] = 5;
        a.m[5] = 6;
        ts_affine_to_mat3(a, m);
        CHECK(m[0] == 1 && m[1] == 4 && m[3] == 2 && m[4] == 5 && m[6] == 3 && m[7] == 6 && m[8] == 1, "mat3 is column-major");
    }
    CHECK(ts_rotation_normalize(-90) == 270 && ts_rotation_normalize(450) == 90 && ts_rotation_normalize(30) == -1,
          "rotation normalize");
}

/* ---- Store and settings ----------------------------------------------------------------------- */

static ts_store s_store;
static ts_settings s_settings;

/* store_expected.txt's kinds of row, and how many of each were read. */
enum { ROW_KEPT, ROW_COUNT, ROW_ENABLED, ROW_TYPE, ROW_PARAM, ROW_ORIENTATION, ROW_KINDS };
static const char* const kRowKinds[ROW_KINDS] = {"kept", "count", "enabled", "type", "param", "orientation"};
static int s_rows[ROW_KINDS];

static void store_line(char* line, int lineno) {
    static const char* const kOrient[] = {"auto", "vertical", "horizontal"};
    const char* cur = line;
    char kind[16] = "", word[64];
    float want = 0.0f;
    int k = 0, i, found = 0;
    if (ts_text_token(&cur, kind, sizeof(kind)))
        while (k < ROW_KINDS && strcmp(kRowKinds[k], kind) != 0) k++;
    else
        k = ROW_KINDS;
    if (k == ROW_KINDS) {
        CHECK(0, "store_expected.txt:%d: unknown kind %s", lineno, kind);
        return;
    }
    s_rows[k]++;
    if (k == ROW_KEPT) {
        char key[TS_STORE_KEY_MAX];
        char value[TS_STORE_VALUE_MAX];
        const char* got;
        char* nl;
        if (!ts_text_token(&cur, key, sizeof(key)) || strncmp(cur, " = ", 3) != 0 ||
            !ts_text_copy(value, sizeof(value), cur + 3)) {
            CHECK(0, "store_expected.txt:%d: unreadable", lineno);
            return;
        }
        while ((nl = strstr(value, "<NL>")) != NULL) { /* the fixture's spelling of a newline */
            *nl = '\n';
            memmove(nl + 1, nl + 4, strlen(nl + 4) + 1);
        }
        got = ts_store_get(&s_store, key);
        CHECK(got && strcmp(got, value) == 0, "store_expected.txt:%d: %s is '%s'", lineno, key, got ? got : "(unset)");
        return;
    }
    if (!ts_text_token(&cur, word, sizeof(word)) ||
        ((k == ROW_COUNT || k == ROW_ENABLED) && !ts_text_float(word, &want)) ||
        (k == ROW_PARAM && !read_floats(&cur, &want, 1)) || !at_end(cur)) {
        CHECK(0, "store_expected.txt:%d: unreadable", lineno);
        return;
    }
    switch (k) {
        case ROW_COUNT:
            CHECK(s_store.count == (int)want, "store_expected.txt:%d: %d keys kept", lineno, s_store.count);
            break;
        case ROW_ENABLED:
            CHECK(s_settings.enabled == (int)want, "store_expected.txt:%d: enabled is %d", lineno, s_settings.enabled);
            break;
        case ROW_TYPE:
            CHECK(strcmp(gs_type_name(s_settings.type), word) == 0, "store_expected.txt:%d: type %s", lineno,
                  gs_type_name(s_settings.type));
            break;
        case ROW_PARAM:
            for (i = 0; i < GS_PARAM_COUNT; i++) {
                if (strcmp(gs_param_row_get(i)->suffix, word) != 0) continue;
                found = 1;
                CHECK(near(s_settings.params[i], want), "store_expected.txt:%d: %s is %g", lineno, word,
                      s_settings.params[i]);
            }
            CHECK(found, "store_expected.txt:%d: no param %s", lineno, word);
            break;
        default:
            CHECK(strcmp(kOrient[s_settings.blur_orientation], word) == 0, "store_expected.txt:%d: orientation %s", lineno,
                  kOrient[s_settings.blur_orientation]);
            break;
    }
}

static void test_store(void) {
    size_t len = 0;
    char* text = fixture("store.props", &len);
    char* expected;
    int i;
    CHECK(text != NULL, "store.props readable");
    if (text == NULL) return;
    ts_store_clear(&s_store);
    ts_store_parse_persist(&s_store, text, len);
    free(text);
    for (i = 0; i < s_store.count; i++)
        CHECK(strstr(s_store.items[i].key, "scraper") == NULL && strstr(s_store.items[i].value, "hunter2") == NULL,
              "no secret is kept");
    ts_settings_read(&s_store, &s_settings);
    expected = fixture("store_expected.txt", &len);
    CHECK(expected != NULL, "store_expected.txt readable");
    if (expected == NULL) return;
    memset(s_rows, 0, sizeof(s_rows));
    each_line(expected, store_line);
    free(expected);
    for (i = 0; i < ROW_KINDS; i++) CHECK(s_rows[i] > 0, "store_expected.txt has no %s row", kRowKinds[i]);
    CHECK(s_rows[ROW_KEPT] == s_store.count, "store_expected.txt names %d of the %d keys kept", s_rows[ROW_KEPT],
          s_store.count);
}

/* What the reader keeps and what it leaves out, beyond the fixture's well-formed file. */
static void test_store_rules(void) {
    static const char* const kKept[] = {
        "persist.gammaos.bfi.enable", "persist.gammaos.bfi.mode", "persist.gammaos.bfi.black_floor",
        "sys.thimsy.shader.bundle", "sys.thimsy.game.package", "sys.gammaos.nano.app_launched",
    };
    static const char* const kLeft[] = {"persist.gammaos.bfi.preset", "persist.gammaos.shader", "sys.thimsy.game.pid",
                                        "sys.gammaos.shader.status"};
    static const char kText[] =
        "persist.gammaos.shader.type=lcd3x\nsys.gammaos.nano.app_launched=1\n"
        "persist.gammaos.shader.type=crt-simple\npersist.gammaos.bfi.mode=2";
    static ts_store st;
    char key[TS_STORE_KEY_MAX];
    char value[TS_STORE_VALUE_MAX + 1];
    const char* got;
    size_t i;
    int n;
    for (i = 0; i < sizeof(kKept) / sizeof(kKept[0]); i++) CHECK(ts_store_key_kept(kKept[i]), "%s is kept", kKept[i]);
    for (i = 0; i < sizeof(kLeft) / sizeof(kLeft[0]); i++) CHECK(!ts_store_key_kept(kLeft[i]), "%s is not kept", kLeft[i]);

    ts_store_clear(&st);
    CHECK(ts_store_parse_persist(&st, kText, sizeof(kText) - 1) == 3 && st.count == 2, "three lines read, two keys");
    got = ts_store_get(&st, "persist.gammaos.shader.type");
    CHECK(got && strcmp(got, "crt-simple") == 0, "a key written twice: the last line, as libthimsy reads it");
    got = ts_store_get(&st, "persist.gammaos.bfi.mode");
    CHECK(got && strcmp(got, "2") == 0, "a last line without its newline");
    CHECK(ts_store_get(&st, "sys.gammaos.nano.app_launched") == NULL, "a sys.* key never comes from the persist file");

    /* What does not fit is left out whole and counted, never cut. */
    ts_store_clear(&st);
    memset(value, 'x', sizeof(value));
    value[TS_STORE_VALUE_MAX] = '\0';
    ts_store_set(&st, "persist.gammaos.shader.custom.preset", value);
    CHECK(st.count == 0 && st.dropped == 1, "a value one character too long");
    value[TS_STORE_VALUE_MAX - 1] = '\0';
    ts_store_set(&st, "persist.gammaos.shader.custom.preset", value);
    got = ts_store_get(&st, "persist.gammaos.shader.custom.preset");
    CHECK(got && strcmp(got, value) == 0 && st.dropped == 1, "the longest value that fits");
    for (n = st.count; n < TS_STORE_MAX; n++) {
        snprintf(key, sizeof(key), "persist.gammaos.shader.key%d", n);
        ts_store_set(&st, key, "1");
    }
    CHECK(st.count == TS_STORE_MAX && st.dropped == 1, "as many keys as the store holds");
    ts_store_set(&st, "persist.gammaos.shader.type", "lcd3x");
    CHECK(st.count == TS_STORE_MAX && st.dropped == 2 && ts_store_get(&st, "persist.gammaos.shader.type") == NULL,
          "one key more");
    ts_store_set(&st, key, "2");
    got = ts_store_get(&st, key);
    CHECK(got && strcmp(got, "2") == 0 && st.dropped == 2, "a full store still takes a new value for a key it holds");
}

/* The Makefile sends the library's open() here: a path that ends in s_refused fails with s_refused_errno. */
static const char* s_refused;
static int s_refused_errno;
int __real_open(const char* path, int flags, ...);
int __wrap_open(const char* path, int flags, ...);

int __wrap_open(const char* path, int flags, ...) {
    const size_t n = strlen(path);
    const size_t k = s_refused != NULL ? strlen(s_refused) : 0;
    if (k != 0 && n >= k && strcmp(path + n - k, s_refused) == 0) {
        errno = s_refused_errno;
        return -1;
    }
    return __real_open(path, flags); /* the library only reads: no mode */
}

static void put_file(const char* dir, const char* name, const char* text) {
    char path[1024];
    FILE* f;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "w");
    CHECK(f != NULL && fputs(text, f) >= 0, "cannot write %s", path);
    if (f != NULL) fclose(f);
}

/* A key that cannot be read for a moment is not a key that is not set (the hook then keeps what it has);
 * a key that is missing, or too long for the store, is, or the hook would read again for ever. */
static void test_store_load(void) {
    static const struct {
        const char* name;
        int err;
    } kRefused[] = {{"/persist.props", EMFILE},
                    {"/sys.thimsy.shader.bundle", EMFILE},
                    {"/sys.thimsy.game.package", ENFILE},
                    {"/sys.gammaos.nano.app_launched", ENOMEM}};
    static ts_store st;
    static char big[TS_STORE_VALUE_MAX + 1];
    char dir[] = "/tmp/ts-store-XXXXXX";
    char persist[1024], path[1024];
    const char* got;
    size_t i;
    if (mkdtemp(dir) == NULL) {
        CHECK(0, "no folder for the store's files");
        return;
    }
    snprintf(persist, sizeof(persist), "%s/persist.props", dir);
    put_file(dir, "persist.props", "persist.gammaos.shader.type=custom-gl\n");
    put_file(dir, "sys.thimsy.shader.bundle", "surface:0123456789abcdef0123456789abcdef");
    put_file(dir, "sys.thimsy.game.package", "org.ppsspp.ppsspp");
    CHECK(ts_store_load(&st, persist, dir) && st.count == 3, "read, with a key that is not set (%d keys)", st.count);
    put_file(dir, "sys.gammaos.nano.app_launched", "1");
    CHECK(ts_store_load(&st, persist, dir) && st.count == 4, "all of them (%d keys)", st.count);
    for (i = 0; i < sizeof(kRefused) / sizeof(kRefused[0]); i++) {
        s_refused = kRefused[i].name;
        s_refused_errno = kRefused[i].err;
        CHECK(!ts_store_load(&st, persist, dir), "%s cannot be read now: said so", kRefused[i].name);
    }
    s_refused = NULL;
    memset(big, 'x', sizeof(big) - 1);
    put_file(dir, "sys.thimsy.shader.bundle", big);
    CHECK(ts_store_load(&st, persist, dir) && ts_store_get(&st, "sys.thimsy.shader.bundle") == NULL, "a value too long");
    got = ts_store_get(&st, "sys.gammaos.nano.app_launched");
    CHECK(got && strcmp(got, "1") == 0, "and the others are read");

    remove(persist);
    for (i = 0; ts_store_sys_keys[i]; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, ts_store_sys_keys[i]);
        remove(path);
    }
    CHECK(rmdir(dir) == 0, "the folder is left behind: %s", dir);
}

/* Each switch by its own key, and the fields that are copied as they are. */
static void test_settings_fields(void) {
    static const char* const kSwitches[GS_SWITCH_COUNT] = {"crt-simple.half_res", "fast", "lcd3x.half_res", "lcd.half_res"};
    static ts_store st;
    ts_settings s;
    char key[TS_STORE_KEY_MAX];
    int i, j;
    for (i = 0; i < GS_SWITCH_COUNT; i++) {
        ts_store_clear(&st);
        snprintf(key, sizeof(key), "persist.gammaos.shader.%s", kSwitches[i]);
        ts_store_set(&st, key, "true");
        ts_settings_read(&st, &s);
        for (j = 0; j < GS_SWITCH_COUNT; j++)
            CHECK(s.switches[j] == (i == j), "%s alone: switch %d is %d", kSwitches[i], j, s.switches[j]);
    }
    CHECK(s.custom_preset[0] == '\0' && s.res_scale[0] == '\0' && s.scanline_density[0] == '\0' && !s.debug,
          "unset: no preset, automatic scale and density, no debug");
    ts_store_set(&st, "persist.gammaos.shader.custom.preset", "/storage/roms/GammaShader/crt/zfast crt.slangp");
    ts_store_set(&st, "persist.gammaos.shader.custom.res_scale", "1/2");
    ts_store_set(&st, "persist.gammaos.shader.custom.scanline_density", "fine");
    ts_store_set(&st, "persist.gammaos.shader.debug", "1");
    ts_settings_read(&st, &s);
    CHECK(strcmp(s.custom_preset, "/storage/roms/GammaShader/crt/zfast crt.slangp") == 0, "the preset's path: %s",
          s.custom_preset);
    CHECK(strcmp(s.res_scale, "1/2") == 0 && strcmp(s.scanline_density, "fine") == 0, "Resolution Scale %s, Scanline Density %s",
          s.res_scale, s.scanline_density);
    CHECK(s.debug == 1, "debug");
}

static void test_settings_rules(void) {
    ts_store st;
    ts_settings s;
    ts_store_clear(&st);
    ts_settings_read(&st, &s);
    CHECK(!s.enabled && s.type == GS_TYPE_OFF, "an empty store is off");
    CHECK(near(s.params[GS_P_CRT_SCAN_PX], 4.0f) && near(s.params[GS_P_BLUR_SIGMA], 12.0f), "unset keys: defaults");
    ts_store_set(&st, "persist.gammaos.shader.enable", "1");
    ts_settings_read(&st, &s);
    CHECK(s.type == GS_TYPE_CRT_SIMPLE, "unset type means crt-simple (SurfaceFlinger's default)");
    ts_store_set(&st, "persist.gammaos.shader.enable", "yes");
    ts_settings_read(&st, &s);
    CHECK(s.enabled && s.type == GS_TYPE_CRT_SIMPLE, "enable is read as GetBoolProperty reads it");
    ts_store_set(&st, "persist.gammaos.shader.type", "lcd_shader");
    ts_settings_read(&st, &s);
    CHECK(s.type == GS_TYPE_LCD, "lcd_shader is lcd-shader");
    ts_store_set(&st, "persist.gammaos.shader.type", "lcd");
    ts_settings_read(&st, &s);
    CHECK(s.type == GS_TYPE_UNKNOWN, "lcd is no alias: the dispatch sends it to CRT Simple, which draws nothing");
    ts_store_set(&st, "persist.gammaos.shader.type", "4x3-cropped");
    ts_store_set(&st, "sys.thimsy.game.package", "org.ppsspp.ppsspp");
    ts_settings_read(&st, &s);
    CHECK(s.crop_skipped, "no app_launched: the crop types act only on a launched app, as on Android");
    ts_store_set(&st, "sys.gammaos.nano.app_launched", "1");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_skipped, "app_launched: cropped");
    ts_store_set(&st, "persist.gammaos.shader.4x3.exclude", "com.example.a, org.ppsspp.ppsspp");
    ts_settings_read(&st, &s);
    CHECK(s.crop_skipped, "4x3.exclude names the running game's package");
    ts_store_set(&st, "persist.gammaos.shader.4x3.exclude", "");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_skipped, "excluded no more");
    ts_store_set(&st, "persist.gammaos.shader.4x3.window.org.ppsspp.ppsspp", "false");
    ts_settings_read(&st, &s);
    CHECK(s.crop_skipped, "4x3.window.<package> false leaves the game alone on Linux");
    ts_store_set(&st, "persist.gammaos.shader.type", "crt-simple");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_skipped, "the window key only matters to the crop types");
    /* The switches and the orientation, by the shared rules. */
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.half_res", "true");
    ts_store_set(&st, "persist.gammaos.shader.fast", "on");
    ts_store_set(&st, "persist.gammaos.shader.blurfill.orientation", "letterbox");
    ts_settings_read(&st, &s);
    CHECK(s.switches[0] == 1 && s.switches[1] == 1 && s.switches[2] == 0, "half_res and fast");
    CHECK(s.blur_orientation == GS_ORIENT_HORIZONTAL, "letterbox is the filter's alias of horizontal");
    ts_store_set(&st, "persist.thimsy.other", "x");
    CHECK(ts_store_get(&st, "persist.thimsy.other") == NULL, "only shader keys are kept");
    ts_store_set(&st, "persist.gammaos.shader.enable", "");
    CHECK(ts_store_get(&st, "persist.gammaos.shader.enable") == NULL, "an empty value removes a key");
    CHECK(ts_list_has(" a ,b", "a") && ts_list_has("a,b", "b") && !ts_list_has("ab", "a") && !ts_list_has("", "a"),
          "list matching");
}

/* nano-144's three keys (W34-2) by the shared model's rules, which detection they ask for, and the
 * plans the hook draws from (slang-global-shaders.md 7.3.2; W37-shade). The detector itself is held
 * to Android's by pixel_grid_parity. */
static void test_pixel_grid(void) {
    ts_store st;
    ts_settings s;
    pg_axis_lock none, x, y;
    ts_grid_plan plan;
    float sx = 0.f, sy = 0.f;
    static const float kReadback[] = {
        /* row 0: column E, F, spread */ 0.5f, 0.25f, 1.0f, 1.0f, -1.0f, NAN, 0.125f, 1.0f, 2.0f, 0.0f, 0.0f, 1.0f,
        /* row 1: column maxima */ 0.1f, 0.2f, 0.3f, 1.0f, 0.4f, 0.5f, 0.6f, 1.0f, 0.7f, 0.8f, 0.9f, 1.0f,
        /* row 2: row E, F, spread */ 3.0f, 4.0f, 5.0f, 1.0f, INFINITY, 1.0f, 1.0f, 1.0f, 9.0f, 9.0f, 9.0f, 9.0f,
        /* row 3: row maxima */ 0.0f, 1.0f, 0.5f, 1.0f, 1.0f, 0.0f, 0.5f, 1.0f, 9.0f, 9.0f, 9.0f, 9.0f,
    };
    static pg_profile px, py;
    static float lines_x[PG_LINES_LEN], lines_y[PG_LINES_LEN];
    /* Pass A's readback with one raw line per axis (rows 4 and 5): 2 columns, 2 rows. */
    static const float kReadbackLines[] = {
        /* row 0 */ 0.5f, 0.0f, 0.0f, 1.0f, 0.5f, 0.0f, 0.0f, 1.0f,
        /* row 1 */ 0.1f, 0.1f, 0.1f, 1.0f, 0.1f, 0.1f, 0.1f, 1.0f,
        /* row 2 */ 0.5f, 0.0f, 0.0f, 1.0f, 0.5f, 0.0f, 0.0f, 1.0f,
        /* row 3 */ 0.1f, 0.1f, 0.1f, 1.0f, 0.1f, 0.1f, 0.1f, 1.0f,
        /* row 4: the horizontal axis's line, RGB per column */ 0.25f, 0.5f, 0.75f, 1.0f, -1.0f, NAN, 0.5f, 1.0f,
        /* row 5: the vertical axis's line */ 1.0f, 0.0f, 0.125f, 1.0f, 0.375f, 0.625f, 0.875f, 1.0f,
    };
    double tx = 0.0, ty = 0.0;

    ts_store_clear(&st);
    ts_settings_read(&st, &s);
    CHECK(!s.crop_reconstruct && s.custom_target == GS_TARGET_PRESET && s.custom_crop == GS_SHAPE_NONE && !s.crop_debug,
          "unset: Sharpen Pixels off, Preset's Choice, As Shown, no debug (OA-78's defaults)");
    ts_store_set(&st, "persist.gammaos.shader.crop.reconstruct", "auto");
    ts_store_set(&st, "persist.gammaos.shader.custom.target", "Surface");
    ts_store_set(&st, "persist.gammaos.shader.custom.crop", "8x7");
    ts_store_set(&st, "persist.gammaos.shader.crop.debug", "true");
    ts_settings_read(&st, &s);
    CHECK(s.crop_reconstruct && s.custom_target == GS_TARGET_SURFACE && s.custom_crop == GS_SHAPE_8X7 && s.crop_debug,
          "the old default auto is on; the target in any case; 8x7");
    ts_store_set(&st, "persist.gammaos.shader.crop.reconstruct", "yes");
    ts_store_set(&st, "persist.gammaos.shader.custom.target", "'composition'");
    ts_store_set(&st, "persist.gammaos.shader.custom.crop", "4X3");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_reconstruct && s.custom_target == GS_TARGET_COMPOSITION && s.custom_crop == GS_SHAPE_NONE,
          "only on and auto turn Sharpen Pixels on; a quoted target; the shape is matched exactly");
    ts_store_set(&st, "persist.gammaos.shader.custom.target", "both");
    ts_settings_read(&st, &s);
    CHECK(s.custom_target == GS_TARGET_PRESET, "an unknown target is the preset's own");
    /* The border ring's reader: on unless it is turned off, as Android reads the property. */
    CHECK(s.crop_border, "unset: an emulator's border is read");
    ts_store_set(&st, "persist.gammaos.shader.crop.border", "off");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_border, "crop.border off");
    ts_store_set(&st, "persist.gammaos.shader.crop.border", "on");
    ts_settings_read(&st, &s);
    CHECK(s.crop_border, "crop.border on");
    ts_store_set(&st, "persist.gammaos.shader.crop.border", "0");
    ts_settings_read(&st, &s);
    CHECK(s.crop_border, "anything but off is on");

    /* Which detection: only when needed. */
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.enable", "true");
    ts_store_set(&st, "persist.gammaos.shader.type", "4x3-cropped");
    ts_store_set(&st, "sys.gammaos.nano.app_launched", "1");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_PLAIN, "4:3 Cropped with Sharpen Pixels off: plain bilinear, no detection");
    ts_store_set(&st, "persist.gammaos.shader.crop.reconstruct", "on");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_SHARPEN, "Sharpen Pixels on");
    ts_store_set(&st, "sys.gammaos.nano.app_launched", "0");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "a skipped crop detects nothing");
    ts_store_set(&st, "persist.gammaos.shader.type", "custom-gl");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_NATIVE, "a custom preset on Preset's Choice: surface, native pixels (Q17)");
    ts_store_set(&st, "persist.gammaos.shader.custom.target", "composition");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "Whole Screen never detects");
    ts_store_set(&st, "persist.gammaos.shader.custom.target", "surface");
    ts_store_set(&st, "persist.gammaos.shader.crop.reconstruct", "off");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_NATIVE, "Just Games detects whatever Sharpen Pixels says");
    ts_store_set(&st, "persist.gammaos.shader.type", "crt-simple");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "a built-in that is not a crop never detects");
    ts_store_set(&st, "persist.gammaos.shader.type", "custom-vk");
    ts_store_set(&st, "persist.gammaos.shader.enable", "false");
    ts_settings_read(&st, &s);
    CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "shaders off");
    CHECK(ts_grid_turned(90) && ts_grid_turned(270) && !ts_grid_turned(0) && !ts_grid_turned(180), "quarter turns");

    /* Android's crop geometry (gammaCropScale's own examples). */
    CHECK(pg_crop_scale(PG_CROP_4X3, 720, 720, &sx, &sy) && near(sx, 10.f / 9.f) && near(sy, 10.f / 9.f), "4:3 on the panel");
    CHECK(pg_crop_scale(PG_CROP_8X7, 720, 720, &sx, &sy) && near(sx, 10.f / 9.f) && near(sy, 4.f / 3.f), "8:7 on the panel");
    CHECK(pg_crop_scale(PG_CROP_8X7, 1920, 1080, &sx, &sy) && near(sx, 5.f / 6.f) && near(sy, 1.f), "8:7 at 1080p");
    CHECK(pg_crop_scale(PG_CROP_NONE, 640, 480, &sx, &sy) && sx == 1.f && sy == 1.f, "As Shown");
    CHECK(!pg_crop_scale(PG_CROP_4X3, 0, 480, &sx, &sy), "no display");

    /* Sharpen Pixels on the 720x720 panel: Sonic 2's 240 rows locked at 2.25 texels from row 90, the
     * columns not locked. 4:3 Cropped scales by 10/9, so 0.9 texels per display pixel. */
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.type", "4x3-cropped");
    ts_settings_read(&st, &s);
    pg_axis_lock_init(&none);
    pg_axis_lock_init(&y);
    y.locked = 1;
    y.grid.s = 2.25;
    y.grid.origin = 90;
    y.grid.n = 240;
    y.grid.type = PG_BILINEAR;
    CHECK(ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, 720, 720, &none, &y, &plan), "sharpen plan");
    CHECK(plan.shape == PG_CROP_4X3 && plan.plan.reconstruct && plan.plan.y.locked && !plan.plan.x.locked,
          "the rows are rebuilt, the columns sampled");
    CHECK(fabs(plan.plan.per_px_x - 0.9) < 1e-5 && fabs(plan.plan.y.sharp_k - 2.5) < 1e-5, "0.9 texels per pixel, 2.5 pixels per row");
    CHECK(plan.plan.dst.left == 0 && plan.plan.dst.top == 0 && plan.plan.dst.right == 720 && plan.plan.dst.bottom == 720,
          "the cropped picture fills the panel");
    CHECK(plan.plan.recon_y.size == 240 && plan.plan.recon_x.size == 720 && plan.plan.recon_x.mode == 0,
          "Pass B: 240 native rows, the 720 texel columns");
    CHECK(!ts_grid_plan_make(TS_GRID_OFF, &s, 0, 720, 720, &none, &y, &plan), "nothing to plan when off");
    /* Sharpen Pixels off (OA-78): the same gammaCropScale size, plain bilinear on both axes, the locks
     * ignored even when the detector holds some. */
    CHECK(ts_grid_plan_make(TS_GRID_PLAIN, &s, 0, 720, 720, &none, &y, &plan), "plain plan");
    CHECK(plan.shape == PG_CROP_4X3 && !plan.plan.reconstruct && !plan.plan.x.locked && !plan.plan.y.locked,
          "Sharpen Pixels off: nothing rebuilt");
    CHECK(plan.plan.x.sharp_k == 1.0 && plan.plan.y.sharp_k == 1.0 && !plan.plan.x.texel && !plan.plan.y.texel,
          "plain bilinear, no texel baseline");
    CHECK(fabs(plan.plan.per_px_x - 0.9) < 1e-5 && plan.plan.dst.right == 720 && plan.plan.dst.bottom == 720,
          "the same 10/9 crop as Sharpen Pixels on");

    /* A custom preset on the ARC-D: a 480x640 portrait panel turned 90 degrees, so the 640x480 picture's
     * rows run along texel x. 240 rows and 320 columns locked at 2 texels each, As Shown. */
    ts_store_set(&st, "persist.gammaos.shader.type", "custom-gl");
    ts_settings_read(&st, &s);
    pg_axis_lock_init(&x);
    x.locked = 1;
    x.grid.s = 2.0;
    x.grid.origin = 0;
    x.grid.n = 240;
    x.grid.type = PG_PLATEAU;
    y.grid.s = 2.0;
    y.grid.origin = 0;
    y.grid.n = 320;
    y.grid.type = PG_PLATEAU;
    CHECK(ts_grid_plan_make(TS_GRID_NATIVE, &s, 90, 480, 640, &x, &y, &plan), "native plan on a turned panel");
    CHECK(plan.logical_w == 640 && plan.logical_h == 480 && plan.shape == PG_CROP_NONE, "the picture is 640x480, As Shown");
    CHECK(plan.view.upright.swap && plan.view.native_w == 240 && plan.view.native_h == 320, "Pass B's texel axes");
    CHECK(plan.view.upright_w == 320 && plan.view.upright_h == 240, "the preset sees 320x240, upright");
    CHECK(plan.view.out_w == 640 && plan.view.out_h == 480, "and draws the picture's 640x480");

    /* Pass A's readback as 32-bit floats: 3 columns, 2 rows; negatives and non-finite values read as 0. */
    CHECK(ts_grid_unpack_f32(kReadback, 12, 3, 2, &px, &py, 0), "unpack");
    CHECK(px.n == 3 && py.n == 2, "the profiles' lengths");
    CHECK(px.e[0] == 0.5f && px.f[0] == 0.25f && px.range[0] == 1.0f && px.e[1] == 0.0f && px.f[1] == 0.0f, "columns");
    CHECK(px.max_r[2] == 0.7f && px.max_g[2] == 0.8f && px.max_b[2] == 0.9f, "column maxima");
    CHECK(py.e[0] == 3.0f && py.e[1] == 0.0f && py.max_g[0] == 1.0f && py.max_r[1] == 1.0f, "rows");
    CHECK(!ts_grid_unpack_f32(kReadback, 8, 3, 2, &px, &py, 0), "a row too short for its width");

    /* With the raw lines (nano-144 3ba12d96): line l's channel c at index j is lines[(l*3+c)*n + j]. */
    CHECK(!ts_grid_unpack_f32(kReadbackLines, 8, 2, 2, &px, &py, 1), "no line storage: refused");
    px.lines = lines_x;
    py.lines = lines_y;
    CHECK(ts_grid_unpack_f32(kReadbackLines, 8, 2, 2, &px, &py, 1), "unpack with a raw line per axis");
    CHECK(px.line_count == 1 && py.line_count == 1, "one line each");
    CHECK(px.lines[0] == 0.25f && px.lines[1] == 0.0f && px.lines[2] == 0.5f && px.lines[3] == 0.0f &&
              px.lines[4] == 0.75f && px.lines[5] == 0.5f,
          "the horizontal line by channel, negatives and NaN read as 0");
    CHECK(py.lines[0] == 1.0f && py.lines[1] == 0.375f && py.lines[2] == 0.0f && py.lines[3] == 0.625f &&
              py.lines[4] == 0.125f && py.lines[5] == 0.875f,
          "the vertical line by channel");
    CHECK(!ts_grid_unpack_f32(kReadbackLines, 8, 2, 2, &px, &py, PG_EXACT_LINES + 1), "too many lines refused");
    CHECK(ts_grid_unpack_f32(kReadback, 12, 3, 2, &px, &py, 0) && px.line_count == 0 && py.line_count == 0,
          "a readback without lines leaves none");

    /* Path S2 (y_up): the plan carries the flip, so GL's row 0 is the picture's bottom row. */
    ts_store_set(&st, "persist.gammaos.shader.type", "4x3-cropped");
    ts_settings_read(&st, &s);
    pg_axis_lock_init(&x);
    pg_axis_lock_init(&y);
    CHECK(ts_grid_plan_make_ex(TS_GRID_PLAIN, &s, 0, 720, 720, 1, &x, &y, &plan), "plain plan on S2");
    CHECK(plan.y_up, "the plan says GL's rows");
    pg_affine_map(&plan.layer_to_texel, 100.0, 10.0, &tx, &ty);
    CHECK(fabs(tx - 100.0) < 1e-9 && fabs(ty - 710.0) < 1e-9, "the picture's row 10 is GL row 710");
    pg_affine_map(&plan.panel_to_display, 100.0, 710.0, &tx, &ty);
    CHECK(fabs(tx - 100.0) < 1e-9 && fabs(ty - 10.0) < 1e-9, "framebuffer 0's GL row 710 is the picture's row 10");
    CHECK(plan.plan.dst.right == 720 && plan.plan.dst.bottom == 720 && fabs(plan.plan.per_px_x - 0.9) < 1e-5,
          "the same 10/9 crop as on S1");
    CHECK(ts_grid_plan_make_ex(TS_GRID_PLAIN, &s, 0, 720, 720, 0, &x, &y, &plan) && !plan.y_up,
          "ts_grid_plan_make_ex with y_up 0 is S1's plan");
}

/* ---- The grid from an emulator's border ring (BorderGrid.h) as the hook uses it ---------------- */

/* One frame of the hook without a GPU: the last frame's lines come back, then this frame's plan. */
typedef struct {
    bg_layer layer;
    bg_buffer buffer;
    tgb_pace pace;
    int custom;
    uint32_t frame;
    int in_flight;
    tgb_plan plan;
    unsigned char lines[720 * 4 * TGB_MAX_LINES];
    int line_frames, detector_frames; /* counted */
} border_hook;

static void hook_new(border_hook* h, uint32_t generation) {
    h->buffer.generation = generation;
    h->buffer.image_w = h->buffer.image_h = h->buffer.region.right = h->buffer.region.bottom = 720;
    h->buffer.region.left = h->buffer.region.top = h->buffer.turned = 0;
    memset(&h->pace, 0, sizeof(h->pace));
    h->frame = 0;
    h->in_flight = 0;
}

static bg_frame_plan hook_frame(border_hook* h, const unsigned char* picture) {
    bg_frame_plan todo;
    if (h->in_flight) {
        bg_push_lines(&h->layer, &h->buffer, h->frame, h->custom, &h->plan, h->lines, (size_t)720 * 4);
        h->in_flight = 0;
    }
    h->frame++;
    bg_plan_frame(&h->layer.view, &h->buffer, h->custom, 1, 1, 0, 0, &h->pace, &todo);
    if (todo.lines) {
        h->plan = todo.plan;
        bf_lines(h->lines, picture, 720, 720, &h->plan);
        h->in_flight = 1;
        h->line_frames++;
    }
    h->detector_frames += todo.detector;
    return todo;
}

static void test_border_grid(void) {
    static border_hook h;
    static unsigned char shot[2][720 * 720 * 4], bare[720 * 720 * 4], black[720 * 720 * 4];
    const bf_place snes = {256, 224, 0, 90, 720, 540, 0, 0};
    const bf_place upscaled = {1280, 960, 0, 90, 720, 540, 0, 0};
    unsigned char* art[2];
    char state[128];
    bg_frame_plan f;
    ts_store st;
    ts_settings s;
    ts_grid_plan plan;
    bf_place p;
    int i;
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.type", "8x7-cropped");
    ts_store_set(&st, "persist.gammaos.shader.crop.reconstruct", "on");
    ts_settings_read(&st, &s);
    for (i = 0; i < 2; i++) {
        art[i] = bf_art(256, 224, 5u + (unsigned)i);
        if (art[i] == NULL) return;
        bf_draw(shot[i], 720, 720, art[i], &snes, 0);
    }
    p = snes;
    p.no_ring = 1;
    bf_draw(bare, 720, 720, art[0], &p, 0);
    memset(black, 0, sizeof(black));

    bg_layer_init(&h.layer, NULL);
    hook_new(&h, 1);
    f = hook_frame(&h, shot[0]);
    CHECK(f.lines && f.detector && !f.x.locked && !f.y.locked, "the first frame: the detector, and a look for a ring");
    for (i = 1; i < 60; i++) f = hook_frame(&h, shot[i & 1]);
    bg_format_state(&h.layer.view, 0, 0, 0, state, sizeof(state));
    CHECK(f.x.locked && f.x.grid.n == 256 && f.y.locked && f.y.grid.n == 224 && f.y.grid.origin == 90.0,
          "SNES from its ring: %s", state);
    CHECK(strstr(state, " border=held") != NULL, "and the state says so: '%s'", state);
    CHECK(!f.detector, "the detector is off");
    h.line_frames = h.detector_frames = 0;
    for (i = 0; i < 64; i++) f = hook_frame(&h, shot[i & 1]);
    CHECK(h.line_frames <= 64 && h.detector_frames == 0, "held: at most one line pass a frame and no Pass A (%d, %d)",
          h.line_frames, h.detector_frames);

    /* The locks keep the ring's pixels out of what the picture is rebuilt from. */
    CHECK(f.x.tap_lo == 1 && f.x.tap_hi == 719 && f.y.tap_lo == 91 && f.y.tap_hi == 629, "the texels that may be read");
    CHECK(ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, 720, 720, &f.x, &f.y, &plan) && plan.plan.reconstruct &&
              !plan.plan.direct && plan.plan.recon_x.size == 256 && plan.plan.recon_y.size == 224 &&
              plan.plan.recon_y.lo == 91 && plan.plan.recon_y.hi == 629,
          "8:7 Cropped rebuilds 256 x 224 from inside the ring");

    /* A menu over everything: no grid is drawn from a ring that isn't there, and it is back at once. */
    for (i = 0; i < 40; i++) f = hook_frame(&h, black);
    CHECK(!f.x.locked && !f.y.locked && h.layer.view.border.valid == 0, "a black screen has no grid");
    for (i = 0; i < 40 && !f.x.locked; i++) f = hook_frame(&h, shot[i & 1]);
    CHECK(f.x.locked && f.x.grid.n == 256 && i <= 34, "back %d frames after the picture", i);

    /* Another buffer: the old grid is never drawn on it. */
    hook_new(&h, 2);
    f = hook_frame(&h, bare);
    CHECK(!f.x.locked && !f.y.locked && f.detector, "a new buffer starts with nothing");
    for (i = 0; i < 128; i++) f = hook_frame(&h, bare); /* looked at more often at first */
    h.line_frames = h.detector_frames = 0;
    for (i = 0; i < 128; i++) f = hook_frame(&h, bare);
    CHECK(!f.x.locked && h.detector_frames == 128 && h.line_frames == 4,
          "without a ring the detector runs on every frame, with a look for one every 32nd (%d)", h.line_frames);

    /* A frame larger than its viewport: the screen's own pixels, and no Pass B. */
    free(art[0]);
    art[0] = bf_art(1280, 960, 9);
    if (art[0] != NULL) {
        bf_draw(shot[0], 720, 720, art[0], &upscaled, 0);
        hook_new(&h, 3);
        for (i = 0; i < 40; i++) f = hook_frame(&h, shot[0]);
        CHECK(f.x.locked && f.y.locked && f.x.grid.n == 720 && f.y.grid.n == 540 && f.x.grid.s == 1.0, "3D at 2x");
        CHECK(ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, 720, 720, &f.x, &f.y, &plan) && plan.plan.direct &&
                  !plan.plan.reconstruct,
              "drawn from the buffer itself");
        ts_store_set(&st, "persist.gammaos.shader.type", "custom-gl");
        ts_settings_read(&st, &s);
        CHECK(ts_grid_plan_make(TS_GRID_NATIVE, &s, 0, 720, 720, &f.x, &f.y, &plan) &&
                  plan.view.native_w == 720 && plan.view.native_h == 540 && plan.view.out_w == 720 && plan.view.out_h == 540,
              "a custom preset gets the picture without its bars");
    }
    free(art[0]);
    free(art[1]);
}

static void test_text(void) {
    float f = 0;
    long l = 0;
    CHECK(ts_text_float(" 1.5 ", &f) && f == 1.5f, "decimal with spaces");
    CHECK(ts_text_float("-2e1", &f) && f == -20.0f, "exponent");
    CHECK(!ts_text_float("1,5", &f) && !ts_text_float("", &f) && !ts_text_float(".", &f) && !ts_text_float("1e", &f),
          "junk refused");
    CHECK(!ts_text_float("1e400", &f), "overflow refused");
    CHECK(ts_text_int("12", 0, 20, &l) && l == 12 && !ts_text_int("1.5", 0, 20, &l) && !ts_text_int("99", 0, 20, &l),
          "whole numbers");
}

/* ---- Manifests and the pass graph ------------------------------------------------------------- */

static int load_manifest(const char* bundle, ts_manifest* m) {
    char path[1024];
    char err[256];
    size_t len = 0;
    char* text;
    int ok;
    snprintf(path, sizeof(path), "%s/%s/manifest", dir_env("THIMSY_SHADE_BUILTIN", "../thimsy-shaders/builtin"), bundle);
    text = ts_read_file(path, 1L << 20, &len);
    if (text == NULL) return 0;
    ok = ts_manifest_parse(text, len, m, err, sizeof(err));
    if (!ok) fprintf(stderr, "%s: %s\n", path, err);
    free(text);
    return ok;
}

static ts_manifest s_m;

static void sizes_line(char* line, int lineno) {
    char bundle[64];
    const char* cur = line;
    float dims[4];
    float values[TS_MAX_PARAMS];
    ts_size sizes[TS_MAX_PASSES], orig, view;
    char tok[64];
    int i;
    if (!ts_text_token(&cur, bundle, sizeof(bundle)) || !load_manifest(bundle, &s_m)) {
        CHECK(0, "pass_sizes.txt:%d: bundle", lineno);
        return;
    }
    for (i = 0; i < s_m.sb.param_count; i++) values[i] = s_m.sb.params[i].def;
    if (!read_floats(&cur, dims, 4)) {
        CHECK(0, "pass_sizes.txt:%d: sizes", lineno);
        return;
    }
    while (!next_is(&cur, "->")) {
        char* eq;
        int p;
        if (!ts_text_token(&cur, tok, sizeof(tok)) || (eq = strchr(tok, '=')) == NULL) {
            CHECK(0, "pass_sizes.txt:%d: neither <param>=<value> nor ->", lineno);
            return;
        }
        *eq = '\0';
        p = ts_manifest_param(&s_m, tok);
        if (p < 0 || !ts_text_float(eq + 1, &values[p])) {
            CHECK(0, "pass_sizes.txt:%d: no param %s, or no number for it", lineno, tok);
            return;
        }
    }
    orig.width = (int)dims[0];
    orig.height = (int)dims[1];
    view.width = (int)dims[2];
    view.height = (int)dims[3];
    if (!ts_pass_sizes(&s_m, orig, view, values, 8192, 0, sizes)) {
        CHECK(0, "pass_sizes.txt:%d: sizes refused", lineno);
        return;
    }
    for (i = 0; i < s_m.sb.pass_count; i++) {
        int w = 0, h = 0;
        char more;
        if (!ts_text_token(&cur, tok, sizeof(tok)) || sscanf(tok, "%dx%d%c", &w, &h, &more) != 2) {
            CHECK(0, "pass_sizes.txt:%d: %d passes expected", lineno, s_m.sb.pass_count);
            return;
        }
        CHECK(sizes[i].width == w && sizes[i].height == h, "pass_sizes.txt:%d: pass %d is %dx%d", lineno, i,
              sizes[i].width, sizes[i].height);
    }
    CHECK(at_end(cur), "pass_sizes.txt:%d: more sizes than passes", lineno);
}

static void test_manifest_rules(void) {
    static const char* const kBad[] = {
        "pass 1 a.glsl\n",                      /* not numbered from 0 */
        "pass 0 ../a.glsl\n",                   /* leaves the bundle */
        "pass 0 a.glsl scale=wide:1\n",         /* unknown scale type */
        "pass 0 a.glsl scale=viewport:@nope\n", /* unknown param */
        "param u k 5 0 1 0.1\npass 0 a.glsl\n", /* default out of range */
        "needs es200\npass 0 a.glsl\n",
        "feedback 3\npass 0 a.glsl\n",
        "history 17\npass 0 a.glsl\n",
        "",
    };
    char err[128];
    size_t i;
    static ts_manifest m; /* large: the format-2 tables */
    float values[2] = {0.5f, 0};
    ts_size sizes[2], o = {100, 50}, v = {200, 100};
    for (i = 0; i < sizeof(kBad) / sizeof(kBad[0]); i++)
        CHECK(!ts_manifest_parse(kBad[i], strlen(kBad[i]), &m, err, sizeof(err)), "bad manifest %zu refused", i);
    {
        const char* good = "param uS k 0.5 0.1 1 0.01\npass 0 a.glsl scale=source:2,absolute:7 mod=3\npass 1 b.glsl\n";
        CHECK(ts_manifest_parse(good, strlen(good), &m, err, sizeof(err)), "good manifest: %s", err);
        CHECK(m.sb.passes[1].sx.type == SB_SCALE_VIEWPORT, "the last pass defaults to the viewport");
        CHECK(ts_pass_sizes(&m, o, v, values, 4096, 0, sizes) && sizes[0].width == 200 && sizes[0].height == 7 &&
                  sizes[1].width == 200 && sizes[1].height == 100,
              "per-axis scale types");
        CHECK(!ts_pass_sizes(&m, o, v, values, 4096, 1000, sizes), "the budget refuses the chain");
        CHECK(ts_pass_frame_count(&m.sb.passes[0], 10) == 1 && ts_pass_frame_count(&m.sb.passes[1], 10) == 10, "frame count mod");
    }
    {
        const char* text = "param uA file:alpha 0.5 0 1 0.1\nparam uB crt-simple.curv 0.03 0 0.1 0.001\n"
                           "param uO enum:blurfill.orientation:auto,vertical,horizontal 0 0 2 1\npass 0 a.glsl\n";
        const char* params = "alpha=2\nbeta=1\nalpha=0.25\r\n";
        float vals[3];
        ts_store st;
        CHECK(ts_manifest_parse(text, strlen(text), &m, err, sizeof(err)), "param manifest: %s", err);
        ts_store_clear(&st);
        ts_store_set(&st, "persist.gammaos.shader.crt-simple.curv", "0.5");
        ts_store_set(&st, "persist.gammaos.shader.blurfill.orientation", "vertical");
        ts_param_values_from_store(&m, &st, vals);
        CHECK(vals[0] == 0.5f && near(vals[1], 0.1f) && vals[2] == 1.0f, "store values clamped, enum indexed");
        CHECK(ts_param_file_apply(&m, params, strlen(params), vals) == 2 && vals[0] == 0.25f, "the param file's last value wins");
        {
            const char* odd = "  alpha = 3 \n# alpha=9\nalpha\n";
            CHECK(ts_param_file_apply(&m, odd, strlen(odd), vals) == 1 && vals[0] == 3.0f,
                  "trimmed, comments skipped, never clamped: as the custom chains read it");
        }
    }
}

/* Each built-in manifest's builtin line binds its type's rows from the shared model, and the values
 * read from the store follow the shared rules (GlobalShaderModel.h). */
static void test_builtin_binding(void) {
    static const char* const kBundles[] = {"crt-simple", "lcd3x", "lcd-shader", "blur-fill"};
    static const gs_type kTypes[] = {GS_TYPE_CRT_SIMPLE, GS_TYPE_LCD3X, GS_TYPE_LCD, GS_TYPE_BLUR_FILL};
    float vals[TS_MAX_PARAMS];
    ts_store st;
    size_t b;
    int i, n = 0, p;
    for (b = 0; b < 4; b++) {
        int first = gs_param_first(kTypes[b], &n);
        CHECK(load_manifest(kBundles[b], &s_m), "%s's manifest parses", kBundles[b]);
        CHECK(s_m.sb.builtin == kTypes[b], "%s binds its type", kBundles[b]);
        for (i = first; i < first + n; i++) {
            p = ts_manifest_param(&s_m, gs_param_row_get(i)->uniform);
            CHECK(p >= 0 && s_m.param_binds[p].bind == TS_BIND_SLIDER && s_m.param_binds[p].bind_index == i, "%s binds %s",
                  kBundles[b], gs_param_row_get(i)->uniform);
        }
        for (i = 0; i < GS_SWITCH_COUNT; i++) {
            if (gs_switch_rows()[i].type != kTypes[b]) continue;
            p = ts_manifest_param(&s_m, gs_switch_rows()[i].uniform);
            CHECK(p >= 0 && s_m.param_binds[p].bind == TS_BIND_SWITCH, "%s binds %s", kBundles[b], gs_switch_rows()[i].suffix);
        }
    }
    CHECK(load_manifest("crt-simple", &s_m), "crt-simple");
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.scan_px", "20");
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.curv", "abc");
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.scan_strength", "0,5");
    ts_store_set(&st, "persist.gammaos.shader.fast", "yes");
    ts_param_values_from_store(&s_m, &st, vals);
    CHECK(near(vals[ts_manifest_param(&s_m, "uScanPx")], 20.0f), "scan_px has no upper clamp in the filter");
    CHECK(vals[ts_manifest_param(&s_m, "uCurv")] == 0.0f, "atof's 0 for text");
    CHECK(vals[ts_manifest_param(&s_m, "uScanStrength")] == 0.0f, "0,5 is 0 (the C locale stops at the comma)");
    CHECK(vals[ts_manifest_param(&s_m, "uFast")] == 1.0f, "shader.fast");
    CHECK(load_manifest("blur-fill", &s_m), "blur-fill");
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.blurfill.sigma", "abc");
    ts_store_set(&st, "persist.gammaos.shader.blurfill.orientation", "pillar");
    ts_param_values_from_store(&s_m, &st, vals);
    CHECK(near(vals[ts_manifest_param(&s_m, "uSigma")], 12.0f), "Blur Fill's strtof check: the default for text");
    CHECK(vals[ts_manifest_param(&s_m, "uOrientation")] == 1.0f, "pillar is vertical");
    {
        const char* twice = "builtin crt-simple\nparam uScanPx k 1 0 2 1\npass 0 a.glsl\n";
        const char* custom = "builtin custom-gl\npass 0 a.glsl\n";
        char err[128];
        static ts_manifest m;
        CHECK(!ts_manifest_parse(twice, strlen(twice), &m, err, sizeof(err)), "a bound uniform listed again");
        CHECK(!ts_manifest_parse(custom, strlen(custom), &m, err, sizeof(err)), "builtin names a built-in type");
    }
}

/* Blur Fill's pass sizes, by rule rather than restated from its manifest: the composite is the
 * viewport, the blur buffer is the viewport times blurfill.res_scale (rounded, at least 1, as
 * GammaBlurFill sizes it) and the blur passes keep its size; a budget below the chain's targets
 * refuses it (passes:N). */
static void test_blur_fill_sizes(void) {
    static const float kRes[] = {0.5f, 0.25f, 0.1f, 1.0f};
    static const int kView[][2] = {{640, 480}, {1920, 1080}, {720, 720}, {7, 5}};
    float values[TS_MAX_PARAMS];
    ts_size sizes[TS_MAX_PASSES], v;
    size_t a, b;
    int i, res, last;
    CHECK(load_manifest("blur-fill", &s_m), "blur-fill");
    res = ts_manifest_param(&s_m, "uResScale");
    CHECK(res >= 0, "blur-fill binds uResScale");
    if (res < 0) return;
    last = s_m.sb.pass_count - 1;
    for (a = 0; a < sizeof(kRes) / sizeof(kRes[0]); a++) {
        for (b = 0; b < sizeof(kView) / sizeof(kView[0]); b++) {
            int bw, bh;
            for (i = 0; i < s_m.sb.param_count; i++) values[i] = s_m.sb.params[i].def;
            values[res] = kRes[a];
            v.width = kView[b][0];
            v.height = kView[b][1];
            bw = (int)floorf((float)v.width * kRes[a] + 0.5f);
            bh = (int)floorf((float)v.height * kRes[a] + 0.5f);
            if (bw < 1) bw = 1;
            if (bh < 1) bh = 1;
            CHECK(ts_pass_sizes(&s_m, v, v, values, 8192, 0, sizes), "blur-fill sizes at %dx%d", v.width, v.height);
            CHECK(sizes[last].width == v.width && sizes[last].height == v.height, "the composite is the viewport");
            for (i = 0; i < last; i++)
                CHECK(sizes[i].width == bw && sizes[i].height == bh, "pass %d is the blur buffer, %dx%d at %g of %dx%d",
                      i, bw, bh, kRes[a], v.width, v.height);
        }
    }
    for (i = 0; i < s_m.sb.param_count; i++) values[i] = s_m.sb.params[i].def;
    v.width = 640;
    v.height = 480;
    CHECK(!ts_pass_sizes(&s_m, v, v, values, 8192, 320L * 240L, sizes), "a budget under the targets refuses the chain");
}

static void test_status(void) {
    char out[32];
    gs_status_format(GS_STATUS_PASSES, 9, 0, out, sizeof(out));
    CHECK(strcmp(out, "passes:9") == 0 && gs_status_parse(out) == GS_STATUS_PASSES, "passes:N");
    gs_status_format(GS_STATUS_PASSES, 9, 8, out, sizeof(out));
    CHECK(strcmp(out, "passes:9/8") == 0 && gs_status_parse(out) == GS_STATUS_PASSES, "the GL chain's passes:N/M");
    gs_status_format(GS_STATUS_OK, 0, 0, out, sizeof(out));
    CHECK(strcmp(out, "ok") == 0 && gs_status_parse(out) == GS_STATUS_OK && gs_status_reason(GS_STATUS_OK) == NULL, "ok");
    gs_status_format(GS_STATUS_PARSE_FAIL, 0, 0, out, sizeof(out));
    CHECK(strcmp(out, "parse_fail") == 0 && gs_status_parse(out) == GS_STATUS_PARSE_FAIL, "parse_fail");
    gs_status_format(GS_STATUS_COMPILE_FAIL, 0, 0, out, sizeof(out));
    CHECK(strcmp(out, "compile_fail") == 0 && gs_status_parse(out) == GS_STATUS_COMPILE_FAIL, "compile_fail");
    CHECK(gs_status_parse("") == GS_STATUS_OK && gs_status_parse("weird") == GS_STATUS_OTHER &&
              strcmp(gs_status_reason(GS_STATUS_OTHER), "Incompatible") == 0,
          "unset is ok; anything else is flagged");
    /* The hook writes these three and Nano reads them back: two of them are no failure of the preset. */
    gs_status_format(GS_STATUS_UNSUPPORTED, 0, 0, out, sizeof(out));
    CHECK(gs_status_parse(out) == GS_STATUS_UNSUPPORTED && gs_status_is_failure(GS_STATUS_UNSUPPORTED), "unsupported (%s)", out);
    gs_status_format(GS_STATUS_COMPILING, 0, 0, out, sizeof(out));
    CHECK(gs_status_parse(out) == GS_STATUS_COMPILING && !gs_status_is_failure(GS_STATUS_COMPILING), "compiling (%s)", out);
    gs_status_format(GS_STATUS_NO_FLOAT_BUFFERS, 0, 0, out, sizeof(out));
    CHECK(gs_status_parse(out) == GS_STATUS_NO_FLOAT_BUFFERS && !gs_status_is_failure(GS_STATUS_NO_FLOAT_BUFFERS),
          "no_float_buffers (%s)", out);
}

/* ---- Format 2 through the shared parser (SHADE-CHAIN) ----------------------------------------- */

static const char kF2Manifest[] =
    "thimsy-bundle 2\ntarget composition\ntarget-from pragma\nneeds es300\ngeometry quad01\npreamble bare\n"
    "pass 0 p0 scale=original:0.5,original:0.5 filter=unspec wrap=border mipmap=0 format=rgba16f variants=es100,es300\n"
    "pass 1 p1 scale=viewport:1,viewport:1 filter=linear wrap=edge mipmap=1 format=rgba8 variants=es300\n"
    "param Strength file:Strength 0.5 0 1 0.1\n"
    "feedback 0\n"
    "bind 0 MVP mvp\nbind 0 Source source\nbind 1 MVP mvp\nbind 1 Source source\n"
    "bind 1 PassFeedback0 pass-feedback:0\nbind 1 Strength param:Strength\n";

/* Sets LC_NUMERIC to an installed locale whose decimal point is a comma; its name, or NULL for none
 * (LC_NUMERIC is then "C"). */
static const char* set_comma_locale(void) {
    static const char* const kNames[] = {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8", "nl_NL.UTF-8",
                                         "pl_PL.UTF-8", "pt_BR.UTF-8", "ru_RU.UTF-8", "sv_SE.UTF-8"};
    size_t i;
    for (i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++)
        if (setlocale(LC_NUMERIC, kNames[i]) != NULL && strcmp(localeconv()->decimal_point, ",") == 0) return kNames[i];
    setlocale(LC_NUMERIC, "C");
    return NULL;
}

static void test_format2_manifest(void) {
    static ts_manifest m, copy;
    char err[256] = "";
    gs_status st = GS_STATUS_OK;
    gs_target_resolved own;
    float values[1] = {0};
    CHECK(ts_manifest_parse_ex(kF2Manifest, strlen(kF2Manifest), &m, &st, err, sizeof(err)) && st == GS_STATUS_OK,
          "a format-2 manifest parses through ShadeBundle.h: %s", err);
    CHECK(m.sb.format == 2 && m.sb.pass_count == 2 && m.sb.bind_count == 6 && m.sb.param_count == 1, "its items");
    CHECK(m.sb.params == m.params && m.sb.binds == m.binds, "the tables are the manifest's own");
    CHECK(ts_manifest_own_target(&m, &own) && own.target == GS_TARGET_COMPOSITION && own.origin == GS_ORIGIN_PRAGMA,
          "the bundle's own target and where it came from");
    ts_manifest_copy(&copy, &m);
    CHECK(copy.sb.params == copy.params && copy.sb.binds == copy.binds && copy.sb.param_count == 1 &&
              strcmp(copy.sb.binds[5].ref, "Strength") == 0,
          "a copy points at its own tables");
    {
        const char* text = "Strength=0.8\n";
        CHECK(ts_param_file_apply(&m, text, strlen(text), values) == 1 && near(values[0], 0.8f),
              "a format-2 param takes .shader_params by its id");
    }
    {
        const char* three = "thimsy-bundle 3\npass 0 a\n";
        CHECK(!ts_manifest_parse_ex(three, strlen(three), &m, &st, err, sizeof(err)) && st == GS_STATUS_UNSUPPORTED &&
                  strcmp(err, "bundle format 3") == 0,
              "an unknown format is unsupported (%s)", err);
    }
    {
        const char* f1 = "pass 0 a.glsl\n";
        CHECK(ts_manifest_parse(f1, strlen(f1), &m, err, sizeof(err)) && !ts_manifest_own_target(&m, &own),
              "format 1 carries no target");
    }
    {
        /* The manifest always uses '.', whatever LC_NUMERIC says: the hook parses it inside games. */
        const char* loc = set_comma_locale();
        if (loc != NULL) {
            CHECK(ts_manifest_parse_ex(kF2Manifest, strlen(kF2Manifest), &m, &st, err, sizeof(err)) &&
                      near(m.sb.params[0].def, 0.5f) && near(m.sb.passes[0].sx.factor, 0.5f),
                  "a comma locale does not change the manifest's numbers (%s): %s", loc, err);
            {
                /* Nor the live values: .shader_params and the built-in sliders read through the
                 * shared gs_parse_float, as in the C locale (a comma still ends the number). */
                static ts_store store;
                float vals[TS_MAX_PARAMS];
                const char* text = "Strength=0.8\n";
                int ok = 0;
                values[0] = 0.0f;
                CHECK(ts_param_file_apply(&m, text, strlen(text), values) == 1 && near(values[0], 0.8f),
                      "a comma locale: .shader_params' 0.8 is 0.8 (%s), got %g", loc, (double)values[0]);
                CHECK(near(gs_parse_float(" 1.25e1x", &ok), 12.5f) && ok, "a comma locale: strtof's prefix in the C locale");
                CHECK(gs_parse_float("0,5", &ok) == 0.0f && ok, "a comma locale: 0,5 is still 0");
                CHECK(load_manifest("crt-simple", &s_m), "crt-simple");
                ts_store_clear(&store);
                ts_store_set(&store, "persist.gammaos.shader.crt-simple.scan_strength", "0.5");
                ts_param_values_from_store(&s_m, &store, vals);
                CHECK(near(vals[ts_manifest_param(&s_m, "uScanStrength")], 0.5f),
                      "a comma locale: the scan_strength slider's 0.5 is 0.5, got %g",
                      (double)vals[ts_manifest_param(&s_m, "uScanStrength")]);
            }
            setlocale(LC_NUMERIC, "C");
        } else {
            /* scripts/ci_host_libraries.sh makes German for GitHub's runners: there the case must run. */
            CHECK(strcmp(dir_env("GITHUB_ACTIONS", ""), "true") != 0, "no locale with a decimal comma on a CI runner");
            printf("core_test: no locale with a decimal comma is installed; the locale case was not run\n");
        }
    }
}

/* ---- The published bundle and the effective target (3.6, 4.11) ------------------------------- */

static const char* fake_env_cache(const char* name) {
    return strcmp(name, "THIMSY_SHADER_CACHE") == 0 ? "/tmp/cache" : NULL;
}
static const char* fake_env_empty(const char* name) {
    (void)name;
    return "";
}
static const char* fake_env_none(const char* name) {
    (void)name;
    return NULL;
}

static void test_published_bundle(void) {
    ts_store st;
    ts_settings s;
    char dir[256];
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.enable", "1");
    ts_store_set(&st, "persist.gammaos.shader.type", "custom-vk");
    ts_store_set(&st, "sys.thimsy.shader.bundle", "composition:0123456789abcdef0123456789abcdef");
    ts_settings_read(&st, &s);
    CHECK(s.bundle_target == GS_TARGET_COMPOSITION && strcmp(s.bundle_key, "0123456789abcdef0123456789abcdef") == 0 &&
              !s.bundle_bad && s.bundle[0] != '\0',
          "<target>:<key> is read with the shared parser");
    CHECK(ts_bundle_dir(&s, "/storage/.cache/thimsy/shaders", dir, sizeof(dir)) &&
              strcmp(dir, "/storage/.cache/thimsy/shaders/0123456789abcdef0123456789abcdef") == 0,
          "the bundle's folder is the key under the cache (%s)", dir);
    CHECK(strcmp(ts_shader_cache_root(fake_env_cache), "/tmp/cache") == 0 &&
              strcmp(ts_shader_cache_root(fake_env_none), "/storage/.cache/thimsy/shaders") == 0 &&
              strcmp(ts_shader_cache_root(fake_env_empty), "/storage/.cache/thimsy/shaders") == 0,
          "the cache root: THIMSY_SHADER_CACHE, else (unset or empty) the device's");
    CHECK(ts_bundle_dir(&s, "/c", dir, 36) && !ts_bundle_dir(&s, "/c", dir, 35) && dir[0] == '\0',
          "a folder name that does not fit is refused, never cut (%s)", dir);
    ts_store_set(&st, "sys.thimsy.shader.bundle", "/storage/.cache/thimsy/shaders/0123abcd");
    ts_settings_read(&st, &s);
    CHECK(s.bundle_bad && s.bundle[0] == '\0' && !ts_bundle_dir(&s, "/c", dir, sizeof(dir)),
          "the old path form names no bundle");
    ts_store_set(&st, "sys.thimsy.shader.bundle", "Surface:0123456789abcdef0123456789abcdef");
    ts_settings_read(&st, &s);
    CHECK(s.bundle_bad, "the published target is strict (3.1)");
    ts_store_set(&st, "persist.gammaos.shader.test_overlay", "1");
    ts_settings_read(&st, &s);
    CHECK(s.test_overlay == 1, "test_overlay is read");
}

/* Every combination of the menu, the published target (before the bundle is read) and the bundle's
 * own target: the shared order, Apply To first (OA-74). */
static void test_target_effective(void) {
    static const gs_target_choice kChoices[3] = {GS_TARGET_PRESET, GS_TARGET_SURFACE, GS_TARGET_COMPOSITION};
    ts_settings s;
    int a, b, own_i;
    memset(&s, 0, sizeof(s));
    for (a = 0; a < 3; a++) {
        for (b = 0; b < 3; b++) {
            gs_target_resolved r;
            s.custom_target = kChoices[a];
            s.bundle_target = kChoices[b];
            ts_settings_set_own_target(&s, NULL);
            r = ts_target_effective(&s);
            if (kChoices[a] != GS_TARGET_PRESET)
                CHECK(r.target == kChoices[a] && r.origin == GS_ORIGIN_MENU, "the menu first (%d %d)", a, b);
            else if (kChoices[b] != GS_TARGET_PRESET)
                CHECK(r.target == kChoices[b] && r.origin == GS_ORIGIN_PRESET, "then the published target (%d)", b);
            else
                CHECK(r.target == GS_TARGET_SURFACE && r.origin == GS_ORIGIN_DEFAULT, "then surface");
            for (own_i = 1; own_i < 3; own_i++) {
                gs_target_resolved own;
                own.target = kChoices[own_i];
                own.origin = own_i == 1 ? GS_ORIGIN_PRESET : GS_ORIGIN_PRAGMA;
                ts_settings_set_own_target(&s, &own);
                r = ts_target_effective(&s);
                if (kChoices[a] != GS_TARGET_PRESET)
                    CHECK(r.target == kChoices[a] && r.origin == GS_ORIGIN_MENU, "the menu beats the bundle's own");
                else
                    CHECK(r.target == own.target && r.origin == own.origin,
                          "the bundle's own target, with its origin, over the published one (%d %d)", b, own_i);
            }
        }
    }
    /* The pixel grid follows the effective target: native pixels only on surface. */
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.type = GS_TYPE_CUSTOM_GL;
    {
        gs_target_resolved own;
        own.target = GS_TARGET_COMPOSITION;
        own.origin = GS_ORIGIN_PRAGMA;
        ts_settings_set_own_target(&s, &own);
        CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "a preset whose pragma says composition never detects");
        s.custom_target = GS_TARGET_SURFACE;
        CHECK(ts_grid_mode_of(&s) == TS_GRID_NATIVE, "Just Games over a composition pragma detects");
        s.custom_target = GS_TARGET_PRESET;
        ts_settings_set_own_target(&s, NULL);
        s.bundle_target = GS_TARGET_COMPOSITION;
        CHECK(ts_grid_mode_of(&s) == TS_GRID_OFF, "before the bundle is read, the published composition holds");
    }
}

/* ---- The shared planner (nano/shade/ShadeChainPlan.h) ----------------------------------------- */

static scp_caps caps_of(int major, int minor, int half, int full, int linear, int border) {
    scp_caps c;
    memset(&c, 0, sizeof(c));
    c.gles_major = major;
    c.gles_minor = minor;
    c.half_float_targets = half;
    c.float_targets = full;
    c.float_linear = linear;
    c.srgb_targets = major >= 3;
    c.border_clamp = border;
    c.max_texture_size = 4096;
    return c;
}

static void test_chain_plan(void) {
    static ts_manifest m;
    static scp_load load;
    char err[256] = "";
    scp_caps c;
    scp_size sizes[TS_MAX_PASSES], o = {64, 48}, v = {640, 480};
    CHECK(ts_manifest_parse(kF2Manifest, strlen(kF2Manifest), &m, err, sizeof(err)), "manifest: %s", err);

    c = caps_of(3, 2, 1, 1, 1, 1);
    CHECK(scp_plan_load(&m.sb, &c, &load) && load.status == GS_STATUS_OK && load.notes[0] == '\0', "ES 3.2: no fallback");
    CHECK(load.passes[0].variant == SB_VARIANT_ES300 && load.passes[0].version == 300, "the highest variant that fits");
    CHECK(load.passes[0].filter_linear && load.passes[0].wrap == SB_WRAP_BORDER && load.passes[0].format == SB_FMT_RGBA16F,
          "unspec is linear; border and rgba16f kept");
    CHECK(load.passes[1].mipmap, "mipmap_input on ES 3");

    c = caps_of(3, 0, 0, 0, 0, 0);
    CHECK(scp_plan_load(&m.sb, &c, &load) && load.passes[0].format == SB_FMT_RGBA8 && load.passes[0].wrap == SB_WRAP_EDGE,
          "no float targets and no border clamp: rgba8 and edge");
    CHECK(strstr(load.notes, "pass 0: rgba16f does not render here, rgba8 used") != NULL &&
              strstr(load.notes, "pass 0: no border clamp, edge used") != NULL,
          "both fallbacks noted (%s)", load.notes);

    c = caps_of(2, 0, 0, 0, 0, 0);
    CHECK(!scp_plan_load(&m.sb, &c, &load) && load.status == GS_STATUS_UNSUPPORTED &&
              strcmp(load.reason, "needs GLES 3.0") == 0,
          "pass 1 has no ES 1.00 variant: unsupported on GLES 2 (%s)", load.reason);
    {
        static ts_manifest mi;
        const char* text = "thimsy-bundle 2\ntarget surface\ntarget-from default\nneeds es100\ngeometry quad01\n"
                           "preamble bare\npass 0 p scale=viewport:1,viewport:1 filter=linear wrap=edge mipmap=0 "
                           "format=r8ui variants=es100\n";
        CHECK(ts_manifest_parse(text, strlen(text), &mi, err, sizeof(err)), "int manifest: %s", err);
        CHECK(!scp_plan_load(&mi.sb, &c, &load) && load.status == GS_STATUS_COMPILE_FAIL, "an integer target on GLES 2");
        c = caps_of(3, 0, 1, 1, 0, 0);
        /* What a pass draws into says nothing about how it reads the game's picture. */
        CHECK(scp_plan_load(&mi.sb, &c, &load) && scp_input_linear(&load.passes[0], SB_FMT_RGBA8, &c),
              "a pass with an integer target reads the picture linearly when it asks to");
        CHECK(!scp_input_linear(&load.passes[0], SB_FMT_R8UI, &c), "an integer input is nearest all the same");
        mi.sb.passes[0].filter = SB_FILTER_NEAREST;
        CHECK(scp_plan_load(&mi.sb, &c, &load) && !scp_input_linear(&load.passes[0], SB_FMT_RGBA8, &c),
              "and nearest when it asks for nearest");
    }
    {
        /* A texture the GPU cannot take would read black and say nothing: the preset is refused. */
        static ts_manifest ml;
        const char* text = "thimsy-bundle 2\ntarget surface\ntarget-from default\nneeds es100\ngeometry quad01\n"
                           "preamble bare\npass 0 p scale=viewport:1,viewport:1 filter=linear wrap=edge mipmap=0 "
                           "format=rgba8 variants=es100\nlut Bezel lut0.rgba 4096 2160 linear edge 0\n";
        CHECK(ts_manifest_parse(text, strlen(text), &ml, err, sizeof(err)), "lut manifest: %s", err);
        c = caps_of(3, 2, 1, 1, 1, 1);
        CHECK(scp_plan_load(&ml.sb, &c, &load), "a texture as wide as the GPU's limit loads (%s)", load.reason);
        c.max_texture_size = 4095;
        CHECK(!scp_plan_load(&ml.sb, &c, &load) && load.status == GS_STATUS_UNSUPPORTED &&
                  strcmp(load.reason, "texture Bezel is 4096x2160, this GPU takes 4095") == 0,
              "one texel wider is unsupported (%s)", load.reason);
    }
    c = caps_of(3, 0, 1, 1, 0, 1);
    CHECK(!scp_format_filterable(SB_FMT_RGBA32F, &c) && scp_format_filterable(SB_FMT_RGBA16F, &c) &&
              !scp_format_filterable(SB_FMT_RGBA8UI, &c),
          "32-bit floats filter only with OES_texture_float_linear (4.5.3)");
    {
        scp_pass_load pl;
        memset(&pl, 0, sizeof(pl));
        pl.filter_linear = 1;
        pl.mipmap = 1;
        CHECK(!scp_input_linear(&pl, SB_FMT_RGBA32F, &c) && !scp_input_mipmap(&pl, SB_FMT_RGBA32F, &c) &&
                  scp_input_linear(&pl, SB_FMT_RGBA8, &c) && scp_input_mipmap(&pl, SB_FMT_RGBA8, &c),
              "a 32-bit float input is nearest with no mipmaps without float_linear");
    }

    scp_pass_sizes(&m.sb, o, v, NULL, 4096, sizes);
    CHECK(sizes[0].w == 32 && sizes[0].h == 24 && sizes[1].w == 640 && sizes[1].h == 480, "the original scale type");
    c = caps_of(3, 2, 1, 1, 1, 1);
    scp_plan_load(&m.sb, &c, &load);
    CHECK(scp_chain_bytes(&m.sb, &load, sizes, o, NULL, 0) == 32LL * 24 * 8 * 2 + 640LL * 480 * 4,
          "the budget counts rgba16f at 8 bytes, twice for its feedback");
    CHECK(scp_budget_bytes(1000000) == (32LL << 20) && scp_budget_bytes(4000000) == (128LL << 20) &&
              scp_budget_bytes(0) == (128LL << 20),
          "32 MB at or under 1.5 GiB of RAM, 128 MB above");
    {
        sb_pass p;
        memset(&p, 0, sizeof(p));
        p.frame_count_mod = 3;
        CHECK(scp_pass_frame_count(&p, 10) == 1, "frame_count_mod");
    }
    {
        scp_history h;
        int slot;
        scp_history_init(&h, 2); /* 3 slots: this frame's Original and two back */
        CHECK(scp_history_slot(&h, 1) < 0, "no frame yet: Original");
        slot = scp_history_next(&h);
        scp_history_push(&h, slot); /* frame A */
        CHECK(scp_history_slot(&h, 1) < 0, "the first frame has no previous one");
        scp_history_push(&h, scp_history_next(&h)); /* frame B */
        CHECK(scp_history_slot(&h, 1) == slot && scp_history_slot(&h, 2) < 0, "History1 is A while B draws");
        CHECK(scp_history_slot(&h, 1) == slot, "a replay of B (no push) still sees A");
        scp_history_push(&h, scp_history_next(&h)); /* frame C */
        CHECK(scp_history_slot(&h, 2) == slot, "History2 is A while C draws");
    }
    {
        /* Past the ring's end, where a game spends all but its first frames: always the frames before. */
        scp_history h;
        int slots[8];
        int i, k;
        scp_history_init(&h, 2);
        for (i = 0; i < 8; i++) {
            slots[i] = scp_history_next(&h);
            CHECK(slots[i] >= 0 && slots[i] < 3, "frame %d goes into slot %d of 3", i, slots[i]);
            scp_history_push(&h, slots[i]);
            for (k = 1; k <= 2; k++)
                CHECK(scp_history_slot(&h, k) == (i >= k ? slots[i - k] : -1), "frame %d: History%d is slot %d", i, k,
                      scp_history_slot(&h, k));
            CHECK(scp_history_slot(&h, 0) == -1 && scp_history_slot(&h, 3) == -1, "frame %d: no History0 or 3", i);
        }
        scp_history_init(&h, 0);
        scp_history_push(&h, scp_history_next(&h));
        CHECK(scp_history_next(&h) == -1 && scp_history_slot(&h, 1) == -1, "a preset without history keeps no frame");
    }
    {
        scp_timing t;
        int i;
        scp_timing_init(&t);
        CHECK(near(t.fps, 60.0f), "60 until measured");
        /* a window of 31 frames over just over a second */
        for (i = 0; i <= 31; i++) scp_timing_present(&t, 1000000000LL + (int64_t)i * 33333333LL);
        CHECK(near(t.fps, 30.0f) && t.delta_us == 33333, "30 frames a second, 33333 us apart (%g, %u)", (double)t.fps,
              (unsigned)t.delta_us);
        /* The game goes on at 60: the rate stays until the next window closes, 60 frames later. */
        for (i = 1; i <= 59; i++) scp_timing_present(&t, 2033333323LL + (int64_t)i * 16666667LL);
        CHECK(near(t.fps, 30.0f) && t.delta_us == 16666, "within the second window (%g, %u)", (double)t.fps,
              (unsigned)t.delta_us);
        scp_timing_present(&t, 2033333323LL + 60 * 16666667LL);
        CHECK(near(t.fps, 60.0f), "the second window counts its own frames only (%g)", (double)t.fps);
    }
    {
        /* The Quick Menu held a game at 60 for ten seconds, in the middle of a window. */
        const int64_t frame = 16666667LL, start = 1000000000LL;
        const int64_t back = start + 90 * frame + 10000000000LL;
        scp_timing t;
        int i;
        scp_timing_init(&t);
        for (i = 0; i <= 90; i++) scp_timing_present(&t, start + i * frame);
        CHECK(near(t.fps, 60.0f), "60 before the pause (%g)", (double)t.fps);
        scp_timing_present(&t, back);
        CHECK(near(t.fps, 60.0f) && t.delta_us == 10000000, "the pause is a long frame, not a slow game (%g, %u)",
              (double)t.fps, (unsigned)t.delta_us);
        for (i = 1; i <= 60; i++) scp_timing_present(&t, back + i * frame);
        CHECK(near(t.fps, 60.0f) && t.delta_us == 16666, "and the window after it has only its own frames (%g, %u)",
              (double)t.fps, (unsigned)t.delta_us);
    }
    {
        float mvp[16];
        const scp_affine unit = scp_affine_scale(64.0f, 48.0f);
        scp_mvp(unit, 64, 48, mvp);
        CHECK(near(mvp[0], 2.0f) && near(mvp[5], 2.0f) && near(mvp[12], -1.0f) && near(mvp[13], -1.0f),
              "a plain target's MVP maps 0..1 to -1..1");
    }
    {
        /* A panel turned a quarter: x comes from v, y from u. Column by column, as GL takes it. */
        static const float kWant[16] = {0, 2, 0, 0, -2, 0, 0, 0, 0, 0, 1, 0, 1, -1, 0, 1};
        const scp_affine turned = {{0.0f, -64.0f, 64.0f, 48.0f, 0.0f, 0.0f}};
        float mvp[16];
        int i;
        scp_mvp(turned, 64, 48, mvp);
        for (i = 0; i < 16; i++) CHECK(near(mvp[i], kWant[i]), "a turned target's MVP, entry %d: %g", i, (double)mvp[i]);
    }
    {
        scp_geometry g;
        scp_rect src = {0, 0, 320, 240}, dst = {80, 0, 480, 360};
        CHECK(scp_geometry_plan(GS_TARGET_SURFACE, 640, 480, NULL, NULL, 640, 480, &g) && g.whole && !g.rewrite &&
                  g.out_w == 640,
              "a game drawing its own frame: the whole buffer, nothing rewritten");
        CHECK(scp_geometry_plan(GS_TARGET_SURFACE, 640, 480, &src, &dst, 640, 360, &g) && !g.whole && !g.place &&
                  g.out_w == 480 && g.out_h == 360 && g.input.w == 320 && g.commit_dst.x == 80 && g.commit_src.w == 480 &&
                  g.rewrite,
              "surface on a scaled plane: SRC in, CRTC-sized out at CRTC");
        CHECK(scp_geometry_plan(GS_TARGET_COMPOSITION, 640, 480, &src, &dst, 640, 360, &g) && g.place &&
                  g.canvas_w == 640 && g.canvas_dst.x == 80 && g.out_w == 640 && g.out_h == 360 && g.commit_dst.x == 0 &&
                  g.commit_dst.w == 640,
              "composition on a scaled plane: a mode canvas, committed full screen");
        src.x = 400;
        CHECK(!scp_geometry_plan(GS_TARGET_SURFACE, 640, 480, &src, &dst, 640, 360, &g), "a SRC outside the buffer");
    }
}

/* Resolution Scale and Scanline Density on the whole screen (global-shaders.md 5.3): the preset's name,
 * the picture's size and the size the passes are told, by the settings. */
static void test_original_plan(void) {
    static const struct {
        const char* path;
        int low_res;
    } kPaths[] = {{"/storage/roms/GammaShader/crt/zfast.slangp", 1},
                  {"/storage/roms/GammaShader/My CRT.glslp", 1},
                  {"/storage/roms/GammaShader/Dot-Matrix/a.slangp", 1},
                  {"/storage/roms/GammaShader/cyclon", 1},
                  {"/storage/roms/GammaShader/interpolation/sharp-bilinear.slangp", 0},
                  {"/storage/roms/GammaShader/cr", 0}, /* a word cut off by the end */
                  {"", 0},
                  {NULL, 0}};
    static const struct {
        const char *res, *density;
        int low_res, w, h, copied;
        int picture_w, picture_h, told_w, told_h;
    } kPlans[] = {
        /* A player who never opened the menu, on an upright panel: no copy, only the lines' size. */
        {"", "", 1, 640, 480, 0, 640, 480, 107, 80},
        {"auto", "auto", 1, 640, 480, 0, 640, 480, 107, 80},
        {"", "", 0, 640, 480, 0, 640, 480, 640, 480},
        /* A copy that is made anyway is made smaller, for a low-resolution preset only. */
        {"", "", 1, 640, 480, 1, 320, 240, 107, 80},
        {"", "", 0, 640, 480, 1, 640, 480, 640, 480},
        /* Auto by the screen's height: 0.4 at 720 rows, a quarter from 1080, never over 384 rows. */
        {"", "off", 1, 1280, 720, 1, 512, 288, 512, 288},
        {"", "off", 1, 1920, 1080, 1, 480, 270, 480, 270},
        {"", "off", 1, 3840, 2160, 1, 683, 384, 683, 384},
        {"", "off", 1, 640, 480, 0, 640, 480, 320, 240},
        /* A value the player picked: for every preset, on every panel. */
        {"1/2", "", 0, 640, 480, 0, 320, 240, 320, 240},
        {"3/4", "off", 1, 640, 480, 0, 480, 360, 480, 360},
        {"1/2", "", 1, 1920, 1080, 0, 960, 540, 320, 180},
        {"full", "off", 1, 640, 480, 1, 640, 480, 640, 480},
        {"full", "", 1, 640, 480, 0, 640, 480, 107, 80},
        {"1/8", "", 0, 3, 2, 0, 2, 1, 2, 1},
        /* The density's three periods, and its limits. */
        {"full", "fine", 1, 1920, 1080, 0, 1920, 1080, 427, 240},
        {"full", "coarse", 1, 1920, 1080, 0, 1920, 1080, 240, 135},
        {"full", "coarse", 1, 320, 240, 0, 320, 240, 85, 64},
        {"full", "fine", 0, 640, 480, 0, 640, 480, 640, 480}};
    size_t i;
    for (i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); i++)
        CHECK(scp_low_res_preset(kPaths[i].path) == kPaths[i].low_res, "%s: a low-resolution preset is %d",
              kPaths[i].path ? kPaths[i].path : "no path", kPaths[i].low_res);
    for (i = 0; i < sizeof(kPlans) / sizeof(kPlans[0]); i++) {
        const scp_size whole = {kPlans[i].w, kPlans[i].h};
        const scp_original o = scp_original_plan(kPlans[i].res, kPlans[i].density, kPlans[i].low_res, whole, whole.h,
                                                 kPlans[i].copied);
        CHECK(o.picture.w == kPlans[i].picture_w && o.picture.h == kPlans[i].picture_h && o.told.w == kPlans[i].told_w &&
                  o.told.h == kPlans[i].told_h,
              "scale '%s', density '%s', %dx%d (low-res %d, copied %d): picture %dx%d told %dx%d", kPlans[i].res,
              kPlans[i].density, whole.w, whole.h, kPlans[i].low_res, kPlans[i].copied, o.picture.w, o.picture.h, o.told.w,
              o.told.h);
    }
}

static void run_fixture(const char* name, void (*fn)(char*, int)) {
    size_t len = 0;
    char* text = fixture(name, &len);
    CHECK(text != NULL, "%s readable", name);
    if (text) CHECK(each_line(text, fn) > 0, "%s has no rows", name);
    free(text);
}

int main(void) {
    test_text();
    test_affines();
    run_fixture("crop_cases.txt", crop_line);
    run_fixture("rotation_cases.txt", rotation_line);
    test_store();
    test_store_rules();
    test_store_load();
    test_settings_fields();
    test_settings_rules();
    test_manifest_rules();
    run_fixture("pass_sizes.txt", sizes_line);
    test_builtin_binding();
    test_blur_fill_sizes();
    test_status();
    test_pixel_grid();
    test_border_grid();
    test_format2_manifest();
    test_published_bundle();
    test_target_effective();
    test_chain_plan();
    test_original_plan();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
