// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-update and the start system on a fake device (fake_card.h): what is refused, with nothing written;
// files that lead over several versions; what is on the games drive changed, gone or swapped between the
// two starts; the last way out; two cards; and the record and table as others read them. Power cuts are
// powercut_test.cpp's, the loader's own script is linux/tests/test_update_trial.py's.
#include <signal.h>
#include <sys/resource.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

#include "fake_card.h"

using namespace fake;

namespace {

Bytes unhex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back((uint8_t)strtol(s.substr(i, 2).c_str(), nullptr, 16));
    return out;
}

// Fails writes or changes what is read later: the test's own hand between two steps.
struct Hook : IoWatch {
    std::function<void(const std::string& path, uint64_t offset, size_t len)> write;
    Hook() { gIoWatch = this; }
    ~Hook() override { gIoWatch = nullptr; }
    void beforeWrite(const std::string& path, int, uint64_t offset, const void*, size_t len) override {
        if (write) write(path, offset, len);
    }
    void flushed(const std::string&) override {}
    void beforeRemove(const std::string&) override {}
    void beforeRename(const std::string&, const std::string&) override {}
    void freeBytes(uint64_t* bytes) override {
        if (most) *bytes = std::min(*bytes, most);
    }
    uint64_t most = 0;   // what is free on the drive; 0: as it is
};

class UpdaterTest : public testing::Test {
 protected:
    UpdaterTest() : v1(makeVersion("0.1.0", 1, 40)), v2(makeVersion("0.2.0", 2, 44)), v3(makeVersion("0.3.0", 3, 36)), d(v1) {}

    // An apply that must say no: with this reason, and the card and the drive as they were.
    void refused(const std::string& file, const std::string& reason) {
        const Bytes before = readFile(d.disk);
        const Outcome o = thimsy::update::apply(d.opt, file);
        EXPECT_FALSE(o.ok);
        EXPECT_EQ(reason, o.reason) << o.detail;
        EXPECT_TRUE(readFile(d.disk) == before) << "the card was written";
        EXPECT_FALSE(d.there(kNewName));
        EXPECT_FALSE(d.there(kBackupName));
    }
    void prepare(const FileOf& f, const Version& to) {
        const Outcome o = thimsy::update::apply(d.opt, d.put(f, to));
        ASSERT_TRUE(o.ok) << o.reason << ": " << o.detail;
        EXPECT_EQ("ready", o.reason);
    }
    // The start system's turn, as the loader starts it.
    StartEnd install() {
        EXPECT_TRUE(d.loader() == Boot::Start);
        d.booted(Boot::Start);
        said.clear();
        StartOptions s = d.startOptions();
        s.say = [this](Say what, int pct) {
            if (said.empty() || said.back() != what) said.push_back(what);
            EXPECT_TRUE(pct >= 0 && pct <= 100);
        };
        return startSystem(s);
    }
    void trial(const Version& v) {
        ASSERT_TRUE(d.loader() == Boot::Trial);
        d.booted(Boot::Trial);
        ASSERT_EQ(0, d.runs(Boot::Trial, {&v}));
    }
    // A normal start that runs this version, and what settle says of the update.
    void normal(const Version& v, const std::string& result, const char* version = nullptr) {
        ASSERT_TRUE(d.loader() == Boot::Normal);
        d.booted(Boot::Normal);
        ASSERT_EQ(0, d.runs(Boot::Normal, {&v}));
        const Outcome o = settle(d.opt);
        EXPECT_TRUE(o.ok) << o.detail;
        EXPECT_EQ(result, o.reason) << o.detail;
        if (version) {
            EXPECT_EQ(version, o.version);
        }
        EXPECT_TRUE(d.clean());
        EXPECT_EQ("none", settle(d.opt).reason);   // said once
    }
    void wholeWay(const FileOf& f, const Version& to) {
        prepare(f, to);
        ASSERT_TRUE(install().what == StartEnd::Restart);
        trial(to);
        const Outcome o = commit(d.opt);
        ASSERT_TRUE(o.ok) << o.detail;
        EXPECT_EQ("installed", o.reason);
        EXPECT_TRUE(d.clean());
        d.opt.version = to.name;
        normal(to, "none");
    }
    void flip(const std::string& path, size_t at) {
        Bytes b = readFile(path);
        ASSERT_LT(at, b.size());
        b[at] ^= 0x20;
        writeFile(path, b.data(), b.size());
    }

    Version v1, v2, v3;
    Device d;
    std::vector<Say> said;
};

}  // namespace

