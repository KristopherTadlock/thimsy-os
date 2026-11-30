/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's pure core (docs/linux/global-shaders.md 5.1): the global shader settings
 * read from the device store, the geometry between the picture and the panel, Android's crop
 * projection, the bundle manifest, the pass graph and the status values. No GL, no EGL, no
 * clock and no thread: everything here runs and is tested on the host.
 *
 * C11. It is linked into libthimsy-plane, which is loaded into arbitrary games, so it allocates
 * nothing on the heap and keeps no global state: every function works on the caller's structs.
 */
#ifndef THIMSY_SHADE_CORE_H
#define THIMSY_SHADE_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Types ------------------------------------------------------------------------------------ */

/* The values of persist.gammaos.shader.type (Nano's kShaderTypes plus the SkSL engine's "custom").
 * TS_TYPE_OFF is never parsed from the key; it is the master switch being off. */
typedef enum {
    TS_TYPE_OFF = 0,
    TS_TYPE_CRT_SIMPLE,
    TS_TYPE_LCD3X,
    TS_TYPE_LCD,
    TS_TYPE_BLUR_FILL,
    TS_TYPE_4X3_CROPPED,
    TS_TYPE_8X7_CROPPED,
    TS_TYPE_CUSTOM_VK,
    TS_TYPE_CUSTOM_GL,
    TS_TYPE_CUSTOM_SKSL,
    TS_TYPE_UNKNOWN
} ts_type;

/* The type a stored value names. NULL and "" mean crt-simple, as SurfaceFlinger's default does
 * (ThimsySurfaceFilter.h's GetProperty("persist.gammaos.shader.type", "crt-simple")). The aliases
 * SurfaceFlinger accepts are folded as Nano's shaderCurType() folds them: lcd_shader, lcdshader and
 * lcd are lcd-shader; blurfill and blur_fill are blur-fill. Anything else is TS_TYPE_UNKNOWN. */
ts_type ts_type_parse(const char* value);

/* The canonical name ("crt-simple", ..., "custom"), which is also the built-in bundle's folder
 * name; "" for TS_TYPE_OFF and TS_TYPE_UNKNOWN. */
const char* ts_type_name(ts_type type);

/* A custom engine's type (custom-vk, custom-gl, custom): its chain is a compiled preset bundle. */
int ts_type_is_custom(ts_type type);

/* 4:3 Cropped or 8:7 Cropped: Android's surface types, which honour 4x3.exclude and 4x3.window. */
int ts_type_is_crop(ts_type type);

/* ---- Built-in parameters ---------------------------------------------------------------------- */

#define TS_PARAM(name, type, suffix, uniform, mn, mx, step, def) TS_P_##name,
typedef enum {
#include "shade_params.inc"
    TS_PARAM_COUNT
} ts_param_id;
#undef TS_PARAM

typedef struct {
    ts_type type;
    const char* suffix;  /* the key is persist.gammaos.shader.<suffix> */
    const char* uniform; /* the uniform the built-in bundle declares for it */
    float min, max, step, def;
} ts_param_def;

/* The row for id, or NULL when id is out of range. */
const ts_param_def* ts_param_def_get(int id);

/* Parses a stored slider value: a decimal number, clamped into the row's range. A missing,
 * empty or unparsable value (or NaN) gives the row's default. */
float ts_param_parse(const ts_param_def* def, const char* value);

/* ---- The store -------------------------------------------------------------------------------- */

/* The device store's files (docs/linux/IMPLEMENTATION.md B.3; libthimsy/src/config.cpp):
 * persist.* keys are sorted key=value lines of one file, with \\, \n and \r escapes; sys.* keys are
 * one file per key under the run folder, holding the raw value. Only the keys a global shader needs
 * are kept (ts_store_key_kept): persist.props also holds the user's scraper account, and no line of
 * it outside the shader keys is ever copied. */
#define TS_STORE_MAX 160
#define TS_STORE_KEY_MAX 128
#define TS_STORE_VALUE_MAX 512

typedef struct {
    char key[TS_STORE_KEY_MAX];
    char value[TS_STORE_VALUE_MAX];
} ts_kv;

typedef struct {
    ts_kv items[TS_STORE_MAX];
    int count;
    int dropped; /* kept keys that did not fit (TS_STORE_MAX) or were too long */
} ts_store;

/* persist.gammaos.shader.*, sys.thimsy.shader.*, sys.gammaos.nano.launch_app and .app_launched. */
int ts_store_key_kept(const char* key);

void ts_store_clear(ts_store* st);

/* Adds or replaces key. A value that does not fit, or a key that is not kept, is not stored
 * (dropped is counted for the first). An empty value removes the key, as in the store. */
void ts_store_set(ts_store* st, const char* key, const char* value);

/* The value, or NULL when the key is not set. */
const char* ts_store_get(const ts_store* st, const char* key);

