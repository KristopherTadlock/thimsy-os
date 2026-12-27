/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The menu plane's decisions (menu.h). Pure.
 */
#include "core/menu.h"

#include <stdio.h>
#include <string.h>

#define DEFAULT_PERIOD_NS 16666667LL
#define INFLIGHT_SETTLE_PERIODS 4

const char* tp_menu_path_name(tp_menu_path p) {
    switch (p) {
        case TP_MP_A: return "a";
        case TP_MP_B: return "b";
        case TP_MP_C: return "c";
        case TP_MP_D: return "d";
        case TP_MP_NONE:
        default: return "none";
    }
}

tp_menu_path tp_menu_forced_path(const char* v) {
    if (v == NULL || v[0] == '\0' || v[1] != '\0') return TP_MP_NONE;
    switch (v[0]) {
        case 'a': return TP_MP_A;
        case 'b': return TP_MP_B;
        case 'c': return TP_MP_C;
        case 'd': return TP_MP_D;
        default: return TP_MP_NONE;
    }
}

tp_menu_path tp_menu_pick_path(const tp_menu_facts* f, int gated, int demoted, char* why, size_t cap) {
    const char* because;
    if (f->forced != TP_MP_NONE) {
        snprintf(why, cap, "forced by THIMSY_MENU_PATH");
        return f->forced;
    }
    if (!demoted && f->cursor_plane && f->universal_ok) {
        snprintf(why, cap, "%s", f->plane_reason[0] ? f->plane_reason : "the cursor plane");
        return TP_MP_B;
    }
    if (!demoted && f->menu_plane && f->atomic_ok) {
        snprintf(why, cap, "%s", f->plane_reason[0] ? f->plane_reason : "a spare plane");
        return TP_MP_A;
    }
    if (demoted)
        because = "the menu plane was refused 3 times";
    else if (f->menu_plane && !f->atomic_ok)
        because = "the atomic cap was refused";
    else if (f->cursor_plane && !f->universal_ok)
        because = "the universal-planes cap was refused";
    else
        because = f->plane_reason[0] ? f->plane_reason : "no spare plane";
    if (gated) {
        if (f->primary_ok && (f->atomic_ok || f->legacy_solo)) {
            snprintf(why, cap, "replace on the primary (%s)", because);
            return TP_MP_D;
        }
        if (f->have_display) {
            snprintf(why, cap, "drawn into the game's frame, the game not held (%s)", because);
            return TP_MP_C;
        }
        snprintf(why, cap, "nothing can show over the paused game (%s)", because);
        return TP_MP_NONE;
    }
    if (f->have_display) {
        snprintf(why, cap, "drawn into the game's frame (%s)", because);
        return TP_MP_C;
    }
    snprintf(why, cap, "the game's EGL display is unknown (%s)", because);
    return TP_MP_NONE;
}

/* ---- Events ----------------------------------------------------------------------------------- */

static void ev(tp_menu* m, tp_menu_ev_kind k, int idx) {
    if (m->ev_count >= TP_MENU_EV_MAX) return; /* the shell drains after every call: never full */
    m->ev[m->ev_count].kind = k;
    m->ev[m->ev_count].idx = idx;
    m->ev_count++;
}

int tp_menu_take_events(tp_menu* m, tp_menu_ev* out, int cap) {
    int n = m->ev_count < cap ? m->ev_count : cap;
    memcpy(out, m->ev, sizeof(tp_menu_ev) * (size_t)n);
    memmove(m->ev, m->ev + n, sizeof(tp_menu_ev) * (size_t)(m->ev_count - n));
    m->ev_count -= n;
    return n;
}

static int is_rescue_slot(int idx) { return idx >= TP_MENU_RESCUE_FIRST && idx < TP_MENU_SLOTS; }

/* A buffer goes back to the one who draws into it: the overlay hears `release`; thimsy-rescue
 * paints its two in turn and needs no line. */
