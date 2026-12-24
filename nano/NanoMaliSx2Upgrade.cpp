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

// The MaliSX2 driver an earlier build put in the emulators, moved to the image's release
// (NanoMaliSx2Upgrade.h has what and why).

#define LOG_TAG "GammaOSNano"

#include "NanoMaliSx2Upgrade.h"

#include <dirent.h>
#include <errno.h>
#include <log/log.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#include "NanoBiosCatalog.h"
#include "NanoJson.h"

namespace android {
namespace malisx2up {

const std::vector<Release>& earlierReleases() {
    // Taken from each release's zip (unzip -v): the CRC-32 of meta.json, then of the library.
    // When 0.7.1 goes in here: setup also puts it in Azahar (45-azahar-malisx2.sh, files/gpu_driver with
    // .thimsy_package, and gpu_drivers in its user folder), which upgrade() does not move yet.
    static const std::vector<Release> kReleases = {
        // Builds up to 2026-11-23: ARMSX2 only.
        {"0.4.0+63e307e63a", "malisx2-0.4.0.zip", "armsx2libmali-v0.4.0-malisx2-0.4.0-63e307e63a", 0xb2e475bdu,
         0x80638fbau},
        // Builds 2026-11-23 to 2026-12-16: ARMSX2, Dolphin (build 45 on) and hakuX's list.
        {"0.6.1+9fbc7da290", "malisx2-0.6.1.zip", "armsx2libmali-v0.6.1-malisx2-0.6.1-9fbc7da290", 0x5237d9a5u,
         0x4fe7b5fcu},
    };
    return kReleases;
}

const Release* releaseByVersion(const std::string& version) {
    for (const auto& r : earlierReleases()) if (version == r.version) return &r;
    return nullptr;
}

const Release* releaseByZip(const std::string& zipName) {
    for (const auto& r : earlierReleases()) if (zipName == r.zip) return &r;
    return nullptr;
}

std::string metaVersion(const std::string& metaJson) {
    njson::Value v;
    if (metaJson.size() > 65536 || !njson::parse(metaJson, &v) || !v.isObject()) return "";
    if (v.getString("vendor") != "malisx2" || v.getString("libraryName") != kLib) return "";
    return v.getString("packageVersion");
}

namespace {

// The zip's meta.json and library entries: false unless it holds exactly those two.
bool driverEntries(const std::string& path, nanobios::ZipEntry* meta, nanobios::ZipEntry* lib) {
    std::vector<nanobios::ZipEntry> dir;
    if (!nanobios::zipDirectory(path, &dir) || dir.size() != 2) return false;
    bool m = false, l = false;
    for (const auto& e : dir) {
        if (e.name == kMeta) { *meta = e; m = true; }
        else if (e.name == kLib) { *lib = e; l = true; }
    }
    return m && l;
}

bool isFile(const std::string& p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// Whether crc is that of the library of np or of a release an earlier build shipped.
bool shippedLib(uint32_t crc, const Package& np) {
    for (const auto& r : earlierReleases()) if (crc == r.libCrc) return true;
    return crc == np.libCrc;
}

// The temp files a run cut off part way left in dir (an app's own driver folder) removed: only
// isLeftoverTemp's, only regular files.
void removeLeftovers(const std::string& dir) {
    std::vector<std::string> gone;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d))
            if (isLeftoverTemp(e->d_name) && isFile(dir + "/" + e->d_name)) gone.push_back(dir + "/" + e->d_name);
        closedir(d);
    }
    for (const auto& p : gone) {
        nanobios::removeAt(p, 0);
        ALOGI("malisx2: removed a leftover %s", p.c_str());
    }
}

}  // namespace

bool isLeftoverTemp(const std::string& n) {
    static const char kSuffix[] = ".nanotmp";
    const size_t sl = sizeof(kSuffix) - 1;
    for (const char* base : {kLib, kMeta, kHakuxMarker}) {
        const std::string b = std::string(base) + ".";
        if (n.size() <= b.size() + sl || n.compare(0, b.size(), b) != 0 || n.compare(n.size() - sl, sl, kSuffix) != 0)
            continue;
        const std::string mid = n.substr(b.size(), n.size() - b.size() - sl);   // <pid>-<tid>
        const size_t dash = mid.find('-');
        if (dash == std::string::npos || dash == 0 || dash + 1 == mid.size()) continue;
        bool digits = true;
        for (size_t i = 0; i < mid.size(); i++)
            if (i != dash && (mid[i] < '0' || mid[i] > '9')) digits = false;
        if (digits) return true;
    }
    return false;
}

