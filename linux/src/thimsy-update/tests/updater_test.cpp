// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-update on image files in a temporary directory: a fake card with the A/B layout (a GPT the
// test writes, tiny regions from 8 MiB), update files the test packs as ustar archives, and the
// /run, /sys and /proc files the updater reads under a fake root. Covers the checksums, the record
// (with the check word boot.cmd computes), the GPT's two copies, the manifest's refusals, apply,
// U-Boot unchanged or new, commit on a trial boot, settle after three failed boots, and A/B
// alternation over two updates. Two tests hold it to the programs it shares a format with: the boot
// script (fixtures/trial.txt) and tools/mkupdate.py, which it runs.
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "Disk.h"
#include "Gpt.h"
#include "Hash.h"
#include "Record.h"
#include "UpdateFile.h"
#include "Updater.h"
#include "gtest/gtest.h"

using namespace thimsy::update;

namespace {

constexpr uint64_t kMiB = 1024 * 1024;
constexpr uint32_t kSs = 512;
// The fake card: uboot 1 MiB, boot 1 MiB, root 2 MiB, each with its spare from 8 MiB, data and
// info behind them, 20 MiB in all.
constexpr uint64_t kUbootMiB = 1, kBootMiB = 1, kRootMiB = 2;
constexpr uint64_t kDiskMiB = 20;

const char* const kTypeReserved = "8DA63339-0007-60C0-C436-083AC8230908";
const char* const kTypeRoot = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE";
const char* const kTypeHome = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915";
const char* const kTypeBasic = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";

uint64_t lba(uint64_t mib) { return mib * kMiB / kSs; }

void removeTree(const std::string& path) {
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

void mkdirs(const std::string& path) {
    std::string cur;
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            cur = path.substr(0, i);
            mkdir(cur.c_str(), 0755);
        }
    }
}

