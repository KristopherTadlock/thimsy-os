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

// Network Shares on Linux (SHARES, docs/linux/DECISIONS.md CU-SHARES) on a scratch property store:
// the share secrets seam's Linux form (the password as hex, the error key), the shared storage
// (NanoShareConfig.cpp: a slot round-trips through the persist.gammaos.share.<n>.* keys, the length
// limits the Android host test pins, delete, the error the session publishes) and the settings
// row (settings.d/shares.inc), which needs the marker network-shares (Cap::NetworkShares).

#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cutils/properties.h>
#include <nanocompat/nanocompat.h>
#include <thimsy/atomic_file.h>

#include "NanoShareConfig.h"
#include "compat_test_util.h"
#include "platform/seams/ShareSecrets.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;
using namespace nanoshare;

namespace {

std::string prop(const std::string& key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key.c_str(), v, "<unset>");
    return v;
}

class SharesTest : public compat_test::StoreTest {};

ShareConfig nas() {
    ShareConfig c;
    c.slot = 1;
    c.name = "NAS";
    c.type = ShareType::kSmb;
    c.host = "192.168.1.10";
    c.path = "media";
    c.user = "kris";
    c.password = "pw,1";
    c.domain = "HOME";
    return c;
}

}  // namespace

TEST(ShareSecrets, LinuxKeepsThePasswordAsHex) {
    namespace ss = nanoseam::sharesecrets;
    EXPECT_EQ(ss::encode(""), "");
    EXPECT_EQ(ss::encode("pw,1"), "70772c31");
    EXPECT_EQ(ss::encode(std::string("\x00\xff", 2)), "00ff");
    for (const std::string& pw : {std::string(), std::string("a"), std::string("hunter2"),
                                  std::string("p\xc3\xa4sswort with spaces"), std::string(45, 'x'),
                                  std::string("\x00\xff", 2)}) {
        const std::string enc = ss::encode(pw);
        EXPECT_EQ(enc.size(), pw.size() * 2);
        EXPECT_EQ(enc.find_first_not_of("0123456789abcdef"), std::string::npos);
        EXPECT_EQ(ss::decode(enc), pw);
    }
    EXPECT_EQ(ss::decode("7"), "");     // odd length
    EXPECT_EQ(ss::decode("zz"), "");    // not hex
    EXPECT_EQ(ss::decode("4A4b"), "JK");
    EXPECT_EQ(ss::errorKey(1), "sys.gammaos.share.1.error");
    EXPECT_EQ(ss::errorKey(4), "sys.gammaos.share.4.error");
    EXPECT_EQ(ss::errorKey(0), "");
    EXPECT_EQ(ss::errorKey(5), "");
    EXPECT_EQ(ss::mountRoot(), "/mnt/shares");   // the session's tmpfs (share_mounts.rs SHARES_ROOT)
    EXPECT_EQ(shareMountPoint("My Music"), "/mnt/shares/My Music");
}

TEST_F(SharesTest, ASlotRoundTripsThroughItsKeys) {
    EXPECT_EQ(firstFreeSlot(), 1);
    ASSERT_TRUE(saveShare(nas()));
    EXPECT_EQ(prop("persist.gammaos.share.1.name"), "NAS");
    EXPECT_EQ(prop("persist.gammaos.share.1.type"), "smb");
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "70772c31");   // what thimsy-session decodes
    EXPECT_EQ(prop("persist.gammaos.share.1.port"), "0");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "<unset>");   // saveShare never switches it
    EXPECT_EQ(firstFreeSlot(), 2);

    ShareConfig c;
    ASSERT_TRUE(loadShare(1, &c));
    EXPECT_EQ(c.name, "NAS");
    EXPECT_EQ(c.type, ShareType::kSmb);
    EXPECT_EQ(c.host, "192.168.1.10");
    EXPECT_EQ(c.password, "pw,1");
    EXPECT_EQ(c.domain, "HOME");
    EXPECT_FALSE(c.enabled);
    EXPECT_FALSE(loadShare(2, &c));
    EXPECT_FALSE(loadShare(0, &c));
    EXPECT_FALSE(loadShare(kMaxShares + 1, &c));

    setShareEnabled(1, true);
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "1");
    ASSERT_TRUE(loadShare(1, &c));
    EXPECT_TRUE(c.enabled);
    EXPECT_EQ(loadShares().size(), 1u);

    // The session publishes why a mount failed; Nano reads it.
    EXPECT_EQ(shareError(1), ShareError::kNone);
    ASSERT_EQ(property_set("sys.gammaos.share.1.error", "signin"), 0);
    EXPECT_EQ(shareError(1), ShareError::kSignIn);
    EXPECT_STREQ(shareErrorLabel(shareError(1)), "Sign-in refused");
    ASSERT_EQ(property_set("sys.gammaos.share.1.error", "from-a-newer-session"), 0);
    EXPECT_EQ(shareError(1), ShareError::kFailed);

    EXPECT_TRUE(deleteShare(1));
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "0");
    EXPECT_EQ(prop("persist.gammaos.share.1.name"), "<unset>");
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "<unset>");
    EXPECT_FALSE(loadShare(1, &c));
    EXPECT_EQ(firstFreeSlot(), 1);
}