static void release(tp_menu* m, int idx) {
    if (idx < 0 || idx >= TP_MENU_SLOTS || m->buf[idx] == TP_BUF_ABSENT) return;
    m->buf[idx] = TP_BUF_FREE;
    if (!is_rescue_slot(idx)) ev(m, TP_EV_RELEASE, idx);
}

/* thimsy-rescue's buffer is still on screen after its hide or its loss: it comes down. */
static int rescue_left(const tp_menu* m) { return !m->rescue && is_rescue_slot(m->plane); }

int tp_menu_gate(const tp_menu* m) {
    return m->pause_on && m->path != TP_MP_NONE && m->path != TP_MP_C && !m->display_gone;
}

static void sync_gate(tp_menu* m) {
    const int g = tp_menu_gate(m);
    if (g != m->gate_last) {
        m->gate_last = g;
        ev(m, TP_EV_GATE, g);
    }
}

int tp_menu_busy(const tp_menu* m) {
    return m->want_shown || m->plane >= 0 || m->pause_on || m->inflight || m->hide_pending;
}

int tp_menu_stops_bfi(const tp_menu* m) {
    if (m->rescue || rescue_left(m)) return 1;
    if (!tp_menu_busy(m)) return 0;
    return m->pause_on || m->lift_wanted || m->path != TP_MP_A || (m->plane >= 0 && m->plane_mech != TP_MECH_PLANE);
}

/* ---- The path and the active set ------------------------------------------------------------- */

static tp_menu_mech mech_of(tp_menu_path p) {
    switch (p) {
        case TP_MP_B: return TP_MECH_CURSOR;
        case TP_MP_C: return TP_MECH_QUAD;
        case TP_MP_D: return TP_MECH_PRIMARY;
        case TP_MP_A:
        case TP_MP_NONE:
        default: return TP_MECH_PLANE;
    }
}

void tp_menu_use(tp_menu* m, int first) {
    if (first != 0 && first != TP_MENU_LINEAR_SET) return;
    if (m->active_first == first) return;
    m->active_first = first;
    m->config_gen++;
    if (m->ready >= 0 && m->ready < TP_MENU_BUFS && (m->ready < first || m->ready >= first + TP_MENU_SET_SIZE)) {
        release(m, m->ready); /* drawn for the other set's plane */
        m->ready = -1;
    }
    ev(m, TP_EV_USE, first);
}

/* Path (d) needs linear buffers on the primary, and so does a menu on the linear primary (Z5): when
 * set 0 is Nano's AFBC set, the linear set is made and used. */
static void ensure_set(tp_menu* m) {
    const int want = ((m->path == TP_MP_D && !m->facts.set0_linear) || (m->path == TP_MP_A && m->facts.want_linear_set))
                         ? TP_MENU_LINEAR_SET
                         : 0;
    if (want == m->active_first) return;
    if (m->buf[want] == TP_BUF_ABSENT) {
        if (want == TP_MENU_LINEAR_SET && !m->linear_asked) {
            m->linear_asked = 1;
            ev(m, TP_EV_LINEAR, want);
        }
        return;
    }
    tp_menu_use(m, want);
}

static void repick(tp_menu* m) {
    char why[TP_MENU_REASON_MAX];
    const tp_menu_path was = m->path;
    tp_menu_facts f = m->facts;
    tp_menu_path p;
    if (m->primary_refused) f.primary_ok = 0;
    p = tp_menu_pick_path(&f, m->pause_on, m->demoted, why, sizeof(why));
    if (p != was) {
        m->path = p;
        m->config_gen++;
        /* A quad is in no commit: leaving (c) takes it down at once. Any other mechanism is taken
         * down by the hook's next commit (tp_menu_plan_solo's stale case). */
        if (m->plane >= 0 && m->plane_mech == TP_MECH_QUAD) {
            release(m, m->plane);
            m->plane = -1;
            if (m->hide_pending) {
                m->hide_pending = 0;
                ev(m, TP_EV_HIDDEN, 0);
            }
        }
    }
    snprintf(m->reason, sizeof(m->reason), "%s", why);
    if (m->path != m->reported || strcmp(m->reason, m->reported_reason) != 0) {
        m->reported = m->path;
        snprintf(m->reported_reason, sizeof(m->reported_reason), "%s", m->reason);
        ev(m, TP_EV_PATH, (int)m->path);
    }
    if (p != was && p == TP_MP_D && m->pause_on && !m->rescue)
        ev(m, TP_EV_FROZEN, 0); /* after `path`: Nano renders opaque */
    ensure_set(m);
    sync_gate(m);
}

