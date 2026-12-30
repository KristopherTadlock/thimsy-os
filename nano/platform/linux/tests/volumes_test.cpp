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

// The Linux Volumes (Volumes.h): volumes.json as thimsy-session writes it (linux/docs/session.md;
// the files in data/ are the session's own output, see data/README), and the answers given from it
// on a scratch /storage, with the property store's serial key driving the re-reads. Since
// CU-ESDE-STORE also the default store (G1: the boot card's games drive) and a card's aliases
// (G2: StorePathsCard.h and the seam's shared rules), over linux/tests/fixtures/card's cards, and
// the seam's Linux file (StorePaths.cpp) over an installed platform's Volumes.

#include "Volumes.h"

#include "StorePathsCard.h"
#include "platform/seams/StorePaths.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using nanolinux::VolumeEntry;

#ifndef PLAT_TEST_DATA_DIR
#error "platform.mk defines PLAT_TEST_DATA_DIR"
#endif

namespace {

void writeText(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// One volumes.json entry as the session writes it (VolumeManager::toJson's member order).
std::string entry(const std::string& id, const std::string& state, const std::string& path, const std::string& kind,
                  bool bootDisk = false, bool readOnly = false) {
    return "    {\n      \"id\": \"" + id + "\",\n      \"state\": \"" + state + "\",\n      \"path\": \"" + path +
           "\",\n      \"media_rw\": \"/mnt/media_rw/" + id + "\",\n      \"dev\": \"/dev/mmcblk1p1\",\n" +
           "      \"disk\": \"mmcblk1\",\n      \"partition\": 1,\n      \"fs\": \"vfat\",\n      \"label\": \"L\",\n" +
           "      \"kind\": \"" + kind + "\",\n      \"boot_disk\": " + (bootDisk ? "true" : "false") +
           ",\n      \"read_only\": " + (readOnly ? "true" : "false") + ",\n      \"size_bytes\": 1024\n    }";
}

// The same entry with an ext4 drive's "ownership" member, which the session writes after size_bytes.
std::string withOwnership(std::string e, const std::string& ownership) {
    const std::string tail = "\"size_bytes\": 1024\n    }";
    const size_t at = e.find(tail);
    if (at != std::string::npos)
        e.replace(at, tail.size(), "\"size_bytes\": 1024,\n      \"ownership\": \"" + ownership + "\"\n    }");
    return e;
}

std::string doc(const std::vector<std::string>& entries) {
    std::string s = "{\n  \"version\": 1,\n  \"volumes\": [";
    for (size_t i = 0; i < entries.size(); ++i) s += (i ? ",\n" : "\n") + entries[i];
    return s + (entries.empty() ? "]\n}\n" : "\n  ]\n}\n");
}

// A scratch /storage with drive folders, the session's file, and its own property store. Every
// folder listed in `mounts` counts as a mount (isMount), as a real drive's st_dev would make it.
class VolumesTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
        storage = dir / "storage";
        ASSERT_EQ(mkdir(storage.c_str(), 0755), 0);
        file = dir / "volumes.json";
        marks = dir / "boot";
    }

    std::unique_ptr<nanoplat::Volumes> make() {
        nanolinux::VolumesOptions o;
        o.file = file;
        o.storageDir = storage;
        o.isMount = [this](const std::string& p) { return mounts.count(p) != 0; };
        o.bootMarksDir = marks;   // not there unless a test makes it: no first scan to wait for
        o.uptime = [this] { return uptime; };
        return nanolinux::makeVolumes(o);
    }

    std::string drive(const std::string& id) {
        const std::string p = storage + "/" + id;
        mkdir(p.c_str(), 0755);
        mounts.insert(p);
        return p;
    }

    void publish(const std::vector<std::string>& entries) {
        writeText(file, doc(entries));
        property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    }

    // One of data/'s files, as the session wrote it.
    void load(const char* name) {
        const std::string text = compat_test::readFile(std::string(PLAT_TEST_DATA_DIR) + "/" + name);
        ASSERT_FALSE(text.empty()) << name;   // else "nothing is in" would pass
        writeText(file, text);
        property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    }

    compat_test::ScratchDir dir;
    std::string storage, file, marks;
    std::set<std::string> mounts;
    int serial = 0;
    double uptime = 20.0;   // the seconds since boot the Volumes read
};

}  // namespace

TEST(VolumesJson, TheContractsExample) {
    // linux/docs/session.md's example, as written there.
    const char* text = R"({
  "version": 1,
  "volumes": [
    {
      "id": "9602-C755",
      "state": "mounted",
      "path": "/storage/9602-C755",
      "media_rw": "/mnt/media_rw/9602-C755",
      "dev": "/dev/mmcblk1p5",
      "disk": "mmcblk1",
      "partition": 5,
      "fs": "exfat",
      "label": "THIMSY",
      "kind": "sd",
      "boot_disk": true,
      "read_only": false,
      "size_bytes": 60129542144
    }
  ],
  "wrong_table": ["mmcblk2"]
})";
    std::vector<VolumeEntry> v;
    std::string err;
    ASSERT_TRUE(nanolinux::parseVolumesJson(text, &v, &err)) << err;
    ASSERT_EQ(v.size(), 1u);   // a card that shows nothing is the session's to say, not a drive
    EXPECT_EQ(v[0].id, "9602-C755");
    EXPECT_EQ(v[0].state, "mounted");
    EXPECT_EQ(v[0].path, "/storage/9602-C755");
    EXPECT_EQ(v[0].mediaRw, "/mnt/media_rw/9602-C755");
    EXPECT_EQ(v[0].fs, "exfat");
    EXPECT_EQ(v[0].label, "THIMSY");
    EXPECT_EQ(v[0].kind, "sd");
    EXPECT_TRUE(v[0].bootDisk);
    EXPECT_FALSE(v[0].readOnly);
}

TEST(VolumesJson, ErrorsAndUnknownMembers) {
    std::vector<VolumeEntry> v;
    std::string err;
    EXPECT_TRUE(nanolinux::parseVolumesJson(R"({"version": 1, "volumes": [], "later": {"x": 1}})", &v, &err)) << err;
    EXPECT_TRUE(v.empty());
    ASSERT_TRUE(nanolinux::parseVolumesJson(
            R"({"version": 1, "volumes": [{"id": "", "state": "no_id", "error": "the filesystem has no usable serial"}]})",
            &v, &err)) << err;
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].state, "no_id");
    const char* bad[] = {
        "", "[]", "{\"volumes\": []}", "{\"version\": 2, \"volumes\": []}", "{\"version\": \"1\", \"volumes\": []}",
        "{\"version\": 1}", "{\"version\": 1, \"volumes\": {}}", "{\"version\": 1, \"volumes\": [3]}",
        "{\"version\": 1, \"volumes\": [{\"id\": 3}]}", "{\"version\": 1, \"volumes\": [{\"read_only\": \"no\"}]}",
        "{\"version\": 1, \"volumes\": [],}",
    };
    for (const char* t : bad) {
        std::vector<VolumeEntry> keep(1);
        err.clear();
        EXPECT_FALSE(nanolinux::parseVolumesJson(t, &keep, &err)) << t;
        EXPECT_FALSE(err.empty()) << t;
        EXPECT_EQ(keep.size(), 1u) << t;   // left alone on failure
    }
}

// Every file in data/ is thimsy-session's own volumes.json (its E2E run, data/README): each parses,
// and each entry's fields are those of the contract.
TEST(VolumesJson, TheSessionsOwnFiles) {
    const std::string dataDir = PLAT_TEST_DATA_DIR;
    DIR* d = opendir(dataDir.c_str());
    ASSERT_TRUE(d != nullptr) << dataDir;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > 5 && n.compare(0, 8, "volumes-") == 0 && n.compare(n.size() - 5, 5, ".json") == 0)
            names.push_back(n);
    }
    closedir(d);
    ASSERT_FALSE(names.empty()) << dataDir;
    const std::set<std::string> states = {"checking", "mounted", "ejected", "check_failed",
                                          "mount_failed", "unsupported", "no_id", "duplicate"};
    const std::set<std::string> kinds = {"sd", "usb", "virtio", "other"};
    size_t entries = 0;
    for (const std::string& n : names) {
        std::vector<VolumeEntry> v;
        std::string err;
        ASSERT_TRUE(nanolinux::parseVolumesJson(compat_test::readFile(dataDir + "/" + n), &v, &err)) << n << ": " << err;
        for (const VolumeEntry& e : v) {
            ++entries;
            EXPECT_TRUE(states.count(e.state) == 1) << n << ": " << e.state;
            EXPECT_TRUE(kinds.count(e.kind) == 1) << n << ": " << e.kind;
            if (e.id.empty()) continue;
            EXPECT_TRUE(nanolinux::looksLikeVolumeId(e.id)) << n << ": " << e.id;
            EXPECT_EQ(e.path, "/storage/" + e.id) << n;
            EXPECT_EQ(e.mediaRw, "/mnt/media_rw/" + e.id) << n;
        }
    }
    EXPECT_GT(entries, 0u);
}

