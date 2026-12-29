/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The shared GL runner (ShadeGlRunner.h; slang-global-shaders.md 5.6, 7.1). Moved from
 * libthimsy-shade's src/gl/runner.c (W26, format 1) and extended to bundle format 2: the bind table,
 * the bare preamble, geometry quad01, the formats and their fallbacks, border wrap, the original scale
 * type and the format-2 limits. Every rule that is not a GL call is the shared planner's
 * (ShadeChainPlan.h).
 *
 * Written against GLES 2.0 with GLES 3.0 calls behind the context's version. Vertex data is a
 * client-side array with no buffer bound, which both versions allow with vertex array object 0, so the
 * runner owns no buffer and no vertex array.
 */
#include "ShadeGlRunner.h"

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GL_CLAMP_TO_BORDER (ES 3.2; GL_CLAMP_TO_BORDER_EXT and _OES have the same value). */
#define SGR_GL_CLAMP_TO_BORDER 0x812D

/* Android's test overlay: SkColorSetARGB(255, 128, 128, 128) with kMultiply. */
#define SGR_TEST_OVERLAY_MUL (128.0f / 255.0f)

/* ---- Caps ------------------------------------------------------------------------------------- */

static int sgr_has_ext_(const char* exts, const char* name) {
    const size_t n = strlen(name);
    const char* p = exts;
    if (exts == NULL) return 0;
    while ((p = strstr(p, name)) != NULL) {
        if ((p == exts || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return 1;
        p += n;
    }
    return 0;
}

void sgr_caps_query(scp_caps* caps) {
    const char* version = (const char*)glGetString(GL_VERSION);
    const char* exts = (const char*)glGetString(GL_EXTENSIONS);
    GLint max_tex = 0;
    memset(caps, 0, sizeof(*caps));
    caps->gles_major = 2;
    if (version == NULL || sscanf(version, "OpenGL ES %d.%d", &caps->gles_major, &caps->gles_minor) != 2) {
        caps->gles_major = 2;
        caps->gles_minor = 0;
    }
    if (caps->gles_major >= 3) {
        caps->half_float_targets =
            sgr_has_ext_(exts, "GL_EXT_color_buffer_half_float") || sgr_has_ext_(exts, "GL_EXT_color_buffer_float");
        caps->float_targets = sgr_has_ext_(exts, "GL_EXT_color_buffer_float");
        caps->srgb_targets = 1;
    }
    caps->float_linear = sgr_has_ext_(exts, "GL_OES_texture_float_linear");
    caps->border_clamp = (caps->gles_major > 3 || (caps->gles_major == 3 && caps->gles_minor >= 2)) ||
                         sgr_has_ext_(exts, "GL_EXT_texture_border_clamp") ||
                         sgr_has_ext_(exts, "GL_OES_texture_border_clamp");
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    caps->max_texture_size = max_tex > 0 ? (int)max_tex : 2048;
}

/* ---- Errors ----------------------------------------------------------------------------------- */

/* Reads away what glGetError still holds, for the paths that have dealt with it: left there, it would
 * convict the next frame, or whatever else runs in this context. A lost context reports errors for
 * ever, so the loop ends. Never on the path of a frame that drew. */
static void sgr_drain_errors_(void) {
    int i;
    for (i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
    }
}

/* The end of a frame: the one check it makes. */
static sgr_run_result sgr_result_(void) {
    if (glGetError() == GL_NO_ERROR) return SGR_RUN_OK;
    sgr_drain_errors_();
    return SGR_RUN_GL_ERROR;
}

/* ---- Formats ---------------------------------------------------------------------------------- */

typedef struct {
    GLenum internal, format, type;
} sgr_glfmt_;

/* The GL triple of a target format (4.5.3). ES 2 has only unsized RGBA. */
static sgr_glfmt_ sgr_glfmt(sb_format f, int es3) {
    sgr_glfmt_ g;
    g.internal = GL_RGBA8;
    g.format = GL_RGBA;
    g.type = GL_UNSIGNED_BYTE;
    if (!es3) {
        g.internal = GL_RGBA;
        return g;
    }
    switch (f) {
        case SB_FMT_RGBA16F: g.internal = GL_RGBA16F; g.type = GL_HALF_FLOAT; break;
        case SB_FMT_SRGB8: g.internal = GL_SRGB8_ALPHA8; break;
        case SB_FMT_RGBA32F: g.internal = GL_RGBA32F; g.type = GL_FLOAT; break;
        case SB_FMT_RGB10A2: g.internal = GL_RGB10_A2; g.type = GL_UNSIGNED_INT_2_10_10_10_REV; break;
        case SB_FMT_R8: g.internal = GL_R8; g.format = GL_RED; break;
        case SB_FMT_RG8: g.internal = GL_RG8; g.format = GL_RG; break;
        case SB_FMT_R16F: g.internal = GL_R16F; g.format = GL_RED; g.type = GL_HALF_FLOAT; break;
        case SB_FMT_RG16F: g.internal = GL_RG16F; g.format = GL_RG; g.type = GL_HALF_FLOAT; break;
        case SB_FMT_R32F: g.internal = GL_R32F; g.format = GL_RED; g.type = GL_FLOAT; break;
        case SB_FMT_RG32F: g.internal = GL_RG32F; g.format = GL_RG; g.type = GL_FLOAT; break;
        case SB_FMT_R8UI: g.internal = GL_R8UI; g.format = GL_RED_INTEGER; break;
        case SB_FMT_R8I: g.internal = GL_R8I; g.format = GL_RED_INTEGER; g.type = GL_BYTE; break;
        case SB_FMT_RG8UI: g.internal = GL_RG8UI; g.format = GL_RG_INTEGER; break;
        case SB_FMT_RG8I: g.internal = GL_RG8I; g.format = GL_RG_INTEGER; g.type = GL_BYTE; break;
        case SB_FMT_RGBA8UI: g.internal = GL_RGBA8UI; g.format = GL_RGBA_INTEGER; break;
        case SB_FMT_RGBA8I: g.internal = GL_RGBA8I; g.format = GL_RGBA_INTEGER; g.type = GL_BYTE; break;
        case SB_FMT_R16UI: g.internal = GL_R16UI; g.format = GL_RED_INTEGER; g.type = GL_UNSIGNED_SHORT; break;
        case SB_FMT_R16I: g.internal = GL_R16I; g.format = GL_RED_INTEGER; g.type = GL_SHORT; break;
        case SB_FMT_RG16UI: g.internal = GL_RG16UI; g.format = GL_RG_INTEGER; g.type = GL_UNSIGNED_SHORT; break;
        case SB_FMT_RG16I: g.internal = GL_RG16I; g.format = GL_RG_INTEGER; g.type = GL_SHORT; break;
        case SB_FMT_RGBA16UI: g.internal = GL_RGBA16UI; g.format = GL_RGBA_INTEGER; g.type = GL_UNSIGNED_SHORT; break;
        case SB_FMT_RGBA16I: g.internal = GL_RGBA16I; g.format = GL_RGBA_INTEGER; g.type = GL_SHORT; break;
        case SB_FMT_R32UI: g.internal = GL_R32UI; g.format = GL_RED_INTEGER; g.type = GL_UNSIGNED_INT; break;
        case SB_FMT_R32I: g.internal = GL_R32I; g.format = GL_RED_INTEGER; g.type = GL_INT; break;
        case SB_FMT_RG32UI: g.internal = GL_RG32UI; g.format = GL_RG_INTEGER; g.type = GL_UNSIGNED_INT; break;
        case SB_FMT_RG32I: g.internal = GL_RG32I; g.format = GL_RG_INTEGER; g.type = GL_INT; break;
        case SB_FMT_RGBA32UI: g.internal = GL_RGBA32UI; g.format = GL_RGBA_INTEGER; g.type = GL_UNSIGNED_INT; break;
        case SB_FMT_RGBA32I: g.internal = GL_RGBA32I; g.format = GL_RGBA_INTEGER; g.type = GL_INT; break;
        case SB_FMT_RGBA8:
        default: break;
    }
    return g;
}

/* ---- Programs --------------------------------------------------------------------------------- */

/* Format 1's uniforms, found by name (the order of the old runner's list). */
enum {
    U_TARGET_TO_LOGICAL = 0,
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
    S_LUT,
    F1_KIND_END
};

/* Format 2's slots: F2_BASE + sb_bind_kind. */
#define F2_BASE 100

/* The inputs a sampler reads, for either format. */
typedef enum { IN_NONE = 0, IN_ORIGINAL, IN_SOURCE, IN_PASS_OUTPUT, IN_PASS_FEEDBACK, IN_HISTORY, IN_LUT } sgr_in_;

typedef struct {
    GLint loc;
    GLenum type;
    int kind;  /* a format-1 enum value, or F2_BASE + sb_bind_kind */
    int index; /* pass, history, param or LUT index */
    int unit;  /* samplers: the texture unit set at link; -1 for values */
    int vec2;  /* a legacy size the bind table marks vec2, or a vec2 uniform */
} sgr_slot_;

typedef struct {
    GLuint program;
    sgr_slot_* slots;
    int slot_count;
    int has_original_xform; /* format 1: declares uOriginalFromLogical, samples the picture itself */
    int reads_original;     /* samples Original (or Source in pass 0) or history by TexCoord */
    GLint loc_pos, loc_tex, loc_color;
} sgr_prog_;

typedef struct {
    GLuint tex[2];
    GLuint fbo[2];
    int cur; /* [cur] is the latest output; [1 - cur] the one before (PassFeedback) */
    int w, h;
    int two;
    sb_format format;
    int made;
    unsigned char mips[2]; /* tex[i]'s smaller levels are of the picture it holds */
} sgr_target_;

struct sgr_chain {
    const sb_manifest* m;
    scp_caps caps;
    scp_load load;
    sgr_prog_ passes[SB_MAX_PASSES];
    unsigned char feedback_read[SB_MAX_PASSES];
    GLuint copy_prog;
    GLint copy_target_to_logical, copy_target_size, copy_sample_from_logical, copy_tex, copy_mul, copy_pos;
    GLuint luts[SB_MAX_LUTS];
    sgr_target_ targets[SB_MAX_PASSES];
    sgr_target_ original; /* Original in logical orientation, when a pass needs it, or the canvas */
    sgr_target_ history[SB_MAX_HISTORY + 1]; /* the ring: history + 1 slots (ShadeChainPlan.h) */
    scp_history hist;
    scp_timing timing;
    int needs_logical_original;
    long long last_bytes;
};

/* The copy: a texture through a map from logical pixels, times uMul (1, or the test overlay's grey). */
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
    "uniform vec4 uMul;\n"
    "TS_VARY vec2 vLogical;\n"
    "void main() {\n"
    "    TS_FRAG_COLOR = TS_TEX(uTex, (uSampleFromLogical * vec3(vLogical, 1.0)).xy) * uMul;\n"
    "}\n"
    "#endif\n";

static const char* sgr_version_line_(int version) {
    return version == 310 ? "#version 310 es\n" : version == 300 ? "#version 300 es\n" : "#version 100\n";
}

/* Format 1's preamble: the version, the stage, a default precision and the TS_* names. */
static void sgr_preamble_f1_(char* out, size_t cap, int version, int fragment) {
    const char* ver = sgr_version_line_(version);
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

/* Format 2's bare preamble (4.5.1 step 5): the version, the stage's define and #line 1. */
static void sgr_preamble_bare_(char* out, size_t cap, int version, int fragment) {
    snprintf(out, cap, "%s#define %s 1\n#line 1\n", sgr_version_line_(version), fragment ? "FRAGMENT" : "VERTEX");
}

static void sgr_dump_stage_(const char* dir, int pass, const char* stage, const char* pre, const char* src) {
    char path[1024];
    FILE* f;
    if (dir == NULL || pass < 0) return;
    if (snprintf(path, sizeof(path), "%s/pass%d.%s.glsl", dir, pass, stage) >= (int)sizeof(path)) return;
    f = fopen(path, "w");
    if (f == NULL) return;
    fputs(pre, f);
    fputs(src, f);
    fclose(f);
}

static GLuint sgr_compile_stage_(GLenum stage, int version, int bare, const char* src, char* err, size_t err_len,
                                 const char* debug_dir, int pass) {
    char pre[512];
    const GLchar* parts[2];
    GLuint sh;
    GLint ok = 0;
    if (bare) sgr_preamble_bare_(pre, sizeof(pre), version, stage == GL_FRAGMENT_SHADER);
    else sgr_preamble_f1_(pre, sizeof(pre), version, stage == GL_FRAGMENT_SHADER);
    sgr_dump_stage_(debug_dir, pass, stage == GL_FRAGMENT_SHADER ? "frag" : "vert", pre, src);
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
        glGetShaderInfoLog(sh, (GLsizei)sizeof(log), NULL, log);
        snprintf(err, err_len, "pass %d %s: %s", pass, stage == GL_FRAGMENT_SHADER ? "fragment" : "vertex", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint sgr_link_(int version, int bare, const char* src, char* err, size_t err_len, const char* debug_dir,
                        int pass) {
    GLuint vs, fs, prog;
    GLint ok = 0, attribs = 0;
    vs = sgr_compile_stage_(GL_VERTEX_SHADER, version, bare, src, err, err_len, debug_dir, pass);
    if (vs == 0) return 0;
    fs = sgr_compile_stage_(GL_FRAGMENT_SHADER, version, bare, src, err, err_len, debug_dir, pass);
    if (fs == 0) {
        glDeleteShader(vs);
        return 0;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    /* Before linking, so both spellings land at the same locations; a name the source does not
     * declare is ignored, and a layout(location) in the source wins. The draw reads the locations
     * back after the link (sgr_attribs_). */
    glBindAttribLocation(prog, 0, "aPosition");
    glBindAttribLocation(prog, 0, "Position");
    glBindAttribLocation(prog, 1, "TexCoord");
    /* COLOR is a constant (sgr_attribs_), and an array enabled at its location would win over it. So it
     * goes to the last location, which a game whose context this runs in (path S2) hardly uses: the
     * linker's own choice is the next free one, 2, where games keep an array of theirs. */
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &attribs);
    if (attribs > 2) glBindAttribLocation(prog, (GLuint)attribs - 1, "COLOR");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetProgramInfoLog(prog, (GLsizei)sizeof(log), NULL, log);
        snprintf(err, err_len, "pass %d link: %s", pass, log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static void sgr_attribs_(sgr_prog_* pp) {
    pp->loc_pos = glGetAttribLocation(pp->program, "Position");
    if (pp->loc_pos < 0) pp->loc_pos = glGetAttribLocation(pp->program, "aPosition");
    pp->loc_tex = glGetAttribLocation(pp->program, "TexCoord");
    pp->loc_color = glGetAttribLocation(pp->program, "COLOR"); /* .glslp's vertex colour: a constant white */
}

/* "Name<digits>" with a whole-number suffix: its value, else -1. */
static int sgr_suffix_index_(const char* name, const char* prefix) {
    const size_t n = strlen(prefix);
    const char* p;
    long v = 0;
    if (strncmp(name, prefix, n) != 0 || name[n] == '\0') return -1;
    for (p = name + n; *p; p++) {
        if (*p < '0' || *p > '9' || v > 1000) return -1;
        v = v * 10 + (*p - '0');
    }
    return v > 1000 ? -1 : (int)v;
}

/* Format 1: which input or value a uniform name is; 0 for a name the runner ignores. */
static int sgr_classify_f1_(const sb_manifest* m, const char* name, int* kind, int* index) {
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
    size_t i;
    int k;
    *index = 0;
    for (i = 0; i < sizeof(kExact) / sizeof(kExact[0]); i++) {
        if (strcmp(name, kExact[i].name) == 0) {
            *kind = kExact[i].kind;
            return 1;
        }
    }
    if ((k = sgr_suffix_index_(name, "PassOutputSize")) >= 0) { *kind = U_PASS_OUTPUT_SIZE; *index = k; return k < m->pass_count; }
    if ((k = sgr_suffix_index_(name, "PassFeedbackSize")) >= 0) { *kind = U_PASS_FEEDBACK_SIZE; *index = k; return k < m->pass_count; }
    if ((k = sgr_suffix_index_(name, "OriginalHistorySize")) >= 0) { *kind = U_HISTORY_SIZE; *index = k; return k <= SB_MAX_HISTORY; }
    if ((k = sgr_suffix_index_(name, "PassOutput")) >= 0) { *kind = S_PASS_OUTPUT; *index = k; return k < m->pass_count; }
    if ((k = sgr_suffix_index_(name, "PassFeedback")) >= 0) { *kind = S_PASS_FEEDBACK; *index = k; return k < m->pass_count; }
    if ((k = sgr_suffix_index_(name, "OriginalHistory")) >= 0) { *kind = S_HISTORY; *index = k; return k <= SB_MAX_HISTORY; }
    if ((k = sb_manifest_param(m, name)) >= 0) { *kind = U_PARAM; *index = k; return 1; }
    for (k = 0; k < m->lut_count; k++) {
        const size_t ln = strlen(m->luts[k].name);
        if (strcmp(name, m->luts[k].name) == 0) { *kind = S_LUT; *index = k; return 1; }
        if (strncmp(name, m->luts[k].name, ln) == 0 && strcmp(name + ln, "Size") == 0) { *kind = U_LUT_SIZE; *index = k; return 1; }
    }
    for (k = 0; k < m->pass_count; k++) {
        const char* a = m->passes[k].alias;
        const size_t an = strlen(a);
        if (an == 0) continue;
        if (strcmp(name, a) == 0) { *kind = S_PASS_OUTPUT; *index = k; return 1; }
        if (strncmp(name, a, an) != 0) continue;
        if (strcmp(name + an, "Feedback") == 0) { *kind = S_PASS_FEEDBACK; *index = k; return 1; }
        if (strcmp(name + an, "Size") == 0) { *kind = U_PASS_OUTPUT_SIZE; *index = k; return 1; }
        if (strcmp(name + an, "FeedbackSize") == 0) { *kind = U_PASS_FEEDBACK_SIZE; *index = k; return 1; }
    }
    return 0;
}

static int sgr_is_sampler_(int kind) {
    if (kind >= F2_BASE) return sb_bind_kind_rows()[kind - F2_BASE].sampler;
    return kind >= S_ORIGINAL && kind < F1_KIND_END;
}

/* Which input a sampler slot reads, and its index. */
static sgr_in_ sgr_input_of_(int kind, int index, int* in_index) {
    *in_index = index;
    switch (kind) {
        case S_ORIGINAL:
        case F2_BASE + SB_BIND_ORIGINAL: return IN_ORIGINAL;
        case S_SOURCE:
        case F2_BASE + SB_BIND_SOURCE: return IN_SOURCE;
        case S_PASS_OUTPUT:
        case F2_BASE + SB_BIND_PASS_OUTPUT: return IN_PASS_OUTPUT;
        case S_PASS_FEEDBACK:
        case F2_BASE + SB_BIND_PASS_FEEDBACK: return IN_PASS_FEEDBACK;
        case S_HISTORY:
        case F2_BASE + SB_BIND_HISTORY: return IN_HISTORY;
        case S_LUT:
        case F2_BASE + SB_BIND_LUT: return IN_LUT;
        default: return IN_NONE;
    }
}

/* A member of a .slang pass's uniform or push block, by the names shaderc gives the blocks. */
static int sgr_is_block_member_(const char* name) {
    return strncmp(name, "TUV.", 4) == 0 || strncmp(name, "TUF.", 4) == 0 || strncmp(name, "TPV.", 4) == 0 ||
           strncmp(name, "TPF.", 4) == 0;
}

/* The active uniforms of pass p's program: format 1 by name, format 2 by the bind table. 0 with err
 * set for a format-2 uniform with no bind line, or a uniform block (shaderc emits plain uniforms). A
 * block member with no line is one the pass never reads: a driver may report every member of a block
 * once one of them is read, and shaderc names only those that are. It stays at the driver's default. */
static int sgr_reflect_(sgr_chain* c, int p, char* err, size_t err_len) {
    sgr_prog_* pp = &c->passes[p];
    const sb_manifest* m = c->m;
    GLint count = 0, i;
    int unit = 0;
    glGetProgramiv(pp->program, GL_ACTIVE_UNIFORMS, &count);
    pp->slots = (sgr_slot_*)calloc((size_t)(count > 0 ? count : 1), sizeof(sgr_slot_));
    if (pp->slots == NULL) {
        snprintf(err, err_len, "out of memory");
        return 0;
    }
    glUseProgram(pp->program);
    for (i = 0; i < count; i++) {
        char name[SB_NAME_MAX + 8];
        GLsizei len = 0;
        GLint size = 0;
        GLenum type = 0;
        char* br;
        int kind = 0, index = 0, vec2 = 0;
        sgr_slot_* s;
        glGetActiveUniform(pp->program, (GLuint)i, (GLsizei)sizeof(name), &len, &size, &type, name);
        name[sizeof(name) - 1] = '\0';
        if ((br = strstr(name, "[0]")) != NULL && br[3] == '\0') *br = '\0';
        if (m->format >= 2) {
            int b, found = -1;
            if (c->caps.gles_major >= 3) {
                GLuint ui = (GLuint)i;
                GLint block = -1;
                glGetActiveUniformsiv(pp->program, 1, &ui, GL_UNIFORM_BLOCK_INDEX, &block);
                if (block >= 0) {
                    snprintf(err, err_len, "pass %d: uniform block member %s (plain uniforms expected)", p, name);
                    glUseProgram(0);
                    return 0;
                }
            }
            for (b = 0; b < m->bind_count; b++) {
                if (m->binds[b].pass == p && strcmp(m->binds[b].name, name) == 0) {
                    found = b;
                    break;
                }
            }
            if (found < 0) {
                if (sgr_is_block_member_(name)) continue;
                snprintf(err, err_len, "pass %d: unbound uniform %s", p, name);
                glUseProgram(0);
                return 0;
            }
            {
                const sb_bind* bd = &m->binds[found];
                if (bd->kind == SB_BIND_UNSET) continue; /* a .glsl pass's unknown uniform: the driver's default */
                kind = F2_BASE + (int)bd->kind;
                vec2 = bd->vec2;
                switch (bd->kind) {
                    case SB_BIND_LUT:
                    case SB_BIND_LUT_SIZE: index = sb_manifest_lut(m, bd->ref); break;
                    case SB_BIND_PARAM: index = sb_manifest_param(m, bd->ref); break;
                    default: index = bd->index; break;
                }
                if (index < 0 && (bd->kind == SB_BIND_LUT || bd->kind == SB_BIND_LUT_SIZE || bd->kind == SB_BIND_PARAM)) {
                    snprintf(err, err_len, "pass %d: %s names nothing", p, name);
                    glUseProgram(0);
                    return 0;
                }
            }
        } else if (!sgr_classify_f1_(m, name, &kind, &index)) {
            continue;
        }
        if (type == GL_FLOAT_VEC2) vec2 = 1;
        s = &pp->slots[pp->slot_count++];
        s->loc = glGetUniformLocation(pp->program, name);
        s->type = type;
        s->kind = kind;
        s->index = index;
        s->unit = -1;
        s->vec2 = vec2;
        if (kind == U_ORIGINAL_FROM_LOGICAL || kind == U_ORIGINAL_FROM_PANEL) pp->has_original_xform = 1;
        {
            int in_index;
            const sgr_in_ in = sgr_input_of_(kind, index, &in_index);
            if (in == IN_ORIGINAL || in == IN_HISTORY || (in == IN_SOURCE && p == 0)) pp->reads_original = 1;
            if (in == IN_PASS_FEEDBACK && in_index >= 0 && in_index < SB_MAX_PASSES) c->feedback_read[in_index] = 1;
        }
        if (sgr_is_sampler_(kind)) {
            s->unit = unit++;
            glUniform1i(s->loc, s->unit);
        }
    }
    glUseProgram(0);
    return 1;
}

static void sgr_target_free_(sgr_target_* t) {
    if (!t->made) return;
    glDeleteFramebuffers(t->two ? 2 : 1, t->fbo);
    glDeleteTextures(t->two ? 2 : 1, t->tex);
    memset(t, 0, sizeof(*t));
}

static void sgr_free_targets_(sgr_chain* c) {
    int i;
    for (i = 0; i < SB_MAX_PASSES; i++) sgr_target_free_(&c->targets[i]);
    for (i = 0; i < SB_MAX_HISTORY + 1; i++) sgr_target_free_(&c->history[i]);
    sgr_target_free_(&c->original);
}

void sgr_chain_destroy(sgr_chain* c) {
    int i;
    if (c == NULL) return;
    for (i = 0; i < SB_MAX_PASSES; i++) {
        if (c->passes[i].program) glDeleteProgram(c->passes[i].program);
        free(c->passes[i].slots);
    }
    sgr_free_targets_(c);
    if (c->copy_prog) glDeleteProgram(c->copy_prog);
    for (i = 0; i < SB_MAX_LUTS; i++)
        if (c->luts[i]) glDeleteTextures(1, &c->luts[i]);
    free(c);
}

void sgr_chain_forget(sgr_chain* c) {
    int i;
    if (c == NULL) return;
    for (i = 0; i < SB_MAX_PASSES; i++) free(c->passes[i].slots);
    free(c);
}

const char* sgr_chain_note(const sgr_chain* c) { return c ? c->load.notes : ""; }

const scp_load* sgr_chain_load(const sgr_chain* c) { return &c->load; }

long long sgr_chain_bytes(const sgr_chain* c) { return c ? c->last_bytes : 0; }

void sgr_chain_reset(sgr_chain* c) {
    if (c == NULL) return;
    sgr_free_targets_(c);
    scp_history_init(&c->hist, c->m->history);
    scp_timing_init(&c->timing);
}

sgr_chain* sgr_chain_create(const sgr_input* in, const scp_caps* caps, const char* debug_dir, gs_status* status,
                            char* err, size_t err_len) {
    sgr_chain* c;
    const sb_manifest* m;
    int i;
    char local_err[8];
    gs_status local_status;
    if (status == NULL) status = &local_status;
    if (err == NULL || err_len == 0) {
        err = local_err;
        err_len = sizeof(local_err);
    }
    err[0] = '\0';
    *status = GS_STATUS_COMPILE_FAIL;
    if (in == NULL || in->m == NULL || caps == NULL) return NULL;
    m = in->m;
    c = (sgr_chain*)calloc(1, sizeof(*c));
    if (c == NULL) {
        snprintf(err, err_len, "out of memory");
        return NULL;
    }
    c->m = m;
    c->caps = *caps;
    if (!scp_plan_load(m, caps, &c->load)) {
        *status = c->load.status;
        snprintf(err, err_len, "%s", c->load.reason);
        free(c);
        return NULL;
    }
    scp_history_init(&c->hist, m->history);
    scp_timing_init(&c->timing);
    for (i = 0; i < m->pass_count; i++) {
        const scp_pass_load* pl = &c->load.passes[i];
        const char* src = in->sources ? in->sources[i * SGR_SOURCE_SLOTS + sgr_source_slot(pl->variant)] : NULL;
        if (src == NULL) {
            snprintf(err, err_len, "pass %d: no source for GLSL ES %d", i, pl->version);
            sgr_chain_destroy(c);
            return NULL;
        }
        c->passes[i].program = sgr_link_(pl->version, m->format >= 2, src, err, err_len, debug_dir, i);
        if (c->passes[i].program == 0 || !sgr_reflect_(c, i, err, err_len)) {
            sgr_chain_destroy(c);
            return NULL;
        }
        sgr_attribs_(&c->passes[i]);
        if (c->passes[i].reads_original && !c->passes[i].has_original_xform) c->needs_logical_original = 1;
        if (m->feedback[i]) c->feedback_read[i] = 1;
    }
    if (m->history > 0) c->needs_logical_original = 1;
    c->copy_prog = sgr_link_(caps->gles_major < 3 ? 100 : 300, 0, kCopySource, err, err_len, NULL, -1);
    if (c->copy_prog == 0) {
        sgr_chain_destroy(c);
        return NULL;
    }
    c->copy_target_to_logical = glGetUniformLocation(c->copy_prog, "uTargetToLogical");
    c->copy_target_size = glGetUniformLocation(c->copy_prog, "uTargetSize");
    c->copy_sample_from_logical = glGetUniformLocation(c->copy_prog, "uSampleFromLogical");
    c->copy_tex = glGetUniformLocation(c->copy_prog, "uTex");
    c->copy_mul = glGetUniformLocation(c->copy_prog, "uMul");
    c->copy_pos = glGetAttribLocation(c->copy_prog, "aPosition");
    if (m->lut_count > 0) sgr_drain_errors_(); /* the check below is of the textures alone */
    for (i = 0; i < m->lut_count; i++) {
        const sb_lut* l = &m->luts[i];
        if (in->luts == NULL || in->luts[i] == NULL) {
            snprintf(err, err_len, "lut %s: no pixels", l->name);
            sgr_chain_destroy(c);
            return NULL;
        }
        glGenTextures(1, &c->luts[i]);
        glBindTexture(GL_TEXTURE_2D, c->luts[i]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        /* Top row first, as at t = 0: the runner's own textures keep row 0 at t = 0 (4.5.4). */
        glTexImage2D(GL_TEXTURE_2D, 0, caps->gles_major >= 3 ? GL_RGBA8 : GL_RGBA, l->width, l->height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, in->luts[i]);
        if (l->mipmap && caps->gles_major >= 3) glGenerateMipmap(GL_TEXTURE_2D);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    /* Make the compile finish here, on the compile thread's context, not at the first frame. */
    glFinish();
    if (m->lut_count > 0 && glGetError() != GL_NO_ERROR) {
        /* No memory for them, most likely: the shader would draw with black in their place. */
        sgr_drain_errors_();
        snprintf(err, err_len, "the GPU refused the preset's textures");
        sgr_chain_destroy(c);
        return NULL;
    }
    *status = GS_STATUS_OK;
    return c;
}

/* ---- Targets ---------------------------------------------------------------------------------- */

/* Clears the bound framebuffer to transparent black (integer formats by their own call). */
static void sgr_clear_(sb_format f, int es3) {
    if (es3 && scp_format_family(f) == SCP_FAM_INT) {
        static const GLint zi[4] = {0, 0, 0, 0};
        static const GLuint zu[4] = {0, 0, 0, 0};
        const int is_unsigned = strstr(sb_format_name(f), "ui") != NULL;
        if (is_unsigned) glClearBufferuiv(GL_COLOR, 0, zu);
        else glClearBufferiv(GL_COLOR, 0, zi);
        return;
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

/* Allocates tex at w x h in format want (the plan already fell back where the context lacks it);
 * a framebuffer the driver still finds incomplete falls back to RGBA8 with a note. */
static int sgr_alloc_tex_(sgr_chain* c, GLuint tex, GLuint fbo, int w, int h, sb_format want, int pass, sb_format* got) {
    sb_format fmt = want;
    const int es3 = c->caps.gles_major >= 3;
    for (;;) {
        const sgr_glfmt_ g = sgr_glfmt(fmt, es3);
        const int is_int = scp_format_family(fmt) == SCP_FAM_INT;
        GLenum st;
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)g.internal, w, h, 0, g.format, g.type, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, is_int ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, is_int ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (st == GL_FRAMEBUFFER_COMPLETE) {
            *got = fmt;
            return 1;
        }
        /* The refusal's own error (no memory, say) is answered here: by the fallback, or by the caller's
         * SGR_RUN_GL_ERROR. Left pending, it would fail the frame the fallback draws. */
        sgr_drain_errors_();
        if (fmt == SB_FMT_RGBA8 || is_int) return 0;
        if (pass >= 0) {
            char what[96];
            snprintf(what, sizeof(what), "pass %d: %s refused by the driver, rgba8 used", pass, sb_format_name(fmt));
            scp_note_(&c->load, what);
        }
        fmt = SB_FMT_RGBA8;
    }
}

static int sgr_target_make_(sgr_chain* c, sgr_target_* t, int w, int h, int two, sb_format fmt, int pass) {
    int n, i;
    if (t->made && t->w == w && t->h == h && t->two == two) return 1;
    sgr_target_free_(t);
    n = two ? 2 : 1;
    glGenTextures(n, t->tex);
    glGenFramebuffers(n, t->fbo);
    t->made = 1;
    t->two = two;
    t->w = w;
    t->h = h;
    t->cur = 0;
    t->format = fmt;
    for (i = 0; i < n; i++) {
        if (!sgr_alloc_tex_(c, t->tex[i], t->fbo[i], w, h, fmt, pass, &t->format)) {
            sgr_target_free_(t);
            return 0;
        }
        /* Start black, so a first-frame feedback or history read is defined (cleared to 0, 4.5.2). */
        glViewport(0, 0, w, h);
        sgr_clear_(t->format, c->caps.gles_major >= 3);
    }
    return 1;
}

/* ---- Running ---------------------------------------------------------------------------------- */

static const GLfloat kTriangle[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
static const GLfloat kQuadPos[16] = {0, 0, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1};
static const GLfloat kQuadTex[8] = {0, 0, 1, 0, 0, 1, 1, 1};

typedef struct {
    int lw, lh;               /* the logical viewport (output) */
    int ow, oh;               /* the logical Original: the whole picture */
    scp_original original;    /* the size its texture has, and the one the passes are told */
    GLuint original_tex;      /* the picture itself, or its logical copy (or the canvas) */
    int original_is_game;     /* original_tex is the caller's texture: no mipmaps made on it */
    scp_affine original_xform; /* Original's logical pixels to original_tex's coordinates */
    scp_affine picture_xform;  /* format 1's uOriginalFromLogical: the output's logical pixels, or a crop's texels */
    scp_size sizes[SB_MAX_PASSES];
} sgr_run_;

/* The texture an input of pass p reads, its size and format, and where it is kept whether the
 * texture's mipmaps are made (NULL for one that gets none: the caller's picture, a LUT). */
static GLuint sgr_input_tex_(sgr_chain* c, const sgr_run_* r, int p, sgr_in_ in, int index, int* w, int* h,
                             sb_format* fmt, unsigned char** mips) {
    *mips = NULL;
    *fmt = SB_FMT_RGBA8;
    switch (in) {
        case IN_SOURCE:
            if (p == 0) goto original; /* pass 0's Source is Original */
            {
                sgr_target_* t = &c->targets[p - 1];
                *w = t->w;
                *h = t->h;
                *fmt = t->format;
                *mips = &t->mips[t->cur];
                return t->tex[t->cur];
            }
        case IN_ORIGINAL:
        original:
            *w = r->original.told.w;
            *h = r->original.told.h;
            if (!r->original_is_game) *mips = &c->original.mips[0];
            return r->original_tex;
        case IN_PASS_OUTPUT: {
            sgr_target_* t;
            if (index < 0 || index >= c->m->pass_count) goto original; /* format 2's parser keeps it causal */
            t = &c->targets[index];
            *w = t->w;
            *h = t->h;
            *fmt = t->format;
            *mips = &t->mips[t->cur];
            return t->tex[t->cur];
        }
        case IN_PASS_FEEDBACK: {
            sgr_target_* t;
            int before;
            if (index < 0 || index >= c->m->pass_count) goto original;
            t = &c->targets[index];
            *w = t->w;
            *h = t->h;
            *fmt = t->format;
            before = t->two ? 1 - t->cur : t->cur;
            *mips = &t->mips[before];
            return t->tex[before];
        }
        case IN_HISTORY: {
            const int slot = scp_history_slot(&c->hist, index);
            if (slot < 0) goto original;
            *w = c->history[slot].w;
            *h = c->history[slot].h;
            if (r->original.told.h != r->original.picture.h) { /* Scanline Density, for these too */
                *w = r->original.told.w;
                *h = r->original.told.h;
            }
            *mips = &c->history[slot].mips[0];
            return c->history[slot].tex[0];
        }
        case IN_LUT:
            *w = c->m->luts[index].width;
            *h = c->m->luts[index].height;
            return c->luts[index];
        case IN_NONE:
        default: *w = *h = 0; return 0;
    }
}

static GLint sgr_gl_wrap_(const sgr_chain* c, sb_wrap w) {
    if (c->caps.gles_major < 3) return GL_CLAMP_TO_EDGE; /* NPOT REPEAT and MIRROR need ES 3 */
    switch (w) {
        case SB_WRAP_REPEAT: return GL_REPEAT;
        case SB_WRAP_MIRROR: return GL_MIRRORED_REPEAT;
        case SB_WRAP_BORDER: return c->caps.border_clamp ? SGR_GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE;
        case SB_WRAP_EDGE:
        default: return GL_CLAMP_TO_EDGE;
    }
}

/* The bound texture's sampling for pass p's input of format fmt. mips (sgr_input_tex_) says whether its
 * mipmaps are made; they are made once per picture, however many samplers and passes read them. */
static void sgr_sample_(const sgr_chain* c, const scp_pass_load* pl, sb_format fmt, unsigned char* mips) {
    const int linear = scp_input_linear(pl, fmt, &c->caps);
    GLint min_filter = linear ? GL_LINEAR : GL_NEAREST;
    const GLint wrap = sgr_gl_wrap_(c, pl->wrap);
    if (mips != NULL && scp_input_mipmap(pl, fmt, &c->caps)) {
        if (!*mips) {
            glGenerateMipmap(GL_TEXTURE_2D);
            *mips = 1;
        }
        min_filter = linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

static void sgr_sample_lut_(const sgr_chain* c, const sb_lut* l) {
    const GLint wrap = sgr_gl_wrap_(c, l->wrap == SB_WRAP_BORDER && !c->caps.border_clamp ? SB_WRAP_EDGE : l->wrap);
    GLint min_filter = l->filter_linear ? GL_LINEAR : GL_NEAREST;
    if (l->mipmap && c->caps.gles_major >= 3) min_filter = l->filter_linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, l->filter_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

static void sgr_set_mat3_(GLint loc, scp_affine a) {
    float m[9];
    scp_affine_to_mat3(a, m);
    glUniformMatrix3fv(loc, 1, GL_FALSE, m);
}

/* A scalar by the uniform's declared type: float, int or bool, or uint (ES 3). */
static void sgr_set_scalar_(const sgr_slot_* s, double v) {
    switch (s->type) {
        case GL_UNSIGNED_INT: glUniform1ui(s->loc, v < 0 ? 0u : (GLuint)v); break;
        case GL_INT:
        case GL_BOOL: glUniform1i(s->loc, (GLint)v); break;
        case GL_FLOAT:
        default: glUniform1f(s->loc, (GLfloat)v); break;
    }
}

static void sgr_set_size_(const sgr_slot_* s, int w, int h) {
    float v[4];
    scp_size4(w, h, v);
    if (s->vec2) glUniform2f(s->loc, v[0], v[1]);
    else glUniform4fv(s->loc, 1, v);
}

/* A master-only semantic (zero, 4.5.2): 0 in whatever type it was declared. */
static void sgr_set_zero_(const sgr_slot_* s) {
    static const GLfloat zf[16] = {0};
    switch (s->type) {
        case GL_FLOAT_VEC2: glUniform2fv(s->loc, 1, zf); break;
        case GL_FLOAT_VEC3: glUniform3fv(s->loc, 1, zf); break;
        case GL_FLOAT_VEC4: glUniform4fv(s->loc, 1, zf); break;
        case GL_FLOAT_MAT4: glUniformMatrix4fv(s->loc, 1, GL_FALSE, zf); break;
        case GL_INT_VEC2: glUniform2i(s->loc, 0, 0); break;
        case GL_INT_VEC4: glUniform4i(s->loc, 0, 0, 0, 0); break;
        case GL_UNSIGNED_INT_VEC2: glUniform2ui(s->loc, 0u, 0u); break;
        case GL_UNSIGNED_INT_VEC4: glUniform4ui(s->loc, 0u, 0u, 0u, 0u); break;
        default: sgr_set_scalar_(s, 0.0); break;
    }
}

static float sgr_param_(const sgr_chain* c, const sgr_frame* f, int index) {
    if (index < 0 || index >= c->m->param_count) return 0.0f;
    return f->param_values ? f->param_values[index] : c->m->params[index].def;
}

/* Binds pass p's sampler slot s. */
static void sgr_bind_sampler_(sgr_chain* c, const sgr_run_* r, int p, const sgr_slot_* s) {
    int idx, w = 0, h = 0;
    unsigned char* mips = NULL;
    sb_format fmt;
    const sgr_in_ in = sgr_input_of_(s->kind, s->index, &idx);
    const GLuint tex = sgr_input_tex_(c, r, p, in, idx, &w, &h, &fmt, &mips);
    glActiveTexture(GL_TEXTURE0 + (GLenum)s->unit);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (in == IN_LUT) sgr_sample_lut_(c, &c->m->luts[idx]);
    else sgr_sample_(c, &c->load.passes[p], fmt, mips);
}

/* The size of the input a size slot names (format 2's *-size kinds). */
static void sgr_input_size_(sgr_chain* c, const sgr_run_* r, int p, sgr_in_ in, int index, int* w, int* h) {
    unsigned char* mips;
    sb_format fmt;
    (void)sgr_input_tex_(c, r, p, in, index, w, h, &fmt, &mips);
}

/* Format 1's draw: one clip-space triangle, texture coordinates from target_to_logical. */
static void sgr_draw_f1_(sgr_chain* c, const sgr_run_* r, const sgr_frame* f, int p, GLuint fbo, int tw, int th,
                         scp_affine target_to_logical) {
    const sgr_prog_* pp = &c->passes[p];
    const sb_pass* pass = &c->m->passes[p];
    GLfloat texcoord[6];
    int i;
    for (i = 0; i < 3; i++) {
        const float px = (kTriangle[i * 2] * 0.5f + 0.5f) * (float)tw;
        const float py = (kTriangle[i * 2 + 1] * 0.5f + 0.5f) * (float)th;
        const float lx = target_to_logical.m[0] * px + target_to_logical.m[1] * py + target_to_logical.m[2];
        const float ly = target_to_logical.m[3] * px + target_to_logical.m[4] * py + target_to_logical.m[5];
        texcoord[i * 2] = lx / (float)r->lw;
        texcoord[i * 2 + 1] = ly / (float)r->lh;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, tw, th);
    glUseProgram(pp->program);
    for (i = 0; i < pp->slot_count; i++) {
        const sgr_slot_* s = &pp->slots[i];
        switch (s->kind) {
            case U_TARGET_TO_LOGICAL: sgr_set_mat3_(s->loc, target_to_logical); break;
            case U_ORIGINAL_FROM_LOGICAL: sgr_set_mat3_(s->loc, r->picture_xform); break;
            case U_LOGICAL_SIZE: glUniform2f(s->loc, (float)r->lw, (float)r->lh); break;
            case U_TARGET_SIZE: glUniform2f(s->loc, (float)tw, (float)th); break;
            case U_FRAME_COUNT_F: glUniform1f(s->loc, (float)scp_pass_frame_count(pass, f->frame_count)); break;
            case U_DST:
                if (f->have_crop) glUniform4f(s->loc, f->crop_dst[0], f->crop_dst[1], f->crop_dst[2], f->crop_dst[3]);
                break;
            case U_DISPLAY_TO_TEXEL:
                if (f->have_crop) sgr_set_mat3_(s->loc, f->crop_display_to_texel);
                break;
            case U_SCALE:
                if (f->have_crop) glUniform2f(s->loc, f->crop_scale[0], f->crop_scale[1]);
                break;
            case U_TEX_CLAMP:
                if (f->have_crop)
                    glUniform4f(s->loc, f->crop_tex_clamp[0], f->crop_tex_clamp[1], f->crop_tex_clamp[2], f->crop_tex_clamp[3]);
                break;
            case U_LOGICAL_TO_PANEL: sgr_set_mat3_(s->loc, f->logical_to_panel); break;
            case U_LOGICAL_FROM_PANEL: sgr_set_mat3_(s->loc, f->logical_from_panel); break;
            case U_ORIGINAL_FROM_PANEL: sgr_set_mat3_(s->loc, scp_affine_mul(r->picture_xform, f->logical_from_panel)); break;
            case U_PANEL_SIZE: glUniform2f(s->loc, (float)f->panel_w, (float)f->panel_h); break;
            case U_SCAN_ANGLE_DEG: glUniform1f(s->loc, f->scan_angle_deg); break;
            case U_PARAM: glUniform1f(s->loc, sgr_param_(c, f, s->index)); break;
            case U_MVP: {
                static const GLfloat kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                glUniformMatrix4fv(s->loc, 1, GL_FALSE, kIdentity);
                break;
            }
            case U_OUTPUT_SIZE: sgr_set_size_(s, r->sizes[p].w, r->sizes[p].h); break;
            case U_SOURCE_SIZE:
                if (p == 0) sgr_set_size_(s, r->original.told.w, r->original.told.h);
                else sgr_set_size_(s, r->sizes[p - 1].w, r->sizes[p - 1].h);
                break;
            case U_ORIGINAL_SIZE: sgr_set_size_(s, r->original.told.w, r->original.told.h); break;
            case U_FINAL_VIEWPORT_SIZE: sgr_set_size_(s, r->lw, r->lh); break;
            case U_PASS_OUTPUT_SIZE:
            case U_PASS_FEEDBACK_SIZE: sgr_set_size_(s, r->sizes[s->index].w, r->sizes[s->index].h); break;
            case U_HISTORY_SIZE: sgr_set_size_(s, r->original.told.w, r->original.told.h); break;
            case U_LUT_SIZE: sgr_set_size_(s, c->m->luts[s->index].width, c->m->luts[s->index].height); break;
            case U_FRAME_COUNT: sgr_set_scalar_(s, (double)scp_pass_frame_count(pass, f->frame_count)); break;
            case U_FRAME_DIRECTION: sgr_set_scalar_(s, 1.0); break;
            case U_ROTATION: sgr_set_scalar_(s, 0.0); break;
            default: sgr_bind_sampler_(c, r, p, s); break;
        }
    }
    if (pp->loc_pos >= 0) {
        glVertexAttribPointer((GLuint)pp->loc_pos, 2, GL_FLOAT, GL_FALSE, 0, kTriangle);
        glEnableVertexAttribArray((GLuint)pp->loc_pos);
    }
    if (pp->loc_tex >= 0) {
        glVertexAttribPointer((GLuint)pp->loc_tex, 2, GL_FLOAT, GL_FALSE, 0, texcoord);
        glEnableVertexAttribArray((GLuint)pp->loc_tex);
    }
    if (pp->loc_color >= 0) glVertexAttrib4f((GLuint)pp->loc_color, 1.0f, 1.0f, 1.0f, 1.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (pp->loc_tex >= 0) glDisableVertexAttribArray((GLuint)pp->loc_tex);
    if (pp->loc_pos >= 0) glDisableVertexAttribArray((GLuint)pp->loc_pos);
    glActiveTexture(GL_TEXTURE0);
}

/* Format 2's draw: the 0..1 quad (5.4) through MVP, every uniform from the bind table. unit_to_target
 * maps the quad's 0..1 position to the target's pixels. */
static void sgr_draw_f2_(sgr_chain* c, const sgr_run_* r, const sgr_frame* f, int p, GLuint fbo, int tw, int th,
                         scp_affine unit_to_target) {
    const sgr_prog_* pp = &c->passes[p];
    const sb_pass* pass = &c->m->passes[p];
    int i;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, tw, th);
    glUseProgram(pp->program);
    for (i = 0; i < pp->slot_count; i++) {
        const sgr_slot_* s = &pp->slots[i];
        const int k = s->kind - F2_BASE;
        int w = 0, h = 0, idx;
        switch (k) {
            case SB_BIND_MVP: {
                float mvp[16];
                scp_mvp(unit_to_target, tw, th, mvp);
                glUniformMatrix4fv(s->loc, 1, GL_FALSE, mvp);
                break;
            }
            case SB_BIND_OUTPUT_SIZE: sgr_set_size_(s, r->sizes[p].w, r->sizes[p].h); break;
            case SB_BIND_FINAL_VIEWPORT_SIZE: sgr_set_size_(s, r->lw, r->lh); break;
            case SB_BIND_FRAME_COUNT: sgr_set_scalar_(s, (double)scp_pass_frame_count(pass, f->frame_count)); break;
            case SB_BIND_FRAME_DIRECTION: sgr_set_scalar_(s, 1.0); break;
            case SB_BIND_ROTATION: sgr_set_scalar_(s, 0.0); break;
            case SB_BIND_ORIGINAL_ASPECT:
            case SB_BIND_ORIGINAL_ASPECT_ROTATED: sgr_set_scalar_(s, r->oh > 0 ? (double)r->ow / (double)r->oh : 1.0); break;
            case SB_BIND_ORIGINAL_FPS: sgr_set_scalar_(s, (double)c->timing.fps); break;
            case SB_BIND_FRAME_TIME_DELTA: sgr_set_scalar_(s, (double)c->timing.delta_us); break;
            case SB_BIND_SUBFRAMES: sgr_set_scalar_(s, 1.0); break;
            case SB_BIND_ORIGINAL_SIZE: sgr_set_size_(s, r->original.told.w, r->original.told.h); break;
            case SB_BIND_SOURCE_SIZE:
                if (p == 0) sgr_set_size_(s, r->original.told.w, r->original.told.h);
                else sgr_set_size_(s, r->sizes[p - 1].w, r->sizes[p - 1].h);
                break;
            case SB_BIND_HISTORY_SIZE:
                sgr_input_size_(c, r, p, IN_HISTORY, s->index, &w, &h);
                sgr_set_size_(s, w, h);
                break;
            case SB_BIND_PASS_OUTPUT_SIZE:
            case SB_BIND_PASS_FEEDBACK_SIZE:
                idx = s->index >= 0 && s->index < c->m->pass_count ? s->index : 0;
                sgr_set_size_(s, r->sizes[idx].w, r->sizes[idx].h);
                break;
            case SB_BIND_LUT_SIZE: sgr_set_size_(s, c->m->luts[s->index].width, c->m->luts[s->index].height); break;
            case SB_BIND_PARAM: sgr_set_scalar_(s, (double)sgr_param_(c, f, s->index)); break;
            case SB_BIND_ZERO: sgr_set_zero_(s); break;
            default:
                if (sgr_is_sampler_(s->kind)) sgr_bind_sampler_(c, r, p, s);
                break;
        }
    }
    if (pp->loc_pos >= 0) {
        glVertexAttribPointer((GLuint)pp->loc_pos, 4, GL_FLOAT, GL_FALSE, 0, kQuadPos);
        glEnableVertexAttribArray((GLuint)pp->loc_pos);
    }
    if (pp->loc_tex >= 0) {
        glVertexAttribPointer((GLuint)pp->loc_tex, 2, GL_FLOAT, GL_FALSE, 0, kQuadTex);
        glEnableVertexAttribArray((GLuint)pp->loc_tex);
    }
    if (pp->loc_color >= 0) glVertexAttrib4f((GLuint)pp->loc_color, 1.0f, 1.0f, 1.0f, 1.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (pp->loc_tex >= 0) glDisableVertexAttribArray((GLuint)pp->loc_tex);
    if (pp->loc_pos >= 0) glDisableVertexAttribArray((GLuint)pp->loc_pos);
    glActiveTexture(GL_TEXTURE0);
}

/* A copy: src_tex through sample_from_logical into fbo, whose pixels map to logical pixels by
 * target_to_logical, times mul. */
static void sgr_copy_(sgr_chain* c, GLuint src_tex, scp_affine sample_from_logical, GLuint fbo, int tw, int th,
                      scp_affine target_to_logical, int linear, float mul) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, tw, th);
    glUseProgram(c->copy_prog);
    sgr_set_mat3_(c->copy_target_to_logical, target_to_logical);
    glUniform2f(c->copy_target_size, (float)tw, (float)th);
    sgr_set_mat3_(c->copy_sample_from_logical, sample_from_logical);
    glUniform4f(c->copy_mul, mul, mul, mul, 1.0f);
    glUniform1i(c->copy_tex, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (c->copy_pos >= 0) {
        glVertexAttribPointer((GLuint)c->copy_pos, 2, GL_FLOAT, GL_FALSE, 0, kTriangle);
        glEnableVertexAttribArray((GLuint)c->copy_pos);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (c->copy_pos >= 0) glDisableVertexAttribArray((GLuint)c->copy_pos);
}

static int sgr_viewport_one_(const sb_scale_axis* a) {
    return a->type == SB_SCALE_VIEWPORT && a->param[0] == '\0' && a->factor == 1.0f;
}

sgr_run_result sgr_chain_run(sgr_chain* c, const sgr_frame* f) {
    sgr_run_ r;
    const sb_manifest* m = c->m;
    const int last = m->pass_count - 1;
    const int f2 = m->format >= 2;
    int direct_final, needs_copy, scaled, i;
    memset(&r, 0, sizeof(r));
    r.lw = f->viewport_w;
    r.lh = f->viewport_h;
    r.ow = f->place ? f->canvas_w : f->original_w;
    r.oh = f->place ? f->canvas_h : f->original_h;
    if (r.lw <= 0 || r.lh <= 0 || r.ow <= 0 || r.oh <= 0 || f->target_w <= 0 || f->target_h <= 0) return SGR_RUN_GL_ERROR;
    if (f->advance && f->present_ns > 0) scp_timing_present(&c->timing, f->present_ns);
    needs_copy = f->place || (c->needs_logical_original && (!f->original_direct || m->history > 0));
    r.original.picture.w = r.original.told.w = r.ow;
    r.original.picture.h = r.original.told.h = r.oh;
    if (f->res_scale != NULL && c->needs_logical_original && !f->test_overlay)
        r.original = scp_original_plan(f->res_scale, f->scanline_density, f->low_res, r.original.picture, r.lh, needs_copy);
    scaled = r.original.picture.w != r.ow || r.original.picture.h != r.oh;
    if (scaled) needs_copy = 1;
    if (!f->test_overlay) {
        scp_size original, viewport;
        original.w = r.ow;
        original.h = r.oh;
        viewport.w = r.lw;
        viewport.h = r.lh;
        scp_pass_sizes(m, original, viewport, f->param_values, c->caps.max_texture_size, r.sizes);
        c->last_bytes = scp_chain_bytes(m, &c->load, r.sizes, r.original.picture, c->feedback_read, needs_copy);
        if (f->budget_bytes > 0 && c->last_bytes > f->budget_bytes) return SGR_RUN_BUDGET;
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

    /* Original: the picture itself (format 1's built-ins sample it through uOriginalFromLogical), or
     * its copy in logical orientation for chains that sample Original or history by TexCoord, or the
     * canvas of a composition preset on a scaled plane. */
    r.original_tex = f->source_tex;
    r.original_is_game = 1;
    r.original_xform = f->original_from_logical;
    if (needs_copy) {
        /* The copy's pixels are logical pixels, unless Resolution Scale makes it smaller. */
        const int cw = r.original.picture.w, ch = r.original.picture.h;
        const float kx = (float)cw / (float)r.ow, ky = (float)ch / (float)r.oh;
        const scp_affine to_logical = scaled ? scp_affine_scale(1.0f / kx, 1.0f / ky) : scp_affine_identity();
        if (!sgr_target_make_(c, &c->original, cw, ch, 0, SB_FMT_RGBA8, -1)) return SGR_RUN_GL_ERROR;
        if (f->place) {
            const int x0 = (int)(f->canvas_dst[0] * kx + 0.5f), y0 = (int)(f->canvas_dst[1] * ky + 0.5f);
            const int x1 = (int)(f->canvas_dst[2] * kx + 0.5f), y1 = (int)(f->canvas_dst[3] * ky + 0.5f);
            glBindFramebuffer(GL_FRAMEBUFFER, c->original.fbo[0]);
            glViewport(0, 0, cw, ch);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            if (x1 > x0 && y1 > y0) {
                glEnable(GL_SCISSOR_TEST);
                glScissor(x0, y0, x1 - x0, y1 - y0);
                sgr_copy_(c, f->source_tex, f->original_from_logical, c->original.fbo[0], cw, ch, to_logical, 1, 1.0f);
                glDisable(GL_SCISSOR_TEST);
            }
        } else {
            sgr_copy_(c, f->source_tex, f->original_from_logical, c->original.fbo[0], cw, ch, to_logical, scaled, 1.0f);
        }
        c->original.mips[0] = 0;
        r.original_tex = c->original.tex[0];
        r.original_is_game = 0;
        r.original_xform = scp_affine_scale(1.0f / (float)r.ow, 1.0f / (float)r.oh);
    }
    /* The built-ins ask for the picture at a pixel of the output, which may have another size than the
     * picture (a plane that scales it). The crop kernel asks in the picture's own texels. */
    r.picture_xform = f->have_crop ? r.original_xform
                                   : scp_affine_mul(r.original_xform, scp_affine_scale((float)r.ow / (float)r.lw,
                                                                                       (float)r.oh / (float)r.lh));

    /* This frame's Original goes into the history ring before the passes, so OriginalHistory1 is the
     * frame before it, on a replay too (7.5). */
    if (m->history > 0 && f->advance && !f->test_overlay) {
        const int slot = scp_history_next(&c->hist);
        if (slot >= 0) {
            const int hw = r.original.picture.w, hh = r.original.picture.h;
            if (!sgr_target_make_(c, &c->history[slot], hw, hh, 0, SB_FMT_RGBA8, -1)) return SGR_RUN_GL_ERROR;
            sgr_copy_(c, r.original_tex, scp_affine_scale(1.0f / (float)hw, 1.0f / (float)hh), c->history[slot].fbo[0],
                      hw, hh, scp_affine_identity(), 0, 1.0f);
            c->history[slot].mips[0] = 0;
            scp_history_push(&c->hist, slot);
        }
    }

    if (f->test_overlay) {
        /* Android's debug overlay: no chain, the picture multiplied by 50% grey. */
        const scp_affine viewport_to_original = scp_affine_scale((float)r.ow / (float)r.lw, (float)r.oh / (float)r.lh);
        sgr_copy_(c, r.original_tex, scp_affine_mul(r.original_xform, viewport_to_original), f->target_fbo, f->target_w,
                  f->target_h, f->final_to_logical, 0, SGR_TEST_OVERLAY_MUL);
        glUseProgram(0);
        return sgr_result_();
    }

    /* The last pass draws straight into the final target only when it is viewport:1 on both axes: a
     * source or absolute scaled last pass (RetroArch stretches it to the viewport) renders at its own
     * size, so its OutputSize is the size it really draws at, then the copy. */
    direct_final = !(m->passes[last].final_logical || m->fragcoord_last || c->feedback_read[last]) &&
                   sgr_viewport_one_(&m->passes[last].sx) && sgr_viewport_one_(&m->passes[last].sy);
    /* A pass that is read back turns to its other texture before any pass draws, not when its own turn
     * comes: PassFeedback is the last frame's output also for a pass that runs before the one it names. */
    for (i = 0; i <= last; i++) {
        sgr_target_* t = &c->targets[i];
        if (!c->feedback_read[i]) continue;
        if (!sgr_target_make_(c, t, r.sizes[i].w, r.sizes[i].h, 1, c->load.passes[i].format, i)) return SGR_RUN_GL_ERROR;
        if (f->advance) t->cur = 1 - t->cur;
    }
    for (i = 0; i <= last; i++) {
        sgr_target_* t = &c->targets[i];
        if (i == last && direct_final) {
            if (f2) {
                scp_affine logical_to_final;
                if (!scp_affine_invert(f->final_to_logical, &logical_to_final)) return SGR_RUN_GL_ERROR;
                sgr_draw_f2_(c, &r, f, i, f->target_fbo, f->target_w, f->target_h,
                             scp_affine_mul(logical_to_final, scp_affine_scale((float)r.lw, (float)r.lh)));
            } else {
                sgr_draw_f1_(c, &r, f, i, f->target_fbo, f->target_w, f->target_h, f->final_to_logical);
            }
            continue;
        }
        if (!sgr_target_make_(c, t, r.sizes[i].w, r.sizes[i].h, c->feedback_read[i], c->load.passes[i].format, i))
            return SGR_RUN_GL_ERROR;
        if (f2)
            sgr_draw_f2_(c, &r, f, i, t->fbo[t->cur], t->w, t->h, scp_affine_scale((float)t->w, (float)t->h));
        else
            sgr_draw_f1_(c, &r, f, i, t->fbo[t->cur], t->w, t->h,
                         scp_affine_scale((float)r.lw / (float)t->w, (float)r.lh / (float)t->h));
        t->mips[t->cur] = 0; /* a new picture in level 0 */
    }
    if (!direct_final) {
        const sgr_target_* t = &c->targets[last];
        sgr_copy_(c, t->tex[t->cur], scp_affine_scale(1.0f / (float)r.lw, 1.0f / (float)r.lh), f->target_fbo, f->target_w,
                  f->target_h, f->final_to_logical, 0, 1.0f);
    }

    glUseProgram(0);
    return sgr_result_();
}
