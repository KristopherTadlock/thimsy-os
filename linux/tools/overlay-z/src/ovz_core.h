/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The overlay's Phase 0 test programs (docs/linux/overlay.md section 12): their pure core. No
 * libdrm, EGL, GL or SDL here, so `make check` runs it on any host:
 *
 * - the check table: each check's id, what it is, its pass rule and the program that runs it;
 * - frame statistics from page-flip events (intervals, missed vblanks, percentiles);
 * - the key=value report a run saves, and Z2's and S2's comparison of a run with a baseline;
 * - DRM fourcc and modifier names, AFBC detection and the IN_FORMATS blob's parser;
 * - which of two planes ends on top, from their zpos properties (Z1);
 * - /dev/kmsg records and the display-error patterns Z1 and Z5 look for;
 * - the test pictures (the game's frame, the menu with its alpha ramps), drawn by the CPU.
 */
#ifndef THIMSY_OVZ_CORE_H
#define THIMSY_OVZ_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the checks ---------------------------------------------------------------------------- */

typedef struct {
    const char* id;      /* "Z0" ... "Z12", "S2", "S5" ... "S8" */
    const char* title;   /* what the check is, as overlay.md section 12 names it */
    const char* pass;    /* the pass rule, short */
    const char* program; /* the invocation, as overlay.md section 12 lists it */
} ovz_check;

size_t ovz_check_count(void);
const ovz_check* ovz_check_at(size_t i);
/* NULL for an unknown id. Case-insensitive ("z2" finds Z2). */
const ovz_check* ovz_check_find(const char* id);
/* Prints "check <id>: <title>" and "pass: <rule>" lines. Every program starts with it. */
void ovz_check_banner(FILE* out, const char* id);

/* ---- frame statistics -------------------------------------------------------------------- */

typedef struct {
    double* samples; /* caller's buffer, for the percentiles */
    size_t cap;
    size_t count;    /* samples kept (at most cap) */
    uint64_t n;      /* samples added (all of them) */
    double sum, sumsq, min, max;
    int sorted;
} ovz_stats;

void ovz_stats_init(ovz_stats* s, double* buf, size_t cap);
void ovz_stats_add(ovz_stats* s, double v);
double ovz_stats_mean(const ovz_stats* s);
double ovz_stats_stddev(const ovz_stats* s);
/* P in [0, 100], nearest rank over the kept samples; sorts them in place. 0 when empty. */
double ovz_stats_percentile(ovz_stats* s, double p);

/* Page-flip events as the game sees them (overlay.md Z2, Z8, S2). */
typedef struct {
    ovz_stats intervals;     /* ms between consecutive flip events */
    double period_ms;        /* the mode's frame period */
    uint64_t events;         /* our flip events */
    uint64_t foreign;        /* events whose user_data is not one of ours (the hook's must never reach us) */
    uint64_t missed_vblanks; /* sequence gaps: vblanks with no flip of ours */
    uint64_t late;           /* intervals over 1.5 periods */
    uint32_t last_seq;
    uint64_t last_us;
    int have_last;
} ovz_flips;

void ovz_flips_init(ovz_flips* f, double period_ms, double* buf, size_t cap);
/* One flip event of ours: its vblank sequence and its timestamp (CLOCK_MONOTONIC, us). With
 * vsync off the sequence may not advance; ASYNC marks such a flip, whose gaps are not counted. */
void ovz_flips_event(ovz_flips* f, uint32_t seq, uint64_t ts_us, int async);
/* A restart point (a mode set, a freeze): the next event starts a new interval chain. */
void ovz_flips_break(ovz_flips* f);

/* ---- the report and the comparisons ------------------------------------------------------ */

/* What a run of ovz-game saves (--save) and compares (--baseline). */
typedef struct {
    double frames;        /* flips completed */
    double missed;        /* missed vblanks */
    double ebusy;         /* flips or commits refused with EBUSY */
    double errors;        /* other flip or commit errors */
    double foreign;       /* foreign events */
    double mean_ms, stddev_ms, p95_ms, max_ms;
    double fps;
    double latency_median_ms; /* S2: key press to the flip event of the frame that shows it; -1: none */
    double latency_count;
} ovz_summary;

void ovz_summary_clear(ovz_summary* s);
/* key=value lines, one per field, plus "check=<id>". */
void ovz_summary_write(FILE* out, const char* check_id, const ovz_summary* s);
/* Parses the lines ovz_summary_write wrote. Unknown keys are skipped. Returns the number of
 * fields read, -1 if the text has none. */
int ovz_summary_parse(const char* text, ovz_summary* s);

/* Z2's tolerances against a run without the hook (a guess until Phase 0 measures the noise of two
 * bare runs; DECISIONS.md CU-TOOLS-OVZ-4). */
#define OVZ_Z2_STDDEV_RATIO 1.25
#define OVZ_Z2_STDDEV_SLACK_MS 0.25
#define OVZ_Z2_P95_SLACK_MS 0.5
/* S2: the median added latency the hook may cost (overlay.md 7.1: under 1 ms). */
#define OVZ_S2_MEDIAN_SLACK_MS 1.0

/* 1 pass, 0 fail; WHY gets one line per finding (or "same as the baseline"). */
int ovz_compare_z2(const ovz_summary* base, const ovz_summary* run, char* why, size_t why_len);
int ovz_compare_s2(const ovz_summary* base, const ovz_summary* run, char* why, size_t why_len);

/* ---- formats and modifiers --------------------------------------------------------------- */

/* The values of drm_fourcc.h, repeated so the core needs no libdrm. */
#define OVZ_MOD_LINEAR 0ull
#define OVZ_MOD_INVALID 0x00ffffffffffffffull
#define OVZ_MOD_VENDOR_ARM 0x08u
#define OVZ_ARM_TYPE_AFBC 0x0u
#define OVZ_AFBC_BLOCK_MASK 0xfull
#define OVZ_AFBC_YTR (1ull << 4)
#define OVZ_AFBC_SPLIT (1ull << 5)
#define OVZ_AFBC_SPARSE (1ull << 6)
#define OVZ_AFBC_CBR (1ull << 7)
#define OVZ_AFBC_TILED (1ull << 8)
#define OVZ_AFBC_SC (1ull << 9)
#define OVZ_AFBC_DB (1ull << 10)
#define OVZ_AFBC_BCH (1ull << 11)
#define OVZ_AFBC_USM (1ull << 12)

#define OVZ_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define OVZ_FMT_XRGB8888 OVZ_FOURCC('X', 'R', '2', '4')
#define OVZ_FMT_ARGB8888 OVZ_FOURCC('A', 'R', '2', '4')
#define OVZ_FMT_XBGR8888 OVZ_FOURCC('X', 'B', '2', '4')
#define OVZ_FMT_ABGR8888 OVZ_FOURCC('A', 'B', '2', '4')

int ovz_mod_is_afbc(uint64_t mod);
/* "LINEAR", "INVALID", "AFBC(16x16|SPARSE|YTR)", or "0x<hex>" for another vendor's. */
void ovz_mod_name(uint64_t mod, char* out, size_t len);
/* "XR24"; non-printable bytes become '?'. OUT must hold 5 bytes. */
void ovz_fourcc_name(uint32_t fourcc, char out[5]);

/* The IN_FORMATS property's blob (struct drm_format_modifier_blob, then its formats and its
 * struct drm_format_modifier entries). Writes up to MAX modifiers FOURCC is offered with into
 * OUT. Returns how many there are (it may exceed MAX), or -1 if the blob is malformed. */
int ovz_in_formats_mods(const void* blob, size_t len, uint32_t fourcc, uint64_t* out, int max);
/* The formats of the blob, up to MAX; returns how many there are, or -1. */
int ovz_in_formats_list(const void* blob, size_t len, uint32_t* out, int max);

/* ---- the order of two planes ------------------------------------------------------------- */

/* A plane's zpos property as the driver gives it. */
typedef struct {
    uint32_t plane_id;
    int has;      /* it has one */
    int settable; /* and it is not immutable */
    int64_t now, min, max;
} ovz_zpos;

typedef struct {
    int64_t game, menu; /* the zpos to set; -1: leave it */
    int above;          /* 1: the menu ends above the game, 0: under it, -1: a plane has no zpos to tell by */
} ovz_order;

/* The menu goes to WANT, or with WANT < 0 just above where the game is, within its range; the game
 * goes to the bottom of its range when that is under the menu. A fixed zpos stays as it is. */
ovz_order ovz_plane_order(const ovz_zpos* game, const ovz_zpos* menu, int64_t want);

/* ---- /dev/kmsg --------------------------------------------------------------------------- */

/* A record "<pri>,<seq>,<usec>,<flags>;<message>". Returns 1 and sets USEC and MSG (pointing into
 * REC) for one, 0 otherwise. */
int ovz_kmsg_parse(const char* rec, uint64_t* usec, const char** msg);
/* Display-controller trouble Z1, Z5 and Z8 fail on: underflow, POST_BUF_EMPTY, FIFO underrun. */
int ovz_kmsg_is_display_error(const char* msg);
/* A GPU job timeout or reset (Z12): Panfrost and Lima's messages. */
int ovz_kmsg_is_gpu_reset(const char* msg);

/* ---- pictures ---------------------------------------------------------------------------- */

/* A 32-bit picture in memory: pixel (x, y) is px[y * stride + x], 0xAARRGGBB (DRM's ARGB8888 and
 * XRGB8888 on a little-endian CPU). */
typedef struct {
    uint32_t* px;
    uint32_t stride; /* in pixels */
    uint32_t w, h;
} ovz_image;

void ovz_fill(const ovz_image* im, int x, int y, int w, int h, uint32_t argb);
/* A number in seven-segment digits, SCALE pixels per segment unit (a digit is 4 x 7 units). */
void ovz_digits(const ovz_image* im, int x, int y, int scale, uint32_t number, uint32_t argb);

/* Where the test pictures put their parts, for the GL painters to draw the same picture. */
typedef struct {
    int x, y, w, h;
    uint32_t argb;
} ovz_rect;

/* The game's frame for FRAME: a dark background, a bar that moves 8 px a frame, the frame number,
 * and orientation markers (top left red, top right green, bottom left blue, bottom right white,
 * and an "up" arrow in the middle of the top edge). FLASH paints it white (S2's input flash). */
void ovz_game_frame(const ovz_image* im, uint32_t frame, int flash);
/* The same picture as rectangles, for the GL path: up to MAX into OUT, returns how many it needs
 * (at most OVZ_GAME_RECTS_MAX). */
#define OVZ_GAME_RECTS_MAX 96
int ovz_game_rects(uint32_t w, uint32_t h, uint32_t frame, int flash, ovz_rect* out, int max);

/* The Z1 band: the game's frame has, at BAND, a black strip and below it an opaque grey ramp of
 * OVZ_RAMP_STEPS squares (the reference); the menu has, over the black strip, white squares of
 * the same alpha steps and is fully transparent over the reference. Blended right, both rows
 * look the same. */
#define OVZ_RAMP_STEPS 16
typedef struct {
    int x, y;      /* top left of the black strip */
    int step;      /* a square's side */
} ovz_band;

ovz_band ovz_band_for(uint32_t w, uint32_t h);
/* The game's Z1 picture: ovz_game_frame(0) plus the band's strip and reference ramp. */
void ovz_game_z1(const ovz_image* im);
/* The menu: a scrim of alpha DIM (0..255) over the top half, a panel, the alpha ramp over the
 * band, and transparency elsewhere. PREMULTIPLIED stores colour times alpha (Nano's form); else
 * straight colour. PHASE moves a marker in the panel (the menu animates at 20 or 30 Hz in Z2). */
void ovz_menu_frame(const ovz_image* im, int premultiplied, uint8_t dim, uint32_t phase);
/* The same pictures as rectangles, for the GL painters (AFBC buffers): up to MAX into OUT,
 * returns how many it needs. In order, painted over a cleared buffer. */
int ovz_menu_rects(uint32_t w, uint32_t h, int premultiplied, uint8_t dim, uint32_t phase, ovz_rect* out, int max);
int ovz_game_z1_rects(uint32_t w, uint32_t h, ovz_rect* out, int max);

/* ARGB with straight colour C and alpha A, stored premultiplied or not. */
uint32_t ovz_argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b, int premultiplied);

/* ---- small helpers ----------------------------------------------------------------------- */

/* "123", "0x7b": an unsigned number; returns 0 and leaves OUT on anything else. */
int ovz_parse_u32(const char* s, uint32_t* out);
/* A decimal with an optional fraction ("0.5"); returns 0 on anything else. */
int ovz_parse_double(const char* s, double* out);

#ifdef __cplusplus
}
#endif

#endif
