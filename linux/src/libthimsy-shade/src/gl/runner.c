/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The GL runner (shade_gl.h): compiles a bundle's passes and runs them, from the game's texture in
 * panel orientation, through targets in the picture's logical orientation, into the final target
 * in panel orientation (global-shaders.md 4.1, 5.1).
 *
 * Written against GLES 2.0 with GLES 3.0 calls behind a version check. Vertex data is a client-side
 * array with no buffer bound, which both versions allow with vertex array object 0, so the runner
 * owns no buffer and no vertex array.
 */
#define _POSIX_C_SOURCE 200809L

#include "thimsy/shade_gl.h"

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/text.h"
#include "io/bundle_internal.h"

/* GL_CLAMP_TO_BORDER (ES 3.2; GL_CLAMP_TO_BORDER_EXT and _OES have the same value). */
#define TS_GL_CLAMP_TO_BORDER 0x812D

/* ---- Caps ------------------------------------------------------------------------------------- */

static int has_ext(const char* exts, const char* name) {
    size_t n = strlen(name);
    const char* p = exts;
    if (exts == NULL) return 0;
    while ((p = strstr(p, name)) != NULL) {
        if ((p == exts || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return 1;
        p += n;
    }
    return 0;
}

void ts_gl_caps_query(ts_gl_caps* caps) {
    const char* version = (const char*)glGetString(GL_VERSION);
    const char* exts = (const char*)glGetString(GL_EXTENSIONS);
    GLint range[2] = {0, 0};
    GLint precision = 0;
    memset(caps, 0, sizeof(*caps));
    caps->gles_major = 2;
    if (version && sscanf(version, "OpenGL ES %d.%d", &caps->gles_major, &caps->gles_minor) != 2) {
        caps->gles_major = 2;
        caps->gles_minor = 0;
    }
    if (caps->gles_major >= 3) {
        caps->float_targets = has_ext(exts, "GL_EXT_color_buffer_half_float") || has_ext(exts, "GL_EXT_color_buffer_float");
        caps->srgb_targets = 1;
    }
    caps->border_clamp = (caps->gles_major > 3 || (caps->gles_major == 3 && caps->gles_minor >= 2)) ||
                         has_ext(exts, "GL_EXT_texture_border_clamp") || has_ext(exts, "GL_OES_texture_border_clamp");
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_HIGH_FLOAT, range, &precision);
    caps->highp_fragment = precision > 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &caps->max_texture_size);
    if (caps->max_texture_size <= 0) caps->max_texture_size = 2048;
}

/* ---- Programs --------------------------------------------------------------------------------- */

enum uni_kind {
    U_TARGET_TO_LOGICAL,
    U_ORIGINAL_FROM_LOGICAL,
    U_LOGICAL_SIZE,
    U_TARGET_SIZE,
    U_FRAME_COUNT_F,
    U_DST,
    U_DISPLAY_TO_TEXEL,
    U_SCALE,
    U_TEX_CLAMP,
    U_LOGICAL_TO_PANEL,
    U_LOGICAL_FROM_PANEL,
    U_ORIGINAL_FROM_PANEL,
    U_PANEL_SIZE,
    U_SCAN_ANGLE_DEG,
    U_PARAM,
    U_MVP,
    U_OUTPUT_SIZE,
    U_SOURCE_SIZE,
    U_ORIGINAL_SIZE,
    U_FINAL_VIEWPORT_SIZE,
    U_PASS_OUTPUT_SIZE,
    U_PASS_FEEDBACK_SIZE,
    U_HISTORY_SIZE,
    U_LUT_SIZE,
    U_FRAME_COUNT,
    U_FRAME_DIRECTION,
    U_ROTATION,
    S_ORIGINAL,
    S_SOURCE,
    S_PASS_OUTPUT,
    S_PASS_FEEDBACK,
    S_HISTORY,
    S_LUT
};

#define MAX_SLOTS 96

typedef struct {
    GLint loc;
    GLenum type;
    int kind;
    int index; /* pass, param, history or LUT index */
    int unit;  /* samplers: the texture unit set at link */
} uni_slot;

typedef struct {
    GLuint program;
    uni_slot slots[MAX_SLOTS];
    int slot_count;
    int has_original_xform; /* declares uOriginalFromLogical: samples the game texture itself */
    int reads_original;     /* samples Original (or Source in pass 0) */
} pass_prog;

typedef struct {
    GLuint tex[2];
    GLuint fbo[2];
    int cur; /* [cur] is the latest output; [1 - cur] the one before (PassFeedback) */
    int w, h;
    int two; /* keeps the previous output too */
    ts_format format;
    int made;
} target;

