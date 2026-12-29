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

// `nano --overlay`'s side of the plane hook (DisplayOverlayPlane.h; OVERLAY-NANO, DECISIONS.md
// CU-OVERLAY-NANO). No EGL or GL here: the Gpu (OverlayPlaneEgl.cpp) does that, so this file is
// tested on the host with a fake one (tests/overlay_plane_test.cpp).

#define LOG_TAG "ThimsyOverlayPlane"

#include "DisplayOverlayPlane.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoDockState.h"  // the ghost rule: a named monitor that is not connected
#include "NanoEmuDefs.h"    // first_frame_timeout_s: its default and its limit
#include "NanoJson.h"

#include "../GamePause.h"
#include "../Screenshot.h"
#include "Display.h"
#include "OverlayRgbFollow.h"
#include "thimsy/users.h"

namespace nanolinux {
namespace overlayplane {

// ---- overlay.sock's lines ------------------------------------------------------------------------

namespace {

constexpr size_t kWordsMax = 12;

// The line's words, split on single or repeated spaces (the hook's split()).
void splitWords(const char* s, size_t n, std::vector<std::string_view>* out) {
    out->clear();
    size_t i = 0;
    while (i < n && out->size() < kWordsMax) {
        while (i < n && s[i] == ' ') i++;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && s[i] != ' ') i++;
        out->emplace_back(s + start, i - start);
    }
}

// A word as an unsigned number, any base strtoull reads (fourccs and modifiers are 0x...).
bool wordU64(std::string_view w, uint64_t* v) {
    char buf[32];
    if (w.empty() || w.size() >= sizeof buf || w[0] == '-' || w[0] == '+') return false;
    memcpy(buf, w.data(), w.size());
    buf[w.size()] = '\0';
    char* end = nullptr;
    errno = 0;
    const unsigned long long x = strtoull(buf, &end, 0);
    if (errno != 0 || end == nullptr || *end != '\0') return false;
    *v = static_cast<uint64_t>(x);
    return true;
}

bool wordInt(std::string_view w, int max, int* v) {
    uint64_t x = 0;
    if (!wordU64(w, &x) || x > static_cast<uint64_t>(max)) return false;
    *v = static_cast<int>(x);
    return true;
}

bool wordU32(std::string_view w, uint32_t* v) {
    uint64_t x = 0;
    if (!wordU64(w, &x) || x > 0xffffffffull) return false;
    *v = static_cast<uint32_t>(x);
    return true;
}

bool wordAlpha(std::string_view w, Alpha* a) {
    if (w == "premult") *a = Alpha::Premult;
    else if (w == "straight") *a = Alpha::Straight;
    else if (w == "opaque") *a = Alpha::Opaque;
    else return false;
    return true;
}

// The text from word `from` to the end of the line, trailing spaces dropped.
std::string restText(const char* line, size_t len, std::string_view from) {
    size_t off = static_cast<size_t>(from.data() - line);
    size_t n = len - off;
    while (n > 0 && line[off + n - 1] == ' ') n--;
    if (n >= kLineMax) n = kLineMax - 1;
    return std::string(line + off, n);
}

bool setOk(int first, int n) { return (first == 0 || first == kLinearSet) && n >= 1 && n <= kSetSize; }

}  // namespace

bool parseLine(const char* line, size_t len, Msg* out) {
    *out = Msg();
    if (line == nullptr) return false;
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == '\0')) len--;
    if (len == 0 || len >= kLineMax) return false;
    if (memchr(line, '\n', len) != nullptr || memchr(line, '\0', len) != nullptr) return false;
    std::vector<std::string_view> w;
    splitWords(line, len, &w);
    if (w.empty()) return false;
    const std::string_view verb = w[0];
    Msg m;
    if (verb == "hello") {
        if (w.size() != 3 || !wordInt(w[1], 1 << 20, &m.version) || !wordInt(w[2], 0x7fffffff, &m.pid)) return false;
        m.kind = Kind::Hello;
    } else if (verb == "buffers") {
        if (w.size() != 9 || !wordInt(w[1], kBufs, &m.first) || !wordInt(w[2], kSetSize, &m.n) ||
            !setOk(m.first, m.n) || !wordU32(w[3], &m.format) || !wordU64(w[4], &m.modifier) ||
            !wordU32(w[5], &m.w) || !wordU32(w[6], &m.h) || !wordU32(w[7], &m.pitch) || !wordAlpha(w[8], &m.alpha) ||
            m.w == 0 || m.h == 0 || m.pitch == 0)
            return false;
        m.kind = Kind::Buffers;
    } else if (verb == "alloc") {
        if (w.size() != 8 || !wordInt(w[1], kBufs, &m.first) || !wordInt(w[2], kSetSize, &m.n) ||
            !setOk(m.first, m.n) || !wordU32(w[3], &m.format) || !wordU32(w[4], &m.w) || !wordU32(w[5], &m.h) ||
            !wordAlpha(w[6], &m.alpha) || m.w == 0 || m.h == 0)
            return false;
        std::string_view mods = w[7];
        while (!mods.empty()) {
            const size_t comma = mods.find(',');
            const std::string_view one = mods.substr(0, comma);
            uint64_t v = 0;
            if (static_cast<int>(m.mods.size()) >= kModsMax || !wordU64(one, &v)) return false;
            m.mods.push_back(v);
            if (comma == std::string_view::npos) break;
            mods.remove_prefix(comma + 1);
            if (mods.empty()) return false;   // a trailing comma
        }
        if (m.mods.empty()) return false;
        m.kind = Kind::Alloc;
    } else if (verb == "use") {
        if (w.size() != 2 || !wordInt(w[1], kBufs, &m.first) || !setOk(m.first, 1)) return false;
        m.kind = Kind::Use;
    } else if (verb == "release") {
        if (w.size() != 2 || !wordInt(w[1], kBufs - 1, &m.idx)) return false;
        m.kind = Kind::Release;
    } else if (verb == "shown" && w.size() == 1) {
        m.kind = Kind::Shown;
    } else if (verb == "hidden" && w.size() == 1) {
        m.kind = Kind::Hidden;
    } else if (verb == "path") {
        if (w.size() < 2 || pathOf(std::string(w[1])) == Path::Unknown) return false;
        m.text = restText(line, len, w[1]);
        m.kind = Kind::Path;
    } else if (verb == "frozen") {
        if (w.size() != 7 || !wordU32(w[1], &m.format) || !wordU64(w[2], &m.modifier) || !wordU32(w[3], &m.w) ||
            !wordU32(w[4], &m.h) || !wordU32(w[5], &m.pitch) || !wordU32(w[6], &m.offset) || m.w == 0 || m.h == 0 ||
            m.pitch == 0)
            return false;
        m.kind = Kind::Frozen;
    } else if (verb == "shader" || verb == "grid") {
        if (w.size() < 2) return false;
        m.text = restText(line, len, w[1]);
        m.kind = verb == "shader" ? Kind::Shader : Kind::Grid;
    } else if (verb == "samples") {
        if (w.size() != 2 || !wordInt(w[1], overlayfollow::kSampleNMax, &m.n) || m.n < overlayfollow::kSampleNMin)
            return false;
        m.kind = Kind::Samples;
    } else if (verb == "shot") {
        if (w.size() == 4 && w[2] == "fail") {
            if (!wordInt(w[1], 0x7fffffff, &m.shotId) ||
                (w[3] != "no-frame" && w[3] != "no-context" && w[3] != "memfd"))
                return false;
            m.text = std::string(w[3]);
        } else if (w.size() == 5) {
            if (!wordInt(w[1], 0x7fffffff, &m.shotId) || !wordU32(w[2], &m.w) || !wordU32(w[3], &m.h) ||
                !wordU32(w[4], &m.pitch) || m.w == 0 || m.h == 0 || m.w > 16384 || m.h > 16384 ||
                m.pitch < m.w * 4u || m.pitch > 1048576u)
                return false;
        } else {
            return false;
        }
        m.kind = Kind::Shot;
    } else if (verb == "target") {
        if (w.size() != 2 || (w[1] != "surface" && w[1] != "composition")) return false;
        m.text = std::string(w[1]);
        m.kind = Kind::Target;
    } else {
        return false;   // an unknown verb, or one Nano sends (frame, show, ...): ignored
    }
    *out = std::move(m);
    return true;
}