void writeText(const std::string& path, const std::string& text) {
    mkdirs(path.substr(0, path.rfind('/')));
    FILE* f = fopen(path.c_str(), "we");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// linux/src/thimsy-update (THIMSY_UPDATE_SRC, set by the Makefile and CTest).
std::string sourceDir() {
    const char* d = getenv("THIMSY_UPDATE_SRC");
    return d && *d ? d : ".";
}

std::vector<uint8_t> pattern(size_t len, uint8_t seed) {
    std::vector<uint8_t> v(len);
    uint32_t x = 0x9e3779b9u * (seed + 1);
    for (size_t i = 0; i < len; i++) {
        x = x * 1664525u + 1013904223u;
        v[i] = (uint8_t)(x >> 24);
    }
    return v;
}

GptEntry entry(const char* name, const char* type, uint64_t firstMiB, uint64_t mib, uint8_t uid) {
    GptEntry e;
    e.name = name;
    guidFromText(type, &e.type);
    for (size_t i = 0; i < 16; i++) e.unique[i] = (uint8_t)(uid * 16 + i + 1);
    e.firstLba = lba(firstMiB);
    e.lastLba = lba(firstMiB + mib) - 1;
    return e;
}

// Everything the table says about an entry.
std::string entryText(const GptEntry& e) {
    return e.name + " " + guidToText(e.type) + " " + guidToText(e.unique) + " " + std::to_string(e.firstLba) + "-" +
           std::to_string(e.lastLba) + " " + std::to_string(e.attributes);
}

// A ustar archive of (name, bytes) members, as tools/mkupdate.py writes one.
std::vector<uint8_t> tarOf(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& members) {
    std::vector<uint8_t> out;
    for (const auto& m : members) {
        uint8_t h[512] = {};
        snprintf((char*)h, 100, "%s", m.first.c_str());
        snprintf((char*)h + 100, 8, "%07o", 0644);
        snprintf((char*)h + 108, 8, "%07o", 0);
        snprintf((char*)h + 116, 8, "%07o", 0);
        snprintf((char*)h + 124, 12, "%011llo", (unsigned long long)m.second.size());
        snprintf((char*)h + 136, 12, "%011o", 0);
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

struct Images {
    std::vector<uint8_t> uboot, boot, root;
};

class UpdaterTest : public testing::Test {
 protected:
    void SetUp() override {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-update-test-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_TRUE(mkdtemp(buf.data()) != nullptr);
        root_ = buf.data();
        disk_ = root_ + "/dev/mmcblk1";
        mkdirs(root_ + "/dev");
        // The card as genimage writes it, with the installed system in the first halves.
        installed_.uboot = pattern(300 * 1024, 1);
        installed_.boot = pattern(700 * 1024, 2);
        installed_.root = pattern(1536 * 1024, 3);
        {
            const int fd = open(disk_.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            ASSERT_GE(fd, 0);
            ASSERT_EQ(0, ftruncate(fd, (off_t)(kDiskMiB * kMiB)));
            close(fd);
        }
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk_, true, &err)) << err;
        Gpt g;
        Guid diskGuid{};
        diskGuid[0] = 0x42;
        g.makeNew(kDiskMiB * kMiB / kSs, kSs, diskGuid);
        g.entry(1) = entry("uboot", kTypeReserved, 8, kUbootMiB, 1);
        g.entry(2) = entry("boot", kTypeReserved, 10, kBootMiB, 2);
        g.entry(3) = entry("root", kTypeRoot, 12, kRootMiB, 3);
        g.entry(4) = entry("data", kTypeHome, 16, 1, 4);
        g.entry(5) = entry("info", kTypeReserved, 17, 1, 5);
        g.entry(6) = entry("games", kTypeBasic, 18, 1, 6);
        ASSERT_TRUE(g.save(d, &err)) << err;
        ASSERT_TRUE(d.write(8 * kMiB, installed_.uboot.data(), installed_.uboot.size(), &err));
        ASSERT_TRUE(d.write(10 * kMiB, installed_.boot.data(), installed_.boot.size(), &err));
        ASSERT_TRUE(d.write(12 * kMiB, installed_.root.data(), installed_.root.size(), &err));
        bootFrom(lba(12), false);
        setBootId("11111111-2222-3333-4444-555555555555");
        opt_.root = root_;
        opt_.device = "anbernic-rg-arc-d";
        opt_.family = "rk3566";
        opt_.chunk = 64 * 1024;
        opt_.progress = [this](const std::string& s, int p) { states_.push_back(s + " " + std::to_string(p)); };
    }

    void TearDown() override { removeTree(root_); }

    // The running system: root at rootLba (sysfs's p3 start), a trial boot or not.
    void bootFrom(uint64_t rootLba, bool trial, const char* emmc = "0") {
        writeText(root_ + "/run/thimsy/bootdisk", std::string("BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\nDATA_PART=mmcblk1p4\n"
                                                              "BOOT_HOW=partuuid\nBOOT_EMMC=") + emmc + "\n");
        writeText(root_ + "/sys/class/block/mmcblk1p3/start", std::to_string(rootLba) + "\n");
        writeText(root_ + "/proc/cmdline", std::string("console=ttyS2 root=PARTUUID=x") + (trial ? " thimsy.slot=next" : "") + "\n");
    }
    void setBootId(const std::string& id) { writeText(root_ + "/proc/sys/kernel/random/boot_id", id + "\n"); }

    std::string manifest(const Images& im, bool withUboot, const std::string& device = "anbernic-rg-arc-d",
                         const std::string& rootSha = "") {
        std::string m = "# test\nformat=1\ndevice=" + device + "\nfamily=rk3566\nversion=0.2.0\nrelease=test 49\nsignature=none\n";
        if (withUboot) {
            m += "image.uboot.file=uboot.itb\nimage.uboot.size=" + std::to_string(im.uboot.size()) +
                 "\nimage.uboot.sha256=" + sha256Hex(im.uboot.data(), im.uboot.size()) + "\n";
        }
        m += "image.boot.file=boot.img\nimage.boot.size=" + std::to_string(im.boot.size()) +
             "\nimage.boot.sha256=" + sha256Hex(im.boot.data(), im.boot.size()) + "\n";
        m += "image.root.file=root.erofs\nimage.root.size=" + std::to_string(im.root.size()) + "\nimage.root.sha256=" +
             (rootSha.empty() ? sha256Hex(im.root.data(), im.root.size()) : rootSha) + "\n";
        return m;
    }

    std::string updateFile(const Images& im, bool withUboot, const std::string& manifestText) {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> members;
        members.push_back({"manifest", std::vector<uint8_t>(manifestText.begin(), manifestText.end())});
        if (withUboot) members.push_back({"uboot.itb", im.uboot});
        members.push_back({"boot.img", im.boot});
        members.push_back({"root.erofs", im.root});
        const std::vector<uint8_t> tar = tarOf(members);
        const std::string path = root_ + "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar";
        writeText(path, std::string(tar.begin(), tar.end()));
        return path;
    }

    Images newImages(uint8_t seed, bool sameUboot) {
        Images im;
        im.uboot = sameUboot ? installed_.uboot : pattern(400 * 1024, seed);
        im.boot = pattern(800 * 1024, seed + 1);
        im.root = pattern(1800 * 1024, seed + 2);
        return im;
    }

    Gpt table() {
        Disk d;
        std::string err;
        EXPECT_TRUE(d.open(disk_, false, &err)) << err;
        Gpt g;
        EXPECT_TRUE(g.load(d, &err)) << err;
        return g;
    }

    Record record() {
        Disk d;
        std::string err;
        EXPECT_TRUE(d.open(disk_, false, &err)) << err;
        std::vector<uint8_t> sec(kRecordBytes);
        EXPECT_TRUE(d.read(kRecordOffset, sec.data(), sec.size(), &err)) << err;
        Record r;
        if (!Record::decode(sec.data(), sec.size(), &r)) r = Record();
        return r;
    }

    std::string sectorHex(uint64_t sector) {
        Disk d;
        std::string err;
        EXPECT_TRUE(d.open(disk_, false, &err)) << err;
        std::vector<uint8_t> sec(kSs);
        EXPECT_TRUE(d.read(sector * kSs, sec.data(), sec.size(), &err)) << err;
        std::string out;
        for (uint8_t b : sec) {
            out.push_back("0123456789abcdef"[b >> 4]);
            out.push_back("0123456789abcdef"[b & 15]);
        }
        return out;
    }

    // Damages the table's first copy, as a write that a power cut tore.
    void tearPrimaryTable() {
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk_, true, &err)) << err;
        const uint8_t junk[4] = {1, 2, 3, 4};
        ASSERT_TRUE(d.write(kSs + 20, junk, sizeof junk, &err)) << err;
    }

    // What boot.cmd does on each boot of a trial: take a try, or mark it failed when none is left
    // (TheTrialIsTheOneTheBootScriptReads holds it to the script's own results).
    bool ubootBoot() {
        Disk d;
        std::string err;
        EXPECT_TRUE(d.open(disk_, true, &err)) << err;
        std::vector<uint8_t> sec(kRecordBytes);
        EXPECT_TRUE(d.read(kRecordOffset, sec.data(), sec.size(), &err));
        Record r;
        if (!Record::decode(sec.data(), sec.size(), &r) || r.state != RecordState::Trial) return false;
        if (r.tries == 0) {
            r.state = RecordState::Failed;
        } else {
            r.tries--;
        }
        const std::vector<uint8_t> out = r.encode();
        EXPECT_TRUE(d.write(kRecordOffset, out.data(), out.size(), &err));
        return r.state == RecordState::Trial;
    }

    // What D60firstboot's "sfdisk --part-type" does to an entry, while an update is at work.
    void retype(size_t number, const char* type) {
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk_, true, &err)) << err;
        Gpt g;
        ASSERT_TRUE(g.load(d, &err)) << err;
        ASSERT_TRUE(guidFromText(type, &g.entry(number).type));
        ASSERT_TRUE(g.save(d, &err)) << err;
    }

    std::string sha(uint64_t offset, size_t len) {
        Disk d;
        std::string err;
        EXPECT_TRUE(d.open(disk_, false, &err)) << err;
        std::vector<uint8_t> buf(len);
        EXPECT_TRUE(d.read(offset, buf.data(), len, &err)) << err;
        return sha256Hex(buf.data(), len);
    }

    std::string root_, disk_;
    Images installed_;
    Options opt_;
    std::vector<std::string> states_;
};

}  // namespace

