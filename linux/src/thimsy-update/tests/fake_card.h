// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A device to try an update on, in a temporary folder: a card image with the layout of
// IMPLEMENTATION.md E.6 in small (two boot halves, one system), a folder for the games drive, the
// /run, /sys and /proc files the updater reads, update files, and what boot.cmd does with the record
// (linux/tests/test_update_trial.py runs the real script by the same rule). Every system here knows
// which boot half it belongs to, so that "it starts" can be judged from the bytes on the card.
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Card.h"
#include "Disk.h"
#include "Folder.h"
#include "Gpt.h"
#include "Hash.h"
#include "Programs.h"
#include "Record.h"
#include "Starter.h"
#include "UpdateFile.h"
#include "Updater.h"
#include "gtest/gtest.h"

namespace fake {

using namespace thimsy::update;
using Bytes = std::vector<uint8_t>;

constexpr uint64_t kMiB = 1024 * 1024;
constexpr uint32_t kSs = 512;
// uboot 1 MiB and its spare from 8 MiB, two boot halves of 1 MiB from 10, root 1 MiB from 12, data,
// info and games behind it, 17 MiB in all.
constexpr uint64_t kHalfA = 10, kHalfB = 11, kRootMiB = 12, kDiskMiB = 17;

constexpr const char* kTypeReserved = "8DA63339-0007-60C0-C436-083AC8230908";
constexpr const char* kTypeRoot = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE";
constexpr const char* kTypeHome = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915";
constexpr const char* kTypeBasic = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";

inline uint64_t lba(uint64_t mib) { return mib * kMiB / kSs; }

inline void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

inline void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

inline void writeFile(const std::string& path, const void* data, size_t len) {
    mkdirs(path.substr(0, path.rfind('/')));
    FILE* f = fopen(path.c_str(), "we");
    ASSERT_TRUE(f != nullptr) << path;
    if (len) fwrite(data, 1, len, f);
    fclose(f);
}
inline void writeText(const std::string& path, const std::string& text) { writeFile(path, text.data(), text.size()); }

inline Bytes readFile(const std::string& path) {
    Bytes out;
    if (FILE* f = fopen(path.c_str(), "re")) {
        uint8_t buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
        fclose(f);
    }
    return out;
}

inline Bytes pattern(size_t len, uint32_t seed) {
    Bytes v(len);
    uint32_t x = 0x9e3779b9u * (seed + 1);
    for (size_t i = 0; i < len; i++) {
        x = x * 1664525u + 1013904223u;
        v[i] = (uint8_t)(x >> 24);
    }
    return v;
}

inline void put32(Bytes* b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) (*b)[at + (size_t)i] = (uint8_t)(v >> (8 * i));
}

// A ustar archive of (name, bytes) members, as tools/mkupdate.py writes one.
inline Bytes tarOf(const std::vector<std::pair<std::string, Bytes>>& members) {
    Bytes out;
    for (const auto& m : members) {
        uint8_t h[512] = {};
        snprintf((char*)h, 100, "%s", m.first.c_str());
        snprintf((char*)h + 100, 8, "%07o", 0644);
        snprintf((char*)h + 124, 12, "%011llo", (unsigned long long)m.second.size());
        memset(h + 148, ' ', 8);
        h[156] = '0';
        memcpy(h + 257, "ustar\0" "00", 8);
        unsigned sum = 0;
        for (uint8_t b : h) sum += b;
        snprintf((char*)h + 148, 8, "%06o", sum);
        h[155] = ' ';
        out.insert(out.end(), h, h + 512);
        out.insert(out.end(), m.second.begin(), m.second.end());
        out.resize((out.size() + 511) / 512 * 512, 0);
    }
    out.resize(out.size() + 1024, 0);
    return out;
}

inline std::string shaOf(const Bytes& b) { return sha256Hex(b.data(), b.size()); }

// One version of Thimsy: a system of whole blocks with an EROFS superblock that says how many, and the
// boot half that goes with it. Versions one behind the other share most blocks.
struct Prog {   // one of its programs on the games drive
    std::string id, folder;
    Bytes data;
    std::string group;
    std::string path() const { return folder + "/" + id + "-" + shaOf(data).substr(0, 12) + ".img"; }
};

struct Version {
    std::string name;
    Bytes boot, root;
    std::vector<Prog> programs;   // none: a system without the list
};