// The session's E2E run, file by file: the boot card's games drive being checked, then mounted, the
// second card ejected, then the games drive pulled. The folders are taken as mounts here (isMount);
// cardRoot() needs writable folders and is left to the scratch tests below.
TEST_F(VolumesTest, TheSessionsOwnFilesAnswered) {
    mounts = {"/storage/9602-C755", "/storage/1234-ABCD"};
    auto v = make();
    load("volumes-e2e-00-boot.json");
    EXPECT_TRUE(v->absent("1234-ABCD"));
    EXPECT_FALSE(v->present("1234-ABCD"));
    load("volumes-e2e-01-coldplug.json");
    EXPECT_TRUE(v->present("1234-ABCD"));
    EXPECT_TRUE(v->isSlot("/storage/1234-ABCD"));
    load("volumes-e2e-02-games-checking.json");
    EXPECT_FALSE(v->present("9602-C755"));
    EXPECT_FALSE(v->absent("9602-C755"));
    EXPECT_FALSE(v->isSlot("/storage/9602-C755"));
    load("volumes-e2e-03-games-mounted.json");
    EXPECT_TRUE(v->present("9602-C755"));
    EXPECT_TRUE(v->isSlot("/storage/9602-C755"));
    load("volumes-e2e-04-ejected.json");
    EXPECT_TRUE(v->present("9602-C755"));
    EXPECT_FALSE(v->present("1234-ABCD"));
    EXPECT_TRUE(v->absent("1234-ABCD"));
    load("volumes-e2e-05-pulled.json");
    EXPECT_FALSE(v->present("9602-C755"));
    EXPECT_TRUE(v->absent("9602-C755"));
}

