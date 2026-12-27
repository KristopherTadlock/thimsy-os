// Which processes are a package's when nano-rescue acts without system_server (NanoRescueProcs.h,
// PLAN.md section 4): the direct kill after a close with no answer never reaches another package
// that shares the uid.

#include <gtest/gtest.h>

#include <string>

#include "NanoRescueProcs.h"

using namespace android::nanoprocs;

namespace {

const char* const kList =
        "com.retroarch.aarch64 10123 0 /data/user/0/com.retroarch.aarch64 default:targetSdkVersion=34 3003\n"
        "com.example.suite.mail 10200 0 /data/user/0/com.example.suite.mail default 3003\n"
        "com.example.suite.calendar 10200 0 /data/user/0/com.example.suite.calendar default 3003\n"
        "com.android.phone 1001 0 /data/user_de/0/com.android.phone platform 3003\n"
        "com.android.settings 1000 0 /data/user_de/0/com.android.settings platform:privapp 3003\n"
        "broken-line\n";

}  // namespace

TEST(RescueProcs, PackagesListGivesUidsAndSharing) {
    PackageList l;
    l.parse(kList);
    EXPECT_EQ(l.uidOf("com.retroarch.aarch64"), 10123);
    EXPECT_EQ(l.uidOf("com.example.suite.calendar"), 10200);
    EXPECT_EQ(l.uidOf("not.installed"), -1);
    EXPECT_FALSE(l.shared(10123));
    EXPECT_TRUE(l.shared(10200));
}

TEST(RescueProcs, OnItsOwnUidEveryProcessIsThePackages) {
    // Whatever android:process names it (RetroArch's ":remote" or a fully qualified name).
    EXPECT_TRUE(processOfPackage(10123, "com.retroarch.aarch64", "com.retroarch.aarch64", 10123, false));
    EXPECT_TRUE(processOfPackage(10123, "com.retroarch.aarch64:remote", "com.retroarch.aarch64", 10123, false));
    EXPECT_TRUE(processOfPackage(10123, "org.libretro.helper", "com.retroarch.aarch64", 10123, false));
    EXPECT_FALSE(processOfPackage(10124, "com.retroarch.aarch64", "com.retroarch.aarch64", 10123, false));
}

TEST(RescueProcs, OnASharedUidOnlyTheProcessesNamedForThePackage) {
    const std::string mail = "com.example.suite.mail";
    EXPECT_TRUE(processOfPackage(10200, mail, mail, 10200, true));
    EXPECT_TRUE(processOfPackage(10200, mail + ":sync", mail, 10200, true));
    EXPECT_FALSE(processOfPackage(10200, "com.example.suite.calendar", mail, 10200, true));
    EXPECT_FALSE(processOfPackage(10200, mail + "x", mail, 10200, true));   // a longer name is not it
    EXPECT_FALSE(processOfPackage(10200, mail + ":", mail, 10200, true));
    EXPECT_FALSE(processOfPackage(10200, "", mail, 10200, true));
}

TEST(RescueProcs, NeverASystemUidOrAnUnknownPackage) {
    EXPECT_FALSE(processOfPackage(1001, "com.android.phone", "com.android.phone", 1001, false));
    EXPECT_FALSE(processOfPackage(0, "init", "com.example", 0, false));
    EXPECT_FALSE(processOfPackage(10123, "x", "com.example", -1, false));
    EXPECT_FALSE(processOfPackage(10123, "x", "", 10123, false));
}

TEST(RescueProcs, OnlyAnAppsOwnUidSaysThatItIsGone) {
    PackageList l;
    l.parse(kList);
    EXPECT_TRUE(countsAsRunning(l.uidOf("com.retroarch.aarch64"), true));
    EXPECT_FALSE(countsAsRunning(l.uidOf("com.retroarch.aarch64"), false));
    // Android's Settings, opened from Nano: a system uid, whose processes are never collected.
    const int settings = l.uidOf("com.android.settings");
    EXPECT_FALSE(processOfPackage(settings, "com.android.settings", "com.android.settings", settings, false));
    EXPECT_TRUE(countsAsRunning(settings, false));
    EXPECT_TRUE(countsAsRunning(l.uidOf("not.installed"), false));
}

TEST(RescueProcs, TheProcessNameIsCmdlinesFirstArgument) {
    EXPECT_EQ(processName(std::string("com.example.suite.mail:sync\0--flag\0", 35)), "com.example.suite.mail:sync");
    EXPECT_EQ(processName("plain"), "plain");
    EXPECT_EQ(processName(""), "");
}
