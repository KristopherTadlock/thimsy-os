/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * overlay.sock's lines (menu_proto.h). Pure.
 */
#include "core/menu_proto.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TP_WORDS_MAX 12

typedef struct {
    const char* w[TP_WORDS_MAX];
    size_t len[TP_WORDS_MAX];
    int count;
} words;

static void split(const char* s, size_t n, words* out) {
    size_t i = 0;
    out->count = 0;
    while (i < n && out->count < TP_WORDS_MAX) {
        size_t start;
        while (i < n && s[i] == ' ') i++;
        if (i >= n) break;
        start = i;
        while (i < n && s[i] != ' ') i++;
        out->w[out->count] = s + start;
        out->len[out->count] = i - start;
        out->count++;
    }
}

static int word_is(const words* ws, int i, const char* lit) {
    return i < ws->count && ws->len[i] == strlen(lit) && memcmp(ws->w[i], lit, ws->len[i]) == 0;
}

/* A word as an unsigned number (any base strtoull reads); 0 when it is not one, or out of range. */
static int word_u64(const words* ws, int i, uint64_t* v) {
    char buf[32];
    char* end = NULL;
    unsigned long long x;
    if (i >= ws->count || ws->len[i] == 0 || ws->len[i] >= sizeof(buf)) return 0;
    memcpy(buf, ws->w[i], ws->len[i]);
    buf[ws->len[i]] = '\0';
    if (buf[0] == '-' || buf[0] == '+') return 0;
    errno = 0;
    x = strtoull(buf, &end, 0);
    if (errno != 0 || end == NULL || *end != '\0') return 0;
    *v = (uint64_t)x;
    return 1;
}

static int word_int(const words* ws, int i, int max, int* v) {
    uint64_t x;
    if (!word_u64(ws, i, &x) || x > (uint64_t)max) return 0;
    *v = (int)x;
    return 1;
}

static int word_u32(const words* ws, int i, uint32_t* v) {
    uint64_t x;
    if (!word_u64(ws, i, &x) || x > 0xffffffffull) return 0;
    *v = (uint32_t)x;
    return 1;
}

static int word_alpha(const words* ws, int i, tp_alpha_form* a) {
    if (word_is(ws, i, "premult")) *a = TP_ALPHA_PREMULT;
    else if (word_is(ws, i, "straight")) *a = TP_ALPHA_STRAIGHT;
    else if (word_is(ws, i, "opaque")) *a = TP_ALPHA_OPAQUE;
    else return 0;
    return 1;
}

/* The text from word i to the end of the line, into m->text. */
static void rest_text(const words* ws, int i, const char* line, size_t n, tp_msg* m) {
    size_t off, len;
    if (i >= ws->count) {
        m->text[0] = '\0';
        return;
    }
    off = (size_t)(ws->w[i] - line);
    len = n - off;
    while (len > 0 && line[off + len - 1] == ' ') len--;
    if (len >= sizeof(m->text)) len = sizeof(m->text) - 1;
    memcpy(m->text, line + off, len);
    m->text[len] = '\0';
}

static int set_ok(int first, int n) {
    return (first == 0 || first == TP_MENU_LINEAR_SET) && n >= 1 && n <= TP_MENU_SET_SIZE;
}

/* One line's words: 0 for no line, a line too long, or more than one line. */
static int line_words(const char* line, size_t len, words* ws) {
    if (line == NULL) return 0;
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == '\0')) len--;
    if (len == 0 || len >= TP_PROTO_LINE_MAX) return 0;
    if (memchr(line, '\n', len) != NULL || memchr(line, '\0', len) != NULL) return 0; /* one line only */
    split(line, len, ws);
    return ws->count > 0;
}

