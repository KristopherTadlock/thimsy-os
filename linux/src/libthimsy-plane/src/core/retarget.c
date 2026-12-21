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

int tp_retarget_lost(int err) { return err == EACCES || err == ENOENT || err == EINVAL || err == EPERM; }

int tp_retarget_answer_ok(const char* text, long len) {
    static const char kWant[] = TP_RETARGET_REQUEST;
    const long want = (long)sizeof(kWant) - 1;
    if (text == NULL) return 0;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) len--;
    return len == want && memcmp(text, kWant, (size_t)want) == 0;
}