TEST(Hash, KnownVectors) {
    EXPECT_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", sha256Hex("", 0));
    EXPECT_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", sha256Hex("abc", 3));
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", sha256Hex(two.data(), two.size()));
    // Fed in pieces, as apply does.
    Sha256 s;
    for (char c : two) s.update(&c, 1);
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", s.hex());
    EXPECT_EQ(0xcbf43926u, crc32("123456789", 9));
    EXPECT_TRUE(isSha256Hex(sha256Hex("x", 1)));
    EXPECT_FALSE(isSha256Hex("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
}

TEST(RecordTest, RoundTripAndTheBootScriptsCheckWord) {
    Record r;
    r.state = RecordState::Trial;
    r.tries = 3;
    r.flags = kFlagBoot | kFlagRoot;
    r.version = "0.2.0";
    r.bootId = "abc";
    std::vector<uint8_t> s = r.encode();
    ASSERT_EQ(kRecordBytes, s.size());
    // boot.cmd's words: magic, state at +8, tries at +12, check at +24 = state ^ tries ^ a5a5a5a5.
    EXPECT_EQ("THIMUPDT", std::string(s.begin(), s.begin() + 8));
    EXPECT_EQ(1u, (uint32_t)s[8]);
    EXPECT_EQ(3u, (uint32_t)s[12]);
    const uint32_t check = (uint32_t)s[24] | (uint32_t)s[25] << 8 | (uint32_t)s[26] << 16 | (uint32_t)s[27] << 24;
    EXPECT_EQ(0xa5a5a5a7u, check);
    Record back;
    ASSERT_TRUE(Record::decode(s.data(), s.size(), &back));
    EXPECT_EQ(RecordState::Trial, back.state);
    EXPECT_EQ(3u, back.tries);
    EXPECT_EQ("0.2.0", back.version);
    EXPECT_EQ("abc", back.bootId);
    // U-Boot changes tries without the check word: not a record.
    s[12] = 2;
    EXPECT_FALSE(Record::decode(s.data(), s.size(), &back));
    std::vector<uint8_t> zero(kRecordBytes, 0);
    EXPECT_FALSE(Record::decode(zero.data(), zero.size(), &back));
}

TEST(ManifestTest, Refusals) {
    Manifest m;
    std::string err;
    const std::string sha(64, 'a');
    const std::string good = "format=1\ndevice=d\nfamily=f\nversion=1\nimage.boot.file=boot.img\nimage.boot.size=5\n"
                             "image.boot.sha256=" + sha + "\nimage.root.file=root.erofs\nimage.root.size=9\nimage.root.sha256=" + sha + "\n";
    EXPECT_TRUE(parseManifest(good, &m, &err)) << err;
    EXPECT_EQ(2u, m.images.size());
    EXPECT_EQ("none", m.signature);
    EXPECT_TRUE(parseManifest(good + "future.key=1\n", &m, &err)) << "unknown keys are ignored";
    EXPECT_FALSE(parseManifest("format=2\n" + good.substr(9), &m, &err));
    EXPECT_FALSE(parseManifest(good.substr(0, good.find("image.root")), &m, &err)) << "no root";
    std::string badSha = good;
    badSha.replace(badSha.find(sha), 64, std::string(64, 'g'));
    EXPECT_FALSE(parseManifest(badSha, &m, &err));
    EXPECT_FALSE(parseManifest(good + "device=e\n", &m, &err)) << "a key twice";
}

TEST_F(UpdaterTest, GptKeepsTwoCopiesAndFallsBackToTheBackup) {
    Gpt g = table();
    EXPECT_FALSE(g.fromBackup());
    EXPECT_EQ(2u, g.find("boot"));
    EXPECT_EQ(lba(10), g.entry(2).firstLba);
    EXPECT_EQ(kTypeRoot, guidToText(g.entry(3).type));
    // Damage the primary header: the backup still has the table.
    tearPrimaryTable();
    Gpt b = table();
    EXPECT_TRUE(b.fromBackup());
    EXPECT_EQ(lba(12), b.entry(3).firstLba);
}

TEST_F(UpdaterTest, SlotsFollowTheTiling) {
    std::vector<Slot> slots;
    std::string err;
    ASSERT_TRUE(computeSlots(table(), &slots, &err)) << err;
    ASSERT_EQ(3u, slots.size());
    EXPECT_EQ(lba(8), slots[0].activeFirst);
    EXPECT_EQ(lba(9), slots[0].spareFirst);
    EXPECT_EQ(lba(11), slots[1].spareFirst);
    EXPECT_EQ(lba(14), slots[2].spareFirst);
    // An entry in neither half: not the A/B layout.
    Disk d;
    ASSERT_TRUE(d.open(disk_, true, &err));
    Gpt g = table();
    g.entry(2).firstLba += 8;
    ASSERT_TRUE(g.save(d, &err));
    EXPECT_FALSE(computeSlots(table(), &slots, &err));
    EXPECT_NE(std::string::npos, err.find("layout"));
}

TEST_F(UpdaterTest, ApplyWritesTheSpareHalvesAndStartsATrial) {
    const Images im = newImages(10, false);
    const std::string file = updateFile(im, true, manifest(im, true));
    Outcome out = thimsy::update::apply(opt_, file);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ("0.2.0", out.version);
    EXPECT_EQ("ready 100", states_.back());
    // The spares hold the new images; the installed system is untouched.
    EXPECT_EQ(sha256Hex(im.uboot.data(), im.uboot.size()), sha(9 * kMiB, im.uboot.size()));
    EXPECT_EQ(sha256Hex(im.boot.data(), im.boot.size()), sha(11 * kMiB, im.boot.size()));
    EXPECT_EQ(sha256Hex(im.root.data(), im.root.size()), sha(14 * kMiB, im.root.size()));
    EXPECT_EQ(sha256Hex(installed_.root.data(), installed_.root.size()), sha(12 * kMiB, installed_.root.size()));
    Gpt g = table();
    EXPECT_EQ(lba(10), g.entry(2).firstLba) << "entries 1 to 3 are not touched before the trial";
    EXPECT_EQ("uboot_next", g.entry(kUbootNextEntry).name);
    EXPECT_EQ("boot_next", g.entry(kBootNextEntry).name);
    EXPECT_EQ("root_next", g.entry(kRootNextEntry).name);
    EXPECT_EQ(lba(14), g.entry(kRootNextEntry).firstLba);
    EXPECT_EQ(lba(16) - 1, g.entry(kRootNextEntry).lastLba);
    EXPECT_EQ(kTypeRoot, guidToText(g.entry(kRootNextEntry).type));
    // The trial boot finds its root by this GUID: never one that names the running root.
    EXPECT_FALSE(guidIsZero(g.entry(kRootNextEntry).unique));
    EXPECT_NE(guidToText(g.entry(3).unique), guidToText(g.entry(kRootNextEntry).unique));
    EXPECT_NE(guidToText(g.entry(kBootNextEntry).unique), guidToText(g.entry(kRootNextEntry).unique));
    const Record r = record();
    EXPECT_EQ(RecordState::Trial, r.state);
    EXPECT_EQ(kTrialBoots, r.tries);
    EXPECT_EQ(kFlagUboot | kFlagBoot | kFlagRoot, r.flags);
    EXPECT_EQ("11111111-2222-3333-4444-555555555555", r.bootId);
    // The session starting again in this boot leaves the trial alone.
    EXPECT_EQ("none", settle(opt_).reason);
    EXPECT_EQ(RecordState::Trial, record().state);
}

TEST_F(UpdaterTest, AnUnchangedUbootIsNotWritten) {
    const Images im = newImages(20, true);
    Outcome out = thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true)));
    ASSERT_TRUE(out.ok) << out.detail;
    EXPECT_FALSE(table().entry(kUbootNextEntry).used());
    EXPECT_EQ(kFlagBoot | kFlagRoot, record().flags);
}