/* ---- Set-up ----------------------------------------------------------------------------------- */

void tp_menu_init(tp_menu* m) {
    memset(m, 0, sizeof(*m));
    m->path = TP_MP_NONE;
    m->reported = (tp_menu_path)-1;
    m->ready = m->plane = m->inflight_old = m->rescue_ready = -1;
    m->frame_period_ns = DEFAULT_PERIOD_NS;
    m->facts.atomic_ok = m->facts.universal_ok = 1; /* not tried yet */
    m->facts.set0_linear = 1;
    snprintf(m->reason, sizeof(m->reason), "not attached");
}

void tp_menu_set_facts(tp_menu* m, const tp_menu_facts* f) {
    m->facts = *f;
    repick(m);
}

void tp_menu_new_config(tp_menu* m) { m->config_gen++; }

/* The menu went off screen without a commit of its own: a hide or a lift that waited for that is
 * answered, or the hook would wait for it for ever. */
static void answer_gone(tp_menu* m) {
    if (m->hide_pending) {
        m->hide_pending = 0;
        ev(m, TP_EV_HIDDEN, 0);
    }
    if (m->lift_wanted) {
        m->lift_wanted = 0;
        m->pause_on = 0;
        repick(m);
    }
}

void tp_menu_display_gone(tp_menu* m) {
    int i;
    m->display_gone = 1;
    for (i = 0; i < TP_MENU_SLOTS; i++) m->buf[i] = TP_BUF_ABSENT;
    m->ready = m->plane = m->inflight_old = m->rescue_ready = -1;
    m->inflight = 0;
    m->inflight_answer = 0;
    m->solo_fails = m->primary_refused = 0;
    m->refusals = m->demoted = 0; /* the next display's planes are read and tried anew */
    m->shown_sent = 0;
    m->linear_asked = 0;
    tp_menu_use(m, 0); /* Nano hears it: the next set made is set 0 */
    m->config_gen++;
    answer_gone(m);
    sync_gate(m);
}

void tp_menu_display_back(tp_menu* m) {
    if (!m->display_gone) return;
    m->display_gone = 0;
    tp_menu_frozen_changed(m);
    sync_gate(m);
}

/* The n buffers from first on are gone. One that was on screen took its plane down with it. */
static void forget_bufs(tp_menu* m, int first, int n) {
    int i;
    for (i = first; i < first + n; i++) m->buf[i] = TP_BUF_ABSENT;
    if (m->ready >= first && m->ready < first + n) m->ready = -1;
    if (m->inflight_old >= first && m->inflight_old < first + n) m->inflight_old = -1;
    if (m->plane < first || m->plane >= first + n) return;
    m->plane = -1;
    answer_gone(m);
}

void tp_menu_set_made(tp_menu* m, int first, int n) {
    int i;
    if (first != 0 && first != TP_MENU_LINEAR_SET) return;
    forget_bufs(m, first, TP_MENU_SET_SIZE);
    for (i = first; i < first + TP_MENU_SET_SIZE && i < first + n; i++) m->buf[i] = TP_BUF_FREE;
    if (first == TP_MENU_LINEAR_SET) m->linear_asked = 0;
    m->config_gen++;
    ensure_set(m);
}