TEST(Hash, KnownVectors) {
    EXPECT_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", sha256Hex("", 0));
    EXPECT_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", sha256Hex("abc", 3));
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", sha256Hex(two.data(), two.size()));
    Sha256 s;   // fed in pieces, as apply does
    for (char c : two) s.update(&c, 1);
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", s.hex());
    EXPECT_EQ(0xcbf43926u, crc32("123456789", 9));
    EXPECT_TRUE(isSha256Hex(sha256Hex("x", 1)));
    EXPECT_FALSE(isSha256Hex("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
}

// tests/fixtures/trial.txt is what boot.cmd is tested on.
TEST(RecordTest, IsWhatTheLoadersScriptIsTestedOn) {
    std::ifstream in(std::string(getenv("THIMSY_UPDATE_SRC")) + "/tests/fixtures/trial.txt");
    ASSERT_TRUE(in.good());
    std::string line;
    int records = 0;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string word, name, body, crc;
        f >> word;
        if (word == "copies") {
            uint64_t a, b;
            f >> a >> b;
            EXPECT_EQ(kRecordOffsetA, a * 512);
            EXPECT_EQ(kRecordOffsetB, b * 512);
        } else if (word == "entry") {
            size_t n;
            f >> n >> name;
            EXPECT_EQ(kBootNextEntry, n);
            EXPECT_EQ(kBootNextName, name);
        } else if (word == "arg") {
            f >> name >> body;
            EXPECT_TRUE(name == "start" || bootedTrial("quiet " + body + " panic=5"));
            EXPECT_TRUE(name == "trial" || body == "thimsy.start=1234abcd");
        } else if (word == "record") {
            uint32_t go, tries, otherwise;
            f >> name >> go >> tries >> otherwise >> body >> crc;
            Record r;
            r.nonce = 0x1234abcd;
            r.enter((Step)records++);
            EXPECT_EQ(name, std::string(stepName(r.step)));
            EXPECT_EQ(go, r.go);
            EXPECT_EQ(tries, r.tries);
            EXPECT_EQ(otherwise, r.otherwise);
            r.flags = kFlagBackup | kFlagWhole;
            r.oldHalf = 49152;
            r.newHalf = 131072;
            r.bakSize = 4096 * 70;
            r.newSize = 4096 * 20;
            r.rootSize = 4096 * 72;
            r.bootSize = 4096 * 9;
            r.bakSha = std::string(64, '1');
            r.newSha = std::string(64, '2');
            r.rootSha = std::string(64, '3');
            r.bootSha = std::string(64, '4');
            r.fromVersion = "0.1.0";
            r.version = "0.2.0";
            r.language = "de-DE";
            r.bootId = "11111111-2222-3333-4444-555555555555";
            Bytes want = unhex(body);
            want.resize(504, 0);
            const Bytes end = unhex(crc);
            want.insert(want.end(), end.begin(), end.end());
            EXPECT_TRUE(r.encode() == want) << name;
            Record back;
            ASSERT_TRUE(Record::decode(want.data(), want.size(), &back));
            EXPECT_TRUE(back.encode() == want);
        }
    }
    EXPECT_EQ(5, records);
}

// U-Boot's crc32 stores its result in the one or the other byte order, in both words.
TEST(RecordTest, TheLoadersOwnCheckWords) {
    Record r;
    r.enter(Step::Trial);
    r.version = "0.2.0";
    Bytes b = r.encode();
    const Bytes big(b.begin() + 504, b.begin() + 508), little(b.begin() + 508, b.begin() + 512);
    for (const Bytes& word : {big, little}) {
        Bytes u = b;
        std::copy(word.begin(), word.end(), u.begin() + 504);
        std::copy(word.begin(), word.end(), u.begin() + 508);
        Record back;
        EXPECT_TRUE(Record::decode(u.data(), u.size(), &back));
        EXPECT_EQ("0.2.0", back.version);
    }
    for (size_t at : {0u, 7u, 9u, 13u, 25u, 230u, 503u}) {
        Bytes bad = b;
        bad[at] ^= 1;
        EXPECT_FALSE(Record::decode(bad.data(), bad.size(), nullptr)) << at;
    }
    EXPECT_FALSE(Record::decode(b.data(), 511, nullptr));
}

TEST(ManifestTest, Refusals) {
    const std::string sha(64, 'a');
    std::map<std::string, std::string> good = {
        {"format", "2"}, {"kind", "step"}, {"layout", "l"}, {"device", "d"}, {"family", "f"}, {"version", "2"},
        {"root.size", "8192"}, {"root.sha256", sha}, {"boot.size", "512"}, {"boot.sha256", sha}, {"root.map.sha256", sha},
        {"root.blocks.sha256", sha}, {"from.version", "1"}, {"from.root.size", "4096"}, {"from.root.sha256", sha}};
    const auto parse = [&](const char* key, const char* value) {
        std::string text = "# c\n\n", err;
        for (const auto& e : good) {
            if (e.first == (key ? key : "") && !value) continue;
            text += e.first + " = " + (e.first == (key ? key : "") ? value : e.second) + "\r\n";
        }
        if (key && value && !good.count(key)) text += std::string(key) + "=" + value + "\n";
        Manifest m;
        return parseManifest(text, &m, &err) ? std::string("ok") : err.substr(0, err.find(':'));
    };
    EXPECT_EQ("ok", parse(nullptr, nullptr));
    EXPECT_EQ("layout", parse("format", "1"));
    EXPECT_EQ("format", parse("format", "3"));
    EXPECT_EQ("needs", parse("needs", "wings"));
    EXPECT_EQ("needs", parse("needs", "programs wings"));
    EXPECT_EQ("format", parse("needs", "programs"));   // and no list
    EXPECT_EQ("format", parse("kind", "both"));
    EXPECT_EQ("format", parse("loader", "x"));
    EXPECT_EQ("ok", parse("loader", "2"));
    for (const char* k : {"layout", "device", "family", "version", "root.size", "root.sha256", "boot.size", "boot.sha256",
                          "root.map.sha256", "root.blocks.sha256", "from.version", "from.root.size", "from.root.sha256"}) {
        EXPECT_EQ("format", parse(k, nullptr)) << k;
    }
    for (const char* size : {"0", "5000", "-4096", "0x1000", "99999999999999999999", "4398046511104"}) {
        EXPECT_EQ("format", parse("root.size", size)) << size;
    }
    std::string err;
    Manifest m;
    EXPECT_FALSE(parseManifest("format=2\nformat=2\n", &m, &err));
    EXPECT_FALSE(parseManifest("format\n", &m, &err));
}

TEST_F(UpdaterTest, AStepAWholeFileAndTheWayBetweenHalves) {
    EXPECT_EQ("none", settle(d.opt).reason);
    wholeWay(stepOf(v1, v2), v2);
    EXPECT_EQ(lba(kHalfB), d.table().entry(kBootEntry).firstLba);
    wholeWay(wholeOf(v3), v3);
    EXPECT_EQ(lba(kHalfA), d.table().entry(kBootEntry).firstLba);
}

TEST_F(UpdaterTest, TheStartSystemSaysWhatItDoes) {
    prepare(stepOf(v1, v2), v2);
    install();
    EXPECT_TRUE(said == (std::vector<Say>{Say::Checking, Say::Installing, Say::Verifying}));
    for (int i = 0; i < 3; i++) trial(v2);
    install();
    EXPECT_TRUE(said == (std::vector<Say>{Say::Checking, Say::PuttingBack, Say::Verifying}));
    normal(v1, "rolled-back");
}

TEST_F(UpdaterTest, TheRestOfTheCardIsNotTouched) {
    Bytes before = readFile(d.disk);
    Gpt table = d.table();
    wholeWay(stepOf(v1, v2), v2);
    Bytes after = readFile(d.disk);
    ASSERT_EQ(before.size(), after.size());
    const auto same = [&](uint64_t from, uint64_t to) {
        return std::equal(before.begin() + (ptrdiff_t)from, before.begin() + (ptrdiff_t)to, after.begin() + (ptrdiff_t)from);
    };
    EXPECT_TRUE(same(34 * 512, kRecordOffsetB));                        // the loader's first part
    EXPECT_TRUE(same(kRecordOffsetB + 512, kRecordOffsetA));
    EXPECT_TRUE(same(kRecordOffsetA + 512, kHalfB * kMiB));             // the loader, the old boot half
    EXPECT_TRUE(same(13 * kMiB, kDiskMiB * kMiB - 33 * 512));           // settings, info, games
    for (size_t n : {1u, 3u, 4u, 5u, 6u}) {
        EXPECT_EQ(table.entry(n).firstLba, d.table().entry(n).firstLba);
        EXPECT_TRUE(table.entry(n).unique == d.table().entry(n).unique);
    }
}

TEST_F(UpdaterTest, RefusalsWriteNothing) {
    refused(d.put(stepOf(v2, v3), v3, "from2"), "start:0.2.0");   // nothing leads to 0.2.0 yet
    const std::string good = d.put(stepOf(v1, v2), v2);
    refused(d.games + "/none.update.tar", "nofile");
    writeText(d.games + "/text.update.tar", "hello");
    refused(d.games + "/text.update.tar", "damaged");
    mkdirs(d.games + "/folder.update.tar");
    refused(d.games + "/folder.update.tar", "nofile");
    ASSERT_EQ(0, mkfifo((d.games + "/pipe.update.tar").c_str(), 0600));
    refused(d.games + "/pipe.update.tar", "nofile");

    FileOf f = stepOf(v1, v2);
    f.layout = "rk3566-test1g";
    refused(d.put(f, v2, "layout"), "layout");
    const std::string one = "format=1\nlayout=rk3566-1\n";
    const Bytes old = tarOf({{"manifest", Bytes(one.begin(), one.end())}, {"boot.img", v2.boot}, {"root.erofs", v2.root}});
    writeFile(d.games + "/old.update.tar", old.data(), old.size());
    refused(d.games + "/old.update.tar", "layout");
    f = stepOf(v1, v2);
    f.device = "anbernic-rg353v";
    refused(d.put(f, v2, "device"), "device");
    f = stepOf(v1, v2);
    f.extra += "loader=2\n";
    refused(d.put(f, v2, "loader"), "loader");
    f = stepOf(v1, v2);
    f.extra += "needs=wings\n";
    refused(d.put(f, v2, "needs"), "needs");

    // A byte of the system's blocks, of the boot half and of the map, and a file cut short.
    const Bytes tar = readFile(good), map = stepOf(v1, v2).map, blocks = stepOf(v1, v2).blocks;
    for (const Bytes* part : std::vector<const Bytes*>{&blocks, &v2.boot, &map}) {
        Bytes b = tar;
        const auto at = std::search(b.begin(), b.end(), part->begin(), part->end());
        ASSERT_TRUE(at != b.end());
        at[(ptrdiff_t)part->size() / 2] ^= 4;
        writeFile(d.games + "/bad.update.tar", b.data(), b.size());
        refused(d.games + "/bad.update.tar", "damaged");
    }
    writeFile(d.games + "/bad.update.tar", tar.data(), tar.size() / 2);
    refused(d.games + "/bad.update.tar", "damaged");

    Device e(v1);
    const Version big = makeVersion("0.9.0", 9, 300);   // more than the card's system entry
    EXPECT_EQ("layout", thimsy::update::apply(e.opt, e.put(wholeOf(big), big)).reason);
    EXPECT_TRUE(e.clean());
}

TEST_F(UpdaterTest, WhatTheDeviceMustBe) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    const std::string run = d.root + "/run/thimsy/bootdisk", power = d.root + "/sys/class/power_supply/";
    const std::string bootdisk = "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\n";
    writeText(run, bootdisk + "BOOT_EMMC=1\n");
    refused(file, "emmc");
    writeText(run, "BOOT_DISK=../sda\n");
    refused(file, "nodisk");
    writeText(run, bootdisk);
    writeText(d.root + "/sys/class/block/mmcblk1p3/start", "999\n");
    refused(file, "layout");
    writeText(d.root + "/sys/class/block/mmcblk1p3/start", std::to_string(lba(kRootMiB)) + "\n");

    writeText(d.root + "/storage/.factory-reset", "");
    refused(file, "reset");
    unlink((d.root + "/storage/.factory-reset").c_str());

    writeText(power + "battery/type", "Battery\n");
    writeText(power + "battery/capacity", "29\n");
    writeText(power + "battery/status", "Discharging\n");
    refused(file, "battery");
    writeText(power + "usb/type", "USB\n");
    writeText(power + "usb/online", "1\n");
    EXPECT_TRUE(thimsy::update::apply(d.opt, file).ok);
    writeText(power + "usb/online", "0\n");
    writeText(power + "battery/capacity", "30\n");
    EXPECT_TRUE(thimsy::update::apply(d.opt, file).ok);   // again: the earlier one is replaced
    ASSERT_TRUE(install().what == StartEnd::Restart);
    trial(v2);
    EXPECT_EQ("busy", thimsy::update::apply(d.opt, file).reason);
    EXPECT_TRUE(commit(d.opt).ok);
}