const char* alphaName(Alpha a) {
    switch (a) {
        case Alpha::Straight: return "straight";
        case Alpha::Opaque: return "opaque";
        case Alpha::Premult: break;
    }
    return "premult";
}

const char* pathName(Path p) {
    switch (p) {
        case Path::A: return "a";
        case Path::B: return "b";
        case Path::C: return "c";
        case Path::D: return "d";
        case Path::None: return "none";
        case Path::Unknown: break;
    }
    return "";
}

Path pathOf(const std::string& text) {
    const std::string word = text.substr(0, text.find(' '));
    if (word == "a") return Path::A;
    if (word == "b") return Path::B;
    if (word == "c") return Path::C;
    if (word == "d") return Path::D;
    if (word == "none") return Path::None;
    return Path::Unknown;
}

std::string buffersLine(int first, int n, uint32_t format, uint64_t modifier, uint32_t w, uint32_t h,
                        uint32_t pitch, Alpha alpha) {
    char buf[kLineMax];
    snprintf(buf, sizeof buf, "buffers %d %d 0x%08x 0x%llx %u %u %u %s\n", first, n, static_cast<unsigned>(format),
             static_cast<unsigned long long>(modifier), static_cast<unsigned>(w), static_cast<unsigned>(h),
             static_cast<unsigned>(pitch), alphaName(alpha));
    return buf;
}

std::string frameLine(int idx) { return "frame " + std::to_string(idx) + "\n"; }

std::string shotLine(int id) { return "shot " + std::to_string(id) + "\n"; }

Alpha renderForm(Path path, Alpha buffersForm, bool opaqueLayer) {
    if (opaqueLayer) return Alpha::Opaque;
    switch (path) {
        case Path::C: return Alpha::Premult;
        case Path::D: return Alpha::Opaque;
        case Path::A:
        case Path::B:
        case Path::None:
        case Path::Unknown: break;
    }
    return buffersForm;
}

// ---- The mirrors ---------------------------------------------------------------------------------

std::string keyValue(const std::string& text) {
    std::string v = text.substr(0, kKeyValueMax);
    for (char& c : v)   // a driver's log has tabs, and the stage refuses a line with one
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    // Never end inside a UTF-8 sequence (the reasons are ASCII, but a driver's log may not be).
    if (text.size() > kKeyValueMax && !v.empty()) {
        size_t i = v.size() - 1;
        while (i > 0 && (static_cast<unsigned char>(v[i]) & 0xC0) == 0x80) i--;
        const unsigned char lead = static_cast<unsigned char>(v[i]);
        const size_t len = lead < 0x80 ? 1 : (lead >= 0xF0 ? 4 : (lead >= 0xE0 ? 3 : (lead >= 0xC0 ? 2 : 1)));
        if (i + len > v.size()) v.resize(i);
    }
    return v;
}

std::vector<KeyWrite> mirrorsFor(const Msg& m) {
    std::vector<KeyWrite> out;
    switch (m.kind) {
        case Kind::Shader: {
            const size_t sp = m.text.find(' ');
            const std::string status = m.text.substr(0, sp);
            std::string reason = sp == std::string::npos ? std::string() : m.text.substr(sp + 1);
            while (!reason.empty() && reason.front() == ' ') reason.erase(reason.begin());
            out.push_back({kShaderStatusKey, keyValue(status)});
            out.push_back({kShaderReasonKey, keyValue(reason)});
            out.push_back({kRenderEngineKey, "gl"});
            break;
        }
        case Kind::Grid: out.push_back({kCropStateKey, keyValue(m.text)}); break;
        case Kind::Target: out.push_back({kTargetNowKey, m.text == "composition" ? "composition" : "surface"}); break;
        case Kind::Path: out.push_back({kPathKey, keyValue(m.text)}); break;
        default: break;
    }
    return out;
}

// ---- Nano's side of the buffers ------------------------------------------------------------------

namespace {
bool validIdx(int idx) { return idx >= 0 && idx < kBufs; }
}  // namespace

void Buffers::made(int first, int n) {
    if (first != 0 && first != kLinearSet) return;
    for (int i = first; i < first + kSetSize; i++) {
        st_[i] = i < first + n ? State::Free : State::Absent;
        epoch_[i]++;
        freedAt_[i] = ++tick_;
    }
}

void Buffers::dropped(int first) {
    if (first != 0 && first != kLinearSet) return;
    for (int i = first; i < first + kSetSize; i++) {
        st_[i] = State::Absent;
        epoch_[i]++;
    }
}

void Buffers::dropAll() {
    dropped(0);
    dropped(kLinearSet);
    active_ = 0;
}

void Buffers::use(int first) {
    if (first == 0 || first == kLinearSet) active_ = first;
}

int Buffers::take() {
    int best = -1;
    for (int i = active_; i < active_ + kSetSize; i++)
        if (st_[i] == State::Free && (best < 0 || freedAt_[i] < freedAt_[best])) best = i;
    if (best >= 0) st_[best] = State::Pending;
    return best;
}

void Buffers::signalled(int idx, uint32_t epoch, bool sent) {
    if (!validIdx(idx) || st_[idx] != State::Pending || epoch_[idx] != epoch) return;
    st_[idx] = sent ? State::Sent : State::Free;
    if (!sent) freedAt_[idx] = ++tick_;
}

void Buffers::released(int idx) {
    if (!validIdx(idx) || st_[idx] != State::Sent) return;
    st_[idx] = State::Free;
    freedAt_[idx] = ++tick_;
}

Buffers::State Buffers::state(int idx) const { return validIdx(idx) ? st_[idx] : State::Absent; }

uint32_t Buffers::epoch(int idx) const { return validIdx(idx) ? epoch_[idx] : 0; }

bool Buffers::anyFreeInActiveSet() const {
    for (int i = active_; i < active_ + kSetSize; i++)
        if (st_[i] == State::Free) return true;
    return false;
}

bool Buffers::anyInActiveSet() const {
    for (int i = active_; i < active_ + kSetSize; i++)
        if (st_[i] != State::Absent) return true;
    return false;
}

// ---- Sizes and the timeout -----------------------------------------------------------------------

namespace {

bool readSmallFile(const std::string& path, std::string* out, size_t max = 64 * 1024) {
    out->clear();
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        out->append(buf, static_cast<size_t>(n));
        if (out->size() >= max) break;
    }
    close(fd);
    return true;
}

std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\n' || s[a] == '\r' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\n' || s[b - 1] == '\r' || s[b - 1] == '\t')) b--;
    return s.substr(a, b - a);
}

