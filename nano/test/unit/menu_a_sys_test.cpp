// The menus' system rules MENU-A moved onto the seams (docs/linux/DECISIONS.md CU-MENU-A): the
// performance mode nanoApplyPerfClock validated (now platform/seams/PerfMode.h's parseMode), the XMB
// Restore Default Settings confirm (NanoMenuSysRules.h, OQ-RESET, OA-83) and the calibration wizard's
// key (C-5a). Plain C++: also built and run on the host.

#include <gtest/gtest.h>

#include <string.h>

#include <string>

#include "NanoMenuSysRules.h"
#include "NanoPadTransform.h"
#include "platform/seams/PerfMode.h"

using namespace android;

namespace {

// NanoMenu::nanoApplyPerfClock before MENU-A, verbatim but for the result: the script it ran.
std::string oldPerfScript(const char* mode) {
    const char* m = "stock";
    if (mode) {
        if (!strcmp(mode, "max")) m = "max";
        else if (!strcmp(mode, "powersave")) m = "powersave";
        else m = "stock";
    }
    return std::string("/vendor/bin/setclock_") + m + ".sh";
}

}  // namespace

// The firmware's seam runs /vendor/bin/setclock_<modeName>.sh: the same script for every stored value.
TEST(MenuASys, ThePerformanceModeIsValidatedAsBefore) {
    for (const char* v : {"max", "powersave", "stock", "", "MAX", "max ", "fast", "powersave;reboot", "$(x)"}) {
        const std::string script =
            std::string("/vendor/bin/setclock_") + nanoseam::perf::modeName(nanoseam::perf::parseMode(v)) + ".sh";
        EXPECT_EQ(script, oldPerfScript(v)) << '"' << v << '"';
    }
    EXPECT_EQ(nanoseam::perf::parseMode(nullptr), nanoseam::perf::Mode::Stock);
    EXPECT_EQ(oldPerfScript(nullptr), "/vendor/bin/setclock_stock.sh");
}

// Yes erases only where the platform wires the row; No never does.
TEST(MenuASys, RestoreDefaultSettingsErasesOnYesWhereWired) {
    EXPECT_TRUE(menusys::restoreDefaultsConfirmErases(menusys::kRestoreDefaultsYes, true));
    EXPECT_FALSE(menusys::restoreDefaultsConfirmErases(menusys::kRestoreDefaultsYes, false));   // Android until the Cube check
    EXPECT_FALSE(menusys::restoreDefaultsConfirmErases(1, true));                               // No (the default)
    EXPECT_FALSE(menusys::restoreDefaultsConfirmErases(1, false));
    EXPECT_FALSE(menusys::restoreDefaultsConfirmErases(-1, true));
}

// Where Yes erases, the confirm says what goes and what stays; elsewhere it is the template's text.
TEST(MenuASys, RestoreDefaultSettingsSaysWhatGoes) {
    const char* tmpl = "Restores the system software to its default settings.";
    EXPECT_STREQ(menusys::restoreDefaultsText(tmpl, false), tmpl);
    const std::string text = menusys::restoreDefaultsText(tmpl, true);
    for (const char* part : {"Erases", "restarts", "Wi-Fi networks", "Bluetooth devices", "passwords", "emulator settings",
                             "the saves of PPSSPP, Flycast, YabaSanshiro 2, ScummVM and Mupen64Plus",
                             "PortMaster ports with their saves", "saves and files in internal storage", "games drive", "are kept", "Do you want to continue?"})
        EXPECT_NE(text.find(part), std::string::npos) << part;
}

// Nano writes the key padd watches (thimsy-padd's core/Xform.h names it from the same header).
TEST(MenuASys, TheCalibratingKeyIsTheOnePaddWatches) {
    EXPECT_STREQ(padxform::kCalibratingKey, "sys.gammaos.gamepad.calibrating");
}

// The key is written once per change: open, every frame while open, closed, every frame while closed.
TEST(MenuASys, TheCalibratingKeyFollowsTheWizardOnChangesOnly) {
    menusys::OpenKeyFollower f;
    EXPECT_FALSE(f.written());
    EXPECT_EQ(f.follow(false), nullptr);   // closed from the start: nothing written
    EXPECT_STREQ(f.follow(true), "1");
    EXPECT_TRUE(f.written());
    EXPECT_EQ(f.follow(true), nullptr);
    EXPECT_EQ(f.follow(true), nullptr);
    EXPECT_STREQ(f.follow(false), "0");
    EXPECT_FALSE(f.written());
    EXPECT_EQ(f.follow(false), nullptr);
    EXPECT_STREQ(f.follow(true), "1");     // opened again
}