TEST(VolumesJson, VolumeIds) {
    EXPECT_TRUE(nanolinux::looksLikeVolumeId("9602-C755"));
    EXPECT_TRUE(nanolinux::looksLikeVolumeId("1234-abcd"));
    EXPECT_TRUE(nanolinux::looksLikeVolumeId("0f3c2a9e-5b1d-4c6e-8a7f-112233445566"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("emulated"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("thimsy"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("12345-678"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("9602-C75G"));
    EXPECT_TRUE(nanolinux::looksLikeVolumeId("01D7A5B2C3E4F506"));   // NTFS
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("01D7A5B2C3E4F50G"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId("01D7A5B2C3E4F5061"));
    EXPECT_FALSE(nanolinux::looksLikeVolumeId(""));
}

TEST_F(VolumesTest, NothingWithoutTheFile) {
    auto v = make();
    EXPECT_EQ(v->cardRoot(), "");
    EXPECT_FALSE(v->present("9602-C755"));
    EXPECT_TRUE(v->absent("9602-C755"));
    EXPECT_TRUE(v->writableFolders("", "").empty());
    // The file appears without a serial bump (a failed read is tried again on the next call).
    const std::string p = drive("9602-C755");
    writeText(file, doc({entry("9602-C755", "mounted", p, "sd", true)}));
    EXPECT_EQ(v->cardRoot(), p);
}

TEST_F(VolumesTest, CardRootPrefersTheSlotThenTheBootCard) {
    const std::string usb = drive("0000-0001"), sd2 = drive("AAAA-0002"), boot = drive("BBBB-0003");
    auto v = make();
    publish({entry("0000-0001", "mounted", usb, "usb"), entry("AAAA-0002", "mounted", sd2, "sd"),
             entry("BBBB-0003", "mounted", boot, "sd", true)});
    EXPECT_EQ(v->cardRoot(), boot);
    publish({entry("0000-0001", "mounted", usb, "usb"), entry("AAAA-0002", "mounted", sd2, "sd")});
    EXPECT_EQ(v->cardRoot(), sd2);
    publish({entry("0000-0001", "mounted", usb, "usb")});
    EXPECT_EQ(v->cardRoot(), usb);
    EXPECT_TRUE(v->isSlot(sd2) == false);   // no longer listed
    EXPECT_FALSE(v->isSlot(usb));
}

// The slot's card is the card even when the system runs from a USB drive; of two cards in slots the
// first by path, however they are listed; and one Nano may not write to is passed over.
TEST_F(VolumesTest, CardRootAmongTheOthers) {
    const std::string usb = drive("0000-0001"), a = drive("AAAA-0002"), b = drive("BBBB-0003");
    auto v = make();
    publish({entry("0000-0001", "mounted", usb, "usb", true), entry("BBBB-0003", "mounted", b, "sd"),
             entry("AAAA-0002", "mounted", a, "sd")});
    EXPECT_EQ(v->cardRoot(), a);
    ASSERT_EQ(chmod(a.c_str(), 0555), 0);
    if (access(a.c_str(), W_OK) != 0) {   // root may write anyway
        EXPECT_EQ(v->cardRoot(), b);
    }
}

// The card for the emulators' files (CU-CARD-FILES): the boot disk's games drive, a USB stick's too, before a
// card in a slot; with neither, cardRoot()'s. Why there is none is said: still checked, or in and not writable.
TEST_F(VolumesTest, TheEmulatorsCard) {
    const std::string usb = drive("0000-0001"), slot = drive("AAAA-0002"), boot = drive("BBBB-0003");
    auto v = make();
    publish({});
    EXPECT_EQ(v->emulatorCard().path, "");
    EXPECT_FALSE(v->emulatorCard().readOnly);
    publish({entry("0000-0001", "mounted", usb, "usb", true), entry("AAAA-0002", "mounted", slot, "sd")});
    EXPECT_EQ(v->cardRoot(), slot);
    EXPECT_EQ(v->emulatorCard().path, usb);
    publish({entry("AAAA-0002", "mounted", slot, "sd"), entry("BBBB-0003", "mounted", boot, "sd", true)});
    EXPECT_EQ(v->emulatorCard().path, boot);
    publish({entry("0000-0001", "mounted", usb, "usb"), entry("AAAA-0002", "mounted", slot, "sd")});
    EXPECT_EQ(v->emulatorCard().path, slot);   // an install on the internal storage with a card
    EXPECT_FALSE(v->emulatorCard().onItsWay || v->emulatorCard().readOnly);
    // The boot card's games drive is checked longer than another card: not the answer yet.
    publish({entry("AAAA-0002", "mounted", slot, "sd"), entry("BBBB-0003", "checking", boot, "sd", true)});
    EXPECT_EQ(v->emulatorCard().path, slot);
    EXPECT_TRUE(v->emulatorCard().onItsWay);
    publish({entry("AAAA-0002", "checking", slot, "sd"), entry("BBBB-0003", "mounted", boot, "sd", true)});
    EXPECT_FALSE(v->emulatorCard().onItsWay);   // nothing comes before it
    publish({entry("BBBB-0003", "mounted", boot, "sd", true, /*readOnly=*/true)});
    EXPECT_EQ(v->emulatorCard().path, "");
    EXPECT_TRUE(v->emulatorCard().readOnly);
    publish({entry("BBBB-0003", "checking", boot, "sd", true)});
    EXPECT_EQ(v->emulatorCard().path, "");
    EXPECT_TRUE(v->emulatorCard().onItsWay);
    publish({entry("0000-0001", "mounted", usb, "usb", false, true)});   // only a stick: nothing to tell
    EXPECT_FALSE(v->emulatorCard().readOnly);
}

// What Nano reads by default is what thimsy-session writes: the names are written out in both programs.
TEST(VolumesJson, TheDefaultsAreTheSessions) {
    const std::string src = std::string(PLAT_TEST_DATA_DIR) + "/../../../../../linux/src/thimsy-session/src";
    const std::string session = compat_test::readFile(src + "/Session.cpp");
    const std::string policy = compat_test::readFile(src + "/core/VolumePolicy.h");
    nanolinux::VolumesOptions o;
    EXPECT_NE(session.find("kVolumesJson = \"" + o.file + "\";"), std::string::npos) << o.file;
    EXPECT_NE(session.find("kKeyVolumesSerial = \"" + o.serialKey + "\";"), std::string::npos) << o.serialKey;
    EXPECT_NE(policy.find("storageDir = \"" + o.storageDir + "\";"), std::string::npos) << o.storageDir;
}

TEST_F(VolumesTest, OnlyMountedWritableDrivesCount) {
    const std::string a = drive("AAAA-0001"), b = drive("BBBB-0002"), c = drive("CCCC-0003"), d = drive("DDDD-0004");
    mounts.erase(d);   // listed as mounted, but its folder is the data partition's (pulled, not yet rewritten)
    auto v = make();
    publish({entry("AAAA-0001", "checking", a, "sd"), entry("BBBB-0002", "mounted", b, "sd", false, true),
             entry("CCCC-0003", "ejected", c, "sd"), entry("DDDD-0004", "mounted", d, "sd")});
    EXPECT_EQ(v->cardRoot(), "");   // b is read-only
    EXPECT_FALSE(v->present("AAAA-0001"));
    EXPECT_TRUE(v->present("BBBB-0002"));
    EXPECT_FALSE(v->present("CCCC-0003"));
    EXPECT_FALSE(v->present("DDDD-0004"));
    EXPECT_FALSE(v->absent("AAAA-0001"));   // being checked: in
    EXPECT_FALSE(v->absent("BBBB-0002"));
    EXPECT_TRUE(v->absent("CCCC-0003"));    // ejected: out, as vold removes /storage/<id>
    EXPECT_TRUE(v->absent("DDDD-0004"));
    EXPECT_TRUE(v->absent("EEEE-0005"));    // never listed
    EXPECT_TRUE(v->isSlot(b));
    EXPECT_FALSE(v->isSlot(a));
}

// Two clones attached at once share an id, and with it a folder: the session mounts one and lists
// the other as "duplicate", in the order of their device names. Whichever comes first, the answers
// are the mounted one's (a card's emulator folder and ROM seeding were passed over when it was second).
TEST_F(VolumesTest, OfTwoClonesTheMountedOneAnswers) {
    const std::string card = drive("AAAA-0001");
    ASSERT_EQ(mkdir((card + "/ES-DE").c_str(), 0755), 0);
    const std::string used = entry("AAAA-0001", "mounted", card, "sd");
    const std::string waits = entry("AAAA-0001", "duplicate", card, "usb");
    const std::vector<std::string> folders = {card + "/ES-DE"};
    auto v = make();
    for (const bool usedFirst : {true, false}) {
        if (usedFirst) publish({used, waits});
        else publish({waits, used});
        EXPECT_TRUE(v->present("AAAA-0001")) << usedFirst;
        EXPECT_FALSE(v->absent("AAAA-0001")) << usedFirst;
        EXPECT_TRUE(v->rawMounted("AAAA-0001")) << usedFirst;
        EXPECT_TRUE(v->isSlot(card)) << usedFirst;
        EXPECT_EQ(v->cardRoot(), card) << usedFirst;
        EXPECT_EQ(v->writableFolders("", "/ES-DE"), folders) << usedFirst;
    }
    // The slot's card waits while its clone on USB is used: what is mounted there is not the slot's.
    publish({entry("AAAA-0001", "duplicate", card, "sd"), entry("AAAA-0001", "mounted", card, "usb")});
    EXPECT_TRUE(v->rawMounted("AAAA-0001"));
    EXPECT_FALSE(v->isSlot(card));
}

TEST_F(VolumesTest, ReadsAgainOnlyWhenTheKeyChanges) {
    const std::string a = drive("AAAA-0001"), b = drive("BBBB-0002");
    auto v = make();
    publish({entry("AAAA-0001", "mounted", a, "sd")});
    EXPECT_TRUE(v->present("AAAA-0001"));
    writeText(file, doc({entry("BBBB-0002", "mounted", b, "sd")}));   // no bump: not read yet
    EXPECT_TRUE(v->present("AAAA-0001"));
    EXPECT_FALSE(v->present("BBBB-0002"));
    property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    EXPECT_FALSE(v->present("AAAA-0001"));
    EXPECT_TRUE(v->present("BBBB-0002"));
    // A broken write is not believed: nothing is in until a good one.
    writeText(file, "{\"version\": 1, \"volumes\": [");
    property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    EXPECT_FALSE(v->present("BBBB-0002"));
    writeText(file, doc({entry("BBBB-0002", "mounted", b, "sd")}));
    EXPECT_TRUE(v->present("BBBB-0002"));   // retried without a bump after the failure
}

TEST_F(VolumesTest, WritableFoldersOnTheOtherDrives) {
    const std::string a = drive("AAAA-0001"), b = drive("BBBB-0002"), c = drive("CCCC-0003");
    ASSERT_EQ(mkdir((a + "/ES-DE").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((b + "/ES-DE").c_str(), 0755), 0);
    writeText(c + "/ES-DE", "a file, not a folder");
    auto v = make();
    publish({entry("AAAA-0001", "mounted", a, "sd"), entry("BBBB-0002", "mounted", b, "usb"),
             entry("CCCC-0003", "mounted", c, "sd"), entry("DDDD-0004", "ejected", storage + "/DDDD-0004", "sd")});
    std::vector<std::string> want = {a + "/ES-DE", b + "/ES-DE"};
    EXPECT_EQ(v->writableFolders("", "/ES-DE"), want);
    want = {b + "/ES-DE"};
    EXPECT_EQ(v->writableFolders("AAAA-0001", "/ES-DE"), want);
    EXPECT_TRUE(v->writableFolders("AAAA-0001", "/nope").empty());
}

TEST_F(VolumesTest, OtherFoldersOfStorageAskTheFilesystem) {
    ASSERT_EQ(mkdir((storage + "/thimsy").c_str(), 0755), 0);
    auto v = make();
    publish({});
    EXPECT_TRUE(v->present("thimsy"));
    EXPECT_FALSE(v->absent("thimsy"));
    EXPECT_FALSE(v->present("nothing"));
    EXPECT_TRUE(v->absent("nothing"));
}

// Without the test's isMount: a listed drive whose folder is on /storage's own filesystem is not in
// (plan 7.3's st_dev check); one on another filesystem is.
TEST_F(VolumesTest, TheDefaultMountCheckComparesDevices) {
    const std::string same = storage + "/AAAA-0001";
    ASSERT_EQ(mkdir(same.c_str(), 0755), 0);
    nanolinux::VolumesOptions o;
    o.file = file;
    o.storageDir = storage;
    auto v = nanolinux::makeVolumes(o);
    struct stat proc, here;
    const bool other = stat("/proc", &proc) == 0 && stat(storage.c_str(), &here) == 0 && proc.st_dev != here.st_dev;
    publish({entry("AAAA-0001", "mounted", same, "sd"), entry("BBBB-0002", "mounted", "/proc", "sd")});
    EXPECT_FALSE(v->present("AAAA-0001"));
    EXPECT_TRUE(v->absent("AAAA-0001"));
    if (other) {
        EXPECT_TRUE(v->present("BBBB-0002"));
    }
}

TEST_F(VolumesTest, TheObserverGoesWithTheObject) {
    const std::string a = drive("AAAA-0001");
    {
        auto v = make();
        publish({entry("AAAA-0001", "mounted", a, "sd")});
        EXPECT_TRUE(v->present("AAAA-0001"));
    }
    publish({});   // the destroyed object's observer is gone: nothing to crash on
    auto v = make();
    EXPECT_FALSE(v->present("AAAA-0001"));
}

// --- ext2/3/4 drives and the take-ownership request (OA-29) -------------------------------------

TEST(VolumesJson, TheOwnershipMember) {
    std::vector<VolumeEntry> v;
    std::string err;
    ASSERT_TRUE(nanolinux::parseVolumesJson(
            doc({withOwnership(entry("0b1c2d3e-0000-4000-8000-00000000abcd", "mounted",
                                     "/storage/0b1c2d3e-0000-4000-8000-00000000abcd", "usb"),
                               "needs_decision"),
                 entry("1234-ABCD", "mounted", "/storage/1234-ABCD", "sd")}),
            &v, &err)) << err;
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0].ownership, "needs_decision");
    EXPECT_TRUE(nanolinux::needsOwnershipDecision(v[0]));
    EXPECT_EQ(v[1].ownership, "");
    EXPECT_FALSE(nanolinux::needsOwnershipDecision(v[1]));
    v[0].state = "ejected";
    EXPECT_FALSE(nanolinux::needsOwnershipDecision(v[0]));
    v[0].state = "mounted";
    v[0].ownership = "idmapped";
    EXPECT_FALSE(nanolinux::needsOwnershipDecision(v[0]));
    EXPECT_FALSE(nanolinux::readOnlyForNano(v[0]));
    // Declined, or a filesystem error: read-only, but nothing to ask.
    for (const char* o : {"declined", "fs_error"}) {
        v[0].ownership = o;
        EXPECT_FALSE(nanolinux::needsOwnershipDecision(v[0])) << o;
        EXPECT_TRUE(nanolinux::readOnlyForNano(v[0])) << o;
    }
    v[0].ownership = "needs_decision";
    EXPECT_TRUE(nanolinux::readOnlyForNano(v[0]));
    v[0].state = "ejected";
    EXPECT_FALSE(nanolinux::readOnlyForNano(v[0]));
    std::vector<VolumeEntry> keep(1);
    EXPECT_FALSE(nanolinux::parseVolumesJson(R"({"version": 1, "volumes": [{"ownership": 1}]})", &keep, &err));
}

TEST(VolumesJson, TheTakeOwnershipRequest) {
    EXPECT_EQ(nanolinux::takeOwnershipVerb("0b1c2d3e-0000-4000-8000-00000000abcd"),
              "take-ownership:0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_EQ(nanolinux::takeOwnershipVerb("1234-ABCD"), "take-ownership:1234-ABCD");
    EXPECT_EQ(nanolinux::takeOwnershipVerb("../etc"), "");
    EXPECT_EQ(nanolinux::takeOwnershipVerb(""), "");
    std::vector<std::string> sent;
    auto send = [&sent](const std::string& verb) { sent.push_back(verb); };
    EXPECT_TRUE(nanolinux::requestTakeOwnership("0b1c2d3e-0000-4000-8000-00000000abcd", send));
    EXPECT_FALSE(nanolinux::requestTakeOwnership("thimsy", send));
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], "take-ownership:0b1c2d3e-0000-4000-8000-00000000abcd");
}

TEST(VolumesJson, TheKeepReadOnlyRequest) {
    EXPECT_EQ(nanolinux::keepReadOnlyVerb("0b1c2d3e-0000-4000-8000-00000000abcd"),
              "keep-read-only:0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_EQ(nanolinux::keepReadOnlyVerb("../etc"), "");
    std::vector<std::string> sent;
    auto send = [&sent](const std::string& verb) { sent.push_back(verb); };
    EXPECT_TRUE(nanolinux::requestKeepReadOnly("0b1c2d3e-0000-4000-8000-00000000abcd", send));
    EXPECT_FALSE(nanolinux::requestKeepReadOnly("thimsy", send));
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0], "keep-read-only:0b1c2d3e-0000-4000-8000-00000000abcd");
}

TEST_F(VolumesTest, TheDefaultRequestUsesNanosSequence) {
    property_set("sys.thimsy.session.request", "41:sleep");
    EXPECT_TRUE(nanolinux::requestTakeOwnership("1234-ABCD"));
    char value[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.session.request", value, "");
    EXPECT_STREQ(value, "42:take-ownership:1234-ABCD");
}

TEST_F(VolumesTest, ADriveAwaitingTheDecisionIsNotWritable) {
    const std::string ext = drive("0b1c2d3e-0000-4000-8000-00000000abcd"), fat = drive("AAAA-0001");
    ASSERT_EQ(mkdir((ext + "/ES-DE").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((fat + "/ES-DE").c_str(), 0755), 0);
    auto v = make();
    publish({withOwnership(entry("0b1c2d3e-0000-4000-8000-00000000abcd", "mounted", ext, "sd"), "needs_decision"),
             entry("AAAA-0001", "mounted", fat, "usb")});
    EXPECT_EQ(v->cardRoot(), fat);   // the slot's drive is read-only for now
    EXPECT_TRUE(v->present("0b1c2d3e-0000-4000-8000-00000000abcd"));   // in, readable
    std::vector<std::string> want = {fat + "/ES-DE"};
    EXPECT_EQ(v->writableFolders("", "/ES-DE"), want);
    // Taken: the session lists it as nano's.
    publish({withOwnership(entry("0b1c2d3e-0000-4000-8000-00000000abcd", "mounted", ext, "sd"), "nano"),
             entry("AAAA-0001", "mounted", fat, "usb")});
    EXPECT_EQ(v->cardRoot(), ext);
    want = {ext + "/ES-DE", fat + "/ES-DE"};
    std::vector<std::string> got = v->writableFolders("", "/ES-DE");
    std::sort(got.begin(), got.end());
    std::sort(want.begin(), want.end());
    EXPECT_EQ(got, want);
}

TEST_F(VolumesTest, DeclinedAndBrokenDrivesAreNotWritable) {
    const std::string ext = drive("0b1c2d3e-0000-4000-8000-00000000abcd"), fat = drive("AAAA-0001");
    ASSERT_EQ(mkdir((ext + "/ES-DE").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((fat + "/ES-DE").c_str(), 0755), 0);
    auto v = make();
    for (const char* o : {"declined", "fs_error"}) {
        publish({withOwnership(entry("0b1c2d3e-0000-4000-8000-00000000abcd", "mounted", ext, "sd"), o),
                 entry("AAAA-0001", "mounted", fat, "usb")});
        EXPECT_EQ(v->cardRoot(), fat) << o;
        std::vector<std::string> want = {fat + "/ES-DE"};
        EXPECT_EQ(v->writableFolders("", "/ES-DE"), want) << o;
        EXPECT_TRUE(v->present("0b1c2d3e-0000-4000-8000-00000000abcd")) << o;   // in, readable
    }
}

// --- The card emulator files are kept on (W37-storage) --------------------------------------------

// emuCardWaiting's probes: the drive's own mount is its listed path, it counts as mounted only while
// it is in use, and a launch waits only for an "sd" drive that is on its way.
TEST_F(VolumesTest, TheCardProbes) {
    const std::string card = drive("AAAA-0001"), usb = drive("0000-0002"), late = drive("BBBB-0003");
    mounts.erase(late);   // listed mounted, but its folder is not a mount yet
    auto v = make();
    publish({});
    EXPECT_EQ(v->rawRoot("AAAA-0001"), storage + "/AAAA-0001");   // not listed: /storage/<id>
    EXPECT_FALSE(v->rawMounted("AAAA-0001"));
    EXPECT_FALSE(v->slotVolumePresent());   // before the first scan nothing is listed: no wait

    publish({entry("AAAA-0001", "checking", card, "sd"), entry("0000-0002", "mounted", usb, "usb")});
    EXPECT_EQ(v->rawRoot("AAAA-0001"), card);
    EXPECT_FALSE(v->rawMounted("AAAA-0001"));
    EXPECT_TRUE(v->rawMounted("0000-0002"));
    EXPECT_TRUE(v->slotVolumePresent());    // the card is being checked: worth a wait

    publish({entry("AAAA-0001", "mounted", card, "sd"), entry("0000-0002", "mounted", usb, "usb")});
    EXPECT_TRUE(v->rawMounted("AAAA-0001"));
    EXPECT_FALSE(v->slotVolumePresent());   // mounted: nothing left on its way

    publish({entry("BBBB-0003", "mounted", late, "sd")});
    EXPECT_FALSE(v->rawMounted("BBBB-0003"));
    EXPECT_TRUE(v->slotVolumePresent());    // listed mounted before its mount shows
    EXPECT_FALSE(v->rawMounted("AAAA-0001"));   // pulled: no longer listed

    // A USB drive on its way, or a card that will not mount by itself, is no reason to wait.
    for (const char* state : {"ejected", "check_failed", "mount_failed", "unsupported", "no_id", "duplicate"}) {
        publish({entry("AAAA-0001", state, card, "sd"), entry("0000-0002", "checking", usb, "usb")});
        EXPECT_FALSE(v->slotVolumePresent()) << state;
        EXPECT_FALSE(v->rawMounted("AAAA-0001")) << state;
    }
    EXPECT_FALSE(v->rawMounted(""));
}

// Linux has no FUSE layer under /storage: links to a card's folders always name /storage/<id>.
TEST_F(VolumesTest, NoDirectMount) {
    const std::string card = drive("AAAA-0001");
    auto v = make();
    publish({entry("AAAA-0001", "mounted", card, "sd")});
    EXPECT_FALSE(v->directMountOk("AAAA-0001"));
    EXPECT_FALSE(v->directMountOk("CCCC-0009"));
}

// The session's E2E files: the boot card's games drive being checked is worth a wait, mounted it is
// the card's own mount, pulled it is neither.
TEST_F(VolumesTest, TheSessionsOwnFilesForTheCardWait) {
    mounts = {"/storage/9602-C755", "/storage/1234-ABCD"};
    auto v = make();
    load("volumes-e2e-02-games-checking.json");
    EXPECT_FALSE(v->rawMounted("9602-C755"));
    EXPECT_TRUE(v->slotVolumePresent());
    load("volumes-e2e-03-games-mounted.json");
    EXPECT_TRUE(v->rawMounted("9602-C755"));
    EXPECT_EQ(v->rawRoot("9602-C755"), "/storage/9602-C755");
    load("volumes-e2e-05-pulled.json");
    EXPECT_FALSE(v->rawMounted("9602-C755"));
}

// --- The default store (G1) and a card's aliases (G2); CU-ESDE-STORE ------------------------------

namespace {

const std::string kCube = "00000000-0000-0000-0000-000000000001";

// linux/tests/fixtures/card, from data/ (nano/platform/linux/tests/data): five folders up is the repo.
std::string cardFixtures() { return std::string(PLAT_TEST_DATA_DIR) + "/../../../../../linux/tests/fixtures/card"; }

void copyTree(const std::string& from, const std::string& to) {
    struct stat st;
    ASSERT_EQ(stat(from.c_str(), &st), 0) << from;
    if (!S_ISDIR(st.st_mode)) {
        writeText(to, compat_test::readFile(from));
        return;
    }
    mkdir(to.c_str(), 0755);
    DIR* d = opendir(from.c_str());
    ASSERT_TRUE(d != nullptr) << from;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(d);
    for (const std::string& n : names) copyTree(from + "/" + n, to + "/" + n);
}

void makePath(const std::string& path) {
    for (size_t i = 1; i < path.size(); ++i)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}

bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// Another platform's Volumes: Linux's default-store rule does not apply to it.
class OtherVolumes : public nanoplat::Volumes {
 public:
    std::string cardRoot() override { return "/storage/BBBB-0003"; }
    bool isSlot(const std::string&) override { return true; }
    bool present(const std::string&) override { return true; }
    bool absent(const std::string&) override { return false; }
    std::vector<std::string> writableFolders(const std::string&, const std::string&) override { return {}; }
    std::string rawRoot(const std::string& id) override { return "/storage/" + id; }
    bool rawMounted(const std::string&) override { return true; }
    bool slotVolumePresent() override { return false; }
    bool directMountOk(const std::string&) override { return false; }
};

}  // namespace

// ROM seeding's readiness on Linux (review fix for #53; the EmulatorPaths seam's romSeedReady): the
// session's list has been read and no drive is still on its way. A USB drive counts as much as the
// card (a system's folder may be on either), and a drive that will not mount by itself holds nothing up.
TEST_F(VolumesTest, DrivesSettled) {
    const std::string card = drive("AAAA-0001"), usb = drive("0000-0002"), late = drive("BBBB-0003");
    mounts.erase(late);   // listed mounted, but its folder is not a mount yet
    auto v = make();
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // no list yet: the session has not written one
    publish({});
    EXPECT_TRUE(nanolinux::drivesSettled(*v));    // read, no drive: internal storage only

    publish({entry("AAAA-0001", "checking", card, "sd"), entry("0000-0002", "mounted", usb, "usb")});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // the card is being checked
    publish({entry("AAAA-0001", "mounted", card, "sd"), entry("0000-0002", "checking", usb, "usb")});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // so is a USB drive
    publish({entry("AAAA-0001", "mounted", card, "sd"), entry("0000-0002", "mounted", usb, "usb")});
    EXPECT_TRUE(nanolinux::drivesSettled(*v));

    publish({entry("BBBB-0003", "mounted", late, "sd")});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // listed mounted before its mount shows
    mounts.insert(late);
    EXPECT_TRUE(nanolinux::drivesSettled(*v));    // the mount is looked at again each time

    for (const char* state : {"ejected", "check_failed", "mount_failed", "unsupported", "no_id", "duplicate"}) {
        publish({entry("AAAA-0001", state, card, "sd"), entry("0000-0002", "mounted", usb, "usb")});
        EXPECT_TRUE(nanolinux::drivesSettled(*v)) << state;
    }

    // A list that cannot be read is no list.
    writeText(file, "not json");
    property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    EXPECT_FALSE(nanolinux::drivesSettled(*v));
    publish({});
    EXPECT_TRUE(nanolinux::drivesSettled(*v));

    OtherVolumes other;   // another platform's Volumes: not Linux's list
    EXPECT_FALSE(nanolinux::drivesSettled(other));

    // The rule by itself.
    const auto never = [](const VolumeEntry&) { return false; };
    EXPECT_TRUE(nanolinux::drivesSettledIn({}, never));
    VolumeEntry e;
    e.state = "mounted";
    EXPECT_FALSE(nanolinux::drivesSettledIn({e}, never));
    EXPECT_TRUE(nanolinux::drivesSettledIn({e}, [](const VolumeEntry&) { return true; }));
}

// Review round 2, S1: the session writes an empty list at its start and hears of the drives only
// when the deferred services run, after Nano's first frame (D10cards; on a first boot D60firstboot
// makes the games drive later still). Until the session sets sys.thimsy.boot.deferred_done --
// when it reaps rcD, after reading the uevents that were waiting -- the list is not "the drives",
// whatever it holds: an empty one read then made ROM seeding run as for a device with no games
// drive. rcD's deferred-done breadcrumb alone is not enough: it is written before the session's
// loop has read D60firstboot's event.
TEST_F(VolumesTest, DrivesSettledWaitsForTheBootsFirstScan) {
    const std::string card = drive("AAAA-0001");
    ASSERT_EQ(mkdir(marks.c_str(), 0755), 0);   // S00base's folder: this boot leaves breadcrumbs
    auto v = make();
    publish({});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // the session's first list, before any scan
    writeText(marks + "/deferred-start", "12.50\n");
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // rcD runs: D10cards, then the rest
    publish({entry("AAAA-0001", "checking", card, "sd", true)});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));
    publish({entry("AAAA-0001", "mounted", card, "sd", true)});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // mounted, but rcD has not finished (D60firstboot)
    writeText(marks + "/deferred-done", "19.75\n");
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // rcD done, but the session has not read its events yet
    property_set("sys.thimsy.boot.deferred_done", "1");
    EXPECT_TRUE(nanolinux::drivesSettled(*v));
    // Once scanned, scanned: the list alone decides from then on, whatever becomes of the signals.
    unlink((marks + "/deferred-done").c_str());
    property_set("sys.thimsy.boot.deferred_done", "0");
    publish({entry("AAAA-0001", "checking", card, "sd", true)});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));
    publish({entry("AAAA-0001", "mounted", card, "sd", true)});
    EXPECT_TRUE(nanolinux::drivesSettled(*v));

    // A device with no drive at all: ready when rcD has finished, with the list still empty.
    property_set("sys.thimsy.boot.deferred_done", "1");
    auto none = make();
    publish({});
    EXPECT_TRUE(nanolinux::drivesSettled(*none));
    property_set("sys.thimsy.boot.deferred_done", "0");
    auto unscanned = make();
    EXPECT_FALSE(nanolinux::drivesSettled(*unscanned));
    writeText(marks + "/deferred-done", "19.75\n");
    EXPECT_FALSE(nanolinux::drivesSettled(*unscanned));   // the breadcrumb alone is not the signal
    property_set("sys.thimsy.boot.deferred_done", "1");
    EXPECT_TRUE(nanolinux::drivesSettled(*unscanned));
    unlink((marks + "/deferred-done").c_str());
    property_set("sys.thimsy.boot.deferred_done", "0");

    // An rcD that never finishes (killed, or a script that hangs) holds the list back for
    // kDeferredGiveUpSec after its start, not for the whole boot.
    auto late = make();
    uptime = 12.5 + nanolinux::kDeferredGiveUpSec;
    EXPECT_FALSE(nanolinux::drivesSettled(*late));
    uptime += 1;
    EXPECT_TRUE(nanolinux::drivesSettled(*late));
    // Without deferred-start there is no clock to give up by.
    unlink((marks + "/deferred-start").c_str());
    auto unstarted = make();
    EXPECT_FALSE(nanolinux::drivesSettled(*unstarted));

    // The rule by itself.
    nanolinux::DeferredMarks m;
    EXPECT_TRUE(nanolinux::firstScanDoneIn(m));    // no folder: nothing here writes breadcrumbs
    m.folder = true;
    EXPECT_FALSE(nanolinux::firstScanDoneIn(m));   // rcD has not started
    m.startedAt = 12.5;
    m.now = 30;
    EXPECT_FALSE(nanolinux::firstScanDoneIn(m));
    m.done = true;
    EXPECT_FALSE(nanolinux::firstScanDoneIn(m));   // rcD's breadcrumb: the session may not have read yet
    m.sessionDone = true;
    EXPECT_TRUE(nanolinux::firstScanDoneIn(m));    // the session reaped rcD and read its events
    m.sessionDone = false;
    m.done = false;
    m.now = 12.5 + nanolinux::kDeferredGiveUpSec + 0.5;
    EXPECT_TRUE(nanolinux::firstScanDoneIn(m));
    m.startedAt = -1;
    EXPECT_FALSE(nanolinux::firstScanDoneIn(m));   // an unreadable stamp is no start
}