// The limits the Android host test (gammaos_sharecfg_tests' LengthLimits) pins, the same here: the
// password is stored as hex on both builds.
TEST_F(SharesTest, LengthLimits) {
    ShareConfig c = nas();
    c.password.clear();
    c.domain.clear();
    EXPECT_EQ(shareTooLong(c), "");
    c.password = std::string(45, 'p');   // 90 hex characters: fits
    EXPECT_EQ(shareTooLong(c), "");
    EXPECT_TRUE(saveShare(c));
    c.password += 'p';
    EXPECT_EQ(shareTooLong(c), "The password is too long.");
    EXPECT_EQ(shareProblem(c), "The password is too long.");
    EXPECT_FALSE(saveShare(c));   // refused before any key is written
    ShareConfig stored;
    ASSERT_TRUE(loadShare(1, &stored));
    EXPECT_EQ(stored.password, std::string(45, 'p'));
    c.password.clear();
    c.host = std::string(kMaxPropValue, 'h');
    EXPECT_EQ(shareTooLong(c), "");
    c.host += 'h';
    EXPECT_EQ(shareTooLong(c), "The server address is too long.");
    c.host = "h";
    c.name = std::string(kMaxPropValue + 1, 'n');
    EXPECT_EQ(shareTooLong(c), "The name is too long.");
    c.name = "n";
    c.user = std::string(kMaxPropValue + 1, 'u');
    EXPECT_EQ(shareTooLong(c), "The user name is too long.");
    c.user.clear();
    c.domain = std::string(kMaxPropValue + 1, 'd');
    EXPECT_EQ(shareTooLong(c), "The workgroup is too long.");
    c.domain.clear();
    c.path = std::string(kMaxPropValue + 1, 'p');
    EXPECT_EQ(shareTooLong(c), "The path is too long.");
}

// What makes a connected share reconnect: every field but its name and whether it is on.
TEST(ShareConfigText, WhatChangesAConnection) {
    EXPECT_FALSE(connectionChanged(nas(), nas()));
    const std::vector<std::function<void(ShareConfig&)>> edits = {
        [](ShareConfig& c) { c.type = ShareType::kNfs; },
        [](ShareConfig& c) { c.host = "192.168.1.11"; },
        [](ShareConfig& c) { c.port = 4455; },
        [](ShareConfig& c) { c.path = "music"; },
        [](ShareConfig& c) { c.user = "guest"; },
        [](ShareConfig& c) { c.password = "new"; },
        [](ShareConfig& c) { c.domain = "WORK"; },
        [](ShareConfig& c) { c.readOnly = !c.readOnly; },
        [](ShareConfig& c) { c.useTls = !c.useTls; },
        [](ShareConfig& c) { c.allowSelfSigned = !c.allowSelfSigned; },
    };
    for (size_t i = 0; i < edits.size(); i++) {
        ShareConfig c = nas();
        edits[i](c);
        EXPECT_TRUE(connectionChanged(nas(), c)) << i;
    }
    ShareConfig c = nas();
    c.name = "Media";
    c.enabled = true;
    EXPECT_FALSE(connectionChanged(nas(), c));
}