TEST_F(UpdaterTest, TheGamesDrive) {
    const std::string file = d.put(stepOf(v1, v2), v2), mounts = d.root + "/proc/self/mountinfo";
    const auto line = [](const char* dev, const char* root, const char* at, const char* how, const char* type) {
        return std::string("31 1 ") + dev + " " + root + " " + at + " " + how + ",nosuid shared:3 - " + type + " /dev/x rw\n";
    };
    for (const std::string& no : {std::string(), line("179:6", "/", "/storage/THIMSY", "ro", "exfat"), line("8:1", "/", "/storage/THIMSY", "rw", "exfat"),
                                  line("179:6", "/", "/storage/THIMSY", "rw", "fuseblk"), line("179:6", "/roms", "/storage/THIMSY", "rw", "exfat")}) {
        writeText(mounts, no);
        refused(file, "nodrive");
    }
    mkdirs(d.root + "/storage/MY GAMES");
    writeText(mounts, line("179:6", "/roms", "/roms", "rw", "exfat") + line("179:6", "/", "/storage/MY\\040GAMES", "rw", "ext4"));
    ASSERT_TRUE(thimsy::update::apply(d.opt, file).ok);
    EXPECT_EQ(0, access((d.root + "/storage/MY GAMES/Linux/var/update/system.new").c_str(), F_OK));
}

TEST_F(UpdaterTest, ALinkInPlaceOfTheUpdateFolderIsNotFollowed) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    mkdirs(d.root + "/elsewhere");
    mkdirs(d.games + "/Linux/var");
    ASSERT_EQ(0, symlink((d.root + "/elsewhere").c_str(), (d.games + "/Linux/var/update").c_str()));
    EXPECT_EQ("nodrive", thimsy::update::apply(d.opt, file).reason);
    EXPECT_TRUE(readFile(d.root + "/elsewhere/system.new").empty());
    unlink((d.games + "/Linux/var/update").c_str());
    // A folder, a pipe and a link where the files go: what can be cleared is, and nothing is written through.
    mkdirs(d.left(kNewName));
    ASSERT_EQ(0, symlink((d.root + "/elsewhere/victim").c_str(), d.left(kBackupName).c_str()));
    EXPECT_TRUE(thimsy::update::apply(d.opt, file).ok);
    EXPECT_NE(0, access((d.root + "/elsewhere/victim").c_str(), F_OK));
}

TEST_F(UpdaterTest, SeveralStepsBehind) {
    d.put(stepOf(v1, v2), v2, "a");
    d.put(stepOf(v2, v1), v1, "back");   // a ring of steps ends too
    const std::string last = d.put(stepOf(v2, v3), v3, "b");
    const Outcome o = thimsy::update::apply(d.opt, last);
    ASSERT_TRUE(o.ok) << o.detail;
    install();
    trial(v3);
    ASSERT_TRUE(commit(d.opt).ok);
    normal(v3, "none");
}

TEST_F(UpdaterTest, AWholeFileBeginsTheWay) {
    // The running system is none of these; the step's start lies beside it as a whole file. Only the
    // whole file itself helps then: a chain begins at the running system.
    d.put(wholeOf(v2), v2, "whole");
    refused(d.put(stepOf(v2, v3), v3, "b"), "start:0.2.0");
}

TEST_F(UpdaterTest, AStepWhoseKernelIsTheOldOne) {
    const Version a = makeVersion("1.0", 5, 30, false), b = makeVersion("1.1", 6, 30, false);
    Device e(a);
    ASSERT_TRUE(thimsy::update::apply(e.opt, e.put(stepOf(a, b), b)).ok);
    EXPECT_TRUE(e.loader() == Boot::Start && startSystem(e.startOptions()).what == StartEnd::Restart);
    EXPECT_TRUE(e.loader() == Boot::Trial);
    EXPECT_EQ(0, e.runs(Boot::Trial, {&b}));
}

TEST_F(UpdaterTest, TheDriveIsAnyones) {
    const std::string names[] = {kNewName, kBackupName};
    for (int what = 0; what < 6; what++) {
        for (const std::string& name : names) {
            SCOPED_TRACE(name + ", " + std::to_string(what));
            Device e(v1);
            ASSERT_TRUE(thimsy::update::apply(e.opt, e.put(stepOf(v1, v2), v2)).ok);
            unlink((e.games + "/u.update.tar").c_str());
            const std::string path = e.left(name);
            Bytes b = readFile(path);
            unlink(path.c_str());
            switch (what) {
                case 0: break;                                                             // deleted
                case 1: b[b.size() / 2] ^= 1; writeFile(path, b.data(), b.size()); break;  // changed
                case 2: writeFile(path, b.data(), b.size() - 4096); break;                 // cut short
                case 3: mkdirs(path); break;
                case 4: ASSERT_EQ(0, mkfifo(path.c_str(), 0600)); break;
                case 5:                                                                    // a link to the real bytes
                    writeFile(e.games + "/real", b.data(), b.size());
                    ASSERT_EQ(0, symlink((e.games + "/real").c_str(), path.c_str()));
                    break;
            }
            const Bytes before = readFile(e.disk);
            ASSERT_TRUE(e.loader() == Boot::Start);
            EXPECT_TRUE(startSystem(e.startOptions()).what == StartEnd::Restart);
            ASSERT_TRUE(e.loader() == Boot::Normal);
            e.booted(Boot::Normal);
            EXPECT_EQ(0, e.runs(Boot::Normal, {&v1}));
            const Bytes after = readFile(e.disk);
            EXPECT_TRUE(std::equal(before.begin() + kRootMiB * kMiB, before.begin() + 13 * kMiB, after.begin() + kRootMiB * kMiB));
            EXPECT_EQ("not-installed", settle(e.opt).reason);
        }
    }
    // The two swapped.
    prepare(stepOf(v1, v2), v2);
    ASSERT_EQ(0, rename(d.left(kNewName).c_str(), (d.games + "/x").c_str()));
    ASSERT_EQ(0, rename(d.left(kBackupName).c_str(), d.left(kNewName).c_str()));
    ASSERT_EQ(0, rename((d.games + "/x").c_str(), d.left(kBackupName).c_str()));
    install();
    normal(v1, "not-installed");
}