void tp_menu_set_dropped(tp_menu* m, int first) {
    if (first != 0 && first != TP_MENU_LINEAR_SET) return;
    forget_bufs(m, first, TP_MENU_SET_SIZE);
    if (first == TP_MENU_LINEAR_SET) {
        m->linear_asked = 0;
        tp_menu_use(m, 0); /* and ensure_set asks for it again when set 0 is there */
    }
    m->config_gen++;
}

/* ---- The gate --------------------------------------------------------------------------------- */

/* Lifts the gate, or, while (d) shows Nano's frame on the primary, asks for the put-back first. */
static void lift(tp_menu* m) {
    if (!m->pause_on) return;
    if (m->plane >= 0 && m->plane_mech == TP_MECH_PRIMARY) {
        m->lift_wanted = 1;
        return;
    }
    m->pause_on = 0;
    m->lift_wanted = 0;
    repick(m); /* the paths offered change with the gate; syncs the gate */
}

/* The menu goes down: nothing more is shown, the gate lifts. */
static void take_down(tp_menu* m) {
    m->want_shown = 0;
    m->shown_sent = 0;
    if (m->ready >= 0) {
        release(m, m->ready);
        m->ready = -1;
    }
    m->hide_pending = m->plane >= 0;
    lift(m);
}

void tp_menu_connected(tp_menu* m, int64_t now) {
    m->connected = 1;
    m->alive_ns = now;
}

void tp_menu_lost(tp_menu* m) {
    m->connected = 0;
    if (m->rescue) { /* the stage killed a stuck overlay: the CPU menu stays */
        m->ov_shown = m->ov_pause = 0;
        return;
    }
    take_down(m);
    sync_gate(m);
}

/* ---- The overlay's messages ------------------------------------------------------------------- */

void tp_menu_heartbeat(tp_menu* m, int64_t now) { m->alive_ns = now; }

void tp_menu_frame(tp_menu* m, int idx, int64_t now) {
    m->alive_ns = now;
    if (idx < 0 || idx >= TP_MENU_BUFS || m->buf[idx] == TP_BUF_ABSENT) return;
    if (m->rescue) { /* the CPU menu owns the screen: Nano may draw into it again */
        if (m->buf[idx] == TP_BUF_FREE) ev(m, TP_EV_RELEASE, idx);
        return;
    }
    if (idx < m->active_first || idx >= m->active_first + TP_MENU_SET_SIZE) {
        if (m->buf[idx] == TP_BUF_FREE) ev(m, TP_EV_RELEASE, idx); /* drawn for a set no longer used */
        return;
    }
    if (m->buf[idx] != TP_BUF_FREE) return; /* not Nano's to draw into: ignored */
    if (m->ready >= 0) release(m, m->ready); /* superseded before it was put out */
    m->buf[idx] = TP_BUF_READY;
    m->ready = idx;
}

/* A raise from nothing: (d) is tried again. */
static void raise_starts(tp_menu* m) {
    if (!m->want_shown && !m->pause_on) m->primary_refused = 0;
}

void tp_menu_show(tp_menu* m, int64_t now) {
    m->alive_ns = now;
    if (!m->connected) return;
    if (m->rescue) {
        m->ov_shown = 1;
        return;
    }
    raise_starts(m);
    m->want_shown = 1;
    m->shown_sent = 0;
    m->hide_pending = 0;
    repick(m);
    if (m->plane >= 0 && !m->inflight && m->plane_mech == mech_of(m->path)) {
        m->shown_sent = 1; /* still on screen from before the hide took effect */
        ev(m, TP_EV_SHOWN, 0);
    }
}

void tp_menu_hide(tp_menu* m, int64_t now) {
    m->alive_ns = now;
    if (m->rescue) { /* nothing of the overlay's is on screen; a hide lifts its pause too */
        m->ov_shown = m->ov_pause = 0;
        ev(m, TP_EV_HIDDEN, 0);
        return;
    }
    m->want_shown = 0;
    m->shown_sent = 0;
    if (m->ready >= 0) {
        release(m, m->ready);
        m->ready = -1;
    }
    if (m->plane < 0 && !(m->inflight && m->inflight_answer == TP_EV_SHOWN)) {
        ev(m, TP_EV_HIDDEN, 0);
        m->hide_pending = 0;
    } else {
        m->hide_pending = 1;
    }
    lift(m); /* (a), (b), (c): at once; (d): after the put-back */
    sync_gate(m);
}

