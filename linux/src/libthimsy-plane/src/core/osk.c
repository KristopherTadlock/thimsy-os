/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Nano's keyboard over a game: the bridge's client decisions. See osk.h.
 */
#include "core/osk.h"

#include <stdio.h>
#include <string.h>

void tp_osk_begin(tp_osk* o, long long now_ms) {
    long long t = now_ms;
    if (o->last_id_ms > 0 && t <= o->last_id_ms) t = o->last_id_ms + 1;
    o->last_id_ms = t;
    snprintf(o->id, sizeof(o->id), "ime-%lld", t);
    o->asked_ms = now_ms;
    o->phase = TP_OSK_ASKED;
    o->lost = 0;
}

int tp_osk_done_is(const char* done, const char* verdict, const char* id) {
    size_t v;
    if (done == NULL || verdict == NULL || id == NULL || id[0] == '\0') return 0;
    v = strlen(verdict);
    return strncmp(done, verdict, v) == 0 && done[v] == ':' && strcmp(done + v + 1, id) == 0;
}

static void end(tp_osk* o) {
    o->phase = TP_OSK_IDLE;
    o->id[0] = '\0';
    o->lost = 0;
}

void tp_osk_lost(tp_osk* o) {
    if (o->phase != TP_OSK_IDLE) o->lost = 1;
}

tp_osk_step tp_osk_advance(tp_osk* o, const char* req, const char* done, long long now_ms) {
    if (o->phase == TP_OSK_IDLE) return TP_OSK_WAIT;
    /* Nano's answer first: it may take a request and answer it at once (one it found withdrawn or
     * too old), so the answer can come with the request already gone. */
    if (tp_osk_done_is(done, "ok", o->id)) {
        end(o);
        return TP_OSK_COMMIT;
    }
    if (tp_osk_done_is(done, "cancel", o->id)) {
        end(o);
        return TP_OSK_CANCEL;
    }
    if (o->phase == TP_OSK_ASKED) {
        if (req != NULL && strcmp(req, o->id) == 0) {
            /* Not taken: the overlay that went away never had it, and the one started in its
             * place may still take it in time. */
            o->lost = 0;
            if (now_ms - o->asked_ms >= TP_OSK_TAKE_MS) {
                end(o);
                return TP_OSK_GIVE_UP;
            }
            return TP_OSK_WAIT;
        }
        /* Nano cleared osk_req: its keyboard is up for this request. (A game is the only client
         * on Linux, and this one asks once at a time, so nothing else replaces the value.) */
        o->phase = TP_OSK_OPEN;
    }
    /* Up, and the overlay whose keyboard it was is gone: nobody is left to answer. */
    if (o->lost) {
        end(o);
        return TP_OSK_GIVE_UP;
    }
    return TP_OSK_WAIT;
}

int tp_osk_withdraw(tp_osk* o, char* id_out, size_t id_cap) {
    const int was = o->phase != TP_OSK_IDLE;
    if (id_out != NULL && id_cap > 0) {
        id_out[0] = '\0';
        if (was) snprintf(id_out, id_cap, "%s", o->id);
    }
    end(o);
    return was;
}

const char* tp_osk_type_name(int password) { return password ? "password" : "text"; }

size_t tp_osk_fit(const char* s, size_t len, size_t cap) {
    size_t n = 0, k, need;
    unsigned char lead;
    if (s == NULL || cap == 0) return 0;
    while (n < len && s[n] != '\0') n++;
    if (n > cap - 1) n = cap - 1;
    if (n == 0) return 0;
    /* The last character must be whole: a cut (here, or by the reader before) can leave its lead
     * byte without all its continuation bytes (10xxxxxx). */
    k = n - 1;
    while (k > 0 && n - k < 4 && ((unsigned char)s[k] & 0xC0) == 0x80) k--;
    lead = (unsigned char)s[k];
    need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (k + need > n) n = k;
    return n;
}
