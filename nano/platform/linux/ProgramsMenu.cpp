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

// Linux's Programs seam: see platform/seams/Programs.h and ProgramsMenu.h. The session does the work
// (thimsy-session's modules/programs.rs): Nano may not write to Linux/opt, and a program in use must stay.

#define LOG_TAG "ThimsyPrograms"

#include "ProgramsMenu.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>

#include <cutils/properties.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "Emulators.h"
#include "Launcher.h"
#include "NanoAtomicFile.h"
#include "NanoFrameFlag.h"
#include "NanoI18n.h"
#include "NanoOtaRules.h"
#include "SysSeams.h"
#include "UpdaterLinux.h"

namespace nanolinux {
namespace programs {

namespace {

namespace seam = nanoseam::programs;
using android::trDyn;

constexpr int kAnswerMs = 20000;

std::string getProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// The build's own name, which the update files are called by (card.sh's card_release), not the shown version.
std::string buildVersion() { return getProp("ro.thimsy.build.version"); }
std::string deviceId() { return getProp("ro.thimsy.device.id"); }

std::string gPackageDir = updater::kPackageDir;
std::string gStorage = "/storage";
int gStartTimeoutMs = kStartTimeoutMs;

// text with the name in it.
std::string filled(const char* text, const std::string& name) {
    std::string s = text;
    const size_t at = s.find("%1$s");
    if (at != std::string::npos) s.replace(at, 4, name);
    return s;
}

// The copying, from its key's writes.
struct Copy {
    std::mutex mu;
    std::string group;          // get()'s, until its result was taken
    bool asked = false;         // get() asked and nothing was said yet
    std::condition_variable said;
    int percent = -1;
    bool ended = false;
    std::string reason;         // why it failed
    bool observed = false;
    std::atomic<bool> toTake{false};
    std::atomic<unsigned> changes{0};
};
Copy& copy() {
    static Copy* c = new Copy;   // as Programs.cpp's State
    return *c;
}

void onState(std::string_view value) {
    Copy& c = copy();
    {
        std::lock_guard<std::mutex> lock(c.mu);
        const std::string v(value);
        if (v.compare(0, 8, "copying:") == 0) {
            c.percent = std::min(100, std::max(0, atoi(v.c_str() + 8)));
        } else if (v == "done" || v.compare(0, 7, "failed:") == 0) {
            // One from before get() asked, or that another Nano has already said, has no copying before it.
            if (c.percent < 0 && c.group.empty()) return;
            c.percent = -1;
            c.ended = true;
            c.reason = v == "done" ? std::string() : v.substr(7);
        } else {
            return;
        }
        c.asked = false;
        c.toTake.store(c.ended);
        c.changes.fetch_add(1);
    }
    c.said.notify_all();
    android::FrameFlag::wake();
}

void observe() {
    Copy& c = copy();
    {
        std::lock_guard<std::mutex> lock(c.mu);
        if (c.observed) return;
        c.observed = true;
    }
    nanocompat::addPropertyObserver(kStateKey, [](std::string_view, std::string_view v) { onState(v); });
    // Copying that a Nano before this one asked for goes on.
    const std::string now = getProp(kStateKey);
    if (now.compare(0, 8, "copying:") == 0) onState(now);
}

std::string nameOfGroup(const Snapshot& snap, const std::string& group) {
    const Program* p = snap.byId(group);
    return p ? p->name : group;
}

}  // namespace

std::vector<seam::Row> rowsOf(const Snapshot& snap) {
    struct Count {
        int all = 0, missing = 0, other = 0, damaged = 0;
    };
    std::vector<seam::Row> rows;
    std::vector<Count> counts;
    for (const Program& p : snap.list) {
        size_t i = 0;
        while (i < rows.size() && rows[i].group != p.group) i++;
        if (i == rows.size()) {
            seam::Row r;
            r.group = p.group;
            r.name = nameOfGroup(snap, p.group);
            if (const Program* main = snap.byId(p.group)) r.version = main->version;
            rows.push_back(std::move(r));
            counts.emplace_back();
        }
        rows[i].bytes += p.size;
        counts[i].all++;
        const Condition c = snap.conditionOf(p);
        counts[i].missing += c == Condition::Missing;
        counts[i].other += c == Condition::Other;
        counts[i].damaged += c == Condition::Damaged;
    }
    for (size_t i = 0; i < rows.size(); i++) {
        const Count& c = counts[i];
        rows[i].state = snap.look.drive == Drive::None    ? seam::State::Missing
                        : snap.look.drive != Drive::Ready ? seam::State::Unknown
                        : c.damaged                       ? seam::State::Damaged
                        : c.other                         ? seam::State::Other
                        : c.missing == c.all              ? seam::State::Missing
                        : c.missing                       ? seam::State::Partly
                                                          : seam::State::Installed;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const seam::Row& a, const seam::Row& b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return rows;
}

std::string pickSource(const std::vector<std::string>& dirs, const std::string& device, const std::string& version) {
    std::vector<nanoota::UpdateFile> found;
    for (const std::string& dir : dirs) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (struct dirent* e = readdir(d)) {
            nanoota::UpdateFile f;
            f.name = e->d_name;
            if (!nanoota::offered(f.name, updater::kSuffix)) continue;
            f.path = dir + "/" + f.name;
            struct stat st;
            if (stat(f.path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            f.size = (uint64_t)st.st_size;
            f.mtime = (int64_t)st.st_mtime;
            found.push_back(std::move(f));
        }
        closedir(d);
    }
    std::string second;
    for (const nanoota::UpdateFile& f : nanoota::listed(std::move(found))) {
        std::map<std::string, std::string> kv;
        if (!updater::readManifest(f.path, &kv, nullptr)) continue;
        if (kv["device"] != device || kv["needs"] != "programs") continue;
        if (kv["kind"] == "whole" && kv["version"] == version) return f.path;
        if (second.empty()) second = f.path;
    }
    return second;
}

std::string fullFileName(const std::string& version, const std::string& device) {
    return "thimsy-linux-" + version + "-full-" + device + updater::kSuffix;
}

std::string whyText(const std::string& why, const std::string& name) {
    if (why == "missing") return filled(trDyn("%1$s is not on this card. You can get it back in Settings > Programs."), name);
    if (why == "other")
        return filled(trDyn("%1$s on this card belongs to another version of Thimsy. You can get the right one in Settings > Programs."), name);
    if (why == "damaged") return filled(trDyn("The file of %1$s is damaged. You can get it back in Settings > Programs."), name);
    if (why == "nodrive") return filled(trDyn("%1$s is on the games drive, which is not ready."), name);
    if (why == "preparing") return trDyn("The games drive is still being prepared. Try again in a few minutes.");
    return trDyn("The game did not start");
}

std::string failedText(const std::string& reason) {
    if (reason == "nofile")
        return filled(trDyn("Copy the file %1$s to the card, then try again."), fullFileName(buildVersion(), deviceId()));
    if (reason == "version") return trDyn("This update file does not have the programs of the version you are using.");
    if (reason == "busy") return trDyn("Programs or an update are being copied. Try again when that is done.");
    for (const char* known : {"device", "damaged", "format", "nodrive", "io"})
        if (reason == known) return trDyn(updater::reasonText(reason).c_str());
    if (reason.compare(0, 6, "space:") == 0) return trDyn(updater::reasonText(reason).c_str());
    return trDyn("The programs could not be copied. Restart the system and try again.");
}

void usePlacesForTest(const std::string& packageDir, const std::string& storage, int startTimeoutMs) {
    gPackageDir = packageDir;
    gStorage = storage;
    gStartTimeoutMs = startTimeoutMs;
}

}  // namespace programs
}  // namespace nanolinux

namespace nanoseam {
namespace programs {

namespace here = nanolinux::programs;
namespace emudefs = android::nanoemudefs;

bool listed() {
    // The list does not change while the system runs.
    static const bool on = []() {
        if (here::current()->list.empty()) return false;
        here::observe();
        return true;
    }();
    return on;
}

unsigned changes() { return here::changes() + here::copy().changes.load(); }
unsigned installs() { return here::installs(); }

View view() {
    View v;
    here::observe();
    const auto snap = here::current();
    v.drive = (Drive)snap->look.drive;
    v.rows = here::rowsOf(*snap);
    here::Copy& c = here::copy();
    std::lock_guard<std::mutex> lock(c.mu);
    v.copying = c.percent >= 0 ? c.percent : c.asked ? 0 : -1;
    v.group = c.group;
    return v;
}
static_assert((int)Drive::Unknown == (int)here::Drive::Unknown && (int)Drive::Preparing == (int)here::Drive::Preparing &&
              (int)Drive::NoDrive == (int)here::Drive::NoDrive && (int)Drive::None == (int)here::Drive::None &&
              (int)Drive::Ready == (int)here::Drive::Ready);

std::string refusal(const std::string& coreSo, const std::string& package) {
    const auto snap = here::current();
    if (snap->list.empty()) return {};
    const std::vector<emudefs::Definition>& defs = nanolinux::emulatorDefinitions().defs;
    std::vector<std::string> words;
    const emudefs::Definition* def = coreSo.empty() ? emudefs::byPackage(defs, package) : emudefs::libretroFrontend(defs);
    if (def && !def->launch.empty() && !def->launch[0].argv.empty()) words.push_back(def->launch[0].argv[0]);
    if (def && !coreSo.empty())
        words.push_back(def->coreDir + "/" + nanolinux::launcher::coreName(coreSo) + "_libretro.so");
    std::string why, id;
    if (!snap->refuses(words, &why, &id)) return {};
    const here::Program* p = snap->byId(id);
    return here::whyText(why, p ? p->name : id);
}

std::string troubleText(const std::string& trouble) {
    if (trouble.compare(0, 8, "program:") != 0) return {};
    const size_t colon = trouble.find(':', 8);
    const std::string id = colon == std::string::npos ? std::string() : trouble.substr(colon + 1);
    const here::Program* p = nullptr;
    const auto snap = here::current();
    p = snap->byId(id);
    return here::whyText(trouble.substr(8, colon == std::string::npos ? colon : colon - 8), p ? p->name : id);
}

std::string driveProblem(const std::string& name) {
    switch (here::current()->look.drive) {
        case here::Drive::Preparing: return here::whyText("preparing", name);
        case here::Drive::Unknown:
        case here::Drive::NoDrive: return here::whyText("nodrive", name);
        case here::Drive::None:
        case here::Drive::Ready: break;
    }
    return {};
}

std::string remove(const std::string& group) {
    std::string why;
    if (nanolinux::sysseams::requestAndWait("programs:remove:" + group, here::kAnswerMs, &why) ==
        nanolinux::sysseams::Answer::Ok)
        return {};
    ALOGW("%s was not removed: %s", group.c_str(), why.empty() ? "no answer" : why.c_str());
    if (why == "busy") return android::trDyn("A program on this card is running. Close it and try again.");
    return here::filled(android::trDyn("%1$s could not be removed."), here::nameOfGroup(*here::current(), group));
}

std::string get(const std::string& group) {
    here::observe();
    const std::string file = here::pickSource(nanolinux::updater::scanDirs(here::gStorage), here::deviceId(),
                                              here::buildVersion());
    struct stat st;
    if (file.empty() || stat(file.c_str(), &st) != 0) return here::failedText("nofile");
    if (mkdir(here::gPackageDir.c_str(), 0700) != 0 && errno != EEXIST) return here::failedText("io");
    const std::string text = file + "\n" + std::to_string((long long)st.st_size) + " " +
                             std::to_string((long long)st.st_mtime) + "\n";
    if (!android::atomicfile::writeFile(here::gPackageDir + "/" + here::kSourceFile, text, 0644,
                                        android::atomicfile::Sync::None))
        return here::failedText("io");
    here::Copy& c = here::copy();
    {
        std::lock_guard<std::mutex> lock(c.mu);
        if (c.percent >= 0 || c.asked) return here::failedText("busy");
        c.group = group;   // before the request: its first words may come before the answer
        c.asked = true;
        c.ended = false;
        c.reason.clear();
        c.toTake.store(false);
        c.changes.fetch_add(1);
    }
    std::string why;
    const auto answer = nanolinux::sysseams::requestAndWait("programs:get:" + group, here::kAnswerMs, &why);
    std::unique_lock<std::mutex> lock(c.mu);
    if (answer != nanolinux::sysseams::Answer::Error &&
        c.said.wait_for(lock, std::chrono::milliseconds(here::gStartTimeoutMs), [&c]() { return !c.asked; }))
        return {};
    ALOGW("programs:get:%s: %s", group.c_str(), why.empty() ? "it did not start" : why.c_str());
    c.group.clear();
    c.asked = false;
    c.ended = false;   // the session may have written why before it answered: it is told once, here
    c.reason.clear();
    c.toTake.store(false);
    c.changes.fetch_add(1);
    return here::failedText(why.empty() ? "timeout" : why);
}

bool takeResult(std::string* group, std::string* error) {
    here::Copy& c = here::copy();
    if (!c.toTake.load()) return false;
    std::lock_guard<std::mutex> lock(c.mu);
    if (!c.ended) return false;
    *error = c.reason.empty() ? std::string() : here::failedText(c.reason);
    *group = c.group;
    c.group.clear();
    c.reason.clear();
    c.ended = false;
    c.toTake.store(false);
    c.changes.fetch_add(1);
    return true;
}

std::string emptyNotice() {
    if (here::current()->look.drive != here::Drive::None) return {};
    struct stat st;
    if (stat((here::gPackageDir + "/" + here::kNoticedFile).c_str(), &st) == 0) return {};
    return here::filled(android::trDyn("There are no programs on this card yet. Copy the file %1$s to the card, then choose Settings > Programs > Get All Back."),
                        here::fullFileName(here::buildVersion(), here::deviceId()));
}

void emptyNoticeShown() {
    mkdir(here::gPackageDir.c_str(), 0700);
    if (!android::atomicfile::writeFile(here::gPackageDir + "/" + here::kNoticedFile, "1\n", 0644,
                                        android::atomicfile::Sync::None))
        ALOGW("cannot write %s (errno %d); the notice may show again", here::kNoticedFile, errno);
}

}  // namespace programs
}  // namespace nanoseam