bool zipIs(const std::string& path, uint32_t metaCrc, uint32_t libCrc) {
    nanobios::ZipEntry meta, lib;
    return isFile(path) && driverEntries(path, &meta, &lib) && meta.crc == metaCrc && lib.crc == libCrc;
}

Package findPackage(const std::string& etcDir) {
    Package found;
    int count = 0;
    DIR* d = opendir(etcDir.c_str());
    if (!d) return found;
    while (const dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.size() <= 12 || name.compare(0, 8, "malisx2-") != 0 || name.compare(name.size() - 4, 4, ".zip") != 0)
            continue;
        if (releaseByZip(name)) continue;   // an earlier release is never the one to move to
        Package p;
        p.path = etcDir + "/" + name;
        p.name = name;
        nanobios::ZipEntry meta;
        if (!isFile(p.path) || !driverEntries(p.path, &meta, &p.lib) || !nanobios::zipMemberRead(p.path, meta, &p.meta))
            continue;
        p.version = metaVersion(p.meta);
        if (p.version.empty() || releaseByVersion(p.version)) continue;
        p.metaCrc = meta.crc;
        p.libCrc = p.lib.crc;
        p.ok = true;
        found = p;
        count++;
    }
    closedir(d);
    if (count != 1) return Package();   // none, or which one would be a guess
    return found;
}

