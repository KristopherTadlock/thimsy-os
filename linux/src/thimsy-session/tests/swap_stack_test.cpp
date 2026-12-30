// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-swap's work (swap/SwapStack.h; CU-MEMORY) against a kernel in memory that checks what the real
// one would not forgive: a block written past what the room, the loop device or the file has, a file
// cut or deleted while blocks in it are used, a device left behind. The program is also ended after
// every single call it makes and run again. tests/qemu's swap guest does the same with the real kernel.
#include <errno.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoSwapPlan.h"
#include "gtest/gtest.h"
#include "swap/SwapStack.h"

using namespace thimsy::swap;
namespace plan = android::swapplan;

namespace {

constexpr int64_t kM = plan::kMiB, kG = plan::kGiB;

struct Killed {};

struct Page {
    int64_t used = 0;     // when it was last touched, in kernel seconds
    int64_t block = -1;   // on the card; -1: in memory
    bool idle = false;
};

class FakeKernel : public SwapSys {
 public:
    // ---- What the tests set ----
    int64_t memTotal = 2 * kG;
    int64_t available = 100 * kM;       // without what writing frees
    int64_t freedPerPage = 2048;        // what a page leaves in memory when it goes to the card
    std::string cpuinfo = "processor : 0\nFeatures : fp asimd aes pmull\n";
    Space drive{100 * kG, 50 * kG};
    bool exfat = true, readOnly = false, hasBacking = true, knowsAges = true, knowsRanges = true;
    bool hasZram = true, hasDm = true;
    bool hasCompressedWriteback = true, reservesBlock0 = false, knowsLz4 = true;
    bool dmCryptWorks = true, cardFails = false, swapOffFails = false, busy = false;
    std::string uncoveredBy;
    int dmError = 0;                    // what asking for a device says instead
    int failEintr = 0;                  // so many switches end with EINTR
    int64_t kernelSeconds = 100000;
    int killAfter = -1;                 // the program ends after so many changing calls
    int stopAfterWrites = -1;

    // ---- What is there ----
    std::map<std::string, std::string> zram{{"comp_algorithm", "lzo-rle"}};
    int64_t disksize = 0;
    std::string backing;
    int64_t limit = -1;
    bool limitOn = false;
    std::vector<Page> pages;
    std::set<int64_t> blocks;
    int64_t lowest = 0;                 // no free block is below it
    int64_t written = 0;
    bool swapped = false, header = false, headerPage = false;
    struct Dm {
        unsigned minor;
        std::vector<DmTarget> live, waiting;
        bool hasLive = false, hasWaiting = false;
    };
    std::map<std::string, Dm> dm;
    bool folder = false, hidden = false, covered_ = false, fileOpen = false;
    int64_t file = -1;                  // its size, -1: none
    int64_t loopSize = -1;              // -1: free
    bool loopHeld = false;              // by the program
    std::map<std::string, size_t> keys;
    std::string note;
    bool haveNote = false;
    std::string swappinessCluster;
    int64_t clock = 0;
    std::vector<std::string> log;
    std::vector<std::string> broken;    // what the real kernel would have punished

    void touchPages(size_t n, int64_t age) {
        for (size_t i = 0; i < n; ++i) pages.push_back({kernelSeconds - age, -1, false});
    }
    size_t onCard() const { return blocks.size(); }
    // The program reads pages i.. back, as a game that touches them would.
    void bringBack(size_t from, size_t n) {
        for (size_t i = from; i < from + n && i < pages.size(); ++i) {
            if (pages[i].block >= 0) {
                blocks.erase(pages[i].block);
                lowest = std::min(lowest, pages[i].block);
            }
            pages[i].block = -1;
            pages[i].used = kernelSeconds;
            pages[i].idle = false;
        }
    }
    void freePages(size_t n) {
        bringBack(0, n);
        pages.erase(pages.begin(), pages.begin() + static_cast<long>(std::min(n, pages.size())));
    }
    int64_t roomBytes() const {
        const auto it = dm.find(kRoomName);
        if (it == dm.end() || !it->second.hasLive || it->second.live.empty() || it->second.live[0].type != "linear") return 0;
        return static_cast<int64_t>(it->second.live[0].length) * 512;
    }
    // The program's own hold on things goes with it.
    void programEnds() {
        fileOpen = false;
        loopHeld = false;
        keys.clear();
        settle();
        killAfter = -1;
    }
    void check() {
        if (!blocks.empty() && (*blocks.rbegin() + 1) * 4096 > roomBytes()) {
            broken.push_back("block " + std::to_string(*blocks.rbegin()) + " is past the room");
        }
        if (roomBytes() > 0 && (loopSize < roomBytes() || file < roomBytes())) {
            broken.push_back("the room is larger than the loop device or the file");
        }
        if (roomBytes() > memTotal) broken.push_back("more than the memory");
    }

    // ---- SwapSys ----
    int read(const std::string& path, std::string* text) override {
        if (path == "/proc/meminfo") {
            const int64_t avail = available + written * freedPerPage;
            *text = "MemTotal:       " + std::to_string(memTotal / 1024) + " kB\nMemFree: 1 kB\nMemAvailable:   " +
                    std::to_string(avail / 1024) + " kB\n";
            return 0;
        }
        if (path == "/proc/cpuinfo") return *text = cpuinfo, 0;
        if (path == "/proc/swaps") {
            *text = "Filename\t\tType\t\tSize\n";
            if (swapped) *text += "/dev/zram0                              partition\t1\t0\t-2\n";
            return 0;
        }
        if (!hasZram) return ENOENT;
        const std::string name = path.substr(path.rfind('/') + 1);
        if (name == "disksize") return *text = std::to_string(disksize) + "\n", 0;
        if (name == "backing_dev") {
            if (!hasBacking) return ENOENT;
            return *text = (backing.empty() ? "none" : backing) + "\n", 0;
        }
        if (name == "mm_stat") {
            int64_t mem = 0;
            for (const Page& p : pages) mem += p.block < 0 ? freedPerPage : 0;
            *text = "  " + std::to_string(static_cast<int64_t>(pages.size()) * 4096) + " 1 " + std::to_string(mem) + " 0 0 0 0 0 0\n";
            return 0;
        }
        if (name == "bd_stat") {
            *text = "  " + std::to_string(blocks.size()) + " 0 " + std::to_string(written) + "\n";
            return 0;
        }
        return ENOENT;
    }

