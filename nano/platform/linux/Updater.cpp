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

// Linux's Updater (platform/seams/Updater.h, UpdaterLinux.h; CU-UPDATER, linux/docs/update.md).
//
// Browse: *.update.tar in /storage/emulated/0, its Download, and the top of each drive.
// Prepare: the file's manifest only, into /run/thimsy/update/manifest.json for the confirm (no copy:
//   an update file can have hundreds of megabytes and the data partition has 128 MiB; thimsy-update and
//   the start system hash everything they read and write, so what starts is what the manifest promised).
//   The file's size and time go beside its path in "source".
// Stage: a file whose size or time is no longer that is refused: it is not the one confirmed. Then
//   sys.gammaos.ota.package = the file, sys.thimsy.update.state = queued, then
//   sys.gammaos.ota.prestage = 1, Android's trigger key, which controlkeys.d/ota.inc turns into
//   thimsy-session's "update" request (its Update module runs thimsy-update apply). "failed:nobackup"
//   is a question, not a failure (Ask); a yes stages again with sys.thimsy.update.nobackup=1.
// Progress: sys.thimsy.update.state and .progress, read on the Preparing screen only.
// Finish: false; NanoMenuOta.cpp restarts the device through Nano's own power-off path, and
//   the start system installs the update on the way (linux/docs/update.md).
// No wakelock: Linux sleeps only when thimsy-session is asked to, and its Update module turns a
// sleep into a doze while it writes.

#define LOG_TAG "ThimsyUpdater"

#include "UpdaterLinux.h"

#include "NanoI18n.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

#include <cutils/properties.h>
#include <log/log.h>