int tp_proto_parse(const char* line, size_t len, tp_msg* m) {
    words ws;
    uint64_t v;
    memset(m, 0, sizeof(*m));
    m->kind = TP_MSG_UNKNOWN;
    m->idx = -1;
    if (line == NULL) return 0;
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == '\0')) len--;
    if (!line_words(line, len, &ws)) return 0;
    if (word_is(&ws, 0, "buffers")) {
        if (ws.count != 9 || !word_int(&ws, 1, TP_MENU_BUFS, &m->first) || !word_int(&ws, 2, TP_MENU_SET_SIZE, &m->n) ||
            !set_ok(m->first, m->n) || !word_u32(&ws, 3, &m->format) || !word_u64(&ws, 4, &m->modifier) ||
            !word_u32(&ws, 5, &m->w) || !word_u32(&ws, 6, &m->h) || !word_u32(&ws, 7, &m->pitch) ||
            !word_alpha(&ws, 8, &m->alpha) || m->w == 0 || m->h == 0 || m->pitch == 0)
            return 0;
        m->kind = TP_MSG_BUFFERS;
    } else if (word_is(&ws, 0, "frame") || word_is(&ws, 0, "release")) {
        if (ws.count != 2 || !word_int(&ws, 1, TP_MENU_BUFS - 1, &m->idx)) return 0;
        m->kind = word_is(&ws, 0, "frame") ? TP_MSG_FRAME : TP_MSG_RELEASE;
    } else if (word_is(&ws, 0, "show") && ws.count == 1) {
        m->kind = TP_MSG_SHOW;
    } else if (word_is(&ws, 0, "hide") && ws.count == 1) {
        m->kind = TP_MSG_HIDE;
    } else if (word_is(&ws, 0, "pause") && ws.count == 2 && (word_is(&ws, 1, "on") || word_is(&ws, 1, "off"))) {
        m->kind = word_is(&ws, 1, "on") ? TP_MSG_PAUSE_ON : TP_MSG_PAUSE_OFF;
    } else if (word_is(&ws, 0, "keep") && ws.count == 2 && (word_is(&ws, 1, "on") || word_is(&ws, 1, "off"))) {
        m->kind = word_is(&ws, 1, "on") ? TP_MSG_KEEP_ON : TP_MSG_KEEP_OFF;
    } else if (word_is(&ws, 0, "heartbeat") && ws.count == 1) {
        m->kind = TP_MSG_HEARTBEAT;
    } else if (word_is(&ws, 0, "sample")) {
        if (ws.count == 2 && word_is(&ws, 1, "off")) {
            m->sample_n = 0;
        } else if (ws.count != 4 || !word_int(&ws, 1, TP_SAMPLE_N_MAX, &m->sample_n) ||
                   m->sample_n < TP_SAMPLE_N_MIN || !word_int(&ws, 2, TP_SAMPLE_FPS_MAX, &m->sample_fps) ||
                   m->sample_fps < 1 || !word_int(&ws, 3, 1, &m->sample_prefx)) {
            return 0;
        }
        m->kind = TP_MSG_SAMPLE;
    } else if (word_is(&ws, 0, "shot")) {
        if (ws.count == 2) { /* the request */
            if (!word_int(&ws, 1, 0x7fffffff, &m->shot_id)) return 0;
            m->kind = TP_MSG_SHOT;
        } else if (ws.count == 4 && word_is(&ws, 2, "fail")) {
            if (!word_int(&ws, 1, 0x7fffffff, &m->shot_id) ||
                !(word_is(&ws, 3, "no-frame") || word_is(&ws, 3, "no-context") || word_is(&ws, 3, "memfd")))
                return 0;
            rest_text(&ws, 3, line, len, m);
            m->kind = TP_MSG_SHOT_ANSWER;
        } else if (ws.count == 5) {
            if (!word_int(&ws, 1, 0x7fffffff, &m->shot_id) || !word_u32(&ws, 2, &m->w) ||
                !word_u32(&ws, 3, &m->h) || !word_u32(&ws, 4, &m->shot_stride) || m->w == 0 || m->h == 0 ||
                m->w > 16384 || m->h > 16384 || m->shot_stride < m->w * 4u || m->shot_stride > 1048576u)
                return 0;
            m->pitch = m->shot_stride;
            m->kind = TP_MSG_SHOT_ANSWER;
        } else {
            return 0;
        }
    } else if (word_is(&ws, 0, "turn") || word_is(&ws, 0, "rotation")) {
        if (ws.count != 2 || !word_int(&ws, 1, 270, &m->degrees) || m->degrees % 90 != 0) return 0;
        m->kind = word_is(&ws, 0, "turn") ? TP_MSG_TURN : TP_MSG_ROTATION;
    } else if (word_is(&ws, 0, "samples")) {
        if (ws.count != 2 || !word_int(&ws, 1, TP_SAMPLE_N_MAX, &m->sample_n) || m->sample_n < TP_SAMPLE_N_MIN) return 0;
        m->kind = TP_MSG_SAMPLES;
    } else if (word_is(&ws, 0, "hello")) {
        if (ws.count != 3 || !word_int(&ws, 1, 1 << 20, &m->version) || !word_int(&ws, 2, 0x7fffffff, &m->pid)) return 0;
        m->kind = TP_MSG_HELLO;
    } else if (word_is(&ws, 0, "alloc")) {
        const char* p;
        const char* end;
        if (ws.count != 8 || !word_int(&ws, 1, TP_MENU_BUFS, &m->first) || !word_int(&ws, 2, TP_MENU_SET_SIZE, &m->n) ||
            !set_ok(m->first, m->n) || !word_u32(&ws, 3, &m->format) || !word_u32(&ws, 4, &m->w) ||
            !word_u32(&ws, 5, &m->h) || !word_alpha(&ws, 6, &m->alpha) || m->w == 0 || m->h == 0)
            return 0;
        p = ws.w[7];
        end = ws.w[7] + ws.len[7];
        while (p < end) {
            const char* comma = memchr(p, ',', (size_t)(end - p));
            words one;
            size_t wl = comma ? (size_t)(comma - p) : (size_t)(end - p);
            if (m->mod_count >= TP_PROTO_MODS_MAX) return 0;
            one.count = 1;
            one.w[0] = p;
            one.len[0] = wl;
            if (!word_u64(&one, 0, &v)) return 0;
            m->mods[m->mod_count++] = v;
            p += wl + (comma ? 1 : 0);
            if (comma && p == end) return 0; /* a trailing comma */
        }
        if (m->mod_count == 0) return 0;
        m->kind = TP_MSG_ALLOC;
    } else if (word_is(&ws, 0, "use")) {
        if (ws.count != 2 || !word_int(&ws, 1, TP_MENU_BUFS, &m->first) || !set_ok(m->first, 1)) return 0;
        m->kind = TP_MSG_USE;
    } else if (word_is(&ws, 0, "shown") && ws.count == 1) {
        m->kind = TP_MSG_SHOWN;
    } else if (word_is(&ws, 0, "hidden") && ws.count == 1) {
        m->kind = TP_MSG_HIDDEN;
    } else if (word_is(&ws, 0, "path")) {
        if (ws.count < 2 || !(word_is(&ws, 1, "a") || word_is(&ws, 1, "b") || word_is(&ws, 1, "c") ||
                              word_is(&ws, 1, "d") || word_is(&ws, 1, "none")))
            return 0;
        rest_text(&ws, 1, line, len, m);
        m->kind = TP_MSG_PATH;
    } else if (word_is(&ws, 0, "frozen")) {
        if (ws.count != 7 || !word_u32(&ws, 1, &m->format) || !word_u64(&ws, 2, &m->modifier) ||
            !word_u32(&ws, 3, &m->w) || !word_u32(&ws, 4, &m->h) || !word_u32(&ws, 5, &m->pitch) ||
            !word_u32(&ws, 6, &m->offset) || m->w == 0 || m->h == 0 || m->pitch == 0)
            return 0;
        m->kind = TP_MSG_FROZEN;
    } else if (word_is(&ws, 0, "shader") || word_is(&ws, 0, "grid")) {
        if (ws.count < 2) return 0;
        rest_text(&ws, 1, line, len, m);
        m->kind = word_is(&ws, 0, "shader") ? TP_MSG_SHADER : TP_MSG_GRID;
    } else if (word_is(&ws, 0, "target")) {
        if (ws.count != 2 || !(word_is(&ws, 1, "surface") || word_is(&ws, 1, "composition"))) return 0;
        rest_text(&ws, 1, line, len, m);
        m->kind = TP_MSG_TARGET;
    } else {
        return 0;
    }
    return 1;
}

