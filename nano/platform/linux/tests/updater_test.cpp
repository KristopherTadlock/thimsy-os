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

// Linux's Updater (UpdaterLinux.h; CU-UPDATER) on a scratch folder and a scratch property store: the
// browser's folders, an update file's manifest (archives written here as tools/mkupdate.py writes
// them), the confirm's manifest.json and its refusals, the stage's keys, and the Preparing screen's
// states and reasons.

#include "UpdaterLinux.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <map>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using namespace nanolinux::updater;

namespace {

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

void writeBytes(const std::string& path, const std::string& bytes) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
}

// A ustar member header for name and size (the checksum filled in), as Python's tarfile writes it.
std::string header(const std::string& name, size_t size) {
    unsigned char h[512] = {};
    snprintf((char*)h, 100, "%s", name.c_str());
    snprintf((char*)h + 100, 8, "%07o", 0644);
    snprintf((char*)h + 108, 8, "%07o", 0);
    snprintf((char*)h + 116, 8, "%07o", 0);
    snprintf((char*)h + 124, 12, "%011o", (unsigned)size);
    snprintf((char*)h + 136, 12, "%011o", 0);
    memset(h + 148, ' ', 8);
    h[156] = '0';
    memcpy(h + 257, "ustar\0" "00", 8);
    unsigned sum = 0;
    for (unsigned char b : h) sum += b;
    snprintf((char*)h + 148, 8, "%06o", sum);
    h[155] = ' ';
    return std::string((const char*)h, sizeof h);
}

std::string archive(const std::string& firstName, const std::string& manifest) {
    std::string out = header(firstName, manifest.size()) + manifest;
    out.resize((out.size() + 511) / 512 * 512, '\0');
    out += header("boot.img", 3) + "abc";
    out.resize((out.size() + 511) / 512 * 512, '\0');
    out.append(1024, '\0');
    return out;
}

const char* const kManifest =
    "# Thimsy Linux update file\nformat=2\nkind=whole\nlayout=rk3566-1\ndevice=anbernic-rg-arc-d\nfamily=rk3566\n"
    "version=0.2.0\nrelease=test 49\nsignature=none\nboot.size=3\nboot.sha256="
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"
    "root.size=1048576\nroot.sha256=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n";

// kManifest with one of its lines replaced.
std::string with(const std::string& line, const std::string& by) {
    std::string s = kManifest;
    const size_t at = s.find(line);
    EXPECT_NE(std::string::npos, at) << line;
    return s.replace(at, line.size(), by);
}

class UpdaterLinuxTest : public compat_test::StoreTest {
 protected:
    std::string file(const std::string& name, const std::string& bytes) {
        const std::string p = dir_ / name;
        writeBytes(p, bytes);
        return p;
    }
};

}  // namespace

TEST_F(UpdaterLinuxTest, TheBrowserScansTheCardAndEachDrive) {
    const std::string storage = dir_ / "storage";
    for (const char* d : {"", "/.config", "/emulated", "/emulated/0", "/self", "/9602-C755", "/1234-ABCD"})
        mkdir((storage + d).c_str(), 0755);
    writeBytes(storage + "/notadrive", "x");
    const std::vector<std::string> dirs = scanDirs(storage);
    const std::vector<std::string> want = {storage + "/emulated/0", storage + "/emulated/0/Download",
                                           storage + "/1234-ABCD", storage + "/9602-C755"};
    EXPECT_EQ(want, dirs);
    EXPECT_EQ(std::string(".update.tar"), nanoseam::updateSource().suffix);
}

