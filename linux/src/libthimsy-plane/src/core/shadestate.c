/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/shadestate.h"

#include <stdio.h>
#include <string.h>

void tp_shade_init(tp_shade_state* s, int mali_g31) {
    memset(s, 0, sizeof(*s));
    s->path = TP_PATH_S1;
    s->status = GS_STATUS_OK;
    s->frame_period_ns = 16666667;
    /* overlay.md 7: the menu's cap is 30 Hz, 20 Hz on Mali-G31. */
    s->reshade_interval_ns = mali_g31 ? 50000000 : 33333333;
}

int tp_shade_wanted(const ts_settings* st, const char** why) {
    *why = "";
    if (!st->enabled || st->type == GS_TYPE_OFF) {
        *why = "off";
        return 0;
    }
    if (st->type == GS_TYPE_UNKNOWN) {
        *why = "unknown shader type";
        return 0;
    }
    if (st->crop_skipped) {
        *why = "no app launched, or 4x3.exclude or 4x3.window leaves this game alone";
        return 0;
    }
    if (gs_type_is_custom(st->type) && st->bundle[0] == '\0') {
        *why = st->custom_preset[0] ? "the preset is not compiled yet" : "no custom preset chosen";
        return 0;
    }
    return 1;
}

tp_action tp_shade_flip_action(const tp_shade_state* s, const ts_settings* st, int have_display, int fb_known) {
    const char* why;
    if (s->path != TP_PATH_S1 || s->owned_by_sdl) return TP_DO_PASS;
    if (!tp_shade_wanted(st, &why)) return TP_DO_PASS;
    if (!have_display || !fb_known) return TP_DO_PASS;
    return TP_DO_SHADE;
}

tp_action tp_shade_swap_action(const tp_shade_state* s, const ts_settings* st) {
    const char* why;
    if (s->path != TP_PATH_S2 || s->owned_by_sdl) return TP_DO_PASS;
    return tp_shade_wanted(st, &why) ? TP_DO_SHADE : TP_DO_PASS;
}

void tp_shade_demote(tp_shade_state* s, tp_shade_path to, const char* reason) {
    if (to <= s->path) return;
    s->path = to;
    snprintf(s->reason, sizeof(s->reason), "%s", reason ? reason : "");
}

void tp_shade_note_flip(tp_shade_state* s, int64_t now, int shaded) {
    s->last_flip_ns = now;
    s->ring_on_screen = shaded;
    if (shaded) {
        s->last_shaded_ns = now;
        s->frame_count++;
    }
}

void tp_shade_note_settings(tp_shade_state* s, int64_t now, int on) {
    if (on) s->disabled_since_ns = 0;
    else if (s->disabled_since_ns == 0) s->disabled_since_ns = now;
}

void tp_shade_note_compiled(tp_shade_state* s, uint32_t settings_generation) {
    s->settings_shown = settings_generation - 1;
}

int tp_shade_should_reshade(const tp_shade_state* s, int64_t now, uint32_t settings_generation, int on) {
    if (s->path != TP_PATH_S1 || s->owned_by_sdl) return 0;
    if (s->last_flip_ns == 0) return 0;                      /* no game frame yet */
    if (s->settings_shown == settings_generation) return 0;  /* the screen is current */
    if (now - s->last_flip_ns < 2 * s->frame_period_ns) return 0; /* the game's flips will show it */
    if (s->last_reshade_ns != 0 && now - s->last_reshade_ns < s->reshade_interval_ns) return 0;
    /* Off, with the game's own frame on screen: nothing to show and nothing to put back, so no
     * modeset (a game.package or 4x3.exclude write while shaders are off changes nothing on screen,
     * and once O2 exists the primary may hold Nano's frame under the Quick Menu). Turning the
     * shader off while a hook buffer is on screen still needs a commit: the game's frame goes back. */
    if (!on && !s->ring_on_screen) return 0;
    return 1;
}

int tp_shade_should_free_s2(const tp_shade_state* s, int64_t now, int on) {
    if (on || s->disabled_since_ns == 0) return 0;
    return now - s->disabled_since_ns >= TP_FREE_AFTER_NS;
}

void tp_shade_note_teardown(tp_shade_state* s) {
    s->last_flip_ns = 0; /* no game frame of the new set yet: nothing to re-shade */
    s->last_reshade_ns = 0;
    s->ring_on_screen = 0;
    s->resources_live = 0;
}

int tp_shade_should_free(const tp_shade_state* s, int64_t now) {
    if (!s->resources_live || s->disabled_since_ns == 0 || s->ring_on_screen) return 0;
    return now - s->disabled_since_ns >= TP_FREE_AFTER_NS;
}

int tp_shade_report_line(const tp_shade_state* s, char* out, size_t cap) {
    char status[32];
    char reason[TP_REASON_MAX];
    size_t i;
    gs_status_format(s->status, s->status_passes, 0, status, sizeof(status));
    snprintf(reason, sizeof(reason), "%s", s->reason);
    for (i = 0; reason[i]; i++)
        if (reason[i] == '\n' || reason[i] == '\r') reason[i] = ' ';
    return snprintf(out, cap, "shader %s %s\n", status, reason);
}

int tp_panel_rotation(const char* env_value) {
    long v = 0;
    int sign = 1;
    int digits = 0;
    const char* p = env_value;
    if (p == NULL) return 0;
    if (*p == '-') {
        sign = -1;
        p++;
    }
    while (*p >= '0' && *p <= '9' && digits < 6) {
        v = v * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (digits == 0 || *p != '\0') return 0;
    v *= sign;
    if (v % 90 != 0) return 0;
    v %= 360;
    if (v < 0) v += 360;
    /* The session's value turns the picture counter-clockwise (RetroArch's video_rotation); the
     * shader's rotation is the clockwise turn from picture to panel (shade_core.h). */
    return (int)((360 - v) % 360);
}

int tp_plane_rotation_cw(uint64_t drm_rotation) {
    /* DRM_MODE_ROTATE_0/90/180/270 are bits 0-3, counter-clockwise (drm_mode.h). A plane turning
     * its buffer 90 degrees counter-clockwise shows a picture the hook would otherwise turn 270
     * clockwise, and so on. Both reflections together (bits 4 and 5) are half a turn, the form a plane
     * without ROTATE_180 takes (VOP2's). */
    if ((drm_rotation & 0x30u) == 0x30u && (drm_rotation & 1u)) return 180;
    if (drm_rotation & 2u) return 270;
    if (drm_rotation & 4u) return 180;
    if (drm_rotation & 8u) return 90;
    return 0;
}
