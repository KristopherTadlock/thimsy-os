// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PortMaster's image file (core/PortsImage.h, io/PortsImageIo.h, modules/PortsImage.h): the drive and the
// sizes, the order of the steps with a fake system and with each step failing, when the module runs them,
// and the image itself with the host's e2fsprogs. What needs root and a loop device is skipped without.
#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/PortsImage.h"
#include "io/LaunchViews.h"
#include "io/Loop.h"
#include "io/PortsImageIo.h"
#include "modules/Battery.h"
#include "modules/PortsImage.h"
#include "modules/Syncthing.h"
#include "session_sys_fake.h"

namespace {

using namespace sessionsys_test;
using namespace thimsy::session::portsimage;

using Lines = std::vector<std::string>;

Drive drive(const std::string& id, bool boot = false, const std::string& fs = "exfat", bool writable = true) {
    Drive d;
    d.id = id;
    d.path = "/storage/" + id;
    d.fs = fs;
    d.bootDisk = boot;
    d.writable = writable;
    return d;
}

// The first 2048 bytes of an ext4 file system of 4 KiB blocks.
std::string superblock(uint64_t bytes, uint64_t freeBytes, unsigned char id, uint32_t incompat = 0x2c2,
                       uint32_t compat = 0x23c, uint32_t roCompat = 0x46b) {
    std::string s(2048, '\0');
    const auto put = [&s](size_t at, uint64_t v, int n) {
        for (int i = 0; i < n; ++i) s[1024 + at + static_cast<size_t>(i)] = static_cast<char>(v >> (8 * i));
    };
    put(0x04, (bytes / 4096) & 0xffffffff, 4);
    put(0x150, (bytes / 4096) >> 32, 4);
    put(0x0c, (freeBytes / 4096) & 0xffffffff, 4);
    put(0x158, (freeBytes / 4096) >> 32, 4);
    put(0x18, 2, 4);
    put(0x38, 0xef53, 2);
    put(0x5c, compat, 4);
    put(0x60, incompat, 4);
    put(0x64, roCompat, 4);
    for (size_t i = 0; i < 16; ++i) put(0x68 + i, id, 1);
    return s;
}
std::string uuidOf(char hex) {
    const std::string b(2, hex);
    return b + b + b + b + "-" + b + b + "-" + b + b + "-" + b + b + "-" + b + b + b + b + b + b;
}

// ---- The drive ----------------------------------------------------------------------------------

TEST(PortsImageDrive, ReadsTheMountedDrives) {
    const auto d = parseDrives(
        R"({"version":1,"volumes":[
        {"id":"9602-C755","state":"mounted","path":"/storage/9602-C755","fs":"exfat","boot_disk":true,"read_only":false},
        {"id":"1111-2222","state":"ejected","path":"/storage/1111-2222","fs":"exfat","boot_disk":false,"read_only":false},
        {"id":"AAAA-BBBB","state":"mounted","path":"/storage/AAAA-BBBB","fs":"vfat","boot_disk":false,"read_only":true}]})");
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d[0].path, "/storage/9602-C755");
    EXPECT_TRUE(d[0].bootDisk);
    EXPECT_TRUE(d[0].writable);
    EXPECT_FALSE(d[1].writable);
    EXPECT_TRUE(parseDrives("").empty());
    EXPECT_TRUE(parseDrives("[1]").empty());
}

TEST(PortsImageDrive, TwoCards) {
    const std::vector<Drive> both = {drive("A", true), drive("B")};
    std::vector<std::string> have;
    const auto has = [&have](const Drive& d) { return std::count(have.begin(), have.end(), d.id) > 0; };
    const auto pick = [&](const std::vector<Drive>& drives, const std::string& emu) {
        bool with = false;
        const Drive* d = chooseDrive(drives, emu, has, &with);
        return (d ? d->id : std::string("-")) + (with ? "+" : "");
    };
    EXPECT_EQ(pick(both, ""), "A");        // a new image goes on the boot card
    EXPECT_EQ(pick(both, "B"), "B");       // or on the emulators' files' card
    EXPECT_EQ(pick(both, "gone"), "A");
    have = {"B"};
    EXPECT_EQ(pick(both, ""), "B+");       // one image: that one, whatever card it is on
    EXPECT_EQ(pick(both, "A"), "B+");
    have = {"A", "B"};
    EXPECT_EQ(pick(both, ""), "A+");
    EXPECT_EQ(pick(both, "B"), "B+");
    EXPECT_EQ(pick({drive("A", true, "exfat", false)}, ""), "-");   // read-only
    EXPECT_EQ(pick({}, ""), "-");
}

// Nano writes the card's id and, where it can read it, its serial.
TEST(PortsImageDrive, TheEmulatorsCardWithItsSerial) {
    const std::vector<Drive> both = {drive("A", true), drive("B")};
    bool with = false;
    const Drive* d = chooseDrive(both, "B#0x1234", [](const Drive&) { return false; }, &with);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(d->id, "B");
}

// Made ahead of time only on the drive meant for it.
TEST(PortsImageDrive, Ahead) {
    std::string have;
    const auto pick = [&have](const std::vector<Drive>& drives, const std::string& emu) {
        const Drive* d = aheadDrive(drives, emu, [&have](const Drive& on) { return on.id == have; });
        return d ? d->id : std::string("-");
    };
    const std::vector<Drive> both = {drive("A", true), drive("B")};
    EXPECT_EQ(pick(both, ""), "A");
    EXPECT_EQ(pick(both, "B"), "B");
    EXPECT_EQ(pick(both, "B#0x1234"), "B");
    EXPECT_EQ(pick({drive("A", true)}, "B"), "-");                  // the emulators' card is out
    EXPECT_EQ(pick({drive("B")}, ""), "-");                         // a stick, and no games drive
    EXPECT_EQ(pick({drive("A", true, "exfat", false), drive("B")}, ""), "-");   // the boot card read-only
    EXPECT_EQ(pick({}, ""), "-");
    have = "B";
    EXPECT_EQ(pick(both, ""), "-");                                 // one image is enough
}

TEST(PortsImageDrive, TheDriveOfAnImageFile) {
    EXPECT_EQ(imageOn(drive("A")), "/storage/A/Thimsy/PortMaster.img");
    EXPECT_EQ(driveOfImage("/storage/A/Thimsy/PortMaster.img"), "/storage/A");
    EXPECT_EQ(driveOfImage("/storage/thimsy/packs/syncthing.erofs"), "");
    EXPECT_EQ(driveOfImage(""), "");
}

// ---- The sizes ----------------------------------------------------------------------------------

TEST(PortsImageSize, New) {
    EXPECT_EQ(newImageSize("exfat", 100 * kGiB), 4 * kGiB);
    EXPECT_EQ(newImageSize("exfat", 10 * kGiB), 2560 * kMiB);     // a quarter of a small card's room
    EXPECT_EQ(newImageSize("exfat", 1 * kGiB), kMinImage);
    EXPECT_EQ(newImageSize("exfat", kMinImage + kLeaveOnCard), kMinImage);
    EXPECT_EQ(newImageSize("exfat", kMinImage + kLeaveOnCard - 1), 0u);
    EXPECT_EQ(newImageSize("exfat", 0), 0u);
    EXPECT_EQ(newImageSize("vfat", 30 * kGiB), 1 * kGiB);         // FAT writes all of it
}

TEST(PortsImageSize, Ahead) {
    EXPECT_EQ(aheadImageSize("exfat", 100 * kGiB, false), 640 * kMiB);
    EXPECT_EQ(aheadImageSize("ext4", 100 * kGiB, false), 640 * kMiB);
    EXPECT_EQ(aheadImageSize("vfat", 100 * kGiB, false), 0u);              // zeros over all of it
    EXPECT_EQ(aheadImageSize("exfat", 2560 * kMiB, false), 640 * kMiB);
    EXPECT_EQ(aheadImageSize("exfat", 2560 * kMiB - 1, false), 0u);        // a start would give it less as well
    EXPECT_EQ(aheadImageSize("exfat", 0, false), 0u);
    // During setup: a start's size, under the same rules, which PortMaster's first start then leaves alone, with
    // 160 MB of its own files and the file system's in it.
    EXPECT_EQ(aheadImageSize("exfat", 100 * kGiB, true), 4 * kGiB);
    EXPECT_EQ(aheadImageSize("exfat", 2560 * kMiB, true), 640 * kMiB);
    EXPECT_EQ(aheadImageSize("exfat", 2560 * kMiB - 1, true), 0u);
    EXPECT_EQ(aheadImageSize("vfat", 100 * kGiB, true), 0u);
    for (uint64_t cardFree : {2560 * kMiB, 5 * kGiB, 10 * kGiB, 100 * kGiB}) {
        const uint64_t made = aheadImageSize("exfat", cardFree, true);
        EXPECT_EQ(grownImageSize("exfat", made, made - 160 * kMiB, cardFree - made), 0u) << cardFree;
    }
    // PortMaster's first start grows the small one to what it would have made, the 60 MB of its own in it or not.
    EXPECT_EQ(grownImageSize("exfat", kAheadImage, 600 * kMiB, 90 * kGiB), 4096 * kMiB);
    EXPECT_EQ(grownImageSize("exfat", kAheadImage, 540 * kMiB, 90 * kGiB), 4160 * kMiB);
    EXPECT_EQ(grownImageSize("exfat", kAheadImage, 600 * kMiB, 8 * kGiB), 2176 * kMiB);
    // On a small card it has its share already.
    EXPECT_EQ(grownImageSize("exfat", kAheadImage, 600 * kMiB, 2 * kGiB), 0u);
}

TEST(PortsImageSize, Grown) {
    // Nothing while three quarters of the room it should have are free.
    EXPECT_EQ(grownImageSize("exfat", 4 * kGiB, 3 * kGiB, 90 * kGiB), 0u);
    EXPECT_EQ(grownImageSize("exfat", 4 * kGiB, 1 * kGiB, 90 * kGiB), 7 * kGiB);
    // A small card: a quarter of what is free together, so it does not eat the card start by start.
    EXPECT_EQ(grownImageSize("exfat", 4 * kGiB, 0, 4 * kGiB), 5 * kGiB);
    EXPECT_EQ(grownImageSize("exfat", 5 * kGiB, 1 * kGiB, 3 * kGiB), 0u);
    // A full card, and one where the step is not worth it.
    EXPECT_EQ(grownImageSize("exfat", 4 * kGiB, 0, kLeaveOnCard), 0u);
    EXPECT_EQ(grownImageSize("exfat", 4 * kGiB, 0, 800 * kMiB), 0u);
    // FAT: in small steps, and never to 4 GB.
    EXPECT_EQ(grownImageSize("vfat", 1 * kGiB, 0, 20 * kGiB), 2 * kGiB);
    EXPECT_EQ(grownImageSize("vfat", 3584 * kMiB, 0, 20 * kGiB), kMaxFileFat);
    EXPECT_EQ(grownImageSize("vfat", kMaxFileFat, 0, 20 * kGiB), 0u);
    EXPECT_LT(kMaxFileFat, 0xffffffffull);
}