Result upgrade(const Env& env) {
    Result r;
    const Package np = findPackage(env.root + env.etc);
    if (!np.ok) {
        r.notes.push_back("no MaliSX2 release in " + env.etc + " to move to");
        return r;
    }
    bool waiting = false, failed = false;
    std::string lib;   // the new library, inflated the first time it is needed (about 13 MB)
    bool libTried = false;
    auto newLib = [&]() -> const std::string* {
        if (!libTried) {
            libTried = true;
            if (!nanobios::zipMemberRead(np.path, np.lib, &lib)) lib.clear();
        }
        return lib.empty() ? nullptr : &lib;
    };
    auto running = [&](const char* pkg) { return env.running && env.running(pkg); };
    // A game starting or running: nothing more is written, the rest left for the next run.
    bool stopped = false;
    auto stop = [&](const std::string& what) {
        if (!stopped && env.stop && env.stop()) {
            stopped = true;
            r.notes.push_back("a game is starting: " + what + " and the rest left for the next run");
        }
        if (stopped) waiting = true;
        return stopped;
    };
    // The driver unpacked in dir (an app's own folder) replaced: its library, then meta.json.
    auto replaceUnpacked = [&](const std::string& dir) {
        const std::string* l = newLib();
        if (!l) {
            r.notes.push_back(np.name + ": its library could not be read");
            return false;
        }
        removeLeftovers(dir);
        return nanobios::appFileWrite(dir + "/" + kLib, *l, env.run, env.root)
               && nanobios::appFileWrite(dir + "/" + kMeta, np.meta, env.run, env.root);
    };
    // The driver unpacked in dir has a release's meta.json but another library: one the user built from that
    // release's source, not Thimsy's. (The new library beside the old meta.json is a run cut off part way; with
    // no library there, it is put back.) Asked last: it reads the library, about 13 MB.
    auto usersBuild = [&](const std::string& dir) {
        std::string l;
        if (!nanobios::appFileRead(dir + "/" + kLib, &l, env.root)) {
            // appFileRead takes no file of 64 MiB or more, as a build with its debug information can be.
            if (!isFile(dir + "/" + kLib)) return false;
            r.notes.push_back(dir + " has a library that could not be read: left as it is");
            return true;
        }
        if (shippedLib((uint32_t)crc32(0L, (const Bytef*)l.data(), (uInt)l.size()), np)) return false;
        r.notes.push_back(dir + " has a library Thimsy never shipped: left as it is");
        return true;
    };
    // An earlier release unpacked in dir (Dolphin's and ARMSX2's own folders) moved in place.
    auto unpacked = [&](const char* pkg, const std::string& dir) {
        std::string meta;
        if (!nanobios::appFileRead(dir + "/" + kMeta, &meta, env.root) || !releaseByVersion(metaVersion(meta))) return;
        if (running(pkg)) {
            r.notes.push_back(std::string(pkg) + " is running: " + dir + " left for the next run");
            waiting = true;
        } else if (stop(dir)) {
        } else if (usersBuild(dir)) {
        } else if (replaceUnpacked(dir)) {
            r.changed.push_back(dir);
        } else {
            r.notes.push_back(dir + " could not be written");
            failed = true;
        }
    };

    nanobios::Packages pk;
    pk.load(env.root + "/data/system/packages.list");

    // Dolphin: its one custom driver.
    unpacked(kDolphin, env.root + "/data/data/" + kDolphin + "/files/GPUDrivers/Extracted");

    // ARMSX2: the folders named for the releases Thimsy shipped.
    for (const auto& rel : earlierReleases())
        unpacked(kArmsx2, env.root + "/data/data/" + kArmsx2 + "/files/drivers/" + rel.armsx2Id);

    // A zip of an earlier release in folder (hakuX's list, or GPU Drivers) replaced by the image's:
    // the new one copied beside it (owned as its place wants), then the old one removed.
    auto zips = [&](const std::string& folder, const std::string& pkg) {
        for (const auto& rel : earlierReleases()) {
            const std::string old = folder + "/" + rel.zip, dst = folder + "/" + np.name;
            if (!zipIs(old, rel.metaCrc, rel.libCrc)) continue;
            if (!pkg.empty() && running(pkg.c_str())) {
                r.notes.push_back(pkg + " is running: " + old + " left for the next run");
                waiting = true;
                continue;
            }
            if (stop(old)) continue;
            std::string top;
            const int err = nanobios::copyNew(np.path, dst, pkg, pk, nullptr, &top, env.root);
            // Already there from a run cut off before the removal: kept when it is the new release.
            if (err != 0 && !(err == EEXIST && zipIs(dst, np.metaCrc, np.libCrc))) {
                r.notes.push_back(dst + " could not be written: " + strerror(err));
                failed = true;
                continue;
            }
            if (env.run) env.run({"/system/bin/restorecon", dst}, nullptr, 15000);
            nanobios::removeAt(old, 0);
            if (isFile(old)) {
                r.notes.push_back(old + " could not be removed");
                failed = true;
                continue;
            }
            r.changed.push_back(old);
        }
    };

    // hakuX: its list of packages (first: the driver in use is moved only with the new zip in it).
    const std::string hakuxList = env.root + "/data/media/0/Android/data/" + kHakux + "/files/gpu_drivers";
    zips(hakuxList, kHakux);
    // hakuX: the driver in use, when it came from an earlier release's package (also one this ran on
    // part way: meta.json moved, the marker not yet).
    const std::string hakuxDrv = env.root + "/data/data/" + kHakux + "/files/gpu_driver";
    std::string marker, meta;
    if (nanobios::appFileRead(hakuxDrv + "/" + kHakuxMarker, &marker, env.root) && releaseByZip(marker)
        && nanobios::appFileRead(hakuxDrv + "/" + kMeta, &meta, env.root)) {
        const std::string v = metaVersion(meta);
        if (releaseByVersion(v) || v == np.version) {
            // The marker names the new zip only with it in hakuX's list (else hakuX would say the
            // driver's package is gone): copied there when the list's old zip was not Thimsy's or not there.
            const std::string inList = hakuxList + "/" + np.name;
            auto ensureInList = [&]() {
                if (zipIs(inList, np.metaCrc, np.libCrc)) return 0;
                std::string top;
                const int err = nanobios::copyNew(np.path, inList, kHakux, pk, nullptr, &top, env.root);
                if (err == 0 && env.run) env.run({"/system/bin/restorecon", inList}, nullptr, 15000);
                return err;
            };
            int listErr = 0;
            if (running(kHakux)) {
                r.notes.push_back(std::string(kHakux) + " is running: " + hakuxDrv + " left for the next run");
                waiting = true;
            } else if (stop(hakuxDrv)) {
            } else if (v != np.version && usersBuild(hakuxDrv)) {
            } else if ((listErr = ensureInList()) == EEXIST) {   // another file of that name: the user's
                r.notes.push_back(inList + " is not " + np.version + ": " + hakuxDrv + " left as it is");
            } else if (listErr != 0) {
                r.notes.push_back(inList + " could not be written: " + strerror(listErr));
                failed = true;
            } else if ((v == np.version ? (removeLeftovers(hakuxDrv), true) : replaceUnpacked(hakuxDrv))
                       && nanobios::appFileWrite(hakuxDrv + "/" + kHakuxMarker, np.name, env.run, env.root)) {
                r.changed.push_back(hakuxDrv);
            } else {
                r.notes.push_back(hakuxDrv + " could not be written");
                failed = true;
            }
        }
    }
    // The copy setup put in /sdcard/GPU Drivers on a fresh install (40-added-apps.sh).
    zips(env.root + "/data/media/0/GPU Drivers", "");

    for (const auto& c : r.changed) ALOGI("malisx2: %s moved to %s", c.c_str(), np.version.c_str());
    for (const auto& n : r.notes) ALOGW("malisx2: %s", n.c_str());
    r.outcome = failed ? Outcome::kFailed : waiting ? Outcome::kWaiting
                                                   : r.changed.empty() ? Outcome::kNothing : Outcome::kDone;
    return r;
}

}  // namespace malisx2up
}  // namespace android
