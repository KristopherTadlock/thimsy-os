// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/PortsFolder.h"

#include <string.h>

#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace portsfolder {
namespace {

// ext4's superblock (fs/ext4/ext4.h struct ext4_super_block), at byte 1024.
constexpr size_t kSuperAt = 1024;
constexpr size_t kBlocksLo = 0x04;
constexpr size_t kLogBlock = 0x18;
constexpr size_t kMountTime = 0x2c;
constexpr size_t kMagic = 0x38;
constexpr size_t kCompat = 0x5c;
constexpr size_t kIncompat = 0x60;
constexpr size_t kRoCompat = 0x64;
constexpr size_t kUuid = 0x68;
constexpr size_t kBlocksHi = 0x150;

constexpr uint32_t kFiletype = 0x0002;
constexpr uint32_t kRecover = 0x0004;
constexpr uint32_t kExtents = 0x0040;
constexpr uint32_t k64bit = 0x0080;
constexpr uint32_t kFlexBg = 0x0200;
// has_journal, ext_attr, resize_inode, dir_index, sparse_super2.
constexpr uint32_t kOurCompat = 0x0004 | 0x0008 | 0x0010 | 0x0020 | 0x0200;
// sparse_super, large_file, huge_file, dir_nlink, extra_isize, metadata_csum.
constexpr uint32_t kOurRoCompat = 0x0001 | 0x0002 | 0x0008 | 0x0020 | 0x0040 | 0x0400;

uint32_t le(std::string_view s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes; i-- > 0;) v = (v << 8) | static_cast<unsigned char>(s[kSuperAt + at + static_cast<size_t>(i)]);
    return v;
}

std::string stringAt(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f && f->isString() ? f->asString() : std::string();
}
bool trueAt(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f && f->isBool() && f->asBool();
}

// e2fsck: 0 nothing wrong, 1 repaired, 2 repaired and "reboot" (only for a mounted root).
bool checkedWell(int status) { return status >= 0 && status <= 2; }

bool usable(MoveIo& io, const std::string& image) {
    std::string head;
    uint64_t size = 0;
    Ext4Super s;
    const char* wrong = nullptr;
    if (io.kind(image) != Kind::File || !io.readHead(image, &head, &size)) {
        wrong = " cannot be read";
    } else if (!parseExt4Super(head, &s)) {
        wrong = " holds no ext4 file system";
    } else if (!knownFeatures(s)) {
        wrong = " has ext4 features Thimsy does not use";
    } else if (s.bytes > size) {
        wrong = " is cut short";
    }
    if (wrong) io.log(image + wrong + ": left alone");
    return !wrong;
}

}  // namespace

std::vector<Drive> parseDrives(const std::string& volumesJson) {
    std::vector<Drive> out;
    json::Value root;
    if (!json::parse(volumesJson, &root) || !root.isObject()) return out;
    const json::Value* list = root.find("volumes");
    if (!list || !list->isArray()) return out;
    for (const json::Value& v : list->elements()) {
        if (!v.isObject() || stringAt(v, "state") != "mounted") continue;
        Drive d;
        d.id = stringAt(v, "id");
        d.path = stringAt(v, "path");
        d.fs = stringAt(v, "fs");
        d.bootDisk = trueAt(v, "boot_disk");
        // ntfs3 is new and the writes of a port are many: nothing of the ports goes there.
        d.writable = !trueAt(v, "read_only") && (d.fs == "exfat" || d.fs == "vfat" || d.fs == "ext4");
        if (!d.id.empty() && d.path.compare(0, strlen(kDataDir) + 1, std::string(kDataDir) + "/") == 0) out.push_back(d);
    }
    return out;
}

const Drive* driveById(const std::vector<Drive>& drives, const std::string& id) {
    for (const Drive& d : drives) {
        if (d.id == id) return &d;
    }
    return nullptr;
}

const Drive* chooseDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                         const std::function<bool(const Drive&)>& hasPorts, bool any) {
    const std::string emu = emuCard.substr(0, emuCard.find('#'));
    const Drive* best = nullptr;
    int bestRank = 0;
    for (const Drive& d : drives) {
        if (!d.writable) continue;
        const bool meant = emu.empty() ? d.bootDisk : d.id == emu;
        const int place = meant ? 3 : d.bootDisk ? 2 : 1;
        const bool has = hasPorts(d);
        if (!meant && !has && !any) continue;
        const int rank = place + (has ? 3 : 0);
        if (rank > bestRank) {
            best = &d;
            bestRank = rank;
        }
    }
    return best;
}