TEST(PortsImageSuper, ReadsAndRefuses) {
    Ext4Super s;
    ASSERT_TRUE(parseExt4Super(superblock(20 * kGiB, 5 * kGiB, 0xab), &s));
    EXPECT_EQ(s.bytes, 20 * kGiB);
    EXPECT_EQ(s.freeBytes, 5 * kGiB);
    EXPECT_EQ(s.uuid, "abababab-abab-abab-abab-abababababab");
    EXPECT_TRUE(knownFeatures(s));
    ASSERT_TRUE(parseExt4Super(superblock(kGiB, 0, 1, 0x2c2 | 0x4), &s));      // a journal to replay
    EXPECT_TRUE(knownFeatures(s));
    ASSERT_TRUE(parseExt4Super(superblock(kGiB, 0, 1, 0x2c2 | 0x10000), &s));  // encryption
    EXPECT_FALSE(knownFeatures(s));
    ASSERT_TRUE(parseExt4Super(superblock(kGiB, 0, 1, 0x2c2 | 0x8), &s));      // a journal device
    EXPECT_FALSE(knownFeatures(s));
    EXPECT_FALSE(parseExt4Super("", &s));
    EXPECT_FALSE(parseExt4Super(std::string(2048, '\0'), &s));
    std::string odd = superblock(kGiB, 0, 1);
    odd[1024 + 0x18] = 60;   // a block of 2^70 bytes
    EXPECT_FALSE(parseExt4Super(odd, &s));
    EXPECT_FALSE(parseExt4Super(superblock(kGiB, 2 * kGiB, 1), &s));
}

// ---- The steps ----------------------------------------------------------------------------------

const char kImg[] = "/storage/A/Thimsy/PortMaster.img";
const char kPart[] = "/storage/A/Thimsy/PortMaster.img.new";
const char kFill[] = "/run/thimsy-ports/image";

struct FakeIo : PortsIo {
    struct File {
        std::string head;
        uint64_t size = 0;
        std::vector<std::string> inside;   // the file system's own files
    };
    std::map<std::string, File> files;
    std::map<std::string, std::string> texts;
    std::vector<std::string> plain;        // /storage/ports without an image
    std::map<std::string, std::string> mounts;   // at -> image
    uint64_t cardFree = 100 * kGiB;
    uint64_t dataFree = 200 * kMiB;
    bool portMasterInPlain = false;
    std::map<std::string, std::vector<std::string>> old;   // plain folders set aside
    bool torn = false;                     // the superblock is half written: e2fsck cannot open it
    bool elsewhere = false;                // the image is still mounted in another namespace
    std::map<std::string, int> fails;      // a step's first word ("allocate", "e2fsck -p", "copy") -> its result
    Lines steps, logs;

    int step(const std::string& what, const std::string& rest) {
        steps.push_back(rest.empty() ? what : what + " " + rest);
        const auto f = fails.find(what);
        return f == fails.end() ? 0 : f->second;
    }
    static std::string shortName(const std::string& p) {
        return p == kImg ? "IMG" : p == kPart ? "PART" : p == kFill ? "FILL" : p == kPortsDir ? "PORTS" : p;
    }

    Kind kind(const std::string& p) override {
        if (p == std::string(kPortsDir) + "/PortMaster/PortMaster.sh") {
            return portMasterInPlain ? Kind::File : Kind::None;
        }
        if (old.count(p)) return Kind::Folder;
        return files.count(p) ? Kind::File : Kind::None;
    }
    bool freeBytes(const std::string& p, uint64_t* free) override {
        *free = p == kDataDir ? dataFree : cardFree;
        return true;
    }
    bool readHead(const std::string& p, std::string* head, uint64_t* size) override {
        const auto f = files.find(p);
        if (f == files.end()) return false;
        *head = f->second.head;
        *size = f->second.size;
        return true;
    }
    int writeSuper(const std::string& p, const std::string& head) override {
        const int e = step("super back", "");
        if (e == 0) {
            files[p].head = head;
            torn = false;
        }
        return e;
    }
    int makeFolder(const std::string&, bool) override { return 0; }
    int allocate(const std::string& p, uint64_t size) override {
        const int e = step("allocate", shortName(p) + " " + std::to_string(size / kMiB));
        if (e != 0) return e;
        File& f = files[p];
        cardFree -= size - f.size;
        f.size = size;
        return 0;
    }
    int makeSparse(const std::string& p, uint64_t size) override {
        files[p].size = size;
        return 0;
    }
    int writeBlocks(const std::string& from, const std::string& to) override {
        const int e = step("write", shortName(to));
        if (e == 0) files[to].head = files[from].head;
        return e;
    }
    int run(const std::vector<std::string>& argv) override {
        const std::string& file = argv.back();
        if (argv[0] == "mke2fs") {
            const int e = step("mke2fs", "");
            if (e == 0) files[file].head = superblock(files[file].size, files[file].size, 0x77);
            return e;
        }
        if (argv[0] == "e2fsck") {
            std::string flags;
            for (size_t i = 1; i + 1 < argv.size(); ++i) flags += (i > 1 ? " " : "") + argv[i];
            const int e = step("e2fsck " + flags, "");
            return torn ? 8 : e;
        }
        EXPECT_EQ(argv[0], "resize2fs");
        const int e = step("resize2fs", "");
        if (e == 0) {
            Ext4Super s;
            parseExt4Super(files[file].head, &s);
            const uint64_t more = files[file].size - s.bytes;
            files[file].head = superblock(files[file].size, s.freeBytes + more,
                                          static_cast<unsigned char>(std::stoi(s.uuid.substr(0, 2), nullptr, 16)));
        }
        return e;
    }
    int mountImage(const std::string& image, const std::string& at) override {
        const int e = step("mount", shortName(image) + " " + shortName(at));
        if (e == 0) mounts[at] = image;
        return e;
    }
    int unmount(const std::string& at) override {
        const int e = step("unmount", shortName(at));
        if (e == 0) mounts.erase(at);
        return e;
    }
    int giveToNano(const std::string&) override { return 0; }
    bool inUse(const std::string& image) override {
        for (const auto& m : mounts) {
            if (m.second == image) return true;
        }
        return elsewhere;
    }
    int rename(const std::string& from, const std::string& to) override {
        if (from == kPortsDir) {
            const int e = step("set aside", "");
            if (e != 0) return e;
            old[to] = plain;
            plain.clear();
            return 0;
        }
        const int e = step("rename", shortName(to));
        if (e != 0) return e;
        files[to] = files[from];
        files.erase(from);
        return 0;
    }
    int removeFile(const std::string& p) override {
        if (texts.erase(p) > 0) return 0;
        const auto f = files.find(p);
        if (f == files.end()) return ENOENT;
        if (p.compare(0, 9, "/storage/") == 0) cardFree += f->second.size;
        files.erase(f);
        return 0;
    }
    int removeFolder(const std::string& p) override {
        EXPECT_EQ(old.count(p), 1u) << p;   // never the ports' own folder, nor the image
        EXPECT_EQ(mounts.count(kPortsDir), 1u);
        const int e = step("remove old", "");
        if (e == 0) old.erase(p);
        return e;
    }
    bool hasContents(const std::string&) override { return !plain.empty(); }
    int copyContents(const std::string&, const std::string& to) override {
        const int e = step("copy", shortName(to));
        if (e == 0) files[mounts[to]].inside = plain;
        return e;
    }
    int syncAt(const std::string& p) override { return step("sync", shortName(p)); }
    std::string readText(const std::string& p) override { return texts.count(p) ? texts[p] : ""; }
    int writeText(const std::string& p, const std::string& text) override {
        const int e = step(p == kSavedHead ? "keep super" : "remember", "");
        if (e == 0) texts[p] = text;
        return e;
    }
    void log(const std::string& l) override { logs.push_back(l); }

    void image(uint64_t size, uint64_t free, bool known = true) {
        files[kImg].size = size;
        files[kImg].head = superblock(size, free, 0x55);
        if (known) texts[kKnownImages] = uuidOf('5') + "\n";
    }
};

Result job(FakeIo& io, Goal goal, bool mounted = false, const std::string& fs = "exfat") {
    Job j;
    j.goal = goal;
    j.drive = drive("A", true, fs);
    j.mounted = mounted;
    return runJob(io, j);
}

TEST(PortsImageSteps, MadeAtPortMastersFirstStart) {
    FakeIo io;
    EXPECT_EQ(job(io, Goal::Browser), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"allocate PART 4096", "mke2fs", "write PART", "sync PART", "rename IMG",
                               "sync /storage/A", "remember", "mount IMG PORTS"}));
    EXPECT_EQ(io.mounts[kPortsDir], kImg);
    EXPECT_EQ(io.texts[kKnownImages], uuidOf('7') + "\n");
    EXPECT_EQ(io.files.size(), 1u);   // no work file left
}

TEST(PortsImageSteps, ADriveMakesNone) {
    FakeIo io;
    EXPECT_EQ(job(io, Goal::Attach), Result::Folder);
    EXPECT_TRUE(io.steps.empty());
}

// The game that comes with the image is in the plain folder: it and its saves move in at its first start.
TEST(PortsImageSteps, MadeAtAPortsFirstStart) {
    FakeIo io;
    io.plain = {"game"};
    EXPECT_EQ(job(io, Goal::Port), Result::Mounted);
    EXPECT_EQ(io.files[kImg].inside, std::vector<std::string>{"game"});
    EXPECT_EQ(io.mounts[kPortsDir], kImg);
}

// Before anybody asked for ports: small, and what is in the plain folder moves in as at a start.
TEST(PortsImageSteps, MadeAheadSmall) {
    FakeIo io;
    io.plain = {"game"};
    EXPECT_EQ(job(io, Goal::Ahead), Result::Mounted);
    EXPECT_EQ(io.steps.front(), "allocate PART 640");
    EXPECT_EQ(io.files[kImg].size, 640 * kMiB);
    EXPECT_EQ(io.files[kImg].inside, std::vector<std::string>{"game"});
    EXPECT_EQ(io.mounts[kPortsDir], kImg);
    // PortMaster opens: it grows to the usual size.
    io.steps.clear();
    EXPECT_EQ(job(io, Goal::Browser, true), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"unmount PORTS", "e2fsck -p", "allocate IMG 4096", "e2fsck -f -p", "keep super",
                               "resize2fs", "mount IMG PORTS"}));
}

// During setup it has the size a start would give it, so that PortMaster's first start grows nothing.
TEST(PortsImageSteps, MadeInSetupAtFullSize) {
    FakeIo io;
    Job j;
    j.goal = Goal::Ahead;
    j.drive = drive("A", true);
    j.setup = true;
    EXPECT_EQ(runJob(io, j), Result::Mounted);
    EXPECT_EQ(io.steps.front(), "allocate PART 4096");
    EXPECT_EQ(io.mounts[kPortsDir], kImg);
}

TEST(PortsImageSteps, NotMadeAhead) {
    FakeIo fat;
    EXPECT_EQ(job(fat, Goal::Ahead, false, "vfat"), Result::NoRoom);
    EXPECT_TRUE(fat.steps.empty());
    FakeIo full;
    full.cardFree = 2 * kGiB;
    EXPECT_EQ(job(full, Goal::Ahead), Result::NoRoom);
    EXPECT_TRUE(full.steps.empty());
    // An image that came meanwhile and needs a repair is left to a start.
    FakeIo dirty;
    dirty.image(4 * kGiB, 3 * kGiB);
    dirty.fails["e2fsck -p"] = 4;
    EXPECT_EQ(job(dirty, Goal::Ahead), Result::NeedsRepair);
    EXPECT_EQ(dirty.steps, (Lines{"e2fsck -p"}));
}