// A connector's modes file: "WxH" per line, "WxHi" for an interlaced mode, the preferred first.
std::vector<display::OutputMode> readModes(const std::string& dir) {
    std::vector<display::OutputMode> out;
    std::string text;
    if (!readSmallFile(dir + "/modes", &text)) return out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = trimmed(text.substr(pos, nl - pos));
        pos = nl + 1;
        unsigned w = 0, h = 0;
        char tail = '\0';
        const int got = sscanf(line.c_str(), "%ux%u%c", &w, &h, &tail);
        if (got < 2 || w == 0 || h == 0) continue;
        display::OutputMode m;
        m.width = w;
        m.height = h;
        m.preferred = out.empty();
        m.interlaced = got == 3 && tail == 'i';
        out.push_back(m);
    }
    return out;
}

// "card0-HDMI-A-1" -> "HDMI-A-1"; "" for an entry that is not a connector.
std::string connectorOfEntry(const std::string& name) {
    if (name.compare(0, 4, "card") != 0) return "";
    const size_t dash = name.find('-');
    return dash == std::string::npos ? std::string() : name.substr(dash + 1);
}

bool isPanelConnector(const std::string& conn) {
    for (const char* t : {"DSI-", "eDP-", "LVDS-", "DPI-", "SPI-"})
        if (conn.compare(0, strlen(t), t) == 0) return true;
    return false;
}

}  // namespace

Size parseSize(const std::string& text) {
    unsigned w = 0, h = 0;
    char tail = '\0';
    if (sscanf(text.c_str(), "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 16384 || h > 16384)
        return Size();
    return Size{static_cast<int>(w), static_cast<int>(h)};
}

std::string sizeText(const Size& s) { return std::to_string(s.w) + "x" + std::to_string(s.h); }

Size predictSize(const std::string& drmSysfs, const std::string& output, const std::string& monitorMode,
                 bool firstMode) {
    std::string want = trimmed(output);
    if (want == display::kPanelOutput) want.clear();
    std::vector<std::string> entries;
    if (DIR* d = opendir(drmSysfs.c_str())) {
        while (struct dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (!connectorOfEntry(name).empty()) entries.push_back(name);
        }
        closedir(d);
    }
    std::sort(entries.begin(), entries.end());
    auto statusOf = [&](const std::string& entry) {
        std::string status;
        return readSmallFile(drmSysfs + "/" + entry + "/status", &status) ? trimmed(status) : std::string();
    };
    auto connected = [&](const std::string& entry) { return statusOf(entry) == "connected"; };
    std::string pick;
    if (!want.empty()) {
        // A monitor just unplugged is still named, and its connector still there, with no modes: the
        // panel then, by the rule the home follows (Display.cpp namedOutput()).
        for (const std::string& e : entries) {
            if (connectorOfEntry(e) != want) continue;
            const std::string status = statusOf(e);
            android::nanodock::WakeFacts f;
            f.known = status == "connected" || status == "disconnected";
            f.monitorNamed = true;
            f.monitorConnected = status == "connected";
            if (!android::nanodock::ghostMonitor(f)) pick = e;
            break;
        }
    }
    if (pick.empty()) {
        for (const std::string& e : entries)
            if (isPanelConnector(connectorOfEntry(e)) && connected(e)) { pick = e; break; }
    }
    if (pick.empty()) {
        for (const std::string& e : entries)
            if (connected(e)) { pick = e; break; }
    }
    Size s{640, 480};
    if (pick.empty()) return s;
    const std::vector<display::OutputMode> modes = readModes(drmSysfs + "/" + pick);
    if (modes.empty()) return s;
    int i = 0;
    if (!firstMode && !want.empty() && connectorOfEntry(pick) == want) {
        // "2560x1440@59.95;auto": the size the home holds the monitor at.
        const size_t at = monitorMode.find('@');
        const Size held = at == std::string::npos ? Size() : parseSize(monitorMode.substr(0, at));
        for (const display::OutputMode& m : modes)
            if (held.w > 0 && m.width == static_cast<uint32_t>(held.w) && m.height == static_cast<uint32_t>(held.h))
                return held;
        i = display::pickOutputMode(modes);
        if (i < 0) i = 0;
    }
    s.w = static_cast<int>(modes[static_cast<size_t>(i)].width);
    s.h = static_cast<int>(modes[static_cast<size_t>(i)].height);
    return s;
}

static bool launchKindIs(const std::string& launchJsonPath, const char* kind) {
    std::string text;
    android::njson::Value root;
    return readSmallFile(launchJsonPath, &text, 1024 * 1024) && android::njson::parse(text, &root) &&
           root.getString("kind") == kind;
}

bool launchTakesFirstMode(const std::string& launchJsonPath) { return launchKindIs(launchJsonPath, "retroarch"); }

bool launchIsPort(const std::string& launchJsonPath) { return launchKindIs(launchJsonPath, "port"); }

int firstFrameTimeoutMs(const std::string& launchJsonPath) {
    int s = 0;
    std::string text;
    android::njson::Value root;
    if (readSmallFile(launchJsonPath, &text, 1024 * 1024) && android::njson::parse(text, &root))
        s = root.getInt("first_frame_timeout_s");
    if (s < 1) s = android::nanoemudefs::LinuxLaunch().firstFrameTimeoutS;   // not given
    return std::min(s, android::nanoemudefs::kMaxFirstFrameS) * 1000;
}

// ---- The plane layer -----------------------------------------------------------------------------

struct PlaneLayer::Job {
    enum class Kind { Import, Alloc, Frozen, DropAll, DropFrozen };
    Kind kind = Kind::DropAll;
    int first = 0;
    int n = 0;
    Layout layout;
    Alpha alpha = Alpha::Premult;
    std::vector<uint64_t> mods;
    std::vector<int> fds;   // owned
    uint64_t link = 0;      // the connection it came on (link_)
    bool forSet() const { return kind == Kind::Import || kind == Kind::Alloc; }
    bool forFrozen() const { return kind == Kind::Frozen || kind == Kind::DropFrozen; }
    bool ofTheHook() const { return forSet() || kind == Kind::Frozen; }
    ~Job() {
        for (int fd : fds)
            if (fd >= 0) close(fd);
    }
};

struct PlaneLayer::Out {
    std::string line;
    std::vector<int> fds;   // owned: a `buffers` answer's
    int idx = -1;           // a frame's buffer
    uint32_t epoch = 0;
    uint64_t gen = 0;
    void* fence = nullptr;
    bool fenceDone = true;
    int64_t queuedMs = 0;
    ~Out() {
        for (int fd : fds)
            if (fd >= 0) close(fd);
    }
};

namespace {

int64_t monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

void storeWrite(const std::string& key, const std::string& value) {
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(key.c_str(), cur, "");
    if (value != cur) property_set(key.c_str(), value.c_str());
}

std::string storeRead(const char* key) {
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(key, cur, "");
    return cur;
}

// The Gpu the link thread may wait on, and whether it is waiting (detach waits it out).
struct FenceWaiter {
    Gpu* gpu = nullptr;
    bool busy = false;
};

}  // namespace

// The fence waiter lives beside the layer's other state (guarded by mu_); kept out of the header so
// the header names no more than the layer's API needs.
static std::mutex gWaiterMu;
static std::condition_variable gWaiterCv;
static FenceWaiter gWaiter;   // one layer per process

PlaneLayer::PlaneLayer(Options options) : opts_(std::move(options)) {
    if (opts_.sockPath.empty()) {
        const char* env = getenv(kOverlaySockEnv);
        opts_.sockPath = env && *env ? env : kDefaultOverlaySock;
    }
    sockPath_ = opts_.sockPath;
    stagePath_ = gamepause::stagePath(opts_.stagePath);
    if (!opts_.stageSend) {
        const std::string path = stagePath_;
        opts_.stageSend = [path](const std::string& verb, bool logFailure) {
            return gamepause::sendStageVerb(path, verb.c_str(), logFailure);
        };
    }
    if (!opts_.setKey) opts_.setKey = storeWrite;
    if (!opts_.nowMs) opts_.nowMs = monotonicMs;
    if (!opts_.relayout) opts_.relayout = [] { kill(getpid(), SIGTERM); };
    if (opts_.firstFrameTimeoutMs <= 0) {
        const char* env = getenv(kLaunchJsonEnv);
        opts_.firstFrameTimeoutMs = firstFrameTimeoutMs(env && *env ? env : kLaunchJson);
    }
    if (opts_.allowUid == 0) opts_.allowUid = getuid();
}

PlaneLayer::~PlaneLayer() {
    stop();
    if (gpu_) detach();
}

int64_t PlaneLayer::now() const { return opts_.nowMs(); }

bool PlaneLayer::start() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (running_) return true;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (sockPath_.empty() || sockPath_.size() >= sizeof addr.sun_path) {
        ALOGE("overlay.sock: the path %s is empty or too long", sockPath_.c_str());
        return false;
    }
    memcpy(addr.sun_path, sockPath_.data(), sockPath_.size());
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        ALOGE("overlay.sock: socket: %s", strerror(errno));
        return false;
    }
    // A socket an earlier overlay left (it crashed, the stage respawned this one): replaced. Anything
    // else at that path is left alone, and the bind fails.
    struct stat st;
    if (lstat(sockPath_.c_str(), &st) == 0 && S_ISSOCK(st.st_mode)) unlink(sockPath_.c_str());
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 || listen(fd, 4) != 0) {
        ALOGE("overlay.sock: bind or listen on %s: %s", sockPath_.c_str(), strerror(errno));
        close(fd);
        return false;
    }
    chmod(sockPath_.c_str(), 0666);   // a game or an app is another user (ROOT-ORDERS-1): acceptLocked asks who it is
    const int wfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wfd < 0) {
        ALOGE("overlay.sock: eventfd: %s", strerror(errno));
        close(fd);
        unlink(sockPath_.c_str());
        return false;
    }
    // A new launch's first overlay clears the path and the carried size an earlier launch left, so
    // padd never acts on that path (CU-OVERLAY-NANO-8); a respawned overlay of the same stage keeps
    // the path until the hook says again, and lays out at the size a relayout carried
    // (CU-OVERLAY-NANO-4).
    const std::string stage = std::to_string(static_cast<long>(getppid()));
    Size carried;
    if (storeRead(kLaunchKey) != stage) {
        opts_.setKey(kPathKey, "");
        opts_.setKey(kLayoutKey, "");
        opts_.setKey(kLaunchKey, stage);
    } else {
        carried = parseSize(storeRead(kLayoutKey));
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        carried_ = carried;
        listenFd_ = fd;
        wakeFd_ = wfd;
        running_ = true;
        startedMs_ = now();
    }
    thread_ = std::thread(&PlaneLayer::linkLoop, this);
    ALOGI("overlay.sock: serving %s (first-frame timeout %d ms)", sockPath_.c_str(), opts_.firstFrameTimeoutMs);
    return true;
}

