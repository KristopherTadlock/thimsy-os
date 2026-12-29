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

// The firmware Volumes (docs/linux/IMPLEMENTATION.md B.6, G7-volumes): the /storage and
// /mnt/media_rw scans of NanoSdMove.cpp (sdCardRoot, sdIsSlot, sdVolumeAbsent) and NanoEsdeStore.cpp
// (esdeStoreFollowCard's), moved here verbatim. Android's vold makes /storage/<id> and
// /mnt/media_rw/<id> while a volume is mounted, so the folders themselves say what is in.
// W37-storage moved NanoSdMove.cpp's card probes here verbatim too: sdDirectOk's mount checks
// (with sdSelinuxEnforcing and kSdcardRwGid), sdRawMounted, sdSlotVolumeThere, and emuCardWaiting's
// /mnt/media_rw/<card> (rawRoot). The volume-id check before sdDirectOk's stays in NanoSdMove.cpp.

#include "Volumes.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "NanoEmuSync.h"   // volumeSerial
#include "NanoPlatform.h"

namespace nanoplat {
namespace firmware {

namespace {

// The card is the microSD slot's (an MMC disk), not a USB drive.
bool sdIsSlot(const std::string& storagePath) {
    struct stat st;
    if (stat(("/mnt/media_rw/" + storagePath.substr(storagePath.find_last_of('/') + 1)).c_str(), &st) != 0) return false;
    char sys[64], real[PATH_MAX];
    snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
    return realpath(sys, real) != nullptr && strstr(real, "/mmc") != nullptr;
}

// The card's own mount (/mnt/media_rw/<id>) is open to the shipped emulators: vold gives a card's
// files group sdcard_rw (exFAT, FAT, NTFS; mode 0770), and ProcessList gives the emulators that group
// and external_storage (which opens /mnt/media_rw). A card that is not (ext4, f2fs: files of their own
// owners; a build before this) keeps links to /storage/<id>. SELinux has no rule letting apps into
// the card's own mount: a device that enforces it (the Cube boots permissive) keeps links to
// /storage/<id> too. See NanoSdMove.cpp's sdDirectOk and sdcard_speed_findings.md.
static constexpr gid_t kSdcardRwGid = 1015;   // AID_SDCARD_RW
static bool sdSelinuxEnforcing() {
    char c = '1';   // unreadable: taken as enforcing
    const int fd = open("/sys/fs/selinux/enforce", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (read(fd, &c, 1) != 1) c = '1';
        close(fd);
    }
    return c != '0';
}

// The block device is mounted under /mnt/media_rw (a FUSE mount, ntfs-3g's, has a device number of its
// own and is not seen here).
static bool sdDeviceMounted(dev_t dev) {
    DIR* d = opendir("/mnt/media_rw");
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        struct stat st;
        if (n == "." || n == ".." || stat(("/mnt/media_rw/" + n).c_str(), &st) != 0) continue;
        if (st.st_dev == dev) { found = true; break; }
    }
    closedir(d);
    return found;
}

// A microSD card's removable volume is there (vold made it when the card went in, before it mounts):
// a public:<major>,<minor> node whose disk sits under an MMC host, as sdIsSlot tells the slot's card
// from a USB drive. A USB drive on the dock, with the card out, is no reason to wait (review44 round 1:
// every launch waited the full 15 s). Nor is a card that is mounted: with another card in than the one
// adopted, each Nano's first launch waited the 15 s for a card that was not there. Only the names in
// /dev/block/vold are read; no node is opened.
static bool sdSlotVolumeThere() {
    DIR* d = opendir("/dev/block/vold");
    if (!d) return false;
    bool any = false;
    while (dirent* e = readdir(d)) {
        unsigned maj = 0, min = 0;
        if (sscanf(e->d_name, "public:%u,%u", &maj, &min) != 2) continue;
        char sys[64], real[PATH_MAX];
        snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u", maj, min);
        if (realpath(sys, real) != nullptr && strstr(real, "/mmc") != nullptr
            && !sdDeviceMounted(makedev(maj, min))) { any = true; break; }
    }
    closedir(d);
    return any;
}

// /mnt/media_rw/<card> is the card's mount, not the empty directory vold prepares before its check
// (fs_prepare_dir runs before exfat/vfat/ntfs::Check and Mount in PublicVolume::doMount): it is on a
// device of its own.
static bool sdRawMounted(const std::string& card) {
    struct stat dir, parent;
    return stat(("/mnt/media_rw/" + card).c_str(), &dir) == 0 && S_ISDIR(dir.st_mode)
           && stat("/mnt/media_rw", &parent) == 0 && dir.st_dev != parent.st_dev;
}

// The volume's block device: vold makes the node when a card (or drive) goes in and removes it when it
// is out, so the node's inode and time say which time it is. Zeros when it cannot be looked at.
struct VolumeNode {
    std::string path;
    dev_t dev = 0;
    ino_t ino = 0;
    int64_t sec = 0, nsec = 0;
    bool sameTime(const VolumeNode& o) const { return dev == o.dev && ino == o.ino && sec == o.sec && nsec == o.nsec; }
};

VolumeNode volumeNode(const std::string& id) {
    VolumeNode n;
    struct stat st;
    if (stat(("/mnt/media_rw/" + id).c_str(), &st) != 0) return n;
    n.dev = st.st_dev;
    char path[64];
    snprintf(path, sizeof path, "/dev/block/vold/public:%u,%u", major(st.st_dev), minor(st.st_dev));
    n.path = path;
    if (stat(path, &st) != 0) return n;
    n.ino = st.st_ino;
    n.sec = st.st_ctim.tv_sec;
    n.nsec = st.st_ctim.tv_nsec;
    return n;
}

// Read only, and only the start, which the kernel read when it mounted the card. The node is root's, 0600.
// SELinux: the RG Cube boots permissive. A device that enforces it for Nano's domain needs
// "allow bootanim block_device:dir search; allow bootanim vold_device:blk_file r_file_perms;"; without
// them, or once Nano is not root, this is "" and a card is known by its id alone, as before.
std::string readSerial(const std::string& node) {
    if (node.empty()) return std::string();
    const int fd = open(node.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return std::string();
    std::string head(2048, '\0');
    size_t got = 0;
    while (got < head.size()) {
        const ssize_t n = pread(fd, &head[got], head.size() - got, (off_t)got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    head.resize(got);
    return android::emusync::volumeSerial(head);
}

class FirmwareVolumes : public Volumes {
 public:
    std::string cardRoot() override;
    bool isSlot(const std::string& storagePath) override { return sdIsSlot(storagePath); }
    bool present(const std::string& vol) override;
    bool absent(const std::string& id) override;
    std::vector<std::string> writableFolders(const std::string& vol, const std::string& rel) override;
    std::string rawRoot(const std::string& id) override { return "/mnt/media_rw/" + id; }
    bool rawMounted(const std::string& id) override { return sdRawMounted(id); }
    bool slotVolumePresent() override { return sdSlotVolumeThere(); }
    bool directMountOk(const std::string& id) override;
    bool serial(const std::string& id, bool mayRead, std::string* out) override;

 private:
    std::mutex mSerialMutex;   // never held while the card is read
    std::map<std::string, std::pair<VolumeNode, std::string>> mSerials;   // by id: read when the node was this one
};

// The microSD card: the first removable volume Nano can write to, as apps see it (/storage/XXXX-XXXX),
// the slot's before a USB drive's.
std::string FirmwareVolumes::cardRoot() {
    std::vector<std::string> found;
    if (DIR* d = opendir("/storage")) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == ".." || n == "emulated" || n == "self") continue;
            const std::string p = "/storage/" + n;
            struct stat st;
            // A card or USB drive (a removable volume: it has its raw mount), not a network share.
            if (access(("/mnt/media_rw/" + n).c_str(), F_OK) == 0 && stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)
                && access(p.c_str(), W_OK) == 0)
                found.push_back(p);
        }
        closedir(d);
    }
    std::sort(found.begin(), found.end());
    std::stable_partition(found.begin(), found.end(), sdIsSlot);
    return found.empty() ? std::string() : found[0];
}

bool FirmwareVolumes::present(const std::string& vol) {
    return access(("/storage/" + vol).c_str(), F_OK) == 0;
}

// A volume that is not in: its emulator_config is named in settings only because they came from it.
bool FirmwareVolumes::absent(const std::string& id) {
    struct stat st;
    return stat(("/mnt/media_rw/" + id).c_str(), &st) != 0 && stat(("/storage/" + id).c_str(), &st) != 0;
}

// sdDirectOk's checks after its volume-id check: the card's own mount is there, a folder of group
// sdcard_rw that the group may read, write and enter, and SELinux does not enforce.
bool FirmwareVolumes::directMountOk(const std::string& id) {
    struct stat st;
    return stat(("/mnt/media_rw/" + id).c_str(), &st) == 0 && S_ISDIR(st.st_mode)
           && st.st_gid == kSdcardRwGid && (st.st_mode & 0070) == 0070 && !sdSelinuxEnforcing();
}

bool FirmwareVolumes::serial(const std::string& id, bool mayRead, std::string* out) {
    out->clear();
    const VolumeNode node = volumeNode(id);
    {
        std::lock_guard<std::mutex> lk(mSerialMutex);
        const auto it = mSerials.find(id);
        if (it != mSerials.end() && it->second.first.sameTime(node)) {
            *out = it->second.second;
            return true;
        }
    }
    if (!mayRead) return false;
    *out = readSerial(node.path);
    std::lock_guard<std::mutex> lk(mSerialMutex);
    mSerials[id] = {node, *out};
    return true;
}

std::vector<std::string> FirmwareVolumes::writableFolders(const std::string& vol, const std::string& rel) {
    std::vector<std::string> found;
    if (DIR* d = opendir("/storage")) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == ".." || n == "emulated" || n == "self" || n == vol) continue;
            const std::string cand = "/storage/" + n + rel;
            struct stat st;
            if (access(("/mnt/media_rw/" + n).c_str(), F_OK) == 0 && stat(cand.c_str(), &st) == 0 && S_ISDIR(st.st_mode)
                && access(cand.c_str(), W_OK) == 0)
                found.push_back(cand);
        }
        closedir(d);
    }
    return found;
}

}  // namespace

std::unique_ptr<Volumes> makeVolumes() {
    return std::unique_ptr<Volumes>(new FirmwareVolumes);
}

}  // namespace firmware
}  // namespace nanoplat
