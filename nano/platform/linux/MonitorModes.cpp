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

// Linux's monitor modes (MonitorModes.h; CU-W40-D7-2). Its side of the MonitorModes seam is
// MonitorModesSeam.cpp, with the display's live retarget (W40-D7c).

#define LOG_TAG "ThimsyMonitorModes"

#include "MonitorModes.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <sstream>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoAtomicFile.h"

namespace nanolinux {
namespace monitormodes {

using android::monpolicy::Mode;

float exactHz(const DrmMode& m) {
    const uint64_t frame = (uint64_t)m.htotal * m.vtotal;
    if (m.clockKhz == 0 || frame == 0) return (float)m.vrefresh;
    return (float)((double)m.clockKhz * 1000.0 / (double)frame);
}

std::string edidPath(const std::string& connector) { return "/sys/class/drm/card0-" + connector + "/edid"; }

std::string statusPath(const std::string& connector) { return "/sys/class/drm/card0-" + connector + "/status"; }

std::string formatSession(const std::map<std::string, Mode>& modes) {
    std::string out;
    for (const auto& e : modes) {
        if (e.first.empty() || e.first.find_first_of(" \t\n") != std::string::npos) continue;
        out += e.first + " " + android::monpolicy::text(e.second) + "\n";
    }
    return out;
}

std::map<std::string, Mode> parseSession(const std::string& text) {
    std::map<std::string, Mode> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string id, mode, extra;
        Mode m;
        if (f >> id >> mode && !(f >> extra) && android::monpolicy::parse(mode, &m)) out[id] = m;
    }
    return out;
}

namespace {

std::string hex(const std::vector<uint8_t>& bytes, size_t n) {
    static const char kDigits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n && i < bytes.size(); i++) {
        out += kDigits[bytes[i] >> 4];
        out += kDigits[bytes[i] & 15];
    }
    return out;
}

class RealEnv : public Env {
 public:
    int64_t nowMs() override {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    }
    bool readFile(const std::string& path, std::string* out) override {
        FILE* f = fopen(path.c_str(), "rbe");
        if (f == nullptr) return false;
        out->clear();
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
        const bool ok = !ferror(f);
        fclose(f);
        return ok;
    }
    bool writeFile(const std::string& path, const std::string& text) override {
        makeParent(path);
        // The folder too: a mode that hangs the device at once is what the applying mark is for, and ext4
        // writes a rename up to 5 s later. A few writes for each monitor, none while it just runs.
        if (android::atomicfile::writeFile(path, text, 0644, android::atomicfile::Sync::Folder)) return true;
        ALOGW("%s: not written: %s", path.c_str(), strerror(errno));
        return false;
    }
    void removeFile(const std::string& path) override { ::unlink(path.c_str()); }
    void removeAtTerm(const std::string& path) override {
        if (path.empty() || path.size() >= sizeof(sTermFile)) return;
        struct sigaction now = {};
        if (sigaction(SIGTERM, nullptr, &now) != 0) return;
        if (now.sa_handler == onTerm) return;   // asked before (one path: the first)
        if ((now.sa_flags & SA_SIGINFO) != 0 || now.sa_handler != SIG_DFL) {
            ALOGW("SIGTERM has a handler already; %s is left to the exit path", path.c_str());
            return;
        }
        memcpy(sTermFile, path.c_str(), path.size() + 1);
        // No SA_RESETHAND: the handler itself puts the default action back, after the unlink (onTerm).
        struct sigaction sa = {};
        sa.sa_handler = onTerm;
        sigemptyset(&sa.sa_mask);
        if (sigaction(SIGTERM, &sa, nullptr) != 0) ALOGW("SIGTERM: %s", strerror(errno));
    }
    void setProp(const char* key, const std::string& value) override { property_set(key, value.c_str()); }
    std::string prop(const char* key) override {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "");
        return v;
    }

 private:
    // Async-signal-safe (unlink, sigaction and raise all are): unlink, then the default action back,
    // then the signal again (delivered when this handler returns), so Nano still ends "killed by
    // SIGTERM" as thimsy-session expects. The default action comes back only after the unlink (review
    // round 2, I7): the session's orphan stop sends SIGTERM twice (to the group, then to Nano), and
    // with SA_RESETHAND the second one, taken by another thread while this one had not unlinked yet,
    // ended Nano with the marker still there. A second SIGTERM that comes before the reset runs this
    // handler again on its thread, which is harmless (the file is gone, the action is set twice).
    static void onTerm(int sig) {
        const int saved = errno;
        ::unlink(sTermFile);
        struct sigaction dfl = {};
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        ::sigaction(sig, &dfl, nullptr);
        ::raise(sig);
        errno = saved;
    }
    static char sTermFile[256];

    static void makeParent(const std::string& path) {
        for (size_t i = 1; i < path.size(); i++) {
            if (path[i] != '/') continue;
            ::mkdir(path.substr(0, i).c_str(), 0755);   // EEXIST for the folders already there
        }
    }
};

char RealEnv::sTermFile[256] = {};

}  // namespace

Env* Env::real() {
    static RealEnv env;
    return &env;
}