// BOOT-1500: the games drive is there already, so the session says the drives are listed while rcD still
// waits for the menu with its other scripts.
TEST_F(VolumesTest, TheGamesScanDoesNotWaitForTheRestOfTheDeferredServices) {
    const std::string card = drive("AAAA-0001");
    ASSERT_EQ(mkdir(marks.c_str(), 0755), 0);
    writeText(marks + "/deferred-start", "2.08\n");
    property_set("sys.thimsy.boot.deferred_done", "0");
    property_set("sys.thimsy.boot.drives_scanned", "0");
    auto v = make();
    publish({entry("AAAA-0001", "checking", card, "sd", true)});
    EXPECT_FALSE(nanolinux::drivesSettled(*v));
    property_set("sys.thimsy.boot.drives_scanned", "1");
    EXPECT_FALSE(nanolinux::drivesSettled(*v));   // listed, and still being checked
    publish({entry("AAAA-0001", "mounted", card, "sd", true)});
    EXPECT_TRUE(nanolinux::drivesSettled(*v));
    property_set("sys.thimsy.boot.drives_scanned", "0");
}

TEST(VolumesJson, TheBootCardsGamesDrive) {
    std::vector<VolumeEntry> list(4);
    list[0] = {"AAAA-0002", "mounted", "/storage/AAAA-0002", "", "vfat", "", "sd", false, false, ""};
    list[1] = {"CCCC-0003", "mounted", "/storage/CCCC-0003", "", "exfat", "", "sd", true, false, ""};
    list[2] = {"BBBB-0004", "mounted", "/storage/BBBB-0004", "", "exfat", "", "sd", true, false, ""};
    list[3] = {"0000-0001", "mounted", "/storage/0000-0001", "", "vfat", "", "usb", false, false, ""};
    auto all = [](const std::string&) { return true; };
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, all), "/storage/BBBB-0004");   // boot disk only; first by path
    list[2].readOnly = true;
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, all), "/storage/CCCC-0003");
    list[1].fs = "ext4";
    list[1].ownership = "needs_decision";
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, all), "");
    list[1].ownership = "nano";
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, all), "/storage/CCCC-0003");
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, [](const std::string&) { return false; }), "");   // not a mount
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, nullptr), "");
    list[1].state = "checking";
    EXPECT_EQ(nanolinux::bootGamesDriveIn(list, all), "");
}

