// The Quick Menu's "<Emulator> Menu" row (NanoQuickEmuMenu.h; parity item 21,
// docs/linux/design/parity-21-seedlessds-screens.md section 4; DECISIONS.md CU-SEEDLESS-SCREENS-2):
// it shows over a game whose profile says "menu_row": true and has a menu action, nowhere else, and
// Android's shipped profiles never show it.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "NanoCloseLabel.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoQuickEmuMenu.h"

using android::nanohotkeys::Profile;
namespace nanoquick = android::nanoquick;
namespace njson = android::njson;

namespace {

Profile profile(const std::string& text) {
    Profile p;
    EXPECT_TRUE(njson::parse(text, &p.json)) << text;
    p.id = p.json.getString("id");
    p.name = p.json.getString("name", p.id);
    if (const njson::Value* pk = p.json.find("packages"))
        for (const auto& v : pk->arr) p.packages.push_back(v.asString());
    return p;
}

// Linux's merged SeedlessDS profile (mods/hotkeys/seedlessds.json with mods/hotkeys/linux/seedlessds.json
// applied by linux/tools/hotkey_profiles.py): the menu action is Escape, which the frontend reads as
// Android's Back.
const char* kSeedlessLinux = R"({
  "id": "seedlessds", "name": "SeedlessDS", "packages": ["com.seedlessds.app"],
  "definitions": ["seedlessds"],
  "actions": {
    "save_state": {"driver": "key", "key": "F2"},
    "quit": {"driver": "exit"},
    "menu": {"driver": "key", "key": "ESCAPE"}
  },
  "menu_row": true
})";

const char* kRetroArch = R"({
  "id": "retroarch", "name": "RetroArch", "packages": ["com.retroarch.aarch64", "com.retroarch"],
  "actions": {"menu": {"driver": "retroarch_cmd", "command": "MENU_TOGGLE"}}
})";

const char* kFallback = R"({
  "id": "fallback", "name": "Other apps", "packages": ["*"],
  "actions": {"quit": {"driver": "exit"}, "menu": {"driver": "key", "key": "ESCAPE"}},
  "menu_row": true
})";

std::vector<Profile> linuxSet() {
    return {profile(kFallback), profile(kRetroArch), profile(kSeedlessLinux)};
}

}  // namespace

TEST(QuickEmuMenu, ShownOverASeedlessGameWithMenuRow) {
    const std::vector<Profile> set = linuxSet();
    EXPECT_TRUE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", set));
    const Profile* p = nanoquick::emuMenuProfile("com.seedlessds.app", set);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p->id, "seedlessds");
    EXPECT_EQ(nanoquick::emuMenuName(*p), "SeedlessDS");
}

TEST(QuickEmuMenu, HiddenOverARetroArchGame) {
    // RetroArch's profile has a menu action (padd's no-overlay path) but no menu_row.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.retroarch.aarch64", linuxSet()));
}

TEST(QuickEmuMenu, HiddenAtTheHomeAndOverApps) {
    const std::vector<Profile> set = linuxSet();
    // No Close row: the home (cold boot, the overlay as the launcher) or the app has gone.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(false, true, "com.seedlessds.app", set));
    // Not a game in focus.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, false, "com.seedlessds.app", set));
    // Nothing in front.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "", set));
    // The "*" fallback never makes the row, even if it says menu_row.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "org.example.game", set));
}

TEST(QuickEmuMenu, MenuRowFalseOrNotABooleanHidesIt) {
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": false})")}));
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": "true"})")}));
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})")}));
}

TEST(QuickEmuMenu, MenuRowWithoutAMenuActionHidesIt) {
    // No menu action at all.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"quit": {"driver": "exit"}}, "menu_row": true})")}));
    // A menu action that does nothing.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "none"}}, "menu_row": true})")}));
    // Not an object.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": "ESCAPE"}, "menu_row": true})")}));
}

TEST(QuickEmuMenu, TheAppsOwnProfileDecides) {
    // The first profile naming the package decides; a later one with menu_row does not add the row.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, "com.seedlessds.app", {
        profile(R"({"id": "a", "packages": ["com.seedlessds.app"], "actions": {}})"),
        profile(kSeedlessLinux)}));
    // A prefix entry ("net.example.*") serves the package as gammapad's rule says.
    EXPECT_TRUE(nanoquick::emuMenuRowShown(true, true, "net.example.emu", {profile(R"({
      "id": "x", "packages": ["net.example.*"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": true})")}));
}

TEST(QuickEmuMenu, TheNameFallsBackToTheId) {
    Profile p = profile(R"({"id": "seedlessds", "packages": ["com.seedlessds.app"]})");
    p.name.clear();
    EXPECT_EQ(nanoquick::emuMenuName(p), "seedlessds");
}

// The row goes after Power (and after Button Map), never right under Close: the cursor still lands
// on the row after Close (D11; OWNER_DECISIONS_45.md wiibmap53-8), whether the row shows or not.
TEST(QuickEmuMenu, TheLandingRowIsUnchanged) {
    // Close Game, Power, Button Map, SeedlessDS Menu, Wi-Fi ...: row 1 (Power).
    EXPECT_EQ(android::nanoclose::landingRow(true, 5), 1);
    // Without the row: Close Game, Power, Button Map, Wi-Fi: row 1 too.
    EXPECT_EQ(android::nanoclose::landingRow(true, 4), 1);
}

// Android's profiles (mods/hotkeys/*.json, installed as they are by mods/55-hotkeys.sh) never show the
// row: none says menu_row, so Android's Quick Menu is unchanged.
TEST(QuickEmuMenu, AndroidsShippedProfilesNeverShowIt) {
    std::string thimsy;
    for (const std::string& d : {std::string(getenv("THIMSY_DIR") ? getenv("THIMSY_DIR") : ""),
                                 std::string(getenv("HOME") ? getenv("HOME") : "") + "/thimsy"}) {
        if (!d.empty() && access((d + "/mods/hotkeys/seedlessds.json").c_str(), R_OK) == 0) {
            thimsy = d;
            break;
        }
    }
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/hotkeys is not reachable (THIMSY_DIR)";
    const std::vector<Profile> shipped = android::nanohotkeys::loadProfilesFrom({thimsy + "/mods/hotkeys"});
    ASSERT_FALSE(shipped.empty());
    for (const Profile& p : shipped) {
        EXPECT_EQ(p.json.find("menu_row"), nullptr) << p.id;
        for (const std::string& pkg : p.packages) {
            if (pkg == "*") continue;
            EXPECT_FALSE(nanoquick::emuMenuRowShown(true, true, pkg, shipped)) << p.id << " " << pkg;
        }
    }
}