    int write(const std::string& path, const std::string& text) override {
        step("write " + path + " " + text);
        const std::string name = path.substr(path.rfind('/') + 1);
        if (path.compare(0, 6, "/proc/") == 0) return 0;
        if (!hasZram) return ENOENT;
        const bool init = disksize > 0;
        if (name == "comp_algorithm") return init ? EBUSY : knowsLz4 ? (zram[name] = text, 0) : EINVAL;
        if (name == "compressed_writeback") {
            if (!hasCompressedWriteback) return ENOENT;
            return init ? EBUSY : (zram[name] = text, 0);
        }
        if (name == "backing_dev") {
            if (init) return EBUSY;
            const auto it = dm.find(kCryptName);
            if (it == dm.end() || !it->second.hasLive || text != "/dev/dm-" + std::to_string(it->second.minor)) return ENOENT;
            backing = text;
            return 0;
        }
        if (name == "writeback_limit_enable") return limitOn = text == "1", 0;
        if (name == "writeback_limit") return limit = std::stoll(text), 0;
        if (name == "disksize") {
            if (init) return EBUSY;
            disksize = std::stoll(text);
            return 0;
        }
        if (name == "reset") {
            if (swapped || busy) return EBUSY;
            pages.clear();
            blocks.clear();
            disksize = written = lowest = 0;
            backing.clear();
            limitOn = false;
            header = headerPage = false;
            zram = {{"comp_algorithm", "lzo-rle"}};
            return 0;
        }
        if (name == "idle") {
            if (text == "all") {
                for (Page& p : pages) p.idle = p.block < 0;
                return 0;
            }
            if (!knowsAges) return EINVAL;
            const int64_t age = std::stoll(text);
            if (age >= kernelSeconds) return 0;
            for (Page& p : pages) p.idle = p.block < 0 && p.used < kernelSeconds - age;
            return 0;
        }
        if (name == "writeback") return writeback(text);
        return ENOENT;
    }

    int dmCreate(const std::string& name) override {
        step("create " + name);
        if (!hasDm) return ENXIO;
        if (dm.count(name)) return EBUSY;
        dm[name].minor = name == kRoomName ? 3 : 4;
        return 0;
    }
    int dmLoad(const std::string& name, const std::vector<DmTarget>& table) override {
        std::string text = "load " + name;
        for (const DmTarget& t : table) {
            text += " [" + std::to_string(t.start) + " " + std::to_string(t.length) + " " + t.type + " " + t.params + "]";
        }
        step(text);
        if (!dm.count(name)) return ENXIO;
        if (name == kCryptName) {
            if (!dmCryptWorks) return EINVAL;
            const std::string& p = table[0].params;
            const size_t at = p.find(":logon:");
            if (at == std::string::npos) return EINVAL;
            const std::string desc = p.substr(at + 7, p.find(' ', at) - at - 7);
            if (!keys.count(desc)) return ENOKEY;
            if (p.find(":" + std::to_string(keys[desc]) + ":logon:") == std::string::npos) return EINVAL;
        }
        uint64_t next = 0;
        for (const DmTarget& t : table) {
            if (t.start != next || t.length == 0 || t.length % 8 != 0) return EINVAL;
            next += t.length;
            if (t.type == "linear" && loopSize < static_cast<int64_t>(t.length) * 512) return EINVAL;
        }
        dm[name].waiting = table;
        dm[name].hasWaiting = true;
        return 0;
    }
    int dmSwitch(const std::string& name) override {
        step("switch " + name);
        if (!dm.count(name)) return ENXIO;
        if (failEintr > 0) {
            --failEintr;
            return EINTR;
        }
        Dm& d = dm[name];
        if (d.hasWaiting) {
            d.live = d.waiting;
            d.hasLive = true;
            d.hasWaiting = false;
        }
        settle();
        check();
        return 0;
    }
    int dmClear(const std::string& name) override {
        step("clear " + name);
        if (!dm.count(name)) return ENXIO;
        dm[name].hasWaiting = false;
        settle();
        return 0;
    }
    int dmRemove(const std::string& name) override {
        step("remove " + name);
        if (!dm.count(name)) return ENXIO;
        if (name == kCryptName && !backing.empty()) return EBUSY;
        if (name == kRoomName && dm.count(kCryptName) && dm[kCryptName].hasLive) return EBUSY;
        dm.erase(name);
        settle();
        return 0;
    }
    int dmInfo(const std::string& name, DmInfo* info) override {
        if (dmError != 0) return dmError;
        const auto it = dm.find(name);
        if (it == dm.end()) return ENXIO;
        info->major = 253;
        info->minor = it->second.minor;
        info->table = it->second.hasLive ? it->second.live : std::vector<DmTarget>();
        info->loaded = it->second.hasWaiting;
        return 0;
    }

    int makeKey(const std::string& description, size_t bytes) override {
        step("key " + description);
        keys[description] = bytes;
        return 0;
    }
    void dropKey() override { keys.clear(); }

