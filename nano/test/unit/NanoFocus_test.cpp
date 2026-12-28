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

TEST(Focus, ANativeSessionIsTheNativeGame) {
    FocusInputs in;
    in.nativeSession = true;
    in.fgPkg = kBrave;   // stale: a native game draws on its own layer, no activity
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
    for (const char* pkg : {"com.android.settings", "com.android.tv.settings", "com.example.gamehost", kRetroArch}) {
        SCOPED_TRACE(pkg);
        EXPECT_FALSE(isSystemPkg(pkg));
        FocusInputs in;
        in.fgPkg = pkg;
        EXPECT_TRUE(resolve(in).kind == FocusKind::App);
    }
}

TEST(Focus, ThePhotoPickerIsNeverSuspendedOrClosed) {
    // A browser Nano launched opened Android's photo picker: fg_pkg names MediaProvider, whose process
    // serves /storage to every app.
    for (const char* pkg : {"com.android.providers.media.module", "com.google.android.providers.media.module"}) {
        SCOPED_TRACE(pkg);
        FocusInputs in;
        in.fgPkg = pkg;
        in.launchedPkg = kBrave;
        in.appLaunched = true;
        EXPECT_FALSE(resolve(in).any());
        EXPECT_TRUE(resolve(in).pkg.empty());
        // Resume still shows the picker again, not Nano's home, whoever started the app under it (the
        // overlay is up over it, not as the home: the next test).
        ReturnInputs r;
        r.fgPkg = pkg;
        r.fgPublished = true;
        EXPECT_TRUE(appToReturnTo(r));
        r.appLaunched = true;
        EXPECT_TRUE(appToReturnTo(r));
    }
}

TEST(Focus, TheMenuGoesOverThePhotoPicker) {
    // An app Nano launched (a browser) or one it did not (a USB attach, adb) opened the picker: the menu
    // goes over it as over an app, with nothing to suspend or close, and Resume goes back to it.
    for (bool launched : {true, false}) {
        SCOPED_TRACE(launched);
        FocusInputs in;
        in.fgPkg = "com.google.android.providers.media.module";
        in.appLaunched = launched;
        if (launched) in.launchedPkg = kBrave;
        const Focus f = resolve(in);
        EXPECT_TRUE(f.storageUi);
        EXPECT_TRUE(f.shownKind() == FocusKind::App);
        EXPECT_FALSE(f.any());
        EXPECT_FALSE(f.game());
        EXPECT_TRUE(f.pkg.empty());
        ReturnInputs r;
        r.fgPkg = in.fgPkg;
        r.fgPublished = true;
        r.appLaunched = launched;
        r.raisePkg = f.pkg;
        r.asLauncher = !launched && f.shownKind() == FocusKind::None;   // overlayShow's appBehind
        EXPECT_TRUE(appToReturnTo(r));
    }
}

TEST(Focus, AtNanosHomeThePhotoPickerIsNotInFront) {
    FocusInputs in;
    in.fgPkg = "com.google.android.providers.media.module";
    FocusInputs home = in;
    home.nanoShownAsHome = true;
    FocusInputs cold = in;
    cold.coldBootHome = true;
    FocusInputs gone = in;   // closed: fg_pkg still names it, with no task or no process
    gone.fgGone = true;
    for (const FocusInputs& i : {home, cold, gone}) {
        const Focus f = resolve(i);
        EXPECT_FALSE(f.storageUi);
        EXPECT_TRUE(f.shownKind() == FocusKind::None);
    }
    // Up as the home, nothing is returned to, whatever fg_pkg names.
    ReturnInputs r;
    r.fgPkg = in.fgPkg;
    r.fgPublished = true;
    r.asLauncher = true;
    EXPECT_FALSE(appToReturnTo(r));
}

