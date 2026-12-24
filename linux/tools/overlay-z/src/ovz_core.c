/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The overlay's Phase 0 test programs: their pure core (ovz_core.h).
 */
#include "ovz_core.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- the checks ---------------------------------------------------------------------------- */

/* The rows of overlay.md section 12. The ids and the programs are pinned against the document by
 * linux/tests/test_devtools.py: a check added there needs a row here. */
static const ovz_check kChecks[] = {
    {"Z0", "the plane dump",
     "table 4.3 matches: each plane's type, possible CRTCs, IN_FORMATS and modifiers, rotation mask, "
     "zpos, and the panel orientation",
     "ovz-plane dump (and modetest -p)"},
    {"Z1", "a static two-plane commit",
     "TEST_ONLY accepts it; correct stacking; the menu's alpha ramp matches the reference ramp "
     "below it (the alpha form recorded); the AFBC modifier recorded; no underflow in the kernel log",
     "ovz-run ovz-plane commit --menu-plane auto --alpha both [--menu-buffer afbc|render-node] [--rotate 90]"},
    {"Z2", "a plane injected into a legacy flip",
     "no EBUSY, no dropped game flips, no foreign flip events; frame-time spread as a run without "
     "the menu (--baseline); ASYNC dropped while shown",
     "ovz-run ovz-game --legacy --inject-menu 500 --baseline FILE [--vsync off] [--modeset-every 5]"},
    {"Z3", "rotation in the game's last pass",
     "a correct picture (the arrow points up, the corners as labelled); fps and GPU engine time within "
     "noise of a landscape panel; nothing drawn sideways",
     "ovz-sdl --renderer, the emulators, and ovz-sample engine --comm NAME"},
    {"Z4", "a closed SDL program's render path",
     "the path is recorded: SDL_Renderer or raw GLES, the system libSDL2 or its own",
     "ovz-sample maps --comm NAME (and LD_DEBUG=bindings)"},
    {"Z5", "Cluster0 rotation through Thimsy's SDL",
     "a correct picture; no underflow or POST_BUF_EMPTY in the kernel log; frame timing as on the primary",
     "ovz-sdl --gl with ovz-sample kmsg display"},
    {"Z6", "the hidden overlay adds no GPU work",
     "hidden: the game's GPU engine time and the devfreq load equal bare kms and the current is within "
     "1 %; shown: the game's engine time stops",
     "ovz-sample engine --comm NAME --secs 600 (bare, hidden, shown)"},
    {"Z7", "hook and SDL coverage",
     "the hook attaches; one SDL in the process; ports it cannot reach listed with their reason",
     "ovz-sample maps --comm NAME"},
    {"Z8", "the menu over a game that stops flipping, and the pause gate",
     "the menu animates; the first flip after the stop succeeds with no EBUSY; on RK3326 win2 takes "
     "a full-panel menu by drmModeSetPlane with no EBUSY and no game stall",
     "ovz-run ovz-game --legacy --freeze-after 10 --freeze-for 20 [--inject-menu 500 --inject-with setplane]"},
    {"Z9", "summon latency",
     "under 50 ms for the button map, under 100 ms for the Quick Menu when warm",
     "ovz-game as the game, with ovz-sample kmsg summon"},
    {"Z10", "S922X",
     "the menu is correct by replacement (d) and in the last pass (c); the GPU cost while shown measured",
     "ovz-run ovz-game --draw gl with ovz-sample engine --comm ovz-game"},
    {"Z11", "audio after a long gate hold",
     "sound back within 1 s of the resume at every length; no lasting silence, crackle loop or growing delay",
     "ovz-sample audio --secs SECS"},
    {"Z12", "a game that wedges the GPU",
     "recorded per family: whether the menu comes and how late, the driver's timeout and reset, whether "
     "the game survives; with thimsy-rescue, the CPU menu within 1 s of the stall verdict",
     "gpu-lock-test --mode hog|hang|stall|probe with ovz-sample kmsg gpu"},
    {"S2", "latency and pacing",
     "no extra frame; median added latency under 1 ms against bare kms (--baseline); no new stutter",
     "ovz-run ovz-game --input /dev/input/eventN --flash --save FILE, then with the hook --baseline FILE"},
    {"S5", "the launch path",
     "cgroup v2 with cgroup.freeze and cgroup.kill, delegated to nano; RLIMIT_RTPRIO 2 for the overlay; "
     "Nano's exit to the game's first frame under 200 ms",
     "ovz-sample launch --pid PID (the overlay's)"},
    {"S6", "input",
     "no button held at the game's start (Q4, 20 launches); each press reaches the game",
     "ovz-game --input /dev/input/eventN"},
    {"S7", "memory",
     "the stage and the parked overlay within 7.4's budgets; no OOM kill; no CMA allocation failure",
     "ovz-sample mem --comm thimsy-stage,nano"},
    {"S8", "sleep, pause and HDMI",
     "the menu and the game return; audio recovers; the overlay shows on the TV; an unplug returns home",
     "ovz-sample audio and ovz-plane dump"},
};

