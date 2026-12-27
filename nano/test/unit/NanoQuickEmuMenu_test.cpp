// The Quick Menu's "<Emulator> Menu" row (NanoQuickEmuMenu.h; parity item 21,
// docs/linux/design/parity-21-seedlessds-screens.md section 4; DECISIONS.md CU-SEEDLESS-SCREENS-2 and
// CU-ARCD-PAD-MENUS-2): it shows over an emulator whose profile says "menu_row": true and has a menu
// action, with a game or opened as an app, nowhere else, and Android's shipped profiles never show it.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoCloseLabel.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoQuickEmuMenu.h"
#include "nano_test_util.h"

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

// Linux's merged RetroArch profile, which serves its cores' definitions too: a core definition with no
// Android package is "emu:<id>" to Nano (NanoFocus.h). It has a menu action and no row: RetroArch's menu has
// its own button combination, and Applications lists RetroArch (CU-ARCD-RA-MENU).
const char* kRetroArch = R"({
  "id": "retroarch", "name": "RetroArch", "packages": ["com.retroarch.aarch64", "com.retroarch"],
  "definitions": ["retroarch", "bsnes", "swanstation"],
  "actions": {"menu": {"driver": "retroarch_cmd", "command": "MENU_TOGGLE"}}
})";

const char* kPpsspp = R"({
  "id": "ppsspp", "name": "PPSSPP", "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"],
  "definitions": ["ppsspp"], "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": true
})";

const char* kFlycast = R"({
  "id": "flycast", "name": "Flycast", "packages": ["com.flycast.emulator"],
  "definitions": ["flycast"], "actions": {"menu": {"driver": "key", "key": "TAB"}}, "menu_row": true
})";

const char* kScummvm = R"({
  "id": "scummvm", "name": "ScummVM", "packages": ["org.scummvm.scummvm"], "definitions": ["scummvm"],
  "actions": {"menu": {"driver": "key", "key": "F5", "mods": ["CTRL"]}}, "menu_row": true
})";

const char* kJoey64 = R"({
  "id": "joey64", "name": "Joey64", "packages": ["com.joeysretro.joey64"],
  "definitions": ["joey64"], "actions": {"menu": {"driver": "key", "key": "BACK"}}, "menu_row": true
})";

// Mupen64Plus draws no menu: its Linux profile says nothing (hotkey_profiles.py leaves "no_menu" out).
const char* kMupen = R"({
  "id": "mupen64plus-fz", "name": "Mupen64Plus", "packages": ["org.mupen64plusae.v3.fzurita"],
  "definitions": ["mupen64plus"], "actions": {"save_state": {"driver": "key", "key": "F5"}}
})";

const char* kFallback = R"({
  "id": "fallback", "name": "Other apps", "packages": ["*"], "definitions": ["portmaster", "cog"],
  "actions": {"quit": {"driver": "exit"}, "menu": {"driver": "key", "key": "ESCAPE"}},
  "menu_row": true
})";

std::vector<Profile> linuxSet() {
    return {profile(kFallback), profile(kRetroArch), profile(kSeedlessLinux), profile(kPpsspp),
            profile(kFlycast), profile(kScummvm), profile(kJoey64), profile(kMupen)};
}

}  // namespace

TEST(QuickEmuMenu, ShownOverASeedlessGameWithMenuRow) {
    const std::vector<Profile> set = linuxSet();
    EXPECT_TRUE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", set));
    const Profile* p = nanoquick::emuMenuProfile("com.seedlessds.app", set);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p->id, "seedlessds");
    EXPECT_EQ(nanoquick::emuMenuName(*p), "SeedlessDS");
}

// Each emulator whose menu a handheld's buttons do not open, by what Nano has in front: its definition's first package.
TEST(QuickEmuMenu, ShownOverEveryEmulatorThatNeedsIt) {
    const std::vector<Profile> set = linuxSet();
    const struct { const char* pkg; const char* name; } cases[] = {
        {"org.ppsspp.ppsspp", "PPSSPP"},     {"com.flycast.emulator", "Flycast"},
        {"org.scummvm.scummvm", "ScummVM"},  {"com.joeysretro.joey64", "Joey64"},
        {"com.seedlessds.app", "SeedlessDS"},
    };
    for (const auto& c : cases) {
        // Over a game and over the emulator opened from Applications alike: the focus's kind is not asked.
        EXPECT_TRUE(nanoquick::emuMenuRowShown(true, c.pkg, set)) << c.pkg;
        const Profile* p = nanoquick::emuMenuProfile(c.pkg, set);
        ASSERT_NE(p, nullptr) << c.pkg;
        EXPECT_EQ(nanoquick::emuMenuName(*p), c.name);
    }
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "org.mupen64plusae.v3.fzurita", set));   // draws no menu
}