// The list as the build writes it (linux/docs/programs.md, 1.3).
inline std::string listOf(const std::vector<Prog>& programs) {
    std::string s = "{\n  \"format\": 1,\n  \"programs\": [";
    for (size_t i = 0; i < programs.size(); i++) {
        const Prog& p = programs[i];
        const std::string path = p.path();
        s += std::string(i ? "," : "") + "\n    {\"id\": \"" + p.id + "\", \"kind\": \"program\", \"group\": \"" +
             (p.group.empty() ? p.id : p.group) + "\", \"folder\": \"" + p.folder + "\", \"file\": \"" +
             path.substr(path.rfind('/') + 1) + "\", \"size\": " + std::to_string(p.data.size()) + ", \"sha256\": \"" +
             shaOf(p.data) + "\"}";
    }
    return s + "\n  ]\n}\n";
}

inline Version makeVersion(const std::string& name, uint32_t seed, uint32_t blocks, bool ownBoot = true) {
    Version v;
    v.name = name;
    for (uint32_t b = 0; b < blocks; b++) {
        const Bytes p = pattern(kBlockBytes, b % 4 == 0 ? 1000 * seed + b : b);   // a quarter is this version's
        v.root.insert(v.root.end(), p.begin(), p.end());
    }
    put32(&v.root, 1024, 0xe0f5e1e2u);
    v.root[1024 + 12] = 12;
    put32(&v.root, 1024 + 36, blocks);
    v.boot = pattern(24 * 512, ownBoot ? 7000 + seed : 7000);
    memcpy(v.boot.data(), "THIMSFIT", 8);
    put32(&v.boot, 8, 16);    // the FIT: 16 sectors from sector 8 of the half
    put32(&v.boot, 12, 8);
    return v;
}

struct FileOf {   // what an update file is made of; a test changes a part of it
    std::string kind = "whole", layout = "rk3566-1", device = "anbernic-rg-arc-d", extra;
    Bytes map, blocks, boot;
    bool withBoot = true;
    std::string list;                                  // programs.json
    std::vector<std::pair<std::string, Bytes>> programs;   // its files, by their path below Linux/opt
};

inline FileOf wholeOf(const Version& v) {
    FileOf f;
    f.map = encodeMap(BlockMap{Run{0, blocksOf(v.root.size()), true}});
    f.blocks = v.root;
    f.boot = v.boot;
    if (!v.programs.empty()) f.list = listOf(v.programs);
    for (const Prog& p : v.programs) f.programs.push_back({p.path(), p.data});
    return f;
}

inline FileOf stepOf(const Version& from, const Version& to) {
    FileOf f;
    f.kind = "step";
    f.boot = to.boot;
    f.withBoot = from.boot != to.boot;
    BlockMap m;
    uint32_t own = 0;
    for (uint32_t b = 0; b < blocksOf(to.root.size()); b++) {
        const size_t at = (size_t)b * kBlockBytes;
        const bool same = at < from.root.size() && memcmp(&from.root[at], &to.root[at], kBlockBytes) == 0;
        if (!same) f.blocks.insert(f.blocks.end(), &to.root[at], &to.root[at] + kBlockBytes);
        m.push_back(same ? Run{b, 1, false} : Run{own++, 1, true});
    }
    f.map = encodeMap(m);
    f.extra = "from.version=" + from.name + "\nfrom.root.size=" + std::to_string(from.root.size()) +
              "\nfrom.root.sha256=" + shaOf(from.root) + "\n";
    if (!to.programs.empty()) f.list = listOf(to.programs);
    for (const Prog& p : to.programs) {
        bool had = false;
        for (const Prog& q : from.programs) had = had || q.path() == p.path();
        if (!had) f.programs.push_back({p.path(), p.data});
    }
    return f;
}

inline Bytes updateBytes(const FileOf& f, const Version& to) {
    const Bytes list(f.list.begin(), f.list.end());
    std::string m = "# test\nformat=2\nkind=" + f.kind + "\nlayout=" + f.layout + "\ndevice=" + f.device +
                    "\nfamily=rk3566\nversion=" + to.name + "\nsignature=none\n" + f.extra +
                    "root.size=" + std::to_string(to.root.size()) + "\nroot.sha256=" + shaOf(to.root) +
                    "\nroot.map.sha256=" + shaOf(f.map) + "\nroot.blocks.sha256=" + shaOf(f.blocks) +
                    "\nboot.size=" + std::to_string(f.boot.size()) + "\nboot.sha256=" + shaOf(f.boot) + "\n";
    if (!list.empty()) m += "needs=programs\nprograms.size=" + std::to_string(list.size()) + "\nprograms.sha256=" + shaOf(list) + "\n";
    std::vector<std::pair<std::string, Bytes>> members = {{"manifest", Bytes(m.begin(), m.end())}};
    if (!list.empty()) members.push_back({"programs.json", list});
    members.push_back({"root.map", f.map});
    if (f.withBoot) members.push_back({"boot.img", f.boot});
    members.push_back({"root.blocks", f.blocks});
    for (const auto& p : f.programs) members.push_back({"programs/" + p.first, p.second});
    return tarOf(members);
}