// CU-FOLDERS-1: the boot card alone is one row, not the system's folders or the card's second name.
TEST(VolumesJson, TheFolderBrowserOpensOnTheDrives) {
    using Paths = std::vector<std::string>;
    auto all = [](const std::string&) { return true; };
    const VolumeEntry boot{"BBBB-0004", "mounted", "/storage/BBBB-0004", "", "exfat", "", "sd", true, false, ""};
    const VolumeEntry slot2{"AAAA-0002", "mounted", "/storage/AAAA-0002", "", "vfat", "", "sd", false, false, ""};
    VolumeEntry usb{"0000-0001", "mounted", "/storage/0000-0001", "", "vfat", "", "usb", false, false, ""};
    EXPECT_EQ(nanolinux::browseRootsIn({boot}, all), (Paths{"/storage/BBBB-0004"}));
    EXPECT_EQ(nanolinux::browseRootsIn({usb, slot2, boot}, all),
              (Paths{"/storage/BBBB-0004", "/storage/0000-0001", "/storage/AAAA-0002"}));
    usb.readOnly = true;   // its games can still be read
    EXPECT_EQ(nanolinux::browseRootsIn({usb, boot}, all), (Paths{"/storage/BBBB-0004", "/storage/0000-0001"}));
    usb.state = "checking";
    EXPECT_EQ(nanolinux::browseRootsIn({usb, boot}, all), (Paths{"/storage/BBBB-0004"}));
    // No games drive: internal storage, so that the list is never empty.
    EXPECT_EQ(nanolinux::browseRootsIn({}, all), (Paths{"/storage/emulated/0"}));
    EXPECT_EQ(nanolinux::browseRootsIn({slot2}, all), (Paths{"/storage/emulated/0", "/storage/AAAA-0002"}));
    EXPECT_EQ(nanolinux::browseRootsIn({boot}, [](const std::string&) { return false; }), (Paths{"/storage/emulated/0"}));
}

