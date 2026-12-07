// Who has focus when an overlay is raised (NanoFocus.h, PLAN.md section 2.0, D13): the app really in
// front, however it got there, decides the Close row, what is suspended and what is closed. Nano's
// own launch flag only knows the apps Nano started.

#include <gtest/gtest.h>

#include "NanoFocus.h"

using namespace android::nanofocus;

namespace {
const char* const kRetroArch = "com.retroarch.aarch64";
const char* const kBrave = "com.brave.browser";

// A RetroArch ROM launched by Nano, RetroArch in front.
FocusInputs romInRetroArch() {
    FocusInputs in;
    in.fgPkg = kRetroArch;
    in.launchedPkg = kRetroArch;
    in.romHostPkg = kRetroArch;
    in.romLaunch = true;
    return in;
}
}  // namespace

TEST(Focus, AGameNanoLaunchedIsTheGame) {
    const Focus f = resolve(romInRetroArch());
    EXPECT_TRUE(f.kind == FocusKind::Game);
    EXPECT_EQ(f.pkg, kRetroArch);
    EXPECT_TRUE(f.any());
    EXPECT_TRUE(f.game());
}

TEST(Focus, ABrowserTheGameOpenedIsAnAppNotTheGame) {
    // The launch signals still name the game (launch_rom set, launched_pkg RetroArch), but the browser
    // is in front: it is what gets suspended and closed, and it is an app.
    FocusInputs in = romInRetroArch();
    in.fgPkg = kBrave;
    const Focus f = resolve(in);
    EXPECT_TRUE(f.kind == FocusKind::App);
    EXPECT_EQ(f.pkg, kBrave);
    EXPECT_FALSE(f.game());
}

TEST(Focus, AnAppStartedOutsideNanosLauncherHasFocus) {
    // At Nano's home nothing was launched (app_launched=0, no launched_pkg), then adb, a USB-attach
    // intent or a notification brought an app up; the overlay is hidden, not up as the launcher.
    FocusInputs in;
    in.fgPkg = "org.ppsspp.ppsspp";
    const Focus f = resolve(in);
    EXPECT_TRUE(f.kind == FocusKind::App);
    EXPECT_EQ(f.pkg, "org.ppsspp.ppsspp");
}

TEST(Focus, NanosMenusHaveFocusAtTheHomeEvenWithAStaleForegroundPackage) {
    // fg_pkg keeps naming the last activity after it went away: the home decides first.
    FocusInputs in = romInRetroArch();
    in.coldBootHome = true;
    EXPECT_FALSE(resolve(in).any());
    in.coldBootHome = false;
    in.nanoShownAsHome = true;
    EXPECT_FALSE(resolve(in).any());
    EXPECT_TRUE(resolve(in).pkg.empty());
}

TEST(Focus, ADrasticNanoSessionIsTheNativeGame) {
    FocusInputs in;
    in.drasticSession = true;
    in.fgPkg = kBrave;   // stale: drastic-nano draws on its own layer, no activity
    const Focus f = resolve(in);
    EXPECT_TRUE(f.kind == FocusKind::NativeGame);
    EXPECT_TRUE(f.pkg.empty());
    EXPECT_TRUE(f.game());
    // The home still comes first.
    in.nanoShownAsHome = true;
    EXPECT_FALSE(resolve(in).any());
}

TEST(Focus, SystemPackagesNeverHaveFocus) {
    for (const char* pkg : {"android", "com.android.systemui", "com.android.launcher3", "com.gammaos.shadercontrol",
                            "", "nodots", "launcher"}) {
        SCOPED_TRACE(pkg);
        FocusInputs in;
        in.fgPkg = pkg;
        EXPECT_FALSE(resolve(in).any());
        EXPECT_TRUE(isSystemPkg(pkg));
    }
    // Real apps, including Thimsy's own app packages, are apps.
    for (const char* pkg : {"com.android.settings", "com.android.tv.settings", "com.gammaos.drasticsf", kRetroArch}) {
        SCOPED_TRACE(pkg);
        EXPECT_FALSE(isSystemPkg(pkg));
        FocusInputs in;
        in.fgPkg = pkg;
        EXPECT_TRUE(resolve(in).kind == FocusKind::App);
    }
}

TEST(Focus, RetroArchFromItsOwnIconIsAnApp) {
    FocusInputs in;
    in.fgPkg = kRetroArch;
    in.launchedPkg = kRetroArch;   // launched as an app: no ROM signals
    EXPECT_TRUE(resolve(in).kind == FocusKind::App);
}

TEST(Focus, AStaleRomFromAnEarlierLaunchDoesNotMakeAnotherPackageAGame) {
    FocusInputs in;
    in.fgPkg = "org.ppsspp.ppsspp";
    in.romHostPkg = kRetroArch;    // the earlier launch's game
    in.romLaunch = true;
    EXPECT_TRUE(resolve(in).kind == FocusKind::App);
    // And a ROM launch with no host package recorded is not a game either.
    in.fgPkg = kRetroArch;
    in.romHostPkg.clear();
    EXPECT_TRUE(resolve(in).kind == FocusKind::App);
}

TEST(Focus, StandaloneEmulatorRomsAreGames) {
    FocusInputs in;
    in.fgPkg = "org.ppsspp.ppsspp";
    in.romHostPkg = "org.ppsspp.ppsspp";
    in.romLaunch = true;
    EXPECT_TRUE(resolve(in).kind == FocusKind::Game);
}

TEST(Focus, FocusCompares) {
    EXPECT_TRUE(resolve(romInRetroArch()) == resolve(romInRetroArch()));
    FocusInputs other = romInRetroArch();
    other.fgPkg = kBrave;
    EXPECT_FALSE(resolve(romInRetroArch()) == resolve(other));
}