void PlaneLayer::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!running_ && !thread_.joinable()) return;
        running_ = false;
    }
    wake();
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lock(mu_);
    if (connFd_ >= 0) close(connFd_);
    connFd_ = -1;
    connected_ = false;
    if (listenFd_ >= 0) {
        close(listenFd_);
        unlink(sockPath_.c_str());
    }
    listenFd_ = -1;
    if (wakeFd_ >= 0) close(wakeFd_);
    wakeFd_ = -1;
    jobs_.clear();
    freeCv_.notify_all();
}

void PlaneLayer::nextGame(int timeoutMs) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        opts_.firstFrameTimeoutMs = timeoutMs;
        startedMs_ = now();
        // The old game is gone, its connection with it: one that is here is the new game's, whose hook was
        // quicker than the session's answer.
        everConnected_ = connected_;
        missReported_ = false;
        if (!connected_) path_ = Path::Unknown;
    }
    wake();   // the link thread sleeps with no timeout once a hook has come
}

bool PlaneLayer::started() const {
    std::lock_guard<std::mutex> lock(mu_);
    return running_;
}

void PlaneLayer::wake() {
    int fd;
    {
        std::lock_guard<std::mutex> lock(mu_);
        fd = wakeFd_;
    }
    if (fd < 0) return;
    const uint64_t one = 1;
    ssize_t n = write(fd, &one, sizeof one);
    (void)n;
}

bool PlaneLayer::sendLocked(const std::string& line, const std::vector<int>& fds) {
    if (connFd_ < 0 || line.empty()) return false;
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    struct iovec iov;
    size_t len = line.size();
    if (len >= kLineMax) len = kLineMax - 1;
    iov.iov_base = const_cast<char*>(line.data());
    iov.iov_len = len;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    union {
        char buf[CMSG_SPACE(sizeof(int) * kMaxFds)];
        struct cmsghdr align;
    } u;
    if (!fds.empty()) {
        if (fds.size() > static_cast<size_t>(kMaxFds)) return false;
        memset(&u, 0, sizeof u);
        msg.msg_control = u.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * fds.size());
        struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
        memcpy(CMSG_DATA(c), fds.data(), sizeof(int) * fds.size());
    }
    if (sendmsg(connFd_, &msg, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
        // EAGAIN: the hook is not reading (its thread is stuck); anything else: it went away, which the
        // next poll sees as a hang-up.
        ALOGW("overlay.sock: dropped '%.*s' (%s)", static_cast<int>(line.back() == '\n' ? len - 1 : len),
              line.c_str(), (errno == EAGAIN || errno == EWOULDBLOCK) ? "full" : strerror(errno));
        return false;
    }
    return true;
}

void PlaneLayer::loseLocked(const char* why) {
    if (connFd_ >= 0) close(connFd_);
    connFd_ = -1;
    if (connected_) ALOGI("overlay.sock: the hook's connection %s", why);
    connected_ = false;
    bufs_.dropAll();
    bufSize_ = Size();
    gen_++;
    link_++;
    shotPendingId_ = 0;   // parity-09: the hook that owed the picture is gone
    if (opts_.follow) opts_.follow->onLost();
    // Nothing meant for this hook reaches the next one: its buffers are not made any more, and its lines
    // are not sent (a new connection is told the gate and the menu as they are then). The frames stay,
    // as their fences are still waited for; gen_ keeps them from being sent.
    jobs_.clear();
    std::unique_ptr<Job> j(new Job());
    j->kind = Job::Kind::DropAll;
    queueJobLocked(std::move(j));
    outbox_.erase(std::remove_if(outbox_.begin(), outbox_.end(),
                                 [](const std::unique_ptr<Out>& o) { return o->idx < 0; }),
                  outbox_.end());
    freeCv_.notify_all();
}

// A job for pump(). It replaces a queued one for the same buffers, so a hook that sends its buffers
// again and again while the menu is hidden (nothing pumps then) holds no more than one set of each.
void PlaneLayer::queueJobLocked(std::unique_ptr<Job> j) {
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        const Job& o = **it;
        const bool replaced = (o.forSet() && j->forSet() && o.first == j->first) || (o.forFrozen() && j->forFrozen());
        it = replaced ? jobs_.erase(it) : it + 1;
    }
    j->link = link_;
    jobs_.push_back(std::move(j));
}