// G1: the boot card's games drive's ES-DE folder is made and named; slot 2's card, a USB drive, a drive
// being checked or pulled, and a read-only one are not, and nothing is made on the data partition.
TEST_F(VolumesTest, TheDefaultStoreIsTheBootCardsGamesDrive) {
    const std::string usb = drive("0000-0001"), slot2 = drive("AAAA-0002"), boot = drive("BBBB-0003");
    auto v = make();
    publish({entry("0000-0001", "mounted", usb, "usb"), entry("AAAA-0002", "mounted", slot2, "sd"),
             entry("BBBB-0003", "mounted", boot, "sd", true)});
    EXPECT_EQ(v->cardRoot(), boot);
    EXPECT_EQ(nanolinux::bootGamesDrive(*v), boot);
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), boot + "/ES-DE");
    EXPECT_TRUE(isDir(boot + "/ES-DE"));
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), boot + "/ES-DE");   // there already: named again
    EXPECT_FALSE(isDir(slot2 + "/ES-DE"));
    EXPECT_FALSE(isDir(usb + "/ES-DE"));

    publish({entry("AAAA-0002", "mounted", slot2, "sd"), entry("BBBB-0003", "checking", boot, "sd", true)});
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), "");
    publish({entry("AAAA-0002", "mounted", slot2, "sd")});
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), "");
    EXPECT_FALSE(isDir(slot2 + "/ES-DE"));
    publish({entry("BBBB-0003", "mounted", boot, "sd", true, true)});
    EXPECT_EQ(nanolinux::bootGamesDrive(*v), "");

    // Listed mounted, but its folder is the data partition's (pulled, the list not yet rewritten).
    const std::string pulled = drive("CCCC-0004");
    mounts.erase(pulled);
    publish({entry("CCCC-0004", "mounted", pulled, "sd", true)});
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), "");
    EXPECT_FALSE(isDir(pulled + "/ES-DE"));

    // A file where the folder would go: no store there.
    const std::string blocked = drive("DDDD-0005");
    writeText(blocked + "/ES-DE", "a file, not a folder");
    publish({entry("DDDD-0005", "mounted", blocked, "sd", true)});
    EXPECT_EQ(nanolinux::defaultStoreFolder(*v), "");

    OtherVolumes other;
    EXPECT_EQ(nanolinux::bootGamesDrive(other), "");
    EXPECT_EQ(nanolinux::defaultStoreFolder(other), "");
}

TEST(StorePathsRules, VolumeIdsOfPaths) {
    using namespace nanoseam::storepaths;
    std::string rest;
    EXPECT_EQ(volumeIdOf("/storage/9602-C755/ROMs/psx", "/storage", &rest), "9602-C755");
    EXPECT_EQ(rest, "/ROMs/psx");
    EXPECT_EQ(volumeIdOf("/storage/9602-C755", "/storage", &rest), "9602-C755");
    EXPECT_EQ(rest, "");
    EXPECT_EQ(volumeIdOf("/mnt/media_rw/" + kCube + "/x", "/storage", &rest), kCube);
    EXPECT_EQ(rest, "/x");
    EXPECT_EQ(volumeIdOf("/storage/emulated/0/ROMs", "/storage", &rest), "");
    EXPECT_EQ(volumeIdOf("/storage/self/primary/ROMs", "/storage", &rest), "");
    EXPECT_EQ(volumeIdOf("/data/media/0/ROMs", "/storage", &rest), "");
    EXPECT_EQ(volumeIdOf("/mnt/shares/nas/ROMs", "/storage", &rest), "");
    EXPECT_EQ(volumeIdOf("/storagex/9602-C755/x", "/storage", &rest), "");
    EXPECT_EQ(volumeIdOf("/mnt/media_rw/9602-C755/x", "/tmp/s", &rest), "");   // the legacy form only on a device
    EXPECT_EQ(volumeIdOf("/tmp/s/9602-C755/x", "/tmp/s", &rest), "9602-C755");
    EXPECT_TRUE(androidIndexId(kCube));
    EXPECT_TRUE(androidIndexId("00000000-0000-0000-0000-00000000000a"));
    EXPECT_FALSE(androidIndexId("9602-C755"));
    EXPECT_FALSE(androidIndexId("0f3c2a9e-5b1d-4c6e-8a7f-112233445566"));
    EXPECT_FALSE(androidIndexId("00000000-0000-0000-0000-00000000000g"));
    EXPECT_TRUE(sameVolumeId("1234-abcd", "1234-ABCD"));
    EXPECT_FALSE(sameVolumeId("1234-ABCD", "1234-ABCE"));
    EXPECT_TRUE(volumeIdShape("1234-abcd"));
    EXPECT_TRUE(volumeIdShape("01D7A5B2C3E4F506"));   // NTFS
    EXPECT_FALSE(volumeIdShape("01D7A5B2C3E4F50/"));
    EXPECT_FALSE(volumeIdShape("emulated"));
}

TEST(StorePathsRules, CubeIdsFoundInText) {
    std::vector<std::string> ids;
    nanoseam::storepaths::androidIndexIdsIn(
            "<string name=\"ROMDirectory\" value=\"/storage/" + kCube + "/ROMs\" />\n"
            "/storage/00000000-0000-0000-0000-00000000000A/Homebrew/x.nes\n"
            "CurrentDirectory = /storage/" + kCube + "\n"
            "/storage/00000000-0000-0000-0000-0000000000012/thirteen digits\n"
            "/mnt/media_rw/00000000-0000-0000-0000-000000000003/x\n"
            "/storage/9602-C755/ROMs\n"
            "{\"rom\": \"/storage/00000000-0000-0000-0000-000000000004\"}",
            &ids);
    const std::vector<std::string> want = {kCube, "00000000-0000-0000-0000-00000000000A",
                                           "00000000-0000-0000-0000-000000000004",
                                           "00000000-0000-0000-0000-000000000003"};
    EXPECT_EQ(ids, want);
}

TEST(StorePathsRules, PathsMoveOntoTheCard) {
    using nanoseam::storepaths::ontoCard;
    const std::vector<std::string> aliases = {kCube};
    const std::string card = "/storage/9602-C755";
    EXPECT_EQ(ontoCard("/storage/" + kCube + "/Homebrew/demo.nes", "/storage", card, aliases),
              card + "/Homebrew/demo.nes");
    EXPECT_EQ(ontoCard("/mnt/media_rw/" + kCube + "/ROMs", "/storage", card, aliases), card + "/ROMs");
    EXPECT_EQ(ontoCard("/storage/" + kCube, "/storage", card, aliases), card);
    const std::string other = "/storage/00000000-0000-0000-0000-000000000002/x";
    EXPECT_EQ(ontoCard(other, "/storage", card, aliases), other);   // not this card's: a missing volume
    EXPECT_EQ(ontoCard("/storage/emulated/0/x", "/storage", card, aliases), "/storage/emulated/0/x");
    EXPECT_EQ(ontoCard("", "/storage", card, aliases), "");
}

TEST(CardAliases, CardJson) {
    using nanolinux::storecard::aliasesFromCardJson;
    std::vector<std::string> ids;
    ASSERT_TRUE(aliasesFromCardJson(compat_test::readFile(cardFixtures() + "/linux-written/emulator_config/card.json"), &ids));
    const std::vector<std::string> both = {"9602-C755", kCube};
    EXPECT_EQ(ids, both);
    // Unknown fields are kept out of the way, never refused; bad entries are skipped; each id once.
    ASSERT_TRUE(aliasesFromCardJson(R"({"version": 1, "later": [1], "aliases": [
        {"id": "00000000-0000-0000-0000-000000000001", "kind": "android-index", "new": true},
        {"id": "../etc", "kind": "serial"}, {"kind": "serial"}, 7,
        {"id": "00000000-0000-0000-0000-000000000001", "kind": "android-index"}]})", &ids));
    const std::vector<std::string> one = {kCube};
    EXPECT_EQ(ids, one);
    for (const char* bad : {"", "[]", R"({"version": 2, "aliases": []})", R"({"aliases": []})",
                            R"({"version": 1, "aliases": {}})", R"({"version": 1})"}) {
        EXPECT_FALSE(aliasesFromCardJson(bad, &ids)) << bad;
        EXPECT_TRUE(ids.empty()) << bad;
    }
}

// The Cube's card (no card.json): its id comes from the prefixes in its own files (D20(b)). The
// Linux-visited card: from card.json, without the card's own id.
TEST(CardAliases, TheFixtureCards) {
    const std::string cube = cardFixtures() + "/android-cube";
    ASSERT_TRUE(access((cube + "/emulator_config/card.json").c_str(), F_OK) != 0);
    const std::vector<std::string> want = {kCube};
    EXPECT_EQ(nanolinux::storecard::scanCardPrefixes(cube, cube + "/ES-DE"), want);
    EXPECT_EQ(nanolinux::storecard::readCardAliases(cube, "9602-C755", cube + "/ES-DE"), want);
    const std::string visited = cardFixtures() + "/linux-written";
    EXPECT_EQ(nanolinux::storecard::readCardAliases(visited, "9602-C755", visited + "/ES-DE"), want);
    EXPECT_TRUE(nanolinux::storecard::readCardAliases(visited, kCube, visited + "/ES-DE").size() == 1);   // 9602-C755
}