// A switched-on share is off while its new keys are written, so what mounts it never reads the new
// server with the old password: enabled 0 comes before every other key, enabled 1 after them.
TEST_F(SharesTest, AnEditOfASwitchedOnShareSwitchesItOffAndOnAroundTheKeys) {
    ASSERT_TRUE(saveShare(nas()));
    setShareEnabled(1, true);
    ShareConfig before;
    ASSERT_TRUE(loadShare(1, &before));
    ShareConfig after = before;
    after.host = "192.168.1.11";
    after.password = "new";
    std::vector<std::string> writes;
    const int id = nanocompat::addPropertyObserver(
            "persist.gammaos.share.1.", [&writes](std::string_view key, std::string_view value) {
                writes.push_back(std::string(key) + "=" + std::string(value));
            });
    const bool ok = saveShareEdit(before, after);
    nanocompat::removePropertyObserver(id);
    EXPECT_TRUE(ok);
    ASSERT_GE(writes.size(), 4u);
    EXPECT_EQ(writes.front(), "persist.gammaos.share.1.enabled=0");
    EXPECT_EQ(writes.back(), "persist.gammaos.share.1.enabled=1");
    for (size_t i = 1; i + 1 < writes.size(); i++) {
        EXPECT_EQ(writes[i].find("persist.gammaos.share.1.enabled"), std::string::npos) << writes[i];
    }
    EXPECT_EQ(prop("persist.gammaos.share.1.host"), "192.168.1.11");
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "6e6577");
}

TEST_F(SharesTest, AnEditThatNeedsNoReconnectLeavesTheSwitchAlone) {
    ASSERT_TRUE(saveShare(nas()));
    ShareConfig before;
    ASSERT_TRUE(loadShare(1, &before));
    ShareConfig after = before;
    after.host = "192.168.1.11";
    EXPECT_TRUE(saveShareEdit(before, after));   // a share that is off stays off
    EXPECT_EQ(prop("persist.gammaos.share.1.host"), "192.168.1.11");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "<unset>");
    // Switched on and saved with nothing changed: it is not taken down.
    setShareEnabled(1, true);
    ASSERT_TRUE(loadShare(1, &before));
    int switched = 0;
    const int id = nanocompat::addPropertyObserver(
            "persist.gammaos.share.1.enabled", [&switched](std::string_view, std::string_view) { switched++; });
    const bool ok = saveShareEdit(before, before);
    nanocompat::removePropertyObserver(id);
    EXPECT_TRUE(ok);
    EXPECT_EQ(switched, 0);
    after.slot = 2;
    EXPECT_FALSE(saveShareEdit(before, after));   // two shares are no edit
}

TEST_F(SharesTest, AnEditThatCannotConnect) {
    ASSERT_TRUE(saveShare(nas()));
    setShareEnabled(1, true);
    ShareConfig before;
    ASSERT_TRUE(loadShare(1, &before));
    // Too long: refused with the connection untouched.
    ShareConfig after = before;
    after.password = std::string(46, 'p');
    EXPECT_FALSE(saveShareEdit(before, after));
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "70772c31");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "1");
    // Incomplete: saved, and off until the user completes it and switches it on.
    after = before;
    after.host.clear();
    EXPECT_TRUE(saveShareEdit(before, after));
    ShareConfig stored;
    ASSERT_TRUE(loadShare(1, &stored));
    EXPECT_EQ(stored.host, "");
    EXPECT_FALSE(stored.enabled);
    EXPECT_EQ(shareProblem(stored), "Enter the server address");
}