TEST_F(UpdaterTest, AnUpdateWithoutUbootLeavesTheLoaderAlone) {
    // The update files of a normal build (card.conf's CARD_UPDATE_LOADER=0): through the trial and the
    // commit, not one byte of the running U-Boot or of its spare half changes, and entry 1 stays.
    const Images im = newImages(25, false);
    const std::string running = sha(8 * kMiB, 1 * kMiB);
    const std::string spare = sha(9 * kMiB, 1 * kMiB);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false))).ok);
    EXPECT_FALSE(table().entry(kUbootNextEntry).used());
    EXPECT_EQ(kFlagBoot | kFlagRoot, record().flags);
    setBootId("77777777-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    Outcome out = commit(opt_);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ("installed", out.reason);
    EXPECT_EQ(lba(14), table().entry(3).firstLba);
    EXPECT_EQ(lba(8), table().entry(1).firstLba);
    EXPECT_EQ(sha256Hex(installed_.uboot.data(), installed_.uboot.size()), sha(8 * kMiB, installed_.uboot.size()));
    EXPECT_EQ(running, sha(8 * kMiB, 1 * kMiB));
    EXPECT_EQ(spare, sha(9 * kMiB, 1 * kMiB));
}

TEST_F(UpdaterTest, Refusals) {
    const Images im = newImages(30, false);
    EXPECT_EQ("device", thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false, "powkiddy-rgb30"))).reason);
    // A signature scheme this updater does not know (the security audit's slot).
    std::string signedManifest = manifest(im, false);
    signedManifest.replace(signedManifest.find("signature=none"), 14, "signature=ed25519");
    EXPECT_EQ("signature", thimsy::update::apply(opt_, updateFile(im, false, signedManifest)).reason);
    // A file whose image does not match its hash: nothing pending afterwards.
    Outcome bad = thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false, "anbernic-rg-arc-d", std::string(64, 'b'))));
    EXPECT_EQ("damaged", bad.reason);
    EXPECT_EQ(RecordState::None, record().state);
    EXPECT_FALSE(table().entry(kBootNextEntry).used());
    // Booted from eMMC, or a trial boot: never.
    const std::string file = updateFile(im, false, manifest(im, false));
    bootFrom(lba(12), false, "1");
    EXPECT_EQ("emmc", thimsy::update::apply(opt_, file).reason);
    bootFrom(lba(12), true);
    EXPECT_EQ("busy", thimsy::update::apply(opt_, file).reason);
    // A running root in a spare half (a card someone flipped by hand): never written over.
    bootFrom(lba(14), false);
    EXPECT_EQ("busy", thimsy::update::apply(opt_, file).reason);
    // An image larger than its entry.
    bootFrom(lba(12), false);
    Images big = im;
    big.boot = pattern(kBootMiB * kMiB + 512, 9);
    EXPECT_EQ("space", thimsy::update::apply(opt_, updateFile(big, false, manifest(big, false))).reason);
}