void tp_menu_pause(tp_menu* m, int on, int64_t now) {
    m->alive_ns = now;
    if (m->rescue) {
        m->ov_pause = on;
        return;
    }
    if (on) {
        const int lifting = m->lift_wanted;
        raise_starts(m);
        m->lift_wanted = 0;
        if (!m->pause_on) {
            const tp_menu_path was = m->path;
            m->pause_on = 1;
            repick(m); /* sends `frozen` itself when the path became (d) */
            if (m->path == TP_MP_D && was == TP_MP_D) ev(m, TP_EV_FROZEN, 0);
        } else if (lifting) {
            tp_menu_frozen_changed(m); /* raised again before the put-back: Nano dropped the picture at its hide */
        }
    } else {
        lift(m);
    }
    sync_gate(m);
}

void tp_menu_frozen_changed(tp_menu* m) {
    if (m->path == TP_MP_D && m->pause_on && !m->rescue) ev(m, TP_EV_FROZEN, 0);
}

/* ---- The CPU Quick Menu ----------------------------------------------------------------------- */

void tp_menu_rescue_connected(tp_menu* m) { m->rescue_connected = 1; }

void tp_menu_rescue_made(tp_menu* m) {
    int i;
    for (i = TP_MENU_RESCUE_FIRST; i < TP_MENU_SLOTS; i++) m->buf[i] = TP_BUF_FREE;
    m->rescue_ready = -1;
    if (is_rescue_slot(m->ready)) m->ready = -1;
}

void tp_menu_rescue_dropped(tp_menu* m) {
    m->rescue_ready = -1;
    forget_bufs(m, TP_MENU_RESCUE_FIRST, TP_RESCUE_BUFS);
}

int tp_menu_rescue_on_screen(const tp_menu* m) {
    return is_rescue_slot(m->plane) || (m->inflight && is_rescue_slot(m->inflight_old));
}

void tp_menu_rescue_frame(tp_menu* m, int idx) {
    int slot;
    if (idx < 0 || idx >= TP_RESCUE_BUFS) return;
    slot = TP_MENU_RESCUE_FIRST + idx;
    if (m->buf[slot] == TP_BUF_HELD) {
        /* Painted in the buffer on screen (the rescue paints its two in turn and did not wait):
         * the plane scans it out as it is. The other buffer, still waiting for its commit, is the
         * older frame: put out now, it would show the cursor a key behind. */
        if (m->plane == slot && is_rescue_slot(m->ready)) {
            release(m, m->ready);
            m->ready = -1;
        }
        if (m->plane == slot && !m->inflight) ev(m, TP_EV_PRESENTED, idx);
        return;
    }
    if (m->buf[slot] != TP_BUF_FREE) return;
    m->buf[slot] = TP_BUF_READY;
    if (!m->rescue) { /* its first frame comes before its `show` */
        if (m->rescue_ready >= 0) release(m, m->rescue_ready);
        m->rescue_ready = slot;
        return;
    }
    if (m->ready >= 0) release(m, m->ready); /* superseded before it was put out */
    m->ready = slot;
}