TEST(ShareConfigText, ProblemsAndMountInfo) {
    ShareConfig c = nas();
    EXPECT_EQ(shareProblem(c), "");
    c.name = "a/b";
    EXPECT_EQ(shareProblem(c), "The name cannot contain a slash");
    c = nas();
    c.type = ShareType::kNfs;
    c.path.clear();
    EXPECT_EQ(shareProblem(c), "Enter the exported path on the server");
    c = nas();
    c.host.clear();
    EXPECT_EQ(shareProblem(c), "Enter the server address");
    // An SMB share name of slashes only is none, as thimsy-session sees it. The other types' root is a folder.
    for (const char* path : {"", "/", "\\", "//", "\\/"}) {
        c = nas();
        c.path = path;
        EXPECT_EQ(shareProblem(c), "Enter the share name on the server") << path;
    }
    c = nas();
    c.path = "/media/";
    EXPECT_EQ(shareProblem(c), "");
    c.path = "/";
    c.type = ShareType::kNfs;
    EXPECT_EQ(shareProblem(c), "");
    c.type = ShareType::kWebdav;
    EXPECT_EQ(shareProblem(c), "");

    const std::string mi =
        "22 1 0:21 / / rw,relatime - ext4 /dev/root rw\n"
        "40 22 0:45 / /mnt/shares/My\\040Music rw,nosuid - cifs //nas/music rw\n"
        "42 22 0:47 / /mnt/shares/plain rw - nfs 1.2.3.4:/e rw";   // no trailing newline
    EXPECT_TRUE(mountInfoHasMountPoint(mi, "/mnt/shares/My Music"));
    EXPECT_FALSE(mountInfoHasMountPoint(mi, "/mnt/shares/My\\040Music"));
    EXPECT_TRUE(mountInfoHasMountPoint(mi, "/mnt/shares/plain"));
    EXPECT_FALSE(mountInfoHasMountPoint(mi, "/mnt/shares"));

    EXPECT_STREQ(shareErrorKey(ShareError::kUnreachable), "unreachable");
    EXPECT_EQ(shareErrorFromKey("notfound"), ShareError::kNotFound);
    EXPECT_EQ(shareErrorFromKey(""), ShareError::kNone);
    EXPECT_EQ(shareTypeFromString("cifs"), ShareType::kSmb);
    EXPECT_STREQ(shareTypeKey(ShareType::kNfs), "nfs");
}

// A server of another kind: the hint is one whole sentence, as only a whole one has a translation. A
// share type with an encryption setting names it, and no other does.
TEST(ShareConfigText, AWrongServerHintIsAWholeSentence) {
    const std::string start = "Something answered at this address, but it is not a server of this share type. ";
    for (ShareType t : {ShareType::kSmb, ShareType::kNfs})
        EXPECT_EQ(shareErrorHint(ShareError::kProtocol, t), start + "Check the port.");
    for (ShareType t : {ShareType::kWebdav, ShareType::kFtp})
        EXPECT_EQ(shareErrorHint(ShareError::kProtocol, t), start + "Check the port and the encryption setting.");
}