namespace nanolinux {
namespace updater {
namespace {

constexpr size_t kBlock = 512;
constexpr size_t kMaxManifest = 64 * 1024;

bool readAt(int fd, void* buf, size_t len, off_t off) {
    char* p = static_cast<char*>(buf);
    while (len > 0) {
        const ssize_t n = pread(fd, p, len, off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
        off += n;
    }
    return true;
}

bool octal(const unsigned char* p, size_t len, uint64_t* out) {
    size_t i = 0;
    while (i < len && p[i] == ' ') i++;
    uint64_t v = 0;
    bool any = false;
    for (; i < len && p[i] >= '0' && p[i] <= '7'; i++) {
        if (v > (UINT64_MAX >> 3)) return false;
        v = v << 3 | (uint64_t)(p[i] - '0');
        any = true;
    }
    if (i < len && p[i] != '\0' && p[i] != ' ') return false;
    *out = v;
    return any;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

std::string jsonString(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if ((unsigned char)c < 0x20) {
            char buf[8];
            snprintf(buf, sizeof buf, "\\u%04x", (unsigned)(unsigned char)c);
            out += buf;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

bool isDigits(const std::string& s) {
    if (s.empty() || s.size() > 19) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

bool writeFileAtomic(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "we");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    if (fclose(f) != 0 || !ok) {
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

// A file's line (0 the first), without its line end ("" when it cannot be read or has no such line).
std::string lineOf(const std::string& path, int line) {
    std::string out;
    if (FILE* f = fopen(path.c_str(), "re")) {
        char buf[4096] = {};
        for (int i = 0; i <= line; i++) {
            out = fgets(buf, sizeof buf, f) ? buf : "";
        }
        fclose(f);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

// What tells an update file from another one put at its path: its size and time ("" when it is not
// there). Not its inode, which a FAT or exFAT drive gives anew.
std::string fileIdentity(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return std::string();
    return std::to_string((long long)st.st_size) + " " + std::to_string((long long)st.st_mtime);
}

void clearDir(const std::string& dir) {
    unlink((dir + "/manifest.json").c_str());
    unlink((dir + "/source").c_str());
}

std::string getProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

long long monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

std::atomic<long long> gQueuedAtMs{-1};
std::atomic<bool> gOtherWriting{false};   // the last updateStage was refused for otherBeingWritten

// A path as sys.gammaos.ota.package holds it. One longer than a key holds (91 bytes) is left out: the
// session then reads the prepared folder's "source" (linux/docs/update.md, "Nano's side").
std::string packageKeyFor(const std::string& file) { return file.size() <= 91 ? file : std::string(); }

// The images a manifest names, in the card's order, with what the confirm calls each.
struct ImageName {
    const char* key;
    const char* type;
};
constexpr ImageName kImages[] = {{"boot", "kernel"}, {"root", "system"}};

// english with arguments, in the player's language: %1$s (or %s) and %2$s.
std::string filled(const char* english, const std::string& first, const std::string& second = "") {
    std::string s = android::trDyn(english);
    for (const auto& a : {std::make_pair("%1$s", first), std::make_pair("%2$s", second), std::make_pair("%s", first)}) {
        const size_t at = s.find(a.first);
        if (at != std::string::npos) s.replace(at, strlen(a.first), a.second);
    }
    return s;
}

// The name in /usr/share/thimsy/card-layout's "layout=" line.
std::string cardLayout() {
    for (int i = 0; i < 8; i++) {
        const std::string line = lineOf(kCardLayout, i);
        if (line.compare(0, 7, "layout=") == 0) return line.substr(7);
    }
    return std::string();
}

}  // namespace

std::vector<std::string> scanDirs(const std::string& storage) {
    std::vector<std::string> out = {storage + "/emulated/0", storage + "/emulated/0/Download"};
    std::vector<std::string> drives;
    if (DIR* d = opendir(storage.c_str())) {
        while (struct dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.empty() || name[0] == '.' || name == "emulated" || name == "self") continue;
            struct stat st;
            const std::string path = storage + "/" + name;
            if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) drives.push_back(path);
        }
        closedir(d);
    }
    std::sort(drives.begin(), drives.end());
    out.insert(out.end(), drives.begin(), drives.end());
    return out;
}

bool readManifest(const std::string& file, std::map<std::string, std::string>* kv, std::string* err) {
    const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = std::string("cannot open: ") + strerror(errno);
        return false;
    }
    unsigned char h[kBlock];
    std::string text;
    std::string why;
    if (!readAt(fd, h, sizeof h, 0)) {
        why = "too short";
    } else {
        uint64_t sum = 0, want = 0, size = 0;
        for (size_t i = 0; i < kBlock; i++) sum += (i >= 148 && i < 156) ? (uint64_t)' ' : h[i];
        const std::string name((const char*)h, strnlen((const char*)h, 100));
        if (memcmp(h + 257, "ustar", 5) != 0) {
            why = "not a ustar archive";
        } else if (!octal(h + 148, 8, &want) || want != sum) {
            why = "a header fails its checksum";
        } else if (name != "manifest" || (h[156] != '0' && h[156] != '\0')) {
            why = "the first member is not the manifest";
        } else if (!octal(h + 124, 12, &size) || size == 0 || size > kMaxManifest) {
            why = "the manifest's size";
        } else {
            text.resize((size_t)size);
            if (!readAt(fd, &text[0], text.size(), (off_t)kBlock)) why = "the manifest is cut short";
        }
    }
    close(fd);
    if (!why.empty()) {
        if (err) *err = why;
        return false;
    }
    kv->clear();
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) {
            if (err) *err = "a manifest line without key=value";
            return false;
        }
        (*kv)[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return true;
}

std::string confirmJson(const std::map<std::string, std::string>& kv) {
    auto get = [&](const std::string& k) {
        auto it = kv.find(k);
        return it == kv.end() ? std::string() : it->second;
    };
    std::string out = "{\"version\": " + jsonString(get("version"));
    const std::string release = get("release");
    if (!release.empty()) out += ", \"release\": " + jsonString(release);
    out += ", \"partitions\": [";
    bool first = true;
    for (const ImageName& im : kImages) {
        const std::string size = get(std::string(im.key) + ".size");
        if (!isDigits(size)) continue;
        if (!first) out += ", ";
        first = false;
        out += "{\"name\": " + jsonString(im.key) + ", \"type\": " + jsonString(im.type) + ", \"size\": " + size + "}";
    }
    return out + "]}\n";
}

nano::OtaUnpackResult prepare(const std::string& file, const std::string& dir, const std::string& device,
                              const std::string& family, const std::string& layout, std::string* reason) {
    if (reason) reason->clear();
    clearDir(dir);
    const std::string identity = fileIdentity(file);   // before the manifest: a change while it is read counts
    std::map<std::string, std::string> kv;
    std::string err;
    if (!readManifest(file, &kv, &err)) {
        ALOGW("%s: %s", file.c_str(), err.c_str());
        return nano::OtaUnpackResult::Invalid;
    }
    // What thimsy-update would refuse after the confirm for a reason a person can act on is said now.
    if (kv["format"] == "1") {   // for cards with two copies of the system
        ALOGW("%s: format 1", file.c_str());
        if (reason) *reason = "layout";
        return nano::OtaUnpackResult::Invalid;
    }
    // needs=programs: the emulators are files of their own in it (linux/docs/programs.md 6.1), which the
    // thimsy-update of this system knows.
    if ((!kv["format"].empty() && kv["format"] != "2") || (!kv["needs"].empty() && kv["needs"] != "programs") ||
        (!kv["signature"].empty() && kv["signature"] != "none")) {
        ALOGW("%s: format %s, signature %s, needs %s: not known here", file.c_str(), kv["format"].c_str(),
              kv["signature"].c_str(), kv["needs"].c_str());
        if (reason) *reason = "signature";
        return nano::OtaUnpackResult::Invalid;
    }
    if (kv["format"] != "2" || kv["version"].empty() || !isDigits(kv["boot.size"]) || !isDigits(kv["root.size"])) {
        ALOGW("%s: not a format 2 update file", file.c_str());
        return nano::OtaUnpackResult::Invalid;
    }
    if (device.empty() || kv["device"] != device || kv["family"] != family) {
        ALOGW("%s: for %s (%s), this unit is %s (%s)", file.c_str(), kv["device"].c_str(), kv["family"].c_str(),
              device.c_str(), family.c_str());
        if (reason) *reason = "device";
        return nano::OtaUnpackResult::Invalid;
    }
    if (layout.empty() || kv["layout"] != layout) {
        ALOGW("%s: for the card layout %s, this card's is %s", file.c_str(), kv["layout"].c_str(), layout.c_str());
        if (reason) *reason = "layout";
        return nano::OtaUnpackResult::Invalid;
    }
    if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        ALOGE("cannot make %s: %s", dir.c_str(), strerror(errno));
        return nano::OtaUnpackResult::Failed;
    }
    if (!writeFileAtomic(dir + "/manifest.json", confirmJson(kv)) ||
        !writeFileAtomic(dir + "/source", file + "\n" + identity + "\n")) {
        ALOGE("cannot write %s", dir.c_str());
        clearDir(dir);
        return nano::OtaUnpackResult::Failed;
    }
    return nano::OtaUnpackResult::Ok;
}

std::string preparedSource(const std::string& dir) { return lineOf(dir + "/source", 0); }

bool sourceChanged(const std::string& dir) {
    const std::string now = fileIdentity(preparedSource(dir));
    return !now.empty() && now != lineOf(dir + "/source", 1);
}

bool otherBeingWritten(const std::string& state, const std::string& package, const std::string& file) {
    if (state != "checking" && state != "writing" && state != "verifying") return false;
    const std::string key = packageKeyFor(file);
    return key.empty() || key != package;   // a path the key cannot hold cannot be compared
}

nanoseam::UpdateStageState stageState(const std::string& state, const std::string& progress, long long queuedForMs,
                                      int* percent, std::string* error) {
    int pct = 0;
    if (isDigits(progress) && progress.size() <= 3) {
        const int v = atoi(progress.c_str());
        if (v <= 100) pct = v;
    }
    if (state == "ready") return nanoseam::UpdateStageState::Ready;
    if (state == "failed:nobackup") {
        if (error)
            *error = "There is no room to keep the old version. If the new one does not start, you will need the "
                     "full update file from a computer. Install without a way back?";
        return nanoseam::UpdateStageState::Ask;
    }
    if (state.compare(0, 7, "failed:") == 0) {
        if (error) *error = reasonText(state.substr(7));
        return nanoseam::UpdateStageState::Failed;
    }
    if ((state.empty() || state == "queued") && queuedForMs > kQueuedTimeoutMs) {
        if (error) *error = reasonText("timeout");
        return nanoseam::UpdateStageState::Failed;
    }
    // Checking, saving and writing are one bar: thimsy-update's percentage covers them all.
    if (percent) *percent = state == "queued" ? 0 : pct;
    return nanoseam::UpdateStageState::Running;
}

std::string reasonText(const std::string& reason) {
    if (reason == "device" || reason == "family") return "This update file is for another device.";
    if (reason == "damaged") return "The update file is damaged or incomplete. Copy it again.";
    if (reason == "format" || reason == "nofile") return "The update file could not be read.";
    if (reason == "changed") return "The update file has changed. Choose it again.";
    if (reason == "signature" || reason == "needs") return "This update file needs a newer system to install it.";
    if (reason.compare(0, 6, "space:") == 0) {
        const size_t colon = reason.find(':', 6);
        const std::string need = reason.substr(6, colon == std::string::npos ? colon : colon - 6);
        const std::string more = colon == std::string::npos ? "" : reason.substr(colon + 1);
        if (isDigits(need) && isDigits(more))
            return filled("The update needs %1$s MB of free space on the card's games drive. %2$s MB more is needed. "
                          "Delete or move something and try again.", need, more);
    }
    if (reason.compare(0, 6, "start:") == 0)
        return filled("This update starts from Thimsy %s, which is not on this device. Use the full update file.",
                      reason.substr(6));
    if (reason == "battery") return "Charge the battery to 30 % or connect the charger.";
    if (reason == "nodrive") return "The card's games drive cannot be used now. Restart the system and try again.";
    if (reason == "layout" || reason == "loader") return "This card's layout cannot take updates. Write the card again with the installer.";
    if (reason == "emmc" || reason == "nodisk") return "The system is not running from its card, so it cannot be updated.";
    if (reason == "busy" || reason == "reset") return "Restart the system before installing an update.";
    if (reason == "io") return "Writing to the card failed.";
    if (reason == "readback") return "The card did not read back what was written. It may be failing.";
    if (reason == "timeout") return "The system did not start the update.";
    return "The updater stopped unexpectedly.";
}

nanoseam::UpdateResult parseResult(const std::string& value, std::string* version) {
    nanoseam::UpdateResult r = nanoseam::UpdateResult::None;
    std::string rest;
    if (value.compare(0, 10, "installed:") == 0) {
        r = nanoseam::UpdateResult::Installed;
        rest = value.substr(10);
    } else if (value.compare(0, 12, "rolled-back:") == 0) {
        r = nanoseam::UpdateResult::RolledBack;
        rest = value.substr(12);
    } else if (value.compare(0, 14, "not-installed:") == 0) {
        r = nanoseam::UpdateResult::NotInstalled;
        rest = value.substr(14);
    }
    bool printable = !rest.empty() && rest.size() <= 32;
    for (char c : rest) printable = printable && c > 0x20 && c < 0x7f;
    if (version) *version = printable ? rest : std::string();
    return r;
}

bool resultNoticed(const std::string& dir, const std::string& value) {
    return !value.empty() && lineOf(dir + "/" + kNoticedFile, 0) == value;
}

void markResultNoticed(const std::string& dir, const std::string& value) {
    const std::string path = dir + "/" + kNoticedFile;
    if (!writeFileAtomic(path, value + "\n"))
        ALOGW("cannot write %s (errno %d); the update's notice may show again", path.c_str(), errno);
}

}  // namespace updater
}  // namespace nanolinux

namespace nanoseam {

using namespace nanolinux::updater;

UpdateSource updateSource() {
    UpdateSource s;
    s.dirs = scanDirs("/storage");
    s.suffix = kSuffix;
    return s;
}

const char* updateNotFoundText() {
    return "No update files were found.\n"
           "Copy a Thimsy update file (.update.tar) to the top of a drive or the card and try again.";
}

const char* updatePackageDir() { return kPackageDir; }

nano::OtaUnpackStatus updatePrepare(const std::string& file, const std::function<bool()>& cancelled,
                                    const std::function<void(int)>& progress) {
    nano::OtaUnpackStatus st;
    if (cancelled && cancelled()) {
        st.result = nano::OtaUnpackResult::Cancelled;
        return st;
    }
    if (progress) progress(0);
    std::string reason;
    st.result = prepare(file, kPackageDir, getProp("ro.thimsy.device.id"), getProp("ro.thimsy.family"), cardLayout(),
                        &reason);
    if (!reason.empty()) st.error = reasonText(reason);
    if (st.result == nano::OtaUnpackResult::Ok && progress) progress(100);
    return st;
}

void updateDropPrepared() { clearDir(kPackageDir); }

void updateDropStale() { clearDir(kPackageDir); }

// Off on Linux (OA-16): never reached while nano::kOnlineOtaEnabled is false.
bool updateCheckOnline(nano::OtaUpdateInfo& info) {
    info.available = false;
    info.error = "Online updates are off.";
    return false;
}

bool updateDownload(const nano::OtaUpdateInfo&, const std::function<void(int, const char*)>&) { return false; }

const char* updateDownloadedPackage() { return kPackageDir; }

void updateStage(const char* /*theme*/, const char* package, bool withoutWayBack) {
    gOtherWriting.store(false);
    // The prepared folder names the file; a path that is not a folder is the file itself.
    std::string file = package ? package : "";
    if (file == kPackageDir) {
        file = preparedSource(kPackageDir);
        // Another file at that path (a drive swapped, a copy that finished meanwhile) has a manifest of its
        // own, which thimsy-update would find in order: the person confirmed the one before.
        if (sourceChanged(kPackageDir)) {
            property_set(kStateKey, "failed:changed");
            ALOGW("%s changed after it was confirmed: not installed", file.c_str());
            return;
        }
    }
    // A Nano that ended while an update was being written comes back to the home, and the writing goes
    // on. The session takes no second file then, and the first one's progress and "ready" would pass for
    // this one's: the device would restart into a version nobody confirmed here. The same file again
    // just shows how far it is. The running update keeps its keys.
    if (otherBeingWritten(getProp(kStateKey), getProp(kPackageKey), file)) {
        gOtherWriting.store(true);
        ALOGW("another update is being written: %s is not installed", file.c_str());
        return;
    }
    gQueuedAtMs.store(monotonicMs());
    property_set(kStateKey, "queued");
    property_set(kProgressKey, "0");
    property_set(kPackageKey, packageKeyFor(file).c_str());
    property_set(kNoBackupKey, withoutWayBack ? "1" : "");
    // Last, as on Android: the control-key row turns it into the session's "update" request.
    property_set(kPrestageKey, "1");
    ALOGI("system update queued: %s", file.c_str());
}

UpdateStageState updateStageState(int* percent, std::string* error) {
    if (gOtherWriting.load()) {
        if (error) *error = reasonText("busy");
        return UpdateStageState::Failed;
    }
    const long long at = gQueuedAtMs.load();
    const long long waited = at < 0 ? 0 : monotonicMs() - at;
    return stageState(getProp(kStateKey), getProp(kProgressKey), waited, percent, error);
}

bool updateFinish() { return false; }

bool updateHoldAwake(bool /*hold*/) { return true; }

UpdateResult updateResult(std::string* version) {
    const std::string value = getProp(kResultKey);
    if (value.empty() || resultNoticed(kPackageDir, value)) return UpdateResult::None;
    return parseResult(value, version);
}

void updateResultShown() {
    const std::string value = getProp(kResultKey);
    if (!value.empty()) markResultNoticed(kPackageDir, value);
}

}  // namespace nanoseam