// CU-ARCD-RA-MENU: over a RetroArch game, RetroArch's own menu and a single core's game alike.
TEST(QuickEmuMenu, NotShownOverRetroArch) {
    const std::vector<Profile> set = linuxSet();
    for (const char* pkg : {"com.retroarch.aarch64", "com.retroarch", "emu:retroarch", "emu:bsnes", "emu:swanstation"}) {
        EXPECT_FALSE(nanoquick::emuMenuRowShown(true, pkg, set)) << pkg;
        const Profile* p = nanoquick::emuProfileOf(pkg, set);
        ASSERT_NE(p, nullptr) << pkg;
        EXPECT_EQ(p->id, "retroarch") << pkg;   // its profile is found, and asks for no row
    }
}

// A definition with no Android package: thimsy-padd's rule, the profile's id, else its "definitions".
TEST(QuickEmuMenu, ADefinitionWithNoPackageFindsTheProfileThatServesIt) {
    std::vector<Profile> set = linuxSet();
    set.push_back(profile(R"({"id": "suite", "name": "Suite", "packages": ["org.example.suite"],
      "definitions": ["suite-gb", "suite-md"],
      "actions": {"menu": {"driver": "key", "key": "TAB"}}, "menu_row": true})"));
    for (const char* def : {"emu:suite-gb", "emu:suite-md"}) {
        EXPECT_TRUE(nanoquick::emuMenuRowShown(true, def, set)) << def;
        const Profile* p = nanoquick::emuMenuProfile(def, set);
        ASSERT_NE(p, nullptr) << def;
        EXPECT_EQ(p->id, "suite") << def;
    }
    EXPECT_TRUE(nanoquick::emuMenuRowShown(true, "emu:ppsspp", set));   // by its id
    // A profile with the definition's own id comes before one that lists it.
    std::vector<Profile> own = set;
    own.push_back(profile(R"({"id": "suite-gb", "packages": [], "actions": {}})"));
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "emu:suite-gb", own));
    // Not served, the fallback's, and no id at all.
    for (const char* none : {"emu:mednafen-psx-hw", "emu:portmaster", "emu:cog", "emu:fallback", "emu:", "emu:mupen64plus"})
        EXPECT_FALSE(nanoquick::emuMenuRowShown(true, none, set)) << none;
}

TEST(QuickEmuMenu, HiddenAtTheHomeAndOverOtherApps) {
    const std::vector<Profile> set = linuxSet();
    // No Close row: the home (cold boot, the overlay as the launcher) or the app has gone.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(false, "com.seedlessds.app", set));
    // Nothing in front.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "", set));
    // The "*" fallback never makes the row, even if it says menu_row.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "org.example.game", set));
}

TEST(QuickEmuMenu, MenuRowFalseOrNotABooleanHidesIt) {
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": false})")}));
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": "true"})")}));
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})")}));
}

TEST(QuickEmuMenu, MenuRowWithoutAMenuActionHidesIt) {
    // No menu action at all.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"quit": {"driver": "exit"}}, "menu_row": true})")}));
    // A menu action that does nothing.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": {"driver": "none"}}, "menu_row": true})")}));
    // Not an object.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {profile(R"({
      "id": "seedlessds", "packages": ["com.seedlessds.app"],
      "actions": {"menu": "ESCAPE"}, "menu_row": true})")}));
}

TEST(QuickEmuMenu, TheAppsOwnProfileDecides) {
    // The first profile naming the package decides; a later one with menu_row does not add the row.
    EXPECT_FALSE(nanoquick::emuMenuRowShown(true, "com.seedlessds.app", {
        profile(R"({"id": "a", "packages": ["com.seedlessds.app"], "actions": {}})"),
        profile(kSeedlessLinux)}));
    // A prefix entry ("net.example.*") serves the package as gammapad's rule says.
    EXPECT_TRUE(nanoquick::emuMenuRowShown(true, "net.example.emu", {profile(R"({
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
    const std::string thimsy = nanotest::buildRepo("mods/hotkeys/seedlessds.json");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/hotkeys is not reachable (THIMSY_DIR)";
    const std::vector<Profile> shipped = android::nanohotkeys::loadProfilesFrom({thimsy + "/mods/hotkeys"});
    ASSERT_FALSE(shipped.empty());
    for (const Profile& p : shipped) {
        EXPECT_EQ(p.json.find("menu_row"), nullptr) << p.id;
        for (const std::string& pkg : p.packages) {
            if (pkg == "*") continue;
            EXPECT_FALSE(nanoquick::emuMenuRowShown(true, pkg, shipped)) << p.id << " " << pkg;
        }
    }
}