struct ts_chain {
    ts_manifest m;
    ts_gl_caps caps;
    pass_prog passes[TS_MAX_PASSES];
    int feedback_read[TS_MAX_PASSES];
    GLuint copy_prog;
    GLint copy_target_to_logical, copy_target_size, copy_sample_from_logical, copy_tex;
    GLuint luts[TS_MAX_LUTS];
    target targets[TS_MAX_PASSES];
    target original; /* the game's frame in logical orientation, when a pass needs it */
    target history[TS_MAX_HISTORY];
    int history_head;
    int history_filled;
    int needs_logical_original;
    char note[256];
};

static const char* kCopySource =
    "#if defined(VERTEX)\n"
    "TS_ATTR vec2 aPosition;\n"
    "uniform mat3 uTargetToLogical;\n"
    "uniform vec2 uTargetSize;\n"
    "TS_VARY vec2 vLogical;\n"
    "void main() {\n"
    "    vec2 px = (aPosition * 0.5 + 0.5) * uTargetSize;\n"
    "    vLogical = (uTargetToLogical * vec3(px, 1.0)).xy;\n"
    "    gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n"
    "#elif defined(FRAGMENT)\n"
    "uniform sampler2D uTex;\n"
    "uniform mat3 uSampleFromLogical;\n"
    "TS_VARY vec2 vLogical;\n"
    "void main() {\n"
    "    TS_FRAG_COLOR = TS_TEX(uTex, (uSampleFromLogical * vec3(vLogical, 1.0)).xy);\n"
    "}\n"
    "#endif\n";

/* The lines put before a pass's source (shade_gl.h). version is 100, 300 or 310. */
static void preamble(char* out, size_t cap, int version, int fragment) {
    const char* ver = version == 310 ? "#version 310 es\n" : version == 300 ? "#version 300 es\n" : "#version 100\n";
    if (!fragment) {
        snprintf(out, cap,
                 "%s#define VERTEX 1\nprecision highp float;\n"
                 "#define TS_ATTR %s\n#define TS_VARY %s\n#line 1\n",
                 ver, version >= 300 ? "in" : "attribute", version >= 300 ? "out" : "varying");
    } else if (version >= 300) {
        snprintf(out, cap,
                 "%s#define FRAGMENT 1\nprecision highp float;\n"
                 "#define TS_VARY in\n#define TS_TEX(s, uv) texture(s, uv)\n"
                 "out vec4 ts_FragColor;\n#define TS_FRAG_COLOR ts_FragColor\n#line 1\n",
                 ver);
    } else {
        snprintf(out, cap,
                 "%s#define FRAGMENT 1\n#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\n"
                 "precision mediump float;\n#endif\n"
                 "#define TS_VARY varying\n#define TS_TEX(s, uv) texture2D(s, uv)\n"
                 "#define TS_FRAG_COLOR gl_FragColor\n#line 1\n",
                 ver);
    }
}

static void dump_stage(const char* dir, int pass, const char* stage, const char* pre, const char* src) {
    char path[1024];
    FILE* f;
    if (dir == NULL) return;
    if (snprintf(path, sizeof(path), "%s/pass%d.%s.glsl", dir, pass, stage) >= (int)sizeof(path)) return;
    f = fopen(path, "w");
    if (f == NULL) return;
    fputs(pre, f);
    fputs(src, f);
    fclose(f);
}