// Cut anywhere before its last rename there is no image, and the plain folder has everything.
TEST(PortsImageSteps, ACutAheadCountsAsNothing) {
    for (const char* bad : {"allocate", "mke2fs", "write", "copy", "sync", "rename"}) {
        FakeIo io;
        io.plain = {"game"};
        io.fails[bad] = EIO;
        EXPECT_NE(job(io, Goal::Ahead), Result::Mounted) << bad;
        EXPECT_EQ(io.files.count(kImg), 0u) << bad;
        EXPECT_EQ(io.plain, std::vector<std::string>{"game"}) << bad;
        // The power went: the half file is there, and the next try begins anew.
        io.fails.clear();
        io.files[kPart].size = 640 * kMiB;
        EXPECT_EQ(job(io, Goal::Port), Result::Mounted) << bad;
        EXPECT_EQ(io.files.count(kPart), 0u) << bad;
    }
}

// Whatever fails, the port starts where it is; only once it has moved in there is nothing else to start.
TEST(PortsImageSteps, APortStartsInTheFolderWhereNoImageCanBeMade) {
    FakeIo full;
    full.cardFree = 300 * kMiB;
    full.dataFree = 0;   // which PortMaster would refuse
    full.plain = {"game"};
    EXPECT_EQ(job(full, Goal::Port), Result::Folder);
    for (const char* bad : {"allocate", "mke2fs", "write", "mount", "copy", "sync", "unmount", "rename", "set aside"}) {
        FakeIo io;
        io.plain = {"game"};
        io.dataFree = 0;
        io.fails[bad] = strcmp(bad, "mke2fs") == 0 ? 1 : EIO;
        const Result r = job(io, Goal::Port);
        if (strcmp(bad, "set aside") == 0) {   // both have it, and the image is the ports' now
            EXPECT_EQ(r, Result::Mounted);
        } else {
            EXPECT_EQ(r, Result::Folder) << bad;
            EXPECT_EQ(io.plain, std::vector<std::string>{"game"}) << bad;
        }
    }
    // Empty, so nothing is mounted for a copy: the mount that fails is the last step.
    FakeIo last;
    last.fails["mount"] = EIO;
    EXPECT_EQ(job(last, Goal::Port), Result::Failed);
    EXPECT_EQ(last.files.count(kImg), 1u);
}

// The owner's card: PortMaster and its ports are in the plain folder.
TEST(PortsImageSteps, WhatIsThereMovesIn) {
    FakeIo io;
    io.plain = {"PortMaster", "Game.sh", "game"};
    EXPECT_EQ(job(io, Goal::Browser), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"allocate PART 4096", "mke2fs", "write PART", "mount PART FILL", "copy FILL",
                               "sync FILL", "unmount FILL", "sync PART", "rename IMG", "sync /storage/A", "remember",
                               "set aside", "mount IMG PORTS", "remove old"}));
    EXPECT_EQ(io.files[kImg].inside, (std::vector<std::string>{"PortMaster", "Game.sh", "game"}));
    EXPECT_TRUE(io.plain.empty());
    EXPECT_TRUE(io.old.empty());
}

// A port parked behind the home goes on saving in the plain folder: a copy would miss that, and the removal
// would take it.
TEST(PortsImageSteps, NothingMovesWhileAPortIsParked) {
    FakeIo io;
    io.plain = {"game"};
    Job j;
    j.goal = Goal::Browser;
    j.drive = drive("A", true);
    j.parked = true;
    EXPECT_EQ(runJob(io, j), Result::Folder);
    EXPECT_TRUE(io.steps.empty());
    j.parked = false;
    EXPECT_EQ(runJob(io, j), Result::Mounted);
    EXPECT_EQ(io.files[kImg].inside, std::vector<std::string>{"game"});
}

// Whichever step fails, the ports are whole in one of the two places, and the next start finishes.
TEST(PortsImageSteps, NoStepsFailureLosesThePorts) {
    for (const char* bad : {"allocate", "mke2fs", "write", "mount", "copy", "sync", "unmount", "rename", "remember",
                            "set aside", "remove old"}) {
        FakeIo io;
        io.plain = {"game"};
        io.fails[bad] = strcmp(bad, "mke2fs") == 0 ? 1 : EIO;
        const Result r = job(io, Goal::Browser);
        const bool inImage = io.files.count(kImg) && io.files[kImg].inside == std::vector<std::string>{"game"};
        EXPECT_TRUE(inImage || io.plain == std::vector<std::string>{"game"}) << bad;
        EXPECT_EQ(io.files.count(kPart), 0u) << bad;
        EXPECT_TRUE(r == Result::Mounted || r == Result::Folder) << bad << ": " << toString(r);
        EXPECT_EQ(r == Result::Mounted, io.mounts.count(kPortsDir) == 1) << bad;
        io.fails.clear();
        io.mounts.clear();
        EXPECT_EQ(job(io, Goal::Browser), Result::Mounted) << bad;
        EXPECT_EQ(io.files[kImg].inside, std::vector<std::string>{"game"}) << bad;
    }
}

TEST(PortsImageSteps, ACutRemovalIsFinishedAndOnlyThat) {
    FakeIo io;
    io.image(4 * kGiB, 3 * kGiB);
    io.old[kOldPorts + uuidOf('5')] = {"half of the old folder"};
    // Meanwhile a start without the card installed a port in the plain folder, which is a new one.
    io.plain = {"new port"};
    EXPECT_EQ(job(io, Goal::Attach), Result::Mounted);
    EXPECT_TRUE(io.old.empty());
    EXPECT_EQ(io.plain, std::vector<std::string>{"new port"});
    // Another card's image is in: what was set aside is not in it, and stays.
    FakeIo other;
    other.image(4 * kGiB, 3 * kGiB);
    other.old[kOldPorts + uuidOf('9')] = {"mine"};
    EXPECT_EQ(job(other, Goal::Attach), Result::Mounted);
    EXPECT_EQ(other.old.size(), 1u);
}

TEST(PortsImageSteps, NoRoom) {
    FakeIo io;
    io.cardFree = 300 * kMiB;
    EXPECT_EQ(job(io, Goal::Browser), Result::Folder);   // the data partition still has some
    EXPECT_TRUE(io.steps.empty());
    io.dataFree = 20 * kMiB;
    EXPECT_EQ(job(io, Goal::Browser), Result::NoRoom);
    io.portMasterInPlain = true;                         // it is there already
    EXPECT_EQ(job(io, Goal::Browser), Result::Folder);
    // The card filled up between the look and the allocation.
    FakeIo full;
    full.dataFree = 0;
    full.fails["allocate"] = ENOSPC;
    EXPECT_EQ(job(full, Goal::Browser), Result::NoRoom);
    EXPECT_TRUE(full.files.empty());
    // No drive at all.
    FakeIo none;
    Job j;
    j.goal = Goal::Browser;
    EXPECT_EQ(runJob(none, j), Result::Folder);
    none.dataFree = 0;
    EXPECT_EQ(runJob(none, j), Result::NoRoom);
}

TEST(PortsImageSteps, AnImageIsCheckedThenMounted) {
    FakeIo io;
    io.image(4 * kGiB, 3 * kGiB);
    EXPECT_EQ(job(io, Goal::Attach), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"e2fsck -p", "mount IMG PORTS"}));
    // One this device has not seen (another device's card, a file from a computer): all of it, once.
    FakeIo strange;
    strange.image(4 * kGiB, 3 * kGiB, false);
    EXPECT_EQ(job(strange, Goal::Port), Result::Mounted);
    EXPECT_EQ(strange.steps, (Lines{"e2fsck -f -p", "remember", "mount IMG PORTS"}));
    strange.steps.clear();
    strange.mounts.clear();   // started again
    EXPECT_EQ(job(strange, Goal::Port), Result::Mounted);
    EXPECT_EQ(strange.steps, (Lines{"e2fsck -p", "mount IMG PORTS"}));
}

TEST(PortsImageSteps, ADirtyImage) {
    FakeIo io;
    io.image(4 * kGiB, 3 * kGiB);
    io.fails["e2fsck -p"] = 1;   // repaired
    EXPECT_EQ(job(io, Goal::Attach), Result::Mounted);
    io.steps.clear();
    io.mounts.clear();
    io.fails["e2fsck -p"] = 4;   // more than -p does by itself
    EXPECT_EQ(job(io, Goal::Attach), Result::NeedsRepair);
    EXPECT_EQ(io.steps, (Lines{"e2fsck -p"}));
    io.steps.clear();
    io.fails["e2fsck -f -y"] = 1;
    EXPECT_EQ(job(io, Goal::Port), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"e2fsck -p", "e2fsck -f -y", "mount IMG PORTS"}));
    io.fails["e2fsck -f -y"] = 4;
    io.steps.clear();
    io.mounts.clear();
    EXPECT_EQ(job(io, Goal::Browser), Result::Damaged);
    EXPECT_EQ(io.files.count(kImg), 1u);   // never replaced by a new one
    EXPECT_EQ(io.steps.back(), "e2fsck -f -y");
}

TEST(PortsImageSteps, NoImageOfOurs) {
    FakeIo io;
    io.image(4 * kGiB, 3 * kGiB);
    io.files[kImg].size = kGiB;   // copied in part
    EXPECT_EQ(job(io, Goal::Browser), Result::Damaged);
    io.files[kImg].head = std::string(2048, 'x');
    EXPECT_EQ(job(io, Goal::Browser), Result::Damaged);
    io.image(4 * kGiB, 3 * kGiB);
    io.files[kImg].head = superblock(4 * kGiB, 0, 0x55, 0x2c2 | 0x20000);
    EXPECT_EQ(job(io, Goal::Port), Result::Damaged);
    // Features the kernel would run code for: fast commits, quotas.
    io.files[kImg].head = superblock(4 * kGiB, 0, 0x55, 0x2c2, 0x23c | 0x400);
    EXPECT_EQ(job(io, Goal::Port), Result::Damaged);
    io.files[kImg].head = superblock(4 * kGiB, 0, 0x55, 0x2c2, 0x23c, 0x46b | 0x100);
    EXPECT_EQ(job(io, Goal::Port), Result::Damaged);
    EXPECT_TRUE(io.steps.empty());   // no program and no mount ever sees it
}

TEST(PortsImageSteps, GrowsBeforePortMasterOnly) {
    FakeIo io;
    io.image(4 * kGiB, 1 * kGiB);
    EXPECT_EQ(job(io, Goal::Port), Result::Mounted);
    EXPECT_EQ(io.files[kImg].size, 4 * kGiB);
    io.steps.clear();
    // Mounted since boot.
    EXPECT_EQ(job(io, Goal::Browser, true), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"unmount PORTS", "e2fsck -p", "allocate IMG 7168", "e2fsck -f -p", "keep super",
                               "resize2fs", "mount IMG PORTS"}));
    EXPECT_EQ(io.texts.count(kSavedHead), 0u);
    Ext4Super s;
    ASSERT_TRUE(parseExt4Super(io.files[kImg].head, &s));
    EXPECT_EQ(s.bytes, 7 * kGiB);
}

TEST(PortsImageSteps, InUseItStaysAsItIs) {
    FakeIo io;
    io.image(4 * kGiB, 0);
    io.fails["unmount"] = EBUSY;
    EXPECT_EQ(job(io, Goal::Browser, true), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"unmount PORTS"}));
}

