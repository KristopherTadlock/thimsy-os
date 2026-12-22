// owner54-7: the image's YabaSanshiro 2 build in place of an older one (NanoAppRefresh.h).

#include <gtest/gtest.h>

#include "NanoAppRefresh.h"

#include <map>
#include <set>
#include <string>
#include <vector>

using namespace android::nanoapprefresh;

namespace {

const char kYaba[] = "org.devmiyax.yabasanshioro2";
const char kApk[] = "/system/etc/YabaSanshiro2-1.20.55-thimsy7.apk";
const char kList[] =
    "# display name | package | source | condition | post-install hook\n"
    "RetroArch|com.retroarch.aarch64|/system/etc/RetroArch_aarch64.apk||post_retroarch\n"
    "YabaSanshiro 2 Saturn emulator|org.devmiyax.yabasanshioro2|/system/etc/YabaSanshiro2-1.20.55-thimsy7.apk||\n";

// A device: the installed base.apk, whether it is the image's file, what pm install answers.
struct Device {
    std::string list = kList;
    std::string installed = "/data/app/~~x==/org.devmiyax.yabasanshioro2-y==/base.apk";   // "" not installed
    bool same = false;
    bool running = false;
    bool stop = false;
    std::string installAnswer = "Success\n";
    int installStatus = 0;
    int pathStatus = 0;                  // pm path's status when installed (1 is "not installed")
    std::vector<std::string> installs;   // the commands run to install
    std::vector<std::string> told;       // what installing() was told

    Env env() {
        Env e;
        e.readFile = [this](const std::string& p, std::string* out) {
            if (p != kAppsList) return false;
            *out = list;
            return true;
        };
        e.exists = [](const std::string& p) { return p == kApk; };
        e.run = [this](const std::vector<std::string>& a, std::string* out, int) {
            if (a.size() == 3 && a[1] == "path") {
                if (installed.empty()) return 1;
                if (pathStatus != 0) return pathStatus;
                *out = "package:" + installed + "\npackage:/data/app/x/split_config.arm64_v8a.apk\n";
                return 0;
            }
            installs.push_back(a.back());
            *out = installAnswer;
            return installStatus;
        };
        e.sameBytes = [this](const std::string& a, const std::string& b) {
            EXPECT_EQ(a, installed);
            EXPECT_EQ(b, kApk);
            return same;
        };
        e.running = [this](const std::string& pkg) { return running && pkg == kYaba; };
        e.stop = [this] { return stop; };
        e.installing = [this](const std::string& pkg) { told.push_back(pkg); };
        return e;
    }
};

}  // namespace

TEST(AppRefresh, TheImagesApkAndTheInstalledBase) {
    EXPECT_EQ(imageApk(kList, kYaba), kApk);
    EXPECT_EQ(imageApk(kList, "com.retroarch.aarch64"), "/system/etc/RetroArch_aarch64.apk");
    EXPECT_EQ(imageApk(kList, "org.other"), "");
    // Not an image path, or not a plain one: never put on pm's command line.
    EXPECT_EQ(imageApk("Y|org.devmiyax.yabasanshioro2|/data/local/tmp/y.apk||\n", kYaba), "");
    EXPECT_EQ(imageApk("Y|org.devmiyax.yabasanshioro2|/system/etc/a b.apk||\n", kYaba), "");
    EXPECT_EQ(imageApk("Y|org.devmiyax.yabasanshioro2|/system/etc/a;reboot.apk||\n", kYaba), "");
    EXPECT_EQ(imageApk("Y|org.devmiyax.yabasanshioro2|/system/../data/y.apk||\n", kYaba), "");
    EXPECT_EQ(imageApk("#Y|org.devmiyax.yabasanshioro2|/system/etc/y.apk||\n", kYaba), "");
    EXPECT_EQ(baseApk("package:/data/app/a/base.apk\npackage:/data/app/a/split_x.apk\n"), "/data/app/a/base.apk");
    EXPECT_EQ(baseApk("package:/data/app/a/split_x.apk\n"), "");
    EXPECT_EQ(baseApk(""), "");
}

TEST(AppRefresh, AnOlderBuildIsReplacedInPlace) {
    Device d;
    const Report r = refresh(d.env());
    EXPECT_EQ(r.outcome, Outcome::kDone);
    ASSERT_EQ(d.installs.size(), 1u);
    EXPECT_EQ(d.installs[0], std::string("exec /system/bin/pm install -r ") + kApk + " 2>&1");
}

TEST(AppRefresh, TheImagesBuildOrNoneIsLeft) {
    Device same;
    same.same = true;
    EXPECT_EQ(refresh(same.env()).outcome, Outcome::kNothing);
    EXPECT_TRUE(same.installs.empty());
    Device none;   // not installed: setup's to install
    none.installed.clear();
    EXPECT_EQ(refresh(none.env()).outcome, Outcome::kNothing);
    EXPECT_TRUE(none.installs.empty());
    Device notInList;
    notInList.list = "RetroArch|com.retroarch.aarch64|/system/etc/RetroArch_aarch64.apk||\n";
    EXPECT_EQ(refresh(notInList.env()).outcome, Outcome::kNothing);
    EXPECT_TRUE(notInList.installs.empty());
}

TEST(AppRefresh, RunningOrAGameStartingWaits) {
    Device running;
    running.running = true;
    EXPECT_EQ(refresh(running.env()).outcome, Outcome::kWaiting);
    EXPECT_TRUE(running.installs.empty());
    Device game;
    game.stop = true;
    EXPECT_EQ(refresh(game.env()).outcome, Outcome::kWaiting);
    EXPECT_TRUE(game.installs.empty());
}

TEST(AppRefresh, ThePackageServiceNotAnsweringWaits) {
    Device d;
    d.pathStatus = 255;   // a timeout or a dead package service: not "not installed"
    EXPECT_EQ(refresh(d.env()).outcome, Outcome::kWaiting);
    EXPECT_TRUE(d.installs.empty());
    EXPECT_TRUE(d.told.empty());
}

TEST(AppRefresh, TheLaunchIsToldWhileItInstalls) {
    Device d;
    EXPECT_EQ(refresh(d.env()).outcome, Outcome::kDone);
    ASSERT_EQ(d.told.size(), 2u);
    EXPECT_EQ(d.told[0], kYaba);
    EXPECT_EQ(d.told[1], "");
    Device failed;
    failed.installAnswer = "Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]\n";
    failed.installStatus = 1;
    refresh(failed.env());
    ASSERT_EQ(failed.told.size(), 2u);
    EXPECT_EQ(failed.told[1], "");
}

TEST(AppRefresh, ANewerOrDifferentlySignedAppIsTheUsers) {
    for (const char* why : {"Failure [INSTALL_FAILED_VERSION_DOWNGRADE: Downgrade detected]\n",
                            "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: signatures do not match]\n"}) {
        Device d;
        d.installAnswer = why;
        d.installStatus = 1;
        EXPECT_EQ(refresh(d.env()).outcome, Outcome::kNothing) << why;
    }
    Device failed;
    failed.installAnswer = "Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]\n";
    failed.installStatus = 1;
    EXPECT_EQ(refresh(failed.env()).outcome, Outcome::kFailed);
}