size_t ovz_check_count(void) {
    return sizeof(kChecks) / sizeof(kChecks[0]);
}

const ovz_check* ovz_check_at(size_t i) {
    return i < ovz_check_count() ? &kChecks[i] : NULL;
}

static int ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return 0;
    }
    return *a == *b;
}

const ovz_check* ovz_check_find(const char* id) {
    size_t i;
    if (!id) return NULL;
    for (i = 0; i < ovz_check_count(); i++) {
        if (ieq(kChecks[i].id, id)) return &kChecks[i];
    }
    return NULL;
}

void ovz_check_banner(FILE* out, const char* id) {
    const ovz_check* c = ovz_check_find(id);
    if (!c) {
        fprintf(out, "check %s: (not in overlay.md section 12)\n", id ? id : "?");
        return;
    }
    fprintf(out, "check %s: %s (docs/linux/overlay.md section 12)\n", c->id, c->title);
    fprintf(out, "pass: %s\n", c->pass);
}

/* ---- frame statistics -------------------------------------------------------------------- */

void ovz_stats_init(ovz_stats* s, double* buf, size_t cap) {
    memset(s, 0, sizeof(*s));
    s->samples = buf;
    s->cap = buf ? cap : 0;
}

void ovz_stats_add(ovz_stats* s, double v) {
    if (s->n == 0 || v < s->min) s->min = v;
    if (s->n == 0 || v > s->max) s->max = v;
    s->n++;
    s->sum += v;
    s->sumsq += v * v;
    if (s->count < s->cap) {
        s->samples[s->count++] = v;
    } else if (s->cap > 0) {
        /* Full: the oldest goes, so the percentiles are the newest CAP samples' (the mean, the
         * deviation and the extremes are the whole run's). */
        s->samples[s->n % s->cap] = v;
    }
    s->sorted = 0;
}

double ovz_stats_mean(const ovz_stats* s) {
    return s->n ? s->sum / (double)s->n : 0.0;
}

