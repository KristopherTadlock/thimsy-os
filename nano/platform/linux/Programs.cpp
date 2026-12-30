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

// The programs on the games drive: see Programs.h.

#define LOG_TAG "ThimsyPrograms"

#include "Programs.h"

#include <stdio.h>
#include <sys/stat.h>

#include <atomic>
#include <mutex>
#include <string_view>
#include <utility>

#include <log/log.h>
#include <nanocompat/nanocompat.h>  // addPropertyObserver

#include "NanoFrameFlag.h"  // FrameFlag::wake: the open screen shows the new look
#include "NanoJson.h"

namespace nanolinux {
namespace programs {

namespace {

namespace emudefs = android::nanoemudefs;
namespace njson = android::njson;

constexpr size_t kMaxFile = 4 * 1024 * 1024;
constexpr size_t kMaxPrograms = 4096;

bool fail(std::string* why, const std::string& text) {
    if (why) *why = text;
    return false;
}

bool readFile(const std::string& path, std::string* out) {
    out->clear();
    if (path.empty()) return false;
    FILE* f = fopen(path.c_str(), "rbe");
    if (!f) return false;
    char buf[16384];
    size_t n;
    while (out->size() <= kMaxFile && (n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    const bool ok = !ferror(f) && out->size() <= kMaxFile;
    fclose(f);
    return ok;
}

struct State {
    std::mutex mu;
    std::string listFile = kListFile, lookFile = kLookFile;
    std::shared_ptr<const Snapshot> now;
    std::function<void()> handler;
    bool observed = false;
    std::atomic<unsigned> changes{0}, installs{0};
};
State& state() {
    static State* s = new State;   // never destroyed: the watcher thread may outlive main's statics
    return *s;
}

std::shared_ptr<const Snapshot> readAll(const std::string& listFile, const std::string& lookFile) {
    auto snap = std::make_shared<Snapshot>();
    std::string text, why;
    if (!readFile(listFile, &text)) return snap;   // a system with its programs in it
    if (!parseList(text, &snap->list, &why)) ALOGE("%s: %s", listFile.c_str(), why.c_str());
    if (!snap->list.empty() && readFile(lookFile, &text)) snap->look = parseLook(text);
    return snap;
}

void lookAgain() {
    State& s = state();
    std::function<void()> handler;
    bool other = false;
    {
        // Under the lock, so of two looks at once the later one read stays.
        std::lock_guard<std::mutex> lock(s.mu);
        if (!s.now || s.now->list.empty()) return;
        auto next = std::make_shared<Snapshot>(*s.now);
        std::string text;
        next->look = readFile(s.lookFile, &text) ? parseLook(text) : Look();
        for (const Program& p : next->list) other = other || next->counts(p) != s.now->counts(p);
        s.now = std::move(next);
        handler = s.handler;
    }
    if (other) s.installs.fetch_add(1);
    s.changes.fetch_add(1);
    if (other && handler) handler();
    android::FrameFlag::wake();
}

const char* reasonOf(Condition c) {
    switch (c) {
        case Condition::Missing: return "missing";
        case Condition::Other: return "other";
        case Condition::Damaged: return "damaged";
        case Condition::Ok: break;
    }
    return "";
}

}  // namespace

bool parseList(const std::string& text, std::vector<Program>* out, std::string* why) {
    out->clear();
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return fail(why, "not a JSON object");
    if (root.getInt("format", -1) != 1) return fail(why, "a format that is not known here");
    const njson::Value* list = root.find("programs");
    if (!list || !list->isArray() || list->arr.size() > kMaxPrograms) return fail(why, "no list of programs");
    std::vector<Program> programs;
    programs.reserve(list->arr.size());
    for (const njson::Value& e : list->arr) {
        Program p;
        p.id = e.getString("id");
        p.group = e.getString("group");
        p.name = e.getString("name");
        p.version = e.getString("version");
        const njson::Value* size = e.find("size");
        if (p.id.empty() || p.group.empty() || p.name.empty() || !size || !(size->asNumber(-1) >= 0))
            return fail(why, "a program without an id, a group, a name or a size");
        p.size = (long long)size->asNumber();
        if (const njson::Value* provides = e.find("provides")) {
            if (!provides->isArray()) return fail(why, p.id + ": provides is not a list");
            for (const njson::Value& path : provides->arr) {
                if (!path.isString() || path.str.empty() || path.str[0] != '/')
                    return fail(why, p.id + ": provides holds something that is not a path");
                p.provides.push_back(path.str);
            }
        }
        programs.push_back(std::move(p));
    }
    *out = std::move(programs);
    return true;
}

Look parseLook(const std::string& text) {
    Look look;
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject() || root.getInt("format", -1) != 1) return look;
    const std::string s = root.getString("state");
    if (s == "preparing") look.drive = Drive::Preparing;
    else if (s == "nodrive") look.drive = Drive::NoDrive;
    else if (s == "none") look.drive = Drive::None;
    else if (s == "ready") look.drive = Drive::Ready;
    if (look.drive != Drive::Ready) return look;
    if (const njson::Value* programs = root.find("programs"))
        for (const auto& kv : programs->obj) {
            const std::string c = kv.second.asString();
            look.programs[kv.first] = c == "missing"   ? Condition::Missing
                                      : c == "other"   ? Condition::Other
                                      : c == "damaged" ? Condition::Damaged
                                                       : Condition::Ok;
        }
    return look;
}

const Program* Snapshot::byId(const std::string& id) const {
    for (const Program& p : list)
        if (p.id == id) return &p;
    return nullptr;
}

const Program* Snapshot::providing(const std::string& path) const {
    for (const Program& p : list)
        for (const std::string& have : p.provides)
            if (have == path) return &p;
    return nullptr;
}

Condition Snapshot::conditionOf(const Program& p) const {
    if (look.drive != Drive::Ready) return Condition::Ok;
    const auto it = look.programs.find(p.id);
    return it == look.programs.end() ? Condition::Ok : it->second;
}

bool Snapshot::refuses(const std::vector<std::string>& words, std::string* why, std::string* id) const {
    if (list.empty() || look.drive == Drive::Unknown) return false;
    for (const std::string& word : words) {
        if (word.empty() || word[0] != '/') continue;
        const Program* p = providing(word);
        if (!p) continue;
        const char* reason = look.drive == Drive::Preparing ? "preparing"
                             : look.drive == Drive::NoDrive ? "nodrive"
                             : look.drive == Drive::None    ? "missing"
                                                            : reasonOf(conditionOf(*p));
        if (!*reason) continue;
        if (why) *why = reason;
        if (id) *id = p->id;
        return true;
    }
    return false;
}

std::shared_ptr<const Snapshot> current() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    if (!s.observed) {
        s.observed = true;   // before the first read, so no look between the two is missed
        nanocompat::addPropertyObserver(kRevKey, [](std::string_view, std::string_view) { lookAgain(); });
    }
    if (!s.now) s.now = readAll(s.listFile, s.lookFile);
    return s.now;
}

void setChangeHandler(std::function<void()> handler) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.handler = std::move(handler);
}

unsigned changes() { return state().changes.load(); }
unsigned installs() { return state().installs.load(); }

bool installed(const emudefs::Definition& def, const std::string& root) {
    if (!def.launch.empty() && !def.launch[0].argv.empty()) {
        const auto snap = current();
        if (const Program* p = snap->providing(def.launch[0].argv[0])) return snap->counts(*p);
    }
    return emudefs::installed(def, root);
}

bool coreThere(const std::string& path, const std::string& root) {
    const auto snap = current();
    if (const Program* p = snap->providing(path)) return snap->counts(*p);
    struct stat st;
    return stat((root + path).c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

void useFilesForTest(const std::string& list, const std::string& look) {
    current();   // the observer
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.listFile = list;
    s.lookFile = look;
    s.now = readAll(list, look);
}

}  // namespace programs
}  // namespace nanolinux