// Unmounted here, but a namespace still has it: e2fsck or resize2fs on it then would ruin it.
TEST(PortsImageSteps, NoProgramTouchesAnImageMountedElsewhere) {
    for (bool mounted : {true, false}) {
        FakeIo io;
        io.image(4 * kGiB, 0);
        io.elsewhere = true;
        EXPECT_EQ(job(io, Goal::Browser, mounted), Result::Mounted);
        EXPECT_EQ(io.steps, mounted ? (Lines{"unmount PORTS", "mount IMG PORTS"}) : (Lines{"mount IMG PORTS"}));
        EXPECT_EQ(io.files[kImg].size, 4 * kGiB);
    }
}

TEST(PortsImageSteps, AGrowthThatWasCutIsFinished) {
    FakeIo io;
    io.image(4 * kGiB, 1 * kGiB);
    io.files[kImg].size = 7 * kGiB;   // the file has grown, its file system has not
    EXPECT_EQ(job(io, Goal::Browser), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"e2fsck -p", "e2fsck -f -p", "keep super", "resize2fs", "mount IMG PORTS"}));
}

// resize2fs cut between two pieces of the superblock (seen with the host's: e2fsck then gives 8 for ever).
TEST(PortsImageSteps, AHalfWrittenSuperblockIsPutBack) {
    FakeIo io;
    io.image(4 * kGiB, 3 * kGiB);
    io.texts[kSavedHead] = io.files[kImg].head;
    io.torn = true;
    EXPECT_EQ(job(io, Goal::Attach), Result::NeedsRepair);
    io.steps.clear();
    EXPECT_EQ(job(io, Goal::Port), Result::Mounted);
    EXPECT_EQ(io.steps, (Lines{"e2fsck -p", "e2fsck -f -y", "super back", "e2fsck -f -y", "mount IMG PORTS"}));
    // Another image's is never written into this one.
    io.torn = true;
    io.mounts.clear();
    io.texts[kSavedHead] = superblock(4 * kGiB, 3 * kGiB, 0x66);
    EXPECT_EQ(job(io, Goal::Port), Result::Damaged);
}

TEST(PortsImageSteps, AFailedGrowthStillStarts) {
    for (const char* bad : {"allocate", "resize2fs"}) {
        FakeIo io;
        io.image(4 * kGiB, 1 * kGiB);
        io.fails[bad] = strcmp(bad, "allocate") == 0 ? ENOSPC : 1;
        EXPECT_EQ(job(io, Goal::Browser), Result::Mounted) << bad;
        EXPECT_EQ(io.steps.back(), "mount IMG PORTS") << bad;
    }
}

// ---- The module ---------------------------------------------------------------------------------

struct FakeSystem : PortsSystem {
    struct State {
        std::string mounted;           // the image file at /storage/ports
        std::vector<std::string> images;   // drives with an image
        bool grow = false;
        bool folder = true;
        int unmountError = 0;
        bool failStart = false;
        Lines jobs;                    // "browser A", "browser A mounted"
        std::function<void(Result)> done;
        std::vector<pid_t> cancelled;
        std::vector<pid_t> waitedFor;  // jobs that got the usual share, each time
        std::vector<pid_t> lowered;    // jobs that give way again
        int detached = 0, synced = 0;
        Lines stopped;                 // "40 /storage/A": quiet jobs an eject ended, and what goes with them
        bool stops = true;
        Lines dropped;                 // drives whose half image was deleted after its job
        pid_t nextPid = 40;

        void end(Result r, const std::string& nowMounted) {
            mounted = nowMounted;
            const auto fn = std::move(done);
            done = nullptr;
            fn(r);
        }
    };
    explicit FakeSystem(State* s) : s_(s) {}
    std::string mountedImage() override { return s_->mounted; }
    bool hasImage(const Drive& d) override {
        return std::count(s_->images.begin(), s_->images.end(), d.id) > 0;
    }
    bool shouldGrow(const Drive&) override { return s_->grow; }
    bool folderServes() override { return s_->folder; }
    pid_t startJob(const Job& j, std::function<void(Result)> done) override {
        s_->jobs.push_back(std::string(toString(j.goal)) + " " + j.drive.id + (j.mounted ? " mounted" : "") +
                           (j.parked ? " parked" : "") + (j.setup ? " setup" : ""));
        if (s_->failStart) return -1;
        s_->done = std::move(done);
        return s_->nextPid++;
    }
    pid_t startFiles(bool setup, std::function<void(Result)> done) override {
        s_->jobs.push_back(setup ? "files setup" : "files");
        if (s_->failStart) return -1;
        s_->done = std::move(done);
        return s_->nextPid++;
    }
    bool stopJob(pid_t pid, const std::string& drivePath, int) override {
        s_->stopped.push_back(std::to_string(pid) + " " + drivePath);
        return s_->stops;
    }
    void dropHalfImage(const std::string& drivePath) override { s_->dropped.push_back(drivePath); }
    void setShare(pid_t pid, bool usual) override { (usual ? s_->waitedFor : s_->lowered).push_back(pid); }
    void cancelJob(pid_t pid) override { s_->cancelled.push_back(pid); }
    int unmount(int) override {
        if (s_->unmountError == 0) s_->mounted.clear();
        return s_->unmountError;
    }
    int detach() override {
        s_->detached++;
        s_->mounted.clear();
        return 0;
    }
    void syncSoon() override { s_->synced++; }

 private:
    State* s_;
};

// The launch's side: holds Nano, asks for the files and notes what comes.
struct FakeLaunch : Module {
    struct State {
        Context* ctx = nullptr;
        std::string files;   // "" none yet, "ok", or why not
    };
    explicit FakeLaunch(State* s) : s_(s) {}
    const char* name() const override { return "Launch"; }
    bool start(Context& ctx) override {
        s_->ctx = &ctx;
        return true;
    }
    void onLaunchFiles(Context&, const std::string& err) override { s_->files = err.empty() ? "ok" : err; }
    State* s_;
};

struct LaunchServices : FakeServices {
    std::string holdNanoForLaunch() override { return ""; }
};

struct PortsRig {
    LaunchServices svc;
    FakeSystem::State sys;
    FakeLaunch::State launch;
    std::unique_ptr<ModuleHost> host;

    ~PortsRig() {
        if (host) host->stop();
    }
    void start(bool firstFrame = true) {
        if (firstFrame) svc.store().set(kKeyFirstFrame, "1");
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makePortsImageModule(std::unique_ptr<PortsSystem>(new FakeSystem(&sys))));
        mods.push_back(std::unique_ptr<Module>(new FakeLaunch(&launch)));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(svc);
    }
    void drives(const std::vector<std::string>& ids) {
        std::string list;
        for (const std::string& id : ids) {
            list += std::string(list.empty() ? "" : ",") + "{\"id\":\"" + id + "\",\"state\":\"mounted\",\"path\":\"/storage/" +
                    id + "\",\"fs\":\"exfat\",\"boot_disk\":" + (id == "A" ? "true" : "false") + ",\"read_only\":false}";
        }
        svc.write(kVolumesFile, "{\"version\":1,\"volumes\":[" + list + "]}");
        svc.store().set(kKeyVolumes, std::to_string(++serial));
        if (host) host->keyChanged(kKeyVolumes);
    }
    static GameInfo game(const std::string& kind, const std::string& definition) {
        GameInfo g;
        g.kind = kind;
        g.definition = definition;
        return g;
    }
    // A launch as the Launch module starts it. True when it did not have to wait.
    bool start(const GameInfo& g) {
        launch.files.clear();
        EXPECT_EQ(launch.ctx->holdNanoForLaunch(), "");
        if (launch.ctx->launchFilesReady(g)) return true;
        launch.ctx->prepareLaunchFiles(g);
        return false;
    }
    // As D61ports asks.
    void ask(const std::string& what) {
        svc.store().set(kKeyPrepare, what);
        host->keyChanged(kKeyPrepare);
    }
    std::string answer() { return svc.store().get(kKeyPrepared); }
    // The Syncthing module's side: its daemon runs, and then has ended for the hold.
    void syncthingRuns() {
        svc.store().set(syncthing::kStateKey, "running");
        svc.store().set(syncthing::kHeldKey, "");
    }
    void setup(bool up) {   // Nano's wizard
        svc.store().set(kKeySetup, up ? "1" : "0");
        if (host) host->keyChanged(kKeySetup);
    }
    void syncthingHeld() {
        svc.store().set(syncthing::kHeldKey, "1");
        host->keyChanged(syncthing::kHeldKey);
    }
    std::string hold() { return svc.store().get(syncthing::kHoldKey); }
    void pass(Ms ms) {
        for (Ms t = 0; t < ms; t += kStillLookMs) {
            svc.clock += kStillLookMs;
            host->tick();
        }
    }
    // The launch goes on: the modules hear of its game.
    void runs(const GameInfo& g) { launch.ctx->launchFds(g); }
    std::string mounted() { return svc.store().get(kKeyImage); }
    std::string notice() { return svc.read(std::string(kPromptDir) + "/toast.json"); }
    int serial = 0;
};

const GameInfo kPort = PortsRig::game("port", "portmaster");
const GameInfo kBrowser = PortsRig::game("app", "portmaster-gui");
const std::string kImageA = "/storage/A/Thimsy/PortMaster.img";
const std::string kImageB = "/storage/B/Thimsy/PortMaster.img";

TEST(PortsImageModule, MountedAfterTheFirstFrameNotBefore) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start(false);
    EXPECT_TRUE(r.sys.jobs.empty());
    r.svc.store().set(kKeyFirstFrame, "1");
    r.host->keyChanged(kKeyFirstFrame);
    EXPECT_EQ(r.sys.jobs, (Lines{"attach A"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.mounted(), "A");
    EXPECT_TRUE(r.start(kPort));   // nothing to wait for
    EXPECT_TRUE(r.start(kBrowser));
}

TEST(PortsImageModule, NoImageNoJobAtBoot) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_TRUE(r.start(PortsRig::game("retroarch", "retroarch")));
    EXPECT_TRUE(r.start(PortsRig::game("app", "cog")));
}

TEST(PortsImageModule, PortMastersFirstStartWaitsForTheImage) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_EQ(r.sys.jobs, (Lines{"browser A"}));
    EXPECT_EQ(r.launch.files, "");
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.mounted(), "A");
    // The plain folder serves as well.
    PortsRig folder;
    folder.drives({"A"});
    folder.start();
    EXPECT_FALSE(folder.start(kBrowser));
    folder.sys.end(Result::Folder, "");
    EXPECT_EQ(folder.launch.files, "ok");
    EXPECT_EQ(folder.mounted(), "");
}

TEST(PortsImageModule, APortsFirstStartMakesTheImage) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs, (Lines{"port A"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.mounted(), "A");
    EXPECT_TRUE(r.start(kPort));
    // No drive: no job.
    PortsRig none;
    none.sys.folder = false;
    none.start();
    EXPECT_TRUE(none.start(kPort));
    EXPECT_TRUE(none.sys.jobs.empty());
}