TEST_F(UpdaterLinuxTest, PrepareWritesTheConfirmsManifest) {
    const std::string pkg = dir_ / "pkg";
    const std::string f = file("u.update.tar", archive("manifest", kManifest));
    ASSERT_EQ(nano::OtaUnpackResult::Ok, prepare(f, pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1"));
    const std::string json = compat_test::readFile(pkg + "/manifest.json");
    EXPECT_NE(std::string::npos, json.find("\"version\": \"0.2.0\"")) << json;
    EXPECT_NE(std::string::npos, json.find("{\"name\": \"boot\", \"type\": \"kernel\", \"size\": 3}")) << json;
    EXPECT_NE(std::string::npos, json.find("{\"name\": \"root\", \"type\": \"system\", \"size\": 1048576}")) << json;
    EXPECT_EQ(f, preparedSource(pkg));
}

// Nothing is copied on Linux, so the file confirmed must still be the one at that path at Install.
TEST_F(UpdaterLinuxTest, AFileReplacedAfterTheConfirmIsNoticed) {
    const std::string pkg = dir_ / "pkg";
    const std::string f = file("u.update.tar", archive("manifest", kManifest));
    struct utimbuf t = {};
    t.actime = t.modtime = 1700000000;
    ASSERT_EQ(0, utime(f.c_str(), &t));
    ASSERT_EQ(nano::OtaUnpackResult::Ok, prepare(f, pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1"));
    EXPECT_FALSE(sourceChanged(pkg));
    // Another version for this device, of the same size.
    std::string other = kManifest;
    other.replace(other.find("version=0.2.0"), 13, "version=0.1.0");
    file("u.update.tar", archive("manifest", other));
    EXPECT_TRUE(sourceChanged(pkg));
    // The same time, another size.
    file("u.update.tar", archive("manifest", kManifest) + std::string(512, '\0'));
    ASSERT_EQ(0, utime(f.c_str(), &t));
    EXPECT_TRUE(sourceChanged(pkg));
    // Gone: the session's own "nofile" says so.
    unlink(f.c_str());
    EXPECT_FALSE(sourceChanged(pkg));
    EXPECT_EQ("The update file has changed. Choose it again.", reasonText("changed"));
}

TEST_F(UpdaterLinuxTest, PrepareRefusesOtherDevicesAndOtherFiles) {
    const std::string pkg = dir_ / "pkg";
    const std::string f = file("u.update.tar", archive("manifest", kManifest));
    EXPECT_EQ(nano::OtaUnpackResult::Invalid, prepare(f, pkg, "powkiddy-rgb30", "rk3566", "rk3566-1"));
    EXPECT_EQ("", preparedSource(pkg));
    EXPECT_EQ(nano::OtaUnpackResult::Invalid, prepare(f, pkg, "anbernic-rg-arc-d", "h700", "rk3566-1"));
    EXPECT_EQ(nano::OtaUnpackResult::Invalid, prepare(f, pkg, "", "", "rk3566-1"));
    // Not a manifest first, a format to come, not an archive at all.
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("a.update.tar", archive("boot.img", kManifest)), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1"));
    const std::string later = with("format=2", "format=3");
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("b.update.tar", archive("manifest", later)), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1"));
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("c.update.tar", std::string(2048, 'z')), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1"));
    // A damaged header checksum.
    std::string bad = archive("manifest", kManifest);
    bad[99] = 'x';   // inside the name field: the checksum no longer matches
    std::map<std::string, std::string> kv;
    std::string err;
    EXPECT_FALSE(readManifest(file("d.update.tar", bad), &kv, &err));
    EXPECT_NE(std::string::npos, err.find("checksum")) << err;
}

TEST_F(UpdaterLinuxTest, StagingWritesTheKeysTheSessionReads) {
    nanoseam::updateStage("ps3", "/storage/1234-ABCD/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar");
    EXPECT_EQ("/storage/1234-ABCD/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar", get(kPackageKey));
    EXPECT_EQ("queued", get(kStateKey));
    EXPECT_EQ("0", get(kProgressKey));
    EXPECT_EQ("1", get(kPrestageKey));
    // A path longer than a key holds: the key stays empty and the session reads the folder's source.
    const std::string longPath = "/storage/emulated/0/Download/" + std::string(80, 'x') + ".update.tar";
    nanoseam::updateStage("", longPath.c_str());
    EXPECT_EQ("", get(kPackageKey));
    EXPECT_FALSE(nanoseam::updateFinish()) << "Linux restarts the device itself";
    EXPECT_EQ("", get(kNoBackupKey));
}

TEST_F(UpdaterLinuxTest, ThePreparingScreenFollowsTheSession) {
    int pct = -1;
    std::string err;
    EXPECT_EQ(nanoseam::UpdateStageState::Running, stageState("queued", "", 100, &pct, &err));
    EXPECT_EQ(0, pct);
    EXPECT_EQ(nanoseam::UpdateStageState::Running, stageState("writing", "42", 100, &pct, &err));
    EXPECT_EQ(42, pct);
    EXPECT_EQ(nanoseam::UpdateStageState::Running, stageState("checking", "7", 100, &pct, &err));
    EXPECT_EQ(7, pct);
    EXPECT_EQ(nanoseam::UpdateStageState::Running, stageState("verifying", "999", 100, &pct, &err));
    EXPECT_EQ(0, pct) << "a percentage that is not 0 to 100 reads 0";
    EXPECT_EQ(nanoseam::UpdateStageState::Ready, stageState("ready", "100", 100, &pct, &err));
    EXPECT_EQ(nanoseam::UpdateStageState::Failed, stageState("failed:device", "", 100, &pct, &err));
    EXPECT_EQ("This update file is for another device.", err);
    EXPECT_EQ(nanoseam::UpdateStageState::Failed, stageState("failed:crashed", "", 100, &pct, &err));
    EXPECT_EQ("The updater stopped unexpectedly.", err);
    // Nobody took it: the session has no Update module, or it never got the request.
    EXPECT_EQ(nanoseam::UpdateStageState::Running, stageState("queued", "", kQueuedTimeoutMs, &pct, &err));
    EXPECT_EQ(nanoseam::UpdateStageState::Failed, stageState("queued", "", kQueuedTimeoutMs + 1, &pct, &err));
    EXPECT_EQ("The system did not start the update.", err);
    for (const char* r : {"nofile", "format", "damaged", "device", "family", "signature", "needs", "nodisk", "emmc",
                          "layout", "loader", "busy", "reset", "battery", "nodrive", "space:700:120", "start:0.1.0", "io",
                          "readback"}) {
        EXPECT_NE("The updater stopped unexpectedly.", reasonText(r)) << r;
    }
}

// W40-D15d (CU-W40-D15-4): the notice after the restart into an update, once a boot.
TEST_F(UpdaterLinuxTest, TheResultAfterTheRestartIsShownOnce) {
    using nanoseam::UpdateResult;
    std::string v = "x";
    EXPECT_EQ(UpdateResult::None, parseResult("", &v));
    EXPECT_EQ(UpdateResult::None, parseResult("none", &v));
    EXPECT_EQ(UpdateResult::Installed, parseResult("installed:0.2.0", &v));
    EXPECT_EQ("0.2.0", v);
    EXPECT_EQ(UpdateResult::RolledBack, parseResult("rolled-back:0.3.0-rc1", &v));
    EXPECT_EQ("0.3.0-rc1", v);
    EXPECT_EQ(UpdateResult::Installed, parseResult("installed:", &v));
    EXPECT_EQ("", v) << "no version: the sentence without one";
    EXPECT_EQ(UpdateResult::Installed, parseResult("installed:0.2 beta", &v));
    EXPECT_EQ("", v) << "a space is not a version";
    EXPECT_EQ(UpdateResult::Installed, parseResult("installed:" + std::string(33, '1'), &v));
    EXPECT_EQ("", v) << "longer than 32";
    // Marked as shown, it is not shown again; another result is.
    const std::string d = dir_ / "notice";
    mkdir(d.c_str(), 0700);
    EXPECT_FALSE(resultNoticed(d, "installed:0.2.0"));
    markResultNoticed(d, "installed:0.2.0");
    EXPECT_TRUE(resultNoticed(d, "installed:0.2.0"));
    EXPECT_FALSE(resultNoticed(d, "rolled-back:0.2.0"));
    EXPECT_FALSE(resultNoticed(d, ""));
    // The seam reads the session's key.
    property_set(kResultKey, "rolled-back:0.2.0");
    EXPECT_EQ(UpdateResult::RolledBack, nanoseam::updateResult(&v));
    EXPECT_EQ("0.2.0", v);
    property_set(kResultKey, "");
    EXPECT_EQ(UpdateResult::None, nanoseam::updateResult(&v));
}

// The refusals a person can act on are said when the file is chosen, in thimsy-update's words: a whole file
// for the other model is not "incomplete or invalid", and copying it again would not help.
TEST_F(UpdaterLinuxTest, AFileForAnotherDeviceOrANewerSystemIsNamedAsSuch) {
    const std::string pkg = dir_ / "pkg";
    const std::string f = file("u.update.tar", archive("manifest", kManifest));
    std::string why = "x";
    EXPECT_EQ(nano::OtaUnpackResult::Invalid, prepare(f, pkg, "anbernic-rg-arc-s", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("device", why);
    std::string signedOne = kManifest;
    signedOne.replace(signedOne.find("signature=none"), 14, "signature=ed25519");
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("s.update.tar", archive("manifest", signedOne)), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("signature", why);
    const std::string later = with("format=2", "format=3");
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("f.update.tar", archive("manifest", later)), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("signature", why);
    // Not an update file at all: Nano's own sentence.
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("z.update.tar", std::string(2048, 'z')), pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("", why);
    EXPECT_EQ(nano::OtaUnpackResult::Ok, prepare(f, pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("", why);
    // Through the seam (no ro.thimsy.device.id in the scratch store: no file is for this unit).
    const nano::OtaUnpackStatus st = nanoseam::updatePrepare(f, nullptr, nullptr);
    EXPECT_EQ(nano::OtaUnpackResult::Invalid, st.result);
    EXPECT_EQ("This update file is for another device.", st.error);
}

// Nano ended while an update was written, came back, and another file was confirmed: the running one's
// progress and "ready" are not this one's.
TEST_F(UpdaterLinuxTest, ASecondFileIsRefusedWhileAnotherIsWritten) {
    const std::string a = "/storage/1234-ABCD/a.update.tar", b = "/storage/1234-ABCD/b.update.tar";
    const std::string longPath = "/storage/emulated/0/Download/" + std::string(80, 'x') + ".update.tar";
    for (const char* s : {"checking", "writing", "verifying"}) {
        EXPECT_TRUE(otherBeingWritten(s, a, b)) << s;
        EXPECT_FALSE(otherBeingWritten(s, a, a)) << s;
        EXPECT_TRUE(otherBeingWritten(s, "", longPath)) << "a path no key holds cannot be compared";
    }
    for (const char* s : {"", "queued", "ready", "failed:io"}) EXPECT_FALSE(otherBeingWritten(s, a, b)) << s;

    property_set(kPackageKey, a.c_str());
    property_set(kStateKey, "writing");
    property_set(kProgressKey, "40");
    nanoseam::updateStage("", b.c_str());
    EXPECT_EQ(a, get(kPackageKey)) << "the running update keeps its keys";
    EXPECT_EQ("writing", get(kStateKey));
    EXPECT_EQ("", get(kPrestageKey)) << "the session is not asked";
    int pct = -1;
    std::string err;
    EXPECT_EQ(nanoseam::UpdateStageState::Failed, nanoseam::updateStageState(&pct, &err));
    EXPECT_EQ("Restart the system before installing an update.", err);
    // The first file again: its progress is shown.
    nanoseam::updateStage("", a.c_str());
    EXPECT_EQ("queued", get(kStateKey));
    EXPECT_EQ("1", get(kPrestageKey));
    property_set(kStateKey, "writing");
    property_set(kProgressKey, "41");
    EXPECT_EQ(nanoseam::UpdateStageState::Running, nanoseam::updateStageState(&pct, &err));
    EXPECT_EQ(41, pct);
}

// CU-ONE-COPY: a card has one copy of the system, so an update for the layout with two is refused, and the
// other way round (an older system knows no format 2), before anything is asked.
TEST_F(UpdaterLinuxTest, AFileForAnotherCardLayoutIsNamedAsSuch) {
    const std::string pkg = dir_ / "pkg";
    std::string why;
    int n = 0;
    for (const std::string& m : {with("layout=rk3566-1", "layout=rk3566-test1g"), with("layout=rk3566-1\n", ""),
                                 with("format=2", "format=1")}) {
        EXPECT_EQ(nano::OtaUnpackResult::Invalid,
                  prepare(file("l" + std::to_string(n++) + ".update.tar", archive("manifest", m)), pkg, "anbernic-rg-arc-d",
                          "rk3566", "rk3566-1", &why));
        EXPECT_EQ("layout", why) << m;
        EXPECT_EQ("", preparedSource(pkg));
    }
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("u.update.tar", archive("manifest", kManifest)), pkg, "anbernic-rg-arc-d", "rk3566", "", &why));
    EXPECT_EQ("layout", why) << "a card that does not name its layout";
    EXPECT_EQ("This card's layout cannot take updates. Write the card again with the installer.", reasonText(why));
    // The programs as files of their own are known (CU-PROGRAMS); anything else a file needs is not.
    EXPECT_EQ(nano::OtaUnpackResult::Ok,
              prepare(file("p.update.tar", archive("manifest", with("kind=whole", "kind=whole\nneeds=programs"))), pkg,
                      "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ(nano::OtaUnpackResult::Invalid,
              prepare(file("q.update.tar", archive("manifest", with("kind=whole", "kind=whole\nneeds=programs later"))),
                      pkg, "anbernic-rg-arc-d", "rk3566", "rk3566-1", &why));
    EXPECT_EQ("signature", why);
}

TEST_F(UpdaterLinuxTest, TheReasonsWithNumbersAndAVersionSayThem) {
    EXPECT_EQ("The update needs 700 MB of free space on the card's games drive. 120 MB more is needed. "
              "Delete or move something and try again.", reasonText("space:700:120"));
    EXPECT_EQ("This update starts from Thimsy 0.1.0, which is not on this device. Use the full update file.",
              reasonText("start:0.1.0"));
    EXPECT_EQ("The updater stopped unexpectedly.", reasonText("space:700"));
    EXPECT_EQ("Charge the battery to 30 % or connect the charger.", reasonText("battery"));
}

// No room for a copy of the old system: a question, and the yes goes to the session with the same file.
TEST_F(UpdaterLinuxTest, WithoutRoomForAWayBackThePlayerIsAsked) {
    const std::string f = "/storage/1234-ABCD/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar";
    nanoseam::updateStage("ps3", f.c_str());
    property_set(kPrestageKey, "0");
    property_set(kStateKey, "failed:nobackup");
    int pct = 0;
    std::string err;
    EXPECT_EQ(nanoseam::UpdateStageState::Ask, nanoseam::updateStageState(&pct, &err));
    EXPECT_NE(std::string::npos, err.find("Install without a way back?"));
    nanoseam::updateStage("ps3", f.c_str(), true);
    EXPECT_EQ("1", get(kNoBackupKey));
    EXPECT_EQ("1", get(kPrestageKey));
    EXPECT_EQ(nanoseam::UpdateStageState::Running, nanoseam::updateStageState(&pct, &err));
    nanoseam::updateStage("ps3", f.c_str());
    EXPECT_EQ("", get(kNoBackupKey)) << "the answer was for that one";
}

TEST_F(UpdaterLinuxTest, AnUpdateTheStartSystemRefusedIsTold) {
    std::string v;
    // Without a version: the start system never got to work.
    EXPECT_EQ(nanoseam::UpdateResult::NotInstalled, parseResult("not-installed:", &v));
    EXPECT_EQ("", v);
    EXPECT_EQ(nanoseam::UpdateResult::NotInstalled, parseResult("not-installed:0.2.0", &v));
    EXPECT_EQ("0.2.0", v);
}