TEST_F(UpdaterTest, CommitOnTheTrialBootMakesItTheCardsSystem) {
    const Images im = newImages(40, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true))).ok);
    // Reboot: U-Boot takes a try and boots root_next.
    setBootId("22222222-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    Outcome out = commit(opt_);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ("installed", out.reason);
    Gpt g = table();
    EXPECT_EQ(lba(11), g.entry(2).firstLba);
    EXPECT_EQ(lba(12) - 1, g.entry(2).lastLba);
    EXPECT_EQ(lba(14), g.entry(3).firstLba);
    EXPECT_FALSE(g.entry(kBootNextEntry).used());
    EXPECT_FALSE(g.entry(kRootNextEntry).used());
    EXPECT_FALSE(g.entry(kUbootNextEntry).used());
    // The SPL may read sector 16384 whatever the entry says (check U1): uboot stays put and holds
    // the new U-Boot.
    EXPECT_EQ(lba(8), g.entry(1).firstLba);
    EXPECT_EQ(sha256Hex(im.uboot.data(), im.uboot.size()), sha(8 * kMiB, im.uboot.size()));
    EXPECT_EQ(RecordState::None, record().state);
    EXPECT_EQ("0.2.0", record().version);
    // Committing again does nothing.
    EXPECT_EQ("none", commit(opt_).reason);
    // Both copies of the table name the new system: the next update writes over the old one.
    tearPrimaryTable();
    g = table();
    EXPECT_TRUE(g.fromBackup());
    EXPECT_EQ(lba(14), g.entry(3).firstLba);
}

TEST_F(UpdaterTest, TheTrialIsTheOneTheBootScriptReads) {
    // fixtures/trial.txt; linux/tests/test_update_trial.py runs the real boot.cmd on the same lines.
    std::ifstream in(sourceDir() + "/tests/fixtures/trial.txt");
    ASSERT_TRUE(in.good()) << sourceDir();
    const Images im = newImages(47, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false))).ok);
    uint64_t sector = 0;
    int entries = 0, args = 0, records = 0;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "sector") {
            words >> sector;
        } else if (word == "entry") {
            size_t number = 0;
            std::string name;
            words >> number >> name;
            ASSERT_TRUE(number > 0) << line;
            EXPECT_EQ(name, table().entry(number).name);
            entries++;
        } else if (word == "arg") {
            words >> word;
            EXPECT_TRUE(bootedTrial("quiet " + word + " panic=5"));
            args++;
        } else if (word == "record") {
            unsigned state = 0, tries = 0;
            std::string hex;
            words >> state >> tries >> hex;
            hex.resize(2 * kSs, '0');
            if (records > 0) ubootBoot();
            EXPECT_EQ(hex, sectorHex(sector)) << line;
            EXPECT_EQ(state, (unsigned)record().state);
            EXPECT_EQ(tries, record().tries);
            records++;
        }
    }
    EXPECT_EQ(2, entries);
    EXPECT_EQ(1, args);
    EXPECT_EQ(5, records);
}