void PlaneLayer::acceptLocked(std::vector<KeyWrite>* /*writes*/, std::vector<std::string>* /*stage*/) {
    for (;;) {
        const int c = accept4(listenFd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (c < 0) return;   // EAGAIN: none left
        struct ucred cred;
        socklen_t cl = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 ||
            !thimsy_is_hook_peer(cred.uid, opts_.allowUid)) {
            ALOGW("overlay.sock: a peer of uid %u: refused", static_cast<unsigned>(cred.uid));
            close(c);
            continue;
        }
        // One game, one hook: a new connection (the game's process that attached last) replaces the
        // old one, whose hook lifts its gate and drops its plane when the socket closes (2A.6).
        if (connFd_ >= 0) loseLocked("is replaced by a new one");
        connFd_ = c;
        connected_ = true;
        everConnected_ = true;
        gen_++;
        ALOGI("overlay.sock: a hook connected (pid %d)", static_cast<int>(cred.pid));
        // What the layer holds now, told again (a hook that reconnected after a game's video reinit
        // keeps its connection; this is a new one): the gate, then the menu.
        if (gated_) sendLocked("pause on\n", {});
        if (shown_) sendLocked("show\n", {});
        if (keeps_) sendLocked("keep on\n", {});
        if (shown_ || gated_) nextBeatMs_ = now();
    }
}

void PlaneLayer::readLocked(int64_t t, std::vector<KeyWrite>* writes, std::vector<std::string>* stage) {
    for (int guard = 0; guard < 64 && connFd_ >= 0; guard++) {
        char buf[kLineMax];
        union {
            char b[CMSG_SPACE(sizeof(int) * kMaxFds)];
            struct cmsghdr align;
        } u;
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        struct iovec iov;
        iov.iov_base = buf;
        iov.iov_len = sizeof buf;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = u.b;
        msg.msg_controllen = sizeof u.b;
        const ssize_t n = recvmsg(connFd_, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n < 0 && errno == EINTR) continue;
        std::vector<int> fds;
        for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
            const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < count; i++) {
                int got = -1;
                memcpy(&got, CMSG_DATA(c) + sizeof(int) * i, sizeof(int));
                fds.push_back(got);
            }
        }
        auto closeAll = [&fds]() {
            for (int fd : fds)
                if (fd >= 0) close(fd);
            fds.clear();
        };
        if (n <= 0) {
            closeAll();
            loseLocked(n == 0 ? "closed" : "failed");
            return;
        }
        Msg m;
        if ((msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || !parseLine(buf, static_cast<size_t>(n), &m)) {
            closeAll();   // an unknown verb or a line Nano cannot read: ignored (2A.3)
            continue;
        }
        onMessageLocked(m, fds, t, writes, stage);
        closeAll();       // whatever the message did not take
    }
}

void PlaneLayer::onMessageLocked(const Msg& m, std::vector<int>& fds, int64_t t, std::vector<KeyWrite>* writes,
                                 std::vector<std::string>* stage) {
    switch (m.kind) {
        case Kind::Hello:
            if (m.version != kProtoVersion)
                ALOGW("overlay.sock: the hook speaks version %d, this overlay %d", m.version, kProtoVersion);
            ALOGI("overlay.sock: hello from the hook in pid %d", m.pid);
            break;
        case Kind::Buffers:
        case Kind::Alloc: {
            const bool alloc = m.kind == Kind::Alloc;
            if (!alloc && fds.size() != static_cast<size_t>(m.n)) {
                ALOGW("overlay.sock: `buffers` with %zu fds for %d buffers: ignored", fds.size(), m.n);
                break;
            }
            std::unique_ptr<Job> j(new Job());
            j->kind = alloc ? Job::Kind::Alloc : Job::Kind::Import;
            j->first = m.first;
            j->n = m.n;
            j->layout.format = m.format;
            j->layout.modifier = m.modifier;
            j->layout.w = m.w;
            j->layout.h = m.h;
            j->layout.pitch = m.pitch;
            j->alpha = m.alpha;
            j->mods = m.mods;
            if (!alloc) j->fds.swap(fds);
            queueJobLocked(std::move(j));
            // The set is gone until pump() has made the new one (its frames are not sent).
            bufs_.dropped(m.first);
            if (m.first == 0) {
                bufSize_ = Size{static_cast<int>(m.w), static_cast<int>(m.h)};
                if (layout_.w > 0 && (bufSize_.w != layout_.w || bufSize_.h != layout_.h) && !relayout_) {
                    relayout_ = true;
                    ALOGW("overlay: the hook's buffers are %dx%d, the layout %dx%d: drawn scaled, and laid out "
                          "again once the menu is hidden",
                          bufSize_.w, bufSize_.h, layout_.w, layout_.h);
                }
            }
            ALOGI("overlay.sock: %s set %d (%d x %ux%u, %s)", alloc ? "alloc for" : "buffers of", m.first, m.n, m.w,
                  m.h, alphaName(m.alpha));
            break;
        }
        case Kind::Use:
            bufs_.use(m.first);
            freeCv_.notify_all();
            break;
        case Kind::Release:
            bufs_.released(m.idx);
            freeCv_.notify_all();
            break;
        case Kind::Shown:
            if (showSentMs_ > 0)
                ALOGI("overlay: shown, %lld ms after `show` (Z9), which waited %lld ms for the first frame's GPU work",
                      static_cast<long long>(t - showSentMs_), static_cast<long long>(showWaitedMs_));
            showSentMs_ = 0;
            break;
        case Kind::Hidden:
            if (hideSentMs_ > 0) ALOGI("overlay: hidden, %lld ms after `hide`", static_cast<long long>(t - hideSentMs_));
            hideSentMs_ = 0;
            break;
        case Kind::Path: {
            const Path p = pathOf(m.text);
            if (p != path_) ALOGI("overlay: the menu's path is %s", m.text.c_str());
            path_ = p;
            for (KeyWrite& k : mirrorsFor(m)) writes->push_back(std::move(k));
            stage->push_back("path " + keyValue(m.text));
            break;
        }
        case Kind::Frozen: {
            if (fds.size() != 1) {
                ALOGW("overlay.sock: `frozen` with %zu fds: ignored", fds.size());
                break;
            }
            std::unique_ptr<Job> j(new Job());
            j->kind = Job::Kind::Frozen;
            j->layout.format = m.format;
            j->layout.modifier = m.modifier;
            j->layout.w = m.w;
            j->layout.h = m.h;
            j->layout.pitch = m.pitch;
            j->layout.offset = m.offset;
            j->fds.swap(fds);
            queueJobLocked(std::move(j));
            break;
        }
        case Kind::Shader:
        case Kind::Grid:
        case Kind::Target:
            for (KeyWrite& k : mirrorsFor(m)) writes->push_back(std::move(k));
            break;
        case Kind::Samples:
            if (fds.size() != 1 || !opts_.follow) {
                ALOGW("overlay.sock: `samples` with %zu fds%s: ignored", fds.size(), opts_.follow ? "" : " (no follow)");
                break;
            }
            opts_.follow->onSamples(m.n, fds[0]);   // takes the fd
            fds.clear();
            break;
        case Kind::Shot: {
            if (m.shotId != shotPendingId_) {
                ALOGW("overlay.sock: `shot %d` with %d pending: ignored", m.shotId, shotPendingId_);
                break;
            }
            shotPendingId_ = 0;
            if (!m.text.empty()) {
                ALOGW("screenshot: the hook could not take it (%s)", m.text.c_str());
                break;
            }
            if (fds.size() != 1) {
                ALOGW("overlay.sock: `shot` with %zu fds: ignored", fds.size());
                break;
            }
            const int fd = fds[0];
            fds.clear();
            if (opts_.shotSink) {
                opts_.shotSink(fd, m.w, m.h, m.pitch);   // takes the fd; must not call back into the layer
            } else {
                ALOGW("screenshot: no writer for the hook's %ux%u picture", m.w, m.h);
                close(fd);
            }
            break;
        }
        case Kind::Unknown: break;
    }
}

