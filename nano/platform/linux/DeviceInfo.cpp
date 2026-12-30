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

// See DeviceInfo.h.

#define LOG_TAG "ThimsyDeviceInfo"

#include "DeviceInfo.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>
#include <thimsy/json.h>

#include "NanoPlatform.h"
#include "Power.h"

namespace nanolinux {
namespace deviceinfo {

const char* const kGpuZoneTypes[] = {"gpu-thermal", "gpu_thermal", "gpu0-thermal", "gpu0_thermal"};
const size_t kGpuZoneTypeCount = sizeof(kGpuZoneTypes) / sizeof(kGpuZoneTypes[0]);
const char* const kSocZoneTypes[] = {"soc-thermal", "soc_thermal", "cpu-thermal", "cpu_thermal",
                                     "cpu0-thermal", "cpu0_thermal"};
const size_t kSocZoneTypeCount = sizeof(kSocZoneTypes) / sizeof(kSocZoneTypes[0]);

namespace {

using nanoseam::deviceinfo::BlockMount;
using nanoseam::deviceinfo::BatteryReading;
using nanoseam::deviceinfo::GpuReading;
using nanoseam::deviceinfo::StoragePlace;
using nanoseam::deviceinfo::SystemLines;

constexpr char kDevfreqDir[] = "/sys/class/devfreq";
constexpr char kThermalDir[] = "/sys/class/thermal";
constexpr char kSupplyDir[] = "/sys/class/power_supply";
// thimsy-prop boot's default (rust/crates/thimsy-tools/src/bin/thimsy-prop); THIMSY_DEVICE_JSON points elsewhere,
// as it does for thimsy-prop.
constexpr char kDeviceJson[] = "/usr/share/thimsy/device.json";
// device.json is a few kilobytes; anything far larger is not one.
constexpr size_t kMaxDeviceJson = 1 << 20;

std::string prop(const char* key) {
    char buf[PROPERTY_VALUE_MAX] = {};
    property_get(key, buf, "");
    return std::string(buf);
}

bool readSmallFile(const std::string& path, size_t cap, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (f == nullptr) return false;
    out->clear();
    char buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (out->size() + n > cap) {
            ok = false;
            break;
        }
        out->append(buf, n);
    }
    if (ferror(f)) ok = false;
    fclose(f);
    return ok;
}

// The first line of a sysfs attribute, without its newline.
bool readLine(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (f == nullptr) return false;
    char buf[128] = {};
    const bool ok = fgets(buf, sizeof buf, f) != nullptr;
    fclose(f);
    if (!ok) return false;
    std::string s(buf);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    *out = s;
    return true;
}

// The first number in a file ("45" and Rockchip's "45@800000000Hz" both give 45).
bool readLongLong(const std::string& path, long long* out) {
    if (path.empty()) return false;
    FILE* f = fopen(path.c_str(), "re");
    if (f == nullptr) return false;
    long long v = 0;
    const bool ok = fscanf(f, "%lld", &v) == 1;
    fclose(f);
    if (ok) *out = v;
    return ok;
}

// A path device.json may name: under /sys/, with no ".." component.
bool sysPathOk(const std::string& p) {
    if (p.compare(0, 5, "/sys/") != 0) return false;
    size_t at = 0;
    while (at <= p.size()) {
        size_t end = p.find('/', at);
        if (end == std::string::npos) end = p.size();
        if (p.compare(at, end - at, "..") == 0) return false;
        at = end + 1;
    }
    return true;
}

std::vector<std::string> entries(const std::string& dir) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return out;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        out.emplace_back(e->d_name);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

bool contains(const std::string& s, const char* part) {
    return s.find(part) != std::string::npos;
}

bool endsWith(const std::string& s, const char* tail) {
    const size_t n = strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// The GPU's devfreq node by name: one ending in ".gpu" (the device tree's node, "fde60000.gpu",
// "1800000.gpu"), else one naming the GPU.
std::string findDevfreq(const std::string& root) {
    const std::string dir = root + kDevfreqDir;
    const std::vector<std::string> names = entries(dir);
    for (const std::string& n : names)
        if (endsWith(n, ".gpu")) return dir + "/" + n;
    for (const std::string& n : names)
        if (contains(n, "gpu") || contains(n, "mali")) return dir + "/" + n;
    return std::string();
}

// The thermal zones, by number: (number, type).
std::vector<std::pair<int, std::string>> zones(const std::string& root) {
    std::vector<std::pair<int, std::string>> out;
    const std::string dir = root + kThermalDir;
    for (const std::string& n : entries(dir)) {
        if (n.compare(0, 12, "thermal_zone") != 0 || n.size() == 12) continue;
        char* end = nullptr;
        const long z = strtol(n.c_str() + 12, &end, 10);
        if (end == nullptr || *end != '\0' || z < 0) continue;
        std::string type;
        if (!readLine(dir + "/" + n + "/type", &type)) continue;
        out.emplace_back(static_cast<int>(z), type);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The temp file of the first zone typed `want`, else of the first zone with one of `types` (in the
// list's order); "" when none.
std::string zoneTemp(const std::string& root, const std::vector<std::pair<int, std::string>>& zs,
                     const std::string& want, const char* const* types, size_t count) {
    auto path = [&](int z) { return root + kThermalDir + "/thermal_zone" + std::to_string(z) + "/temp"; };
    if (!want.empty()) {
        for (const auto& z : zs)
            if (z.second == want) return path(z.first);
        ALOGW("device.json's gpu block names thermal zone type \"%s\", which no zone has; finding one by name",
              want.c_str());
    }
    for (size_t i = 0; i < count; ++i)
        for (const auto& z : zs)
            if (z.second == types[i]) return path(z.first);
    return std::string();
}

std::string deviceJsonPath() {
    const char* p = getenv("THIMSY_DEVICE_JSON");
    return p != nullptr && *p != '\0' ? std::string(p) : std::string(kDeviceJson);
}

// The nodes, found at the first call (thread-safe static initialisation) and kept.
const Nodes& deviceNodes() {
    static const Nodes nodes = [] {
        GpuBlock block;
        readGpuBlock(deviceJsonPath(), &block);
        return findNodes("", block);
    }();
    return nodes;
}

}  // namespace

bool readGpuBlock(const std::string& path, GpuBlock* out) {
    *out = GpuBlock();
    std::string text;
    if (!readSmallFile(path, kMaxDeviceJson, &text)) return false;
    thimsy::json::Value doc;
    std::string err;
    if (!thimsy::json::parse(text, &doc, &err)) {
        ALOGW("%s: not JSON (%s); the GPU's nodes are found by name", path.c_str(), err.c_str());
        return false;
    }
    const thimsy::json::Value& gpu = doc["gpu"];
    if (!gpu.isObject()) return false;
    auto syspath = [&](const char* key, std::string* field) {
        const std::string v = gpu[key].asString();
        if (v.empty()) return;
        if (sysPathOk(v)) {
            *field = v;
        } else {
            ALOGW("%s: gpu.%s is not a path under /sys/; ignored", path.c_str(), key);
        }
    };
    syspath("devfreq", &out->devfreq);
    syspath("load", &out->load);
    out->thermalZone = gpu["thermal_zone"].asString();
    out->socThermalZone = gpu["soc_thermal_zone"].asString();
    return true;
}

Nodes findNodes(const std::string& root, const GpuBlock& block) {
    Nodes n;
    if (!block.devfreq.empty()) {
        const std::string dir = root + block.devfreq;
        if (access((dir + "/cur_freq").c_str(), R_OK) == 0) {
            n.devfreqDir = dir;
        } else {
            ALOGW("device.json's gpu block names %s, which has no cur_freq; finding the node by name",
                  block.devfreq.c_str());
        }
    }
    if (n.devfreqDir.empty()) n.devfreqDir = findDevfreq(root);
    if (!n.devfreqDir.empty()) {
        if (FILE* f = fopen((n.devfreqDir + "/available_frequencies").c_str(), "re")) {
            long long v;
            while (fscanf(f, "%lld", &v) == 1)
                if (v > n.hwMaxHz) n.hwMaxHz = v;
            fclose(f);
        }
        if (n.hwMaxHz <= 0) {
            long long v = 0;
            if (readLongLong(n.devfreqDir + "/max_freq", &v) && v > 0) n.hwMaxHz = v;
        }
    }
    if (!block.load.empty()) {
        n.loadFile = root + block.load;
    } else if (!n.devfreqDir.empty() && access((n.devfreqDir + "/load").c_str(), R_OK) == 0) {
        n.loadFile = n.devfreqDir + "/load";
    }
    const std::vector<std::pair<int, std::string>> zs = zones(root);
    n.gpuTemp = zoneTemp(root, zs, block.thermalZone, kGpuZoneTypes, kGpuZoneTypeCount);
    n.socTemp = zoneTemp(root, zs, block.socThermalZone, kSocZoneTypes, kSocZoneTypeCount);
    if (n.devfreqDir.empty()) ALOGI("no GPU devfreq node: the Control Center shows no GPU clock");
    return n;
}

GpuReading readGpu(const Nodes& nodes) {
    GpuReading g;
    long long v = 0;
    if (!nodes.devfreqDir.empty() && readLongLong(nodes.devfreqDir + "/cur_freq", &v) && v > 0) g.curHz = v;
    g.hwMaxHz = nodes.hwMaxHz;
    if (readLongLong(nodes.loadFile, &v)) g.loadPct = v < 0 ? 0 : (v > 100 ? 100 : static_cast<int>(v));
    return g;
}

int readTempC(const std::string& tempFile) {
    long long v = 0;
    if (!readLongLong(tempFile, &v)) return 0;
    return static_cast<int>(v / 1000);
}

BatteryReading readBattery(const std::string& root) {
    BatteryReading b;
    const nanolinux::power::BatteryReading r = nanolinux::power::readBattery(root);
    if (!r.found) return b;
    b.percent = r.percent;
    b.statusKnown = true;
    b.charging = r.charging;
    const std::string base = root + kSupplyDir + "/" + r.supply;
    long long v = 0;
    // RK817's driver (the RK3566 handhelds) has only the averages, no voltage_now or current_now.
    if (readLongLong(base + "/voltage_now", &v) || readLongLong(base + "/voltage_avg", &v)) b.microvolts = v;
    if (readLongLong(base + "/current_now", &v) || readLongLong(base + "/current_avg", &v)) b.microamps = v;
    return b;
}

std::string osLine(const std::string& buildVersion, const std::string& kernel) {
    std::string line = "Thimsy Base";
    if (!buildVersion.empty()) line += " " + buildVersion;
    if (!kernel.empty()) line += ", Linux " + kernel;
    return line;
}

SystemLines systemLines() {
    SystemLines s;
    s.osHeading = "Version";
    s.osLine = osLine(prop("ro.thimsy.build.version"), prop("ro.thimsy.kernel"));
    s.buildDate = prop("ro.thimsy.build.date");
    s.serial = prop("ro.thimsy.serial");
    return s;
}

std::vector<BlockMount> writeBufferMounts(const std::string& storageDir) {
    std::vector<BlockMount> out;
    out.push_back({storageDir, false});
    std::vector<std::string> names;
    if (DIR* dir = opendir(storageDir.c_str())) {
        while (dirent* e = readdir(dir))
            if (e->d_name[0] != '.') names.push_back(e->d_name);
        closedir(dir);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) out.push_back({storageDir + "/" + n, true});
    return out;
}

std::vector<StoragePlace> storagePlaces(const std::string& dataDir, const std::string& gamesRoot) {
    std::vector<StoragePlace> out;
    StoragePlace data;
    data.heading = "System Storage";
    data.path = dataDir;
    out.push_back(data);
    if (gamesRoot.empty() || gamesRoot == dataDir) return out;
    struct stat ds, gs;
    if (stat(dataDir.c_str(), &ds) != 0 || stat(gamesRoot.c_str(), &gs) != 0) return out;
    if (ds.st_dev == gs.st_dev) return out;
    StoragePlace games;
    games.heading = "Games";
    games.path = gamesRoot;
    out.push_back(games);
    return out;
}

std::string boardStopModel(const std::string& root, uid_t owner) {
    // The folder first: root's /run/thimsy/boot, which no one else may write, so nothing of another
    // user's can be moved in under the name (CU-REVIEW-47). Not through a link in its place.
    const std::string dirPath = root + "/run/thimsy/boot";
    const std::string path = dirPath + "/board-stop";
    const int dir = ::open(dirPath.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
    if (dir < 0) {
        if (errno != ENOENT) ALOGW("%s: %s; no board check's stop read", dirPath.c_str(), strerror(errno));
        return std::string();
    }
    struct stat ds;
    if (fstat(dir, &ds) != 0 || ds.st_uid != owner || (ds.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        ALOGW("%s is not root's own folder (uid %u, written by no one else); no board check's stop read",
              dirPath.c_str(), (unsigned)owner);
        ::close(dir);
        return std::string();
    }
    // No link in the name's place is followed, and a FIFO there opens at once (and is refused below).
    const int fd = ::openat(dir, "board-stop", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    ::close(dir);
    if (fd < 0) {
        if (errno != ENOENT) ALOGW("%s: %s; not taken as the board check's stop", path.c_str(), strerror(errno));
        return std::string();
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != owner ||
        (st.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        ALOGW("%s is not S04board's own (a regular file of uid %u that no one else may write); not taken as the "
              "board check's stop", path.c_str(), (unsigned)owner);
        ::close(fd);
        return std::string();
    }
    char buf[128] = {};   // the first line, 127 bytes at most (as readLine reads)
    size_t have = 0;
    while (have < sizeof(buf) - 1) {
        const ssize_t n = ::read(fd, buf + have, sizeof(buf) - 1 - have);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        have += (size_t)n;
    }
    ::close(fd);
    std::string model(buf);
    model.erase(std::min(model.find('\n'), model.size()));
    while (!model.empty() && (model.back() == '\r' || model.back() == ' ')) model.pop_back();
    return model;
}

}  // namespace deviceinfo
}  // namespace nanolinux

// The seam (platform/seams/DeviceInfo.h) on the device: no root, device.json from thimsy-prop's place.
namespace nanoseam {
namespace deviceinfo {

SystemLines systemLines() {
    return nanolinux::deviceinfo::systemLines();
}

std::vector<StoragePlace> storagePlaces() {
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    return nanolinux::deviceinfo::storagePlaces("/storage", volumes != nullptr ? volumes->cardRoot() : std::string());
}

std::vector<BlockMount> writeBufferMounts() {
    return nanolinux::deviceinfo::writeBufferMounts("/storage");
}

GpuReading readGpu() {
    return nanolinux::deviceinfo::readGpu(nanolinux::deviceinfo::deviceNodes());
}

int socTempC() {
    return nanolinux::deviceinfo::readTempC(nanolinux::deviceinfo::deviceNodes().socTemp);
}

int gpuTempC() {
    return nanolinux::deviceinfo::readTempC(nanolinux::deviceinfo::deviceNodes().gpuTemp);
}

BatteryReading readBattery() {
    return nanolinux::deviceinfo::readBattery("");
}

std::string boardStopModel() {
    return nanolinux::deviceinfo::boardStopModel("");
}

bool olderEqInFastMixer() {
    return false;
}

}  // namespace deviceinfo
}  // namespace nanoseam