    int openDrive(const std::string&) override { return exfat ? 0 : EMEDIUMTYPE; }
    int space(Space* s) override {
        *s = drive;
        s->free -= std::max<int64_t>(file, 0);
        return 0;
    }
    int makeFolder() override {
        step("folder");
        if (readOnly) return EROFS;
        folder = hidden = true;
        return 0;
    }
    int removeFolder() override {
        step("no folder");
        if (file >= 0) return ENOTEMPTY;
        if (covered_) broken.push_back("the folder went under its cover");
        folder = false;
        return 0;
    }
    int makeFile() override {
        step("file");
        if (readOnly) return EROFS;
        if (file >= 0) return EEXIST;
        if (!folder) return ENOENT;
        if (!covered_) broken.push_back("a file in a folder without its cover");
        file = 0;
        fileOpen = true;
        return 0;
    }
    int openFile() override { return file < 0 ? ENOENT : (fileOpen = true, 0); }
    int reserve(int64_t bytes) override {
        step("reserve " + std::to_string(bytes));
        if (!fileOpen) return EBADF;
        if (bytes - std::max<int64_t>(file, 0) > drive.free) return ENOSPC;
        file = std::max(file, bytes);
        return 0;
    }
    int cut(int64_t bytes) override {
        step("cut " + std::to_string(bytes));
        if (!fileOpen) return EBADF;
        if (roomBytes() > bytes) broken.push_back("the file was cut under the room");
        file = bytes;
        return 0;
    }
    int fileSize(int64_t* bytes) override { return file < 0 ? ENOENT : (*bytes = file, 0); }
    int removeFile() override {
        step("no file");
        if (file >= 0 && (roomBytes() > 0 || loopSize >= 0)) broken.push_back("the file was deleted in use");
        file = -1;
        fileOpen = false;
        return 0;
    }
    int cover(const std::string&) override {
        step("cover");
        if (!folder) return ENOENT;
        covered_ = true;
        return 0;
    }
    int uncover(const std::string&) override {
        step("uncover");
        if (file >= 0) broken.push_back("the cover went before the file");
        covered_ = false;
        return 0;
    }
    bool covered(std::string* who) override {
        *who = uncoveredBy;
        return covered_ && uncoveredBy.empty();
    }

    int loopAttach(unsigned* minor) override {
        step("loop");
        if (!fileOpen) return EBADF;
        loopSize = file;
        loopHeld = true;
        *minor = 6;
        return 0;
    }
    int loopFit(unsigned minor) override {
        step("fit");
        if (minor != 6 || loopSize < 0) return ENXIO;
        loopSize = file;
        return 0;
    }
    void loopLetGo() override {
        loopHeld = false;
        settle();
    }
    bool loopBound(unsigned) override { return loopSize >= 0; }

    int swapHeader(int64_t bytes) override {
        step("header");
        if (bytes != disksize) return EINVAL;
        header = headerPage = true;
        return 0;
    }
    int swapOn() override {
        step("swapon");
        if (!header) return EINVAL;
        swapped = true;
        return 0;
    }
    int swapOff() override {
        step("swapoff");
        if (!swapped) return EINVAL;
        if (swapOffFails) return ENOMEM;
        pages.clear();
        blocks.clear();
        lowest = 0;
        swapped = false;
        return 0;
    }
    int dropHeader() override {
        step("no header");
        headerPage = false;
        return 0;
    }

    int readNote(std::string* text) override { return haveNote ? (*text = note, 0) : ENOENT; }
    int writeNote(const std::string& text) override {
        step("note");
        note = text;
        haveNote = true;
        return 0;
    }
    int64_t nowMs() override { return clock; }
    void sleepMs(int64_t ms) override { clock += ms; }
    bool stopped() override { return stopAfterWrites == 0; }

 private:
    void step(const std::string& what) {
        if (killAfter == 0) throw Killed();
        if (killAfter > 0) --killAfter;
        log.push_back(what);
    }
    // The loop device goes when nothing holds it.
    void settle() {
        bool held = loopHeld;
        for (const auto& d : dm) {
            for (const auto* t : {&d.second.live, &d.second.waiting}) {
                const bool there = t == &d.second.live ? d.second.hasLive : d.second.hasWaiting;
                for (const DmTarget& x : *t) held = held || (there && x.type == "linear");
            }
        }
        if (!held) loopSize = -1;
    }
    int writeback(const std::string& what) {
        if (backing.empty()) return ENODEV;
        size_t lo = 0, hi = pages.size();
        const bool range = what.compare(0, 13, "page_indexes=") == 0;
        if (range) {
            if (!knowsRanges) return EINVAL;
            lo = std::stoul(what.substr(13));
            hi = std::stoul(what.substr(what.find('-') + 1)) + 1;
            if (static_cast<int64_t>(hi) > disksize / 4096) return ERANGE;
        } else if (what != "idle") {
            return EINVAL;
        }
        int result = 0;
        const int64_t was = written;
        for (size_t i = lo; i < hi && i < pages.size(); ++i) {
            Page& p = pages[i];
            if (p.block >= 0 || (!range && !p.idle)) continue;
            if (limitOn && limit <= 0) {
                result = EIO;
                break;
            }
            if (cardFails) {
                result = EIO;
                continue;
            }
            int64_t b = std::max<int64_t>(lowest, reservesBlock0 ? 1 : 0);
            while (blocks.count(b)) ++b;
            lowest = b + 1;
            if (b >= disksize / 4096) return ENOSPC;
            blocks.insert(b);
            p.block = b;
            p.idle = false;
            ++written;
            --limit;
        }
        clock += 50;
        if (stopAfterWrites > 0 && was != written) --stopAfterWrites;
        check();
        return result;
    }
};

struct Rig {
    FakeKernel k;
    std::string line;
    bool run(const std::function<bool(SwapStack&)>& f) {
        SwapStack s(k);
        const bool ok = f(s);
        line = s.result(ok);
        k.programEnds();
        return ok;
    }
    bool start() { return run([](SwapStack& s) { return s.start(); }); }
    bool place() { return run([](SwapStack& s) { return s.place("/storage/GAMES"); }); }
    bool write() { return run([](SwapStack& s) { return s.writeOld(order()); }); }
    static WriteOrder order() {
        WriteOrder o;
        o.budget = 2 * kG;
        o.urgent = 4 * kG;
        o.maxMs = 1000000000;
        o.ages.assign(plan::kAges, plan::kAges + plan::kAgeCount);
        return o;
    }
    bool says(const std::string& s) const { return (line + " ").find(s + " ") != std::string::npos; }
    int find(const std::string& s) const {
        for (size_t i = 0; i < k.log.size(); ++i) {
            if (k.log[i].find(s) != std::string::npos) return static_cast<int>(i);
        }
        return -1;
    }
    std::string brokenText() const { return k.broken.empty() ? "" : k.broken[0]; }
};

}  // namespace

