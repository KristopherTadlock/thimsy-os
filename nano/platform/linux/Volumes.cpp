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

// See Volumes.h.

#define LOG_TAG "ThimsyVolumes"

#include "Volumes.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>
#include <thimsy/json.h>

#include "BootMarks.h"
#include "ControlKeys.h"

namespace nanolinux {

namespace {

using thimsy::json::Value;

bool readText(const std::string& path, std::string* out, std::string* err) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        *err = "open " + path + ": " + strerror(errno);
        return false;
    }
    out->clear();
    char buf[4096];
    for (;;) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            *err = "read " + path + ": " + strerror(errno);
            ::close(fd);
            return false;
        }
        if (n == 0) break;
        out->append(buf, (size_t)n);
    }
    ::close(fd);
    return true;
}

bool isHex(char c) { return isxdigit((unsigned char)c) != 0; }

// The folder's st_dev differs from storageDir's: a drive is mounted on it (plan 7.3).
bool stDevDiffers(const std::string& storageDir, const std::string& path) {
    struct stat a, b;
    if (stat(path.c_str(), &a) != 0 || !S_ISDIR(a.st_mode)) return false;
    if (stat(storageDir.c_str(), &b) != 0) return false;
    return a.st_dev != b.st_dev;
}

bool writableDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && access(path.c_str(), W_OK) == 0;
}

std::string lastComponent(const std::string& path) {
    const size_t sl = path.find_last_of('/');
    return sl == std::string::npos ? path : path.substr(sl + 1);
}

class LinuxVolumes : public nanoplat::Volumes {
 public:
    explicit LinuxVolumes(VolumesOptions options)
        : opt_(std::move(options)), dirty_(std::make_shared<std::atomic<bool>>(true)) {
        if (!opt_.isMount) {
            const std::string dir = opt_.storageDir;
            opt_.isMount = [dir](const std::string& path) { return stDevDiffers(dir, path); };
        }
        if (!opt_.uptime) opt_.uptime = bootSeconds;
        if (!opt_.sessionDeferredDone) {
            const std::string done = opt_.deferredDoneKey, scanned = opt_.drivesScannedKey;
            opt_.sessionDeferredDone = [done, scanned] {
                for (const std::string& key : {scanned, done}) {
                    char v[PROPERTY_VALUE_MAX] = {};
                    property_get(key.c_str(), v, "0");
                    if (v[0] == '1' && v[1] == '\0') return true;
                }
                return false;
            };
        }
        // The session bumps the key after each write of the file: read it again on the next call.
        std::shared_ptr<std::atomic<bool>> dirty = dirty_;
        observer_ = nanocompat::addPropertyObserver(
                opt_.serialKey, [dirty](std::string_view, std::string_view) { dirty->store(true); });
    }
    ~LinuxVolumes() override { nanocompat::removePropertyObserver(observer_); }

    // The writable drives, the microSD slot's first (as on Android), then the boot card's (its games
    // drive is the default library, decision I44), then by path.
    std::string cardRoot() override {
        std::vector<VolumeEntry> found;
        for (const VolumeEntry& v : snapshot())
            if (inUse(v) && !v.readOnly && !readOnlyForNano(v) && access(v.path.c_str(), W_OK) == 0)
                found.push_back(v);
        std::stable_sort(found.begin(), found.end(), [](const VolumeEntry& a, const VolumeEntry& b) {
            const bool sa = a.kind == "sd", sb = b.kind == "sd";
            if (sa != sb) return sa;
            if (a.bootDisk != b.bootDisk) return a.bootDisk;
            return a.path < b.path;
        });
        return found.empty() ? std::string() : found[0].path;
    }

    // The boot card's games drive (the default library, I44), else the first card Nano can write to.
    EmulatorCard emulatorCard() override {
        EmulatorCard c;
        c.path = bootGamesDrive();
        if (!c.path.empty()) return c;
        c.path = cardRoot();
        c.onItsWay = !settled();   // also with a card: the games drive, or the one in the slot, may be checked longer
        if (!c.path.empty()) return c;
        for (const VolumeEntry& v : snapshot())
            if (inUse(v) && (v.kind == "sd" || v.bootDisk)) c.readOnly = true;   // in, and cardRoot() refused it
        return c;
    }

    bool isSlot(const std::string& storagePath) override {
        const std::string id = lastComponent(storagePath);
        for (const VolumeEntry& v : snapshot())
            if (v.id == id && inUse(v)) return v.kind == "sd";
        return false;
    }

    bool present(const std::string& id) override {
        if (!looksLikeVolumeId(id)) return access((opt_.storageDir + "/" + id).c_str(), F_OK) == 0;
        for (const VolumeEntry& v : snapshot())
            if (v.id == id && inUse(v)) return true;
        return false;
    }

