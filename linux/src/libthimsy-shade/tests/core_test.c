/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's core tests (make check). The cases live in tests/fixtures/, which
 * linux/tests/test_global_shaders.py also reads against its Python reference, so the C core and
 * the reference are held to the same numbers. THIMSY_SHADE_FIXTURES names the fixtures folder and
 * THIMSY_SHADE_BUILTIN the built-in bundles (linux/src/thimsy-shaders/builtin).
 */
#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"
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

static int near(float a, float b) { return fabsf(a - b) <= 1e-3f * (1.0f + fabsf(b)); }

static const char* dir_env(const char* name, const char* fallback) {
    const char* v = getenv(name);
    return v && *v ? v : fallback;
}

static char* fixture(const char* name, size_t* len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir_env("THIMSY_SHADE_FIXTURES", "tests/fixtures"), name);
    return ts_read_file(path, 1L << 20, len);
}

/* Splits text into lines in place; calls fn for each line that is not blank or a comment. */
static void each_line(char* text, void (*fn)(char* line, int lineno)) {
    char* save = NULL;
    char* line;
    int n = 0;
    for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        n++;
        while (*line == ' ') line++;
        if (*line == '\0' || *line == '#') continue;
        fn(line, n);
    }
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

/* ---- Crop ------------------------------------------------------------------------------------- */