TEST(SwapStackStart, CompressedMemoryAsLargeAsTheMemoryWithNoFile) {
    Rig r;
    ASSERT_TRUE(r.start());
    EXPECT_TRUE(r.k.swapped);
    EXPECT_EQ(r.k.disksize, 2 * kG);
    EXPECT_EQ(r.k.zram["comp_algorithm"], "lz4");
    EXPECT_EQ(r.k.zram["compressed_writeback"], "1");
    EXPECT_EQ(r.k.limit, 0);
    EXPECT_TRUE(r.k.limitOn);
    EXPECT_EQ(r.k.file, -1);
    EXPECT_FALSE(r.k.headerPage);   // or it would lie on the card for good
    EXPECT_TRUE(r.says("state=memory") && r.says("backing=1") && r.says("size=2147483648") && r.says("file=0"));
}

TEST(SwapStackStart, TheKeyIsNamedAndNeverShown) {
    Rig r;
    ASSERT_TRUE(r.start());
    const int at = r.find("load thimsy-swap [");
    ASSERT_GE(at, 0);
    EXPECT_EQ(r.k.log[static_cast<size_t>(at)],
              "load thimsy-swap [0 4194304 crypt aes-xts-plain64 :64:logon:thimsy-swap:pages 0 253:3 0 2 "
              "sector_size:4096 iv_large_sectors]");
    EXPECT_TRUE(r.k.keys.empty());
    EXPECT_EQ(r.k.note.find("key"), std::string::npos);
    EXPECT_EQ(r.line.find("key"), std::string::npos);
}

TEST(SwapStackStart, WithoutAesInstructionsAdiantum) {
    Rig r;
    r.k.cpuinfo = "Features : fp asimd evtstrm crc32\n";   // "aes" must be a word of its own
    ASSERT_TRUE(r.start());
    EXPECT_GE(r.find("xchacha12,aes-adiantum-plain64 :32:logon:"), 0);
}

TEST(SwapStackStart, NoEncryptionMeansNoCard) {
    Rig r;
    r.k.dmCryptWorks = false;
    ASSERT_TRUE(r.start());
    EXPECT_TRUE(r.k.swapped);
    EXPECT_TRUE(r.k.backing.empty());
    EXPECT_TRUE(r.k.dm.empty());
    EXPECT_EQ(r.k.zram["comp_algorithm"], "lz4");
    EXPECT_TRUE(r.says("backing=0"));
    EXPECT_NE(r.line.find("why=the encryption"), std::string::npos);
    EXPECT_FALSE(r.write());
}

TEST(SwapStackStart, AKernelThatCannotWriteBackStillCompresses) {
    Rig r;
    r.k.hasBacking = false;
    ASSERT_TRUE(r.start());
    EXPECT_TRUE(r.k.swapped);
    EXPECT_TRUE(r.says("state=memory") && r.says("backing=0"));
}

TEST(SwapStackStart, AKernelWithoutDeviceMapperStillCompresses) {
    Rig r;
    r.k.hasDm = false;
    ASSERT_TRUE(r.start());
    EXPECT_TRUE(r.k.swapped);
    EXPECT_TRUE(r.says("state=memory") && r.says("backing=0"));
}

TEST(SwapStackStart, AKernelWithoutZramSaysSoAndTheEndIsNoFailure) {
    Rig r;
    r.k.hasZram = r.k.hasDm = false;
    EXPECT_FALSE(r.start());
    EXPECT_NE(r.line.find("error state=off"), std::string::npos);
    EXPECT_NE(r.line.find("no compressed memory (zram)"), std::string::npos);
    EXPECT_TRUE(r.run([](SwapStack& s) { return s.off(); })) << r.line;   // rcK runs it all the same
}

TEST(SwapStackStart, OlderKernelsKeepTheirAlgorithmAndTheirWayOfWriting) {
    Rig r;
    r.k.knowsLz4 = r.k.hasCompressedWriteback = false;
    ASSERT_TRUE(r.start());
    EXPECT_TRUE(r.k.swapped && !r.k.backing.empty());
}

TEST(SwapStackStart, ASecondStartChangesNothing) {
    Rig r;
    ASSERT_TRUE(r.start());
    const size_t n = r.k.log.size();
    ASSERT_TRUE(r.start());
    EXPECT_EQ(r.k.log.size(), n);
}

TEST(SwapStackPlace, TheFolderIsCoveredAndNoFileMade) {
    Rig r;
    ASSERT_TRUE(r.start());
    ASSERT_TRUE(r.place());
    EXPECT_TRUE(r.k.folder && r.k.hidden && r.k.covered_);
    EXPECT_EQ(r.k.file, -1);
}