void tp_menu_rescue_show(tp_menu* m, int64_t now) {
    (void)now;
    if (!m->rescue_connected || m->rescue) return;
    m->primary_refused = 0; /* another buffer, and (c) never shows this menu */
    m->ov_shown = m->want_shown && m->connected;
    m->ov_pause = m->pause_on && !m->lift_wanted && m->connected;
    if (m->ready >= 0) release(m, m->ready); /* the overlay's frame not yet put out */
    m->ready = m->rescue_ready;
    m->rescue_ready = -1;
    if (m->hide_pending) { /* the overlay's menu will not come back under this one */
        m->hide_pending = 0;
        ev(m, TP_EV_HIDDEN, 0);
    }
    m->rescue = 1;
    m->want_shown = 1;
    m->shown_sent = 1; /* `shown` is the overlay's line, and the overlay did not ask */
    m->lift_wanted = 0;
    m->pause_on = 1;   /* nano-144's CPU menu suspends the app: here the gate (2A.5) */
    m->config_gen++;   /* its XBGR8888 on the plane, not the overlay's format: TEST_ONLY first */
    repick(m);
    sync_gate(m);
}

void tp_menu_rescue_hide(tp_menu* m, int64_t now) {
    const int shown = m->ov_shown && m->connected, paused = m->ov_pause && m->connected;
    if (!m->rescue) return;
    m->rescue = 0;
    m->ov_shown = m->ov_pause = 0;
    if (is_rescue_slot(m->ready)) {
        release(m, m->ready);
        m->ready = -1;
    }
    m->want_shown = shown;
    m->shown_sent = 0;
    m->hide_pending = 0;
    m->alive_ns = now; /* the overlay's watchdog starts again from now */
    m->config_gen++;   /* the overlay's format again */
    if (paused) {
        repick(m);
        if (m->path == TP_MP_D) ev(m, TP_EV_FROZEN, 0); /* Nano renders over the game again */
    } else {
        lift(m); /* (d): after the put-back */
    }
    sync_gate(m);
}

void tp_menu_rescue_lost(tp_menu* m, int64_t now) {
    tp_menu_rescue_hide(m, now);
    if (m->rescue_ready >= 0) release(m, m->rescue_ready);
    m->rescue_ready = -1;
    m->rescue_connected = 0;
}

/* ---- Commits ---------------------------------------------------------------------------------- */

static void complete_inflight(tp_menu* m) {
    if (!m->inflight) return;
    m->inflight = 0;
    if (m->inflight_old >= 0) release(m, m->inflight_old);
    m->inflight_old = -1;
    if (m->inflight_answer) ev(m, (tp_menu_ev_kind)m->inflight_answer, 0);
    m->inflight_answer = 0;
}

static void plan_reset(tp_menu_plan* p) {
    memset(p, 0, sizeof(*p));
    p->idx = -1;
}

static int stale(const tp_menu* m) { return m->plane >= 0 && m->plane_mech != mech_of(m->path); }

void tp_menu_plan_game(tp_menu* m, tp_menu_plan* p) {
    plan_reset(p);
    if (m->path != TP_MP_A || stale(m)) return;
    if (m->want_shown && m->ready >= 0) {
        p->touch = 1;
        p->mech = TP_MECH_PLANE;
        p->idx = m->ready;
        p->test_first = m->tested_gen != m->config_gen;
    } else if ((!m->want_shown || rescue_left(m)) && m->plane >= 0) {
        p->touch = 1;
        p->mech = TP_MECH_PLANE;
    }
}

void tp_menu_plan_solo(tp_menu* m, int64_t now, tp_menu_plan* p) {
    int due;
    plan_reset(p);
    if (stale(m)) { /* the path changed under a menu on screen: down by the old mechanism */
        p->touch = 1;
        p->mech = m->plane_mech;
        p->put_back = m->plane_mech == TP_MECH_PRIMARY;
        return;
    }
    if (m->path != TP_MP_A && m->path != TP_MP_B && m->path != TP_MP_D) return;
    due = m->path == TP_MP_B || m->pause_on || !m->connected || m->last_game_ns == 0 ||
          now - m->last_game_ns >= TP_MENU_SILENT_PERIODS * m->frame_period_ns;
    if (!due) return;
    if (m->want_shown && !m->lift_wanted && m->ready >= 0) {
        p->touch = 1;
        p->mech = mech_of(m->path);
        p->idx = m->ready;
        p->test_first = m->tested_gen != m->config_gen;
    } else if ((!m->want_shown || m->lift_wanted || rescue_left(m)) && m->plane >= 0) {
        p->touch = 1;
        p->mech = mech_of(m->path);
        p->put_back = p->mech == TP_MECH_PRIMARY;
    }
}