// The scan reads the ES-DE folder's settings, collections and nano/*.json, and emulator_config's text
// configs three folders down, skipping app/; nothing else.
TEST(CardAliases, WhatTheScanReads) {
    compat_test::ScratchDir dir;
    const std::string card = dir / "card", esde = card + "/ES-DE";
    auto put = [&](const std::string& rel, const std::string& id) {
        makePath(card + "/" + rel);
        writeText(card + "/" + rel, "path = /storage/00000000-0000-0000-0000-" + id + "/x\n");
    };
    put("ES-DE/settings/es_settings.xml", "000000000011");
    put("ES-DE/collections/custom-a.cfg", "000000000012");
    put("ES-DE/nano/systems.json", "000000000013");
    put("ES-DE/gamelists/psx/gamelist.xml", "000000000014");      // not read
    put("ES-DE/nano/sub/deep.json", "000000000015");              // not read: nano/ itself only
    put("emulator_config/a/b/c/d.ini", "000000000016");           // three folders down
    put("emulator_config/a/b/c/d/e.ini", "000000000017");         // four: not read
    put("emulator_config/flycast/app/emu.cfg", "000000000018");   // Android's mirror: not read
    put("emulator_config/a/core.bin", "000000000019");            // not a text config
    put("emulator_config/retroarch/retroarch.CFG", "00000000001a");
    // Links are not followed: they may leave the card.
    makePath(dir / "away/x");
    writeText(dir / "away/linked.json", "/storage/00000000-0000-0000-0000-00000000001b/x\n");
    ASSERT_EQ(symlink((dir / "away/linked.json").c_str(), (esde + "/nano/linked.json").c_str()), 0);
    ASSERT_EQ(symlink((dir / "away").c_str(), (card + "/emulator_config/away").c_str()), 0);
    std::vector<std::string> got = nanolinux::storecard::scanCardPrefixes(card, esde);
    std::sort(got.begin(), got.end());
    const std::vector<std::string> want = {"00000000-0000-0000-0000-000000000011", "00000000-0000-0000-0000-000000000012",
                                           "00000000-0000-0000-0000-000000000013", "00000000-0000-0000-0000-000000000016",
                                           "00000000-0000-0000-0000-00000000001a"};
    EXPECT_EQ(got, want);
}

// G2 over the Cube's card as Linux mounts it: names.json's game is found (not pruned), index.json's
// art is under the store's downloaded_media (artOk), the collection's absolute line and ROMDirectory
// name the card; nothing else moves, and nothing does while the card is out.
TEST_F(VolumesTest, TheCubesPathsResolveOnTheCard) {
    const std::string card = drive("9602-C755");
    copyTree(cardFixtures() + "/android-cube", card);
    auto v = make();
    publish({entry("9602-C755", "mounted", card, "sd", true)});
    nanolinux::storecard::AliasCache cache;
    const std::string esde = card + "/ES-DE", cube = storage + "/" + kCube;
    auto canon = [&](const std::string& p, const std::string& foundIn) {
        return nanolinux::storecard::canonicalOn(*v, cache, storage, esde, p, foundIn);
    };
    const std::string crash = cube + "/ROMs/psx/Crash Bandicoot (USA).chd";
    EXPECT_EQ(canon(crash, esde + "/nano"), card + "/ROMs/psx/Crash Bandicoot (USA).chd");
    struct stat st;
    EXPECT_EQ(stat(canon(crash, esde + "/nano").c_str(), &st), 0);
    const std::string media = esde + "/downloaded_media/";
    EXPECT_EQ(canon(cube + "/ES-DE/downloaded_media/psx/covers/Crash Bandicoot (USA).png", esde + "/nano").compare(
                      0, media.size(), media), 0);
    EXPECT_EQ(canon(cube + "/Homebrew/demo.nes", esde), card + "/Homebrew/demo.nes");
    EXPECT_EQ(canon(cube + "/ROMs", esde), card + "/ROMs");
    EXPECT_EQ(canon("/mnt/media_rw/" + kCube + "/ROMs", esde), "/mnt/media_rw/" + kCube + "/ROMs");   // scratch root
    const std::vector<std::string> want = {kCube};
    EXPECT_EQ(nanolinux::storecard::cardAliasesOn(*v, cache, storage, esde, card), want);
    EXPECT_EQ(nanolinux::storecard::cardAliasesOn(*v, cache, storage, esde, card + "/"), want);
    EXPECT_TRUE(nanolinux::storecard::cardAliasesOn(*v, cache, storage, esde, esde).empty());   // not a card root
    // Unchanged: the card's own paths, internal storage, an id that is not this card's, a file not on
    // a card.
    EXPECT_EQ(canon(card + "/ROMs", esde), card + "/ROMs");
    EXPECT_EQ(canon("/data/media/0/ROMs/nes/Thimsy Pack-in.nes", esde + "/nano"), "/data/media/0/ROMs/nes/Thimsy Pack-in.nes");
    const std::string other = storage + "/00000000-0000-0000-0000-000000000002/x";
    EXPECT_EQ(canon(other, esde), other);
    EXPECT_EQ(canon(crash, "/data/system/nano_scrape"), crash);
    // A mounted volume of that id is itself.
    const std::string real = drive(kCube);
    publish({entry("9602-C755", "mounted", card, "sd", true), entry(kCube, "mounted", real, "usb")});
    EXPECT_EQ(canon(crash, esde + "/nano"), crash);
    // The card out: nothing moves.
    publish({});
    EXPECT_EQ(canon(crash, esde + "/nano"), crash);
    EXPECT_TRUE(nanolinux::storecard::cardAliasesOn(*v, cache, storage, esde, card).empty());
}

// card.json is read before the scan, and read again when it changes.
TEST_F(VolumesTest, CardJsonAliasesAndTheirChanges) {
    const std::string card = drive("9602-C755");
    copyTree(cardFixtures() + "/linux-written", card);
    auto v = make();
    publish({entry("9602-C755", "mounted", card, "sd", true)});
    nanolinux::storecard::AliasCache cache;
    const std::string esde = card + "/ES-DE", two = "00000000-0000-0000-0000-000000000002";
    auto canon = [&](const std::string& p) {
        return nanolinux::storecard::canonicalOn(*v, cache, storage, esde, p, esde);
    };
    EXPECT_EQ(canon(storage + "/" + kCube + "/ROMs"), card + "/ROMs");
    EXPECT_EQ(canon(storage + "/" + two + "/ROMs"), storage + "/" + two + "/ROMs");
    writeText(card + "/emulator_config/card.json",
              "{\"version\": 1, \"aliases\": [{\"id\": \"" + two + "\", \"kind\": \"android-index\", \"platform\": \"android\"}]}\n");
    EXPECT_EQ(canon(storage + "/" + two + "/ROMs"), card + "/ROMs");
    EXPECT_EQ(canon(storage + "/" + kCube + "/ROMs"), storage + "/" + kCube + "/ROMs");   // card.json wins over the scan
    // A card.json of another version is not read: the scan stands in (the Cube's id in es_settings.xml).
    writeText(card + "/emulator_config/card.json", "{\"version\": 2, \"aliases\": []}\n");
    EXPECT_EQ(canon(storage + "/" + kCube + "/ROMs"), card + "/ROMs");
}

// Nano rewrites es_settings.xml itself (a collection saved, a scraper key, ROMDirectory): only that
// file is scanned again and its new ids are added; the ids found before stay, and the rest of the
// card (collections, nano/*.json, emulator_config) is not read again. card.json changing reads the
// whole card again, and with card.json's aliases an es_settings.xml change reads nothing.
TEST(CardAliases, ASettingsChangeScansOnlyThatFile) {
    compat_test::ScratchDir dir;
    const std::string card = dir / "9602-C755", esde = card + "/ES-DE";
    copyTree(cardFixtures() + "/android-cube", card);
    nanolinux::storecard::AliasCache cache;
    const std::string two = "00000000-0000-0000-0000-000000000002", three = "00000000-0000-0000-0000-000000000003";
    std::vector<std::string> want = {kCube};
    EXPECT_EQ(cache.get(card, "9602-C755", esde), want);
    // A new id in names.json alone: not read while nothing the cache stats changed.
    writeText(esde + "/nano/names.json",
              "{\"version\": 1, \"items\": [{\"rom\": \"/storage/" + two + "/x.nes\", \"name\": \"X\"}]}\n");
    EXPECT_EQ(cache.get(card, "9602-C755", esde), want);
    // es_settings.xml rewritten without the Cube's id and with another: that id is added, the Cube's is
    // kept, and names.json's is still not read.
    writeText(esde + "/settings/es_settings.xml",
              "<?xml version=\"1.0\"?>\n<string name=\"ROMDirectory\" value=\"/storage/" + three + "/ROMs\" />\n"
              "<string name=\"CollectionSystemsCustom\" value=\"\" />\n");
    want = {kCube, three};
    EXPECT_EQ(cache.get(card, "9602-C755", esde), want);
    // card.json made: the whole card is read again, and card.json's aliases are the card's.
    writeText(card + "/emulator_config/card.json",
              "{\"version\": 1, \"aliases\": [{\"id\": \"" + two + "\", \"kind\": \"android-index\"}]}\n");
    want = {two};
    EXPECT_EQ(cache.get(card, "9602-C755", esde), want);
    writeText(esde + "/settings/es_settings.xml",
              "<string name=\"ROMDirectory\" value=\"/storage/" + kCube + "/ROMs\" />\n");
    EXPECT_EQ(cache.get(card, "9602-C755", esde), want);
}