static void crop_line(char* line, int lineno) {
    char kind[8], crop[8], size[16];
    float in[4];
    const char* cur;
    const char* arrow = strstr(line, "->");
    ts_crop c;
    ts_crop_size sz;
    if (arrow == NULL || sscanf(line, "%7s %7s %15s", kind, crop, size) != 3) {
        CHECK(0, "crop_cases.txt:%d: unreadable", lineno);
        return;
    }
    c = strcmp(crop, "8x7") == 0 ? TS_CROP_8X7 : TS_CROP_4X3;
    sz = strcmp(size, "output") == 0 ? TS_CROP_SIZE_OUTPUT : TS_CROP_SIZE_ANDROID;
    cur = line + strlen(kind) + strlen(crop) + strlen(size) + 3;
    if (!read_floats(&cur, in, 4)) {
        CHECK(0, "crop_cases.txt:%d: inputs", lineno);
        return;
    }
    cur = arrow + 2;
    if (strcmp(kind, "proj") == 0) {
        ts_projection p;
        float want[6];
        const int ok = ts_crop_projection(c, sz, in[0], in[1], in[2], in[3], &p);
        if (strstr(cur, "none")) {
            CHECK(!ok, "crop_cases.txt:%d: expected no projection", lineno);
            return;
        }
        CHECK(ok && read_floats(&cur, want, 6), "crop_cases.txt:%d: no projection", lineno);
        if (!ok) return;
        CHECK(near(p.game_x, want[0]) && near(p.game_y, want[1]) && near(p.game_w, want[2]) && near(p.game_h, want[3]) &&
                  near(p.width, want[4]) && near(p.height, want[5]),
              "crop_cases.txt:%d: got %g %g %g %g %g %g", lineno, p.game_x, p.game_y, p.game_w, p.game_h, p.width,
              p.height);
    } else {
        ts_crop_uniforms u;
        float want[16];
        int i, ok2 = 1;
        const int ok = ts_crop_uniforms_make(c, sz, in[0], in[1], in[2], in[3], &u);
        if (strstr(cur, "none")) {
            CHECK(!ok, "crop_cases.txt:%d: expected nothing to draw", lineno);
            return;
        }
        CHECK(ok && read_floats(&cur, want, 16), "crop_cases.txt:%d: no uniforms", lineno);
        if (!ok) return;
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
    char kind[8];
    float v[8];
    const char* cur;
    if (sscanf(line, "%7s", kind) != 1) return;
    cur = line + strlen(kind);
    if (strcmp(kind, "size") == 0) {
        int lw, lh;
        CHECK(read_floats(&cur, v, 3) && (cur = strstr(cur, "->") + 2) && read_floats(&cur, v + 3, 2), "rotation_cases.txt:%d", lineno);
        ts_logical_size((int)v[0], (int)v[1], (int)v[2], &lw, &lh);
        CHECK(lw == (int)v[3] && lh == (int)v[4], "rotation_cases.txt:%d: got %dx%d", lineno, lw, lh);
    } else if (strcmp(kind, "l2p") == 0) {
        ts_vec2 p;
        CHECK(read_floats(&cur, v, 5) && (cur = strstr(cur, "->") + 2) && read_floats(&cur, v + 5, 2), "rotation_cases.txt:%d", lineno);
        p = ts_affine_apply(ts_logical_to_panel((int)v[0], (int)v[1], (int)v[2]), v[3], v[4]);
        CHECK(near(p.x, v[5]) && near(p.y, v[6]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else if (strcmp(kind, "uv") == 0) {
        ts_vec2 p;
        CHECK(read_floats(&cur, v, 5) && (cur = strstr(cur, "->") + 2) && read_floats(&cur, v + 5, 2), "rotation_cases.txt:%d", lineno);
        p = ts_affine_apply(ts_logical_to_source_uv((int)v[0], (int)v[1], (int)v[2]), v[3], v[4]);
        CHECK(near(p.x, v[5]) && near(p.y, v[6]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else if (strcmp(kind, "final") == 0) {
        ts_vec2 p;
        CHECK(read_floats(&cur, v, 6) && (cur = strstr(cur, "->") + 2) && read_floats(&cur, v + 6, 2), "rotation_cases.txt:%d", lineno);
        p = ts_affine_apply(ts_target_to_logical_final((int)v[0], (int)v[1], (int)v[2], (int)v[3]), v[4], v[5]);
        CHECK(near(p.x, v[6]) && near(p.y, v[7]), "rotation_cases.txt:%d: got %g %g", lineno, p.x, p.y);
    } else if (strcmp(kind, "shader") == 0) {
        CHECK(read_floats(&cur, v, 2) && (cur = strstr(cur, "->") + 2) && read_floats(&cur, v + 2, 1), "rotation_cases.txt:%d", lineno);
        CHECK(ts_shader_rotation((int)v[0], (int)v[1]) == (int)v[2], "rotation_cases.txt:%d: got %d", lineno,
              ts_shader_rotation((int)v[0], (int)v[1]));
    } else {
        CHECK(0, "rotation_cases.txt:%d: unknown kind %s", lineno, kind);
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

static void store_line(char* line, int lineno) {
    char kind[16];
    if (sscanf(line, "%15s", kind) != 1) return;
    if (strcmp(kind, "kept") == 0) {
        char key[TS_STORE_KEY_MAX];
        char want[TS_STORE_VALUE_MAX];
        const char* eq = strstr(line, " = ");
        const char* got;
        char* nl;
        if (eq == NULL || sscanf(line + 5, "%127s", key) != 1) {
            CHECK(0, "store_expected.txt:%d: unreadable", lineno);
            return;
        }
        ts_text_copy(want, sizeof(want), eq + 3);
        while ((nl = strstr(want, "<NL>")) != NULL) { /* the fixture's spelling of a newline */
            *nl = '\n';
            memmove(nl + 1, nl + 4, strlen(nl + 4) + 1);
        }
        got = ts_store_get(&s_store, key);
        CHECK(got && strcmp(got, want) == 0, "store_expected.txt:%d: %s is '%s'", lineno, key, got ? got : "(unset)");
    } else if (strcmp(kind, "count") == 0) {
        CHECK(s_store.count == atoi(line + 6), "store_expected.txt:%d: %d keys kept", lineno, s_store.count);
    } else if (strcmp(kind, "enabled") == 0) {
        CHECK(s_settings.enabled == atoi(line + 8), "store_expected.txt:%d", lineno);
    } else if (strcmp(kind, "type") == 0) {
        CHECK(strcmp(gs_type_name(s_settings.type), line + 5) == 0, "store_expected.txt:%d: type %s", lineno,
              gs_type_name(s_settings.type));
    } else if (strcmp(kind, "param") == 0) {
        char suffix[64];
        float want;
        int i, found = 0;
        if (sscanf(line + 6, "%63s %f", suffix, &want) != 2) return;
        for (i = 0; i < GS_PARAM_COUNT; i++) {
            if (strcmp(gs_param_row_get(i)->suffix, suffix) != 0) continue;
            found = 1;
            CHECK(near(s_settings.params[i], want), "store_expected.txt:%d: %s is %g", lineno, suffix, s_settings.params[i]);
        }
        CHECK(found, "store_expected.txt:%d: no param %s", lineno, suffix);
    } else if (strcmp(kind, "orientation") == 0) {
        const char* names[] = {"auto", "vertical", "horizontal"};
        CHECK(strcmp(names[s_settings.blur_orientation], line + 12) == 0, "store_expected.txt:%d", lineno);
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
    if (expected) each_line(expected, store_line);
    free(expected);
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
    ts_store_set(&st, "sys.gammaos.nano.launch_app", "com.dsemu.drastic");
    ts_settings_read(&st, &s);
    CHECK(s.crop_skipped, "no app_launched: the crop types act only on a launched app, as on Android");
    ts_store_set(&st, "sys.gammaos.nano.app_launched", "1");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_skipped, "app_launched: cropped");
    ts_store_set(&st, "persist.gammaos.shader.4x3.exclude", "com.example.a, com.dsemu.drastic");
    ts_settings_read(&st, &s);
    CHECK(s.crop_skipped, "4x3.exclude names the launched package");
    ts_store_set(&st, "persist.gammaos.shader.4x3.exclude", "");
    ts_settings_read(&st, &s);
    CHECK(!s.crop_skipped, "excluded no more");
    ts_store_set(&st, "persist.gammaos.shader.4x3.window.com.dsemu.drastic", "false");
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
    const char* arrow = strstr(line, "->");
    float dims[4];
    float values[TS_MAX_PARAMS];
    ts_size sizes[TS_MAX_PASSES], orig, view;
    char tok[64];
    int i;
    if (arrow == NULL || !ts_text_token(&cur, bundle, sizeof(bundle)) || !load_manifest(bundle, &s_m)) {
        CHECK(0, "pass_sizes.txt:%d: bundle", lineno);
        return;
    }
    for (i = 0; i < s_m.param_count; i++) values[i] = s_m.params[i].def;
    if (!read_floats(&cur, dims, 4)) {
        CHECK(0, "pass_sizes.txt:%d: sizes", lineno);
        return;
    }
    while (cur < arrow && ts_text_token(&cur, tok, sizeof(tok))) {
        char* eq = strchr(tok, '=');
        int p;
        if (eq == NULL) break;
        *eq = '\0';
        p = ts_manifest_param(&s_m, tok);
        CHECK(p >= 0, "pass_sizes.txt:%d: no param %s", lineno, tok);
        if (p >= 0) ts_text_float(eq + 1, &values[p]);
    }
    orig.width = (int)dims[0];
    orig.height = (int)dims[1];
    view.width = (int)dims[2];
    view.height = (int)dims[3];
    CHECK(ts_pass_sizes(&s_m, orig, view, values, 8192, 0, sizes), "pass_sizes.txt:%d: sizes refused", lineno);
    cur = arrow + 2;
    for (i = 0; i < s_m.pass_count; i++) {
        int w = 0, h = 0;
        if (!ts_text_token(&cur, tok, sizeof(tok)) || sscanf(tok, "%dx%d", &w, &h) != 2) {
            CHECK(0, "pass_sizes.txt:%d: %d passes expected", lineno, s_m.pass_count);
            return;
        }
        CHECK(sizes[i].width == w && sizes[i].height == h, "pass_sizes.txt:%d: pass %d is %dx%d", lineno, i,
              sizes[i].width, sizes[i].height);
    }
    CHECK(!ts_text_token(&cur, tok, sizeof(tok)), "pass_sizes.txt:%d: more sizes than passes", lineno);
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
    ts_manifest m;
    float values[2] = {0.5f, 0};
    ts_size sizes[2], o = {100, 50}, v = {200, 100};
    for (i = 0; i < sizeof(kBad) / sizeof(kBad[0]); i++)
        CHECK(!ts_manifest_parse(kBad[i], strlen(kBad[i]), &m, err, sizeof(err)), "bad manifest %zu refused", i);
    {
        const char* good = "param uS k 0.5 0.1 1 0.01\npass 0 a.glsl scale=source:2,absolute:7 mod=3\npass 1 b.glsl\n";
        CHECK(ts_manifest_parse(good, strlen(good), &m, err, sizeof(err)), "good manifest: %s", err);
        CHECK(m.passes[1].sx.type == TS_SCALE_VIEWPORT, "the last pass defaults to the viewport");
        CHECK(ts_pass_sizes(&m, o, v, values, 4096, 0, sizes) && sizes[0].width == 200 && sizes[0].height == 7 &&
                  sizes[1].width == 200 && sizes[1].height == 100,
              "per-axis scale types");
        CHECK(!ts_pass_sizes(&m, o, v, values, 4096, 1000, sizes), "the budget refuses the chain");
        CHECK(ts_pass_frame_count(&m.passes[0], 10) == 1 && ts_pass_frame_count(&m.passes[1], 10) == 10, "frame count mod");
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
        CHECK(s_m.builtin == kTypes[b], "%s binds its type", kBundles[b]);
        for (i = first; i < first + n; i++) {
            p = ts_manifest_param(&s_m, gs_param_row_get(i)->uniform);
            CHECK(p >= 0 && s_m.params[p].bind == TS_BIND_SLIDER && s_m.params[p].bind_index == i, "%s binds %s",
                  kBundles[b], gs_param_row_get(i)->uniform);
        }
        for (i = 0; i < GS_SWITCH_COUNT; i++) {
            if (gs_switch_rows()[i].type != kTypes[b]) continue;
            p = ts_manifest_param(&s_m, gs_switch_rows()[i].uniform);
            CHECK(p >= 0 && s_m.params[p].bind == TS_BIND_SWITCH, "%s binds %s", kBundles[b], gs_switch_rows()[i].suffix);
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
        ts_manifest m;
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
    last = s_m.pass_count - 1;
    for (a = 0; a < sizeof(kRes) / sizeof(kRes[0]); a++) {
        for (b = 0; b < sizeof(kView) / sizeof(kView[0]); b++) {
            int bw, bh;
            for (i = 0; i < s_m.param_count; i++) values[i] = s_m.params[i].def;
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
    for (i = 0; i < s_m.param_count; i++) values[i] = s_m.params[i].def;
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
}

static void run_fixture(const char* name, void (*fn)(char*, int)) {
    size_t len = 0;
    char* text = fixture(name, &len);
    CHECK(text != NULL, "%s readable", name);
    if (text) each_line(text, fn);
    free(text);
}

int main(void) {
    test_text();
    test_affines();
    run_fixture("crop_cases.txt", crop_line);
    run_fixture("rotation_cases.txt", rotation_line);
    test_store();
    test_settings_rules();
    test_manifest_rules();
    run_fixture("pass_sizes.txt", sizes_line);
    test_builtin_binding();
    test_blur_fill_sizes();
    test_status();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