TEST(SwapStackPlace, AFileAPowerCutLeftIsDeleted) {
    Rig r;
    ASSERT_TRUE(r.start());
    r.k.folder = true;
    r.k.file = 512 * kM;
    ASSERT_TRUE(r.place());
    EXPECT_EQ(r.k.file, -1);
}

TEST(SwapStackPlace, OnlyExfat) {
    Rig r;
    ASSERT_TRUE(r.start());
    r.k.exfat = false;
    EXPECT_FALSE(r.place());
    EXPECT_NE(r.line.find("is not exFAT"), std::string::npos);
    EXPECT_FALSE(r.k.folder);
}

TEST(SwapStackPlace, AReadOnlyDriveStaysAsItIs) {
    Rig r;
    ASSERT_TRUE(r.start());
    r.k.readOnly = true;
    EXPECT_FALSE(r.place());
    EXPECT_TRUE(r.k.swapped);   // compressed memory goes on
}

TEST(SwapStackWrite, TheFileStartsWithTheFirstWriteAndGrowsWithIt) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.freedPerPage = 2048;
    r.k.touchPages(400000, 20000);   // 1.5 GB, old
    ASSERT_TRUE(r.write());
    // It stops at one and a half times the mark, 384 MB.
    EXPECT_GE(static_cast<int64_t>(r.k.onCard()) * 2048, 384 * kM);
    EXPECT_LE(static_cast<int64_t>(r.k.onCard()) * 2048, 384 * kM + 4 * kM);
    EXPECT_GE(r.k.file, static_cast<int64_t>(r.k.onCard()) * 4096);
    EXPECT_LE(r.k.file, static_cast<int64_t>(r.k.onCard()) * 4096 + 2 * 128 * kM);
    EXPECT_EQ(r.k.file, r.k.roomBytes());
    EXPECT_TRUE(r.says("state=card"));
    EXPECT_EQ(r.brokenText(), "");
    // The order of growing: the file, the loop device, then the room.
    EXPECT_LT(r.find("reserve"), r.find("loop"));
    EXPECT_LT(r.find("loop"), r.find("linear 7:6 0"));
}

TEST(SwapStackWrite, TheOldestPagesGoFirst) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 200 * kM;
    r.k.touchPages(200000, 700);       // eleven minutes
    r.k.touchPages(100000, 20000);     // over five hours
    ASSERT_TRUE(r.write());
    size_t young = 0;
    for (size_t i = 0; i < 200000; ++i) young += r.k.pages[i].block >= 0;
    EXPECT_EQ(young, size_t(0));
    EXPECT_GT(r.k.onCard(), size_t(90000));
}

TEST(SwapStackWrite, WhatWasUsedInTheLastTenMinutesStaysInMemory) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 200 * kM;
    r.k.touchPages(200000, 300);
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.onCard(), size_t(0));
    EXPECT_EQ(r.k.file, -1);   // nor is a file made for nothing
    EXPECT_EQ(r.find("reserve"), -1);
    EXPECT_NE(r.line.find("no page is old enough"), std::string::npos);
}

TEST(SwapStackWrite, WhenItPressesAnyPageGoes) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 20 * kM;
    r.k.touchPages(200000, 1);
    ASSERT_TRUE(r.write());
    EXPECT_GT(r.k.onCard(), size_t(0));
    EXPECT_GE(r.find("page_indexes=0-4095"), 0);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackWrite, AnOlderKernelWithoutRangesStopsInstead) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.knowsRanges = false;
    r.k.available = 20 * kM;
    r.k.touchPages(200000, 1);
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.onCard(), size_t(0));
    EXPECT_EQ(r.k.file, -1);   // and made no file to find that out
}

TEST(SwapStackWrite, AnOlderKernelWithoutTimesMarksAllAndWaits) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.knowsAges = false;
    r.k.available = 200 * kM;
    r.k.touchPages(200000, 1);
    const int64_t before = r.k.clock;
    ASSERT_TRUE(r.write());
    EXPECT_GT(r.k.onCard(), size_t(0));
    EXPECT_GE(r.k.clock - before, 30000);
}

TEST(SwapStackWrite, LittleHeldCompressedIsNotWorthIt) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 200 * kM;
    r.k.touchPages(1000, 20000);
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.onCard(), size_t(0));
}

TEST(SwapStackWrite, NeverMoreThanTheMemory) {
    Rig r;
    r.k.memTotal = kG;
    r.k.available = 10 * kM;
    r.k.freedPerPage = 0;   // writing never helps: it goes on to the end
    ASSERT_TRUE(r.start() && r.place());
    r.k.touchPages(static_cast<size_t>(kG / 4096), 20000);
    SwapStack s(r.k);
    WriteOrder o = Rig::order();
    o.budget = o.urgent = 100 * kG;
    o.maxMs = 1000000000;
    ASSERT_TRUE(s.writeOld(o));
    EXPECT_EQ(r.k.file, kG);
    EXPECT_EQ(static_cast<int64_t>(r.k.onCard()) * 4096, kG);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackWrite, AKernelThatLeavesOutBlockZero) {
    Rig r;
    r.k.reservesBlock0 = true;
    r.k.available = 0;
    ASSERT_TRUE(r.start() && r.place());
    r.k.touchPages(300000, 20000);
    ASSERT_TRUE(r.write());
    EXPECT_GT(r.k.onCard(), size_t(0));
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackWrite, TheReserveOfTheDriveIsNeverTouched) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.drive = Space{100 * kG, 5 * kG + 100 * kM};   // 5 % is 5 GB
    r.k.available = 0;
    r.k.freedPerPage = 10;
    r.k.touchPages(400000, 20000);
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.file, 100 * kM);
    EXPECT_NE(r.line.find("why=the games drive has no more to give"), std::string::npos);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackWrite, ADriveThatIsNearlyFullGetsNoFile) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.drive = Space{10 * kG, kG - 1};
    r.k.available = 0;
    r.k.touchPages(100000, 20000);
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.file, -1);
}