// The backup goes while the new system is on trial, and the new system does not start: the drive has
// neither, so it gets three more starts, and then a file from a computer helps.
TEST_F(UpdaterTest, TheLastWayOut) {
    prepare(stepOf(v1, v2), v2);
    unlink((d.games + "/u.update.tar").c_str());
    ASSERT_TRUE(install().what == StartEnd::Restart);
    unlink(d.left(kBackupName).c_str());
    for (int i = 0; i < 3; i++) trial(v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    for (int again = 0; again < 2; again++) {
        const StartEnd e = install();
        ASSERT_TRUE(e.what == StartEnd::NeedFile);
        EXPECT_EQ("thimsy-linux-0.1.0-full-anbernic-rg-arc-d.update.tar", e.file);
        EXPECT_TRUE(said.back() == Say::NeedFile);
    }
    // A step, another device's file, another version and a damaged one do not help.
    d.put(stepOf(v2, v1), v1, "step");
    FileOf other = wholeOf(v1);
    other.device = "anbernic-rg353v";
    d.put(other, v1, "device");
    d.put(wholeOf(v3), v3, "v3");
    d.put(wholeOf(v1), v1, "damaged");
    flip(d.games + "/damaged.update.tar", readFile(d.games + "/damaged.update.tar").size() - 5000);
    EXPECT_TRUE(install().what == StartEnd::NeedFile);
    // The right one does, whatever it is called, in each of the three places.
    mkdirs(d.games + "/Download");
    const std::string file = d.put(wholeOf(v1), v1, "Download/some name (1)");
    ASSERT_TRUE(install().what == StartEnd::Restart);
    normal(v1, "rolled-back");
}

TEST_F(UpdaterTest, TheLastWayOutTakesTheNewVersionToo) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    unlink(d.left(kBackupName).c_str());
    for (int i = 0; i < 3; i++) trial(v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    d.put(wholeOf(v2), v2, "Linux/var/update/again");
    ASSERT_TRUE(install().what == StartEnd::Restart);
    trial(v2);
    ASSERT_TRUE(commit(d.opt).ok);
    normal(v2, "none");
}

TEST_F(UpdaterTest, WithoutAWayBack) {
    d.opt.withoutBackup = true;
    refused(d.put(stepOf(v1, v2), v2), "start:0.1.0");
    prepare(wholeOf(v2), v2);
    EXPECT_FALSE(d.there(kBackupName));
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);   // its second three starts
    trial(v2);
    ASSERT_TRUE(commit(d.opt).ok);
    normal(v2, "none");
}

// The file it was installed from lies on the drive still. It is written once more, and then the old version's is
// asked for and taken, whichever of the two names comes first.
TEST_F(UpdaterTest, TheLastWayOutDoesNotGoRoundInCircles) {
    d.opt.withoutBackup = true;
    ASSERT_TRUE(thimsy::update::apply(d.opt, d.put(wholeOf(v2), v2, "a-new")).ok);
    for (int round = 0; round < 3; round++) {   // installed; its second three starts; written once more
        ASSERT_TRUE(install().what == StartEnd::Restart) << round;
        for (int i = 0; i < 3; i++) trial(v2);
    }
    const StartEnd e = install();
    ASSERT_TRUE(e.what == StartEnd::NeedFile);
    EXPECT_EQ("thimsy-linux-0.1.0-full-anbernic-rg-arc-d.update.tar", e.file);
    d.put(wholeOf(v1), v1, "z-old");
    ASSERT_TRUE(install().what == StartEnd::Restart);
    normal(v1, "rolled-back");
}

// The old system was back whole when the power went, and system.bak is gone at the next start.
TEST_F(UpdaterTest, TheResultSurvivesACutAfterTheRestore) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    struct Off {};
    ASSERT_TRUE(d.loader() == Boot::Start);
    try {
        Hook h;
        bool restored = false;
        h.write = [&](const std::string& path, uint64_t offset, size_t len) {
            if (path != d.disk) return;
            if (restored && offset + len <= 8 * kMiB) throw Off();   // the record that says so
            restored = restored || (offset == kRootMiB * kMiB + 65536);
        };
        startSystem(d.startOptions());
        ADD_FAILURE() << "not cut";
    } catch (const Off&) {
    }
    unlink(d.left(kBackupName).c_str());
    ASSERT_TRUE(install().what == StartEnd::Restart);
    normal(v1, "rolled-back");
}

// A record that calls the old system longer than its entry must not have the settings written over.
TEST_F(UpdaterTest, ARestoreStaysInsideTheSystemsEntry) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    const Version longer = makeVersion("0.1.0", 9, 300);   // 1.2 MiB; the entry has 1
    writeFile(d.left(kBackupName), longer.root.data(), longer.root.size());
    {
        Disk disk;
        RecordPair p;
        std::string err;
        ASSERT_TRUE(disk.open(d.disk, true, &err) && readRecords(disk, &p, &err));
        p.value.bakSize = longer.root.size();
        p.value.bakSha = shaOf(longer.root);
        ASSERT_TRUE(writeRecords(disk, p.value, &err));
    }
    const Bytes before = readFile(d.disk);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    const Bytes after = readFile(d.disk);
    EXPECT_TRUE(std::equal(before.begin() + 13 * kMiB, before.end(), after.begin() + 13 * kMiB));
}

TEST_F(UpdaterTest, FiveAttemptsThenTheOldSystemGoesBack) {
    prepare(stepOf(v1, v2), v2);
    struct Off {};
    for (int i = 0; i < 5; i++) {
        ASSERT_TRUE(d.loader() == Boot::Start);
        Hook h;
        int writes = 0;
        h.write = [&](const std::string& path, uint64_t, size_t) {
            if (path == d.disk && ++writes == 5) throw Off();   // the two records, then in the system
        };
        bool off = false;
        try {
            startSystem(d.startOptions());
        } catch (const Off&) {
            off = true;
        }
        ASSERT_TRUE(off) << i;
    }
    ASSERT_TRUE(install().what == StartEnd::Restart);
    normal(v1, "not-installed");
}

// A computer or the format page changes the games entry while an update is on its way.
TEST_F(UpdaterTest, OtherEntriesAreTakenAsTheyAreThen) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    const auto retype = [&](const char* type) {
        Disk disk;
        Gpt g;
        std::string err;
        ASSERT_TRUE(disk.open(d.disk, true, &err) && g.load(disk, &err));
        guidFromText(type, &g.entry(6).type);
        ASSERT_TRUE(g.save(disk, &err));
    };
    Guid linuxData;
    guidFromText("0FC63DAF-8483-4772-8E79-3D69D8477DE4", &linuxData);
    {
        Hook h;
        bool once = false;
        h.write = [&](const std::string& path, uint64_t, size_t) {
            if (!once && path == d.left(kNewName)) {
                once = true;
                gIoWatch = nullptr;
                retype("0FC63DAF-8483-4772-8E79-3D69D8477DE4");
                gIoWatch = &h;
            }
        };
        ASSERT_TRUE(thimsy::update::apply(d.opt, file).ok);
        ASSERT_TRUE(once);
    }
    EXPECT_TRUE(d.table().entry(6).type == linuxData);
    install();
    trial(v2);
    ASSERT_TRUE(commit(d.opt).ok);
    EXPECT_TRUE(d.table().entry(6).type == linuxData);
}

TEST_F(UpdaterTest, TwoAtOnce) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    Disk other;
    ASSERT_TRUE(other.open(d.disk, true, nullptr) && other.lock());
    refused(file, "busy");
    EXPECT_EQ("none", settle(d.opt).reason);
}

TEST_F(UpdaterTest, APreparedUpdateWaitsForItsRestart) {
    prepare(stepOf(v1, v2), v2);
    EXPECT_EQ("none", settle(d.opt).reason);   // Nano was started again meanwhile
    EXPECT_TRUE(d.there(kNewName));
    EXPECT_TRUE(d.loader() == Boot::Start);
}

TEST_F(UpdaterTest, AStartSystemThatNeverComesUp) {
    prepare(stepOf(v1, v2), v2);
    for (int i = 0; i < 3; i++) EXPECT_TRUE(d.loader() == Boot::Start);
    normal(v1, "not-installed", "");
}

