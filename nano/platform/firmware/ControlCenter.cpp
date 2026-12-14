/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */


// The firmware's Control Center seam (platform/seams/ControlCenter.h, CU-DUAL-PANEL-6): the Android
// calls NanoControlCenter.cpp made itself before the seam, moved here unchanged.
#define LOG_TAG "GammaOSNano"

#include "platform/seams/ControlCenter.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include <cutils/properties.h>
#include <gui/SurfaceComposerClient.h>
#include <utils/Log.h>

namespace nanoseam {
namespace controlcenter {
namespace {

void shellCmd(const char* cmd) {
    FILE* f = popen(cmd, "r");
    if (f) pclose(f);
}

// Resolve the "-d <physId> " argument for `screencap` so a Control Center screenshot captures the
// CONTENT panel (where the launched app plays), not the CC's own panel. On a dual-screen device the
// CC dashboard renders on the secondary panel, which is exactly `screencap`'s default target
// (getPhysicalDisplayIds().front()); the launched app is pinned to the PRIMARY panel (the port named
// by persist.gammaos.nano.primary_display, e.g. port 1 = the top DS screen on the RG DS). So without
// -d the shot is of the CC itself. Return "-d <value> " for the primary/content display, or an empty
// string on a single-screen device (default capture is already correct) or if resolution fails.
std::string contentScreencapArg() {
    const std::vector<android::PhysicalDisplayId> ids =
            android::SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.size() < 2) return "";                    // single physical screen: default is correct
    const uint64_t defaultVal = ids.front().value;    // == the panel screencap grabs with no -d (the CC)
    const int primaryPort = property_get_int32("persist.gammaos.nano.primary_display", 0);
    uint64_t target = 0; bool found = false;
    // Prefer the display whose port holds the primary/XMB panel (where apps are pinned). Never pick
    // the default (CC) panel here - that is the bug we are fixing.
    for (const android::PhysicalDisplayId& pid : ids)
        if ((int)pid.getPort() == primaryPort && pid.value != defaultVal) {
            target = pid.value; found = true; break;
        }
    // Fallback (primary_display unset/misconfigured): any physical display that is NOT the default.
    if (!found)
        for (const android::PhysicalDisplayId& pid : ids)
            if (pid.value != defaultVal) { target = pid.value; found = true; break; }
    if (!found) return "";
    char buf[48];
    snprintf(buf, sizeof(buf), "-d %llu ", (unsigned long long)target);
    ALOGI("nano CC: screenshot -> content display %llu (primaryPort=%d, CC/default=%llu)",
          (unsigned long long)target, primaryPort, (unsigned long long)defaultVal);
    return buf;
}

}  // namespace

bool readVolume(Volume* out) {
    // media_session prints, among its verbose [V] lines: "volume is <CUR> in range [<MIN>..<MAX>]".
    // MIN is the stream's min volume (usually 0 but non-zero on absolute-volume / vendor routes), so
    // parse all three; on any parse miss keep the previous values so the slider never snaps.
    FILE* d = popen("cmd media_session volume --stream 3 --get 2>/dev/null", "r");
    if (!d) return false;
    bool ok = false;
    char line[256];
    while (fgets(line, sizeof(line), d)) {
        char* p = strstr(line, "volume is ");
        if (!p) continue;
        int cur = -1, lo = -1, hi = -1;
        if (sscanf(p, "volume is %d in range [%d..%d]", &cur, &lo, &hi) == 3 && hi > lo && cur >= lo) {
            out->cur = cur;
            out->min = lo;
            out->max = hi;
            ok = true;
        }
        break;
    }
    pclose(d);
    return ok;
}

// Push a media_session volume --set. This forks a shell + does a binder round-trip to system_server
// (tens of ms), so callers DEBOUNCE it.
void setVolume(int level) {
    char c[96];
    snprintf(c, sizeof(c), "cmd media_session volume --stream 3 --set %d 2>/dev/null", level);
    shellCmd(c);
}

// Multi-volume (per-display media volume): enabled when the vendor prop is on and dualstack is not
// active. When on, read the per-display map (Settings.Global "gammaos_audio_display_volume_map",
// format "displayId=vol;.."); display 0 = bottom screen, display 2 = top screen (0..15, same range as
// STREAM_MUSIC). STREAM_MUSIC (the master) already equals max(per-display).
bool readPanelVolumes(int master, int max, int* bottom, int* top) {
    const bool mv = property_get_bool("persist.gammaos.audio.multivolume", false)
                    && !property_get_bool("sys.gammaos.dualstack.active", false);
    if (!mv) return false;
    int bot = master, tp = master;   // fall back to the master until a map entry is seen
    FILE* m = popen("settings get global gammaos_audio_display_volume_map 2>/dev/null", "r");
    if (m) {
        char s[256] = {};
        if (fgets(s, sizeof(s), m)) {
            char* save = nullptr;
            for (char* tok = strtok_r(s, ";\r\n ", &save); tok; tok = strtok_r(nullptr, ";\r\n ", &save)) {
                int id = -1, v = -1;
                if (sscanf(tok, "%d=%d", &id, &v) == 2 && v >= 0 && v <= max) {
                    if (id == 0) bot = v; else if (id == 2) tp = v;   // reject an out-of-range/corrupt map entry
                }
            }
        }
        pclose(m);
    }
    *bottom = bot;
    *top = tp;
    return true;
}

// Write the per-display media volume map (Settings.Global "gammaos_audio_display_volume_map"), which
// AudioService's ContentObserver applies live: display 0 = bottom screen, display 2 = top screen, each
// 0..15 (same range as STREAM_MUSIC). Forky (a settings binder round-trip), so callers debounce during
// a drag and flush the final value on release.
void setPanelVolumes(int bottom, int top) {
    char c[160];
    snprintf(c, sizeof(c),
             "settings put global gammaos_audio_display_volume_map '0=%d;2=%d' 2>/dev/null", bottom, top);
    shellCmd(c);
}

// The CC renders on the BOTTOM panel; on the RG DS that panel is driven by the "backlight" node and
// the TOP (game) panel by "backlight1" (the sysfs naming does NOT match the SF primary/secondary
// ordering). Flip via persist.gammaos.nano.cc.bl_bottom / bl_top if wrong.
std::string backlightName(bool bottom) {
    char v[PROPERTY_VALUE_MAX] = {};
    if (bottom) property_get("persist.gammaos.nano.cc.bl_bottom", v, "backlight");
    else        property_get("persist.gammaos.nano.cc.bl_top",    v, "backlight1");
    return v;
}

// The bottom panel's digitizer (the dashboard's touches) and the top one's (a tap there hands the
// controller back to the top app): gt9xx-0 and gt9xx-1 on the RG DS.
std::string touchName(bool bottom) {
    char v[PROPERTY_VALUE_MAX] = {};
    if (bottom) property_get("persist.gammaos.nano.cc.touchdev", v, "gt9xx-0");
    else        property_get("persist.gammaos.nano.cc.topdev",   v, "gt9xx-1");
    return v;
}

bool canScreenshot() { return true; }

// Capture the CONTENT panel (the launched app on the other screen), NOT the CC's own panel (see
// contentScreencapArg).
void screenshot() {
    const std::string cmd =
        "mkdir -p /sdcard/Pictures/Screenshots 2>/dev/null; screencap " + contentScreencapArg() +
        "-p /sdcard/Pictures/Screenshots/Screenshot_$(date +%Y%m%d_%H%M%S).png 2>/dev/null";
    shellCmd(cmd.c_str());
}

}  // namespace controlcenter
}  // namespace nanoseam