    // A drive being checked is in (it mounts next); an ejected or failed one is not, as on Android,
    // where vold removes /storage/<id> then.
    bool absent(const std::string& id) override {
        if (!looksLikeVolumeId(id)) {
            struct stat st;
            return stat((opt_.storageDir + "/" + id).c_str(), &st) != 0;
        }
        for (const VolumeEntry& v : snapshot())
            if (v.id == id && (v.state == "checking" || inUse(v))) return false;
        return true;
    }

    std::vector<std::string> writableFolders(const std::string& vol, const std::string& rel) override {
        std::vector<std::string> found;
        for (const VolumeEntry& v : snapshot()) {
            if (v.id == vol || !inUse(v) || readOnlyForNano(v)) continue;
            const std::string cand = v.path + rel;
            if (writableDir(cand)) found.push_back(cand);
        }
        return found;
    }

    // The drive's own mount: its listed path, else /storage/<id>. /mnt/media_rw/<id> is only the
    // session's link to it (linux/docs/session.md, "media_rw").
    std::string rawRoot(const std::string& id) override {
        for (const VolumeEntry& v : snapshot())
            if (v.id == id && !v.path.empty()) return v.path;
        return opt_.storageDir + "/" + id;
    }

    // Listed "mounted" and its folder really is a mount (inUse): what Android's raw-mount check asks.
    // Two clones share one id, and the one waiting ("duplicate") may be listed first.
    bool rawMounted(const std::string& id) override {
        if (id.empty()) return false;
        for (const VolumeEntry& v : snapshot())
            if (v.id == id && inUse(v)) return true;
        return false;
    }

    // A card in a microSD slot that may still mount: being checked, or listed mounted while its
    // folder is not a mount yet. A drive that failed, was ejected or is a clone will not mount by
    // itself, and before the session's first scan nothing is listed: no wait then, as on Android
    // before vold makes its node.
    bool slotVolumePresent() override {
        for (const VolumeEntry& v : snapshot())
            if (v.kind == "sd" && (v.state == "checking" || (v.state == "mounted" && !inUse(v)))) return true;
        return false;
    }

    // The boot's first scan has happened, the list was read and no drive is on its way
    // (drivesSettled in Volumes.h).
    bool settled() {
        if (!firstScanDone()) return false;
        const std::vector<VolumeEntry> list = snapshot();
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!readOk_) return false;
        }
        return drivesSettledIn(list, [this](const VolumeEntry& v) { return inUse(v); });
    }

    // timesMounted in Volumes.h.
    unsigned timesMounted(const std::string& id) {
        std::lock_guard<std::mutex> lock(mu_);
        refresh();
        const auto it = timesMounted_.find(id);
        return it == timesMounted_.end() ? 0u : it->second;
    }

    // No FUSE layer to skip: /storage/<id> is the drive's own mount, so links keep naming it.
    bool directMountOk(const std::string& /*id*/) override { return false; }

    bool browseRoots(std::vector<std::string>* out) override {
        *out = browseRootsIn(snapshot(), [this](const std::string& p) { return opt_.isMount(p); });
        return true;
    }

    // The boot card's games drive, when Nano can write to it (G1; bootGamesDrive in Volumes.h).
    std::string bootGamesDrive() {
        const std::string path = bootGamesDriveIn(snapshot(), [this](const std::string& p) { return opt_.isMount(p); });
        return !path.empty() && access(path.c_str(), W_OK) == 0 ? path : std::string();
    }

 private:
    bool inUse(const VolumeEntry& v) const {
        return v.state == "mounted" && !v.id.empty() && !v.path.empty() && opt_.isMount(v.path);
    }

    // BootMarks.h's firstScanDoneIn over the breadcrumbs as they are now; once true, true for good (a
    // scan does not un-happen, and the breadcrumbs stay for the boot).
    bool firstScanDone() {
        std::lock_guard<std::mutex> lock(mu_);
        if (scanned_) return true;
        const DeferredMarks m =
            readDeferredMarks(opt_.bootMarksDir, opt_.uptime(), opt_.sessionDeferredDone());
        if (!firstScanDoneIn(m)) return false;
        if (!m.folder && !m.sessionDone) {
            ALOGI("volumes: no %s: the drive list is not held back for the first scan", opt_.bootMarksDir.c_str());
        } else if (!m.sessionDone) {
            ALOGW("volumes: the deferred services started %.0f s ago and have not finished; the drive list "
                  "is taken as it is", m.now - m.startedAt);
        }
        scanned_ = true;
        return true;
    }

    std::vector<VolumeEntry> snapshot() {
        std::lock_guard<std::mutex> lock(mu_);
        refresh();
        return list_;
    }

    static bool listedMounted(const std::vector<VolumeEntry>& list, const std::string& id) {
        for (const VolumeEntry& v : list)
            if (v.id == id && v.state == "mounted") return true;
        return false;
    }

    // list_, read again when the key changed since the last read (or that read failed). mu_ is held.
    void refresh() {
        if (dirty_->exchange(false)) {
            std::string text, err;
            std::vector<VolumeEntry> list;
            if (readText(opt_.file, &text, &err) && parseVolumesJson(text, &list, &err)) {
                lastError_.clear();
                readOk_ = true;
            } else {
                list.clear();
                readOk_ = false;
                dirty_->store(true);
                if (err != lastError_) ALOGW("volumes: %s; no drive is in until it can be read", err.c_str());
                lastError_ = err;
            }
            for (const VolumeEntry& v : list)
                if (v.state == "mounted" && !listedMounted(list_, v.id)) ++timesMounted_[v.id];
            list_ = std::move(list);
        }
    }

    VolumesOptions opt_;
    std::shared_ptr<std::atomic<bool>> dirty_;
    int observer_ = 0;
    std::mutex mu_;
    std::vector<VolumeEntry> list_;
    std::map<std::string, unsigned> timesMounted_;   // by id
    std::string lastError_;
    bool readOk_ = false;   // list_ is the session's list as last read, not the empty stand-in
    bool scanned_ = false;  // firstScanDone() was true once
};