TEST_F(UpdaterTest, AFileThatMkupdateWroteInstalls) {
    // The release's update file is mkupdate.py's; the other tests read archives of their own making.
    Images im = newImages(48, false);
    // Sizes that do not end on the archive's 512-byte blocks.
    im.uboot.push_back(1);
    im.boot.push_back(2);
    im.root.push_back(3);
    const std::string images = root_ + "/images";
    writeText(images + "/uboot", std::string(im.uboot.begin(), im.uboot.end()));
    writeText(images + "/boot", std::string(im.boot.begin(), im.boot.end()));
    writeText(images + "/root", std::string(im.root.begin(), im.root.end()));
    const std::string file = root_ + "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar";
    mkdirs(root_ + "/storage/THIMSY");
    const char* python = getenv("THIMSY_PYTHON");
    const std::string cmd = std::string(python && *python ? python : "python3") + " -B '" + sourceDir() +
                            "/tools/mkupdate.py' --device anbernic-rg-arc-d --family rk3566 --version 0.2.0" +
                            " --release 'test 49' --commit abcdef1 --uboot '" + images + "/uboot' --boot '" + images +
                            "/boot' --root '" + images + "/root' -o '" + file + "'";
    ASSERT_EQ(0, system(cmd.c_str())) << cmd;
    Manifest m;
    Outcome out = check(opt_, file, true, &m);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ("0.2.0", m.version);
    EXPECT_EQ("test 49", m.release);
    EXPECT_EQ("abcdef1", m.commit);
    out = thimsy::update::apply(opt_, file);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ(sha256Hex(im.uboot.data(), im.uboot.size()), sha(9 * kMiB, im.uboot.size()));
    EXPECT_EQ(sha256Hex(im.boot.data(), im.boot.size()), sha(11 * kMiB, im.boot.size()));
    EXPECT_EQ(sha256Hex(im.root.data(), im.root.size()), sha(14 * kMiB, im.root.size()));
    // One byte of the root changed: "thimsy-update check" says so.
    ASSERT_TRUE(m.image("root") != nullptr);
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp((std::streamoff)(m.image("root")->offset + 10));
    f.put((char)(im.root[10] ^ 0xff));
    f.close();
    ASSERT_TRUE(f.good());
    EXPECT_EQ("damaged", check(opt_, file, true).reason);
}

TEST_F(UpdaterTest, APowerCutAfterTheUbootCopyCommitsOnTheNextTrialBoot) {
    // commit copies a new U-Boot before it touches the table. A power cut after the copy and before
    // the table is saved leaves the new U-Boot in place and the trial pending: the next trial boot
    // commits with an identical copy.
    const Images im = newImages(42, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true))).ok);
    setBootId("29999999-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    {
        // What the cut commit did before the cut: the copy only.
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk_, true, &err)) << err;
        ASSERT_TRUE(d.write(8 * kMiB, im.uboot.data(), im.uboot.size(), &err)) << err;
    }
    Gpt before = table();
    EXPECT_TRUE(before.entry(kUbootNextEntry).used());
    EXPECT_TRUE(before.entry(kRootNextEntry).used());
    EXPECT_EQ(RecordState::Trial, record().state);
    // The next boot is another trial.
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    Outcome out = commit(opt_);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ("installed", out.reason);
    EXPECT_EQ(sha256Hex(im.uboot.data(), im.uboot.size()), sha(8 * kMiB, im.uboot.size()));
    Gpt g = table();
    EXPECT_EQ(lba(14), g.entry(3).firstLba);
    EXPECT_FALSE(g.entry(kUbootNextEntry).used());
    EXPECT_EQ(RecordState::None, record().state);
}

TEST_F(UpdaterTest, AnSplThatFollowsTheEntryGetsTheUbootEntryFlipped) {
    opt_.splFollowsUbootEntry = true;
    const Images im = newImages(45, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true))).ok);
    setBootId("33333333-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    ASSERT_TRUE(commit(opt_).ok);
    EXPECT_EQ(lba(9), table().entry(1).firstLba);
    EXPECT_EQ(sha256Hex(installed_.uboot.data(), installed_.uboot.size()), sha(8 * kMiB, installed_.uboot.size()));
}

