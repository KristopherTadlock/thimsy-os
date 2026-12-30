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

/* The global shaders' model shared with Nano (nano/shade/GlobalShaderModel.h: types, aliases, the
 * built-in parameters and their parse rule, the switches, the option lists, the parameter files and
 * the status values). The Makefile puts nano/shade on the include path. */
#include "GlobalShaderModel.h"
/* The shared bundle parser and chain planner (slang-global-shaders.md 5.5, 5.6), dual-licensed
 * Apache-2.0 OR MIT like the model, so this MIT library may include them (I5). */
#include "ShadeBundle.h"
#include "ShadeChainPlan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- The store -------------------------------------------------------------------------------- */

/* The device store's files (docs/linux/IMPLEMENTATION.md B.3; rust/crates/thimsy-base/src/config.rs):
 * persist.* keys are sorted key=value lines of one file, with \\, \n and \r escapes; sys.* keys are
 * one file per key under the run folder, holding the raw value. Only the keys a global shader needs
 * are kept (ts_store_key_kept): persist.props also holds the user's scraper account, and no line of
 * it outside the shader keys (and the three Black Frame Insertion keys the plane hook reads) is ever
 * copied. */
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

/* persist.gammaos.shader.*, sys.thimsy.shader.*, sys.thimsy.game.package (the running game's, from the
 * session), sys.gammaos.nano.app_launched, and persist.gammaos.bfi.enable, .mode and .black_floor
 * (Black Frame Insertion, parity item 15: read by libthimsy-plane's hook). */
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

/* Every shader key, read by the shared model's rules (GlobalShaderModel.h). */
typedef struct {
    int enabled;                    /* persist.gammaos.shader.enable, as GetBoolProperty reads it */
    gs_type type;                   /* GS_TYPE_OFF when not enabled */
    float params[GS_PARAM_COUNT];   /* every built-in parameter, as the renderengine reads it */
    int switches[GS_SWITCH_COUNT];  /* the half_res switches and shader.fast (gs_switch_rows) */
    gs_orientation blur_orientation;
    int debug;
    char custom_preset[TS_STORE_VALUE_MAX];
    char res_scale[32];           /* "" (auto), auto, full, 1/2, ..., or a decimal */
    char scanline_density[16];    /* "" (auto), auto, fine, coarse, off */
    /* sys.thimsy.shader.bundle, "<target>:<key>" (slang-global-shaders.md 4.11): the effective target
     * Nano published and the bundle's 32-digit cache key. bundle holds the value only when it parses
     * (sb_published_parse); a value that does not is bundle_bad, and no bundle runs. */
    char bundle[TS_STORE_VALUE_MAX];
    char bundle_key[SB_KEY_HEX + 1];
    gs_target_choice bundle_target;
    int bundle_bad;
    /* The bundle's own target (its target and target-from lines), once the hook has read it
     * (ts_settings_set_own_target); until then the published target stands in for it. */
    int have_own_target;
    gs_target_resolved own_target;
    int test_overlay;             /* test_overlay: Android's debug multiply (50% grey) instead of the shader */
    int crop_skipped;             /* a crop type, and no app launched, or 4x3.exclude or
                                   * 4x3.window.<package> says skip */
    /* nano-144's three keys (W34-2, OA-78, OA-79), read by the shared model's rules
     * (gs_reconstruct_parse, gs_custom_target_parse, gs_custom_crop_parse). */
    int crop_reconstruct;         /* crop.reconstruct: Sharpen Pixels for 4:3 and 8:7 Cropped */
    gs_target_choice custom_target; /* custom.target: Apply To (GS_TARGET_PRESET when unset) */
    gs_shape custom_crop;         /* custom.crop: Shape, for a custom preset on the native pixels */
    int crop_debug;               /* crop.debug: log each lock change */
    int crop_border;              /* crop.border: read an emulator's border ring (on unless "off") */
} ts_settings;

/* Reads every shader key from st. Never fails: what is missing takes its default. */
void ts_settings_read(const ts_store* st, ts_settings* out);