TEST_F(UpdaterTest, ATableThatIsThereOnce) {
    {
        Disk disk;
        const Bytes zero(33 * 512, 0);
        ASSERT_TRUE(disk.open(d.disk, true, nullptr) && disk.write(512, zero.data(), zero.size(), nullptr));
    }
    EXPECT_TRUE(d.table().fromBackup());
    EXPECT_EQ(0, d.runs(Boot::Normal, {&v1}));
    EXPECT_TRUE(settle(d.opt).ok);
    EXPECT_TRUE(d.clean());
}

// The first start of a written card: D60firstboot replaces the image's GUIDs, makes the games entry, formats it
// and retypes it, beside Nano and with programs that hold no lock of ours. A table saved over one of those steps
// is the older one: with the games entry reserved again, the next start would format the player's drive.
TEST_F(UpdaterTest, ANewCardsTableIsTheFirstStartsAlone) {
    d.asWritten();
    const auto untouched = [&](const char* when) {
        const Bytes before = readFile(d.disk);
        EXPECT_EQ("none", settle(d.opt).reason) << when;
        EXPECT_TRUE(readFile(d.disk) == before) << when;
    };
    // A step of the script: into the primary table alone, so that the two differ as they do on a new card.
    const auto step = [&](const std::function<void(Gpt*)>& change) {
        Disk disk;
        std::string err;
        Gpt g = d.table();
        change(&g);
        Bytes end(33 * 512);
        ASSERT_TRUE(disk.open(d.disk, true, &err) && disk.read(kDiskMiB * kMiB - end.size(), end.data(), end.size(), &err) &&
                    g.save(disk, &err) && disk.write(kDiskMiB * kMiB - end.size(), end.data(), end.size(), &err)) << err;
    };
    untouched("as written");
    step([](Gpt* g) {
        for (size_t n = 1; n <= 5; n++) g->entry(n).unique[7] = 0x40;
    });
    untouched("no games entry yet");
    step([](Gpt* g) { g->entry(6) = Device::entry("games", kTypeReserved, 15, 1); });
    untouched("the games entry is made and not formatted");
    step([](Gpt* g) { guidFromText(kTypeBasic, &g->entry(6).type); });
    untouched("info is still a drive");
    step([](Gpt* g) { guidFromText(kTypeReserved, &g->entry(5).type); });
    EXPECT_EQ("none", settle(d.opt).reason);   // the script has nothing left to write
    EXPECT_TRUE(d.clean());
    EXPECT_EQ("games", d.table().entry(6).name);
}

TEST_F(UpdaterTest, WhenTheFirstStartIsDone) {
    Gpt g = d.table();
    EXPECT_TRUE(firstStartDone(g));
    g.entry(6) = Device::entry("MY DRIVE", kTypeBasic, 15, 1);
    g.entry(5) = Device::entry("info", kTypeBasic, 14, 1);
    EXPECT_TRUE(firstStartDone(g));    // an entry of the user's: the script leaves both alone
    g.entry(3).unique[7] = 0x5a;
    g.entry(3).unique[8] = 0x91;
    EXPECT_FALSE(firstStartDone(g));   // one of the image's GUIDs is left
    Gpt pinned;
    pinned.makeNew(kDiskMiB * kMiB / kSs, kSs, Guid{1, 2, 3, 4, 5, 6, 7, 0x51, 0x92});
    pinned.entry(6) = Device::entry("games", kTypeBasic, 15, 1);
    EXPECT_FALSE(firstStartDone(pinned));   // the card's own GUID
}

TEST_F(UpdaterTest, NoUpdateWhileTheFirstStartIsFinished) {
    const std::string lock = d.root + "/run/thimsy/boot/firstboot.lock", file = d.put(stepOf(v1, v2), v2);
    mkdirs(lock);
    refused(file, "busy");
    ASSERT_EQ(0, rmdir(lock.c_str()));
    Hook h;
    h.write = [&](const std::string& path, uint64_t, size_t) {
        if (path == d.left(kNewName)) mkdirs(lock);   // it begins while the files are made
    };
    const Gpt before = d.table();
    EXPECT_EQ("busy", thimsy::update::apply(d.opt, file).reason);
    EXPECT_FALSE(hasBootNext(d.table()));
    EXPECT_TRUE(before.entry(6).unique == d.table().entry(6).unique);
}

// The menu shows before the games drive is mounted: the two files go once it is, in this start or a later one.
TEST_F(UpdaterTest, FilesOnADriveThatComesLater) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    ASSERT_TRUE(d.loader() == Boot::Normal);
    d.booted(Boot::Normal);
    d.mountGames(false);
    Outcome o = settle(d.opt);
    EXPECT_EQ("rolled-back", o.reason);
    EXPECT_TRUE(o.filesLeft);
    for (int start = 0; start < 2; start++) {
        ASSERT_TRUE(d.loader() == Boot::Normal);
        d.booted(Boot::Normal);
        o = settle(d.opt);
        EXPECT_EQ("none", o.reason);   // it was said
        EXPECT_TRUE(o.filesLeft);
        EXPECT_TRUE(d.there(kBackupName) && d.there(kNewName));
    }
    d.mountGames(true);
    EXPECT_FALSE(settle(d.opt).filesLeft);
    EXPECT_TRUE(d.clean());
    d.mountGames(false);
    const Bytes before = readFile(d.disk);
    EXPECT_FALSE(settle(d.opt).filesLeft);   // no update behind it: no second look
    EXPECT_TRUE(readFile(d.disk) == before);
}

TEST_F(UpdaterTest, FilesLeftByACommitOrAPreparationThatWasCut) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(install().what == StartEnd::Restart);
    trial(v2);
    d.mountGames(false);
    Outcome o = commit(d.opt);
    EXPECT_EQ("installed", o.reason);
    EXPECT_TRUE(o.filesLeft);
    d.mountGames(true);
    EXPECT_FALSE(settle(d.opt).filesLeft);   // still the start on trial, whose update is kept
    EXPECT_TRUE(d.clean());

    struct Off {};
    try {
        Hook h;
        h.write = [&](const std::string& path, uint64_t, size_t) {
            if (path == d.left(kNewName)) throw Off();
        };
        thimsy::update::apply(d.opt, d.put(stepOf(v2, v3), v3));
        ADD_FAILURE() << "not cut";
    } catch (const Off&) {
    }
    d.booted(d.loader());
    d.mountGames(false);
    EXPECT_TRUE(settle(d.opt).filesLeft);
    d.mountGames(true);
    EXPECT_EQ("none", settle(d.opt).reason);
    EXPECT_TRUE(d.clean());
}

// A loader that could not read the record starts the card's system in the middle of an update. What the
// start system needs to go on is not cleared, and no other update begins.
TEST_F(UpdaterTest, ANormalStartInTheMiddleOfAnUpdateClearsNothing) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    prepare(stepOf(v1, v2), v2);
    for (const Step step : {Step::Writing, Step::Trial, Step::Restoring}) {
        {
            Disk disk;
            RecordPair p;
            std::string err;
            ASSERT_TRUE(disk.open(d.disk, true, &err) && readRecords(disk, &p, &err));
            p.value.enter(step);
            ASSERT_TRUE(writeRecords(disk, p.value, &err));
        }
        d.booted(Boot::Normal);
        const Bytes before = readFile(d.disk);
        EXPECT_EQ("none", settle(d.opt).reason);
        EXPECT_EQ("busy", thimsy::update::apply(d.opt, file).reason);
        EXPECT_TRUE(readFile(d.disk) == before) << stepName(step);
        EXPECT_TRUE(d.there(kBackupName) && d.there(kNewName));
    }
}

// A card that was put together from its parts, not from the image, has zeros in the record's two places.
TEST_F(UpdaterTest, ACardThatNeverHadARecord) {
    {
        Disk disk;
        const Bytes zero(512, 0);
        ASSERT_TRUE(disk.open(d.disk, true, nullptr));
        for (const uint64_t at : {kRecordOffsetA, kRecordOffsetB}) ASSERT_TRUE(disk.write(at, zero.data(), zero.size(), nullptr));
    }
    EXPECT_FALSE(d.records().any());
    EXPECT_EQ("none", settle(d.opt).reason);
    EXPECT_EQ(0, d.runs(Boot::Normal, {&v1}));
    wholeWay(stepOf(v1, v2), v2);
}