// What the shared Holder needs of Linux.
class Output::HolderPlatform : public android::monhold::Platform {
 public:
    explicit HolderPlatform(Env* env) : env_(env) {}
    int64_t nowMs() override { return env_->nowMs(); }
    std::string readStore() override {
        std::string text;
        return env_->readFile(kStoreFile, &text) ? text : std::string();
    }
    bool writeStore(const std::string& text) override {
        if (!text.empty()) return env_->writeFile(kStoreFile, text);
        env_->removeFile(kStoreFile);
        std::string left;
        return !env_->readFile(kStoreFile, &left);
    }
    void publish(const std::string& value) override {
        if (!quiet) env_->setProp(kMonitorModeProp, value);
    }
    void apply() override { applyAsked = true; }
    // ro.gammaos.display.uhd as nano-144's SystemProperties.getBoolean reads it.
    bool uhd() override {
        const std::string v = env_->prop(kUhdProp);
        return v == "1" || v == "y" || v == "yes" || v == "on" || v == "true";
    }
    // nano-144's gammaosDual() (the mode setting reads "dual"), on Linux's terms: the session arranges
    // Dual Screen only while its leases work (Cap::DualScreen), and is docked otherwise.
    bool dual() override { return env_->prop(kDisplayModeProp) == "dual" && env_->prop(kDualCapProp) == "1"; }

    std::atomic<bool> applyAsked{false};
    bool quiet = false;   // the store alone is wanted (forgetStoredLocked): the property stays as it is

 private:
    Env* env_;
};

Output::Output(Env* env) : env_(env), platform_(new HolderPlatform(env)), holder_(new android::monhold::Holder(platform_.get())) {}

Output::~Output() = default;

int Output::pick(const std::string& connector, const std::vector<DrmMode>& modes) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!started_) {
        started_ = true;
        std::string running;
        const bool crashed = env_->readFile(kRunningFile, &running);
        if (crashed) ALOGW("the Nano before this one ended without its exit path; its applying marks count");
        env_->writeFile(kRunningFile, "1\n");
        env_->removeAtTerm(kRunningFile);   // the session's SIGTERM is an orderly end too
        holder_->start(!crashed);
        std::string session;
        if (env_->readFile(kSessionFile, &session)) holder_->setSessionModes(parseSession(session));
    }
    const bool uhd = platform_->uhd();
    android::monhold::Monitor m;
    drmIndex_.clear();
    for (size_t i = 0; i < modes.size(); i++) {
        const DrmMode& d = modes[i];
        // Android's display lists progressive modes only; a size nano-144 leaves out is never held.
        if (d.interlaced || !android::monpolicy::listed((int)d.width, (int)d.height, uhd)) continue;
        Mode mode;
        mode.width = (int)d.width;
        mode.height = (int)d.height;
        mode.hz = exactHz(d);
        if (d.preferred && m.atConnect < 0) m.atConnect = (int)m.modes.size();
        m.modes.push_back(mode);
        drmIndex_.push_back((int)i);
    }
    std::string edid;
    android::monpolicy::Edid facts;
    std::string id = "none";
    if (env_->readFile(edidPath(connector), &edid) && !edid.empty()) {
        if (android::monpolicy::parseEdid((const uint8_t*)edid.data(), edid.size(), &facts)) {
            m.key = android::monpolicy::monitorKey(facts);
            // The EDID is read from the connector itself, so its preferred mode is this monitor's.
            m.nativeWidth = facts.width;
            m.nativeHeight = facts.height;
        }
        id = m.key.empty() ? hex(android::monpolicy::sha256(edid), 8) : m.key;
    }
    m.uniqueId = connector + ":" + id;
    if (!connected_ || m.uniqueId != uniqueId_ || m.modes.size() != lastModes_.size() ||
        !std::equal(m.modes.begin(), m.modes.end(), lastModes_.begin())) {
        ALOGI("monitor %s: %zu of %zu modes listed, key %s", m.uniqueId.c_str(), m.modes.size(), modes.size(),
              m.key.empty() ? "none" : m.key.c_str());
        holder_->connected(m);
        connected_ = true;
        uniqueId_ = m.uniqueId;
        lastModes_ = m.modes;
    }
    picked_ = holder_->heldIndex();
    if (picked_ < 0 || picked_ >= (int)drmIndex_.size()) {
        picked_ = -1;
        return -1;
    }
    return drmIndex_[(size_t)picked_];
}

void Output::lit(bool onOutput) {
    std::lock_guard<std::mutex> lk(mu_);
    onPanels_ = false;
    if (!started_ || !connected_) return;
    // Not lit: the monitor stays known, at no mode of its own (a trial then fails its verify and goes
    // back; Nano is on the panels until the session starts it again).
    lit_ = onOutput;
    holder_->activeChanged(onOutput ? picked_ : -1);
}