TEST(SwapStackWrite, TheHoursBudgetEndsIt) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 100 * kM;
    r.k.touchPages(200000, 20000);
    SwapStack s(r.k);
    WriteOrder o = Rig::order();
    o.budget = 10 * kM;
    ASSERT_TRUE(s.writeOld(o));
    EXPECT_EQ(static_cast<int64_t>(r.k.onCard()) * 4096, 10 * kM);
    EXPECT_NE(s.result(true).find("wrote=10485760"), std::string::npos);
}

TEST(SwapStackWrite, ItEndsAfterAMinuteForTheNextLook) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 200 * kM;
    r.k.freedPerPage = 1500;
    r.k.touchPages(200000, 20000);
    WriteOrder o = Rig::order();
    o.maxMs = WriteOrder().maxMs;
    const int64_t before = r.k.clock;
    SwapStack s(r.k);
    ASSERT_TRUE(s.writeOld(o));
    EXPECT_GE(r.k.clock - before, 60000);
    EXPECT_LE(r.k.clock - before, 62000);
}

TEST(SwapStackWrite, ASignalEndsItAfterTheStep) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.touchPages(200000, 20000);
    r.k.stopAfterWrites = 2;
    ASSERT_TRUE(r.write());
    EXPECT_EQ(r.k.onCard(), size_t(2048));
}

TEST(SwapStackWrite, NoFileWhileSomethingCanReachTheFolder) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.touchPages(200000, 20000);
    r.k.uncoveredBy = "process 77 has /storage/GAMES without its cover";
    EXPECT_FALSE(r.write());
    EXPECT_NE(r.line.find("process 77"), std::string::npos);
    EXPECT_EQ(r.k.file, -1);
}

TEST(SwapStackWrite, WithoutADriveThereIsNothingToDo) {
    Rig r;
    ASSERT_TRUE(r.start());
    r.k.available = 0;
    EXPECT_FALSE(r.write());
    EXPECT_NE(r.line.find("no games drive"), std::string::npos);
}

TEST(SwapStackWrite, ACardThatFailsIsSaidAndThePagesStay) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.touchPages(200000, 20000);
    r.k.cardFails = true;
    EXPECT_FALSE(r.write());
    EXPECT_NE(r.line.find("writing to the card"), std::string::npos);
    EXPECT_EQ(r.k.onCard(), size_t(0));
}

TEST(SwapStackWrite, AnInterruptedChangeOfTheRoomIsTriedAgain) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.touchPages(200000, 20000);
    r.k.failEintr = 3;
    EXPECT_TRUE(r.write());
    EXPECT_GT(r.k.onCard(), size_t(0));
}

TEST(SwapStackWrite, ARoomThatCannotChangeLeavesNoFile) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.available = 0;
    r.k.touchPages(200000, 20000);
    r.k.failEintr = 1000;
    EXPECT_FALSE(r.write());
    EXPECT_EQ(r.k.file, -1);
    EXPECT_FALSE(r.k.dm[kRoomName].hasWaiting);
    EXPECT_EQ(r.brokenText(), "");
}

// ---- Shrinking ----

namespace {
// 200 MB on the card.
void fill(Rig* r) {
    ASSERT_TRUE(r->start() && r->place());
    r->k.available = 0;
    r->k.freedPerPage = 5000;
    r->k.touchPages(80000, 20000);
    ASSERT_TRUE(r->write());
    ASSERT_GT(r->k.onCard(), size_t(50000));
}
}  // namespace

TEST(SwapStackTrim, WhatIsInUseStays) {
    Rig r;
    fill(&r);
    const int64_t was = r.k.file;
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.trim(true); }));
    EXPECT_LE(r.k.file, was);
    EXPECT_GE(r.k.file, static_cast<int64_t>(r.k.onCard()) * 4096);
    EXPECT_EQ(r.k.file, r.k.roomBytes());
    EXPECT_EQ(r.k.loopSize, r.k.file);
    EXPECT_EQ(r.brokenText(), "");
    EXPECT_NE(r.k.note.find("gave_back=1"), std::string::npos);
}

TEST(SwapStackTrim, AfterFreedPagesItIsCutOnlyToTheHighestBlockThatWasTaken) {
    Rig r;
    fill(&r);
    // The low blocks are free again; the high ones are still in use.
    r.k.bringBack(0, 40000);
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.trim(false); }));
    EXPECT_GE(r.k.file, (*r.k.blocks.rbegin() + 1) * 4096);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackTrim, WithNothingOnTheCardTheFileGoes) {
    Rig r;
    fill(&r);
    r.k.freePages(80000);
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.trim(false); }));
    EXPECT_EQ(r.k.file, -1);
    EXPECT_EQ(r.k.loopSize, -1);
    EXPECT_TRUE(r.k.swapped);
    EXPECT_TRUE(r.says("state=memory"));
    EXPECT_EQ(r.brokenText(), "");
    // And it can begin again.
    r.k.available = -r.k.written * r.k.freedPerPage;
    r.k.touchPages(80000, 20000);
    ASSERT_TRUE(r.write());
    EXPECT_GT(r.k.file, 0);
}

