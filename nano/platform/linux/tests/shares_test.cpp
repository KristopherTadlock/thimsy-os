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
#include <sys/stat.h>

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>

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
    EXPECT_EQ(ss::mountRoot(), "/mnt/shares");   // the session's tmpfs (ShareMounts.h kSharesRoot)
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

    deleteShare(1);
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