TEST_F(UpdaterTest, WhichCardIsMeant) {
    prepare(stepOf(v1, v2), v2);
    const uint32_t nonce = d.records().value.nonce;
    Device other(v1), waiting(v1);
    ASSERT_TRUE(thimsy::update::apply(waiting.opt, waiting.put(stepOf(v1, v2), v2)).ok);
    writeText(d.root + "/dev/small", "x");
    std::string language;
    const std::vector<std::string> all = {other.disk, d.disk, waiting.disk, d.root + "/dev/small", d.root + "/dev/none"};
    EXPECT_TRUE(cardsOf(all, nonce, &language) == std::vector<std::string>{d.disk});
    EXPECT_EQ("de-DE", language);
    EXPECT_TRUE(cardsOf({other.disk}, nonce, nullptr).empty());
    // The same card twice: a copy made on a computer.
    const Bytes copy = readFile(d.disk);
    writeFile(d.root + "/dev/copy", copy.data(), copy.size());
    EXPECT_EQ(2u, cardsOf({d.disk, d.root + "/dev/copy"}, nonce, nullptr).size());
}

TEST_F(UpdaterTest, Status) {
    EXPECT_NE(std::string::npos, status(d.opt).find("record.step=idle\n"));
    prepare(stepOf(v1, v2), v2);
    const std::string s = status(d.opt);
    for (const char* want : {"boot.half=a\n", "boot_next=1\n", "tables=same\n", "record.copies=same\n", "record.step=ready\n",
                             "record.version=0.2.0\n", "trial_boot=0\n"}) {
        EXPECT_NE(std::string::npos, s.find(want)) << want << s;
    }
}

namespace {

Prog prog(const std::string& id, uint32_t seed, const std::string& folder = "", const std::string& group = "") {
    return Prog{id, folder.empty() ? id : folder, pattern(3000 + 100 * seed, 400 + seed), group};
}

// Three versions with programs: "ppsspp" never changes, the core changes in the second, "scummvm" in each,
// "old" is in the first alone, "new" comes with the second.
class ProgramsTest : public UpdaterTest {
 protected:
    ProgramsTest() {
        v1.programs = {prog("ppsspp", 1), prog("core-mgba", 2, "retroarch/cores", "retroarch"), prog("retroarch", 3), prog("scummvm", 4), prog("old", 5)};
        v2.programs = {v1.programs[0], prog("core-mgba", 12, "retroarch/cores", "retroarch"), v1.programs[2], prog("scummvm", 14), prog("new", 16)};
        v3.programs = {v1.programs[0], v2.programs[1], v1.programs[2], prog("scummvm", 24), v2.programs[4]};
        install(v1);
    }
    // The device as this version's card leaves it, with its programs.
    void install(const Version& v) {
        d.runningList(v);
        for (const Prog& p : v.programs) writeFile(d.program(p), p.data.data(), p.data.size());
    }
    void take(const Prog& p) { ASSERT_EQ(0, unlink(d.program(p).c_str())) << p.id; }
    static std::set<std::string> files(const std::vector<Prog>& programs, const std::string& but = "") {
        std::set<std::string> out;
        for (const Prog& p : programs) {
            if (p.id != but) out.insert(p.path());
        }
        return out;
    }
    void has(const std::vector<Prog>& programs) {
        for (const Prog& p : programs) EXPECT_TRUE(d.hasProgram(p)) << p.path();
    }
    // The prepared update is installed, starts and is kept.
    void kept(const Version& v) {
        ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
        trial(v);
        d.runningList(v);
        ASSERT_TRUE(commit(d.opt).ok);
        d.opt.version = v.name;
        EXPECT_TRUE(d.clean());
    }
    void rolledBack(const Version& to) {
        ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
        for (int i = 0; i < 3; i++) ASSERT_TRUE(d.loader() == Boot::Trial);
        ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
        normal(to, "rolled-back");
    }
    std::string get(const std::string& file, const std::string& group = "*") {
        const Outcome o = getPrograms(d.opt, file, group);
        EXPECT_EQ(o.ok, o.reason == "done") << o.detail;
        return o.reason;
    }
};

}  // namespace

TEST_F(ProgramsTest, NewFilesBesideTheOldUntilItIsKept) {
    const FileOf f = stepOf(v1, v2);
    ASSERT_EQ(3u, f.programs.size());
    prepare(f, v2);
    has(v1.programs);
    has(v2.programs);
    kept(v2);
    EXPECT_TRUE(d.programFiles() == files(v2.programs));
    has(v2.programs);
    EXPECT_NE(0, access((d.games + "/Linux/opt/old").c_str(), F_OK));   // the folder of a program that is no more
    // And from a whole file.
    prepare(wholeOf(v3), v3);
    kept(v3);
    EXPECT_TRUE(d.programFiles() == files(v3.programs));
}

TEST_F(ProgramsTest, TheNewOnesGoAfterATrialThatFailed) {
    prepare(stepOf(v1, v2), v2);
    rolledBack(v1);
    EXPECT_TRUE(d.programFiles() == files(v1.programs));   // "new" too, whose folder the old list does not have
    has(v1.programs);
}

TEST_F(ProgramsTest, ARemovedProgramStaysAway) {
    take(v1.programs[0]);   // does not change
    take(v1.programs[3]);   // changes
    prepare(wholeOf(v2), v2);
    kept(v2);
    std::set<std::string> want = files(v2.programs, "scummvm");
    want.erase(v1.programs[0].path());
    EXPECT_TRUE(d.programFiles() == want);
}

TEST_F(ProgramsTest, AnEmptyDriveGetsOnlyWhatIsNew) {
    for (const Prog& p : v1.programs) take(p);
    prepare(wholeOf(v2), v2);
    EXPECT_TRUE(d.programFiles() == std::set<std::string>{v2.programs[4].path()});
    kept(v2);
}

TEST_F(ProgramsTest, ADamagedProgramIsRepairedByAWholeFileAndDoesNotStopAStep) {
    const std::string path = d.program(v1.programs[0]);
    writeText(path, "short");
    prepare(stepOf(v1, v2), v2);   // the step does not have it
    EXPECT_EQ(5u, readFile(path).size());
    has({v2.programs.begin() + 1, v2.programs.end()});
    prepare(wholeOf(v2), v2);
    has(v2.programs);
    kept(v2);
}

TEST_F(ProgramsTest, SeveralReleasesAtOnce) {
    d.put(stepOf(v1, v2), v2, "a");
    const std::string last = d.put(stepOf(v2, v3), v3, "b");
    ASSERT_EQ(1u, stepOf(v2, v3).programs.size());   // the core and "new" are in the first step alone
    const Outcome o = thimsy::update::apply(d.opt, last);
    ASSERT_TRUE(o.ok) << o.detail;
    EXPECT_FALSE(d.hasProgram(v2.programs[3]));   // one that was replaced on the way is not copied
    kept(v3);
    EXPECT_TRUE(d.programFiles() == files(v3.programs));
    has(v3.programs);
}

TEST_F(ProgramsTest, WhatIsThereIsNotCopiedAgain) {
    const std::string file = d.put(stepOf(v1, v2), v2);
    ASSERT_TRUE(thimsy::update::apply(d.opt, file).ok);
    int parts = 0;
    Hook h;
    h.write = [&](const std::string& path, uint64_t, size_t) { parts += path.find("Linux/opt") != std::string::npos; };
    ASSERT_TRUE(thimsy::update::apply(d.opt, file).ok);
    EXPECT_EQ(0, parts);
    // Another update instead of the one that waits: the files only that one has go.
    ASSERT_TRUE(thimsy::update::apply(d.opt, d.put(wholeOf(v3), v3)).ok);
    EXPECT_FALSE(d.hasProgram(v2.programs[3]));
    has(v3.programs);
    has(v1.programs);
}

