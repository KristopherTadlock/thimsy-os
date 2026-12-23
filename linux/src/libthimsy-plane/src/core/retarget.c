/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Keep Running's re-target: the pure decisions (core/retarget.h).
 */
#include "core/retarget.h"

#include <errno.h>
#include <string.h>

void tp_idmap_clear(tp_idmap* m) { memset(m, 0, sizeof(*m)); }

int tp_idmap_put(tp_idmap* m, uint64_t from, uint64_t to) {
    int i;
    for (i = 0; i < m->n; i++) {
        if (m->from[i] == from) {
            m->to[i] = to;
            return 1;
        }
    }
    if (m->n >= TP_IDMAP_MAX) return 0;
    m->from[m->n] = from;
    m->to[m->n] = to;
    m->n++;
    return 1;
}

uint64_t tp_idmap_get(const tp_idmap* m, uint64_t id) {
    int i;
    if (id == 0) return 0;
    for (i = 0; i < m->n; i++)
        if (m->from[i] == id) return m->to[i];
    return id;
}

int tp_idmap_has(const tp_idmap* m, uint64_t id) {
    int i;
    for (i = 0; i < m->n; i++)
        if (m->from[i] == id) return 1;
    return 0;
}

void tp_idmap_drop(tp_idmap* m, uint64_t id) {
    int i;
    for (i = 0; i < m->n; i++) {
        if (m->from[i] != id) continue;
        m->n--;
        m->from[i] = m->from[m->n];
        m->to[i] = m->to[m->n];
        return;
    }
}

void tp_idmap_moved(tp_idmap* next, const tp_idmap* old, uint64_t was, uint64_t now) {
    int i, named = 0;
    for (i = 0; i < old->n; i++) {
        if (old->to[i] != was) continue;
        tp_idmap_put(next, old->from[i], now);
        named = 1;
    }
    if (!named) tp_idmap_put(next, was, now);
}

uint32_t tp_idmap_give(tp_idmap* m, uint32_t real, uint32_t* next_own) {
    uint32_t own;
    if (real == 0 || !tp_idmap_has(m, real) || m->n >= TP_IDMAP_MAX) return real;
    own = *next_own < TP_IDMAP_OWN ? TP_IDMAP_OWN : *next_own + 1;
    *next_own = own;
    tp_idmap_put(m, own, real);
    return own;
}

int tp_retarget_lost(int err) { return err == EACCES || err == ENOENT || err == EINVAL || err == EPERM; }

int tp_retarget_answer_ok(const char* text, long len, int* rotation) {
    static const char kWant[] = TP_RETARGET_REQUEST;
    static const char* const kTurns[4] = {" 0", " 90", " 180", " 270"};
    const long want = (long)sizeof(kWant) - 1;
    int i;
    *rotation = -1;
    if (text == NULL) return 0;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) len--;
    if (len < want || memcmp(text, kWant, (size_t)want) != 0) return 0;
    if (len == want) return 1;
    for (i = 0; i < 4; i++) {
        const size_t n = strlen(kTurns[i]);
        if ((size_t)(len - want) != n || memcmp(text + want, kTurns[i], n) != 0) continue;
        *rotation = i * 90;
        return 1;
    }
    return 0;
}

static int listed(uint32_t id, const uint32_t* ids, int n) {
    int i;
    for (i = 0; i < n; i++)
        if (ids[i] == id) return 1;
    return id == 0;
}

int tp_retarget_same_screen(uint32_t conn, uint32_t crtc, const uint32_t* conns, int conn_count, const uint32_t* crtcs,
                            int crtc_count) {
    return listed(conn, conns, conn_count) && listed(crtc, crtcs, crtc_count);
}

void tp_retarget_turn(int launch, int panel, int plane, int now, int* base, int* delta) {
    *base = (launch - panel + plane + 360) % 360;
    *delta = (now - launch + *base + 360) % 360;
}