static GLuint compile_stage(GLenum stage, int version, const char* src, char* err, size_t err_len,
                            const char* debug_dir, int pass) {
    char pre[512];
    const GLchar* parts[2];
    GLuint sh;
    GLint ok = 0;
    preamble(pre, sizeof(pre), version, stage == GL_FRAGMENT_SHADER);
    dump_stage(debug_dir, pass, stage == GL_FRAGMENT_SHADER ? "frag" : "vert", pre, src);
    parts[0] = pre;
    parts[1] = src;
    sh = glCreateShader(stage);
    if (sh == 0) {
        snprintf(err, err_len, "pass %d: glCreateShader failed", pass);
        return 0;
    }
    glShaderSource(sh, 2, parts, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        snprintf(err, err_len, "pass %d %s: %s", pass, stage == GL_FRAGMENT_SHADER ? "fragment" : "vertex", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint link_program(int version, const char* src, char* err, size_t err_len, const char* debug_dir,
                           int pass) {
    GLuint vs, fs, prog;
    GLint ok = 0;
    vs = compile_stage(GL_VERTEX_SHADER, version, src, err, err_len, debug_dir, pass);
    if (vs == 0) return 0;
    fs = compile_stage(GL_FRAGMENT_SHADER, version, src, err, err_len, debug_dir, pass);
    if (fs == 0) {
        glDeleteShader(vs);
        return 0;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    /* Before linking, so both spellings land at the same locations. A name the source does not
     * declare is ignored. */
    glBindAttribLocation(prog, 0, "aPosition");
    glBindAttribLocation(prog, 0, "Position");
    glBindAttribLocation(prog, 1, "TexCoord");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        snprintf(err, err_len, "pass %d link: %s", pass, log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

/* "Name<digits>" with a whole-number suffix: its value, else -1. */
static int suffix_index(const char* name, const char* prefix) {
    size_t n = strlen(prefix);
    long v;
    if (strncmp(name, prefix, n) != 0 || name[n] == '\0') return -1;
    if (!ts_text_int(name + n, 0, 1000, &v)) return -1;
    return (int)v;
}

static int ends_with(const char* s, const char* suffix, size_t* stem_len) {
    size_t n = strlen(s), k = strlen(suffix);
    if (n <= k || strcmp(s + n - k, suffix) != 0) return 0;
    *stem_len = n - k;
    return 1;
}

/* Which input or value a uniform name is (shade_gl.h's list); 0 for a name the runner ignores. */
static int classify(const ts_manifest* m, const char* name, int* kind, int* index) {
    static const struct {
        const char* name;
        int kind;
    } kExact[] = {
        {"uTargetToLogical", U_TARGET_TO_LOGICAL},
        {"uOriginalFromLogical", U_ORIGINAL_FROM_LOGICAL},
        {"uLogicalSize", U_LOGICAL_SIZE},
        {"uTargetSize", U_TARGET_SIZE},
        {"uFrameCount", U_FRAME_COUNT_F},
        {"uDst", U_DST},
        {"uDisplayToTexel", U_DISPLAY_TO_TEXEL},
        {"uScale", U_SCALE},
        {"uTexClamp", U_TEX_CLAMP},
        {"uLogicalToPanel", U_LOGICAL_TO_PANEL},
        {"uLogicalFromPanel", U_LOGICAL_FROM_PANEL},
        {"uOriginalFromPanel", U_ORIGINAL_FROM_PANEL},
        {"uPanelSize", U_PANEL_SIZE},
        {"uScanAngleDeg", U_SCAN_ANGLE_DEG},
        {"MVP", U_MVP},
        {"OutputSize", U_OUTPUT_SIZE},
        {"SourceSize", U_SOURCE_SIZE},
        {"OriginalSize", U_ORIGINAL_SIZE},
        {"FinalViewportSize", U_FINAL_VIEWPORT_SIZE},
        {"FrameCount", U_FRAME_COUNT},
        {"FrameDirection", U_FRAME_DIRECTION},
        {"Rotation", U_ROTATION},
        {"Original", S_ORIGINAL},
        {"Source", S_SOURCE},
    };
    size_t i, stem;
    int k;
    *index = 0;
    for (i = 0; i < sizeof(kExact) / sizeof(kExact[0]); i++) {
        if (strcmp(name, kExact[i].name) == 0) {
            *kind = kExact[i].kind;
            return 1;
        }
    }
    if ((k = suffix_index(name, "PassOutputSize")) >= 0) { *kind = U_PASS_OUTPUT_SIZE; *index = k; return k < m->pass_count; }
    if ((k = suffix_index(name, "PassFeedbackSize")) >= 0) { *kind = U_PASS_FEEDBACK_SIZE; *index = k; return k < m->pass_count; }
    if ((k = suffix_index(name, "OriginalHistorySize")) >= 0) { *kind = U_HISTORY_SIZE; *index = k; return k <= TS_MAX_HISTORY; }
    if ((k = suffix_index(name, "PassOutput")) >= 0) { *kind = S_PASS_OUTPUT; *index = k; return k < m->pass_count; }
    if ((k = suffix_index(name, "PassFeedback")) >= 0) { *kind = S_PASS_FEEDBACK; *index = k; return k < m->pass_count; }
    if ((k = suffix_index(name, "OriginalHistory")) >= 0) { *kind = S_HISTORY; *index = k; return k <= TS_MAX_HISTORY; }
    if ((k = ts_manifest_param(m, name)) >= 0) { *kind = U_PARAM; *index = k; return 1; }
    for (k = 0; k < m->lut_count; k++) {
        if (strcmp(name, m->luts[k].name) == 0) { *kind = S_LUT; *index = k; return 1; }
        if (ends_with(name, "Size", &stem) && stem == strlen(m->luts[k].name) &&
            strncmp(name, m->luts[k].name, stem) == 0) { *kind = U_LUT_SIZE; *index = k; return 1; }
    }
    for (k = 0; k < m->pass_count; k++) {
        const char* a = m->passes[k].alias;
        size_t an = strlen(a);
        if (an == 0) continue;
        if (strcmp(name, a) == 0) { *kind = S_PASS_OUTPUT; *index = k; return 1; }
        if (strncmp(name, a, an) != 0) continue;
        if (strcmp(name + an, "Feedback") == 0) { *kind = S_PASS_FEEDBACK; *index = k; return 1; }
        if (strcmp(name + an, "Size") == 0) { *kind = U_PASS_OUTPUT_SIZE; *index = k; return 1; }
        if (strcmp(name + an, "FeedbackSize") == 0) { *kind = U_PASS_FEEDBACK_SIZE; *index = k; return 1; }
    }
    return 0;
}

static int is_sampler_kind(int kind) { return kind >= S_ORIGINAL; }

static void reflect(ts_chain* c, int pass) {
    pass_prog* pp = &c->passes[pass];
    GLint count = 0;
    GLint i;
    int unit = 0;
    glGetProgramiv(pp->program, GL_ACTIVE_UNIFORMS, &count);
    glUseProgram(pp->program);
    for (i = 0; i < count && pp->slot_count < MAX_SLOTS; i++) {
        char name[128];
        GLsizei len = 0;
        GLint size = 0;
        GLenum type = 0;
        char* br;
        int kind, index;
        uni_slot* s;
        glGetActiveUniform(pp->program, (GLuint)i, sizeof(name), &len, &size, &type, name);
        name[sizeof(name) - 1] = '\0';
        if ((br = strchr(name, '[')) != NULL) *br = '\0';
        if (!classify(&c->m, name, &kind, &index)) continue;
        s = &pp->slots[pp->slot_count++];
        s->loc = glGetUniformLocation(pp->program, name);
        s->type = type;
        s->kind = kind;
        s->index = index;
        s->unit = -1;
        if (kind == U_ORIGINAL_FROM_LOGICAL || kind == U_ORIGINAL_FROM_PANEL) pp->has_original_xform = 1;
        if (kind == S_ORIGINAL || kind == S_HISTORY || (kind == S_SOURCE && pass == 0)) pp->reads_original = 1;
        if (kind == S_PASS_FEEDBACK) c->feedback_read[index] = 1;
        if (is_sampler_kind(kind)) {
            s->unit = unit++;
            glUniform1i(s->loc, s->unit);
        }
    }
    glUseProgram(0);
}

ts_chain* ts_chain_create(const ts_bundle* b, const ts_gl_caps* caps, const char* debug_dir, char* err,
                          size_t err_len) {
    ts_chain* c;
    int version;
    int i;
    char local_err[8];
    if (err == NULL || err_len == 0) {
        err = local_err;
        err_len = sizeof(local_err);
    }
    err[0] = '\0';
    if (b == NULL || caps == NULL) return NULL;
    if (b->manifest.needs > TS_NEEDS_ES100 && caps->gles_major < 3) {
        snprintf(err, err_len, "the bundle needs GLSL ES %d.%02d, the context is GLES 2", b->manifest.needs / 100,
                 b->manifest.needs % 100);
        return NULL;
    }
    if (b->manifest.needs == TS_NEEDS_ES310 && caps->gles_major == 3 && caps->gles_minor < 1) {
        snprintf(err, err_len, "the bundle needs GLSL ES 3.10, the context is GLES 3.%d", caps->gles_minor);
        return NULL;
    }
    version = caps->gles_major < 3 ? 100 : (b->manifest.needs == TS_NEEDS_ES310 ? 310 : 300);
    c = (ts_chain*)calloc(1, sizeof(*c));
    if (c == NULL) {
        snprintf(err, err_len, "out of memory");
        return NULL;
    }
    c->m = b->manifest;
    c->caps = *caps;
    for (i = 0; i < c->m.pass_count; i++) {
        c->passes[i].program = link_program(version, b->sources[i], err, err_len, debug_dir, i);
        if (c->passes[i].program == 0) {
            ts_chain_destroy(c);
            return NULL;
        }
        reflect(c, i);
        if (c->passes[i].reads_original && !c->passes[i].has_original_xform) c->needs_logical_original = 1;
        if (c->m.feedback[i]) c->feedback_read[i] = 1;
    }
    if (c->m.history > 0) c->needs_logical_original = 1;
    c->copy_prog = link_program(version, kCopySource, err, err_len, NULL, -1);
    if (c->copy_prog == 0) {
        ts_chain_destroy(c);
        return NULL;
    }
    c->copy_target_to_logical = glGetUniformLocation(c->copy_prog, "uTargetToLogical");
    c->copy_target_size = glGetUniformLocation(c->copy_prog, "uTargetSize");
    c->copy_sample_from_logical = glGetUniformLocation(c->copy_prog, "uSampleFromLogical");
    c->copy_tex = glGetUniformLocation(c->copy_prog, "uTex");
    for (i = 0; i < c->m.lut_count; i++) {
        const ts_lut* l = &c->m.luts[i];
        glGenTextures(1, &c->luts[i]);
        glBindTexture(GL_TEXTURE_2D, c->luts[i]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, l->width, l->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, b->luts[i]);
        if (l->mipmap && caps->gles_major >= 3) glGenerateMipmap(GL_TEXTURE_2D);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    /* Make the compile finish here, on the compile thread's context, not at the first frame. */
    glFinish();
    return c;
}

/* ---- Targets ---------------------------------------------------------------------------------- */

static void target_free(target* t) {
    if (!t->made) return;
    glDeleteFramebuffers(t->two ? 2 : 1, t->fbo);
    glDeleteTextures(t->two ? 2 : 1, t->tex);
    memset(t, 0, sizeof(*t));
}

void ts_chain_destroy(ts_chain* c) {
    int i;
    if (c == NULL) return;
    for (i = 0; i < TS_MAX_PASSES; i++) {
        if (c->passes[i].program) glDeleteProgram(c->passes[i].program);
        target_free(&c->targets[i]);
    }
    for (i = 0; i < TS_MAX_HISTORY; i++) target_free(&c->history[i]);
    target_free(&c->original);
    if (c->copy_prog) glDeleteProgram(c->copy_prog);
    for (i = 0; i < c->m.lut_count; i++)
        if (c->luts[i]) glDeleteTextures(1, &c->luts[i]);
    free(c);
}

void ts_chain_forget(ts_chain* c) { free(c); }

const ts_manifest* ts_chain_manifest(const ts_chain* c) { return &c->m; }

const char* ts_chain_note(const ts_chain* c) { return c ? c->note : ""; }

static void note(ts_chain* c, const char* what, int pass) {
    if (c->note[0]) return; /* the first reason is enough */
    snprintf(c->note, sizeof(c->note), "pass %d: %s", pass, what);
}

static int alloc_tex(ts_chain* c, GLuint tex, GLuint fbo, int w, int h, ts_format want, int pass) {
    ts_format fmt = want;
    for (;;) {
        GLenum status;
        glBindTexture(GL_TEXTURE_2D, tex);
        if (fmt == TS_FMT_RGBA16F && c->caps.float_targets)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
        else if (fmt == TS_FMT_SRGB8 && c->caps.srgb_targets)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        else {
            if (fmt != TS_FMT_RGBA8) note(c, fmt == TS_FMT_RGBA16F ? "no float target, RGBA8 used" : "no sRGB target, RGBA8 used", pass);
            fmt = TS_FMT_RGBA8;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status == GL_FRAMEBUFFER_COMPLETE) return 1;
        if (fmt == TS_FMT_RGBA8) return 0;
        note(c, "target format refused, RGBA8 used", pass);
        fmt = TS_FMT_RGBA8;
    }
}

static int target_make(ts_chain* c, target* t, int w, int h, int two, ts_format fmt, int pass) {
    int n, i;
    if (t->made && t->w == w && t->h == h && t->two == two && t->format == fmt) return 1;
    target_free(t);
    n = two ? 2 : 1;
    glGenTextures(n, t->tex);
    glGenFramebuffers(n, t->fbo);
    t->made = 1;
    t->two = two;
    t->w = w;
    t->h = h;
    t->format = fmt;
    t->cur = 0;
    for (i = 0; i < n; i++) {
        if (!alloc_tex(c, t->tex[i], t->fbo[i], w, h, fmt, pass)) {
            target_free(t);
            return 0;
        }
        /* Start black, so a first-frame feedback or history read is defined. */
        glViewport(0, 0, w, h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    return 1;
}

/* ---- Running ---------------------------------------------------------------------------------- */

static const GLfloat kTriangle[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};

static void set_wrap_filter(const ts_chain* c, const ts_pass* p, int is_our_tex) {
    GLint wrap = GL_CLAMP_TO_EDGE;
    GLint min_filter = p->filter_linear ? GL_LINEAR : GL_NEAREST;
    if (c->caps.gles_major >= 3) { /* NPOT REPEAT and MIRROR need ES 3 */
        if (p->wrap == TS_WRAP_REPEAT) wrap = GL_REPEAT;
        else if (p->wrap == TS_WRAP_MIRROR) wrap = GL_MIRRORED_REPEAT;
        else if (p->wrap == TS_WRAP_BORDER && c->caps.border_clamp) wrap = TS_GL_CLAMP_TO_BORDER;
        if (p->mipmap && is_our_tex) {
            glGenerateMipmap(GL_TEXTURE_2D);
            min_filter = p->filter_linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
        }
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, p->filter_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

static void set_size4(GLint loc, int w, int h) {
    glUniform4f(loc, (float)w, (float)h, w > 0 ? 1.0f / (float)w : 0.0f, h > 0 ? 1.0f / (float)h : 0.0f);
}

static void set_mat3(GLint loc, ts_affine a) {
    float m[9];
    ts_affine_to_mat3(a, m);
    glUniformMatrix3fv(loc, 1, GL_FALSE, m);
}

static void set_count(const uni_slot* s, uint32_t v) {
    if (s->type == GL_FLOAT) glUniform1f(s->loc, (float)v);
    else if (s->type == GL_UNSIGNED_INT) glUniform1ui(s->loc, v);
    else glUniform1i(s->loc, (GLint)v);
}

typedef struct {
    int lw, lh;            /* logical viewport (output) */
    int ow, oh;            /* logical original */
    GLuint original_tex;   /* what Original samples: the game texture, or its logical copy */
    int original_is_game;  /* original_tex is the game's (rotated) texture */
    ts_affine original_xform; /* uOriginalFromLogical */
    ts_affine logical_to_panel; /* uLogicalToPanel: logical pixels to the final target's panel pixels */
    ts_affine logical_from_panel; /* uLogicalFromPanel, its inverse */
    int pw, ph;               /* uPanelSize: the final target, in panel orientation */
    float scan_angle_deg;     /* uScanAngleDeg */
    ts_size sizes[TS_MAX_PASSES];
    ts_crop_uniforms crop;
    int have_crop;
} run_ctx;

/* The texture for an input of pass p, and its size. */
static GLuint input_tex(const ts_chain* c, const run_ctx* r, int p, int kind, int index, int* w, int* h,
                        int* ours) {
    *ours = 1;
    switch (kind) {
        case S_ORIGINAL:
            *w = r->ow;
            *h = r->oh;
            *ours = !r->original_is_game;
            return r->original_tex;
        case S_SOURCE:
            if (p == 0) {
                *w = r->ow;
                *h = r->oh;
                *ours = !r->original_is_game;
                return r->original_tex;
            }
            *w = c->targets[p - 1].w;
            *h = c->targets[p - 1].h;
            return c->targets[p - 1].tex[c->targets[p - 1].cur];
        case S_PASS_OUTPUT:
            *w = c->targets[index].w;
            *h = c->targets[index].h;
            return c->targets[index].tex[c->targets[index].cur];
        case S_PASS_FEEDBACK: {
            const target* t = &c->targets[index];
            *w = t->w;
            *h = t->h;
            return t->tex[t->two ? 1 - t->cur : t->cur];
        }
        case S_HISTORY:
            if (index == 0 || c->m.history == 0 || index > c->history_filled) {
                *w = r->ow;
                *h = r->oh;
                *ours = !r->original_is_game;
                return r->original_tex;
            } else {
                int slot = (c->history_head - (index - 1) + c->m.history) % c->m.history;
                *w = c->history[slot].w;
                *h = c->history[slot].h;
                return c->history[slot].tex[0];
            }
        case S_LUT:
            *w = c->m.luts[index].width;
            *h = c->m.luts[index].height;
            return c->luts[index];
        default:
            *w = *h = 0;
            return 0;
    }
}

static void draw_pass(ts_chain* c, const run_ctx* r, const ts_frame* f, int p, GLuint fbo, int tw, int th,
                      ts_affine target_to_logical) {
    const pass_prog* pp = &c->passes[p];
    const ts_pass* pass = &c->m.passes[p];
    GLfloat texcoord[6];
    int i;
    for (i = 0; i < 3; i++) {
        const float px = (kTriangle[i * 2] * 0.5f + 0.5f) * (float)tw;
        const float py = (kTriangle[i * 2 + 1] * 0.5f + 0.5f) * (float)th;
        const ts_vec2 l = ts_affine_apply(target_to_logical, px, py);
        texcoord[i * 2] = l.x / (float)r->lw;
        texcoord[i * 2 + 1] = l.y / (float)r->lh;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, tw, th);
    glUseProgram(pp->program);
    for (i = 0; i < pp->slot_count; i++) {
        const uni_slot* s = &pp->slots[i];
        int w = 0, h = 0, ours = 1;
        switch (s->kind) {
            case U_TARGET_TO_LOGICAL: set_mat3(s->loc, target_to_logical); break;
            case U_ORIGINAL_FROM_LOGICAL: set_mat3(s->loc, r->original_xform); break;
            case U_LOGICAL_SIZE: glUniform2f(s->loc, (float)r->lw, (float)r->lh); break;
            case U_TARGET_SIZE: glUniform2f(s->loc, (float)tw, (float)th); break;
            case U_FRAME_COUNT_F: glUniform1f(s->loc, (float)ts_pass_frame_count(pass, f->frame_count)); break;
            case U_DST:
                if (r->have_crop) glUniform4f(s->loc, r->crop.dst[0], r->crop.dst[1], r->crop.dst[2], r->crop.dst[3]);
                break;
            case U_DISPLAY_TO_TEXEL:
                if (r->have_crop) set_mat3(s->loc, r->crop.display_to_texel);
                break;
            case U_SCALE:
                if (r->have_crop) glUniform2f(s->loc, r->crop.scale[0], r->crop.scale[1]);
                break;
            case U_TEX_CLAMP:
                if (r->have_crop)
                    glUniform4f(s->loc, r->crop.tex_clamp[0], r->crop.tex_clamp[1], r->crop.tex_clamp[2],
                                r->crop.tex_clamp[3]);
                break;
            case U_LOGICAL_TO_PANEL: set_mat3(s->loc, r->logical_to_panel); break;
            case U_LOGICAL_FROM_PANEL: set_mat3(s->loc, r->logical_from_panel); break;
            case U_ORIGINAL_FROM_PANEL: set_mat3(s->loc, ts_affine_mul(r->original_xform, r->logical_from_panel)); break;
            case U_PANEL_SIZE: glUniform2f(s->loc, (float)r->pw, (float)r->ph); break;
            case U_SCAN_ANGLE_DEG: glUniform1f(s->loc, r->scan_angle_deg); break;
            case U_PARAM:
                glUniform1f(s->loc, f->param_values ? f->param_values[s->index] : c->m.params[s->index].def);
                break;
            case U_MVP: {
                static const GLfloat kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                glUniformMatrix4fv(s->loc, 1, GL_FALSE, kIdentity);
                break;
            }
            case U_OUTPUT_SIZE: set_size4(s->loc, r->sizes[p].width, r->sizes[p].height); break;
            case U_SOURCE_SIZE:
                if (p == 0) set_size4(s->loc, r->ow, r->oh);
                else set_size4(s->loc, r->sizes[p - 1].width, r->sizes[p - 1].height);
                break;
            case U_ORIGINAL_SIZE: set_size4(s->loc, r->ow, r->oh); break;
            case U_FINAL_VIEWPORT_SIZE: set_size4(s->loc, r->lw, r->lh); break;
            case U_PASS_OUTPUT_SIZE:
            case U_PASS_FEEDBACK_SIZE: set_size4(s->loc, r->sizes[s->index].width, r->sizes[s->index].height); break;
            case U_HISTORY_SIZE: set_size4(s->loc, r->ow, r->oh); break;
            case U_LUT_SIZE: set_size4(s->loc, c->m.luts[s->index].width, c->m.luts[s->index].height); break;
            case U_FRAME_COUNT: set_count(s, ts_pass_frame_count(pass, f->frame_count)); break;
            case U_FRAME_DIRECTION: set_count(s, 1); break;
            case U_ROTATION: set_count(s, 0); break;
            default: { /* samplers */
                GLuint tex = input_tex(c, r, p, s->kind, s->index, &w, &h, &ours);
                glActiveTexture(GL_TEXTURE0 + (GLenum)s->unit);
                glBindTexture(GL_TEXTURE_2D, tex);
                if (s->kind == S_LUT) {
                    ts_pass lut_pass;
                    memset(&lut_pass, 0, sizeof(lut_pass));
                    lut_pass.filter_linear = c->m.luts[s->index].filter_linear;
                    lut_pass.wrap = c->m.luts[s->index].wrap;
                    set_wrap_filter(c, &lut_pass, 0);
                    if (c->m.luts[s->index].mipmap && c->caps.gles_major >= 3)
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                                        lut_pass.filter_linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
                } else {
                    set_wrap_filter(c, pass, ours);
                }
                break;
            }
        }
    }
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTriangle);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, texcoord);
    glEnableVertexAttribArray(1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(0);
    glActiveTexture(GL_TEXTURE0);
}

static void copy_pass(ts_chain* c, GLuint src_tex, ts_affine sample_from_logical, GLuint fbo, int tw, int th,
                      ts_affine target_to_logical) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, tw, th);
    glUseProgram(c->copy_prog);
    set_mat3(c->copy_target_to_logical, target_to_logical);
    glUniform2f(c->copy_target_size, (float)tw, (float)th);
    set_mat3(c->copy_sample_from_logical, sample_from_logical);
    glUniform1i(c->copy_tex, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTriangle);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
}

static int is_viewport_one(const ts_scale_axis* a) {
    return a->type == TS_SCALE_VIEWPORT && a->factor_param < 0 && a->factor == 1.0f;
}

static void clear_target(const ts_frame* f) {
    glBindFramebuffer(GL_FRAMEBUFFER, f->target_fbo);
    glViewport(0, 0, f->target_w, f->target_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

ts_run_result ts_chain_run(ts_chain* c, const ts_frame* f) {
    run_ctx r;
    const int last = c->m.pass_count - 1;
    int direct_final;
    int i;
    const int max_dim = c->caps.max_texture_size;

    memset(&r, 0, sizeof(r));
    ts_logical_size(f->rotation, f->target_w, f->target_h, &r.lw, &r.lh);
    ts_logical_size(f->rotation, f->source_w, f->source_h, &r.ow, &r.oh);
    if (r.lw <= 0 || r.lh <= 0 || r.ow <= 0 || r.oh <= 0) return TS_RUN_NOTHING;
    /* Panel space, where the GammaOS built-ins compute as Android's renderengine filters do: they
     * run on the composed frame in the framebuffer's own orientation (global-shaders.md 4.1). CRT
     * Simple turns its scanlines by SkiaRenderEngine's defaultScanAngleDeg, 90 when the display is
     * turned a quarter, else 0. */
    r.pw = f->target_w;
    r.ph = f->target_h;
    r.logical_to_panel = ts_logical_to_panel(f->rotation, r.lw, r.lh);
    if (!ts_affine_invert(r.logical_to_panel, &r.logical_from_panel)) r.logical_from_panel = ts_affine_identity();
    r.scan_angle_deg = (f->rotation % 180) == 90 ? 90.0f : 0.0f;

    {
        ts_size original, viewport;
        original.width = r.ow;
        original.height = r.oh;
        viewport.width = r.lw;
        viewport.height = r.lh;
        if (!ts_pass_sizes(&c->m, original, viewport, f->param_values, max_dim, f->budget_px, r.sizes))
            return TS_RUN_BUDGET;
    }
    if (f->crop >= 0) {
        r.have_crop = ts_crop_uniforms_make((ts_crop)f->crop, f->crop_size, (float)r.ow, (float)r.oh, (float)r.lw,
                                            (float)r.lh, &r.crop);
        if (!r.have_crop) {
            clear_target(f);
            return TS_RUN_NOTHING;
        }
    }

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (c->caps.gles_major >= 3) glBindVertexArray(0);

    /* Original: the game texture itself (built-ins sample it through uOriginalFromLogical), or its
     * copy in logical orientation for chains that sample Original or history by TexCoord. */
    r.original_xform = ts_logical_to_source_uv(f->rotation, f->source_w, f->source_h);
    if (f->source_y_up) { /* t = 0 is the scanout's bottom row: flip v */
        ts_affine flip;
        flip.m[0] = 1.0f;
        flip.m[1] = 0.0f;
        flip.m[2] = 0.0f;
        flip.m[3] = 0.0f;
        flip.m[4] = -1.0f;
        flip.m[5] = 1.0f;
        r.original_xform = ts_affine_mul(flip, r.original_xform);
    }
    r.original_tex = f->source_tex;
    r.original_is_game = 1;
    /* A y-up source (S2's copy of framebuffer 0) is not in logical orientation even at rotation 0:
     * a chain sampling it by TexCoord would read it upside down, so the flip goes into the copy. */
    if (c->needs_logical_original && (f->rotation != 0 || f->source_y_up || c->m.history > 0)) {
        if (!target_make(c, &c->original, r.ow, r.oh, 0, TS_FMT_RGBA8, -1)) return TS_RUN_GL_ERROR;
        copy_pass(c, f->source_tex, r.original_xform, c->original.fbo[0], r.ow, r.oh,
                  ts_target_to_logical_intermediate(r.ow, r.oh, r.ow, r.oh));
        r.original_tex = c->original.tex[0];
        r.original_is_game = 0;
        r.original_xform = ts_affine_scale(1.0f / (float)r.ow, 1.0f / (float)r.oh);
    }

    /* The last pass draws straight into the screen only when it is viewport:1 on both axes: a source
     * or absolute scaled last pass (RetroArch stretches it to the viewport) renders at its own size
     * into its target, so its OutputSize is the size it really draws at, then the rotated copy. */
    direct_final = !(c->m.passes[last].final_logical || c->m.fragcoord_last || c->feedback_read[last]) &&
                   is_viewport_one(&c->m.passes[last].sx) && is_viewport_one(&c->m.passes[last].sy);
    for (i = 0; i <= last; i++) {
        target* t = &c->targets[i];
        const int to_screen = (i == last) && direct_final;
        if (to_screen) {
            draw_pass(c, &r, f, i, f->target_fbo, f->target_w, f->target_h,
                      ts_target_to_logical_final(f->rotation, f->target_w, f->target_h, f->target_y_up));
            continue;
        }
        if (!target_make(c, t, r.sizes[i].width, r.sizes[i].height, c->feedback_read[i], c->m.passes[i].format, i))
            return TS_RUN_GL_ERROR;
        if (t->two && f->advance) t->cur = 1 - t->cur;
        draw_pass(c, &r, f, i, t->fbo[t->cur], t->w, t->h,
                  ts_target_to_logical_intermediate(t->w, t->h, r.lw, r.lh));
    }
    if (!direct_final) {
        const target* t = &c->targets[last];
        copy_pass(c, t->tex[t->cur], ts_affine_scale(1.0f / (float)r.lw, 1.0f / (float)r.lh), f->target_fbo,
                  f->target_w, f->target_h,
                  ts_target_to_logical_final(f->rotation, f->target_w, f->target_h, f->target_y_up));
    }

    /* History advances after the frame: the current Original becomes OriginalHistory1. */
    if (c->m.history > 0 && f->advance) {
        int slot = (c->history_head + 1) % c->m.history;
        if (target_make(c, &c->history[slot], r.ow, r.oh, 0, TS_FMT_RGBA8, -1)) {
            copy_pass(c, r.original_tex, ts_affine_scale(1.0f / (float)r.ow, 1.0f / (float)r.oh),
                      c->history[slot].fbo[0], r.ow, r.oh, ts_target_to_logical_intermediate(r.ow, r.oh, r.ow, r.oh));
            c->history_head = slot;
            if (c->history_filled < c->m.history) c->history_filled++;
        }
    }
    glUseProgram(0);
    return glGetError() == GL_NO_ERROR ? TS_RUN_OK : TS_RUN_GL_ERROR;
}