const char* tp_alpha_name(tp_alpha_form a) {
    switch (a) {
        case TP_ALPHA_STRAIGHT: return "straight";
        case TP_ALPHA_OPAQUE: return "opaque";
        case TP_ALPHA_PREMULT:
        default: return "premult";
    }
}

int tp_proto_hello(char* out, size_t cap, int pid) { return snprintf(out, cap, "hello %d %d\n", TP_PROTO_VERSION, pid); }

int tp_proto_buffers(char* out, size_t cap, int first, int n, uint32_t format, uint64_t modifier, uint32_t w,
                     uint32_t h, uint32_t pitch, tp_alpha_form alpha) {
    return snprintf(out, cap, "buffers %d %d 0x%08x 0x%llx %u %u %u %s\n", first, n, (unsigned)format,
                    (unsigned long long)modifier, (unsigned)w, (unsigned)h, (unsigned)pitch, tp_alpha_name(alpha));
}

int tp_proto_alloc(char* out, size_t cap, int first, int n, uint32_t format, uint32_t w, uint32_t h,
                   tp_alpha_form alpha, const uint64_t* mods, int mod_count) {
    int len, i;
    len = snprintf(out, cap, "alloc %d %d 0x%08x %u %u %s ", first, n, (unsigned)format, (unsigned)w, (unsigned)h,
                   tp_alpha_name(alpha));
    for (i = 0; i < mod_count && i < TP_PROTO_MODS_MAX; i++) {
        if (len < 0 || (size_t)len >= cap) return len;
        len += snprintf(out + len, cap - (size_t)len, "%s0x%llx", i ? "," : "", (unsigned long long)mods[i]);
    }
    if (len >= 0 && (size_t)len < cap) len += snprintf(out + len, cap - (size_t)len, "\n");
    return len;
}