// settings.d/shares.inc: the slot keys are Linux settings where the image mounts shares.
TEST_F(SharesTest, TheSettingsRowFollowsTheMarker) {
    const std::string features = dir_ / "features";
    ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
    setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
    std::unique_ptr<nanoplat::Settings> without = nanolinux::settings::create(nullptr);
    EXPECT_FALSE(without->supports(SettingSource::kProp, "persist.gammaos.share.1.host"));

    FILE* f = fopen((features + "/network-shares").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    std::unique_ptr<nanoplat::Settings> with = nanolinux::settings::create(nullptr);
    unsetenv("THIMSY_FEATURES_DIR");
    for (const char* key : {"persist.gammaos.share.1.host", "persist.gammaos.share.4.enabled",
                            "persist.gammaos.share.2.pass"}) {
        EXPECT_TRUE(with->supports(SettingSource::kProp, key)) << key;
    }
    EXPECT_TRUE(with->write(SettingSource::kProp, "persist.gammaos.share.3.host", "nas"));
    EXPECT_EQ(prop("persist.gammaos.share.3.host"), "nas");
    EXPECT_EQ(with->read(SettingSource::kProp, "persist.gammaos.share.3.host", ""), "nas");
    EXPECT_FALSE(with->supports(SettingSource::kProp, "persist.gammaos.shares.1.host"));
    EXPECT_FALSE(with->supports(SettingSource::kGlobal, "persist.gammaos.share.1.host"));
    const std::vector<std::string> problems = nanolinux::settings::fragmentProblems();
    for (const std::string& p : problems) ADD_FAILURE() << p;
}

// A share's folder is its name, so Nano's editor refuses a second share of one name (a rename), and
// refuses to switch one on beside another that is on.
TEST_F(SharesTest, AnotherShareOfTheSameName) {
    ASSERT_TRUE(saveShare(nas()));
    EXPECT_EQ(otherShareNamed("NAS", 1, false), 0);   // itself
    EXPECT_EQ(otherShareNamed("NAS", 2, false), 1);
    EXPECT_EQ(otherShareNamed("nas", 2, false), 0);   // another folder
    EXPECT_EQ(otherShareNamed("NAS", 2, true), 0);    // it is off
    setShareEnabled(1, true);
    EXPECT_EQ(otherShareNamed("NAS", 2, true), 1);
    EXPECT_EQ(otherShareNamed("", 2, false), 0);      // the free slots have no name either
    deleteShare(1);
    EXPECT_EQ(otherShareNamed("NAS", 2, false), 0);
}

// Quick Resume's game at boot: a share that is switched on is waited for until it is mounted, one that is
// off or deleted is not, and a game anywhere else never waits.
TEST_F(SharesTest, TheShareAGameLiesOn) {
    const std::string rom = "/mnt/shares/NAS/ROMs/snes/a.sfc";
    const std::string none = "22 1 0:21 / / rw,relatime - ext4 /dev/root rw\n"
                             "39 22 0:44 / /mnt/shares rw,nosuid - tmpfs tmpfs rw\n";
    const std::string nasUp = none + "40 39 0:45 / /mnt/shares/NAS rw,nosuid - cifs //nas/media rw\n";
    EXPECT_EQ(pathShareIn(rom, none), PathShare::kOff);        // no such share
    ASSERT_TRUE(saveShare(nas()));
    EXPECT_EQ(pathShareIn(rom, none), PathShare::kOff);        // there, switched off
    ASSERT_TRUE(setShareEnabled(1, true));
    EXPECT_EQ(pathShareIn(rom, none), PathShare::kAwaited);
    EXPECT_EQ(pathShareIn(rom, nasUp), PathShare::kReady);
    // Another share, up or not, is not this one, whatever its name begins with.
    EXPECT_EQ(pathShareIn("/mnt/shares/NAS2/ROMs/snes/a.sfc", nasUp), PathShare::kOff);
    EXPECT_EQ(pathShareIn(rom, none + "41 39 0:46 / /mnt/shares/NAS2 rw - cifs //nas/b rw\n"), PathShare::kAwaited);
    for (const char* other : {"/storage/emulated/0/ROMs/snes/a.sfc", "/storage/1234-ABCD/ROMs/snes/a.sfc",
                              "/data/roms/a.sfc", "/mnt/shares", "/mnt/shares/", ""}) {
        EXPECT_EQ(pathShareIn(other, none), PathShare::kReady) << other;
        EXPECT_EQ(pathShare(other), PathShare::kReady) << other;
    }
    ASSERT_TRUE(deleteShare(1));
    EXPECT_EQ(pathShareIn(rom, none), PathShare::kOff);
}

// The kernel writes the space in a share's name as \040.
TEST_F(SharesTest, AGameOnAShareWithASpaceInItsName) {
    ShareConfig c = nas();
    c.slot = 2;
    c.name = "Share 2";
    ASSERT_TRUE(saveShare(c));
    ASSERT_TRUE(setShareEnabled(2, true));
    const std::string rom = "/mnt/shares/Share 2/snes/a.sfc";
    EXPECT_EQ(pathShareIn(rom, ""), PathShare::kAwaited);
    EXPECT_EQ(pathShareIn(rom, "40 39 0:45 / /mnt/shares/Share\\0402 rw - nfs 1.2.3.4:/e rw\n"), PathShare::kReady);
}

// A rename or another type: a switched-on share is switched off first and stays off.
TEST_F(SharesTest, ARenameLeavesTheShareOff) {
    ASSERT_TRUE(saveShare(nas()));
    ASSERT_TRUE(setShareEnabled(1, true));
    ShareConfig before;
    ASSERT_TRUE(loadShare(1, &before));
    ShareConfig after = before;
    after.name = "Media";
    std::vector<std::string> writes;
    const int id = nanocompat::addPropertyObserver(
            "persist.gammaos.share.1.", [&writes](std::string_view key, std::string_view value) {
                writes.push_back(std::string(key) + "=" + std::string(value));
            });
    const bool ok = saveShareSwitchedOff(before, after);
    nanocompat::removePropertyObserver(id);
    EXPECT_TRUE(ok);
    ASSERT_FALSE(writes.empty());
    EXPECT_EQ(writes.front(), "persist.gammaos.share.1.enabled=0");
    EXPECT_EQ(prop("persist.gammaos.share.1.name"), "Media");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "0");
}