TEST_F(UpdaterTest, ThreeFailedBootsRollBack) {
    const Images im = newImages(50, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false))).ok);
    setBootId("44444444-2222-3333-4444-555555555555");
    // Three tries that never reach Nano's first frame, then U-Boot gives up and boots the old halves.
    EXPECT_TRUE(ubootBoot());
    EXPECT_TRUE(ubootBoot());
    EXPECT_TRUE(ubootBoot());
    EXPECT_FALSE(ubootBoot());
    EXPECT_EQ(RecordState::Failed, record().state);
    bootFrom(lba(12), false);
    EXPECT_EQ("none", commit(opt_).reason) << "not a trial boot";
    Outcome out = settle(opt_);
    ASSERT_TRUE(out.ok) << out.detail;
    EXPECT_EQ("rolled-back", out.reason);
    EXPECT_EQ("0.2.0", out.version);
    Gpt g = table();
    EXPECT_EQ(lba(10), g.entry(2).firstLba);
    EXPECT_EQ(lba(12), g.entry(3).firstLba);
    EXPECT_FALSE(g.entry(kBootNextEntry).used());
    EXPECT_EQ(RecordState::None, record().state);
    EXPECT_EQ("none", settle(opt_).reason);
}

TEST_F(UpdaterTest, ATrialThatWasNeverBootedIsRolledBack) {
    // U-Boot does not try an update whose count it cannot write back: it boots the card's system.
    const Images im = newImages(55, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, false, manifest(im, false))).ok);
    setBootId("45444444-2222-3333-4444-555555555555");
    Outcome out = settle(opt_);
    ASSERT_TRUE(out.ok) << out.detail;
    EXPECT_EQ("rolled-back", out.reason);
    EXPECT_EQ("0.2.0", out.version);
    EXPECT_FALSE(table().entry(kRootNextEntry).used());
    EXPECT_EQ(RecordState::None, record().state);
}

TEST_F(UpdaterTest, TwoUpdatesAlternateTheHalves) {
    const Images first = newImages(60, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(first, false, manifest(first, false))).ok);
    setBootId("55555555-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    ASSERT_TRUE(commit(opt_).ok);
    // The next boot is a plain one from the second halves; the next update goes into the first.
    setBootId("66666666-2222-3333-4444-555555555555");
    bootFrom(lba(14), false);
    EXPECT_EQ("none", settle(opt_).reason);
    const Images second = newImages(70, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(second, false, manifest(second, false))).ok);
    Gpt g = table();
    EXPECT_EQ(lba(10), g.entry(kBootNextEntry).firstLba);
    EXPECT_EQ(lba(12), g.entry(kRootNextEntry).firstLba);
    EXPECT_EQ(sha256Hex(second.root.data(), second.root.size()), sha(12 * kMiB, second.root.size()));
    EXPECT_EQ(sha256Hex(first.root.data(), first.root.size()), sha(14 * kMiB, first.root.size()));
}

TEST_F(UpdaterTest, AStaleRecordFromAnEarlierCardIsClearedQuietly) {
    // A record left in sector 16383 by an earlier install that a re-written image (bmap skips
    // empty ranges) did not overwrite: no next entries, another boot id.
    Disk d;
    std::string err;
    ASSERT_TRUE(d.open(disk_, true, &err));
    Record r;
    r.state = RecordState::Trial;
    r.tries = 2;
    r.version = "0.1.0";
    r.bootId = "old";
    const std::vector<uint8_t> s = r.encode();
    ASSERT_TRUE(d.write(kRecordOffset, s.data(), s.size(), &err));
    d.close();
    Outcome out = settle(opt_);
    EXPECT_TRUE(out.ok);
    EXPECT_EQ("none", out.reason);
    EXPECT_EQ(RecordState::None, record().state);
}

TEST_F(UpdaterTest, AGamesEntryFinishedWhileTheUpdateIsWrittenStaysFinished) {
    // D60firstboot makes the games drive while the player already starts an update from a USB drive.
    // Its entry is Linux reserved until it has its filesystem; one that is reserved again at a later
    // boot is formatted, with whatever the player has put there.
    retype(6, kTypeReserved);
    const Images im = newImages(80, false);
    bool finished = false;
    opt_.progress = [&](const std::string& state, int) {
        if (state != "verifying" || finished) return;
        finished = true;
        retype(6, kTypeBasic);
    };
    Outcome out = thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true)));
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    ASSERT_TRUE(finished);
    Gpt g = table();
    EXPECT_EQ(kTypeBasic, guidToText(g.entry(6).type));
    EXPECT_EQ(lba(14), g.entry(kRootNextEntry).firstLba);
}

TEST_F(UpdaterTest, AGamesEntryFinishedBeforeAWaitingUpdateIsDroppedStaysFinished) {
    // The same with an earlier update still waiting: dropping it writes the table too.
    retype(6, kTypeReserved);
    const Images im = newImages(82, true);
    const std::string file = updateFile(im, true, manifest(im, true));
    ASSERT_TRUE(thimsy::update::apply(opt_, file).ok);
    bool finished = false;
    opt_.log = [&](const std::string& line) {
        if (line.find("U-Boot is unchanged") == std::string::npos) return;
        finished = true;
        retype(6, kTypeBasic);
    };
    Outcome out = thimsy::update::apply(opt_, file);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    ASSERT_TRUE(finished);
    Gpt g = table();
    EXPECT_EQ(kTypeBasic, guidToText(g.entry(6).type));
    EXPECT_EQ(lba(14), g.entry(kRootNextEntry).firstLba);
}