TEST(PortsImageModule, APortWithNoImageDoesNotTryAgainWhileTheCardStays) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kPort));
    r.sys.end(Result::Folder, "");
    EXPECT_EQ(r.launch.files, "ok");   // it starts, and nothing is said
    EXPECT_EQ(r.notice(), "");
    EXPECT_TRUE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    r.drives({});
    r.drives({"A"});
    EXPECT_FALSE(r.start(kPort));
    r.sys.end(Result::Folder, "");
    // A port parked in the plain folder was in the way: tried again at the next start.
    PortsRig parked;
    parked.drives({"A"});
    parked.start();
    parked.svc.write("/run/thimsy/parked.json", R"([{"n":2,"definition":"portmaster"}])");
    EXPECT_FALSE(parked.start(kPort));
    parked.sys.end(Result::Folder, "");
    parked.svc.write("/run/thimsy/parked.json", "[]");
    EXPECT_FALSE(parked.start(kPort));
    EXPECT_EQ(parked.sys.jobs, (Lines{"port A parked", "port A"}));
}

TEST(PortsImageModule, AParkedPortIsTold) {
    EXPECT_FALSE(portsParked(""));
    EXPECT_FALSE(portsParked("[]\n"));
    EXPECT_FALSE(portsParked(R"([{"n":1,"definition":"cog"}])"));
    EXPECT_TRUE(portsParked(R"([{"n":1,"definition":"cog"},{"n":2,"definition":"portmaster","closing":true}])"));
    EXPECT_TRUE(portsParked(R"([{"n":3,"definition":"portmaster-gui"}])"));
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.svc.write("/run/thimsy/parked.json", R"([{"n":2,"definition":"portmaster"}])");
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_EQ(r.sys.jobs, (Lines{"browser A parked"}));
}

TEST(PortsImageModule, APortStartedWhileTheImageIsMountedWaitsForThat) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    EXPECT_TRUE(r.sys.waitedFor.empty());
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs, (Lines{"attach A"}));   // one job
    EXPECT_EQ(r.sys.waitedFor, (std::vector<pid_t>{40}));   // which no longer gives way
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    // The quick check was not enough: the launch has it repaired.
    PortsRig dirty;
    dirty.sys.images = {"A"};
    dirty.drives({"A"});
    dirty.start();
    EXPECT_FALSE(dirty.start(kPort));
    dirty.sys.end(Result::NeedsRepair, "");
    EXPECT_EQ(dirty.sys.jobs, (Lines{"attach A", "port A"}));
    EXPECT_EQ(dirty.launch.files, "");
    dirty.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(dirty.launch.files, "ok");
}

// A mount that has only just started lowers itself after the first time it is raised.
TEST(PortsImageModule, TheMountALaunchWaitsForIsRaisedUntilItEnds) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    const auto pass = [&r](Ms ms) {
        r.svc.clock += ms;
        r.host->tick();
        return r.sys.waitedFor.size();
    };
    EXPECT_EQ(pass(kShareAgainMs), 0u);   // nothing waits for it
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.waitedFor.size(), 1u);
    EXPECT_EQ(pass(kShareAgainMs - 1), 1u);
    EXPECT_EQ(pass(1), 2u);
    EXPECT_EQ(pass(kShareAgainMs), 3u);
    EXPECT_EQ(r.sys.waitedFor.back(), 40);
    // The launch's own job after it is not lowered, so nothing raises it.
    r.sys.end(Result::NeedsRepair, "");
    EXPECT_EQ(r.sys.jobs, (Lines{"attach A", "port A"}));
    EXPECT_EQ(pass(kShareAgainMs), 3u);
    r.sys.end(Result::Mounted, kImageA);
    // A launch that was called off waits for nothing.
    PortsRig off;
    off.sys.images = {"A"};
    off.drives({"A"});
    off.start();
    EXPECT_FALSE(off.start(kPort));
    off.launch.ctx->launchEnded();
    off.svc.clock += kShareAgainMs;
    off.host->tick();
    EXPECT_EQ(off.sys.waitedFor.size(), 1u);
}

TEST(PortsImageModule, GrowsBeforePortMaster) {
    PortsRig r;
    r.sys.images = {"A"};
    r.sys.mounted = kImageA;
    r.sys.grow = true;
    r.drives({"A"});
    r.start();
    EXPECT_EQ(r.mounted(), "A");   // a session started again: it is mounted already
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_TRUE(r.start(kPort));
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_EQ(r.sys.jobs, (Lines{"browser A mounted"}));
    r.sys.end(Result::Mounted, kImageA);   // grown or not, it starts, and is not asked a second time
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.sys.jobs.size(), 1u);
}

// ---- Ahead of the first start (CU-PM-READY-8) ----

TEST(PortsImageAhead, TheFirstPortWaitsForNothing) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_TRUE(r.sys.jobs.empty());   // nothing by itself
    r.ask("image");
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A"}));
    EXPECT_EQ(r.answer(), "");
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.answer(), "image:yes");
    EXPECT_EQ(r.mounted(), "A");
    r.ask("files");
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A", "files"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.answer(), "files:yes");
    EXPECT_TRUE(r.sys.waitedFor.empty());
    EXPECT_TRUE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs.size(), 2u);
}

TEST(PortsImageAhead, NotBeforeTheMenu) {
    PortsRig r;
    r.drives({"A"});
    r.start(false);
    r.ask("image");
    EXPECT_TRUE(r.sys.jobs.empty());
    r.svc.store().set(kKeyFirstFrame, "1");
    r.host->keyChanged(kKeyFirstFrame);
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A"}));
}

TEST(PortsImageAhead, AnswersWhenThereIsNothingToDo) {
    // An image that is mounted already.
    PortsRig have;
    have.sys.images = {"A"};
    have.sys.mounted = kImageA;
    have.drives({"A"});
    have.start();
    have.ask("image");
    EXPECT_EQ(have.answer(), "image:yes");
    EXPECT_TRUE(have.sys.jobs.empty());
    // No drive, or only one that is not meant for it; and nothing is prepared in the plain folder.
    PortsRig other;
    other.drives({"B"});
    other.start();
    other.ask("image");
    EXPECT_EQ(other.answer(), "image:none");
    other.ask("files");
    EXPECT_EQ(other.answer(), "files:none");
    EXPECT_TRUE(other.sys.jobs.empty());
    // An image that did not mount by itself is not covered by a second one.
    PortsRig dirty;
    dirty.sys.images = {"A"};
    dirty.drives({"A"});
    dirty.start();
    dirty.ask("image");   // while its mount runs
    EXPECT_EQ(dirty.answer(), "");
    dirty.sys.end(Result::NeedsRepair, "");
    EXPECT_EQ(dirty.answer(), "image:none");
    EXPECT_EQ(dirty.sys.jobs, (Lines{"attach A"}));
    // A child that could not be forked: nobody is told on the screen.
    PortsRig fork;
    fork.sys.failStart = true;
    fork.drives({"A"});
    fork.start();
    fork.ask("image");
    EXPECT_EQ(fork.answer(), "image:none");
    EXPECT_EQ(fork.notice(), "");
}

// What was too little for the image ahead may do for the one a start makes.
TEST(PortsImageAhead, AFailureLeavesTheStartItsOwnTry) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    r.sys.end(Result::NoRoom, "");
    EXPECT_EQ(r.answer(), "image:none");
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A", "port A"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
}

TEST(PortsImageAhead, ALaunchTakesTheJobOver) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A"}));               // the same work, no second job
    EXPECT_EQ(r.sys.waitedFor, (std::vector<pid_t>{40}));    // at the usual priority from now on
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    // The same for the files.
    PortsRig files;
    files.sys.images = {"A"};
    files.sys.mounted = kImageA;
    files.drives({"A"});
    files.start();
    files.ask("files");
    EXPECT_FALSE(files.start(kPort));
    EXPECT_EQ(files.sys.waitedFor, (std::vector<pid_t>{40}));
    files.sys.end(Result::Failed, kImageA);                  // run-port does it itself then
    EXPECT_EQ(files.answer(), "files:none");
    EXPECT_EQ(files.launch.files, "ok");
    // PortMaster waits for the small image and then for its growth.
    PortsRig browser;
    browser.drives({"A"});
    browser.start();
    browser.ask("image");
    EXPECT_FALSE(browser.start(kBrowser));
    browser.sys.grow = true;
    browser.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(browser.sys.jobs, (Lines{"ahead A", "browser A mounted"}));
    EXPECT_EQ(browser.launch.files, "");
    browser.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(browser.launch.files, "ok");
    // It could not be made: the start tries as it always did.
    PortsRig failed;
    failed.drives({"A"});
    failed.start();
    failed.ask("image");
    EXPECT_FALSE(failed.start(kPort));
    failed.sys.end(Result::Failed, "");
    EXPECT_EQ(failed.sys.jobs, (Lines{"ahead A", "port A"}));
}

// A port that runs, or is kept behind the home, may be in the plain folder: nothing moves under it.
TEST(PortsImageAhead, NothingOnceAPortHasStarted) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kPort));
    r.ask("image");
    r.sys.end(Result::Folder, "");
    r.runs(kPort);
    EXPECT_EQ(r.answer(), "image:none");   // at once, not when the game has ended
    r.launch.ctx->launchEnded();
    r.ask("");
    r.ask("image");
    EXPECT_EQ(r.answer(), "image:none");
    EXPECT_EQ(r.sys.jobs, (Lines{"port A"}));
    // One kept from before this session.
    PortsRig parked;
    parked.drives({"A"});
    parked.start();
    parked.svc.write("/run/thimsy/parked.json", R"([{"n":2,"definition":"portmaster"}])");
    parked.ask("image");
    EXPECT_EQ(parked.answer(), "image:none");
    // Any other game does not matter to it.
    PortsRig game;
    game.drives({"A"});
    game.start();
    const GameInfo retro = PortsRig::game("retroarch", "retroarch");
    EXPECT_TRUE(game.start(retro));
    game.runs(retro);
    game.ask("image");
    EXPECT_EQ(game.sys.jobs, (Lines{"ahead A"}));
}

TEST(PortsImageAhead, PowerOffDoesNotWait) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    EXPECT_EQ(r.host->closeGame(false), 0);
    EXPECT_FALSE(r.host->launchOpen());
    r.svc.store().set(kKeyShutdown, "1");
    r.sys.end(Result::Failed, "");
    r.ask("files");
    r.ask("image");
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    r.host->stop();
    PortsRig stop;
    stop.drives({"A"});
    stop.start();
    stop.ask("image");
    stop.host->stop();
    EXPECT_EQ(stop.sys.cancelled.size(), 1u);
}

TEST(PortsImageAhead, SafelyRemoveEndsIt) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    EXPECT_EQ(r.host->releaseDrive("A"), "");
    EXPECT_EQ(r.sys.stopped, (Lines{"40 /storage/A"}));   // with its half image
    r.drives({});
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.answer(), "image:none");
    // The files, in a mounted image: that goes too, and nothing is deleted.
    PortsRig files;
    files.sys.images = {"A"};
    files.sys.mounted = kImageA;
    files.drives({"A"});
    files.start();
    files.ask("files");
    EXPECT_EQ(files.host->releaseDrive("A"), "");
    EXPECT_EQ(files.sys.stopped, (Lines{"40 "}));
    EXPECT_EQ(files.mounted(), "");
    // Another drive has nothing to do with it; one that does not end in time, or that a launch waits for, stays.
    PortsRig stays;
    stays.drives({"A", "B"});
    stays.start();
    stays.ask("image");
    EXPECT_EQ(stays.host->releaseDrive("B"), "");
    EXPECT_TRUE(stays.sys.stopped.empty());
    stays.sys.stops = false;
    EXPECT_NE(stays.host->releaseDrive("A"), "");
    stays.sys.stops = true;
    EXPECT_FALSE(stays.start(kPort));
    EXPECT_NE(stays.host->releaseDrive("A"), "");
    EXPECT_EQ(stays.sys.stopped.size(), 1u);
}

