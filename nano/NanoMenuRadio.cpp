/*
 * Copyright (C) 2026 GammaOS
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

// GammaOS Nano - Internet Radio station browser (a nano addition, Music category).
//
// The audio analog of the IPTV browser (see NanoMenuIptv.cpp). Stations are parsed from a
// community-maintained m3u (default the Pulham "Internet Radio HQ URL" list). The raw m3u is
// downloaded once through the Http seam, cached under /data, and refreshed every 24h; a failed refresh
// keeps the existing cache so the list stays usable offline. The user can override the playlist
// URL from Settings > Music Settings. Stations are grouped by the m3u group-title; a list with no
// group-titles becomes a single "All Stations" group split into alphabetical buckets so the long
// list stays navigable. Activating a station streams its URL through the MUSIC player
// (openRadioStation) so it gets the Now-Playing screen, visualizers and background playback.
// First use is gated by a content disclaimer; the entry can be hidden from Settings > Music
// Settings.

#include "NanoMenu.h"
#include "NanoMenuPS3.h"
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoListMove.h"  // the highlight stays on its row when a new list comes
#include "NanoMediaFetch.h" // the list fetch through the Http seam (CU-MEDIA-APPS)
#include "NanoStreamList.h" // reading, grouping and refreshing the list

#include <functional>
#include <mutex>
#include <stdio.h>
#include <string>
#include <thread>
#include <time.h>

#include <android/log.h>
#include <cutils/properties.h>
#define RADLOGI(...) __android_log_print(ANDROID_LOG_INFO, "GammaOSNano", __VA_ARGS__)
#define RADLOGW(...) __android_log_print(ANDROID_LOG_WARN, "GammaOSNano", __VA_ARGS__)

namespace android {

static const char* kRadioDefaultUrl =
    "https://github.com/Pulham/Internet-Radio-HQ-URL-playlists/raw/refs/heads/main/Radio%20Stations.m3u";
// Bare addresses are stations too; a group of up to 80 lists them directly, a larger one in buckets of 60.
static const streamlist::Rules kRadioRules = {true, "All Stations", 20000, 80, 60, nullptr};

// The list goes on the screen.
void NanoMenu::radioPublish(streamlist::List& list) {
    {
        std::lock_guard<std::mutex> lk(mRadioMutex);
        mRadioStations = std::move(list.entries);
        mRadioCats = std::move(list.groups);
        mRadioStatus.clear();
    }
    mRadioReady.store(true);
    mRadioDirty.store(true);
    mStreamLists.fetch_add(1);   // an open search looks again
    requestFrame();
}

// Runs on its own thread, and a download can outlast the menu (the home leaves for a game): nothing of the
// menu's is used once quit() says so.
void NanoMenu::radioFetchThreadFunc(const std::function<bool()>& quit) {
    char typed[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.radio.url", typed, "");
    const streamlist::Files files = {"/data/system/nano_radio.m3u", "/data/system/nano_radio.m3u.tmp",
                                     "/data/system/nano_radio.url"};
    // Android: "curl -s -L --max-time 30 -A gammaos-nano-radio -o DST URL"; Linux: libcurl.
    const auto fetch = [&quit](const std::string& url, const std::string& dst, bool* answered) {
        return mediafetch::fetchList(url, dst, mediafetch::kRadioUserAgent, 16, true, quit, answered);
    };
    const streamlist::Result r = streamlist::refresh(files, kRadioRules, streamlist::address(typed, kRadioDefaultUrl),
            time(nullptr), mRadioReady.load(), fetch, [this](streamlist::List& list) { radioPublish(list); }, quit);
    if (quit()) return;
    if (r.refreshed) {
        RADLOGI("NanoMenu: radio playlist refreshed%s", r.changed ? " (URL changed)" : "");
    } else if (r.failed) {
        RADLOGW("NanoMenu: radio refresh failed (keeping the saved list)");
    }
    if (!r.shown) {
        std::lock_guard<std::mutex> lk(mRadioMutex);
        mRadioStatus = r.answered ? "Could not read the station list."
                                : "No network connection. Connect to the Internet and try again.";
        mRadioDirty.store(true);
    } else if (r.failed && r.changed) {
        mRadioRefused.store(true);
        mRadioDirty.store(true);
    }
    mRadioScanRunning.store(false);
    requestFrame();
}

void NanoMenu::radioFetchAsync() {
    bool expected = false;
    if (!mRadioScanRunning.compare_exchange_strong(expected, true)) return;
    mRadioRefused.store(false);
    if (!mRadioReady.load()) {   // before the worker runs: what it finds stays, and an old error goes
        std::lock_guard<std::mutex> lk(mRadioMutex);
        mRadioStatus = "Loading station list...";
    }
    std::thread([this, running = mWorkerExit.enter(), quit = mWorkerExit.quitAsker()] {
        radioFetchThreadFunc(quit);
    }).detach();
}

// Render thread: live toggle-hide for the Music column + rebuild the open stations screen.
void NanoMenu::radioDrain() {
    int en = property_get_bool("persist.gammaos.nano.radio", true) ? 1 : 0;
    if (mRadioEnabledCache < 0) mRadioEnabledCache = en;
    else if (en != mRadioEnabledCache) { mRadioEnabledCache = en; mPs3CatsStale = true; }

    if (!mRadioDirty.load()) return;
    if (mPs3Stack.empty()) return;
    Ps3Level& top = mPs3Stack.back();
    if (top.screenKind != RADIO_STATIONS) return;   // keep the flag set until the screen is on top
    mRadioDirty.store(false);
    // The highlight stays on its group, bucket or station: a new list has others before it.
    const auto what = [](const Ps3Item& it) { return it.payloadStr + "\n" + it.label; };
    const int was = top.sel;
    const std::string keep = was >= 0 && was < (int)top.items.size() ? what(top.items[was]) : std::string();
    buildRadioRootScreen(top);
    top.sel = listmove::highlightedRow(top.items, what, keep, was);
    if (mRadioRefused.exchange(false)) showXmbMessage(trDyn("Internet Radio"), trDyn("Could not read the station list."));
}

static std::string radioCount(int n) {
    char v[64];
    snprintf(v, sizeof(v), "%d %s", n, trDyn(n == 1 ? "Station" : "Stations"));
    return v;
}

// A group's rows: its buckets, or the stations of one of them. mRadioMutex is held.
void NanoMenu::radioRows(const streamlist::Group& g, int bucket, Ps3Level& out) {
    const GLuint tex = iconTexForIcon(3), nm = nmapForIcon(3);
    if (bucket < 0) {
        for (size_t k = 0; k < g.buckets.size(); k++) {
            const streamlist::Bucket& b = g.buckets[k];
            Ps3Item it; it.label = b.name; it.kind = PS3_RADIO_BUCKET; it.b = (int)k;
            it.payloadStr = g.title + "\n" + b.name;
            it.value = radioCount((int)b.entries.size());
            it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
            out.items.push_back(std::move(it));
        }
        return;
    }
    for (int si : g.buckets[bucket].entries) {
        const RadioStation& s = mRadioStations[si];
        Ps3Item it; it.label = s.name; it.kind = PS3_RADIO_STATION; it.a = si;
        it.payloadStr = s.url; it.desc = g.title; it.value = "Live";
        it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(std::move(it));
    }
}

// Internet Radio root screen. Collapses sensibly: a single group with a single bucket lists its
// stations directly; a single group with several buckets lists the buckets; multiple groups list
// the groups. (screenKind RADIO_STATIONS so radioDrain rebuilds it as the worker publishes.)
void NanoMenu::buildRadioRootScreen(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.title = "Internet Radio"; out.screenKind = RADIO_STATIONS;
    std::lock_guard<std::mutex> lk(mRadioMutex);
    if (mRadioCats.empty()) {
        Ps3Item it; it.label = mRadioStatus.empty() ? "Loading station list..." : mRadioStatus;
        it.kind = PS3_GS_FIELD; it.a = -1;
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.6f;
        out.items.push_back(it);
        return;
    }
    if (mRadioCats.size() == 1) {
        radioRows(mRadioCats[0], mRadioCats[0].buckets.size() == 1 ? 0 : -1, out);
        return;
    }
    const GLuint tex = iconTexForIcon(3), nm = nmapForIcon(3);
    for (const streamlist::Group& g : mRadioCats) {
        Ps3Item it; it.label = g.title; it.kind = PS3_RADIO_GROUP;
        it.value = radioCount(g.total);
        it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(std::move(it));
    }
}

// The menu a group's or a bucket's row opens. The row is looked up by its names: a new list may have come
// since its menu was made, and its place there is another group's now.
void NanoMenu::buildRadioSubmenu(const Ps3Item& row, Ps3Level& out) {
    const bool part = row.kind == PS3_RADIO_BUCKET;
    const std::string title = part ? row.payloadStr.substr(0, row.payloadStr.find('\n')) : row.label;
    out.items.clear(); out.sel = 0; out.screenKind = GS_NONE; out.title = title;
    std::lock_guard<std::mutex> lk(mRadioMutex);
    const streamlist::Place at = streamlist::placeOf(mRadioCats, title, part ? row.label : std::string(), row.b);
    if (at.group < 0) {   // gone from the new list
        Ps3Item it; it.label = "No stations"; it.kind = PS3_GS_FIELD; it.a = -1;
        it.iconR = it.iconG = it.iconB = 0.6f;
        out.items.push_back(it);
        return;
    }
    const streamlist::Group& g = mRadioCats[at.group];
    if (!part && g.buckets.size() > 1) { radioRows(g, -1, out); return; }
    if (!g.buckets[at.bucket].name.empty()) out.title += " - " + g.buckets[at.bucket].name;
    radioRows(g, at.bucket, out);
}

// Disclaimer-passed entry: have the list looked at and slide in the stations screen.
void NanoMenu::radioOpen() {
    radioFetchAsync();
    std::vector<Ps3Item> ps = ps3CurItems();
    int pSel = ps3CurSel();
    Ps3Level lvl; buildRadioRootScreen(lvl); mPs3Stack.push_back(lvl);
    mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

} // namespace android