TEST_F(UpdaterTest, AGamesEntryFinishedDuringTheCommitStaysFinished) {
    // The same at the trial boot: D60firstboot starts at Nano's first frame, the commit as the menu shows.
    retype(6, kTypeReserved);
    const Images im = newImages(85, false);
    ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true))).ok);
    setBootId("77777777-2222-3333-4444-555555555555");
    ASSERT_TRUE(ubootBoot());
    bootFrom(lba(14), true);
    opt_.progress = [&](const std::string& state, int) {
        if (state == "committing") retype(6, kTypeBasic);
    };
    EXPECT_EQ("installed", commit(opt_).reason);
    Gpt g = table();
    EXPECT_EQ(kTypeBasic, guidToText(g.entry(6).type));
    EXPECT_EQ(lba(14), g.entry(3).firstLba);
}

TEST_F(UpdaterTest, AFileThatIsGoneCostsNoWaitingTrial) {
    const Images im = newImages(90, true);
    const std::string file = updateFile(im, true, manifest(im, true));
    ASSERT_TRUE(thimsy::update::apply(opt_, file).ok);
    // The drive is pulled after the file was checked: U-Boot is compared in between.
    opt_.log = [&](const std::string& line) {
        if (line.find("U-Boot is unchanged") != std::string::npos) unlink(file.c_str());
    };
    EXPECT_EQ("nofile", thimsy::update::apply(opt_, file).reason);
    EXPECT_EQ(RecordState::Trial, record().state);
    EXPECT_TRUE(table().entry(kRootNextEntry).used());
}

TEST_F(UpdaterTest, TwoProgramsNeverWriteTheCardAtOnce) {
    // The session ended while an update was written; its successor settles, and the player asks again.
    const Images im = newImages(95, false);
    const std::string file = updateFile(im, true, manifest(im, true));
    Options second = opt_;
    second.progress = nullptr;
    std::string applied, settled;
    opt_.progress = [&](const std::string& state, int) {
        if (state != "writing" || !applied.empty()) return;
        applied = thimsy::update::apply(second, file).reason;
        settled = settle(second).reason;
    };
    Outcome out = thimsy::update::apply(opt_, file);
    EXPECT_EQ("busy", applied);
    EXPECT_EQ("none", settled);
    ASSERT_TRUE(out.ok) << out.reason << ": " << out.detail;
    EXPECT_EQ(RecordState::Trial, record().state);
}

TEST_F(UpdaterTest, AGrownCardKeepsItsOtherPartitionsThroughTwoUpdates) {
    // The image on a larger card: D60firstboot moved the backup table to the card's end and made the
    // games entry over the rest. Two updates, each with a new U-Boot, write nothing behind root's halves.
    const uint64_t mib = 32;
    ASSERT_EQ(0, truncate(disk_.c_str(), (off_t)(mib * kMiB)));
    const std::vector<uint8_t> theirs = pattern((mib - 1 - 16) * kMiB, 99);
    {
        const Gpt image = table();
        Gpt grown;
        Guid diskGuid{};
        diskGuid[0] = 0x43;
        grown.makeNew(mib * kMiB / kSs, kSs, diskGuid);
        for (size_t n = 1; n <= 6; n++) grown.entry(n) = image.entry(n);
        grown.entry(6).lastLba = lba(mib - 1) - 1;
        Disk d;
        std::string err;
        ASSERT_TRUE(d.open(disk_, true, &err)) << err;
        ASSERT_TRUE(grown.save(d, &err)) << err;
        ASSERT_TRUE(d.write(16 * kMiB, theirs.data(), theirs.size(), &err)) << err;
    }
    const Gpt before = table();
    const uint64_t rootAt[2] = {lba(14), lba(12)};
    for (int i = 0; i < 2; i++) {
        const Images im = newImages((uint8_t)(100 + 10 * i), false);
        ASSERT_TRUE(thimsy::update::apply(opt_, updateFile(im, true, manifest(im, true))).ok);
        setBootId("8888888" + std::to_string(i) + "-2222-3333-4444-555555555555");
        ASSERT_TRUE(ubootBoot());
        bootFrom(rootAt[i], true);
        ASSERT_EQ("installed", commit(opt_).reason);
        setBootId("9999999" + std::to_string(i) + "-2222-3333-4444-555555555555");
        bootFrom(rootAt[i], false);
        EXPECT_EQ("none", settle(opt_).reason);
        EXPECT_EQ(sha256Hex(im.uboot.data(), im.uboot.size()), sha(8 * kMiB, im.uboot.size()));
        const Gpt after = table();
        EXPECT_EQ(rootAt[i], after.entry(3).firstLba);
        for (size_t n = 4; n <= 6; n++) EXPECT_EQ(entryText(before.entry(n)), entryText(after.entry(n)));
    }
    EXPECT_EQ(sha256Hex(theirs.data(), theirs.size()), sha(16 * kMiB, theirs.size()));
}