// Ended while it was mounting the image: that is there, and the module has not heard of it yet.
TEST(PortsImageAhead, SafelyRemoveFindsAnImageThatHasJustBeenMounted) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    r.sys.mounted = kImageA;
    EXPECT_EQ(r.host->releaseDrive("A"), "");
    EXPECT_EQ(r.sys.mounted, "");   // or the drive would stay in use
    r.drives({});
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.mounted(), "");
}

// A write that the kill has to wait for: the eject is refused, and what is left of the image goes with the job.
TEST(PortsImageAhead, AJobEndedLateLeavesNoHalfImage) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.ask("image");
    r.sys.stops = false;
    EXPECT_NE(r.host->releaseDrive("A"), "");
    EXPECT_TRUE(r.sys.dropped.empty());
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.sys.dropped, (Lines{"/storage/A"}));
    EXPECT_EQ(r.host->releaseDrive("A"), "");
    // Not on a drive that has gone, nor beside an image that is whole.
    PortsRig gone;
    gone.drives({"A"});
    gone.start();
    gone.ask("image");
    gone.drives({});
    gone.sys.end(Result::Failed, "");
    EXPECT_TRUE(gone.sys.dropped.empty());
    PortsRig good;
    good.drives({"A"});
    good.start();
    good.ask("image");
    good.sys.end(Result::Mounted, kImageA);
    EXPECT_TRUE(good.sys.dropped.empty());
}

TEST(PortsImageAhead, GivesWayToEverything) {
    const auto spec = [](Goal g, bool setup = false) {
        SpawnSpec s;
        giveWay(g, setup, &s);
        return s;
    };
    for (Goal g : {Goal::Ahead, Goal::Files}) {
        EXPECT_EQ(spec(g).nice, 19) << toString(g);
        EXPECT_TRUE(spec(g).ioprioLast) << toString(g);
        EXPECT_EQ(spec(g, true).nice, 0) << toString(g);   // the wizard waits for it
        EXPECT_FALSE(spec(g, true).ioprioIdle || spec(g, true).ioprioLast) << toString(g);
    }
    EXPECT_EQ(spec(Goal::Attach).nice, 10);
    EXPECT_FALSE(spec(Goal::Attach).ioprioLast);
    for (Goal g : {Goal::Port, Goal::Browser}) {   // the user waits for it
        EXPECT_EQ(spec(g).nice, 0) << toString(g);
        EXPECT_FALSE(spec(g).ioprioIdle || spec(g).ioprioLast) << toString(g);
    }
}

// ---- During the setup wizard (CU-PM-READY-15) ----

TEST(PortsImageSetup, FullSizeAndUsualPriority) {
    PortsRig r;
    r.drives({"A"});
    r.setup(true);
    r.start();
    r.ask("image");
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A setup"}));
    r.sys.end(Result::Mounted, kImageA);
    r.ask("files");
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A setup", "files setup"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.answer(), "files:yes");
    EXPECT_TRUE(r.sys.lowered.empty());
}

// Skipped with Start: what runs gives way from then on, and what comes after it is as after any start.
TEST(PortsImageSetup, ItsEndLowersTheJob) {
    PortsRig r;
    r.drives({"A"});
    r.setup(true);
    r.start();
    r.ask("image");
    r.setup(false);
    EXPECT_EQ(r.sys.lowered, (std::vector<pid_t>{40}));
    r.svc.clock += kShareAgainMs;   // one that had only just started
    r.host->tick();
    EXPECT_EQ(r.sys.lowered.size(), 2u);
    // A port started now is waited for, as ever.
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.waitedFor, (std::vector<pid_t>{40}));
    r.svc.clock += kShareAgainMs;
    r.host->tick();
    EXPECT_EQ(r.sys.waitedFor.size(), 2u);
    EXPECT_EQ(r.sys.lowered.size(), 2u);
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    PortsRig next;
    next.drives({"A"});
    next.setup(true);
    next.start();
    next.ask("image");
    next.setup(false);
    next.sys.end(Result::Mounted, kImageA);
    next.ask("files");
    EXPECT_EQ(next.sys.jobs, (Lines{"ahead A setup", "files"}));
    next.svc.clock += kShareAgainMs;
    next.host->tick();
    EXPECT_EQ(next.sys.lowered.size(), 1u);   // the files' job started low by itself
}

// The end of setup means nothing to a job that did not start in it, nor to no job.
TEST(PortsImageSetup, OtherJobsAreLeftAlone) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.setup(true);
    r.setup(false);
    EXPECT_EQ(r.sys.jobs, (Lines{"attach A"}));
    EXPECT_TRUE(r.sys.lowered.empty());
    PortsRig attach;
    attach.sys.images = {"A"};
    attach.drives({"A"});
    attach.setup(true);
    attach.start();
    attach.setup(false);
    EXPECT_EQ(attach.sys.jobs, (Lines{"attach A"}));   // a mount keeps its own priority
    EXPECT_TRUE(attach.sys.lowered.empty());
}

// ---- Beside Syncthing (CU-PM-READY-13) ----

// A save its daemon received in the old folder during the move would be lost, on the other devices too.
TEST(PortsImageSyncthing, ItsDaemonEndsBeforeTheFolderMoves) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.syncthingRuns();
    r.ask("image");
    EXPECT_EQ(r.hold(), "1");
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_EQ(r.answer(), "");
    r.pass(1000);
    EXPECT_TRUE(r.sys.jobs.empty());
    r.syncthingHeld();
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A"}));
    EXPECT_EQ(r.hold(), "1");
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.hold(), "");        // it starts again, with a view of the image
    EXPECT_EQ(r.answer(), "image:yes");
    // The files go into a mounted image, which stays where it is; so does it for a port.
    r.syncthingRuns();
    r.ask("files");
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A", "files"}));
    EXPECT_EQ(r.hold(), "");
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_TRUE(r.start(kPort));
    EXPECT_EQ(r.hold(), "");
}

// The image made ahead, Syncthing on, PortMaster opened: it grows.
TEST(PortsImageSyncthing, ItsDaemonEndsBeforeTheImageGrows) {
    PortsRig r;
    r.sys.images = {"A"};
    r.sys.mounted = kImageA;
    r.sys.grow = true;
    r.drives({"A"});
    r.start();
    r.syncthingRuns();
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_TRUE(r.sys.jobs.empty());
    r.svc.store().set(syncthing::kHeldKey, "1");   // seen at the next look too, without the key's own notice
    r.pass(kStillLookMs);
    EXPECT_EQ(r.sys.jobs, (Lines{"browser A mounted"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.hold(), "");
    // A mount after a drive came neither moves nor unmounts anything.
    PortsRig attach;
    attach.sys.images = {"A"};
    attach.syncthingRuns();
    attach.start();
    attach.syncthingRuns();
    attach.drives({"A"});
    EXPECT_EQ(attach.sys.jobs, (Lines{"attach A"}));
    EXPECT_EQ(attach.hold(), "");
}

TEST(PortsImageSyncthing, ADaemonThatDoesNotEnd) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    r.syncthingRuns();
    r.ask("image");
    r.pass(kStillWaitMs);
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_EQ(r.answer(), "image:none");   // the next boot asks again
    EXPECT_EQ(r.hold(), "");
    // The user's own start goes on.
    EXPECT_FALSE(r.start(kPort));
    EXPECT_TRUE(r.sys.jobs.empty());
    r.pass(kStillWaitMs);
    EXPECT_EQ(r.sys.jobs, (Lines{"port A"}));
    r.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.hold(), "");
}

TEST(PortsImageSyncthing, WhatHappensWhileItsDaemonEnds) {
    // A launch: its own job does the work.
    PortsRig launch;
    launch.drives({"A"});
    launch.start();
    launch.syncthingRuns();
    launch.ask("image");
    EXPECT_FALSE(launch.start(kPort));
    EXPECT_NE(launch.host->releaseDrive("A"), "");   // it is waited for
    launch.syncthingHeld();
    EXPECT_EQ(launch.sys.jobs, (Lines{"port A"}));
    launch.sys.end(Result::Mounted, kImageA);
    EXPECT_EQ(launch.launch.files, "ok");
    EXPECT_EQ(launch.answer(), "image:yes");
    // An eject, and a card pulled out.
    for (bool pulled : {false, true}) {
        PortsRig r;
        r.drives({"A"});
        r.start();
        r.syncthingRuns();
        r.ask("image");
        if (!pulled) {
            EXPECT_EQ(r.host->releaseDrive("A"), "");
        } else {
            r.drives({});
        }
        EXPECT_EQ(r.answer(), "image:none") << pulled;
        EXPECT_EQ(r.hold(), "") << pulled;
        r.syncthingHeld();
        r.pass(kStillWaitMs);
        EXPECT_TRUE(r.sys.jobs.empty()) << pulled;
    }
    // The card goes while a launch waits: that hears of it.
    PortsRig gone;
    gone.sys.folder = false;
    gone.drives({"A"});
    gone.start();
    gone.syncthingRuns();
    EXPECT_FALSE(gone.start(kBrowser));
    gone.drives({});
    EXPECT_NE(gone.launch.files.find("no room"), std::string::npos) << gone.launch.files;
    EXPECT_EQ(gone.hold(), "");
    // A launch called off, and a power-off.
    PortsRig off;
    off.drives({"A"});
    off.start();
    off.syncthingRuns();
    EXPECT_FALSE(off.start(kPort));
    off.launch.ctx->launchEnded();
    EXPECT_EQ(off.hold(), "");
    off.syncthingHeld();
    EXPECT_TRUE(off.sys.jobs.empty());
    PortsRig power;
    power.drives({"A"});
    power.start();
    power.syncthingRuns();
    power.ask("image");
    EXPECT_FALSE(power.host->launchOpen());
    power.svc.store().set(kKeyShutdown, "1");
    power.syncthingHeld();
    EXPECT_TRUE(power.sys.jobs.empty());
}

TEST(PortsImageSyncthing, AHoldOfASessionBeforeEnds) {
    PortsRig r;
    r.svc.store().set(syncthing::kHoldKey, "1");
    r.svc.store().set(syncthing::kHeldKey, "1");
    r.start();
    EXPECT_EQ(r.hold(), "");
    EXPECT_EQ(r.svc.store().get(syncthing::kHeldKey), "");
}

// A port kept behind the home has its files open: PortMaster starts with the room there is, at once.
TEST(PortsImageModule, NothingGrowsUnderAKeptPort) {
    PortsRig r;
    r.sys.images = {"A"};
    r.sys.mounted = kImageA;
    r.sys.grow = true;
    r.drives({"A"});
    r.start();
    r.svc.write("/run/thimsy/parked.json", R"([{"n":2,"definition":"portmaster"}])");
    EXPECT_TRUE(r.start(kBrowser));
    r.svc.write("/run/thimsy/parked.json", R"([{"n":3,"definition":"retroarch"}])");   // its view goes with the unmount
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_EQ(r.sys.jobs, (Lines{"browser A mounted"}));
}