TEST(Focus, WhatIsShownIsTheFocusForEverythingElse) {
    for (FocusKind k : {FocusKind::None, FocusKind::App, FocusKind::Game, FocusKind::NativeGame}) {
        Focus f;
        f.kind = k;
        EXPECT_TRUE(f.shownKind() == k);
    }
    // SystemUI in front is Nano's home, not a screen to go over.
    FocusInputs in;
    in.fgPkg = "com.android.systemui";
    EXPECT_TRUE(resolve(in).shownKind() == FocusKind::None);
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

TEST(Focus, FrontPkgFallsBackToTheLaunchOnlyBeforeFgPkgIsPublished) {
    // system_server not up yet: the app Nano launched stands in.
    EXPECT_EQ(frontPkg("", false, true, kRetroArch), kRetroArch);
    // Published and empty (the last app exited): no app, whatever app_launched still says (test 47).
    EXPECT_EQ(frontPkg("", true, true, kRetroArch), "");
    // Nothing launched: nothing.
    EXPECT_EQ(frontPkg("", false, false, kRetroArch), "");
    // A published package wins.
    EXPECT_EQ(frontPkg(kBrave, true, true, kRetroArch), kBrave);
    // And nothing has focus when no app is in front.
    FocusInputs in = romInRetroArch();
    in.fgPkg = frontPkg("", true, true, kRetroArch);
    EXPECT_FALSE(resolve(in).any());
}

namespace {
// The overlay up over a RetroArch game Nano launched, the game in front.
ReturnInputs overTheGame() {
    ReturnInputs in;
    in.appLaunched = true;
    in.raisePkg = kRetroArch;
    in.fgPkg = kRetroArch;
    in.fgPublished = true;
    return in;
}
}  // namespace

TEST(Focus, TheOverlayLowersOntoAGameStillThere) {
    EXPECT_TRUE(appToReturnTo(overTheGame()));
    // Before fg_pkg is published, Nano's launch flag decides.
    ReturnInputs early = overTheGame();
    early.fgPkg.clear();
    early.fgPublished = false;
    EXPECT_TRUE(appToReturnTo(early));
}

TEST(Focus, TheHomeIsNeverLoweredOntoNothing) {
    // Test 47: up as Nano's home after RetroArch exited, with fg_pkg still naming it.
    ReturnInputs in = overTheGame();
    in.asLauncher = true;
    in.appLaunched = false;
    EXPECT_FALSE(appToReturnTo(in));
    // Even with Nano's launch flag or a stale package left behind.
    in.appLaunched = true;
    EXPECT_FALSE(appToReturnTo(in));
}

TEST(Focus, NoTaskLeftMeansNothingToReturnTo) {
    ReturnInputs in = overTheGame();
    in.fgPkg.clear();   // system_server cleared fg_pkg: no task left
    EXPECT_FALSE(appToReturnTo(in));
    in.appLaunched = false;
    EXPECT_FALSE(appToReturnTo(in));
}

TEST(Focus, AnAppThatLeftWhileTheMenuWasUpIsNotReturnedTo) {
    // An app Nano did not launch (D13), gone from the front: the launcher's own menus took its place.
    ReturnInputs in;
    in.raisePkg = "org.ppsspp.ppsspp";
    in.fgPkg = "com.android.systemui";
    in.fgPublished = true;
    EXPECT_FALSE(appToReturnTo(in));
    // Still in front: back to it.
    in.fgPkg = "org.ppsspp.ppsspp";
    EXPECT_TRUE(appToReturnTo(in));
    // Another app came up under the menu: lowering shows it.
    in.fgPkg = kBrave;
    EXPECT_TRUE(appToReturnTo(in));
    // Nano's own pause activity over the game (the PSP clock): the game is beneath it.
    in.fgPkg = kNanoPausePkg;
    EXPECT_TRUE(appToReturnTo(in));
    in.raisePkg.clear();
    EXPECT_FALSE(appToReturnTo(in));
}

TEST(Focus, NativeSessionAndThePspClockKeepTheirOwnLowering) {
    ReturnInputs in;
    in.fgPublished = true;   // no task: a native game draws on its own layer
    in.nativeSession = true;
    EXPECT_TRUE(appToReturnTo(in));
    in.nativeSession = false;
    in.pspClockStandalone = true;
    EXPECT_TRUE(appToReturnTo(in));
    // But never the home.
    in.asLauncher = true;
    EXPECT_FALSE(appToReturnTo(in));
}

TEST(Focus, FocusCompares) {
    EXPECT_TRUE(resolve(romInRetroArch()) == resolve(romInRetroArch()));
    FocusInputs other = romInRetroArch();
    other.fgPkg = kBrave;
    EXPECT_FALSE(resolve(romInRetroArch()) == resolve(other));
}

// ---- An app that is not really there has no focus (closeapp52) ---------------------------------------
// fg_pkg names the top task of the main screen, also a stopped one in the background, one whose process
// is gone, or one Nano left running behind its home. None of them is "an app open" for the Close App row.

namespace {
bool alive(int) { return true; }
bool dead(int) { return false; }
}  // namespace

TEST(FocusLive, FgLiveReadsSystemServersWord) {
    // Not published (an older system_server) or empty text: not known, so never gone.
    EXPECT_FALSE(fgGone(false, "0", alive));
    EXPECT_FALSE(fgGone(true, "", alive));
    EXPECT_FALSE(fgGone(true, "junk", dead));
    // "0": no task in front or no process.
    EXPECT_TRUE(fgGone(true, "0", alive));
    // A process id: gone only when that process is not running.
    EXPECT_FALSE(fgGone(true, "4242", alive));
    EXPECT_TRUE(fgGone(true, "4242", dead));
    // "-1": in front, process not known: never gone.
    EXPECT_FALSE(fgGone(true, "-1", dead));
    EXPECT_FALSE(fgGone(true, "-", dead));
    EXPECT_FALSE(fgGone(true, "99999999999999", dead));
}

TEST(FocusLive, ABackgroundTaskOrADeadProcessIsNotAnAppInFront) {
    FocusInputs in;
    in.fgPkg = "org.ppsspp.ppsspp";
    EXPECT_TRUE(resolve(in).any());
    in.fgGone = true;   // the task is stopped in the background, or its process does not run
    EXPECT_FALSE(resolve(in).any());
    // Also for a game this launch started (a launch that failed leaves its task behind).
    FocusInputs game = romInRetroArch();
    game.fgGone = true;
    EXPECT_FALSE(resolve(game).any());
    EXPECT_FALSE(resolve(game).game());
}

TEST(FocusLive, AnAppNanoLeftRunningBehindTheHomeHasNoFocus) {
    FocusInputs in;
    in.fgPkg = kBrave;
    in.leftPkg = kBrave;
    EXPECT_FALSE(resolve(in).any());
    // Launched by Nano again: in front.
    in.appLaunched = true;
    EXPECT_TRUE(resolve(in).any());
    // Another package in front (the left one only matters for its own name).
    in.appLaunched = false;
    in.fgPkg = "org.ppsspp.ppsspp";
    EXPECT_TRUE(resolve(in).any());
    // No record: in front.
    in.fgPkg = kBrave;
    in.leftPkg.clear();
    EXPECT_TRUE(resolve(in).any());
}

// ---- the launch the platform runs (Linux: nothing publishes fg_pkg) ----------------------------------

TEST(FocusRunning, ALinuxGameHasFocusSoItCanBeClosedAndPaused) {
    FocusInputs in;   // what the first ARC-D run had: app_launched and no package at all
    in.appLaunched = true;
    EXPECT_FALSE(resolve(in).any());
    in.runningPkg = "com.retroarch.aarch64";
    in.romLaunch = true;
    Focus f = resolve(in);
    EXPECT_TRUE(f.kind == FocusKind::Game);
    EXPECT_EQ(f.pkg, "com.retroarch.aarch64");
    in.romLaunch = false;   // a port or an app with no ROM
    EXPECT_TRUE(resolve(in).kind == FocusKind::App);
}

TEST(FocusRunning, AnEmulatorWithNoPackageCountsToo) {
    FocusInputs in;
    in.romLaunch = true;
    in.runningPkg = "emu:prboom";   // no dot: rule 3 would call it the system's
    ASSERT_TRUE(isSystemPkg(in.runningPkg));
    const Focus f = resolve(in);
    EXPECT_TRUE(f.kind == FocusKind::Game);
    EXPECT_EQ(f.pkg, "emu:prboom");
}

TEST(FocusRunning, TheHomeAndANativeGameStillComeFirst) {
    FocusInputs in;
    in.runningPkg = "com.retroarch.aarch64";
    in.nanoShownAsHome = true;
    EXPECT_FALSE(resolve(in).any());
    in.nanoShownAsHome = false;
    in.coldBootHome = true;
    EXPECT_FALSE(resolve(in).any());
    in.coldBootHome = false;
    in.nativeSession = true;
    EXPECT_TRUE(resolve(in).kind == FocusKind::NativeGame);
}

TEST(FocusLive, ANativeSessionIsNotAffectedByTheTaskList) {
    // A native session has no package and no task: fg_live says nothing about it.
    FocusInputs in;
    in.nativeSession = true;
    in.fgGone = true;
    EXPECT_TRUE(resolve(in).kind == FocusKind::NativeGame);
}

TEST(FocusLive, TheOverlayDoesNotLowerOntoAGoneOrLeftApp) {
    ReturnInputs in;
    in.fgPkg = kBrave;
    in.fgPublished = true;
    EXPECT_TRUE(appToReturnTo(in));   // another app came up under the menu
    in.fgGone = true;
    EXPECT_FALSE(appToReturnTo(in));
    in.fgGone = false;
    in.leftPkg = kBrave;
    EXPECT_FALSE(appToReturnTo(in));
    // Nano's own launch is not decided by the record.
    in.appLaunched = true;
    EXPECT_TRUE(appToReturnTo(in));
}