TEST_F(ProgramsTest, AProgramThatIsNotWhatTheListNames) {
    FileOf f = stepOf(v1, v2);
    f.programs[1].second[2000] ^= 1;
    const std::string file = d.put(f, v2);
    EXPECT_EQ("damaged", check(d.opt, file, true).reason);
    const Outcome o = thimsy::update::apply(d.opt, file);
    EXPECT_EQ("damaged", o.reason) << o.detail;
    EXPECT_FALSE(hasBootNext(d.table()));
    EXPECT_TRUE(d.programFiles() == files(v1.programs));   // the ones before it went again
    normal(v1, "none");

    f = wholeOf(v2);
    f.programs.pop_back();
    EXPECT_EQ("damaged", check(d.opt, d.put(f, v2), true).reason);
    f = stepOf(v1, v2);
    f.list.replace(f.list.find("\"format\": 1"), 11, "\"format\": 2");
    EXPECT_EQ("format", thimsy::update::apply(d.opt, d.put(f, v2)).reason);
    Bytes tar = updateBytes(stepOf(v1, v2), v2);
    const std::string list = listOf(v2.programs);
    *(std::search(tar.begin(), tar.end(), list.begin(), list.end()) + 40) ^= 1;
    writeFile(file, tar.data(), tar.size());
    refused(file, "damaged");
}

TEST_F(ProgramsTest, AFullDrive) {
    const std::string whole = d.put(wholeOf(v2), v2);
    const Outcome o = [&] {
        Hook h;
        h.most = kDriveSpare + 100;
        return thimsy::update::apply(d.opt, whole);
    }();
    EXPECT_EQ(0u, o.reason.find("space:18:")) << o.reason;
    EXPECT_TRUE(d.programFiles() == files(v1.programs));
    EXPECT_TRUE(readFile(d.left(kNewName)).empty());
    // What the programs take decides too, in whole clusters: room for the system's two files alone is not enough.
    struct statvfs fs;
    ASSERT_EQ(0, statvfs(d.games.c_str(), &fs));
    uint64_t programs = 0;
    for (const Prog& p : {v2.programs[1], v2.programs[3], v2.programs[4]}) programs += (p.data.size() + fs.f_frsize - 1) / fs.f_frsize * fs.f_frsize;
    const uint64_t system = 4096 + v2.root.size() + kDriveSpare, backup = v1.root.size();
    const auto with = [&](uint64_t most) {
        Hook h;
        h.most = most;
        return thimsy::update::apply(d.opt, whole).reason;
    };
    EXPECT_EQ(0u, with(system + programs - 1).find("space:"));
    EXPECT_EQ("nobackup", with(system + programs));
    EXPECT_EQ("nobackup", with(system + programs + backup - 1));
    EXPECT_EQ("ready", with(system + programs + backup));
}

// Something else fills the drive while the programs are copied.
TEST_F(ProgramsTest, TheDriveFillsUpMeanwhile) {
    signal(SIGXFSZ, SIG_IGN);
    struct rlimit before;
    ASSERT_EQ(0, getrlimit(RLIMIT_FSIZE, &before));
    Outcome o;
    {
        Hook h;
        h.write = [&](const std::string& path, uint64_t, size_t) {
            if (path.find("/scummvm-") == std::string::npos) return;
            struct rlimit none = before;
            none.rlim_cur = 100;
            setrlimit(RLIMIT_FSIZE, &none);
        };
        o = thimsy::update::apply(d.opt, d.put(stepOf(v1, v2), v2));
        setrlimit(RLIMIT_FSIZE, &before);
    }
    EXPECT_EQ("io", o.reason) << o.detail;
    EXPECT_TRUE(d.programFiles() == files(v1.programs));
    has(v1.programs);
    normal(v1, "none");
}

TEST_F(ProgramsTest, WhatThePlayerPutThereIsLeftAlone) {
    const std::string opt = d.games + "/Linux/opt/";
    const std::vector<std::string> mine = {"notes.txt", "ppsspp/ppsspp.img", "ppsspp/ppsspp-0123456789ab.img.bak", "ppsspp/ppsspp-0123456789AB.img",
                                           "ppsspp/ppsspp-0123456789a.img", "mine/ppsspp-0123456789ab.img", "ppsspp-0123456789ab.img", "ppsspp/.nomedia"};
    for (const std::string& name : mine) writeText(opt + name, "mine");
    const std::vector<std::string> old = {"ppsspp/ppsspp-0123456789ab.img", "ppsspp/ppsspp-0123456789ab.img.part",
                                          "retroarch/cores/core-other-0123456789ab.img", v1.programs[0].path() + ".part"};
    for (const std::string& name : old) writeText(opt + name, "left over");
    EXPECT_EQ("none", settle(d.opt).reason);
    std::set<std::string> want = files(v1.programs);
    want.insert(mine.begin(), mine.end());
    EXPECT_TRUE(d.programFiles() == want);
}

TEST_F(ProgramsTest, WithoutAListNothingIsTouched) {
    const std::set<std::string> before = d.programFiles();
    Version none = v1;
    none.programs.clear();
    d.runningList(none);
    EXPECT_EQ("none", settle(d.opt).reason);
    writeText(d.root + kProgramList, "{\"format\": 2, \"programs\": []}");
    EXPECT_EQ("none", settle(d.opt).reason);
    EXPECT_TRUE(d.programFiles() == before);
}

TEST_F(ProgramsTest, AFolderThatIsALink) {
    mkdirs(d.root + "/elsewhere");
    const std::string folder = d.games + "/Linux/opt/scummvm", victim = "/scummvm-0123456789ab.img";
    writeText(d.root + "/elsewhere" + victim, "x");
    removeTree(folder);
    ASSERT_EQ(0, symlink((d.root + "/elsewhere").c_str(), folder.c_str()));
    EXPECT_EQ("none", settle(d.opt).reason);
    EXPECT_EQ("version", get(d.put(stepOf(v2, v3), v3)));
    EXPECT_EQ("io", get(d.put(wholeOf(v1), v1)));
    EXPECT_EQ(1u, readFile(d.root + "/elsewhere" + victim).size());
    EXPECT_NE(0, access((d.root + "/elsewhere/" + v1.programs[3].path().substr(8)).c_str(), F_OK));
}

TEST_F(ProgramsTest, TheDriveIsNotThereWhenTheUpdateIsKept) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
    trial(v2);
    d.runningList(v2);
    d.mountGames(false);
    EXPECT_TRUE(commit(d.opt).filesLeft);
    d.mountGames(true);
    has(v1.programs);
    EXPECT_FALSE(settle(d.opt).filesLeft);
    EXPECT_TRUE(d.programFiles() == files(v2.programs));
}

// The start system's last way out takes a whole file that has programs in it.
TEST_F(ProgramsTest, TheLastWayOutReadsPastThem) {
    prepare(stepOf(v1, v2), v2);
    ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
    unlink(d.left(kBackupName).c_str());
    for (int i = 0; i < 3; i++) trial(v2);
    ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
    for (int i = 0; i < 3; i++) trial(v2);
    d.put(wholeOf(v1), v1, "whole");
    ASSERT_TRUE(UpdaterTest::install().what == StartEnd::Restart);
    normal(v1, "rolled-back");
    EXPECT_TRUE(d.programFiles() == files(v1.programs));
}