/* Parses persist.props text (len bytes; it need not end in a NUL) into st, keeping only the kept
 * keys. Lines that are empty, start with '#' or have no '=' are skipped, as libthimsy skips them.
 * Returns the number of kept keys read. */
int ts_store_parse_persist(ts_store* st, const char* text, size_t len);

/* Where the store lives: THIMSY_PERSIST_FILE and THIMSY_RUN_DIR when set (as libthimsy's
 * ConfigStore::defaultRoots reads them), else /storage/.config/thimsy/persist.props and
 * /run/thimsy/props. getenv_fn is getenv, or a fake in tests; NULL means getenv. */
typedef const char* (*ts_getenv_fn)(const char* name);
void ts_store_roots(ts_getenv_fn getenv_fn, const char** persist_file, const char** run_dir);

/* ---- Settings --------------------------------------------------------------------------------- */

typedef enum { TS_ORIENT_AUTO = 0, TS_ORIENT_VERTICAL, TS_ORIENT_HORIZONTAL } ts_orientation;

/* Which half_res switch (Settings tree only). */
typedef enum { TS_HALF_CRT = 0, TS_HALF_LCD3X, TS_HALF_LCD, TS_HALF_COUNT } ts_half_res;

typedef struct {
    int enabled;                  /* persist.gammaos.shader.enable is 1 or true */
    ts_type type;                 /* TS_TYPE_OFF when not enabled */
    float params[TS_PARAM_COUNT]; /* every slider, parsed and clamped */
    int half_res[TS_HALF_COUNT];
    ts_orientation blur_orientation;
    int bp_grace_frames;          /* default 6; meaning to be read from the base code (SH0) */
    int debug;
    char custom_preset[TS_STORE_VALUE_MAX];
    char res_scale[32];           /* "" (auto), auto, full, 1/2, ..., or a decimal */
    char scanline_density[16];    /* "" (auto), auto, fine, coarse, off */
    char bundle[TS_STORE_VALUE_MAX]; /* sys.thimsy.shader.bundle: a custom preset's compiled bundle */
    int crop_skipped;             /* a crop type, and no app launched, or 4x3.exclude or
                                   * 4x3.window.<package> says skip */
} ts_settings;

/* Reads every shader key from st. Never fails: what is missing takes its default. */
void ts_settings_read(const ts_store* st, ts_settings* out);

/* Whether a comma-separated list (4x3.exclude) names pkg exactly; spaces around names ignored. */
int ts_list_has(const char* list, const char* pkg);

/* A stored boolean as Android's GetBoolProperty reads it: 1, y, yes, on, true are true; 0, n, no,
 * off, false are false; anything else (or NULL) is def. */
int ts_parse_bool(const char* value, int def);

/* ---- Geometry --------------------------------------------------------------------------------- */

/* All pixel spaces here are continuous (a pixel's centre is at +0.5) and y-down in memory order:
 * row 0 is the first row of the buffer, the top of a KMS scanout. A GL texture made from a dma-buf
 * has t = 0 at row 0, and a framebuffer object drawing into one has gl_FragCoord.y = 0 at row 0, so
 * no flip is needed between them; only a window surface's framebuffer 0 (path S2) is y-up.
 *
 * Logical space is the picture as the user sees it, W_l x H_l. The panel buffer is the picture
 * turned clockwise by the rotation (0, 90, 180 or 270), so a 90 or 270 rotation swaps the sizes:
 * the ARC-D's 480x640 panel shows a 640x480 picture. */

typedef struct {
    float m[6]; /* x' = m[0]*x + m[1]*y + m[2];  y' = m[3]*x + m[4]*y + m[5] */
} ts_affine;

typedef struct {
    float x, y;
} ts_vec2;

/* 0, 90, 180 or 270 for any multiple of 90 (negative ones too); -1 for anything else. */
int ts_rotation_normalize(int degrees);

/* The shader's rotation: the panel's minus the plane's (global-shaders.md 4.2), normalized; -1
 * when either is not a multiple of 90. */
int ts_shader_rotation(int panel_degrees, int plane_degrees);

/* The logical size of a panel buffer of panel_w x panel_h at this rotation (a normalized one). */
void ts_logical_size(int rotation, int panel_w, int panel_h, int* logical_w, int* logical_h);

ts_affine ts_affine_identity(void);
ts_affine ts_affine_scale(float sx, float sy);
/* a after b: apply b, then a. */
ts_affine ts_affine_mul(ts_affine a, ts_affine b);
/* 0 when a is singular (out untouched). */
int ts_affine_invert(ts_affine a, ts_affine* out);
ts_vec2 ts_affine_apply(ts_affine a, float x, float y);
/* Column-major 3x3, as glUniformMatrix3fv takes it with transpose GL_FALSE. */
void ts_affine_to_mat3(ts_affine a, float out[9]);