void PlaneLayer::linkLoop() {
    bool stuckLogged = false;
    for (;;) {
        std::vector<KeyWrite> writes;
        std::vector<std::string> stage;
        void* fence = nullptr;
        Gpu* waitGpu = nullptr;
        int timeoutMs = -1;
        struct pollfd pfd[3];
        nfds_t np = 0;
        int connAt = -1;
        bool beatStage = false;
        bool doRelayout = false;
        Size relayoutAt;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!running_) break;
            const int64_t t = now();
            // The outbox, in order: a frame waits for its fence; everything behind it waits too.
            while (!outbox_.empty()) {
                Out& o = *outbox_.front();
                if (!o.fenceDone) {
                    fence = o.fence;
                    break;
                }
                if (o.idx >= 0) {
                    const bool live = connected_ && o.gen == gen_ && bufs_.epoch(o.idx) == o.epoch;
                    const bool sent = live && sendLocked(o.line, {});
                    bufs_.signalled(o.idx, o.epoch, sent);
                    if (!sent) freeCv_.notify_all();
                } else if (connected_) {
                    if (sendLocked(o.line, o.fds)) {
                        if (o.line == "show\n") {
                            showSentMs_ = t;
                            showWaitedMs_ = t - o.queuedMs;   // behind its first frame's GPU work
                        }
                        if (o.line == "hide\n") hideSentMs_ = t;
                    }
                }
                outbox_.pop_front();
            }
            // The heartbeat (section 8 guard 2): while the menu is shown or the gate holds, unless a
            // frame's fence has been pending too long (the overlay's GPU work is stuck, so the watchdogs
            // must see it as hung).
            if (shown_ || gated_) {
                if (t >= nextBeatMs_) {
                    const bool stuck = fence != nullptr && t - outbox_.front()->queuedMs >= kStuckMs;
                    if (!stuck) {
                        if (connected_) sendLocked("heartbeat\n", {});
                        beatStage = true;
                        beating_ = true;
                        stuckLogged = false;
                    } else if (!stuckLogged) {
                        stuckLogged = true;
                        ALOGW("overlay: a frame's GPU fence pending for %d ms: no heartbeat", kStuckMs);
                    }
                    nextBeatMs_ = t + kHeartbeatMs;
                }
                timeoutMs = static_cast<int>(std::max<int64_t>(0, nextBeatMs_ - t));
            } else if (beating_) {
                beating_ = false;
                stage.push_back("heartbeat off");
            }
            // No hook by first_frame_timeout_s: the menu cannot reach this game (overlay.md 4.5).
            if (!everConnected_ && !missReported_) {
                const int64_t deadline = startedMs_ + opts_.firstFrameTimeoutMs;
                if (t >= deadline) {
                    missReported_ = true;
                    path_ = Path::None;
                    const std::string text =
                        "none no hook within " + std::to_string(opts_.firstFrameTimeoutMs / 1000) + " s";
                    ALOGW("overlay: %s", text.c_str());
                    writes.push_back({kPathKey, keyValue(text)});
                    stage.push_back("path none no-hook");
                } else {
                    const int left = static_cast<int>(deadline - t);
                    timeoutMs = timeoutMs < 0 ? left : std::min(timeoutMs, left);
                }
            }
            // A shot unanswered in kShotTimeoutMs is dropped (parity-09), logged only.
            if (shotPendingId_ != 0) {
                if (t >= shotDeadlineMs_) {
                    ALOGW("screenshot: no answer in %d ms; the shot is dropped", kShotTimeoutMs);
                    shotPendingId_ = 0;
                } else {
                    const int left = static_cast<int>(shotDeadlineMs_ - t);
                    timeoutMs = timeoutMs < 0 ? left : std::min(timeoutMs, left);
                }
            }
            // A relayout (CU-OVERLAY-NANO-4) once the layer is idle: neither shown nor gated. Started
            // here, when the menu hides or the buffers change, never from a summon's pump, so no
            // summon is lost. Once; every line above (the `hide`) has gone out first. A hook that came
            // back at the layout's size needs none; with no hook's buffers (it is lost) it waits.
            if (relayout_ && bufSize_.w > 0 && bufSize_.w == layout_.w && bufSize_.h == layout_.h) relayout_ = false;
            if (relayout_ && !shown_ && !gated_ && bufSize_.w > 0 && outbox_.empty()) {
                doRelayout = true;
                relayout_ = false;
                relayoutAt = bufSize_;
            }
            if (fence != nullptr) {
                std::lock_guard<std::mutex> wl(gWaiterMu);
                waitGpu = gWaiter.gpu;
                gWaiter.busy = waitGpu != nullptr;
            }
            pfd[np++] = {listenFd_, POLLIN, 0};
            pfd[np++] = {wakeFd_, POLLIN, 0};
            if (connFd_ >= 0) {
                connAt = static_cast<int>(np);
                pfd[np++] = {connFd_, POLLIN, 0};
            }
        }

        // Outside the lock: the store and the stage.
        for (const KeyWrite& k : writes) opts_.setKey(k.key, k.value);
        if (beatStage) stage.insert(stage.begin(), "heartbeat");
        for (const std::string& v : stage) {
            bool logFailure;
            {
                std::lock_guard<std::mutex> lock(mu_);
                logFailure = !stageFailLogged_ || v != "heartbeat";
            }
            const bool ok = opts_.stageSend(v, logFailure);
            std::lock_guard<std::mutex> lock(mu_);
            if (v == "heartbeat") stageFailLogged_ = !ok;
        }
        if (doRelayout) {
            std::lock_guard<std::mutex> lock(mu_);
            if (shown_ || gated_) {   // summoned while the stage was told: once it is hidden again
                doRelayout = false;
                relayout_ = true;
            }
        }
        if (doRelayout) {
            // The game's mode is not the one the layout predicted (a TV, a mode set): this process
            // starts again at the hook's size, which kLayoutKey carries to the next one (the hook's
            // `buffers` may come after that one's layout). thimsy-stage starts it again (1 s), and the
            // hook re-sends its buffers at the new connection.
            ALOGW("overlay: laying out again at the hook's size %dx%d: the overlay starts again", relayoutAt.w,
                  relayoutAt.h);
            opts_.setKey(kLayoutKey, sizeText(relayoutAt));
            opts_.relayout();
        }

        // Follow Screen over the game (W40-D12b): outside the lock, as it reads keys and writes the colour.
        if (opts_.follow) {
            bool conn;
            {
                std::lock_guard<std::mutex> lock(mu_);
                conn = connected_;
            }
            int followMs = -1;
            const std::string line = opts_.follow->tick(now(), conn, &followMs);
            if (!line.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                if (!connected_ || !sendLocked(line, {})) opts_.follow->unsent();
            }
            if (followMs >= 0) timeoutMs = timeoutMs < 0 ? followMs : std::min(timeoutMs, followMs);
        }

        // A frame's fence: the socket is looked at without waiting first, then the fence for a slice.
        const int pollMs = fence != nullptr ? 0 : timeoutMs;
        const int r = poll(pfd, np, pollMs);
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!running_) {
                if (fence != nullptr) {
                    std::lock_guard<std::mutex> wl(gWaiterMu);
                    gWaiter.busy = false;
                    gWaiterCv.notify_all();
                }
                break;
            }
            if (r > 0) {
                std::vector<KeyWrite> w2;
                std::vector<std::string> s2;
                if (pfd[1].revents & POLLIN) {
                    uint64_t v;
                    ssize_t n = read(wakeFd_, &v, sizeof v);
                    (void)n;
                }
                if (pfd[0].revents & POLLIN) acceptLocked(&w2, &s2);
                if (connAt >= 0 && connFd_ >= 0 && pfd[connAt].fd == connFd_ &&
                    (pfd[connAt].revents & (POLLIN | POLLHUP | POLLERR)))
                    readLocked(now(), &w2, &s2);
                writes.swap(w2);
                stage.swap(s2);
            } else {
                writes.clear();
                stage.clear();
            }
        }
        for (const KeyWrite& k : writes) opts_.setKey(k.key, k.value);
        for (const std::string& v : stage) opts_.stageSend(v, true);

        if (fence != nullptr) {
            // The frame's fence. The Out gives the fence up under the lock before it is destroyed, so
            // detach() (which waits for gWaiter.busy) never destroys it a second time.
            // With no Gpu to wait on (detach() is taking it) the Out is left as it is: detach() collects
            // its fence and drops it.
            bool drop = false;
            if (waitGpu != nullptr) {
                const int got = waitGpu->waitFence(fence, kFenceSliceMs);
                std::lock_guard<std::mutex> lock(mu_);
                if (got != 0 && !outbox_.empty() && outbox_.front()->fence == fence) {
                    outbox_.front()->fence = nullptr;
                    outbox_.front()->fenceDone = true;
                    drop = true;
                }
            }
            if (drop) waitGpu->dropFence(fence);
            std::lock_guard<std::mutex> wl(gWaiterMu);
            gWaiter.busy = false;
            gWaiterCv.notify_all();
        }
    }
}