TEST_F(ProgramsTest, GetBack) {
    const std::string whole = d.put(wholeOf(v1), v1);
    EXPECT_EQ("done", get(whole));   // nothing is missing
    for (const Prog& p : v1.programs) take(p);
    std::vector<std::string> said;
    d.opt.progress = [&](const std::string& state, int pct) { said.push_back(state + ":" + std::to_string(pct)); };
    EXPECT_EQ("done", get(whole, "retroarch"));
    d.opt.progress = nullptr;
    EXPECT_EQ("copying:0", said[0]);
    EXPECT_LT(2u, said.size());
    EXPECT_TRUE(d.programFiles() == (std::set<std::string>{v1.programs[1].path(), v1.programs[2].path()}));
    EXPECT_EQ("version", get(d.put(wholeOf(v3), v3, "v3"), "scummvm"));
    EXPECT_EQ("done", get(d.put(wholeOf(v3), v3, "v3"), "ppsspp"));   // the same file in another version's update
    EXPECT_EQ("done", get(whole));
    has(v1.programs);
    EXPECT_TRUE(d.clean());

    // A damaged one, and another version's beside it.
    writeText(d.program(v1.programs[3]), "short");
    writeFile(d.program(v2.programs[3]), v2.programs[3].data.data(), v2.programs[3].data.size());
    EXPECT_EQ("done", get(whole, "scummvm"));
    EXPECT_TRUE(d.programFiles() == files(v1.programs));
    has(v1.programs);

    // One of the right size in which a launch found a bad block.
    Bytes bad = v1.programs[0].data;
    bad[2500] ^= 1;
    writeFile(d.program(v1.programs[0]), bad.data(), bad.size());
    EXPECT_EQ("done", get(whole));
    has(v1.programs);
}

// What the file has is copied, and it is not said that all is there.
TEST_F(ProgramsTest, GetBackFromAFileThatHasOnlySome) {
    for (const Prog& p : v1.programs) take(p);
    EXPECT_EQ("version", get(d.put(wholeOf(v3), v3)));
    EXPECT_TRUE(d.hasProgram(v1.programs[0]));
    EXPECT_FALSE(d.hasProgram(v1.programs[3]));
    EXPECT_EQ("done", get(d.put(wholeOf(v1), v1, "whole")));
    has(v1.programs);
}

TEST_F(ProgramsTest, GetBackWhileAnUpdateWaits) {
    prepare(stepOf(v1, v2), v2);
    take(v1.programs[3]);
    EXPECT_EQ("done", get(d.put(wholeOf(v1), v1, "whole"), "scummvm"));
    has(v1.programs);
    has(v2.programs);   // the other version's are the waiting update's
}

TEST_F(ProgramsTest, WhatGetBackRefuses) {
    const std::string whole = d.put(wholeOf(v1), v1);
    take(v1.programs[3]);
    const std::set<std::string> before = d.programFiles();
    EXPECT_EQ("nofile", get(d.games + "/none.update.tar"));
    writeText(d.games + "/text.update.tar", "hello");
    EXPECT_EQ("damaged", get(d.games + "/text.update.tar"));
    FileOf f = wholeOf(v1);
    f.device = "anbernic-rg353v";
    EXPECT_EQ("device", get(d.put(f, v1, "device")));
    f = wholeOf(v1);
    f.kind = "both";
    EXPECT_EQ("format", get(d.put(f, v1, "kind")));
    f = wholeOf(v1);
    f.programs[3].second[7] ^= 1;
    EXPECT_EQ("damaged", get(d.put(f, v1, "changed")));
    EXPECT_EQ("version", get(d.put(wholeOf(v2), v2, "v2"), "scummvm"));
    {
        Hook h;
        h.most = 1000;
        EXPECT_EQ(0u, get(whole).find("space:17:17"));
    }
    d.mountGames(false);
    EXPECT_EQ("nodrive", get(whole));
    d.mountGames(true);
    {
        Disk other;
        ASSERT_TRUE(other.open(d.disk, true, nullptr) && other.lock());
        EXPECT_EQ("busy", get(whole));
    }
    mkdirs(d.root + "/run/thimsy/boot/firstboot.lock");
    EXPECT_EQ("busy", get(whole));
    ASSERT_EQ(0, rmdir((d.root + "/run/thimsy/boot/firstboot.lock").c_str()));
    EXPECT_TRUE(d.programFiles() == before);
    EXPECT_EQ("done", get(whole));
}

TEST(ProgramListTest, Refusals) {
    const Prog p = prog("ppsspp", 1);
    const std::string good = listOf({p, prog("core-mgba", 2, "retroarch/cores", "retroarch")});
    ProgramList list;
    std::string err;
    ASSERT_TRUE(parseProgramList(good, &list, &err)) << err;
    ASSERT_EQ(2u, list.programs.size());
    EXPECT_EQ(p.path(), list.programs[0].path());
    EXPECT_EQ("retroarch", list.programs[1].group);
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string s = good;
        const size_t at = s.find(from);
        EXPECT_NE(std::string::npos, at) << from;
        return parseProgramList(s.replace(at, from.size(), to), &list, &err);
    };
    EXPECT_TRUE(with("\"format\": 1,", "\"format\": 1, \"later\": {},"));
    EXPECT_FALSE(with("\"format\": 1", "\"format\": 2"));
    EXPECT_FALSE(with("retroarch/cores", "../../roms"));
    EXPECT_FALSE(with("retroarch/cores", "/etc"));
    EXPECT_FALSE(with("retroarch/cores", "a/b/c"));
    EXPECT_FALSE(with("\"folder\": \"ppsspp\"", "\"folder\": \"\""));
    EXPECT_FALSE(with("\"file\": \"ppsspp-", "\"file\": \"../x-"));
    EXPECT_FALSE(with("\"id\": \"ppsspp\"", "\"id\": \"core-mgba\""));
    EXPECT_FALSE(with("\"size\": 3100", "\"size\": -1"));
    EXPECT_FALSE(with("\"sha256\": \"", "\"sha256\": \"Z"));
    EXPECT_FALSE(parseProgramList("[]", &list, &err));
    EXPECT_FALSE(parseProgramList("", &list, &err));
}

// The files tools/mkupdate.py writes, a step and a whole one, install.
TEST_F(UpdaterTest, FilesOfTheReleaseTool) {
    const char* python = getenv("THIMSY_PYTHON");
    if (!python || !*python) GTEST_SKIP() << "no THIMSY_PYTHON";
    const std::string dir = d.root + "/made";
    v1.programs = {prog("ppsspp", 1), prog("core-mgba", 2, "retroarch/cores", "retroarch")};
    v2.programs = {v1.programs[0], prog("core-mgba", 12, "retroarch/cores", "retroarch")};
    for (const Version* v : {&v1, &v2}) {
        writeText(dir + "/" + v->name + ".programs/programs.json", listOf(v->programs));
        for (const Prog& p : v->programs) writeFile(dir + "/" + v->name + ".programs/opt/" + p.path(), p.data.data(), p.data.size());
        writeFile(dir + "/" + v->name + ".boot", v->boot.data(), v->boot.size());
        writeFile(dir + "/" + v->name + ".root", v->root.data(), v->root.size());
        const std::string cmd = std::string(python) + " -B " + getenv("THIMSY_UPDATE_SRC") + "/tools/mkupdate.py whole --layout rk3566-1 --device " +
                                d.opt.device + " --family rk3566 --version " + v->name + " --boot " + dir + "/" + v->name + ".boot --root " +
                                dir + "/" + v->name + ".root --programs " + dir + "/" + v->name + ".programs --out " + dir + "/" + v->name + ".update.tar >/dev/null";
        ASSERT_EQ(0, system(cmd.c_str())) << cmd;
    }
    const std::string cmd = std::string(python) + " -B " + getenv("THIMSY_UPDATE_SRC") + "/tools/mkupdate.py step --from " + dir +
                            "/0.1.0.update.tar --to " + dir + "/0.2.0.update.tar --out " + dir + "/step.update.tar >/dev/null";
    ASSERT_EQ(0, system(cmd.c_str())) << cmd;
    Device e(v1);
    d.runningList(v1);
    for (const Prog& p : v1.programs) writeFile(d.program(p), p.data.data(), p.data.size());
    EXPECT_TRUE(check(d.opt, dir + "/0.2.0.update.tar", true).ok);
    EXPECT_TRUE(check(d.opt, dir + "/step.update.tar", true).ok);
    ASSERT_TRUE(thimsy::update::apply(e.opt, dir + "/0.2.0.update.tar").ok);
    const Outcome o = thimsy::update::apply(d.opt, dir + "/step.update.tar");
    ASSERT_TRUE(o.ok) << o.detail;
    for (const Device* x : {&d, &e}) EXPECT_TRUE(x->hasProgram(v2.programs[0]) && x->hasProgram(v2.programs[1]));
    install();
    trial(v2);
}