/* The effective target of a custom preset (slang-global-shaders.md 3.6, OA-74), by the shared rule
 * (gs_target_resolve): the Apply To row (custom.target), then the bundle's own target (the preset key,
 * then the pragma, as its target-from says), then surface. Before the bundle is read, the target Nano
 * published with the key stands in the preset key's slot. */
gs_target_resolved ts_target_effective(const ts_settings* s);

/* Records the bundle's own target (NULL: none read, the published one stands in again). */
void ts_settings_set_own_target(ts_settings* s, const gs_target_resolved* own);

/* Where custom bundles live: THIMSY_SHADER_CACHE when set (getenv_fn, NULL for getenv), else
 * /storage/.cache/thimsy/shaders (slang-global-shaders.md 4.9; the folder thimsy-shaderc's --cache
 * names on Linux). */
const char* ts_shader_cache_root(ts_getenv_fn getenv_fn);

/* The folder of the bundle the settings name, <cache_root>/<key>, into out. 0 (out "") when there is
 * no valid bundle value or it does not fit. */
int ts_bundle_dir(const ts_settings* s, const char* cache_root, char* out, size_t cap);

/* Whether a comma-separated list (4x3.exclude) names pkg exactly; spaces around names ignored. */
int ts_list_has(const char* list, const char* pkg);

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

/* Android's former gammaCropProjection (ThimsySurfaceFilter.h, since replaced there by
 * gammaCropScale), ported unchanged for TS_CROP_SIZE_ANDROID. 0 for an empty picture or display. */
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

/* A bundle is a folder with a manifest and each pass's GLSL (global-shaders.md 5.1). The manifest is
 * read by the shared parser, nano/shade/ShadeBundle.h (slang-global-shaders.md 5.5, SHADE-CHAIN):
 * format 1 for the built-in bundles (W26), format 2 for a preset thimsy-shaderc compiled. Format 1's
 * items:
 *
 *   needs es100|es300|es310
 *   pass <index> <file> [scale=<x>,<y>] [filter=linear|nearest] [wrap=clamp|repeat|mirror|border]
 *        [mipmap=0|1] [format=rgba8|rgba16f|srgb8] [alias=<name>] [mod=<n>] [final-logical]
 *     where <x> and <y> are each <type>:<factor> with type source, viewport or absolute; the
 *     factor is a number, or @<param uniform> to take it from a parameter's live value (Blur
 *     Fill's res_scale). scale=<type>:<factor> sets both axes. The default is source:1 for every
 *     pass but the last, which is viewport:1.
 *   builtin <type>
 *     a built-in bundle's parameters, bound from the shared model by type (GlobalShaderModel.h):
 *     each slider row's uniform, read by gs_param_parse; each switch's uniform, 0 or 1; and for
 *     blur-fill uOrientation, 0 auto, 1 vertical, 2 horizontal. No built-in lists param lines.
 *     ts_manifest_parse adds them to the params after the manifest's own (ts_param_bind).
 *   param <uniform> <key> <default> <min> <max> <step>
 *     key is a store key suffix (clamped into min..max), enum:<suffix>:<v0>,<v1>,... for a chooser
 *     (the stored value's index), or file:<id> for GammaShader/.shader_params
 *   lut <name> <file> <width> <height> <filter> <wrap> <mipmap>   (raw RGBA8)
 *   history <depth>
 *   feedback <pass index>
 *   fragcoord-last
 *
 * Format 2 (first line "thimsy-bundle 2") adds the preset's own target, the bind table, the variants,
 * the original scale type and the formats of 4.5.3 (ShadeBundle.h). Passes are numbered from 0 with
 * no gaps, and must be listed in order. The limits are the shared parser's per format (64 passes,
 * 1024 params, 64 LUTs, history 32 in format 2; 32, 128, 16 and 16 in format 1). */

#define TS_MAX_PASSES SB_MAX_PASSES
#define TS_MAX_PARAMS SB_MAX_PARAMS
#define TS_MAX_LUTS SB_MAX_LUTS
#define TS_MAX_HISTORY SB_MAX_HISTORY
/* Bind lines a format-2 bundle may carry; thimsy-shaderc refuses a preset that needs more. */
#define TS_MAX_BINDS SB_MAX_BINDS
#define TS_NAME_MAX SB_NAME_MAX
#define TS_FILE_MAX SB_FILE_MAX