bool PlaneLayer::attach(std::unique_ptr<Gpu> gpu, int w, int h) {
    if (!gpu || w <= 0 || h <= 0) return false;
    if (!gpu->begin(w, h)) {
        ALOGE("overlay: no canvas at %dx%d", w, h);
        return false;
    }
    gpu_ = std::move(gpu);
    {
        std::lock_guard<std::mutex> wl(gWaiterMu);
        gWaiter.gpu = gpu_.get();
    }
    bool relayout = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        layout_ = Size{w, h};
        if (bufSize_.w > 0 && (bufSize_.w != w || bufSize_.h != h)) relayout = relayout_ = true;
    }
    ALOGI("overlay: laid out at %dx%d", w, h);
    pump();
    if (relayout) wake();   // the link thread starts the relayout once the layer is idle
    return true;
}

void PlaneLayer::detach() {
    if (!gpu_) return;
    {
        std::unique_lock<std::mutex> wl(gWaiterMu);
        gWaiter.gpu = nullptr;
        gWaiterCv.wait(wl, [] { return !gWaiter.busy; });
    }
    std::vector<void*> fences;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (gated_ && connected_) sendLocked("pause off\n", {});   // the game is never left gated
        activityLocked(false, false);
        gen_++;
        // The buffers go with the Gpu, and the hook sends them once per connection: it is hung up on, so
        // it comes back (after 1 s) and sends them to the next layer. The link thread closes the socket
        // (loseLocked) when it sees the hang-up; Follow Screen's map is that thread's.
        if (connFd_ >= 0) shutdown(connFd_, SHUT_RDWR);
        connected_ = false;
        bufs_.dropAll();
        bufSize_ = Size();
        jobs_.clear();
        for (auto& o : outbox_) {
            if (!o->fenceDone && o->fence != nullptr) fences.push_back(o->fence);
            o->fence = nullptr;
            o->fenceDone = true;
        }
        layout_ = Size();
        relayout_ = false;
        freeCv_.notify_all();
    }
    wake();
    for (void* f : fences) gpu_->dropFence(f);
    gpu_->end();
    gpu_.reset();
}

void PlaneLayer::pump() {
    if (!gpu_) return;   // the jobs wait for the layer
    std::deque<std::unique_ptr<Job>> jobs;
    {
        std::lock_guard<std::mutex> lock(mu_);
        jobs.swap(jobs_);
    }
    // Whether the hook a job came from is still the one connected (mu_ held). A lost hook's buffers are
    // not made; those made meanwhile go with the DropAll its loss queued.
    const auto live = [this](const Job& j) { return j.link == link_; };
    for (auto& j : jobs) {
        if (j->ofTheHook()) {
            std::lock_guard<std::mutex> lock(mu_);
            if (!live(*j)) continue;
        }
        switch (j->kind) {
            case Job::Kind::Import: {
                for (int i = j->first; i < j->first + kSetSize; i++) gpu_->dropTarget(i);
                bool ok = true;
                for (int i = 0; i < j->n && ok; i++) ok = gpu_->importTarget(j->first + i, j->fds[static_cast<size_t>(i)], j->layout);
                if (!ok) {
                    for (int i = j->first; i < j->first + kSetSize; i++) gpu_->dropTarget(i);
                    ALOGE("overlay: the hook's buffers of set %d cannot be imported", j->first);
                }
                std::lock_guard<std::mutex> lock(mu_);
                if (!live(*j)) break;
                if (ok) {
                    bufs_.made(j->first, j->n);
                    if (j->first == 0) bufAlpha_ = j->alpha;   // the linear set is always premultiplied
                } else {
                    bufs_.dropped(j->first);
                }
                freeCv_.notify_all();
                break;
            }
            case Job::Kind::Alloc: {
                for (int i = j->first; i < j->first + kSetSize; i++) gpu_->dropTarget(i);
                std::vector<int> fds;
                Layout l;
                const bool ok = gpu_->allocTargets(j->first, j->n, j->layout.format, j->layout.w, j->layout.h, j->mods,
                                                   &fds, &l);
                if (!ok || fds.size() != static_cast<size_t>(j->n) || l.offset != 0) {
                    for (int fd : fds)
                        if (fd >= 0) close(fd);
                    for (int i = j->first; i < j->first + kSetSize; i++) gpu_->dropTarget(i);
                    ALOGE("overlay: Nano's own buffers for set %d (%ux%u) cannot be made", j->first, j->layout.w,
                          j->layout.h);
                    break;
                }
                std::unique_ptr<Out> o(new Out());
                o->line = buffersLine(j->first, j->n, l.format, l.modifier, l.w, l.h, l.pitch, j->alpha);
                o->fds.swap(fds);
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (!live(*j)) break;
                    bufs_.made(j->first, j->n);
                    if (j->first == 0) bufAlpha_ = j->alpha;
                    outbox_.push_back(std::move(o));
                    freeCv_.notify_all();
                }
                wake();
                break;
            }
            case Job::Kind::Frozen: {
                const bool ok = gpu_->importFrozen(j->fds.empty() ? -1 : j->fds[0], j->layout);
                if (!ok) ALOGW("overlay: the paused frame cannot be imported: the menu goes over black");
                break;
            }
            case Job::Kind::DropAll:
                for (int i = 0; i < kBufs; i++) gpu_->dropTarget(i);
                gpu_->dropFrozen();
                break;
            case Job::Kind::DropFrozen: gpu_->dropFrozen(); break;
        }
    }
}

