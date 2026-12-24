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

// GammaOS Nano - IPTV live channel browser (a nano addition).
//
// Channels are parsed from the community-maintained Free-TV/IPTV playlist
// (https://github.com/Free-TV/IPTV). The raw m3u8 is downloaded once through the Http seam,
// cached under /data, and refreshed every 24h; a failed refresh keeps the existing cache
// so the list stays usable offline. The browser is a two-level tree: Group (the m3u
// group-title - a country or content group) -> alphabetical sub-bucket (only for large
// groups) -> Channels, which keeps long lists navigable. Activating a channel streams its
// HLS URL through the video player (openIptvStream). Channels that point at YouTube/Twitch
// pages (not direct streams this device can play) are filtered out. First use is gated by a
// content disclaimer; the entry can be hidden from Settings > Video Settings.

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
#include <unistd.h>

#include <android/log.h>
#include <cutils/properties.h>
#define ILOGI(...) __android_log_print(ANDROID_LOG_INFO, "GammaOSNano", __VA_ARGS__)
#define ILOGW(...) __android_log_print(ANDROID_LOG_WARN, "GammaOSNano", __VA_ARGS__)

namespace android {

static const char* kIptvDefaultUrl = "https://raw.githubusercontent.com/Free-TV/IPTV/master/playlist.m3u8";

// Streams this device cannot play: YouTube / Twitch are web pages, not direct HLS.
static bool iptvUnplayable(const std::string& url) {
    return url.find("youtube.com") != std::string::npos
        || url.find("youtu.be")    != std::string::npos
        || url.find("twitch.tv")   != std::string::npos;
}
// A group of up to 150 lists its channels directly, a larger one in buckets of 110.
static const streamlist::Rules kIptvRules = {false, "Other", 60000, 150, 110, iptvUnplayable};

// The list goes on the screen.
void NanoMenu::iptvPublish(streamlist::List& list) {
    {
        std::lock_guard<std::mutex> lk(mIptvMutex);
        mIptvChannels = std::move(list.entries);
        mIptvCats = std::move(list.groups);
        mIptvStatus.clear();
    }
    mIptvReady.store(true);
    mIptvDirty.store(true);
    mStreamLists.fetch_add(1);   // an open search looks again
    requestFrame();
}

// Runs on its own thread, and a download can outlast the menu (the home leaves for a game): nothing of the
// menu's is used once quit() says so.
void NanoMenu::iptvFetchThreadFunc(const std::function<bool()>& quit) {
    unlink("/data/system/nano_iptv.m3u");   // the iptv-org list of early versions
    char typed[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.iptv.url", typed, "");
    const streamlist::Files files = {"/data/system/nano_iptv_ftv.m3u8", "/data/system/nano_iptv_ftv.m3u8.tmp",
                                     "/data/system/nano_iptv_ftv.url"};
    // Android: "curl -s -L --max-time 30 -A gammaos-nano-iptv -o DST URL"; Linux: libcurl.
    const auto fetch = [&quit](const std::string& url, const std::string& dst, bool* answered) {
        return mediafetch::fetchList(url, dst, mediafetch::kIptvUserAgent, 64, false, quit, answered);
    };
    const streamlist::Result r = streamlist::refresh(files, kIptvRules, streamlist::address(typed, kIptvDefaultUrl),
            time(nullptr), mIptvReady.load(), fetch, [this](streamlist::List& list) { iptvPublish(list); }, quit);
    if (quit()) return;
    if (r.refreshed) {
        ILOGI("NanoMenu: IPTV playlist refreshed%s", r.changed ? " (URL changed)" : "");
    } else if (r.failed) {
        ILOGW("NanoMenu: IPTV refresh failed (keeping the saved list)");
    }
    if (!r.shown) {
        std::lock_guard<std::mutex> lk(mIptvMutex);
        mIptvStatus = r.answered ? "Could not read the channel list."
                                : "No network connection. Connect to the Internet and try again.";
        mIptvDirty.store(true);
    } else if (r.failed && r.changed) {
        mIptvRefused.store(true);
        mIptvDirty.store(true);
    }
    mIptvScanRunning.store(false);
    requestFrame();
}

void NanoMenu::iptvFetchAsync() {
    bool expected = false;
    if (!mIptvScanRunning.compare_exchange_strong(expected, true)) return;
    mIptvRefused.store(false);
    if (!mIptvReady.load()) {   // before the worker runs: what it finds stays, and an old error goes
        std::lock_guard<std::mutex> lk(mIptvMutex);
        mIptvStatus = "Loading channel list...";
    }
    std::thread([this, running = mWorkerExit.enter(), quit = mWorkerExit.quitAsker()] {
        iptvFetchThreadFunc(quit);
    }).detach();
}

// Render thread: live toggle-hide for the Video column + rebuild the open groups screen.
void NanoMenu::iptvDrain() {
    int en = property_get_bool("persist.gammaos.nano.iptv", true) ? 1 : 0;
    if (mIptvEnabledCache < 0) mIptvEnabledCache = en;
    else if (en != mIptvEnabledCache) { mIptvEnabledCache = en; mPs3CatsStale = true; }

    if (!mIptvDirty.load()) return;
    if (mPs3Stack.empty()) return;
    Ps3Level& top = mPs3Stack.back();
    if (top.screenKind != IPTV_GROUPS) return;   // keep the flag set until the screen is on top
    mIptvDirty.store(false);
    // The highlight stays on its group: a new list has others before it.
    const auto what = [](const Ps3Item& it) { return it.payloadStr + "\n" + it.label; };
    const int was = top.sel;
    const std::string keep = was >= 0 && was < (int)top.items.size() ? what(top.items[was]) : std::string();
    buildIptvCategoriesScreen(top);
    top.sel = listmove::highlightedRow(top.items, what, keep, was);
    if (mIptvRefused.exchange(false)) showXmbMessage(trDyn("IPTV"), trDyn("Could not read the channel list."));
}

static std::string iptvCount(int n) {
    char v[64];
    snprintf(v, sizeof(v), "%d %s", n, trDyn(n == 1 ? "Channel" : "Channels"));
    return v;
}

// A group's rows: its buckets, or the channels of one of them. mIptvMutex is held.
void NanoMenu::iptvRows(const streamlist::Group& g, int bucket, Ps3Level& out) {
    const GLuint tex = iconTexForIcon(4), nm = nmapForIcon(4);
    if (bucket < 0) {
        for (size_t k = 0; k < g.buckets.size(); k++) {
            const streamlist::Bucket& b = g.buckets[k];
            Ps3Item it; it.label = b.name; it.kind = PS3_IPTV_COUNTRY; it.b = (int)k;
            it.payloadStr = g.title + "\n" + b.name;
            it.value = iptvCount((int)b.entries.size());
            it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
            out.items.push_back(std::move(it));
        }
        return;
    }
    for (int si : g.buckets[bucket].entries) {
        const streamlist::Entry& s = mIptvChannels[si];
        Ps3Item it; it.label = s.name; it.kind = PS3_IPTV_CHANNEL; it.a = si;
        it.payloadStr = s.url; it.desc = g.title;   // the group: carried into the stream queue / playlist entry
        it.value = "Live";
        it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(std::move(it));
    }
}

// IPTV root screen: the groups. (screenKind IPTV_GROUPS so iptvDrain rebuilds it as the worker publishes.)
void NanoMenu::buildIptvCategoriesScreen(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.title = "IPTV"; out.screenKind = IPTV_GROUPS;
    std::lock_guard<std::mutex> lk(mIptvMutex);
    if (mIptvCats.empty()) {
        Ps3Item it; it.label = mIptvStatus.empty() ? "Loading channel list..." : mIptvStatus;
        it.kind = PS3_GS_FIELD; it.a = -1;
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.6f;
        out.items.push_back(it);
        return;
    }
    const GLuint tex = iconTexForIcon(4), nm = nmapForIcon(4);
    for (const streamlist::Group& g : mIptvCats) {
        Ps3Item it; it.label = g.title; it.kind = PS3_IPTV_GROUP;
        it.value = iptvCount(g.total);
        it.iconTex = tex; it.nmapTex = nm; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(std::move(it));
    }
}

// The menu a group's or a bucket's row opens. The row is looked up by its names: a new list may have come
// since its menu was made, and its place there is another group's now.
void NanoMenu::buildIptvSubmenu(const Ps3Item& row, Ps3Level& out) {
    const bool part = row.kind == PS3_IPTV_COUNTRY;
    const std::string title = part ? row.payloadStr.substr(0, row.payloadStr.find('\n')) : row.label;
    out.items.clear(); out.sel = 0; out.screenKind = GS_NONE; out.title = title;
    std::lock_guard<std::mutex> lk(mIptvMutex);
    const streamlist::Place at = streamlist::placeOf(mIptvCats, title, part ? row.label : std::string(), row.b);
    if (at.group < 0) {   // gone from the new list
        Ps3Item it; it.label = "No channels"; it.kind = PS3_GS_FIELD; it.a = -1;
        it.iconR = it.iconG = it.iconB = 0.6f;
        out.items.push_back(it);
        return;
    }
    const streamlist::Group& g = mIptvCats[at.group];
    if (!part && g.buckets.size() > 1) { iptvRows(g, -1, out); return; }
    if (!g.buckets[at.bucket].name.empty()) out.title += " - " + g.buckets[at.bucket].name;
    iptvRows(g, at.bucket, out);
}

// Disclaimer-passed entry: have the list looked at and slide in the groups screen.
void NanoMenu::iptvOpen() {
    iptvFetchAsync();
    std::vector<Ps3Item> ps = ps3CurItems();
    int pSel = ps3CurSel();
    Ps3Level lvl; buildIptvCategoriesScreen(lvl); mPs3Stack.push_back(lvl);
    mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

} // namespace android