TEST(SwapStackTrim, WithoutTheNoteNothingIsCutBlindly) {
    Rig r;
    fill(&r);
    r.k.bringBack(0, 50000);
    const int64_t was = r.k.file;
    r.k.note = "drive=/storage/GAMES\n";   // no peak
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.trim(false); }));
    EXPECT_EQ(r.k.file, was);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackFold, EverythingComesBackAndTheKeyIsNew) {
    Rig r;
    fill(&r);
    r.k.log.clear();
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.fold(); }));
    EXPECT_EQ(r.k.file, -1);
    EXPECT_TRUE(r.k.swapped);
    EXPECT_GE(r.find("key thimsy-swap:pages"), 0);
    EXPECT_LT(r.find("swapoff"), r.find("no file"));
    EXPECT_NE(r.k.note.find("drive=/storage/GAMES\n"), std::string::npos);   // the place stays
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackFold, WhenItDoesNotFitEverythingStays) {
    Rig r;
    fill(&r);
    r.k.swapOffFails = true;
    const size_t on = r.k.onCard();
    EXPECT_FALSE(r.run([](SwapStack& s) { return s.fold(); }));
    EXPECT_TRUE(r.k.swapped);
    EXPECT_EQ(r.k.onCard(), on);
    EXPECT_GT(r.k.file, 0);
    EXPECT_GE(r.find("oom_score_adj -1000"), 0);
}

TEST(SwapStackRelease, TheDriveIsLetGoAndCompressedMemoryStays) {
    Rig r;
    fill(&r);
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.release(); }));
    EXPECT_TRUE(r.k.swapped);
    EXPECT_FALSE(r.k.covered_ || r.k.folder);
    EXPECT_EQ(r.k.file, -1);
    EXPECT_EQ(r.k.loopSize, -1);
    EXPECT_NE(r.k.note.find("drive=\n"), std::string::npos);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackRelease, WithoutAFileNoSwapoffIsNeeded) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.release(); }));
    EXPECT_EQ(r.find("swapoff"), -1);
    EXPECT_FALSE(r.k.covered_ || r.k.folder);
}

TEST(SwapStackOff, NothingIsLeft) {
    Rig r;
    fill(&r);
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.off(); }));
    EXPECT_FALSE(r.k.swapped || r.k.covered_ || r.k.folder);
    EXPECT_TRUE(r.k.dm.empty());
    EXPECT_EQ(r.k.file, -1);
    EXPECT_EQ(r.k.loopSize, -1);
    EXPECT_EQ(r.k.disksize, 0);
    EXPECT_TRUE(r.says("state=off"));
    EXPECT_EQ(r.brokenText(), "");
    EXPECT_TRUE(r.run([](SwapStack& s) { return s.off(); }));   // again: nothing to do
}

TEST(SwapStackOff, ASwapoffThatFailsLeavesTheFileWhereItIs) {
    Rig r;
    fill(&r);
    r.k.swapOffFails = true;
    EXPECT_FALSE(r.run([](SwapStack& s) { return s.off(); }));
    EXPECT_GT(r.k.file, 0);
    EXPECT_TRUE(r.k.covered_);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackOff, AZramThatStaysHeldIsSaid) {
    Rig r;
    fill(&r);
    r.k.busy = true;
    EXPECT_FALSE(r.run([](SwapStack& s) { return s.off(); }));
    EXPECT_NE(r.line.find("resetting zram"), std::string::npos);
    EXPECT_GE(r.k.clock, 2000);   // it tried for a while
}

// CU-SHUTDOWN-10: an area in memory alone is left to the reset; the drive is let go all the same.
namespace {
bool off(Rig* r) {
    r->k.log.clear();
    return r->run([](SwapStack& s) { return s.off(); });
}
bool tookDown(const Rig& r) { return r.find("swapoff") >= 0 && r.find("reset") >= 0 && r.k.dm.empty(); }
bool leftAlone(const Rig& r) {
    return r.find("swapoff") < 0 && r.find("reset") < 0 && r.find("remove ") < 0 && r.k.swapped;
}
}  // namespace

TEST(SwapStackOff, AnAreaInMemoryAloneIsLeftToTheReset) {
    Rig r;
    ASSERT_TRUE(r.start());
    r.k.touchPages(5000, 0);
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(leftAlone(r));
    EXPECT_TRUE(r.k.log.empty());   // not one change
    EXPECT_TRUE(r.says("state=memory"));
}

TEST(SwapStackOff, ACoverWithoutAFileGoesAndNothingElse) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(leftAlone(r));
    EXPECT_FALSE(r.k.covered_ || r.k.folder);
    EXPECT_NE(r.k.note.find("drive=\n"), std::string::npos);
    EXPECT_EQ(r.brokenText(), "");
    EXPECT_TRUE(off(&r));   // again: nothing to do
}

TEST(SwapStackOff, AFileThatWasLeftGoesBeforeItsCover) {
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.file = 64 * kM;
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(leftAlone(r));
    EXPECT_EQ(r.k.file, -1);
    EXPECT_FALSE(r.k.covered_ || r.k.folder);
    EXPECT_EQ(r.brokenText(), "");
}

TEST(SwapStackOff, AnEmptiedFileThatWentLeavesTheShortWay) {
    Rig r;
    fill(&r);
    r.k.freePages(r.k.pages.size());
    ASSERT_TRUE(r.run([](SwapStack& s) { return s.trim(false); }));
    ASSERT_EQ(r.k.file, -1);
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(leftAlone(r));
    EXPECT_FALSE(r.k.covered_ || r.k.folder);
}

TEST(SwapStackOff, AFileInUseTakesTheFullWay) {
    for (const bool empty : {false, true}) {
        SCOPED_TRACE(empty);
        Rig r;
        fill(&r);
        if (empty) r.k.freePages(r.k.pages.size());   // no page in it, but the room still holds it
        ASSERT_TRUE(off(&r)) << r.line;
        EXPECT_TRUE(tookDown(r));
        EXPECT_EQ(r.k.file, -1);
        EXPECT_EQ(r.k.loopSize, -1);
        EXPECT_EQ(r.brokenText(), "");
    }
}