double ovz_stats_stddev(const ovz_stats* s) {
    double mean, var;
    if (s->n < 2) return 0.0;
    mean = s->sum / (double)s->n;
    var = (s->sumsq - (double)s->n * mean * mean) / (double)(s->n - 1);
    return var > 0 ? sqrt(var) : 0.0;
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

double ovz_stats_percentile(ovz_stats* s, double p) {
    size_t rank;
    if (s->count == 0) return 0.0;
    if (!s->sorted) {
        qsort(s->samples, s->count, sizeof(double), cmp_double);
        s->sorted = 1;
    }
    if (p <= 0) return s->samples[0];
    if (p >= 100) return s->samples[s->count - 1];
    /* Nearest rank: the smallest value with at least P % of the samples at or below it. */
    rank = (size_t)ceil(p / 100.0 * (double)s->count);
    if (rank < 1) rank = 1;
    return s->samples[rank - 1];
}

void ovz_flips_init(ovz_flips* f, double period_ms, double* buf, size_t cap) {
    memset(f, 0, sizeof(*f));
    ovz_stats_init(&f->intervals, buf, cap);
    f->period_ms = period_ms;
}

void ovz_flips_event(ovz_flips* f, uint32_t seq, uint64_t ts_us, int async) {
    f->events++;
    if (f->have_last) {
        double ms = (double)(int64_t)(ts_us - f->last_us) / 1000.0;
        uint32_t gap = seq - f->last_seq; /* wraps like the kernel's counter */
        ovz_stats_add(&f->intervals, ms);
        if (f->period_ms > 0 && ms > f->period_ms * 1.5) f->late++;
        if (!async && gap > 1 && gap < 0x80000000u) f->missed_vblanks += gap - 1;
    }
    f->last_seq = seq;
    f->last_us = ts_us;
    f->have_last = 1;
}

void ovz_flips_break(ovz_flips* f) {
    f->have_last = 0;
}

/* ---- the report and the comparisons ------------------------------------------------------ */

void ovz_summary_clear(ovz_summary* s) {
    memset(s, 0, sizeof(*s));
    s->latency_median_ms = -1;
}

typedef struct {
    const char* key;
    size_t off;
} field;

#define F(name) {#name, offsetof(ovz_summary, name)}
static const field kFields[] = {
    F(frames), F(missed), F(ebusy), F(errors), F(foreign), F(mean_ms), F(stddev_ms),
    F(p95_ms), F(max_ms), F(fps), F(latency_median_ms), F(latency_count),
};
#undef F
#define NFIELDS (sizeof(kFields) / sizeof(kFields[0]))

void ovz_summary_write(FILE* out, const char* check_id, const ovz_summary* s) {
    size_t i;
    fprintf(out, "check=%s\n", check_id ? check_id : "");
    for (i = 0; i < NFIELDS; i++) {
        const double* v = (const double*)((const char*)s + kFields[i].off);
        fprintf(out, "%s=%.4f\n", kFields[i].key, *v);
    }
}

int ovz_summary_parse(const char* text, ovz_summary* s) {
    int found = 0;
    const char* line = text;
    ovz_summary_clear(s);
    while (line && *line) {
        const char* end = strchr(line, '\n');
        const char* eq = memchr(line, '=', end ? (size_t)(end - line) : strlen(line));
        if (eq) {
            size_t klen = (size_t)(eq - line), i;
            for (i = 0; i < NFIELDS; i++) {
                if (strlen(kFields[i].key) == klen && memcmp(kFields[i].key, line, klen) == 0) {
                    char num[64];
                    size_t vlen = end ? (size_t)(end - eq - 1) : strlen(eq + 1);
                    double v;
                    if (vlen >= sizeof(num)) break;
                    memcpy(num, eq + 1, vlen);
                    num[vlen] = 0;
                    if (vlen > 0 && num[vlen - 1] == '\r') num[vlen - 1] = 0;
                    if (ovz_parse_double(num, &v)) {
                        *(double*)((char*)s + kFields[i].off) = v;
                        found++;
                    }
                    break;
                }
            }
        }
        line = end ? end + 1 : NULL;
    }
    return found ? found : -1;
}

static void add_why(char* why, size_t len, const char* text) {
    size_t used;
    if (!why || len == 0) return;
    used = strlen(why);
    if (used + 1 >= len) return;
    snprintf(why + used, len - used, "%s%s", used ? "\n" : "", text);
}

int ovz_compare_z2(const ovz_summary* base, const ovz_summary* run, char* why, size_t why_len) {
    char line[200];
    int ok = 1;
    if (why && why_len) why[0] = 0;
    if (run->frames < 2 || base->frames < 2) {
        add_why(why, why_len, "fail: no flips measured in one of the runs");
        ok = 0;
    }
    if (run->ebusy > 0) {
        snprintf(line, sizeof(line), "fail: %.0f flips or commits refused with EBUSY", run->ebusy);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->errors > 0) {
        snprintf(line, sizeof(line), "fail: %.0f flips or commits failed", run->errors);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->foreign > 0) {
        snprintf(line, sizeof(line), "fail: %.0f flip events the game did not ask for", run->foreign);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->missed > base->missed) {
        snprintf(line, sizeof(line), "fail: %.0f dropped game flips (missed vblanks), %.0f without the menu",
                 run->missed, base->missed);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->stddev_ms > base->stddev_ms * OVZ_Z2_STDDEV_RATIO + OVZ_Z2_STDDEV_SLACK_MS) {
        snprintf(line, sizeof(line), "fail: frame-time spread %.3f ms against %.3f ms without the menu",
                 run->stddev_ms, base->stddev_ms);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->p95_ms > base->p95_ms + OVZ_Z2_P95_SLACK_MS) {
        snprintf(line, sizeof(line), "fail: 95th percentile frame time %.3f ms against %.3f ms without the menu",
                 run->p95_ms, base->p95_ms);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (ok) add_why(why, why_len, "same as the baseline");
    return ok;
}

int ovz_compare_s2(const ovz_summary* base, const ovz_summary* run, char* why, size_t why_len) {
    char line[200];
    int ok = 1;
    if (why && why_len) why[0] = 0;
    if (run->latency_count <= 0 || base->latency_count <= 0 || run->latency_median_ms < 0 ||
        base->latency_median_ms < 0) {
        add_why(why, why_len, "fail: no key presses measured in one of the runs (--input and --flash)");
        return 0;
    }
    if (run->latency_median_ms > base->latency_median_ms + OVZ_S2_MEDIAN_SLACK_MS) {
        snprintf(line, sizeof(line), "fail: median latency %.2f ms against %.2f ms without the hook",
                 run->latency_median_ms, base->latency_median_ms);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->missed > base->missed) {
        snprintf(line, sizeof(line), "fail: %.0f missed vblanks against %.0f without the hook", run->missed,
                 base->missed);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (run->stddev_ms > base->stddev_ms * OVZ_Z2_STDDEV_RATIO + OVZ_Z2_STDDEV_SLACK_MS) {
        snprintf(line, sizeof(line), "fail: new stutter: frame-time spread %.3f ms against %.3f ms",
                 run->stddev_ms, base->stddev_ms);
        add_why(why, why_len, line);
        ok = 0;
    }
    if (ok) add_why(why, why_len, "same as the baseline");
    return ok;
}

/* ---- formats and modifiers --------------------------------------------------------------- */

int ovz_mod_is_afbc(uint64_t mod) {
    if (mod == OVZ_MOD_INVALID) return 0;
    return (uint32_t)(mod >> 56) == OVZ_MOD_VENDOR_ARM && ((mod >> 52) & 0xf) == OVZ_ARM_TYPE_AFBC;
}

void ovz_mod_name(uint64_t mod, char* out, size_t len) {
    static const struct {
        uint64_t bit;
        const char* name;
    } kFlags[] = {
        {OVZ_AFBC_YTR, "YTR"},     {OVZ_AFBC_SPLIT, "SPLIT"}, {OVZ_AFBC_SPARSE, "SPARSE"},
        {OVZ_AFBC_CBR, "CBR"},     {OVZ_AFBC_TILED, "TILED"}, {OVZ_AFBC_SC, "SC"},
        {OVZ_AFBC_DB, "DB"},       {OVZ_AFBC_BCH, "BCH"},     {OVZ_AFBC_USM, "USM"},
    };
    static const char* const kBlocks[] = {"?", "16x16", "32x8", "64x4", "32x8_64x4"};
    size_t i, used;
    uint64_t block;
    if (!out || len == 0) return;
    if (mod == OVZ_MOD_LINEAR) {
        snprintf(out, len, "LINEAR");
        return;
    }
    if (mod == OVZ_MOD_INVALID) {
        snprintf(out, len, "INVALID");
        return;
    }
    if (!ovz_mod_is_afbc(mod)) {
        snprintf(out, len, "0x%016llx", (unsigned long long)mod);
        return;
    }
    block = mod & OVZ_AFBC_BLOCK_MASK;
    snprintf(out, len, "AFBC(%s", block < sizeof(kBlocks) / sizeof(kBlocks[0]) ? kBlocks[block] : "?");
    for (i = 0; i < sizeof(kFlags) / sizeof(kFlags[0]); i++) {
        if (mod & kFlags[i].bit) {
            used = strlen(out);
            if (used + 1 < len) snprintf(out + used, len - used, "|%s", kFlags[i].name);
        }
    }
    used = strlen(out);
    if (used + 1 < len) snprintf(out + used, len - used, ")");
}

void ovz_fourcc_name(uint32_t fourcc, char out[5]) {
    int i;
    for (i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)(fourcc >> (8 * i));
        out[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    out[4] = 0;
}

static uint32_t rd32(const unsigned char* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t rd64(const unsigned char* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

/* struct drm_format_modifier_blob: version, flags, count_formats, formats_offset,
 * count_modifiers, modifiers_offset (6 x u32). struct drm_format_modifier: u64 formats, u32
 * offset, u32 pad, u64 modifier (24 bytes). Offsets are from the blob's start. */
#define BLOB_HDR 24u
#define MOD_ENTRY 24u

static int blob_header(const unsigned char* b, size_t len, uint32_t* nfmt, uint32_t* fmt_off,
                       uint32_t* nmod, uint32_t* mod_off) {
    if (!b || len < BLOB_HDR) return 0;
    *nfmt = rd32(b + 8);
    *fmt_off = rd32(b + 12);
    *nmod = rd32(b + 16);
    *mod_off = rd32(b + 20);
    if (*fmt_off > len || (uint64_t)*nfmt * 4u > len - *fmt_off) return 0;
    if (*mod_off > len || (uint64_t)*nmod * MOD_ENTRY > len - *mod_off) return 0;
    return 1;
}

int ovz_in_formats_list(const void* blob, size_t len, uint32_t* out, int max) {
    const unsigned char* b = (const unsigned char*)blob;
    uint32_t nfmt, fmt_off, nmod, mod_off, i;
    if (!blob_header(b, len, &nfmt, &fmt_off, &nmod, &mod_off)) return -1;
    for (i = 0; i < nfmt && (int)i < max; i++) out[i] = rd32(b + fmt_off + 4u * i);
    return (int)nfmt;
}

int ovz_in_formats_mods(const void* blob, size_t len, uint32_t fourcc, uint64_t* out, int max) {
    const unsigned char* b = (const unsigned char*)blob;
    uint32_t nfmt, fmt_off, nmod, mod_off, i, index = 0xffffffffu;
    int n = 0;
    if (!blob_header(b, len, &nfmt, &fmt_off, &nmod, &mod_off)) return -1;
    for (i = 0; i < nfmt; i++) {
        if (rd32(b + fmt_off + 4u * i) == fourcc) {
            index = i;
            break;
        }
    }
    if (index == 0xffffffffu) return 0;
    for (i = 0; i < nmod; i++) {
        const unsigned char* e = b + mod_off + MOD_ENTRY * i;
        uint64_t mask = rd64(e);
        uint32_t offset = rd32(e + 8);
        /* The entry covers formats offset .. offset + 63. */
        if (index < offset || index - offset >= 64) continue;
        if (!(mask & (1ull << (index - offset)))) continue;
        if (n < max) out[n] = rd64(e + 16);
        n++;
    }
    return n;
}

/* ---- the order of two planes ------------------------------------------------------------- */

ovz_order ovz_plane_order(const ovz_zpos* game, const ovz_zpos* menu, int64_t want) {
    ovz_order o = {-1, -1, -1};
    int64_t game_at, menu_at;
    if (menu->has && menu->settable) {
        o.menu = want;
        if (want < 0) {
            o.menu = (game->has ? game->now : 0) + 1;
            if (o.menu < menu->min) o.menu = menu->min;
            if (o.menu > menu->max) o.menu = menu->max;
        }
    }
    if (!menu->has || !game->has) return o;
    menu_at = o.menu >= 0 ? o.menu : menu->now;
    if (game->settable && menu_at > game->min) o.game = game->min;
    game_at = o.game >= 0 ? o.game : game->now;
    /* The kernel puts the plane with the higher id on top of one with the same zpos. */
    o.above = menu_at != game_at ? menu_at > game_at : menu->plane_id > game->plane_id;
    return o;
}

/* ---- /dev/kmsg --------------------------------------------------------------------------- */

int ovz_kmsg_parse(const char* rec, uint64_t* usec, const char** msg) {
    const char* p = rec;
    const char* semi;
    char* end;
    int part;
    unsigned long long v = 0;
    if (!rec) return 0;
    semi = strchr(rec, ';');
    if (!semi) return 0;
    /* pri, seq, usec: three numbers before the flags */
    for (part = 0; part < 3; part++) {
        errno = 0;
        v = strtoull(p, &end, 10);
        if (end == p || errno || *end != ',') return 0;
        p = end + 1;
    }
    if (p > semi) return 0;
    if (usec) *usec = (uint64_t)v;
    if (msg) *msg = semi + 1;
    return 1;
}

static int icontains(const char* hay, const char* needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i;
        for (i = 0; i < n; i++) {
            if (!hay[i] || tolower((unsigned char)hay[i]) != tolower((unsigned char)needle[i])) break;
        }
        if (i == n) return 1;
    }
    return 0;
}

int ovz_kmsg_is_display_error(const char* msg) {
    static const char* const kPatterns[] = {"underflow", "post_buf_empty", "post buf empty",
                                            "fifo underrun", "underrun", "flip_done timed out",
                                            "vblank wait timed out"};
    size_t i;
    if (!msg) return 0;
    for (i = 0; i < sizeof(kPatterns) / sizeof(kPatterns[0]); i++) {
        if (icontains(msg, kPatterns[i])) return 1;
    }
    return 0;
}

int ovz_kmsg_is_gpu_reset(const char* msg) {
    static const char* const kDrivers[] = {"panfrost", "lima", "mali", "gpu"};
    static const char* const kEvents[] = {"timeout", "timed out", "reset", "fault", "hang", "stuck"};
    size_t i, j;
    if (!msg) return 0;
    for (i = 0; i < sizeof(kDrivers) / sizeof(kDrivers[0]); i++) {
        if (!icontains(msg, kDrivers[i])) continue;
        for (j = 0; j < sizeof(kEvents) / sizeof(kEvents[0]); j++) {
            if (icontains(msg, kEvents[j])) return 1;
        }
    }
    return 0;
}

/* ---- pictures ---------------------------------------------------------------------------- */

void ovz_fill(const ovz_image* im, int x, int y, int w, int h, uint32_t argb) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w, y1 = y + h, yy, xx;
    if (x1 > (int)im->w) x1 = (int)im->w;
    if (y1 > (int)im->h) y1 = (int)im->h;
    for (yy = y0; yy < y1; yy++) {
        uint32_t* row = im->px + (size_t)yy * im->stride;
        for (xx = x0; xx < x1; xx++) row[xx] = argb;
    }
}

/* Segments a..g of each digit, bit 0 = a (top), then b (top right), c (bottom right), d (bottom),
 * e (bottom left), f (top left), g (middle). */
static const uint8_t kSeg[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};

static int digit_rects(int x, int y, int s, int d, ovz_rect* out, uint32_t argb) {
    /* A digit is 4 x 7 units: a segment is 1 unit thick. */
    static const int kBox[7][4] = {
        {1, 0, 2, 1}, /* a */
        {3, 1, 1, 2}, /* b */
        {3, 4, 1, 2}, /* c */
        {1, 6, 2, 1}, /* d */
        {0, 4, 1, 2}, /* e */
        {0, 1, 1, 2}, /* f */
        {1, 3, 2, 1}, /* g */
    };
    int i, n = 0;
    for (i = 0; i < 7; i++) {
        if (!(kSeg[d] & (1 << i))) continue;
        if (out) {
            out[n].x = x + kBox[i][0] * s;
            out[n].y = y + kBox[i][1] * s;
            out[n].w = kBox[i][2] * s;
            out[n].h = kBox[i][3] * s;
            out[n].argb = argb;
        }
        n++;
    }
    return n;
}

static int number_digits(uint32_t number, int* digits) {
    int n = 0, i;
    int tmp[10];
    do {
        tmp[n++] = (int)(number % 10);
        number /= 10;
    } while (number && n < 10);
    for (i = 0; i < n; i++) digits[i] = tmp[n - 1 - i];
    return n;
}

void ovz_digits(const ovz_image* im, int x, int y, int scale, uint32_t number, uint32_t argb) {
    int digits[10], n = number_digits(number, digits), i, j;
    ovz_rect r[7];
    for (i = 0; i < n; i++) {
        int k = digit_rects(x + i * 5 * scale, y, scale, digits[i], r, argb);
        for (j = 0; j < k; j++) ovz_fill(im, r[j].x, r[j].y, r[j].w, r[j].h, r[j].argb);
    }
}

uint32_t ovz_argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b, int premultiplied) {
    if (premultiplied) {
        r = (uint8_t)((r * a + 127) / 255);
        g = (uint8_t)((g * a + 127) / 255);
        b = (uint8_t)((b * a + 127) / 255);
    }
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

#define BG 0xff101820u

int ovz_game_rects(uint32_t w32, uint32_t h32, uint32_t frame, int flash, ovz_rect* out, int max) {
    int w = (int)w32, h = (int)h32;
    int m = (w < h ? w : h) / 12;
    int bar = w / 24;
    int n = 0, digits[10], nd, i, s;
#define PUT(X, Y, W, H, C)     \
    do {                       \
        if (out && n < max) {  \
            out[n].x = (X);    \
            out[n].y = (Y);    \
            out[n].w = (W);    \
            out[n].h = (H);    \
            out[n].argb = (C); \
        }                      \
        n++;                   \
    } while (0)
    if (m < 4) m = 4;
    if (bar < 4) bar = 4;
    if (flash) {
        PUT(0, 0, w, h, 0xffffffffu);
        return n;
    }
    PUT(0, 0, w, h, BG);
    PUT((int)((frame * 8u) % (uint32_t)(w > 0 ? w : 1)), 0, bar, h, 0xff3060c0u);
    PUT(0, 0, m, m, 0xffff0000u);         /* top left: red */
    PUT(w - m, 0, m, m, 0xff00ff00u);     /* top right: green */
    PUT(0, h - m, m, m, 0xff0000ffu);     /* bottom left: blue */
    PUT(w - m, h - m, m, m, 0xffffffffu); /* bottom right: white */
    /* "up": a stem and a wider head at the top edge's middle */
    PUT(w / 2 - m / 6, m / 2, m / 3, m, 0xffffff00u);
    PUT(w / 2 - m / 2, m / 4, m, m / 4, 0xffffff00u);
#undef PUT
    s = m / 8 > 1 ? m / 8 : 2;
    nd = number_digits(frame, digits);
    for (i = 0; i < nd; i++) {
        n += digit_rects(m + m / 2 + i * 5 * s, m / 2, s, digits[i],
                         out && n + 7 <= max ? out + n : NULL, 0xffe0e0e0u);
    }
    return n;
}

void ovz_game_frame(const ovz_image* im, uint32_t frame, int flash) {
    ovz_rect r[OVZ_GAME_RECTS_MAX];
    int i, n = ovz_game_rects(im->w, im->h, frame, flash, r, OVZ_GAME_RECTS_MAX);
    if (n > OVZ_GAME_RECTS_MAX) n = OVZ_GAME_RECTS_MAX;
    for (i = 0; i < n; i++) ovz_fill(im, r[i].x, r[i].y, r[i].w, r[i].h, r[i].argb);
}

ovz_band ovz_band_for(uint32_t w, uint32_t h) {
    ovz_band b;
    b.step = (int)(w / (OVZ_RAMP_STEPS + 4));
    if (b.step > (int)h / 8) b.step = (int)h / 8;
    if (b.step < 2) b.step = 2;
    b.x = ((int)w - b.step * OVZ_RAMP_STEPS) / 2;
    b.y = (int)h * 5 / 8;
    return b;
}

static uint8_t ramp_alpha(int i) {
    return (uint8_t)(i * 255 / (OVZ_RAMP_STEPS - 1));
}

int ovz_game_z1_rects(uint32_t w, uint32_t h, ovz_rect* out, int max) {
    ovz_band b = ovz_band_for(w, h);
    int i, n = 0;
    /* the black strip under the menu's ramp, then the opaque reference greys below it */
    if (n < max && out) {
        out[n].x = b.x;
        out[n].y = b.y;
        out[n].w = b.step * OVZ_RAMP_STEPS;
        out[n].h = b.step;
        out[n].argb = 0xff000000u;
    }
    n++;
    for (i = 0; i < OVZ_RAMP_STEPS; i++) {
        uint8_t a = ramp_alpha(i);
        if (n < max && out) {
            out[n].x = b.x + i * b.step;
            out[n].y = b.y + b.step;
            out[n].w = b.step;
            out[n].h = b.step;
            out[n].argb = 0xff000000u | ((uint32_t)a << 16) | ((uint32_t)a << 8) | a;
        }
        n++;
    }
    return n;
}

void ovz_game_z1(const ovz_image* im) {
    ovz_rect r[1 + OVZ_RAMP_STEPS];
    int i, n;
    ovz_game_frame(im, 0, 0);
    n = ovz_game_z1_rects(im->w, im->h, r, 1 + OVZ_RAMP_STEPS);
    for (i = 0; i < n; i++) ovz_fill(im, r[i].x, r[i].y, r[i].w, r[i].h, r[i].argb);
}

int ovz_menu_rects(uint32_t w, uint32_t h, int premultiplied, uint8_t dim, uint32_t phase, ovz_rect* out, int max) {
    ovz_band b = ovz_band_for(w, h);
    int n = 0, i;
    int pw = (int)w / 2, ph = (int)h / 4;
    int px = ((int)w - pw) / 2, py = (int)h / 8;
    int dot = ph / 4 > 2 ? ph / 4 : 2;
#define PUT(X, Y, W, H, C)                    \
    do {                                      \
        if (out && n < max) {                 \
            out[n].x = (X);                   \
            out[n].y = (Y);                   \
            out[n].w = (W);                   \
            out[n].h = (H);                   \
            out[n].argb = (C);                \
        }                                     \
        n++;                                  \
    } while (0)
    /* the scrim over the top half, as the Quick Menu dims the game */
    PUT(0, 0, (int)w, (int)h / 2, ovz_argb(dim, 0, 0, 0, premultiplied));
    /* a panel, opaque, with a marker that moves with PHASE (the menu's own animation) */
    PUT(px, py, pw, ph, ovz_argb(255, 40, 60, 110, premultiplied));
    PUT(px + (int)(phase % (uint32_t)(pw - dot > 1 ? pw - dot : 1)), py + (ph - dot) / 2, dot, dot,
        ovz_argb(255, 255, 200, 0, premultiplied));
    /* a translucent box half over the panel, half over the scrim: stacking and blending */
    PUT(px + pw - pw / 4, py + ph / 2, pw / 2, ph, ovz_argb(128, 255, 255, 255, premultiplied));
    /* the ramp: white at each alpha step over the game's black strip */
    for (i = 0; i < OVZ_RAMP_STEPS; i++) {
        PUT(b.x + i * b.step, b.y, b.step, b.step, ovz_argb(ramp_alpha(i), 255, 255, 255, premultiplied));
    }
#undef PUT
    return n;
}

void ovz_menu_frame(const ovz_image* im, int premultiplied, uint8_t dim, uint32_t phase) {
    ovz_rect r[8 + OVZ_RAMP_STEPS];
    int i, n;
    ovz_fill(im, 0, 0, (int)im->w, (int)im->h, 0); /* transparent */
    n = ovz_menu_rects(im->w, im->h, premultiplied, dim, phase, r, (int)(sizeof(r) / sizeof(r[0])));
    for (i = 0; i < n; i++) ovz_fill(im, r[i].x, r[i].y, r[i].w, r[i].h, r[i].argb);
}

/* ---- small helpers ----------------------------------------------------------------------- */

int ovz_parse_u32(const char* s, uint32_t* out) {
    char* end;
    unsigned long v;
    if (!s || !*s || *s == '-') return 0;
    errno = 0;
    v = strtoul(s, &end, 0);
    if (errno || *end || v > 0xfffffffful) return 0;
    *out = (uint32_t)v;
    return 1;
}

int ovz_parse_double(const char* s, double* out) {
    char* end;
    double v;
    if (!s || !*s) return 0;
    errno = 0;
    v = strtod(s, &end);
    if (errno || *end || v != v) return 0;
    *out = v;
    return 1;
}
