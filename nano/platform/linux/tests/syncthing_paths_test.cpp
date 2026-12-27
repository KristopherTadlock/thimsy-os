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

// Syncthing's Linux paths (SYNCTHING, docs/linux/DECISIONS.md CU-SYNCTHING): the folder rules
// (SyncthingPathsRules.h: the Android-shaped names resolved to /storage paths, which places the
// daemon may sync, which are removable), and the seam's Linux file (SyncthingPaths.cpp: the config
// file, the default folder root on the boot card's games drive else internal storage, the missing
// tail of a new folder, the session's error key) over a scratch store and a scratch /storage.

#include "SyncthingPathsRules.h"
#include "Volumes.h"
#include "platform/seams/SyncthingPaths.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "NanoPlatform.h"
#include "compat_test_util.h"

namespace rules = nanolinux::syncthingrules;
namespace sp = nanoseam::syncthingpaths;

namespace {

bool isDir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void writeText(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// One volumes.json entry as the session writes it (the members Volumes.h reads).
std::string entry(const std::string& id, const std::string& path, bool bootDisk) {
    return "{\"id\": \"" + id + "\", \"state\": \"mounted\", \"path\": \"" + path +
           "\", \"media_rw\": \"/mnt/media_rw/" + id + "\", \"dev\": \"/dev/mmcblk1p3\", \"disk\": \"mmcblk1\", " +
           "\"partition\": 3, \"fs\": \"exfat\", \"label\": \"GAMES\", \"kind\": \"sd\", \"boot_disk\": " +
           (bootDisk ? "true" : "false") + ", \"read_only\": false, \"size_bytes\": 1024}";
}

// The process's platform for the seam's Linux file (defaultFolderRoot reads nanoplat::get().volumes):
// installed once (install() takes one platform per process), its volumes set by the test.
nanoplat::Platform& seamPlatform() {
    static nanoplat::Platform* platform = [] {
        std::unique_ptr<nanoplat::Platform> owned(new nanoplat::Platform());
        nanoplat::Platform* raw = owned.get();
        nanoplat::install(std::move(owned));
        return raw;
    }();
    return *platform;
}

struct SeamVolumesReset {
    ~SeamVolumesReset() { seamPlatform().volumes.reset(); }
};

class SyncthingPathsTest : public compat_test::StoreTest {};

}  // namespace

// The names Android's menus and users know, as the daemon must be given them on Linux.
TEST(SyncthingRules, CanonicalPaths) {
    EXPECT_EQ(rules::canonicalFolderPath("/sdcard"), "/storage/emulated/0");
    EXPECT_EQ(rules::canonicalFolderPath("/sdcard/Music/"), "/storage/emulated/0/Music");
    EXPECT_EQ(rules::canonicalFolderPath("/storage/self/primary/DCIM"), "/storage/emulated/0/DCIM");
    EXPECT_EQ(rules::canonicalFolderPath("/storage/self/primary"), "/storage/emulated/0");
    EXPECT_EQ(rules::canonicalFolderPath("/data/media/0/Syncthing/saves"), "/storage/emulated/0/Syncthing/saves");
    EXPECT_EQ(rules::canonicalFolderPath("/data/media/10"), "/storage/emulated/10");
    EXPECT_EQ(rules::canonicalFolderPath("/data/media/obb"), "/data/media/obb");   // not a user
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/user/0/emulated/0/Saves"), "/storage/emulated/0/Saves");
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/user/0/self"), "/mnt/user/0/self");
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/media_rw/9602-C755/ROMs"), "/storage/9602-C755/ROMs");
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/media_rw/9602-C755"), "/storage/9602-C755");
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/media_rw/"), "/mnt/media_rw");
    // The /storage paths are used as they are (no FUSE layer to go under), slashes tidied.
    EXPECT_EQ(rules::canonicalFolderPath("/storage/9602-C755//Saves///"), "/storage/9602-C755/Saves");
    EXPECT_EQ(rules::canonicalFolderPath("/storage/emulated/0/Syncthing"), "/storage/emulated/0/Syncthing");
    EXPECT_EQ(rules::canonicalFolderPath("/mnt/shares/NAS/Music"), "/mnt/shares/NAS/Music");
    EXPECT_EQ(rules::canonicalFolderPath("/"), "/");
    EXPECT_EQ(rules::canonicalFolderPath(""), "");
}

TEST(SyncthingRules, WhereTheDaemonMaySync) {
    EXPECT_TRUE(rules::isSupportedFolderPath("/storage/emulated/0/Syncthing"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/storage/emulated/0"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/sdcard/Saves"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/data/media/0/Saves"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/storage/9602-C755/Saves"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/mnt/media_rw/9602-C755/Saves"));
    EXPECT_TRUE(rules::isSupportedFolderPath("/storage/2f6c0b5e-1c9d-4bb0-8f0e-6a0c3d1e2f10/Music"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/emulated/legacy"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/.config/thimsy/syncthing"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/thimsy/packs"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/self"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/lost+found"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage/lost+found/#1234"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/storage"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/mnt/shares/NAS"));   // as on Android: not a storage mount
    EXPECT_FALSE(rules::isSupportedFolderPath("/data/system"));
    EXPECT_FALSE(rules::isSupportedFolderPath("/tmp/x"));

    EXPECT_TRUE(rules::isRemovableFolderPath("/storage/9602-C755"));
    EXPECT_TRUE(rules::isRemovableFolderPath("/mnt/media_rw/9602-C755/Saves"));
    EXPECT_FALSE(rules::isRemovableFolderPath("/storage/emulated/0/Saves"));
    EXPECT_FALSE(rules::isRemovableFolderPath("/sdcard"));
    EXPECT_FALSE(rules::isRemovableFolderPath("/storage/.config"));
    EXPECT_FALSE(rules::isRemovableFolderPath("/storage/"));
}

// A path that climbs out of the place the rules allowed is refused on every platform
// (nanost::isSupportedFolderPath asks this first). Dots inside a name are a name.
TEST(SyncthingFolderNames, APathThatClimbs) {
    EXPECT_TRUE(sp::climbs("/storage/9602-C755/../.config"));
    EXPECT_TRUE(sp::climbs("/storage/9602-C755/.."));
    EXPECT_TRUE(sp::climbs("../x"));
    EXPECT_FALSE(sp::climbs("/storage/9602-C755/Vol..2/...a/.stfolder"));
    EXPECT_FALSE(sp::climbs(""));
}

// The name of a new folder is made from what another device sent.
TEST(SyncthingFolderNames, AnOfferedLabel) {
    EXPECT_EQ(sp::folderNameFor("Saves (GBA)", "abc-1"), "Saves (GBA)");
    EXPECT_EQ(sp::folderNameFor("../../.config/thimsy", "abc-1"), "_.._.config_thimsy");
    EXPECT_EQ(sp::folderNameFor("a/b\\c:d\n", "abc-1"), "a_b_c_d_");
    EXPECT_EQ(sp::folderNameFor(".ssh", "abc-1"), "ssh");
    EXPECT_EQ(sp::folderNameFor("Notes. ", "abc-1"), "Notes");
    EXPECT_EQ(sp::folderNameFor("", "abc-1"), "abc-1");
    EXPECT_EQ(sp::folderNameFor("..", "abc-1"), "abc-1");
    EXPECT_EQ(sp::folderNameFor(" . ", "../x"), "_x");
    EXPECT_EQ(sp::folderNameFor("..", ".."), "folder");
    EXPECT_EQ(sp::folderNameFor(std::string(200, 'x'), "abc-1"), std::string(120, 'x'));
    // 119 letters and a two-byte character over the limit: the character goes whole.
    EXPECT_EQ(sp::folderNameFor(std::string(119, 'x') + "\xC3\xA9" + "y", "abc-1"), std::string(119, 'x'));
}

// The seam's Linux file forwards to the rules, names the session's places, and reads the session's
// error key.
TEST_F(SyncthingPathsTest, TheSeamsLinuxFile) {
    EXPECT_EQ(sp::configXml(), "/storage/.config/thimsy/syncthing/config.xml");
    EXPECT_EQ(sp::canonicalFolderPath("/sdcard/Saves"), "/storage/emulated/0/Saves");
    EXPECT_TRUE(sp::isSupportedFolderPath("/mnt/media_rw/9602-C755/Saves"));
    EXPECT_TRUE(sp::isRemovableFolderPath("/storage/9602-C755"));
    EXPECT_FALSE(sp::factoryDeviceName().empty());

    EXPECT_EQ(sp::serviceProblem(), "");
    property_set("sys.thimsy.syncthing.error", "The Syncthing pack could not be mounted.");
    EXPECT_EQ(sp::serviceProblem(), "The Syncthing pack could not be mounted.");
    property_set("sys.thimsy.syncthing.error", "");
    EXPECT_EQ(sp::serviceProblem(), "");
}

// Only the missing tail of a new folder is made (0775); a folder already there is left as it is.
TEST_F(SyncthingPathsTest, ANewFoldersMissingTail) {
    const std::string base = dir_ / "drive";
    ASSERT_EQ(mkdir(base.c_str(), 0700), 0);
    sp::prepareFolderDir(base + "/Syncthing/Saves/gba");
    EXPECT_TRUE(isDir(base + "/Syncthing/Saves/gba"));
    struct stat st;
    ASSERT_EQ(stat(base.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 07777, 0700u);   // existing: unchanged
    ASSERT_EQ(stat((base + "/Syncthing").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0700, 0700u);
    sp::prepareFolderDir(base + "/Syncthing/Saves/gba");   // there already: nothing happens
    EXPECT_TRUE(isDir(base + "/Syncthing/Saves/gba"));

    // A file in the way: nothing beyond it is made, and nothing throws.
    writeText(base + "/blocked", "a file");
    sp::prepareFolderDir(base + "/blocked/inner");
    EXPECT_FALSE(isDir(base + "/blocked/inner"));
}

// New folders go to the boot card's games drive (<drive>/Syncthing), else to internal storage; a
// second card is never the default.
TEST_F(SyncthingPathsTest, TheDefaultFolderRoot) {
    nanoplat::Platform& platform = seamPlatform();
    SeamVolumesReset resetAtEnd;
    platform.volumes.reset();
    EXPECT_EQ(sp::defaultFolderRoot(), "/storage/emulated/0/Syncthing");

    const std::string storage = dir_ / "storage";
    ASSERT_EQ(mkdir(storage.c_str(), 0755), 0);
    const std::string boot = storage + "/BBBB-0003", slot2 = storage + "/AAAA-0002";
    ASSERT_EQ(mkdir(boot.c_str(), 0755), 0);
    ASSERT_EQ(mkdir(slot2.c_str(), 0755), 0);
    const std::string file = dir_ / "volumes.json";
    std::set<std::string> mounts = {boot, slot2};

    nanolinux::VolumesOptions o;
    o.file = file;
    o.storageDir = storage;
    o.isMount = [&mounts](const std::string& p) { return mounts.count(p) != 0; };
    platform.volumes = nanolinux::makeVolumes(o);

    writeText(file, "{\"version\": 1, \"volumes\": [" + entry("AAAA-0002", slot2, false) + ", " +
                        entry("BBBB-0003", boot, true) + "]}\n");
    property_set("sys.thimsy.volumes.serial", "1");
    EXPECT_EQ(sp::defaultFolderRoot(), boot + "/Syncthing");

    writeText(file, "{\"version\": 1, \"volumes\": [" + entry("AAAA-0002", slot2, false) + "]}\n");
    property_set("sys.thimsy.volumes.serial", "2");
    EXPECT_EQ(sp::defaultFolderRoot(), "/storage/emulated/0/Syncthing");
}