TEST(SwapStackOff, AWaitingTableTakesTheFullWay) {   // it holds the loop device, and that the file
    Rig r;
    ASSERT_TRUE(r.start() && r.place());
    r.k.file = r.k.loopSize = 64 * kM;
    r.k.dm[kRoomName].waiting = {{0, 64 * kM / 512, "linear", "7:6 0"}};
    r.k.dm[kRoomName].hasWaiting = true;
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(tookDown(r));
    EXPECT_EQ(r.k.loopSize, -1);
    EXPECT_EQ(r.k.file, -1);
}

TEST(SwapStackOff, WhatCannotBeReadTakesTheFullWay) {
    Rig unreadable;   // the room's table
    ASSERT_TRUE(unreadable.start());
    unreadable.k.dmError = EIO;
    ASSERT_TRUE(off(&unreadable)) << unreadable.line;
    EXPECT_TRUE(tookDown(unreadable));

    Rig missing;      // no answer from device mapper at all, while zram has something behind it
    ASSERT_TRUE(missing.start());
    missing.k.dmError = ENXIO;
    ASSERT_TRUE(off(&missing)) << missing.line;
    EXPECT_TRUE(tookDown(missing));

    Rig noTable;      // a room without a live table
    ASSERT_TRUE(noTable.start());
    noTable.k.dm[kRoomName].hasLive = false;
    ASSERT_TRUE(off(&noTable)) << noTable.line;
    EXPECT_TRUE(tookDown(noTable));
}

TEST(SwapStackOff, CompressedMemoryWithoutEncryptionHasNoFile) {
    Rig r;
    r.k.dmCryptWorks = false;
    ASSERT_TRUE(r.start());
    ASSERT_TRUE(r.k.dm.empty());
    ASSERT_TRUE(off(&r)) << r.line;
    EXPECT_TRUE(leftAlone(r));
}

// ---- Ended at any moment ----

namespace {

// Runs `f` again and again, ended after 0, 1, 2... changing calls, each time from the state `setup`
// makes; then what a session does next must work and nothing may have been broken.
void killEverywhere(const std::function<void(Rig*)>& setup, const std::function<bool(SwapStack&)>& f) {
    int calls = 0;
    for (;; ++calls) {
        ASSERT_LT(calls, 500);
        Rig r;
        setup(&r);
        r.k.killAfter = calls;
        bool killed = false;
        {
            SwapStack s(r.k);
            try {
                f(s);
            } catch (const Killed&) {
                killed = true;
            }
        }
        r.k.programEnds();
        SCOPED_TRACE("ended after " + std::to_string(calls) + " calls");
        // Whatever is on the card can still be read.
        r.k.check();
        EXPECT_EQ(r.brokenText(), "");
        ASSERT_TRUE(r.start()) << r.line;
        ASSERT_TRUE(r.place()) << r.line;
        EXPECT_TRUE(r.k.swapped);
        r.k.available = -r.k.written * r.k.freedPerPage;
        r.k.touchPages(5000, 20000);
        EXPECT_TRUE(r.write()) << r.line;
        ASSERT_TRUE(r.run([](SwapStack& s) { return s.off(); })) << r.line;
        EXPECT_TRUE(r.k.dm.empty());
        EXPECT_EQ(r.k.file, -1);
        EXPECT_EQ(r.k.loopSize, -1);
        EXPECT_EQ(r.brokenText(), "");
        if (!killed) break;
    }
    EXPECT_GT(calls, 3);
}

// A small device, so there are few steps: the file is made and grows once.
void placed(Rig* r) {
    r->k.memTotal = kG;
    ASSERT_TRUE(r->start() && r->place());
    r->k.available = 0;
    r->k.freedPerPage = 10240;
    r->k.touchPages(26000, 20000);
}
void filled(Rig* r) {
    placed(r);
    ASSERT_TRUE(r->write());
    ASSERT_GT(r->k.onCard(), size_t(19000));
}

}  // namespace

TEST(SwapStackKilled, WhileStarting) {
    killEverywhere([](Rig*) {}, [](SwapStack& s) { return s.start(); });
}
TEST(SwapStackKilled, WhilePlacing) {
    killEverywhere([](Rig* r) { ASSERT_TRUE(r->start()); }, [](SwapStack& s) { return s.place("/storage/GAMES"); });
}
TEST(SwapStackKilled, WhileWritingAndGrowing) {
    killEverywhere(placed, [](SwapStack& s) { return s.writeOld(Rig::order()); });
}
TEST(SwapStackKilled, WhileCutting) {
    killEverywhere(
        [](Rig* r) {
            filled(r);
            r->k.freePages(18000);
        },
        [](SwapStack& s) { return s.trim(true); });
}
TEST(SwapStackKilled, WhileTheEmptyFileGoes) {
    killEverywhere(
        [](Rig* r) {
            filled(r);
            r->k.freePages(26000);
        },
        [](SwapStack& s) { return s.trim(false); });
}
TEST(SwapStackKilled, WhileFolding) {
    killEverywhere([](Rig* r) { filled(r); }, [](SwapStack& s) { return s.fold(); });
}
TEST(SwapStackKilled, WhileLettingTheDriveGo) {
    killEverywhere([](Rig* r) { filled(r); }, [](SwapStack& s) { return s.release(); });
}
TEST(SwapStackKilled, WhileEnding) {
    killEverywhere([](Rig* r) { filled(r); }, [](SwapStack& s) { return s.off(); });
}
TEST(SwapStackKilled, WhileEndingWithoutAFile) {
    killEverywhere([](Rig* r) { ASSERT_TRUE(r->start() && r->place()); }, [](SwapStack& s) { return s.off(); });
}