/* Logical pixels to panel pixels for a logical_w x logical_h picture. */
ts_affine ts_logical_to_panel(int rotation, int logical_w, int logical_h);

/* The source sampling transform for built-ins (uOriginalFromLogical): logical pixels to the game
 * texture's normalized coordinates, for a game buffer of panel_w x panel_h. */
ts_affine ts_logical_to_source_uv(int rotation, int panel_w, int panel_h);

/* The vertex transform (uTargetToLogical): a pass's target pixels to logical pixels.
 * - An intermediate target in logical orientation of target_w x target_h: a scale.
 * - The final target in panel orientation (the scanout buffer, panel_w x panel_h): the inverse of
 *   ts_logical_to_panel. y_up is 1 for a window surface's framebuffer 0 (path S2), whose
 *   gl_FragCoord.y counts from the bottom row. */
ts_affine ts_target_to_logical_intermediate(int target_w, int target_h, int logical_w, int logical_h);
ts_affine ts_target_to_logical_final(int rotation, int panel_w, int panel_h, int y_up);

/* ---- 4:3 Cropped and 8:7 Cropped -------------------------------------------------------------- */

typedef enum { TS_CROP_4X3 = 0, TS_CROP_8X7 } ts_crop;

/* How the projection is sized (global-shaders.md 4.4, question Q2). ANDROID is Android's
 * gammaCropProjection exactly: 800x600 (8:7: 800x720) below 1080 display rows, 1600x1200
 * (1200x1080) from 1080. OUTPUT is RetroArch's copies' rule, the recommendation: 10/9 of the
 * output's largest 4:3 area for 4:3, the output's shorter side tall and 10/9 of it wide for 8:7.
 * Both give the same sizes on a 720x720 panel and at 1080p. The hook uses ANDROID until Q2 is
 * answered. */
typedef enum { TS_CROP_SIZE_ANDROID = 0, TS_CROP_SIZE_OUTPUT } ts_crop_size;

typedef struct {
    float game_x, game_y, game_w, game_h; /* the game area, in the picture's own pixels */
    float width, height;                  /* the size it is stretched to, one display pixel each */
} ts_projection;

/* Android's gammaCropProjection (patches/thimsy/0001-thimsy.patch, ThimsySurfaceFilter.h),
 * ported unchanged for TS_CROP_SIZE_ANDROID. 0 for an empty picture or display. */
int ts_crop_projection(ts_crop crop, ts_crop_size size, float picture_w, float picture_h,
                       float display_w, float display_h, ts_projection* out);

/* The sharp bilinear kernel's inputs (ThimsySurfaceScaler::make, the same patch), for a picture
 * that is the whole logical frame (global-shaders.md 4.3) shown on a display of the same logical
 * size. dst is the visible projection on the display (x0, y0, x1, y1), black outside it;
 * display_to_texel maps display pixels to picture texels; scale is display pixels per texel on each
 * axis, at least 1; tex_clamp is the game area in texels, inset by half a texel (x0, y0, x1, y1). */
typedef struct {
    float dst[4];
    ts_affine display_to_texel;
    float scale[2];
    float tex_clamp[4];
} ts_crop_uniforms;

/* 0 when there is nothing to draw (no projection, or it misses the display). */
int ts_crop_uniforms_make(ts_crop crop, ts_crop_size size, float picture_w, float picture_h,
                          float display_w, float display_h, ts_crop_uniforms* out);

/* ---- Bundles ---------------------------------------------------------------------------------- */

/* A bundle is a folder with a manifest and each pass's GLSL (global-shaders.md 5.1). The manifest
 * is one item per line; '#' starts a comment line. Items:
 *
 *   needs es100|es300|es310
 *   pass <index> <file> [scale=<x>,<y>] [filter=linear|nearest] [wrap=clamp|repeat|mirror|border]
 *        [mipmap=0|1] [format=rgba8|rgba16f|srgb8] [alias=<name>] [mod=<n>] [final-logical]
 *     where <x> and <y> are each <type>:<factor> with type source, viewport or absolute; the
 *     factor is a number, or @<param uniform> to take it from a parameter's live value (Blur
 *     Fill's res_scale). scale=<type>:<factor> sets both axes. The default is source:1 for every
 *     pass but the last, which is viewport:1.
 *   param <uniform> <key> <default> <min> <max> <step>
 *     key is a store key suffix (crt-simple.scan_px), enum:<suffix>:<v0>,<v1>,... for a chooser
 *     (the stored value's index: blurfill.orientation), or file:<id> for GammaShader/.shader_params
 *   lut <name> <file> <width> <height> <filter> <wrap> <mipmap>   (raw RGBA8)
 *   history <depth>
 *   feedback <pass index>
 *   fragcoord-last
 *
 * Passes are numbered from 0 with no gaps, and must be listed in order. */