bool memberString(const Value& o, const char* key, const std::string& where, std::string* out, std::string* err) {
    const Value* v = o.find(key);
    if (!v) return true;
    if (!v->isString()) {
        *err = where + "." + key + ": not a string";
        return false;
    }
    *out = v->asString();
    return true;
}

bool memberBool(const Value& o, const char* key, const std::string& where, bool* out, std::string* err) {
    const Value* v = o.find(key);
    if (!v) return true;
    if (!v->isBool()) {
        *err = where + "." + key + ": not a boolean";
        return false;
    }
    *out = v->asBool();
    return true;
}

}  // namespace

bool looksLikeVolumeId(const std::string& id) {
    if (id.size() == 16) {   // NTFS (CU-DRIVERS-4)
        for (char c : id)
            if (!isHex(c)) return false;
        return true;
    }
    if (id.size() == 9) {
        for (size_t i = 0; i < 9; ++i)
            if (i == 4 ? id[i] != '-' : !isHex(id[i])) return false;
        return true;
    }
    if (id.size() == 36) {
        for (size_t i = 0; i < 36; ++i) {
            const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
            if (dash ? id[i] != '-' : !isHex(id[i])) return false;
        }
        return true;
    }
    return false;
}

bool parseVolumesJson(std::string_view text, std::vector<VolumeEntry>* out, std::string* err) {
    std::string e;
    Value root;
    if (!thimsy::json::parse(text, &root, &e)) {
        if (err) *err = "volumes.json: " + e;
        return false;
    }
    std::vector<VolumeEntry> list;
    if (!root.isObject()) {
        e = "not an object";
    } else if (!root["version"].isInt()) {
        e = "version: missing or not an integer";
    } else if (root["version"].asInt() != 1) {
        e = "version " + std::to_string(root["version"].asInt()) + " is not 1";
    } else if (!root["volumes"].isArray()) {
        e = "volumes: missing or not an array";
    } else {
        const std::vector<Value>& vols = root["volumes"].elements();
        for (size_t i = 0; i < vols.size() && e.empty(); ++i) {
            const std::string where = "volumes[" + std::to_string(i) + "]";
            const Value& o = vols[i];
            VolumeEntry v;
            if (!o.isObject()) {
                e = where + ": not an object";
            } else if (memberString(o, "id", where, &v.id, &e) && memberString(o, "state", where, &v.state, &e) &&
                       memberString(o, "path", where, &v.path, &e) &&
                       memberString(o, "media_rw", where, &v.mediaRw, &e) &&
                       memberString(o, "fs", where, &v.fs, &e) && memberString(o, "label", where, &v.label, &e) &&
                       memberString(o, "kind", where, &v.kind, &e) &&
                       memberBool(o, "boot_disk", where, &v.bootDisk, &e) &&
                       memberBool(o, "read_only", where, &v.readOnly, &e) &&
                       memberString(o, "ownership", where, &v.ownership, &e)) {
                list.push_back(std::move(v));
            }
        }
    }
    if (!e.empty()) {
        if (err) *err = "volumes.json: " + e;
        return false;
    }
    *out = std::move(list);
    return true;
}