void tp_menu_plan_modeset(tp_menu* m, tp_menu_plan* p) {
    plan_reset(p);
    if (m->plane < 0 || m->plane_mech == TP_MECH_QUAD) return;
    p->touch = 1;
    p->mech = m->plane_mech;
    p->keep = m->want_shown && !rescue_left(m); /* a menu on its way out does not come back after it */
    p->put_back = m->plane_mech == TP_MECH_PRIMARY;
}

void tp_menu_committed(tp_menu* m, const tp_menu_plan* p, int ok, int blocking, int game, int64_t now) {
    int old, answer = 0;
    if (game) m->last_game_ns = now;
    if (!ok) return;
    complete_inflight(m); /* the kernel took this commit, so the one before it is complete */
    if (game && m->pause_on && m->path == TP_MP_D && !m->rescue) ev(m, TP_EV_FROZEN, 0); /* a flip that beat the gate */
    if (p == NULL || !p->touch) return;
    m->solo_fails = 0;
    old = m->plane;
    if (p->idx >= 0) {
        if (p->mech != TP_MECH_PRIMARY) m->refusals = 0; /* the plane does take the menu */
        if (m->ready == p->idx) m->ready = -1;
        m->buf[p->idx] = TP_BUF_HELD;
        if (p->test_first) m->tested_gen = m->config_gen;
    }
    m->plane = p->idx;
    m->plane_mech = p->mech;
    if (is_rescue_slot(p->idx)) ev(m, TP_EV_PRESENTED, p->idx - TP_MENU_RESCUE_FIRST);
    if (p->idx >= 0 && m->want_shown && !m->shown_sent) {
        answer = TP_EV_SHOWN;
        m->shown_sent = 1;
    }
    if (p->keep && old >= 0) { /* down around a mode set: its frame goes up again after it */
        if (m->ready < 0) {
            m->buf[old] = TP_BUF_READY;
            m->ready = old;
        } else {
            release(m, old);
        }
        old = -1;
    } else if (p->idx < 0 && m->hide_pending) {
        answer = TP_EV_HIDDEN;
        m->hide_pending = 0;
    }
    if (blocking) {
        if (old >= 0 && old != p->idx) release(m, old);
        if (answer) ev(m, (tp_menu_ev_kind)answer, 0);
        if (p->idx < 0 && m->lift_wanted) { /* (d)'s put-back is on screen: the game may go */
            m->lift_wanted = 0;
            m->pause_on = 0;
            repick(m);
        }
    } else {
        m->inflight = 1;
        m->inflight_old = old != p->idx ? old : -1;
        m->inflight_answer = answer;
        m->inflight_ns = now;
    }
    sync_gate(m);
}

void tp_menu_refused(tp_menu* m) {
    m->refusals++;
    if (m->refusals >= TP_MENU_REFUSALS_MAX && !m->demoted) {
        m->demoted = 1;
        repick(m);
    }
}

int tp_menu_solo_failed(tp_menu* m, const tp_menu_plan* p, int64_t now) {
    int down, late;
    if (p == NULL || !p->touch) return 0;
    down = p->idx < 0;
    if (m->solo_fails == 0 || m->solo_fail_down != down || m->solo_fail_mech != p->mech) {
        m->solo_fails = 0;
        m->solo_fail_down = down;
        m->solo_fail_mech = p->mech;
        m->solo_fail_since_ns = now;
    }
    m->solo_fails++;
    late = now - m->solo_fail_since_ns >= TP_MENU_HEARTBEAT_NS;
    if (!late && (m->solo_fails < TP_MENU_SOLO_TRIES || (!down && p->mech != TP_MECH_PRIMARY))) return 0;
    m->solo_fails = 0;
    if (down) { /* as if it went through */
        tp_menu_committed(m, p, 1, 1, 0, now);
        return 1;
    }
    if (p->mech == TP_MECH_PRIMARY)
        m->primary_refused = 1;
    else
        m->demoted = 1;
    repick(m);
    return 0;
}