#define TS_MAX_PASSES 32
#define TS_MAX_PARAMS 128
#define TS_MAX_LUTS 16
#define TS_MAX_HISTORY 16
#define TS_NAME_MAX 64
#define TS_FILE_MAX 128

typedef enum { TS_SCALE_SOURCE = 0, TS_SCALE_VIEWPORT, TS_SCALE_ABSOLUTE } ts_scale_type;
typedef enum { TS_WRAP_CLAMP = 0, TS_WRAP_REPEAT, TS_WRAP_MIRROR, TS_WRAP_BORDER } ts_wrap;
typedef enum { TS_FMT_RGBA8 = 0, TS_FMT_RGBA16F, TS_FMT_SRGB8 } ts_format;
typedef enum { TS_NEEDS_ES100 = 100, TS_NEEDS_ES300 = 300, TS_NEEDS_ES310 = 310 } ts_needs;

typedef struct {
    ts_scale_type type;
    float factor;
    int factor_param; /* index into the manifest's params when the factor is @param, else -1 */
} ts_scale_axis;

typedef struct {
    char file[TS_FILE_MAX];
    ts_scale_axis sx, sy;
    int filter_linear;
    ts_wrap wrap;
    int mipmap;
    ts_format format;
    char alias[TS_NAME_MAX];
    int frame_count_mod; /* 0: none */
    int final_logical;   /* the last pass renders into a logical target, then a rotated copy */
} ts_pass;

typedef struct {
    char uniform[TS_NAME_MAX];
    char key[TS_NAME_MAX * 2]; /* store suffix, or file:<id> */
    float def, min, max, step;
} ts_param;

typedef struct {
    char name[TS_NAME_MAX];
    char file[TS_FILE_MAX];
    int width, height;
    int filter_linear;
    ts_wrap wrap;
    int mipmap;
} ts_lut;

typedef struct {
    ts_needs needs;
    ts_pass passes[TS_MAX_PASSES];
    int pass_count;
    ts_param params[TS_MAX_PARAMS];
    int param_count;
    ts_lut luts[TS_MAX_LUTS];
    int lut_count;
    int history;                         /* OriginalHistory depth, 0..TS_MAX_HISTORY */
    unsigned char feedback[TS_MAX_PASSES]; /* 1 where PassFeedback<n> is read */
    int fragcoord_last;
} ts_manifest;

/* Parses manifest text. On failure returns 0 and writes "line N: why" into err (err_len bytes). */
int ts_manifest_parse(const char* text, size_t len, ts_manifest* out, char* err, size_t err_len);

/* The index of the param whose uniform is name, or -1. */
int ts_manifest_param(const ts_manifest* m, const char* uniform);

/* ---- The pass graph --------------------------------------------------------------------------- */

typedef struct {
    int width, height;
} ts_size;

/* Each pass's target size, in logical orientation, for an original of original (logical) size and
 * a viewport (the logical output) of viewport size. param_values holds the manifest params' live
 * values (for @param factors). Sizes are rounded to the nearest pixel, at least 1 and at most
 * max_dim. Returns 0 if a size would exceed max_dim on both axes' product budget (budget_px, 0 for
 * none): the chain's targets are refused with passes:N. */
int ts_pass_sizes(const ts_manifest* m, ts_size original, ts_size viewport, const float* param_values,
                  int max_dim, long budget_px, ts_size* out_sizes);

/* FrameCount as pass p sees it: frame_count modulo the pass's mod when it has one. */
uint32_t ts_pass_frame_count(const ts_pass* p, uint32_t frame_count);

/* ---- The parameter values file (GammaShader/.shader_params) ----------------------------------- */

/* id=value lines, written by Nano by atomic rename. For each manifest param keyed file:<id>, the
 * value in text (clamped into its range) is written into values[i]; params keyed by the store, and
 * file params the text does not name, are left as they are. Returns the number of values applied. */
int ts_param_file_apply(const ts_manifest* m, const char* text, size_t len, float* values);

/* Each manifest param's value from the store (store and enum keys) or its default (file keys, and
 * store keys that are unset or unparsable). */
void ts_param_values_from_store(const ts_manifest* m, const ts_store* st, float* values);

/* ---- Status ----------------------------------------------------------------------------------- */

/* sys.gammaos.shader.status, with Android's four values (the GL chain's, PS3:10600-10620). */
typedef enum { TS_STATUS_OK = 0, TS_STATUS_PASSES, TS_STATUS_PARSE_FAIL, TS_STATUS_COMPILE_FAIL } ts_status;

/* "ok", "passes:<n>", "parse_fail", "compile_fail". Returns the length written (snprintf). */
int ts_status_format(ts_status status, int passes, char* out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_CORE_H */