int tp_proto_use(char* out, size_t cap, int first) { return snprintf(out, cap, "use %d\n", first); }

int tp_proto_release(char* out, size_t cap, int idx) { return snprintf(out, cap, "release %d\n", idx); }

/* Copies s into out as one line's words: newlines and carriage returns become spaces. */
static void one_line(char* out, size_t cap, const char* s) {
    size_t i;
    if (cap == 0) return;
    for (i = 0; s && s[i] && i + 1 < cap; i++) out[i] = (s[i] == '\n' || s[i] == '\r') ? ' ' : s[i];
    out[i] = '\0';
}

int tp_proto_path(char* out, size_t cap, const char* path_name, const char* reason) {
    char r[TP_PROTO_LINE_MAX - 16];
    one_line(r, sizeof(r), reason && reason[0] ? reason : "-");
    return snprintf(out, cap, "path %s %s\n", path_name, r);
}

int tp_proto_frozen(char* out, size_t cap, uint32_t format, uint64_t modifier, uint32_t w, uint32_t h,
                    uint32_t pitch, uint32_t offset) {
    return snprintf(out, cap, "frozen 0x%08x 0x%llx %u %u %u %u\n", (unsigned)format, (unsigned long long)modifier,
                    (unsigned)w, (unsigned)h, (unsigned)pitch, (unsigned)offset);
}

int tp_proto_grid(char* out, size_t cap, const char* state) {
    char s[TP_PROTO_LINE_MAX - 8];
    one_line(s, sizeof(s), state && state[0] ? state : "x=off y=off");
    return snprintf(out, cap, "grid %s\n", s);
}

int tp_proto_target(char* out, size_t cap, const char* target) {
    const int composition = target != NULL && strcmp(target, "composition") == 0;
    return snprintf(out, cap, "target %s\n", composition ? "composition" : "surface");
}

int tp_proto_sample(char* out, size_t cap, int n, int fps, int prefx) {
    if (n == 0) return snprintf(out, cap, "sample off\n");
    return snprintf(out, cap, "sample %d %d %d\n", n, fps, prefx ? 1 : 0);
}

int tp_proto_samples(char* out, size_t cap, int n) { return snprintf(out, cap, "samples %d\n", n); }

int tp_proto_shot(char* out, size_t cap, int id) { return snprintf(out, cap, "shot %d\n", id); }

int tp_proto_shot_answer(char* out, size_t cap, int id, uint32_t w, uint32_t h, uint32_t stride) {
    return snprintf(out, cap, "shot %d %u %u %u\n", id, (unsigned)w, (unsigned)h, (unsigned)stride);
}

int tp_proto_shot_fail(char* out, size_t cap, int id, const char* why) {
    if (why == NULL || (strcmp(why, "no-frame") != 0 && strcmp(why, "no-context") != 0)) why = "memfd";
    return snprintf(out, cap, "shot %d fail %s\n", id, why);
}

static int quarter(int deg) { return deg == 90 || deg == 180 || deg == 270 ? deg : 0; }
int tp_proto_turn(char* out, size_t cap, int delta) {
    return snprintf(out, cap, "turn %d\n", quarter(delta));
}
int tp_proto_rotation(char* out, size_t cap, int deg) {
    return snprintf(out, cap, "rotation %d\n", quarter(deg));
}

/* ---- The shared samples ----------------------------------------------------------------------------- */

typedef struct {
    uint32_t magic, n, seq;
} sample_header;

size_t tp_sample_bytes(int n) {
    if (n < TP_SAMPLE_N_MIN || n > TP_SAMPLE_N_MAX) return 0;
    return TP_SAMPLE_HEADER + 2u * (size_t)n * (size_t)n * 4u;
}