std::string imageOn(const Drive& d) { return d.path + "/" + kImageName; }

bool parseExt4Super(std::string_view head, Ext4Super* out) {
    if (head.size() < kSuperAt + 1024 || le(head, kMagic, 2) != 0xef53) return false;
    const uint32_t logBlock = le(head, kLogBlock, 4);
    if (logBlock > 6) return false;
    Ext4Super s;
    s.compat = le(head, kCompat, 4);
    s.incompat = le(head, kIncompat, 4);
    s.roCompat = le(head, kRoCompat, 4);
    s.mountedAt = le(head, kMountTime, 4);
    uint64_t blocks = le(head, kBlocksLo, 4);
    if (s.incompat & k64bit) blocks |= static_cast<uint64_t>(le(head, kBlocksHi, 4)) << 32;
    if (blocks == 0 || blocks >> 44 != 0) return false;
    s.bytes = blocks << (10 + logBlock);
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.uuid += '-';
        const unsigned b = le(head, kUuid + i, 1);
        s.uuid += hex[b >> 4];
        s.uuid += hex[b & 15];
    }
    *out = s;
    return true;
}

bool knownFeatures(const Ext4Super& s) {
    return (s.compat & ~kOurCompat) == 0 && (s.roCompat & ~kOurRoCompat) == 0 &&
           (s.incompat & ~(kFiletype | kRecover | kExtents | k64bit | kFlexBg)) == 0;
}

std::string imageKey(const Ext4Super& s) { return s.uuid + ":" + std::to_string(s.mountedAt); }

const char* toString(Source s) { return s == Source::Image ? "the image" : "the device's folder"; }
const char* moveName(Source s) { return s == Source::Image ? "image" : "device"; }
const char* mountedAt(Source s) { return s == Source::Image ? kImageAt : kPlainAt; }

const char* toString(Result r) {
    switch (r) {
        case Result::Done: return "done";
        case Result::NoRoom: return "no room";
        case Result::Damaged: return "damaged";
        case Result::Kept: return "something cannot be moved";
        case Result::Failed: return "failed";
    }
    return "?";
}

Result resultFrom(int exitCode) {
    for (Result r : {Result::Done, Result::NoRoom, Result::Damaged, Result::Kept}) {
        if (static_cast<int>(r) == exitCode) return r;
    }
    return Result::Failed;
}

Result openSource(MoveIo& io, Source source, const Drive& drive) {
    if (source == Source::Plain) {
        const int e = io.mountPlain();
        if (e != 0) io.log(std::string("the device's folder cannot be shown: ") + strerror(e));
        return e == 0 ? Result::Done : Result::Failed;
    }
    const std::string image = imageOn(drive);
    if (!usable(io, image)) return Result::Damaged;
    // In full: a computer or another program may have written it. This replays its journal too.
    int status = io.run({"e2fsck", "-f", "-p", image});
    if (!checkedWell(status)) {
        io.log("e2fsck -p gave " + std::to_string(status));
        // Nobody can answer its questions on a handheld.
        status = io.run({"e2fsck", "-f", "-y", image});
        if (!checkedWell(status)) {
            io.log("e2fsck -y gave " + std::to_string(status) + ": the image stays as it is");
            return Result::Damaged;
        }
    }
    const int e = io.mountImage(image);
    if (e != 0) io.log(std::string("the image cannot be mounted: ") + strerror(e));
    return e == 0 ? Result::Done : Result::Failed;
}

Result closeSource(MoveIo& io, Source source, const Drive& drive, Result moved) {
    const std::string at = mountedAt(source);
    if (moved == Result::Done && source == Source::Image && io.hasContents(at + "/lost+found")) {
        io.log("the image was damaged and has parts of files in lost+found: it stays");
        moved = Result::Kept;
    }
    int e = 0;
    if (moved == Result::Done && source == Source::Plain) e = io.emptyFolder(at);
    const int left = io.unmount(at);
    if (left != 0) io.log(at + ": " + strerror(left));
    if (moved != Result::Done) return moved;
    if (source == Source::Image) {
        e = left != 0 ? left : io.removeFile(imageOn(drive));
        if (e == 0) {
            io.removeFile(imageOn(drive) + ".new");   // one whose making was cut
            io.removeLeftovers();
        }
    }
    io.syncAll();
    if (e != 0) io.log(std::string(toString(source)) + " cannot be removed: " + strerror(e));
    return e == 0 ? Result::Done : Result::Failed;
}

}  // namespace portsfolder
}  // namespace session
}  // namespace thimsy