/* How a param's value is read: from its line (TS_BIND_NONE), or bound by a builtin line. */
typedef enum { TS_BIND_NONE = 0, TS_BIND_SLIDER, TS_BIND_SWITCH, TS_BIND_ORIENTATION } ts_bind;

typedef struct {
    ts_bind bind;
    int bind_index; /* the gs_param_id (TS_BIND_SLIDER) or gs_switch_rows index (TS_BIND_SWITCH) */
} ts_param_bind;

/* A parsed manifest: the shared parser's sb_manifest with its tables here, so sb.params points at
 * params and sb.binds at binds. Large (about 1.5 MB at the format-2 limits, mostly untouched): keep
 * it on the heap or static, and copy it only with ts_manifest_copy, which moves the pointers. */
typedef struct {
    sb_manifest sb;
    sb_param params[TS_MAX_PARAMS];
    ts_param_bind param_binds[TS_MAX_PARAMS]; /* one per sb.params entry */
    sb_bind binds[TS_MAX_BINDS];
} ts_manifest;

/* Parses manifest text through ShadeBundle.h. On failure returns 0 and writes "line N: why" into err
 * (err_len bytes); *status (when not NULL) says GS_STATUS_PARSE_FAIL, or GS_STATUS_UNSUPPORTED for a
 * format this build does not know ("bundle format <n>", slang-global-shaders.md 5.2). */
int ts_manifest_parse(const char* text, size_t len, ts_manifest* out, char* err, size_t err_len);
int ts_manifest_parse_ex(const char* text, size_t len, ts_manifest* out, gs_status* status, char* err,
                         size_t err_len);

/* dst = src, with dst's table pointers pointing into dst. */
void ts_manifest_copy(ts_manifest* dst, const ts_manifest* src);

/* The index of the param whose uniform (format 2: parameter id) is name, or -1. */
int ts_manifest_param(const ts_manifest* m, const char* uniform);

/* The bundle's own target (format 2's target and target-from lines, orders 2 to 4 of
 * slang-global-shaders.md 3.6). 0 for format 1, which carries none. */
int ts_manifest_own_target(const ts_manifest* m, gs_target_resolved* out);

/* ---- The pass graph --------------------------------------------------------------------------- */

typedef struct {
    int width, height;
} ts_size;

/* Each pass's target size, in logical orientation, for an original of original (logical) size and
 * a viewport (the logical output) of viewport size, by the shared planner (ShadeChainPlan.h
 * scp_pass_sizes: the four scale types, original included). param_values holds the manifest params'
 * live values (for @param factors). Sizes are rounded to the nearest pixel, at least 1 and at most
 * max_dim. Returns 0 if the chain's targets would take more than budget_px pixels of RGBA8 (0 for
 * none; scp_chain_bytes counts float targets at their real size): refused with passes:N. */
int ts_pass_sizes(const ts_manifest* m, ts_size original, ts_size viewport, const float* param_values,
                  int max_dim, long budget_px, ts_size* out_sizes);

/* FrameCount as pass p sees it: frame_count modulo the pass's mod when it has one. */
uint32_t ts_pass_frame_count(const sb_pass* p, uint32_t frame_count);

/* ---- The parameter values file (GammaShader/.shader_params) ----------------------------------- */

/* id=value lines, written by Nano by atomic rename and read by the shared reader
 * (gs_param_values_next) as the custom chains read them. For each manifest param keyed file:<id>, the
 * value in text is written into values[i] unclamped, as the chains use it; params keyed by the store,
 * and file params the text does not name, are left as they are. Returns the number of values applied. */
int ts_param_file_apply(const ts_manifest* m, const char* text, size_t len, float* values);

/* Each manifest param's value from the store (bound params by the shared rules, store and enum keys)
 * or its default (file keys, and store keys that are unset or unparsable). */
void ts_param_values_from_store(const ts_manifest* m, const ts_store* st, float* values);

/* ---- Status ----------------------------------------------------------------------------------- */

/* sys.gammaos.shader.status's values are the shared model's (gs_status, gs_status_format). */

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_CORE_H */