void PlaneLayer::bindCanvas() {
    if (gpu_) gpu_->bindCanvas();
}

bool PlaneLayer::present() {
    pump();
    if (!gpu_) return false;
    int idx = -1;
    uint32_t epoch = 0;
    uint64_t gen = 0;
    Alpha form = Alpha::Premult;
    {
        std::unique_lock<std::mutex> lock(mu_);
        if (!connected_ || !bufs_.anyInActiveSet()) return false;
        idx = bufs_.take();
        if (idx < 0) {
            freeCv_.wait_for(lock, std::chrono::milliseconds(kFreeWaitMs),
                             [this] { return !connected_ || bufs_.anyFreeInActiveSet(); });
            if (connected_) idx = bufs_.take();
        }
        if (idx < 0) return false;   // the hook holds every buffer: this frame is dropped
        epoch = bufs_.epoch(idx);
        gen = gen_;
        form = renderForm(path_, idx >= kLinearSet ? Alpha::Premult : bufAlpha_, opaque_);
    }
    const bool ok = gpu_->finish(idx, form);
    void* f = ok ? gpu_->fence() : nullptr;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!ok) {
            bufs_.signalled(idx, epoch, false);
            return false;
        }
        std::unique_ptr<Out> o(new Out());
        o->line = frameLine(idx);
        o->idx = idx;
        o->epoch = epoch;
        o->gen = gen;
        o->fence = f;
        o->fenceDone = f == nullptr;
        o->queuedMs = now();
        outbox_.push_back(std::move(o));
    }
    wake();
    return true;
}

bool PlaneLayer::sendVerb(const std::string& verb) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!running_) return false;
        if (verb == "hide") {
            // Frames not yet sent never reach the hook: the next raise starts from its own first frame.
            gen_++;
            std::unique_ptr<Job> j(new Job());
            j->kind = Job::Kind::DropFrozen;
            queueJobLocked(std::move(j));
        }
        if (!connected_) return false;
        // The state moves with its line, not only with the setActivity() that follows: a hook that
        // connects in between is told it (acceptLocked).
        if (verb == "show") activityLocked(true, gated_);
        else if (verb == "hide") activityLocked(false, false);   // the hook lifts its gate too
        else if (verb == "pause on") activityLocked(shown_, true);
        else if (verb == "pause off") activityLocked(shown_, false);
        queueLineLocked(verb);
        if (verb == "show" && keeps_) queueLineLocked("keep on");
    }
    wake();
    return true;
}

void PlaneLayer::queueLineLocked(const std::string& line) {
    std::unique_ptr<Out> o(new Out());
    o->line = line + "\n";
    o->queuedMs = now();
    outbox_.push_back(std::move(o));
}

bool PlaneLayer::requestShot() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!running_ || !connected_) {
            ALOGW("screenshot: no hook to ask");
            return false;
        }
        if (shotPendingId_ != 0) {
            ALOGW("screenshot: shot %d is still pending; this tap is ignored", shotPendingId_);
            return false;
        }
        shotPendingId_ = shotNextId_++;
        if (shotNextId_ <= 0) shotNextId_ = 1;
        shotDeadlineMs_ = now() + kShotTimeoutMs;
        std::unique_ptr<Out> o(new Out());
        o->line = shotLine(shotPendingId_);
        outbox_.push_back(std::move(o));
    }
    wake();
    return true;
}

bool PlaneLayer::shotPending() const {
    std::lock_guard<std::mutex> lock(mu_);
    return shotPendingId_ != 0;
}

void PlaneLayer::setActivity(bool shown, bool gated) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        activityLocked(shown, gated);
    }
    wake();
}

void PlaneLayer::activityLocked(bool shown, bool gated) {
    const bool wasActive = shown_ || gated_;
    if (shown != shown_) keeps_ = shown && opaque_;   // the hook forgets it at `hide`
    shown_ = shown;
    gated_ = gated;
    if (!wasActive && (shown || gated)) nextBeatMs_ = now();   // the first beat arms the stage's watch
}

void PlaneLayer::setOpaque(bool opaque) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        opaque_ = opaque;
    }
    keepPicture(opaque);
}

void PlaneLayer::keepPicture(bool keep) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        keep = keep && shown_ && opaque_;
        if (keep == keeps_) return;
        keeps_ = keep;
        if (!connected_) return;   // a hook that connects is told it (acceptLocked)
        queueLineLocked(keep ? "keep on" : "keep off");
    }
    wake();
}

bool PlaneLayer::connected() const {
    std::lock_guard<std::mutex> lock(mu_);
    return connected_;
}

Path PlaneLayer::path() const {
    std::lock_guard<std::mutex> lock(mu_);
    return path_;
}

Size PlaneLayer::bufferSize() const {
    std::lock_guard<std::mutex> lock(mu_);
    return bufSize_;
}

bool PlaneLayer::relayoutWanted() const {
    std::lock_guard<std::mutex> lock(mu_);
    return relayout_;
}

Size PlaneLayer::carriedSize() const {
    std::lock_guard<std::mutex> lock(mu_);
    return carried_;
}

// ---- The process -----------------------------------------------------------------------------------

namespace {
std::mutex gProcMu;
PlaneLayer* gPlane = nullptr;   // never freed while the process runs: the seam reaches it from any call
GpuFactory gFactory;
}  // namespace

bool enableOverlayProcess(Options options, GpuFactory factory) {
    if (!options.shotSink) options.shotSink = screenshot::saveAsync;   // parity-09's writer
    std::lock_guard<std::mutex> lock(gProcMu);
    if (gPlane != nullptr) return gPlane->started();
    PlaneLayer* plane = new PlaneLayer(std::move(options));
    if (!plane->start()) {
        delete plane;
        return false;
    }
    gPlane = plane;
    gFactory = std::move(factory);
    return true;
}

NextGame nextGame() {
    const char* env = getenv(kLaunchJsonEnv);
    const std::string path = env && *env ? env : kLaunchJson;
    NextGame next;
    next.firstFrameTimeoutMs = firstFrameTimeoutMs(path);
    next.port = launchIsPort(path);
    if (PlaneLayer* plane = processPlane()) plane->nextGame(next.firstFrameTimeoutMs);
    return next;
}

bool requestShot() {
    PlaneLayer* plane = processPlane();
    return plane != nullptr && plane->requestShot();
}

bool overlayProcess() {
    std::lock_guard<std::mutex> lock(gProcMu);
    return gPlane != nullptr && gPlane->started() && static_cast<bool>(gFactory);
}

PlaneLayer* processPlane() {
    std::lock_guard<std::mutex> lock(gProcMu);
    return gPlane;
}

GpuFactory processGpuFactory() {
    std::lock_guard<std::mutex> lock(gProcMu);
    return gFactory;
}

void stopOverlayProcess() {
    PlaneLayer* plane;
    {
        std::lock_guard<std::mutex> lock(gProcMu);
        plane = gPlane;
        gPlane = nullptr;
        gFactory = nullptr;
    }
    delete plane;
}

}  // namespace overlayplane
}  // namespace nanolinux