void tp_sample_init(void* map, int n) {
    sample_header* h = (sample_header*)map;
    h->magic = TP_SAMPLE_MAGIC;
    h->n = (uint32_t)n;
    __atomic_store_n(&h->seq, 0u, __ATOMIC_RELEASE);
}

static uint8_t* slot_of(void* map, uint32_t n, uint32_t seq) {
    return (uint8_t*)map + TP_SAMPLE_HEADER + (size_t)(seq & 1u) * (size_t)n * (size_t)n * 4u;
}

uint8_t* tp_sample_next_slot(void* map) {
    sample_header* h = (sample_header*)map;
    return slot_of(map, h->n, __atomic_load_n(&h->seq, __ATOMIC_RELAXED) + 1u);
}

void tp_sample_commit(void* map) {
    sample_header* h = (sample_header*)map;
    const uint32_t seq = __atomic_load_n(&h->seq, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&h->seq, seq == 0 ? 2u : seq, __ATOMIC_RELEASE); /* 0 means none: skip it on wrap */
}

uint32_t tp_sample_read(const void* map, size_t size, uint8_t* out, size_t cap, int* n) {
    const sample_header* h = (const sample_header*)map;
    uint32_t seq, again, hn;
    size_t one;
    int tries;
    if (n) *n = 0;
    if (map == NULL || size < TP_SAMPLE_HEADER || h->magic != TP_SAMPLE_MAGIC) return 0;
    hn = h->n;
    if (tp_sample_bytes((int)hn) == 0 || tp_sample_bytes((int)hn) > size) return 0;
    if (n) *n = (int)hn;
    one = (size_t)hn * hn * 4u;
    if (out == NULL || cap < one) return 0;
    /* Whole only when seq is the same after the copy: the writer was then at most on the other slot.
     * Once it has stored seq + 1 it may already be filling this slot again with seq + 2, so "one
     * higher" proves nothing. An overtaken copy is made again from the newer sample. */
    for (tries = 0; tries < TP_SAMPLE_READ_TRIES; tries++) {
        seq = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE);
        if (seq == 0) return 0;
        memcpy(out, slot_of((void*)(uintptr_t)map, hn, seq), one);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        again = __atomic_load_n(&h->seq, __ATOMIC_RELAXED);
        if (again == seq) return seq;
    }
    return 0;
}

void tp_proto_verb(const char* line, char* out, size_t cap) {
    size_t i = 0;
    if (cap == 0) return;
    while (line && line[i] && line[i] != ' ' && line[i] != '\n' && i + 1 < cap) {
        out[i] = line[i];
        i++;
    }
    out[i] = '\0';
}

/* ---- rescue.sock ---------------------------------------------------------------------------------- */

int tp_rescue_parse(const char* line, size_t len, tp_rmsg* m) {
    words ws;
    memset(m, 0, sizeof(*m));
    m->kind = TP_RMSG_UNKNOWN;
    m->idx = -1;
    if (!line_words(line, len, &ws)) return 0;
    if (word_is(&ws, 0, "alloc") && ws.count == 1) {
        m->kind = TP_RMSG_ALLOC;
    } else if (word_is(&ws, 0, "frame")) {
        if (ws.count != 2 || !word_int(&ws, 1, TP_RESCUE_BUFS - 1, &m->idx)) return 0;
        m->kind = TP_RMSG_FRAME;
    } else if (word_is(&ws, 0, "show") && ws.count == 1) {
        m->kind = TP_RMSG_SHOW;
    } else if (word_is(&ws, 0, "hide") && ws.count == 1) {
        m->kind = TP_RMSG_HIDE;
    } else {
        return 0;
    }
    return 1;
}

int tp_rescue_hello(char* out, size_t cap, uint32_t w, uint32_t h, int rot) {
    if (rot != 90 && rot != 180 && rot != 270) rot = 0;
    return snprintf(out, cap, "hello %u %u %d\n", (unsigned)w, (unsigned)h, rot);
}

int tp_rescue_buffers(char* out, size_t cap, uint32_t w, uint32_t h, uint32_t stride) {
    return snprintf(out, cap, "buffers %u %u %u\n", (unsigned)w, (unsigned)h, (unsigned)stride);
}

int tp_rescue_presented(char* out, size_t cap, int idx) { return snprintf(out, cap, "presented %d\n", idx); }