/* ---- Path (c) --------------------------------------------------------------------------------- */

int tp_menu_quad_idx(const tp_menu* m) {
    if (m->path != TP_MP_C || !m->want_shown || m->rescue) return -1; /* the CPU menu never draws with GL */
    /* The menu is still on a plane from before the path changed: a quad now would make the core forget
     * that plane, and nothing would ever turn it off. The hook's thread takes it down first. */
    if (stale(m)) return -1;
    return m->ready >= 0 ? m->ready : m->plane;
}

void tp_menu_quad_drawn(tp_menu* m, int idx) {
    if (idx < 0) {
        if (m->plane >= 0 && m->plane_mech == TP_MECH_QUAD) {
            release(m, m->plane);
            m->plane = -1;
            if (m->hide_pending) {
                m->hide_pending = 0;
                ev(m, TP_EV_HIDDEN, 0);
            }
        }
        return;
    }
    if (idx >= TP_MENU_BUFS) return;
    if (m->ready == idx) m->ready = -1;
    m->buf[idx] = TP_BUF_HELD;
    if (m->plane >= 0 && m->plane != idx) release(m, m->plane);
    m->plane = idx;
    m->plane_mech = TP_MECH_QUAD;
    if (m->want_shown && !m->shown_sent) {
        m->shown_sent = 1;
        ev(m, TP_EV_SHOWN, 0);
    }
}

/* ---- The hook's thread ------------------------------------------------------------------------ */

static void sooner(int64_t* next, int64_t t) {
    if (*next == 0 || t < *next) *next = t;
}

int tp_menu_tick(tp_menu* m, int64_t now, int64_t* next_ns) {
    int fired = 0;
    const int armed = m->connected && (m->want_shown || m->pause_on) && !m->rescue;
    int64_t next = 0;
    if (armed && now - m->alive_ns >= TP_MENU_HEARTBEAT_NS) {
        fired = 1;
        take_down(m);
        sync_gate(m);
    }
    if (m->inflight && now - m->inflight_ns >= INFLIGHT_SETTLE_PERIODS * m->frame_period_ns)
        complete_inflight(m); /* the game stopped committing: its last one completed long ago */
    if (m->hide_pending && m->plane >= 0 && m->plane_mech == TP_MECH_QUAD && m->last_game_ns != 0 &&
        now - m->last_game_ns >= TP_MENU_SILENT_PERIODS * m->frame_period_ns)
        tp_menu_quad_drawn(m, -1); /* (c) and no swap since the hide: nothing more of ours is drawn */
    if (m->connected && (m->want_shown || m->pause_on) && !m->rescue) sooner(&next, m->alive_ns + TP_MENU_HEARTBEAT_NS);
    if (m->inflight) sooner(&next, m->inflight_ns + INFLIGHT_SETTLE_PERIODS * m->frame_period_ns);
    if (m->hide_pending && m->plane_mech == TP_MECH_QUAD)
        sooner(&next, (m->last_game_ns ? m->last_game_ns : now) + TP_MENU_SILENT_PERIODS * m->frame_period_ns);
    {
        tp_menu_plan p;
        tp_menu_plan_solo(m, now, &p);
        if (p.touch) {
            sooner(&next, now);
        } else if ((m->path == TP_MP_A || m->path == TP_MP_D) &&
                   ((m->want_shown && m->ready >= 0) || ((!m->want_shown || rescue_left(m)) && m->plane >= 0))) {
            /* waiting for the game to go silent */
            sooner(&next, m->last_game_ns + TP_MENU_SILENT_PERIODS * m->frame_period_ns);
        }
    }
    *next_ns = next;
    return fired;
}