bool mainCommand(const std::string& args, const nanolinux::actions::SessionAsk& ask, std::string* out) {
    const nanolinux::actions::SessionReply r =
            ask ? ask(std::string(kMainVerb) + args, kMainWaitMs) : nanolinux::actions::SessionReply();
    switch (r.state) {
        case nanolinux::actions::SessionReply::State::Ok:
            // A trial of the built-in screen, as system_server prints it; the rest just "ok".
            *out = args.compare(0, 9, "try panel") == 0 ? "trial panel " + std::to_string(kMainTrialSeconds) + "\n"
                                                        : std::string("ok\n");
            return true;
        case nanolinux::actions::SessionReply::State::Error:
            *out = "Error: " + r.error + "\n";
            return false;
        case nanolinux::actions::SessionReply::State::Unanswered:
            break;
    }
    *out = "Error: busy (the session did not answer)\n";
    return false;
}

bool Output::command(const std::string& verb, const std::string& args, std::string* out) {
    if (verb == "gammaos-main") {   // the seam asks the session itself (mainCommand)
        *out = "Error: Main Screen is the session's\n";
        return false;
    }
    if (verb != "gammaos-monitor-mode") {
        *out = "Error: unknown command " + verb + "\n";
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!started_) {
            // The overlay (it never splashes), or a home whose splash named no output.
            if (args == "forget") return forgetStoredLocked(out);
            *out = "Error: no monitor\n";
            return false;
        }
    }
    int status = 1;
    *out = holder_->command(args, &status);   // try waits on the render thread: no lock of ours held
    std::lock_guard<std::mutex> lk(mu_);
    saveSessionLocked();
    return status == 0;
}

// A Holder for this one command, on the store as the Nano before left it: its marks are settled first, as
// the first pick would. This process's own Holder is not started, so the running marker stays as it is.
bool Output::forgetStoredLocked(std::string* out) {
    HolderPlatform platform(env_);
    platform.quiet = true;
    android::monhold::Holder holder(&platform);
    std::string running;
    holder.start(!env_->readFile(kRunningFile, &running));
    int status = 1;
    *out = holder.command("forget", &status);
    if (status != 0) return false;
    env_->removeFile(kSessionFile);
    return true;
}

bool Output::tick() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!started_) return false;
    }
    holder_->tick();
    if (!platform_->applyAsked.exchange(false)) return false;
    // nano-144 applies the choice after every verb, and SurfaceFlinger ignores a mode the display
    // already runs at; a re-splash would blank the monitor, so the same lit mode is not set again.
    // On the panels because no output is named (the built-in screen is Dual Screen's main one, a dock notice)
    // it would only blank them: the next splash on the monitor asks for the held mode anyway.
    std::lock_guard<std::mutex> lk(mu_);
    if (onPanels_) return false;
    return !(lit_ && picked_ >= 0 && holder_->heldIndex() == picked_);
}

bool Output::busy() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!started_) return false;
    }
    return platform_->applyAsked.load() || holder_->timersPending();
}

void Output::panels() {
    std::lock_guard<std::mutex> lk(mu_);
    onPanels_ = true;
    // A connector still reads connected: its monitor is plugged in.
    auto plugged = [this](const std::string& uniqueId) {
        std::string status;
        return env_->readFile(statusPath(uniqueId.substr(0, uniqueId.find(':'))), &status) &&
               status.compare(0, 9, "connected") == 0;
    };
    if (!started_) {
        // This Nano holds no monitor, so a mode a Nano before it published is no longer held (nano-144
        // publishes "" when the monitor goes); the row and its commands ("no monitor") then agree.
        if (!env_->prop(kMonitorModeProp).empty()) env_->setProp(kMonitorModeProp, "");
        std::string text;
        if (!env_->readFile(kSessionFile, &text)) return;
        std::map<std::string, Mode> kept = parseSession(text);
        for (auto it = kept.begin(); it != kept.end();) {
            if (plugged(it->first)) {
                ++it;
            } else {
                ALOGI("monitor %s was unplugged: its mode kept until then goes", it->first.c_str());
                it = kept.erase(it);
            }
        }
        const std::string now = formatSession(kept);
        if (now == text) return;
        if (now.empty()) env_->removeFile(kSessionFile);
        else env_->writeFile(kSessionFile, now);
        return;
    }
    if (!connected_) return;
    lit_ = false;
    if (plugged(uniqueId_)) {
        holder_->activeChanged(-1);   // plugged in, Nano not on it
        return;
    }
    ALOGI("monitor %s unplugged", uniqueId_.c_str());
    holder_->removed();
    connected_ = false;
    picked_ = -1;
    uniqueId_.clear();
    lastModes_.clear();
    saveSessionLocked();
}

void Output::cleanExit() {
    std::lock_guard<std::mutex> lk(mu_);
    if (started_) env_->removeFile(kRunningFile);
}

void Output::saveSessionLocked() {
    const std::string text = formatSession(holder_->sessionModes());
    std::string before;
    const bool had = env_->readFile(kSessionFile, &before);
    if (had && before == text) return;
    if (text.empty()) {
        if (had) env_->removeFile(kSessionFile);
    } else {
        env_->writeFile(kSessionFile, text);
    }
}

Output& output() {
    static Output* o = new Output(Env::real());   // never deleted: the exit path and threads use it
    return *o;
}

}  // namespace monitormodes
}  // namespace nanolinux