bool needsOwnershipDecision(const VolumeEntry& v) { return v.state == "mounted" && v.ownership == "needs_decision"; }

bool readOnlyForNano(const VolumeEntry& v) {
    return v.state == "mounted" &&
           (v.ownership == "needs_decision" || v.ownership == "declined" || v.ownership == "fs_error");
}

std::string takeOwnershipVerb(const std::string& id) {
    return looksLikeVolumeId(id) ? "take-ownership:" + id : std::string();
}

std::string keepReadOnlyVerb(const std::string& id) {
    return looksLikeVolumeId(id) ? "keep-read-only:" + id : std::string();
}

namespace {

// Sends a drive request built by one of the verb functions above; false for an id they refuse.
bool sendDriveRequest(const std::string& verb, const std::string& id,
                      const std::function<void(const std::string& verb)>& sessionRequest) {
    if (verb.empty()) {
        ALOGW("volumes: no request for '%s': not a volume id", id.c_str());
        return false;
    }
    if (sessionRequest) {
        sessionRequest(verb);
    } else {
        controlkeys::sessionRequest(verb);
    }
    return true;
}

}  // namespace

bool requestTakeOwnership(const std::string& id, const std::function<void(const std::string& verb)>& sessionRequest) {
    return sendDriveRequest(takeOwnershipVerb(id), id, sessionRequest);
}

bool requestKeepReadOnly(const std::string& id, const std::function<void(const std::string& verb)>& sessionRequest) {
    return sendDriveRequest(keepReadOnlyVerb(id), id, sessionRequest);
}

std::string bootGamesDriveIn(const std::vector<VolumeEntry>& list,
                             const std::function<bool(const std::string& path)>& inUse) {
    std::string best;
    for (const VolumeEntry& v : list) {
        if (!v.bootDisk || v.state != "mounted" || v.id.empty() || v.path.empty()) continue;
        if (v.readOnly || readOnlyForNano(v) || !inUse || !inUse(v.path)) continue;
        if (best.empty() || v.path < best) best = v.path;
    }
    return best;
}

std::vector<std::string> browseRootsIn(const std::vector<VolumeEntry>& list,
                                       const std::function<bool(const std::string& path)>& inUse) {
    std::vector<std::string> out;
    const std::string games = bootGamesDriveIn(list, inUse);
    out.push_back(games.empty() ? std::string("/storage/emulated/0") : games);
    std::vector<std::string> rest;
    for (const VolumeEntry& v : list)
        if (v.state == "mounted" && !v.path.empty() && v.path != games && inUse && inUse(v.path)) rest.push_back(v.path);
    std::sort(rest.begin(), rest.end());
    rest.erase(std::unique(rest.begin(), rest.end()), rest.end());
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

bool drivesSettledIn(const std::vector<VolumeEntry>& list, const std::function<bool(const VolumeEntry&)>& inUse) {
    for (const VolumeEntry& v : list)
        if (v.state == "checking" || (v.state == "mounted" && !inUse(v))) return false;
    return true;
}

bool drivesSettled(nanoplat::Volumes& volumes) {
    LinuxVolumes* lv = dynamic_cast<LinuxVolumes*>(&volumes);
    return lv != nullptr && lv->settled();
}

unsigned timesMounted(nanoplat::Volumes& volumes, const std::string& id) {
    LinuxVolumes* lv = dynamic_cast<LinuxVolumes*>(&volumes);
    return lv ? lv->timesMounted(id) : 0u;
}

std::string bootGamesDrive(nanoplat::Volumes& volumes) {
    LinuxVolumes* lv = dynamic_cast<LinuxVolumes*>(&volumes);
    return lv ? lv->bootGamesDrive() : std::string();
}

std::string defaultStoreFolder(nanoplat::Volumes& volumes) {
    const std::string drive = bootGamesDrive(volumes);
    if (drive.empty()) return std::string();
    const std::string dir = drive + "/ES-DE";
    struct stat st;
    if (stat(dir.c_str(), &st) == 0) return S_ISDIR(st.st_mode) ? dir : std::string();
    if (::mkdir(dir.c_str(), 0775) != 0 && errno != EEXIST) {
        ALOGW("volumes: %s cannot be made: %s; no default store yet", dir.c_str(), strerror(errno));
        return std::string();
    }
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return std::string();
    ALOGI("volumes: %s made, the default store (the boot card's games drive)", dir.c_str());
    return dir;
}

std::unique_ptr<nanoplat::Volumes> makeVolumes(VolumesOptions options) {
    return std::unique_ptr<nanoplat::Volumes>(new LinuxVolumes(std::move(options)));
}

}  // namespace nanolinux