// What a start is, by boot.cmd's rule.
enum class Boot { Normal, Trial, Start };

class Device {
 public:
    explicit Device(const Version& installed) {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-update-test-XXXXXX";
        if (!mkdtemp(&tmpl[0])) abort();
        root = tmpl;
        disk = root + "/dev/mmcblk1";
        games = root + "/storage/THIMSY";
        mkdirs(root + "/dev");
        mkdirs(games);
        writeText(root + "/run/thimsy/bootdisk", "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\nDATA_PART=mmcblk1p4\nBOOT_HOW=partuuid\nBOOT_EMMC=0\n");
        writeText(root + "/sys/class/block/mmcblk1p3/start", std::to_string(lba(kRootMiB)) + "\n");
        writeText(root + "/sys/class/block/mmcblk1p6/dev", "179:6\n");
        mountGames(true);
        writeText(root + "/usr/share/thimsy/card-layout", "layout=rk3566-1\n");
        opt.root = root;
        opt.device = "anbernic-rg-arc-d";
        opt.family = "rk3566";
        opt.version = installed.name;
        opt.language = "de-DE";
        makeCard(installed);
        runningList(installed);
        for (const Prog& p : installed.programs) writeFile(program(p), p.data.data(), p.data.size());
        booted(Boot::Normal);
    }
    ~Device() { removeTree(root); }

    // The games drive is mounted when the session has checked it, often only after the menu shows.
    void mountGames(bool on) {
        writeText(root + "/proc/self/mountinfo", std::string("30 1 179:3 / / ro - erofs /dev/root ro\n") +
                                                     (on ? "31 1 179:6 / /storage/THIMSY rw,nosuid shared:3 - exfat /dev/mmcblk1p6 rw\n" : ""));
    }

    // The card as the image leaves it, on a larger card: the backup table where the image ends, not at the
    // card's end, the image's own GUIDs (version 5), info still a drive, and no games entry.
    void asWritten() {
        Disk d;
        Gpt g = table();
        std::string err;
        g.entry(5) = entry("info", kTypeBasic, 14, 1);
        g.entry(6) = GptEntry();
        for (size_t n = 1; n <= 5; n++) g.entry(n).unique[7] = 0x50, g.entry(n).unique[8] = 0x80;
        const Bytes none(33 * 512, 0);
        ASSERT_TRUE(d.open(disk, true, &err) && g.save(d, &err) &&
                    d.write(kDiskMiB * kMiB - none.size(), none.data(), none.size(), &err)) << err;
    }