// The settings cannot be written (a full partition): the share stays as it was, on, under its old name.
// It used to be switched off before anybody knew.
TEST_F(SharesTest, ARenameThatCannotBeSavedLeavesTheShareOn) {
    ASSERT_TRUE(saveShare(nas()));
    ASSERT_TRUE(setShareEnabled(1, true));
    ShareConfig before;
    ASSERT_TRUE(loadShare(1, &before));
    ShareConfig after = before;
    after.name = "Media";
    // The store writes nothing over a link that has its file's name.
    const std::string file = dir_ / "persist.props", aside = dir_ / "aside.props";
    ASSERT_EQ(rename(file.c_str(), aside.c_str()), 0);
    ASSERT_EQ(symlink(aside.c_str(), file.c_str()), 0);
    EXPECT_FALSE(saveShareSwitchedOff(before, after));
    EXPECT_FALSE(setShareEnabled(1, false));   // what the Enabled row tells the user
    ASSERT_EQ(unlink(file.c_str()), 0);
    ASSERT_EQ(rename(aside.c_str(), file.c_str()), 0);
    EXPECT_EQ(prop("persist.gammaos.share.1.name"), "NAS");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "1");
    // A value too long for its key is refused before the share is touched, too.
    after.host = std::string(kMaxPropValue + 1, 'h');
    EXPECT_FALSE(saveShareSwitchedOff(before, after));
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "1");
}

// How many more writes of the persist file go through before the disk is full.
static int gWritesLeft = 0;

static void fullDiskAfter(const char* temp) {
    if (strstr(temp, "persist.props") == nullptr) return;
    if (gWritesLeft > 0) gWritesLeft--;
    else ::unlink(temp);
}

// Remove Share on a full disk used to look done: nothing said it was not. When room ran out part way, the
// name was gone already and the password stayed in a slot that counted as free.
TEST_F(SharesTest, AShareThatCannotBeRemovedStaysInTheList) {
    bool removed = false;
    int writes = 0;
    for (; writes < 20; writes++) {   // the disk is full after 0, 1, 2 ... writes
        ASSERT_TRUE(saveShare(nas()));
        ASSERT_TRUE(setShareEnabled(1, true));
        gWritesLeft = writes;
        thimsy::setAtomicWriteTestHook(fullDiskAfter);
        removed = deleteShare(1);
        thimsy::setAtomicWriteTestHook(nullptr);
        ShareConfig left;
        EXPECT_EQ(loadShare(1, &left), !removed) << writes;
        if (removed) break;
        EXPECT_EQ(left.name, "NAS") << writes;
        EXPECT_EQ(firstFreeSlot(), 2) << writes;
        EXPECT_EQ(left.enabled, writes == 0) << writes;
        EXPECT_EQ(left.password, writes < 2 ? "pw,1" : "") << writes;   // the first to go after the switch
    }
    ASSERT_TRUE(removed);
    EXPECT_GT(writes, 2);
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "<unset>");
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "0");
    EXPECT_EQ(firstFreeSlot(), 1);
    EXPECT_FALSE(deleteShare(0));
}