TEST(PortsImageAhead, ACardPulledOut) {
    PortsRig r;
    r.sys.images = {"A"};
    r.sys.mounted = kImageA;
    r.drives({"A"});
    r.start();
    r.ask("files");
    r.drives({});
    EXPECT_EQ(r.sys.detached, 1);
    EXPECT_EQ(r.sys.cancelled, (std::vector<pid_t>{40}));
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.answer(), "files:none");
}

TEST(PortsImageAhead, ASessionStartedAgainGoesOn) {
    PortsRig r;
    r.drives({"A"});
    r.svc.store().set(kKeyPrepare, "image");
    r.start();
    EXPECT_EQ(r.sys.jobs, (Lines{"ahead A"}));
    PortsRig answered;
    answered.drives({"A"});
    answered.svc.store().set(kKeyPrepare, "image");
    answered.svc.store().set(kKeyPrepared, "image:none");
    answered.start();
    EXPECT_TRUE(answered.sys.jobs.empty());
}

TEST(PortsImageModule, TheHomeSaysWhyItDidNotStart) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kBrowser));
    r.sys.end(Result::NoRoom, "");
    EXPECT_NE(r.launch.files.find("no room"), std::string::npos);
    EXPECT_NE(r.notice().find("launch_failed"), std::string::npos) << r.notice();
    EXPECT_NE(r.notice().find("ports_room"), std::string::npos) << r.notice();
    EXPECT_FALSE(r.start(kBrowser));
    r.sys.end(Result::Damaged, "");
    EXPECT_NE(r.notice().find("ports_damaged"), std::string::npos) << r.notice();
    // No drive, and no room in the plain folder: said without a job.
    PortsRig none;
    none.sys.folder = false;
    none.start();
    EXPECT_FALSE(none.start(kBrowser));
    EXPECT_TRUE(none.sys.jobs.empty());
    EXPECT_NE(none.notice().find("ports_room"), std::string::npos);
    // A child that could not be forked.
    PortsRig fork;
    fork.sys.failStart = true;
    fork.drives({"A"});
    fork.start();
    EXPECT_FALSE(fork.start(kBrowser));
    EXPECT_NE(fork.launch.files.find("failed"), std::string::npos);
}

TEST(PortsImageModule, SafelyRemove) {
    PortsRig r;
    r.sys.images = {"A"};
    r.sys.mounted = kImageA;
    r.drives({"A", "B"});
    r.start();
    EXPECT_EQ(r.host->releaseDrive("B"), "");
    EXPECT_EQ(r.mounted(), "A");
    r.sys.unmountError = EBUSY;   // a port runs
    EXPECT_NE(r.host->releaseDrive("A"), "");
    EXPECT_EQ(r.mounted(), "A");
    r.sys.unmountError = 0;
    EXPECT_EQ(r.host->releaseDrive("A"), "");
    EXPECT_EQ(r.mounted(), "");
    // The eject failed after all: the drive is still there, and so is the image, a little later.
    r.svc.clock += kAttachAgainMs;
    r.host->tick();
    EXPECT_EQ(r.sys.jobs, (Lines{"attach A"}));
    EXPECT_NE(r.host->releaseDrive("A"), "");   // while a job has it
}

TEST(PortsImageModule, ACardPulledOut) {
    PortsRig r;
    r.sys.images = {"B"};
    r.sys.mounted = kImageB;
    r.drives({"A", "B"});
    r.start();
    r.drives({"A"});
    EXPECT_EQ(r.sys.detached, 1);
    EXPECT_EQ(r.mounted(), "");
    EXPECT_TRUE(r.sys.jobs.empty());
    r.drives({"A", "B"});   // and put in again
    EXPECT_EQ(r.sys.jobs, (Lines{"attach B"}));
    r.drives({"A"});        // pulled while its job runs
    EXPECT_EQ(r.sys.cancelled.size(), 1u);
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    r.drives({"A", "B"});
    EXPECT_EQ(r.sys.jobs.size(), 2u);
}

TEST(PortsImageModule, AnImageThatDoesNotMountIsNotTriedAgainAndAgain) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.sys.end(Result::NeedsRepair, "");
    r.drives({"A"});
    r.drives({"A"});
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    EXPECT_FALSE(r.start(kPort));   // but by the user's own start
    EXPECT_EQ(r.sys.jobs.back(), "port A");
}

TEST(PortsImageModule, PowerOff) {
    PortsRig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    EXPECT_EQ(r.host->closeGame(false), kCloseWaitMs);   // the job's end is waited for
    EXPECT_TRUE(r.host->launchOpen());
    r.svc.store().set(kKeyShutdown, "1");
    r.sys.end(Result::Failed, "");
    EXPECT_FALSE(r.host->launchOpen());
    EXPECT_EQ(r.host->closeGame(false), 0);
    r.drives({"A", "B"});
    r.sys.images = {"B"};
    r.drives({"A", "B"});
    EXPECT_EQ(r.sys.jobs.size(), 1u);   // nothing is started during a power-off
}

TEST(PortsImageModule, ALaunchCalledOffAndAJobThatHangs) {
    PortsRig r;
    r.drives({"A"});
    r.start();
    EXPECT_FALSE(r.start(kBrowser));
    r.launch.ctx->launchEnded();
    r.svc.clock += kJobLimitMs;
    r.host->tick();
    EXPECT_EQ(r.sys.cancelled.size(), 1u);
    r.sys.end(Result::Failed, "");
    EXPECT_EQ(r.launch.files, "");   // nobody waits any more
    EXPECT_EQ(r.notice(), "");
}

TEST(PortsImageModule, AfterALaunchTheImageIsWrittenOut) {
    PortsRig r;
    r.start();
    EXPECT_TRUE(r.start(kPort));
    r.launch.ctx->launchEnded();
    EXPECT_EQ(r.sys.synced, 0);
    PortsRig with;
    with.sys.images = {"A"};
    with.sys.mounted = kImageA;
    with.drives({"A"});
    with.start();
    EXPECT_TRUE(with.start(kPort));
    with.launch.ctx->launchEnded();
    EXPECT_EQ(with.sys.synced, 1);
}

TEST(PortsImageModule, FakeHardwareHasNone) {
    LaunchServices svc;
    std::vector<std::unique_ptr<Module>> mods;
    mods.push_back(makePortsImageModule());
    ModuleHost host(std::move(mods));
    host.start(svc);
    EXPECT_TRUE(host.launchFilesReady(kBrowser));
    EXPECT_EQ(host.releaseDrive("A"), "");
    EXPECT_TRUE(svc.spawned.empty());
    host.stop();
}

// ---- The image itself ----------------------------------------------------------------------------

struct Real {
    Real() : dir(tempDir()) {
        io = makeRealPortsIo([](const std::string& t) { return t; }, [this](const std::string& l) { lines.push_back(l); },
                             dir + "/tools.log");
    }
    ~Real() { removeTree(dir); }
    std::string p(const std::string& name) const { return dir + "/" + name; }
    std::string said() const {
        std::string all, log;
        for (const std::string& l : lines) all += l + "\n";
        readFile(dir + "/tools.log", &log);
        return all + log;
    }
    static bool tools() {
        for (const char* t : {"/sbin/mke2fs", "/sbin/e2fsck", "/sbin/resize2fs"}) {
            if (access(t, X_OK) != 0) return false;
        }
        return true;
    }
    // The end of the last block of the file that holds something.
    static uint64_t lastUsed(const std::string& path) {
        const int f = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        std::vector<char> b(4096);
        uint64_t last = 0;
        for (off_t at = lseek(f, 0, SEEK_DATA); at >= 0;) {
            const off_t end = lseek(f, at, SEEK_HOLE);
            for (; at < end; at += 4096) {
                const ssize_t n = pread(f, b.data(), b.size(), at);
                if (n > 0 && std::any_of(b.begin(), b.begin() + n, [](char c) { return c != 0; })) {
                    last = static_cast<uint64_t>(at) + 4096;
                }
            }
            at = lseek(f, end, SEEK_DATA);
        }
        close(f);
        return last;
    }
    std::string dir;
    std::vector<std::string> lines;
    std::unique_ptr<PortsIo> io;
};

// exFAT writes zeros up to the last place a file is written at (core/PortsImage.h): the new image must have
// nothing far from its front, and growing it must not add anything there.
TEST(PortsImageReal, NothingIsWrittenFarIntoTheFile) {
    if (!Real::tools()) GTEST_SKIP() << "no e2fsprogs";
    Real r;
    ASSERT_EQ(r.io->makeSparse(r.p("skeleton"), 4 * kGiB), 0);
    ASSERT_EQ(r.io->run(mke2fsArgs(r.p("skeleton"))), 0) << r.said();
    ASSERT_EQ(r.io->makeSparse(r.p("image"), 4 * kGiB), 0);
    ASSERT_EQ(r.io->writeBlocks(r.p("skeleton"), r.p("image")), 0);
    std::string head;
    uint64_t size = 0;
    Ext4Super s;
    ASSERT_TRUE(r.io->readHead(r.p("image"), &head, &size));
    ASSERT_TRUE(parseExt4Super(head, &s));
    EXPECT_EQ(s.bytes, 4 * kGiB);
    EXPECT_GT(s.freeBytes, 3900 * kMiB);
    EXPECT_TRUE(knownFeatures(s)) << std::hex << s.incompat;
    EXPECT_LT(Real::lastUsed(r.p("image")), 80 * kMiB);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-n", r.p("image")}), 0) << r.said();
    // Grown, as before a start of PortMaster.
    const int f = open(r.p("image").c_str(), O_WRONLY | O_CLOEXEC);
    ASSERT_EQ(ftruncate(f, static_cast<off_t>(9 * kGiB)), 0);
    close(f);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-p", r.p("image")}), 0) << r.said();
    ASSERT_EQ(r.io->run({"resize2fs", r.p("image")}), 0) << r.said();
    ASSERT_TRUE(r.io->readHead(r.p("image"), &head, &size));
    ASSERT_TRUE(parseExt4Super(head, &s));
    EXPECT_EQ(s.bytes, 9 * kGiB);
    EXPECT_TRUE(knownFeatures(s)) << std::hex << s.incompat;
    EXPECT_LT(Real::lastUsed(r.p("image")), 80 * kMiB);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-n", r.p("image")}), 0) << r.said();
}

// The small image made ahead, with PortMaster's files' worth of data, grown at PortMaster's first start: cheap,
// and nothing far into the file.
TEST(PortsImageReal, TheSmallImageGrowsCheaply) {
    if (!Real::tools()) GTEST_SKIP() << "no e2fsprogs";
    Real r;
    ASSERT_EQ(r.io->makeSparse(r.p("image"), kAheadImage), 0);
    ASSERT_EQ(r.io->run(mke2fsArgs(r.p("image"))), 0) << r.said();
    std::string head;
    uint64_t size = 0;
    Ext4Super s;
    ASSERT_TRUE(r.io->readHead(r.p("image"), &head, &size));
    ASSERT_TRUE(parseExt4Super(head, &s));
    const uint64_t to = grownImageSize("exfat", size, s.freeBytes, 90 * kGiB);
    EXPECT_EQ(to, 4 * kGiB);
    struct stat before, after;
    ASSERT_EQ(stat(r.p("image").c_str(), &before), 0);
    ASSERT_EQ(truncate(r.p("image").c_str(), static_cast<off_t>(to)), 0);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-p", r.p("image")}), 0) << r.said();
    ASSERT_EQ(r.io->run({"resize2fs", r.p("image")}), 0) << r.said();
    ASSERT_EQ(stat(r.p("image").c_str(), &after), 0);
    ASSERT_TRUE(r.io->readHead(r.p("image"), &head, &size));
    ASSERT_TRUE(parseExt4Super(head, &s));
    EXPECT_EQ(s.bytes, to);
    EXPECT_GT(s.freeBytes, 3900 * kMiB);
    EXPECT_TRUE(knownFeatures(s));
    printf("growth: %lld KiB more in the file, last byte used at %llu MiB\n",
           static_cast<long long>(after.st_blocks - before.st_blocks) / 2,
           static_cast<unsigned long long>(Real::lastUsed(r.p("image")) / kMiB));
    EXPECT_LT(Real::lastUsed(r.p("image")), 80 * kMiB);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-n", r.p("image")}), 0) << r.said();
}