    void makeCard(const Version& v) {
        writeFile(disk, "", 0);
        ASSERT_EQ(0, truncate(disk.c_str(), (off_t)(kDiskMiB * kMiB)));
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk, true, &err) && d.write(kHalfA * kMiB, v.boot.data(), v.boot.size(), &err) &&
                    d.write(kRootMiB * kMiB, v.root.data(), v.root.size(), &err)) << err;
        Gpt g;
        g.makeNew(kDiskMiB * kMiB / kSs, kSs, Guid{0x42});
        g.entry(1) = entry("uboot", kTypeReserved, 8, 1);
        g.entry(2) = entry("boot", kTypeReserved, kHalfA, 1);
        g.entry(3) = entry("root", kTypeRoot, kRootMiB, 1);
        g.entry(4) = entry("data", kTypeHome, 13, 1);
        g.entry(5) = entry("info", kTypeReserved, 14, 1);
        g.entry(6) = entry("games", kTypeBasic, 15, 1);
        ASSERT_TRUE(g.save(d, &err)) << err;
        ASSERT_TRUE(writeRecords(d, Record(), &err)) << err;
    }

    static GptEntry entry(const char* name, const char* type, uint64_t firstMiB, uint64_t mib) {
        GptEntry e;
        e.name = name;
        guidFromText(type, &e.type);
        for (size_t i = 0; i < 16; i++) e.unique[i] = (uint8_t)(firstMiB * 16 + i + 1);
        e.firstLba = lba(firstMiB);
        e.lastLba = lba(firstMiB + mib) - 1;
        return e;
    }

    std::string put(const FileOf& f, const Version& to, const std::string& name = "u") {
        const Bytes b = updateBytes(f, to);
        const std::string path = games + "/" + name + ".update.tar";
        writeFile(path, b.data(), b.size());
        return path;
    }

    // The list of the system that runs, in its /usr.
    void runningList(const Version& v) {
        const std::string path = root + kProgramList;
        if (v.programs.empty()) unlink(path.c_str());
        else writeText(path, listOf(v.programs));
    }
    std::string program(const Prog& p) const { return games + "/" + kProgramsFolder + "/" + p.path(); }
    bool hasProgram(const Prog& p) const { return readFile(program(p)) == p.data; }
    // Every file below Linux/opt.
    std::set<std::string> programFiles() const {
        std::set<std::string> out;
        const std::string opt = games + "/" + kProgramsFolder;
        filesBelow(opt, "", &out);
        return out;
    }
    static void filesBelow(const std::string& top, const std::string& sub, std::set<std::string>* out) {
        DIR* d = opendir((top + "/" + sub).c_str());
        if (!d) return;
        while (const struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            const std::string path = sub.empty() ? n : sub + "/" + n;
            struct stat st;
            if (lstat((top + "/" + path).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) filesBelow(top, path, out);
            else out->insert(path);
        }
        closedir(d);
    }

    // The files a running system of this start has: its command line and a boot id of its own.
    void booted(Boot kind) {
        writeText(root + "/proc/cmdline", std::string("console=ttyS2 root=PARTUUID=x thimsy.loader=1") +
                                              (kind == Boot::Trial ? " thimsy.slot=next" : "") + "\n");
        writeText(root + "/proc/sys/kernel/random/boot_id", "boot-" + std::to_string(++starts) + "\n");
    }

    // boot.cmd's rule. Its two writes are the card's, so a power cut can come between them too.
    Boot loader() {
        Disk d;
        Gpt g;
        std::string err;
        EXPECT_TRUE(d.open(disk, true, &err) && g.load(d, &err)) << err;
        RecordPair p;
        EXPECT_TRUE(readRecords(d, &p, &err)) << err;
        Record r = p.value;
        uint32_t go = r.go;
        if (go == 1 && !hasBootNext(g)) go = 0;
        if (go != 0 && r.tries == 0) {
            go = r.otherwise;
        } else if (go != 0) {
            r.tries--;
            const Bytes b = r.encode();
            const uint64_t mine = p.goodA ? kRecordOffsetA : kRecordOffsetB, other = p.goodA ? kRecordOffsetB : kRecordOffsetA;
            EXPECT_TRUE(d.write(other, b.data(), b.size(), &err) && d.flush(&err)) << err;
            EXPECT_TRUE(d.write(mine, b.data(), b.size(), &err) && d.flush(&err)) << err;
        }
        return go == 0 ? Boot::Normal : go == 1 ? Boot::Trial : Boot::Start;
    }

    StartOptions startOptions() const {
        StartOptions s;
        s.disk = disk;
        s.games = games;
        s.device = opt.device;
        s.layout = "rk3566-1";
        return s;
    }

    Gpt table() const {
        Disk d;
        Gpt g;
        std::string err;
        EXPECT_TRUE(d.open(disk, false, &err) && g.load(d, &err)) << err;
        return g;
    }
    RecordPair records() const {
        Disk d;
        RecordPair p;
        std::string err;
        EXPECT_TRUE(d.open(disk, false, &err) && readRecords(d, &p, &err)) << err;
        return p;
    }
    bool cardHas(uint64_t mib, const Bytes& want) const {
        Disk d;
        Bytes have(want.size());
        return d.open(disk, false, nullptr) && d.read(mib * kMiB, have.data(), have.size(), nullptr) && have == want;
    }
    // The version that a start of this kind runs, whole and with its own kernel; -1 when it would not run.
    int runs(Boot kind, const std::vector<const Version*>& versions) const {
        const Gpt g = table();
        const uint64_t half = g.entry(kind == Boot::Trial ? kBootNextEntry : kBootEntry).firstLba * kSs / kMiB;
        for (size_t i = 0; i < versions.size(); i++) {
            if (cardHas(half, versions[i]->boot) && cardHas(kRootMiB, versions[i]->root)) return (int)i;
        }
        return -1;
    }
    std::string left(const std::string& name) const { return games + "/" + kUpdateFolder + "/" + name; }
    bool there(const std::string& name) const { return access(left(name).c_str(), F_OK) == 0; }
    // No update is under way, and nothing of one is left.
    bool clean() const {
        const RecordPair p = records();
        const Gpt g = table();
        Disk d;
        return p.same && p.value.encode() == Record().encode() && !hasBootNext(g) && !g.fromBackup() &&
               d.open(disk, false, nullptr) && g.otherCopySame(d) && !there(kBackupName) && !there(kNewName) &&
               !there(kFoldersName);
    }

    std::string root, disk, games;
    Options opt;
    int starts = 0;
};

}  // namespace fake