// A nearly full disk: the persist file may get smaller, not larger.
static void noRoomToGrow(const char* temp) {
    const char* base = strstr(temp, ".persist.props.tmp.");
    if (base == nullptr) return;
    const std::string file = std::string(temp, base) + "persist.props";
    struct stat before, after;
    if (::stat(file.c_str(), &before) == 0 && ::stat(temp, &after) == 0 && after.st_size > before.st_size)
        ::unlink(temp);
}

// Add Share's clean-up after a save that ran out of room, and Remove Share on a share never switched on.
TEST_F(SharesTest, AShareNeverSwitchedOnIsRemovedWithoutRoomForANewKey) {
    ASSERT_TRUE(saveShare(nas()));
    thimsy::setAtomicWriteTestHook(noRoomToGrow);
    EXPECT_FALSE(setShareEnabled(1, false));   // a new key: no room
    EXPECT_TRUE(deleteShare(1));
    thimsy::setAtomicWriteTestHook(nullptr);
    EXPECT_EQ(prop("persist.gammaos.share.1.enabled"), "<unset>");
    EXPECT_EQ(prop("persist.gammaos.share.1.pass"), "<unset>");
    EXPECT_EQ(prop("persist.gammaos.share.1.name"), "<unset>");
    EXPECT_EQ(firstFreeSlot(), 1);
}

// Backing out of a new share drops it only while it is what Add Share made: a name, a user or a password
// typed before the server is kept.
TEST_F(SharesTest, OnlyAnUntouchedNewShareIsDropped) {
    ASSERT_TRUE(saveShare(newShare(1, ShareType::kSmb)));
    ShareConfig c;
    ASSERT_TRUE(loadShare(1, &c));
    EXPECT_EQ(c.name, "Share 1");
    EXPECT_TRUE(sameSettings(c, newShare(1, ShareType::kSmb)));   // its own name is not another share's
    const std::vector<std::function<void(ShareConfig&)>> typed = {
        [](ShareConfig& s) { s.name = "NAS"; },
        [](ShareConfig& s) { s.type = ShareType::kFtp; },
        [](ShareConfig& s) { s.path = "media"; },
        [](ShareConfig& s) { s.user = "kris"; },
        [](ShareConfig& s) { s.password = "pw"; },
    };
    for (size_t i = 0; i < typed.size(); i++) {
        ShareConfig edited = c;
        typed[i](edited);
        ASSERT_TRUE(saveShare(edited));
        ShareConfig stored;
        ASSERT_TRUE(loadShare(1, &stored));
        EXPECT_FALSE(sameSettings(stored, newShare(1, ShareType::kSmb))) << i;
    }
}

TEST_F(SharesTest, ANewShareGetsAFreeName) {
    ShareConfig c = nas();
    c.name = "Share 2";   // the user's name for the share in slot 1
    ASSERT_TRUE(saveShare(c));
    EXPECT_EQ(newShare(2, ShareType::kSmb).name, "Share 1");
    EXPECT_EQ(newShare(3, ShareType::kNfs).name, "Share 3");
}

// A slip in the port used to be stored as the default without a word ("80800"), or as part of itself.
TEST(ShareConfigText, APortAsTyped) {
    int port = 7;
    EXPECT_TRUE(parsePort("", &port));
    EXPECT_EQ(port, 0);
    EXPECT_TRUE(parsePort(" 5006 ", &port));
    EXPECT_EQ(port, 5006);
    EXPECT_TRUE(parsePort("65535", &port));
    EXPECT_EQ(port, 65535);
    for (const char* bad : {"65536", "80800", "99999999999999999999", "-1", "445abc", "80 80", ":445"}) {
        EXPECT_FALSE(parsePort(bad, &port)) << bad;
        EXPECT_EQ(port, 65535) << bad;
    }
}

TEST(ShareConfigText, BlanksAroundAFieldGo) {
    EXPECT_EQ(trimmed("192.168.1.10 "), "192.168.1.10");
    EXPECT_EQ(trimmed(" \tnas.local\r\n"), "nas.local");
    EXPECT_EQ(trimmed("My Music"), "My Music");
    EXPECT_EQ(trimmed("  "), "");
    EXPECT_EQ(trimmed(""), "");
}