TEST(PortsImageReal, TheSuperblockGoesBack) {
    if (!Real::tools()) GTEST_SKIP() << "no e2fsprogs";
    Real r;
    ASSERT_EQ(r.io->makeSparse(r.p("image"), kGiB), 0);
    ASSERT_EQ(r.io->run(mke2fsArgs(r.p("image"))), 0) << r.said();
    std::string head;
    uint64_t size = 0;
    ASSERT_TRUE(r.io->readHead(r.p("image"), &head, &size));
    std::string half = head;
    half[1024 + 0x3a] = 2;   // s_state, without its checksum
    ASSERT_EQ(r.io->writeSuper(r.p("image"), half), 0);
    EXPECT_NE(r.io->run({"e2fsck", "-f", "-y", r.p("image")}) & 8, 0) << r.said();
    ASSERT_EQ(r.io->writeSuper(r.p("image"), head), 0);
    EXPECT_EQ(r.io->run({"e2fsck", "-f", "-n", r.p("image")}), 0) << r.said();
}

TEST(PortsImageReal, FilesAndFolders) {
    Real r;
    EXPECT_EQ(r.io->allocate(r.p("a"), 8 * kMiB), 0);
    EXPECT_EQ(r.io->allocate(r.p("a"), 16 * kMiB), 0);
    struct stat st;
    ASSERT_EQ(stat(r.p("a").c_str(), &st), 0);
    EXPECT_EQ(static_cast<uint64_t>(st.st_size), 16 * kMiB);
    EXPECT_GE(static_cast<uint64_t>(st.st_blocks) * 512, 16 * kMiB);
    ASSERT_EQ(symlink("/etc/passwd", r.p("link").c_str()), 0);
    EXPECT_EQ(r.io->allocate(r.p("link"), kMiB), ELOOP);
    EXPECT_TRUE(r.io->kind(r.p("link")) == Kind::Other);
    EXPECT_TRUE(r.io->kind(r.p("a")) == Kind::File);
    EXPECT_TRUE(r.io->kind(r.p("none")) == Kind::None);
    std::string head;
    uint64_t size = 0;
    EXPECT_FALSE(r.io->readHead(r.p("link"), &head, &size));

    // The move: links as links, execute bits kept; then the removal, which follows none.
    ASSERT_EQ(mkdir(r.p("from").c_str(), 0755), 0);
    ASSERT_EQ(mkdir(r.p("from/game").c_str(), 0755), 0);
    ASSERT_EQ(mkdir(r.p("to").c_str(), 0755), 0);
    ASSERT_EQ(mkdir(r.p("outside").c_str(), 0755), 0);
    ASSERT_EQ(r.io->writeText(r.p("outside/keep"), "x"), 0);
    ASSERT_EQ(r.io->writeText(r.p("from/game/run"), "#!/bin/sh\n"), 0);
    ASSERT_EQ(chmod(r.p("from/game/run").c_str(), 0755), 0);
    ASSERT_EQ(symlink("../outside", r.p("from/dir").c_str()), 0);
    EXPECT_TRUE(r.io->hasContents(r.p("from")));
    ASSERT_EQ(r.io->copyContents(r.p("from"), r.p("to")), 0) << r.said();
    ASSERT_EQ(stat(r.p("to/game/run").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0755u);
    ASSERT_EQ(lstat(r.p("to/dir").c_str(), &st), 0);
    EXPECT_TRUE(S_ISLNK(st.st_mode));
    EXPECT_EQ(r.io->removeFolder(r.p("from")), 0);
    EXPECT_TRUE(r.io->kind(r.p("from")) == Kind::None);
    EXPECT_FALSE(r.io->inUse(r.p("a")));
    EXPECT_EQ(r.io->readText(r.p("outside/keep")), "x");
}

TEST(PortsImageReal, TheLoopFileOfADevice) {
    Real r;
    ASSERT_TRUE(makeDirs(r.p("block/loop3/loop")));
    ASSERT_EQ(r.io->writeText(r.p("block/loop3/loop/backing_file"), "/storage/A/Thimsy/PortMaster.img\n"), 0);
    EXPECT_EQ(loopFile(r.p("block"), "/dev/loop3"), "/storage/A/Thimsy/PortMaster.img");
    EXPECT_EQ(loopFile(r.p("block"), "/dev/loop4"), "");
    EXPECT_EQ(loopFile(r.p("block"), "/dev/mmcblk1p5"), "");
    EXPECT_EQ(loopFile(r.p("block"), "/dev/loop3/../loop3"), "");
}

// A launch and Syncthing's daemon have private views of the image in namespaces of their own. The session's
// unmount takes them along, or a parked game and the daemon would keep the image from growing and its card in
// use; a file that is open in one refuses the unmount. In a user namespace, with a tmpfs in the image's place.
TEST(PortsImageReal, AnUnmountTakesTheViewsOfOtherNamespacesAlong) {
    enum { kGood = 0, kSkip = 77 };
    const std::string dir = tempDir();
    // This user is root in the namespace, or nothing can be made on a tmpfs there.
    const std::pair<const char*, std::string> maps[] = {{"/proc/self/uid_map", "0 " + std::to_string(geteuid()) + " 1"},
                                                        {"/proc/self/setgroups", "deny"},
                                                        {"/proc/self/gid_map", "0 " + std::to_string(getegid()) + " 1"}};
    for (bool open : {false, true}) {
        const pid_t pid = fork();
        if (pid == 0) {
            if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0) _exit(kSkip);
            for (const auto& m : maps) {
                const int f = ::open(m.first, O_WRONLY | O_CLOEXEC);
                if (f < 0 || write(f, m.second.data(), m.second.size()) < 0) _exit(kSkip);
                close(f);
            }
            const std::string ports = dir + "/ports";
            const auto fs = [](const std::string& at) { return ::mount("tmpfs", at.c_str(), "tmpfs", 0, "") == 0; };
            if (!fs(dir) || ::mount(nullptr, dir.c_str(), nullptr, MS_SHARED, nullptr) != 0) _exit(kSkip);
            if (mkdir(ports.c_str(), 0755) != 0 || !fs(ports)) _exit(1);
            int ready[2], end[2];
            if (pipe(ready) != 0 || pipe(end) != 0) _exit(2);
            ViewSys& sys = realViewSys();
            int folder = -1, tree = -1;
            if (sys.openFolder(ports, &folder) != 0) _exit(3);
            if (sys.cloneTree(folder, false, &tree) != 0 || sys.setTree(tree, -1, MS_NOSUID, false) != 0) _exit(kSkip);
            sys.closeFd(folder);
            if (fork() == 0) {   // the launch, as applyLaunchViews does it
                close(end[1]);
                char c = sys.newNamespace() == 0 && sys.detach(ports) == 0 && sys.attach(tree, ports) == 0 ? 'y' : 'n';
                sys.closeFd(tree);
                if (open && ::open((ports + "/f").c_str(), O_CREAT | O_RDWR, 0600) < 0) c = 'n';
                if (write(ready[1], &c, 1) != 1 || read(end[0], &c, 1) != 0) _exit(1);
                struct stat at, top;   // gone here too: the plain folder is there again
                _exit(stat(ports.c_str(), &at) == 0 && stat(dir.c_str(), &top) == 0 && at.st_dev == top.st_dev ? 0 : 9);
            }
            sys.closeFd(tree);
            char c = 0;
            if (read(ready[0], &c, 1) != 1 || c != 'y') _exit(4);
            const int e = unmountImage(ports, 100);
            close(end[1]);
            close(end[0]);
            int st = 0;
            wait(&st);
            if (e != (open ? EBUSY : 0)) _exit(5);
            _exit(exitCodeOf(st) == (open ? 9 : 0) ? kGood : 6);
        }
        int st = 0;
        ASSERT_EQ(waitpid(pid, &st, 0), pid);
        if (exitCodeOf(st) == kSkip) {
            removeTree(dir);
            GTEST_SKIP() << "no user namespace, or a kernel without mount_setattr";
        }
        EXPECT_EQ(exitCodeOf(st), kGood) << open;
    }
    removeTree(dir);
}

// With root and a loop device: mounted with its flags, filled from the front, in use, let go.
TEST(PortsImageReal, MountedAndUsed) {
    if (geteuid() != 0 || access("/dev/loop-control", W_OK) != 0) GTEST_SKIP() << "needs root and a loop device";
    if (!Real::tools()) GTEST_SKIP() << "no e2fsprogs";
    Real r;
    ASSERT_EQ(r.io->makeSparse(r.p("image"), 4 * kGiB), 0);
    ASSERT_EQ(r.io->run(mke2fsArgs(r.p("image"))), 0) << r.said();
    ASSERT_EQ(mkdir(r.p("at").c_str(), 0755), 0);
    const int mounted = r.io->mountImage(r.p("image"), r.p("at"));
    if (mounted != 0) GTEST_SKIP() << "no mount here: " << r.said() << strerror(mounted);
    struct statvfs sv;
    ASSERT_EQ(statvfs(r.p("at").c_str(), &sv), 0);
    EXPECT_NE(sv.f_flag & ST_NOSUID, 0u);
    EXPECT_NE(sv.f_flag & ST_NODEV, 0u);
    EXPECT_EQ(sv.f_flag & ST_NOEXEC, 0u);
    EXPECT_EQ(r.io->giveToNano(r.p("at")), 0);
    const std::string data(100000, 'x');
    for (int i = 0; i < 60; ++i) {
        const std::string dir = r.p("at") + "/port" + std::to_string(i);
        ASSERT_TRUE(makeDirs(dir + "/data"));
        for (int j = 0; j < 20; ++j) ASSERT_EQ(r.io->writeText(dir + "/data/" + std::to_string(j), data), 0);
    }
    ASSERT_EQ(symlink("port1", r.p("at/link").c_str()), 0);
    ASSERT_EQ(r.io->syncAt(r.p("at")), 0);
    const int busy = open(r.p("at/port1").c_str(), O_RDONLY | O_CLOEXEC);
    EXPECT_EQ(unmountImage(r.p("at"), 100), EBUSY);
    close(busy);
    EXPECT_EQ(unmountImage(r.p("at"), 1000), 0);
    EXPECT_EQ(unmountImage(r.p("at"), 100), 0);   // nothing is mounted any more
    // About 115 MB of files, which start at the second block group.
    EXPECT_LT(Real::lastUsed(r.p("image")), 400 * kMiB);
    EXPECT_EQ(r.io->run({"e2fsck", "-p", r.p("image")}), 0) << r.said();
}

}  // namespace
