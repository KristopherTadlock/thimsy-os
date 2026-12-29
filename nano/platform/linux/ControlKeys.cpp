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

// Control keys on Linux: see ControlKeys.h.

#define LOG_TAG "ThimsyControlKeys"

#include "ControlKeys.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "thimsy/padd_protocol.h"   // kDockWakeVerb

extern char** environ;

namespace nanolinux {
namespace controlkeys {

// The table. Every row is also a row of tools/nano-tree/control-keys.json (test_control_keys.py
// checks both ways); keep one row per line in this exact form.
// BEGIN control-keys
const Row kControlRows[] = {
    {"sys.gammaos.nano.dosleep", "1", Action::Session, "sleep", "0"},
    {"sys.gammaos.nano.dowake", "1", Action::Reset, "", "0"},
    // Replaced by SEAM-SYS's fragment rows: the session requests perf:fixed-on and perf:fixed-off (S-4b).
    {"sys.gammaos.nano.fixedperf", "1", Action::Hook, "fixedperf-on", ""},
    {"sys.gammaos.nano.fixedperf", "0", Action::Hook, "fixedperf-off", ""},
    {"sys.gammaos.nano.do_launch", "1", Action::Launch, "", ""},
    {"service.bootanim.nano_retroarch", "1", Action::Launch, "", ""},
    {"sys.gammaos.nano.drm_active", "1", Action::FirstFrame, "", ""},
    {"sys.gammaos.ota.prestage", "1", Action::Refuse, "", ""},
    {"ctl.start", "", Action::Refuse, "", ""},
    {"ctl.stop", "", Action::Refuse, "", ""},
    {"ctl.restart", "", Action::Refuse, "", ""},
    {"service.bootanim.nano_action", "", Action::Refuse, "", ""},
    {"service.bootanim.nano_action", "reboot", Action::Session, "reboot", ""},
    {"service.bootanim.nano_action", "shutdown", Action::Session, "poweroff", ""},
    {"sys.gammaos.bt_autopair", "", Action::Refuse, "", ""},
    {"sys.gammaos.nano.qs_summon", "1", Action::Refuse, "", ""},
    {"sys.gammaos.nano.show_overlay", "1", Action::Refuse, "", ""},
    {"sys.gammaos.nano.restart", "1", Action::Refuse, "", ""},
};
// END control-keys
const size_t kControlRowCount = sizeof(kControlRows) / sizeof(kControlRows[0]);

namespace {

// The fragment rows (CU-REG-NANO; controlkeys.d/README.md): each work package adds its rows in a file
// of its own, controlkeys.d/<package>.inc, one row per line in kControlRows' form. A fragment row
// replaces every row of kControlRows with the same key and value (a wildcard "" or "*" matching a
// wildcard), so a package can turn a refused key into a routed one without editing the table above.
// Each fragment row is also a row of a tools/nano-tree/control-keys.d/<package>.json file (the same
// rule there: a fragment row replaces the base row with the same match). A new fragment file is also
// named here (test_registries.py fails on a controlkeys.d file this list does not name).
const Row kControlFragmentRows[] = {
#if __has_include("controlkeys.d/dock-wake.inc")
#include "controlkeys.d/dock-wake.inc"
#endif
#if __has_include("controlkeys.d/ota.inc")
#include "controlkeys.d/ota.inc"
#endif
#if __has_include("controlkeys.d/overlay.inc")
#include "controlkeys.d/overlay.inc"
#endif
#if __has_include("controlkeys.d/powerlong.inc")
#include "controlkeys.d/powerlong.inc"
#endif
#if __has_include("controlkeys.d/setup.inc")
#include "controlkeys.d/setup.inc"
#endif
#if __has_include("controlkeys.d/sys.inc")
#include "controlkeys.d/sys.inc"
#endif
    {nullptr, nullptr, Action::Refuse, nullptr, nullptr},   // the end
};
constexpr size_t kControlFragmentRowCount = sizeof(kControlFragmentRows) / sizeof(kControlFragmentRows[0]) - 1;

bool isWildcardValue(const char* v) { return !*v || strcmp(v, "*") == 0; }

bool sameTrigger(const Row& a, const Row& b) {
    if (strcmp(a.key, b.key) != 0) return false;
    if (isWildcardValue(a.value) || isWildcardValue(b.value)) return isWildcardValue(a.value) && isWildcardValue(b.value);
    return strcmp(a.value, b.value) == 0;
}

// The rows in force: kControlRows less the ones a fragment row replaces, then the fragment rows.
// Made once, at first use.
const std::vector<const Row*>& activeRows() {
    static const std::vector<const Row*> rows = [] {
        std::vector<const Row*> out;
        for (size_t i = 0; i < kControlRowCount; i++) {
            bool replaced = false;
            for (size_t j = 0; j < kControlFragmentRowCount && !replaced; j++)
                replaced = sameTrigger(kControlRows[i], kControlFragmentRows[j]);
            if (!replaced) out.push_back(&kControlRows[i]);
        }
        for (size_t j = 0; j < kControlFragmentRowCount; j++) out.push_back(&kControlFragmentRows[j]);
        return out;
    }();
    return rows;
}

}  // namespace

namespace {

constexpr const char* kRequestKey = "sys.thimsy.session.request";
constexpr const char* kTakenKey = "sys.thimsy.session.taken";   // the number of the last one the session read
constexpr const char* kFirstFrameKey = "sys.thimsy.nano.first_frame";
constexpr const char* kBootCompletedKey = "sys.boot_completed";
constexpr long long kLaunchDebounceMs = 3000;

// The launch handshake (NanoMenu.cpp's launch paths; IMPLEMENTATION B.2).
constexpr const char* kLaunchKeys[] = {
    "sys.gammaos.nano.launch_app",    "sys.gammaos.nano.launched_pkg",  "sys.gammaos.nano.launch_intent",
    "sys.gammaos.nano.launch_core",   "sys.gammaos.nano.launch_rom",    "sys.gammaos.nano.launch_game",
    "sys.gammaos.nano.launch_game_core", "sys.gammaos.nano.launch_system", "sys.gammaos.nano.return_recent",
};

std::mutex gMu;
Handlers gHandlers;
std::vector<int> gObserverIds;
std::set<std::string> gRefused;
bool gFirstFrameSeen = false;
LaunchRequest gLastLaunch;
long long gLastLaunchMs = -1;
std::mutex gRequestMu;   // the read and write of the request key

std::string getProp(const char* key, const char* def = "") {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, def);
    return v;
}

long long monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// The number of a "<seq>:<verb>" request; 0 without one.
unsigned long long numberOf(const std::string& request) {
    unsigned long long seq = 0;
    size_t i = 0;
    while (i < request.size() && request[i] >= '0' && request[i] <= '9' && i < 18) {
        seq = seq * 10 + (unsigned long long)(request[i] - '0');
        i++;
    }
    return i > 0 && i < request.size() && request[i] == ':' ? seq : 0;
}

// Whether a request makes an older one that still waits pointless: the same again, or a newer value of
// the same setting. A wake also takes back a sleep the session has not begun.
bool replaces(const std::string& verb, const std::string& older) {
    if (verb == older) return true;
    const auto kind = [](const std::string& v) -> std::string {
        if (v == "sleep" || v == ::thimsy::padd::kDockWakeVerb) return "sleep";
        for (const char* setting : {"perf:fixed-", "perf:", "volume:"}) {
            if (v.compare(0, strlen(setting), setting) == 0) return setting;
        }
        return "";
    };
    const std::string k = kind(verb);
    return !k.empty() && k == kind(older);
}

void defaultSessionRequest(const std::string& verb) {
    std::lock_guard<std::mutex> l(gRequestMu);
    const std::string value = requestValue(getProp(kRequestKey), getProp(kTakenKey), verb);
    const size_t nl = value.rfind('\n');
    const std::string req = nl == std::string::npos ? value : value.substr(nl + 1);
    if (property_set(kRequestKey, value.c_str()) != 0)
        ALOGE("could not write %s=%s", kRequestKey, req.c_str());
    else
        ALOGI("session request %s%s", req.c_str(), nl == std::string::npos ? "" : " (behind others not read yet)");
}

void defaultLaunch(const LaunchRequest& r) {
    std::string desc;
    for (const auto& kv : r.keys) {
        if (kv.second.empty()) continue;
        if (!desc.empty()) desc += ' ';
        desc += kv.first.substr(strlen("sys.gammaos.nano.")) + "=" + kv.second;
    }
    // thimsy-nano's main gives launcher::launchFromHandshake (Launcher.h, G7-launch-b); without it,
    // only this line.
    ALOGW("launch requested by %s, but no launcher was given: %s", r.trigger.c_str(), desc.c_str());
}

std::string familyHookPath() {
    std::string family;
    if (FILE* f = fopen("/run/thimsy/family", "re")) {
        char buf[64] = {};
        if (fgets(buf, sizeof buf, f)) family = buf;
        fclose(f);
        while (!family.empty() && (family.back() == '\n' || family.back() == ' ')) family.pop_back();
    }
    if (family.empty()) family = getProp("ro.thimsy.family");
    if (family.empty() || family.find('/') != std::string::npos || family[0] == '.') return "";
    return "/usr/share/thimsy/family/" + family + "/hook";
}

void defaultRunHook(const std::string& action) {
    std::string hook = familyHookPath();
    if (hook.empty() || access(hook.c_str(), R_OK) != 0) {
        static bool logged = false;
        if (!logged) ALOGW("no family hook (%s); %s ignored", hook.empty() ? "no family" : hook.c_str(), action.c_str());
        logged = true;
        return;
    }
    // In the background, so a slow hook never stalls the render thread that set the key.
    std::thread([hook, action]() {
        const char* argv[] = {"sh", hook.c_str(), action.c_str(), nullptr};
        pid_t pid = -1;
        int err = posix_spawn(&pid, "/bin/sh", nullptr, nullptr, const_cast<char* const*>(argv), environ);
        if (err != 0) {
            ALOGE("hook %s %s: spawn failed: %s", hook.c_str(), action.c_str(), strerror(err));
            return;
        }
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            ALOGW("hook %s %s: exit status %d", hook.c_str(), action.c_str(), status);
    }).detach();
}

Handlers withDefaults(Handlers h) {
    if (!h.sessionRequest) h.sessionRequest = defaultSessionRequest;
    if (!h.launch) h.launch = defaultLaunch;
    if (!h.runHook) h.runHook = defaultRunHook;
    if (!h.nowMs) h.nowMs = monotonicMs;
    return h;
}

Handlers handlers() {
    std::lock_guard<std::mutex> l(gMu);
    return gHandlers;
}

bool isWildcard(const Row& r) { return !*r.value || strcmp(r.value, "*") == 0; }

bool matches(const Row& r, std::string_view value) {
    if (isWildcard(r)) return true;
    return value == r.value;
}

// A row for this exact value overrides the key's catch-all row (nano_action=reboot is a request;
// nano_action=android stays refused).
bool hasExactRow(std::string_view key, std::string_view value) {
    for (const Row* r : activeRows()) {
        if (key == r->key && !isWildcard(*r) && value == r->value) return true;
    }
    return false;
}

void fireLaunch(const Row& r) {
    Handlers h = handlers();
    LaunchRequest req;
    req.trigger = r.key;
    for (const char* k : kLaunchKeys) req.keys[k] = getProp(k);
    long long now = h.nowMs();
    {
        std::lock_guard<std::mutex> l(gMu);
        // Nano often sets do_launch and then nano_retroarch for one launch: one request.
        if (gLastLaunchMs >= 0 && now - gLastLaunchMs < kLaunchDebounceMs && gLastLaunch.keys == req.keys)
            return;
        gLastLaunch = req;
        gLastLaunchMs = now;
    }
    h.launch(req);
}

void firstFrame() {
    {
        std::lock_guard<std::mutex> l(gMu);
        if (gFirstFrameSeen) return;
        gFirstFrameSeen = true;
    }
    property_set(kFirstFrameKey, "1");
    // No Android framework comes up after Nano on Linux: the system is "booted" once Nano shows
    // its first frame. Nano gates its idle work, its background scan and real sleep (dosleep) on it.
    if (getProp(kBootCompletedKey, "0") != "1") property_set(kBootCompletedKey, "1");
    ALOGI("first frame: %s=1, %s=1", kFirstFrameKey, kBootCompletedKey);
}

void refuse(const Row& r, std::string_view value) {
    std::string id = std::string(r.key) + "=" + std::string(value);
    {
        std::lock_guard<std::mutex> l(gMu);
        if (!gRefused.insert(r.key).second) return;
    }
    ALOGW("refused (Android-only, logged once per key): %s", id.c_str());
}

void onWrite(std::string_view key, std::string_view value) {
    const bool exact = hasExactRow(key, value);
    for (const Row* row : activeRows()) {
        const Row& r = *row;
        if (key != r.key || !matches(r, value)) continue;
        if (exact && isWildcard(r)) continue;
        if (*r.reset) property_set(r.key, r.reset);
        switch (r.action) {
            case Action::Session:
                handlers().sessionRequest(r.arg);
                break;
            case Action::Launch:
                fireLaunch(r);
                break;
            case Action::Hook:
                handlers().runHook(r.arg);
                break;
            case Action::FirstFrame:
                firstFrame();
                break;
            case Action::Reset:
                break;
            case Action::Refuse:
                refuse(r, value);
                break;
        }
    }
}

}  // namespace

std::string nextRequest(const std::string& current, const std::string& verb) {
    const size_t nl = current.rfind('\n');   // the newest request is the last line
    return std::to_string(numberOf(nl == std::string::npos ? current : current.substr(nl + 1)) + 1) + ":" + verb;
}

std::string requestValue(const std::string& current, const std::string& taken, const std::string& verb) {
    const std::string next = nextRequest(current, verb);
    if (taken.empty()) return next;   // no session says what it has read
    unsigned long long read = numberOf(taken + ":");
    const unsigned long long newest = numberOf(next) - 1;
    if (newest == read) return next;
    if (newest < read) read = 0;   // the numbers began again at 1 (nextRequest), and none of these was read
    std::vector<std::string> waiting;
    for (size_t pos = 0; pos < current.size();) {
        size_t end = current.find('\n', pos);
        if (end == std::string::npos) end = current.size();
        const std::string line = current.substr(pos, end - pos);
        pos = end + 1;
        // Without a number (0) it is not Nano's (written by hand), and nothing tells whether it was read.
        if (numberOf(line) > read && !replaces(verb, line.substr(line.find(':') + 1))) waiting.push_back(line);
    }
    std::string value = next;
    for (auto it = waiting.rbegin(); it != waiting.rend(); ++it) {
        if (it->size() + 1 + value.size() > PROPERTY_VALUE_MAX - 1) break;   // no room: the oldest go
        value = *it + "\n" + value;
    }
    return value;
}

void sessionRequest(const std::string& verb) {
    Handlers h = handlers();
    if (h.sessionRequest) {
        h.sessionRequest(verb);
    } else {
        defaultSessionRequest(verb);
    }
}

void install(Handlers h) {
    uninstall();
    std::set<std::string> keys;
    for (const Row* r : activeRows()) keys.insert(r->key);
    std::lock_guard<std::mutex> l(gMu);
    gHandlers = withDefaults(std::move(h));
    gRefused.clear();
    gFirstFrameSeen = false;
    gLastLaunchMs = -1;
    gLastLaunch = LaunchRequest();
    for (const std::string& k : keys) gObserverIds.push_back(nanocompat::addPropertyObserver(k, onWrite));
}

void setLaunchHandler(std::function<void(const LaunchRequest&)> launch) {
    std::lock_guard<std::mutex> l(gMu);
    gHandlers.launch = launch ? std::move(launch) : defaultLaunch;
}

void uninstall() {
    std::vector<int> ids;
    {
        std::lock_guard<std::mutex> l(gMu);
        ids.swap(gObserverIds);
    }
    for (int id : ids) nanocompat::removePropertyObserver(id);
}

size_t refusedCount() {
    std::lock_guard<std::mutex> l(gMu);
    return gRefused.size();
}

}  // namespace controlkeys
}  // namespace nanolinux