// A card taken out, used in a Cube and put back: its folder and device number are the old ones, and
// neither card.json nor es_settings.xml need have changed. It is read again all the same, so the names
// and art the Cube wrote are found. Another drive coming or going reads nothing.
TEST_F(VolumesTest, ACardPutBackIsReadAgain) {
    const std::string card = drive("9602-C755"), usb = drive("0000-0001");
    const std::string names = card + "/ES-DE/nano/names.json", two = "00000000-0000-0000-0000-000000000002";
    makePath(names);
    auto v = make();
    const std::string in = entry("9602-C755", "mounted", card, "sd");
    nanolinux::storecard::AliasCache cache;
    auto canon = [&](const std::string& p) {
        return nanolinux::storecard::canonicalOn(*v, cache, storage, card + "/ES-DE", p, card + "/ES-DE/nano",
                                                 nanolinux::timesMounted(*v, "9602-C755"));
    };
    const std::string cubes = storage + "/" + kCube + "/ROMs/x.nes", twos = storage + "/" + two + "/ROMs/x.nes";
    publish({in});
    EXPECT_EQ(canon(cubes), cubes);   // never in a Cube so far
    EXPECT_EQ(nanolinux::timesMounted(*v, "9602-C755"), 1u);

    publish({});
    EXPECT_FALSE(v->present("9602-C755"));   // Nano looks about once a second while the store is away
    writeText(names, "{\"items\": [{\"rom\": \"/storage/" + kCube + "/ROMs/x.nes\", \"name\": \"X\"}]}\n");
    publish({in});
    EXPECT_EQ(canon(cubes), card + "/ROMs/x.nes");
    EXPECT_EQ(nanolinux::timesMounted(*v, "9602-C755"), 2u);

    writeText(names, "{\"items\": [{\"rom\": \"/storage/" + two + "/ROMs/x.nes\", \"name\": \"X\"}]}\n");
    publish({in, entry("0000-0001", "mounted", usb, "usb")});
    EXPECT_EQ(canon(twos), twos);
    publish({in});
    EXPECT_EQ(canon(twos), twos);
    EXPECT_EQ(canon(cubes), card + "/ROMs/x.nes");

    EXPECT_EQ(nanolinux::timesMounted(*v, "BBBB-0003"), 0u);
    OtherVolumes other;
    EXPECT_EQ(nanolinux::timesMounted(other, "9602-C755"), 0u);
}

// The store's folder is what persist.gammaos.nano.esde.dir names, whatever it is called: a card's old
// names come from the files there, not from an ES-DE folder at the card's top. With the store elsewhere
// (a folder whose name only begins like the card's is elsewhere too) they come from the latter.
TEST_F(VolumesTest, TheStoreFolderAsSetTellsTheCardsNames) {
    using namespace nanolinux::storecard;
    EXPECT_EQ(storeFolder(), "");
    const std::string card = drive("9602-C755"), two = "00000000-0000-0000-0000-000000000002";
    for (const char* rel : {"/F/ES-DE", "/ES-DE"}) {
        makePath(card + rel + "/nano/names.json");
        writeText(card + rel + "/nano/names.json",
                  "{\"rom\": \"/storage/" + (rel[1] == 'F' ? kCube : two) + "/ROMs/x.nes\"}\n");
    }
    property_set("persist.gammaos.nano.esde.dir", (card + "/F/ES-DE/").c_str());
    ASSERT_EQ(storeFolder(), card + "/F/ES-DE");
    auto v = make();
    publish({entry("9602-C755", "mounted", card, "sd")});
    AliasCache cache;
    std::vector<std::string> want = {kCube};
    EXPECT_EQ(cardAliasesOn(*v, cache, storage, storeFolder(), card), want);
    want = {two};
    for (const std::string& elsewhere : {std::string(), std::string("/data/ES-DE"), card + "0/ES-DE"})
        EXPECT_EQ(cardAliasesOn(*v, cache, storage, elsewhere, card), want) << elsewhere;
}

namespace {

// The process's platform for the seam's Linux file (StorePaths.cpp reads nanoplat::get().volumes):
// installed once (install() takes one platform per process), its volumes set by each test.
nanoplat::Platform& seamPlatform() {
    static nanoplat::Platform* platform = [] {
        std::unique_ptr<nanoplat::Platform> owned(new nanoplat::Platform());
        nanoplat::Platform* raw = owned.get();
        nanoplat::install(std::move(owned));
        return raw;
    }();
    return *platform;
}

// Takes the test's Volumes out of the platform at the end of the test, even after a failed ASSERT:
// they hold the test's isMount, which names the fixture.
struct SeamVolumesReset {
    ~SeamVolumesReset() { seamPlatform().volumes.reset(); }
};

}  // namespace

// The seam's Linux file (StorePaths.cpp): Linux can name a default store, and it is the boot card's
// games drive's ES-DE folder, made when missing; nothing without the platform's Volumes. A path on
// the file's own card, on no card, or read from a file on no card comes back at once, and so does
// one whose card is not mounted. (Its card lookups use the device's /storage, so the aliases
// themselves, and the store's folder they read from persist.gammaos.nano.esde.dir, are tested
// above through StorePathsCard.h with a scratch root.)
TEST_F(VolumesTest, TheSeamsLinuxFile) {
    nanoplat::Platform& platform = seamPlatform();
    SeamVolumesReset resetAtEnd;
    platform.volumes.reset();
    EXPECT_TRUE(nanoseam::hasDefaultStore());
    EXPECT_EQ(nanoseam::defaultStoreDir(), "");
    const std::string cube = "/storage/" + kCube + "/ROMs/psx/Crash Bandicoot (USA).chd";
    EXPECT_EQ(nanoseam::canonicalStorePath(cube, "/storage/9602-C755/ES-DE"), cube);
    EXPECT_TRUE(nanoseam::cardAliases("/storage/9602-C755").empty());

    const std::string boot = drive("BBBB-0003"), slot2 = drive("AAAA-0002");
    platform.volumes = make();
    publish({entry("AAAA-0002", "mounted", slot2, "sd"), entry("BBBB-0003", "mounted", boot, "sd", true)});
    EXPECT_EQ(nanoseam::defaultStoreDir(), boot + "/ES-DE");
    EXPECT_TRUE(isDir(boot + "/ES-DE"));
    EXPECT_FALSE(isDir(slot2 + "/ES-DE"));
    EXPECT_EQ(nanoseam::defaultStoreDir(), boot + "/ES-DE");   // there already: named again

    const std::string own = "/storage/BBBB-0003/ROMs/psx/Crash Bandicoot (USA).chd";
    EXPECT_EQ(nanoseam::canonicalStorePath(own, "/storage/BBBB-0003/ES-DE"), own);
    EXPECT_EQ(nanoseam::canonicalStorePath(own, "/storage/bbbb-0003/ES-DE/nano"), own);   // ids ignore case
    EXPECT_EQ(nanoseam::canonicalStorePath("/data/media/0/ROMs/nes/x.nes", "/storage/BBBB-0003/ES-DE"),
              "/data/media/0/ROMs/nes/x.nes");
    EXPECT_EQ(nanoseam::canonicalStorePath(cube, "/data/system/nano_scrape"), cube);
    EXPECT_EQ(nanoseam::canonicalStorePath(cube, "/storage/9602-C755/ES-DE"), cube);   // that card is not in
    EXPECT_EQ(nanoseam::canonicalStorePath("", "/storage/BBBB-0003/ES-DE"), "");
    EXPECT_TRUE(nanoseam::cardAliases("/storage/9602-C755").empty());
    EXPECT_TRUE(nanoseam::cardAliases("/storage/emulated/0").empty());

    publish({entry("AAAA-0002", "mounted", slot2, "sd")});
    EXPECT_EQ(nanoseam::defaultStoreDir(), "");   // the boot card's drive is out: no default
}

// CU-ONE-COPY-8: on the data partition a theme's zip and files leave no room for the settings.
TEST(StorePathsRules, ASmallDataPartitionPutsThemeSetsOnTheDrive) {
    const uint64_t mb = 1024 * 1024;
    const std::string drive = "/storage/9602-C755/ES-DE/themes";
    EXPECT_TRUE(nanolinux::storecard::setsGoToDrive(114 * mb, drive));
    EXPECT_FALSE(nanolinux::storecard::setsGoToDrive(114 * mb, ""));   // no ES-DE folder, or its card is out
    EXPECT_FALSE(nanolinux::storecard::setsGoToDrive(114 * mb, "/storage/emulated/0/ES-DE/themes"));   // the same partition
    EXPECT_FALSE(nanolinux::storecard::setsGoToDrive(100000 * mb, drive));
    EXPECT_FALSE(nanolinux::storecard::setsGoToDrive(0, drive));
}

// CU-ONE-COPY-14: the first theme load may wait for the store's drive, only while it can still come and the
// boot picture is up.
TEST_F(VolumesTest, TheStoreIsOnItsWayUntilItsDriveIsInOrNoneIsComing) {
    nanoplat::Platform& platform = seamPlatform();
    SeamVolumesReset resetAtEnd;
    platform.volumes.reset();
    struct Keys {
        static void set(const char* dir, const char* shown) {
            property_set("persist.gammaos.nano.esde.dir", dir);
            property_set("sys.thimsy.nano.menu_shown", shown);
        }
        ~Keys() { set("", ""); }
    } keys;
    keys.set("/storage/BBBB-0003/ES-DE", "");
    EXPECT_FALSE(nanoseam::storeOnItsWay());   // no drives to ask
    const std::string boot = drive("BBBB-0003"), usb = drive("0000-0001");
    platform.volumes = make();
    publish({entry("BBBB-0003", "checking", boot, "sd", true)});
    EXPECT_TRUE(nanoseam::storeOnItsWay());
    keys.set("/storage/BBBB-0003/ES-DE", "1");
    EXPECT_FALSE(nanoseam::storeOnItsWay());   // the menu shows
    keys.set("", "");
    EXPECT_FALSE(nanoseam::storeOnItsWay());   // no store on a drive
    keys.set("/storage/emulated/0/ES-DE", "");
    EXPECT_FALSE(nanoseam::storeOnItsWay());
    keys.set("/storage/BBBB-0003/ES-DE", "");
    publish({entry("BBBB-0003", "mounted", boot, "sd", true), entry("0000-0001", "checking", usb, "usb")});
    EXPECT_FALSE(nanoseam::storeOnItsWay());   // it is in; another drive is not waited for
    publish({entry("0000-0001", "mounted", usb, "usb")});
    EXPECT_FALSE(nanoseam::storeOnItsWay());   // out, and nothing is coming
}
