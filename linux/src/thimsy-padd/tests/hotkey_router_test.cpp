// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey router's core (core/HotkeyRouter.h; docs/linux/overlay.md 5.2; HOTKEYS.md "Drivers",
// "Profiles"; DECISIONS.md CU-PADD-ROUTER) with a fake clock: the key names, the profiles, and each
// driver's timing (the 100 ms tap, a hold and what lets it go, a sequence held back and resumed, the
// "then" fallback), the stage's verbs and the session's quit-game without a stage.
// tests/traces/router.trace runs the same router through the daemon's Router.
#include "core/HotkeyRouter.h"

#include <linux/input.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"

using namespace padd;

namespace {

constexpr int64_t kMs = HotkeyRouter::kMs;

// The output as lines: "keys KEY_F2 1 KEY_LEFTCTRL 1", "stage close", "quit-game", "note ...".
std::vector<std::string> lines(const std::vector<HotkeyOut>& out) {
    std::vector<std::string> l;
    for (const HotkeyOut& o : out) {
        switch (o.kind) {
            case HotkeyOut::Kind::Keys: {
                std::string s = "keys";
                for (const OutEvent& e : o.keys) {
                    if (e.type == EV_SYN) continue;  // every batch ends with SYN_REPORT (checked below)
                    s += " " + eventCodeName(e.type, e.code) + " " + std::to_string(e.value);
                }
                EXPECT_EQ(o.keys.back().type, EV_SYN);
                EXPECT_TRUE(o.keys.front().dev == Dev::Keys);
                l.push_back(s);
                break;
            }
            case HotkeyOut::Kind::Stage: l.push_back("stage " + o.text); break;
            case HotkeyOut::Kind::SessionQuit: l.push_back("quit-game"); break;
            case HotkeyOut::Kind::Note: break;  // the log's
        }
    }
    return l;
}

// Every note, for the cases that are about them.
std::vector<std::string> notes(const std::vector<HotkeyOut>& out) {
    std::vector<std::string> l;
    for (const HotkeyOut& o : out) {
        if (o.kind == HotkeyOut::Kind::Note) l.push_back(o.text);
    }
    return l;
}

HotkeyProfile parsed(const std::string& text) {
    HotkeyProfile p;
    std::string err;
    EXPECT_TRUE(parseHotkeyProfile(text, &p, &err)) << err;
    return p;
}

// mods/hotkeys/retroarch.json's actions, with a menu action and a Linux target for load_state.
const char* kRetroArch = R"({
  "id": "retroarch", "packages": ["com.retroarch.aarch64"],
  "actions": {
    "save_state": {"driver": "key", "key": "F2"},
    "load_state": {"driver": "key", "key": "F4", "linux": {"driver": "retroarch_cmd", "command": "LOAD_STATE"}},
    "fast_forward": {"driver": "key_toggle", "key": "SPACE"},
    "rewind": {"driver": "key_hold", "key": "R"},
    "quit": {"driver": "exit"},
    "disc_next": {"driver": "key_sequence", "keys": ["PAGE_UP", "PAGE_DOWN", "PAGE_UP"], "gap_ms": 150},
    "menu": {"driver": "retroarch_cmd", "command": "MENU_TOGGLE"}
  }
})";

const char* kScummvm = R"({
  "id": "scummvm", "packages": ["org.scummvm.scummvm"],
  "actions": {
    "fast_forward": {"driver": "key_toggle", "key": "F", "mods": ["CTRL"]},
    "quit": {"driver": "key", "key": "Q", "mods": ["CTRL"], "then": "exit", "timeout_ms": 3000},
    "save_state": {"driver": "intent", "action": "x"},
    "load_state": {"driver": "warp"},
    "rewind": {"driver": "key", "key": "NOPE"},
    "disc_next": {"driver": "force_stop"}
  }
})";

// A router over RetroArch's and ScummVM's profiles, RetroArch running under a stage.
struct Fixture {
    HotkeyRouter r;
    std::vector<HotkeyOut> out;
    Fixture() {
        HotkeyProfiles set;
        set.add(parsed(kRetroArch));
        set.add(parsed(kScummvm));
        r.setProfiles(set);
        r.setStage(true);
        r.setGame("retroarch", "stage 1", 0, &out);
        out.clear();
    }
    std::vector<std::string> run(const std::string& action, int64_t ms) {
        out.clear();
        r.run(action, ms * kMs, &out);
        return lines(out);
    }
    std::vector<std::string> tick(int64_t ms) {
        out.clear();
        r.tick(ms * kMs, &out);
        return lines(out);
    }
};

using Strings = std::vector<std::string>;

}  // namespace

TEST(HotkeyRouter, KeyNamesAreAndroidsKeyEventNames) {
    EXPECT_EQ(keyCodeOfName("F2"), KEY_F2);
    EXPECT_EQ(keyCodeOfName("SPACE"), KEY_SPACE);
    EXPECT_EQ(keyCodeOfName("R"), KEY_R);
    EXPECT_EQ(keyCodeOfName("PAGE_UP"), KEY_PAGEUP);
    EXPECT_EQ(keyCodeOfName("PAGE_DOWN"), KEY_PAGEDOWN);
    EXPECT_EQ(keyCodeOfName("ESCAPE"), KEY_ESC);
    EXPECT_EQ(keyCodeOfName("DEL"), KEY_BACKSPACE);  // Android's DEL is Backspace
    EXPECT_EQ(keyCodeOfName("KEYCODE_F8"), KEY_F8);   // the prefix is allowed
    EXPECT_EQ(keyCodeOfName("f4"), KEY_F4);
    EXPECT_EQ(keyCodeOfName("BACK"), KEY_BACK);  // Joey64's pause menu
    EXPECT_EQ(keyCodeOfName("MENU"), KEY_MENU);  // M64Plus FZ's, on Android only
    EXPECT_EQ(keyCodeOfName("NOPE"), -1);
    EXPECT_EQ(keyCodeOfName("BUTTON_A"), -1);  // a pad button is no keyboard key
    EXPECT_EQ(modifierCodeOfName("CTRL"), KEY_LEFTCTRL);
    EXPECT_EQ(modifierCodeOfName("ALT"), KEY_LEFTALT);
    EXPECT_EQ(modifierCodeOfName("SHIFT"), KEY_LEFTSHIFT);
    EXPECT_EQ(modifierCodeOfName("HYPER"), -1);
}

TEST(HotkeyRouter, ThimsyKeysDeclaresEveryKeyTheRouterSends) {
    const std::set<uint16_t>& k = routerKeys();
    // The brief's list: F1-F12, Page Up and Down, Space, the letters, Ctrl and Alt.
    for (uint16_t c : {KEY_F1, KEY_F12, KEY_PAGEUP, KEY_PAGEDOWN, KEY_SPACE, KEY_A, KEY_Z, KEY_LEFTCTRL, KEY_LEFTALT,
                       KEY_BACK}) {
        EXPECT_TRUE(k.count(c)) << c;
    }
    EXPECT_FALSE(k.count(BTN_SOUTH));
    EXPECT_FALSE(k.count(KEY_POWER));  // never the session's keys
    EXPECT_FALSE(k.count(KEY_VOLUMEUP));
}

TEST(HotkeyRouter, AProfileParses) {
    HotkeyProfile p = parsed(kRetroArch);
    EXPECT_EQ(p.id, "retroarch");
    EXPECT_FALSE(p.fallback);
    ASSERT_EQ(p.actions.count("save_state"), 1u);
    EXPECT_TRUE(p.actions["save_state"].driver == HotkeyAction::Driver::Key);
    EXPECT_EQ(p.actions["save_state"].keys, (std::vector<uint16_t>{KEY_F2}));
    // The Linux target replaces the action.
    EXPECT_TRUE(p.actions["load_state"].driver == HotkeyAction::Driver::RetroarchCmd);
    EXPECT_EQ(p.actions["load_state"].command, "LOAD_STATE");
    EXPECT_EQ(p.actions["disc_next"].keys, (std::vector<uint16_t>{KEY_PAGEUP, KEY_PAGEDOWN, KEY_PAGEUP}));
    EXPECT_EQ(p.actions["disc_next"].gapMs, 150);
    HotkeyProfile s = parsed(kScummvm);
    EXPECT_EQ(s.actions["quit"].mods, (std::vector<uint16_t>{KEY_LEFTCTRL}));
    EXPECT_TRUE(s.actions["quit"].hasThen);
    EXPECT_TRUE(s.actions["quit"].then == HotkeyAction::Driver::Exit);
    EXPECT_EQ(s.actions["quit"].timeoutMs, 3000);
    EXPECT_TRUE(s.actions["load_state"].driver == HotkeyAction::Driver::Unknown);
    EXPECT_TRUE(s.actions["rewind"].badKey);
    // Errors.
    HotkeyProfile bad;
    std::string err;
    EXPECT_FALSE(parseHotkeyProfile("{", &bad, &err));
    EXPECT_FALSE(parseHotkeyProfile("[]", &bad, &err));
    EXPECT_FALSE(parseHotkeyProfile(R"({"name": "no id"})", &bad, &err));
    EXPECT_NE(err.find("id"), std::string::npos);
    // A key_sequence with no keys, or one unknown key, sends nothing at all.
    HotkeyAction a;
    thimsy::json::Value v;
    ASSERT_TRUE(thimsy::json::parse(R"({"driver": "key_sequence", "keys": ["F1", "NOPE"]})", &v));
    ASSERT_TRUE(parseHotkeyAction(v, &a));
    EXPECT_TRUE(a.badKey);
}

TEST(HotkeyRouter, TheProfileIsTheDefinitionsElseTheFallback) {
    HotkeyProfiles set;
    set.add(parsed(kRetroArch));
    EXPECT_EQ(set.forDefinition("retroarch").id, "retroarch");
    // No such profile and no "*" one: the built-in fallback (quit: exit).
    EXPECT_EQ(set.forDefinition("ppsspp").id, "fallback");
    EXPECT_TRUE(set.forDefinition("ppsspp").actions.at("quit").driver == HotkeyAction::Driver::Exit);
    set.add(parsed(R"({"id": "other", "packages": ["*"], "actions": {"quit": {"driver": "force_stop"}}})"));
    EXPECT_EQ(set.forDefinition("ppsspp").id, "other");
    EXPECT_EQ(set.forDefinition("").id, "other");
    // The first with an id wins: the user's folder is read before the image's.
    EXPECT_FALSE(set.add(parsed(R"({"id": "retroarch", "actions": {}})")));
    EXPECT_EQ(set.forDefinition("retroarch").actions.size(), 7u);
}

TEST(HotkeyRouter, AProfileServesTheDefinitionsItLists) {
    // linux/tools/hotkey_profiles.py ships one profile for several definitions (RetroArch's cores,
    // mupen64plus-fz for mupen64plus); its own id still wins over a list.
    HotkeyProfiles set;
    set.add(parsed(R"({"id": "retroarch", "definitions": ["retroarch", "swanstation", 7, ""],
                       "actions": {"quit": {"driver": "exit"}}})"));
    set.add(parsed(R"({"id": "swanstation", "actions": {}})"));
    set.add(parsed(R"({"id": "mupen64plus-fz", "definitions": ["mupen64plus"], "actions": {}})"));
    EXPECT_EQ(set.find("retroarch")->definitions, (std::vector<std::string>{"retroarch", "swanstation"}));
    EXPECT_EQ(set.forDefinition("swanstation").id, "swanstation");  // its own id first
    EXPECT_EQ(set.forDefinition("mupen64plus").id, "mupen64plus-fz");
    EXPECT_EQ(set.forDefinition("ppsspp").id, "fallback");
    EXPECT_EQ(set.forDefinition("").id, "fallback");  // an empty definition matches no list
}

TEST(HotkeyRouter, ProfilesLoadFromTheFoldersInOrder) {
    std::string tmpl = ::testing::TempDir() + "padd-profiles-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    ASSERT_NE(mkdtemp(buf.data()), nullptr);
    const std::string d = buf.data();
    ASSERT_TRUE(thimsy::makeDirs(d + "/user"));
    ASSERT_TRUE(thimsy::makeDirs(d + "/image"));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/user/retroarch.json", R"({"id": "retroarch", "actions": {}})"));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/image/retroarch.json", kRetroArch));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/image/broken.json", "{ not json"));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/image/notes.txt", "not a profile"));
    std::vector<std::string> warnings;
    HotkeyProfiles set = loadHotkeyProfiles({d + "/user", d + "/image", d + "/missing"}, &warnings);
    EXPECT_EQ(set.size(), 1u);
    EXPECT_EQ(set.forDefinition("retroarch").actions.size(), 0u);  // the user's file replaced the image's
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("broken.json"), std::string::npos);
    // Written out, as in Nano's hotkeypaths_test: the two programs must read the same folders.
    const std::string user = "/storage/.config/thimsy/hotkeys", image = "/usr/share/thimsy/hotkeys";
    EXPECT_EQ(hotkeyProfileDirs(false), (std::vector<std::string>{user, image}));
    EXPECT_EQ(hotkeyProfileDirs(true), (std::vector<std::string>{image}));  // safe mode
    int rc = system(("rm -rf '" + d + "'").c_str());
    (void)rc;
}

TEST(HotkeyRouter, AUsersProfileInAndroidsFormatServesTheSameGames) {
    // HOTKEYS.md's format has no "definitions": a user's copy of the profile still serves the emulator
    // whose definition has another name, instead of leaving it to the fallback, where only quit works.
    HotkeyProfiles set;
    set.add(parsed(R"({"id": "mupen64plus-fz", "actions": {"save_state": {"driver": "key", "key": "F9"}}})"));
    set.add(parsed(R"({"id": "retroarch", "definitions": ["bsnes"], "actions": {}})"));
    set.add(parsed(R"({"id": "mupen64plus-fz", "definitions": ["mupen64plus"], "actions": {}})"));
    set.add(parsed(R"({"id": "retroarch", "definitions": ["bsnes", "gpsp"], "actions": {}})"));
    EXPECT_EQ(set.size(), 2u);
    EXPECT_EQ(set.forDefinition("mupen64plus").actions.count("save_state"), 1u);
    EXPECT_EQ(set.forDefinition("bsnes").id, "retroarch");
    EXPECT_EQ(set.forDefinition("gpsp").id, "fallback");  // the user's own list is the user's
}

TEST(HotkeyRouter, ACopyKeptBesideAProfileDoesNotReplaceIt) {
    // "retroarch-old.json" sorts before "retroarch.json": the later name counts, as in Nano, and the
    // log names the other.
    std::string tmpl = ::testing::TempDir() + "padd-profiles-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    ASSERT_NE(mkdtemp(buf.data()), nullptr);
    const std::string d = buf.data();
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/retroarch-old.json", R"({"id": "retroarch", "name": "old"})"));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/retroarch.json", R"({"id": "retroarch", "name": "new"})"));
    std::vector<std::string> warnings;
    HotkeyProfiles set = loadHotkeyProfiles({d}, &warnings);
    EXPECT_EQ(set.size(), 1u);
    EXPECT_EQ(set.forDefinition("retroarch").name, "new");
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].find(d + "/retroarch-old.json: left out"), 0u);
    int rc = system(("rm -rf '" + d + "'").c_str());
    (void)rc;
}

TEST(HotkeyRouter, TheUsersFolderCannotHoldTheLoop) {
    // The folder is the user's and padd is root on the loop of every button: a pipe is not waited on, a
    // link not followed, a huge file not read; what is right beside them still counts.
    std::string tmpl = ::testing::TempDir() + "padd-profiles-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    ASSERT_NE(mkdtemp(buf.data()), nullptr);
    const std::string d = buf.data();
    ASSERT_EQ(mkfifo((d + "/a-pipe.json").c_str(), 0600), 0);
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/elsewhere", R"({"id": "linked", "actions": {}})"));
    ASSERT_EQ(symlink((d + "/elsewhere").c_str(), (d + "/b-link.json").c_str()), 0);
    const std::string huge = R"({"id": "huge", "actions": {}})" + std::string(kMaxHotkeyProfileBytes, ' ');
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/c-huge.json", huge));
    ASSERT_TRUE(thimsy::writeFileAtomic(d + "/d-mine.json", R"({"id": "mine", "actions": {}})"));
    std::vector<std::string> warnings;
    HotkeyProfiles set = loadHotkeyProfiles({d}, &warnings);
    EXPECT_EQ(set.size(), 1u);
    EXPECT_NE(set.find("mine"), nullptr);
    ASSERT_EQ(warnings.size(), 3u);
    EXPECT_NE(warnings[0].find("a-pipe.json"), std::string::npos);
    EXPECT_NE(warnings[1].find("b-link.json"), std::string::npos);
    EXPECT_NE(warnings[2].find("c-huge.json"), std::string::npos);
    int rc = system(("rm -rf '" + d + "'").c_str());
    (void)rc;
}

TEST(HotkeyRouter, AFolderOfTooManyProfilesIsCut) {
    std::string tmpl = ::testing::TempDir() + "padd-profiles-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    ASSERT_NE(mkdtemp(buf.data()), nullptr);
    const std::string d = buf.data();
    thimsy::AtomicWriteOptions o;
    o.durable = false;
    for (size_t i = 0; i < kMaxHotkeyProfileFiles + 3; ++i) {
        const std::string id = "p" + std::to_string(i);
        ASSERT_TRUE(thimsy::writeFileAtomic(d + "/" + id + ".json", "{\"id\": \"" + id + "\", \"actions\": {}}", o));
    }
    std::vector<std::string> warnings;
    EXPECT_EQ(loadHotkeyProfiles({d}, &warnings).size(), kMaxHotkeyProfileFiles);
    EXPECT_EQ(warnings.size(), 1u);
    int rc = system(("rm -rf '" + d + "'").c_str());
    (void)rc;
}

TEST(HotkeyRouter, AKeyIsTappedFor100Ms) {
    Fixture f;
    EXPECT_EQ(f.run("save_state", 1000), (Strings{"keys KEY_F2 1"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), 1100 * kMs);
    EXPECT_EQ(f.tick(1099), Strings{});
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_F2 0"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, TheSameKeyAgainIsLetGoFirst) {
    Fixture f;
    f.run("save_state", 1000);
    EXPECT_EQ(f.run("save_state", 1050), (Strings{"keys KEY_F2 0", "keys KEY_F2 1"}));
    EXPECT_EQ(f.tick(1100), Strings{});  // the first tap's release is gone
    EXPECT_EQ(f.tick(1150), (Strings{"keys KEY_F2 0"}));
}

TEST(HotkeyRouter, ModifiersGoAroundTheKey) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    EXPECT_EQ(f.run("fast_forward", 1000), (Strings{"keys KEY_LEFTCTRL 1 KEY_F 1"}));
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_F 0 KEY_LEFTCTRL 0"}));
}

TEST(HotkeyRouter, AHoldTogglesAndAnotherHoldLetsItGo) {
    HotkeyProfiles set;
    set.add(parsed(R"({"id": "x", "actions": {
        "rewind": {"driver": "key_hold", "key": "R"}, "fast_forward": {"driver": "key_hold", "key": "F6"}}})"));
    HotkeyRouter r;
    r.setProfiles(set);
    std::vector<HotkeyOut> out;
    r.setGame("x", "stage 1", 0, &out);
    r.run("rewind", 0, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_R 1"}));
    EXPECT_TRUE(r.holding("rewind"));
    out.clear();
    r.run("fast_forward", 10 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_R 0 KEY_F6 1"}));  // one batch
    out.clear();
    r.run("fast_forward", 20 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_F6 0"}));
    EXPECT_FALSE(r.holding("fast_forward"));
    EXPECT_EQ(r.nextDeadlineNs(), -1);  // a hold has no timer
}

TEST(HotkeyRouter, AHoldIsLetGoAtTheMenuQuitSleepAndAnotherApp) {
    Fixture f;
    f.run("rewind", 1000);
    f.out.clear();
    f.r.menuOpened(1100 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"keys KEY_R 0"}));
    f.run("rewind", 1200);
    EXPECT_EQ(f.run("quit", 1300), (Strings{"keys KEY_R 0", "stage close"}));
    f.run("rewind", 1400);
    f.out.clear();
    f.r.setHeld(false, /*asleep=*/true, 1500 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"keys KEY_R 0"}));
    f.r.setHeld(false, false, 1600 * kMs, &f.out);
    f.run("rewind", 1700);
    f.out.clear();
    f.r.setGame("scummvm", "stage 2", 1800 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"keys KEY_R 0"}));
    EXPECT_FALSE(f.r.holding("rewind"));
}

TEST(HotkeyRouter, QuitLetsATapGoAtOnce) {
    Fixture f;
    f.run("save_state", 1000);
    EXPECT_EQ(f.run("quit", 1010), (Strings{"keys KEY_F2 0", "stage close"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, ATapOutlivesTheMenu) {
    // Otherwise the release always comes after the 100 ms, even with the Quick Menu up.
    Fixture f;
    f.run("save_state", 1000);
    f.out.clear();
    f.r.menuOpened(1050 * kMs, &f.out);
    f.r.setHeld(true, false, 1050 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), Strings{});
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_F2 0"}));
}

TEST(HotkeyRouter, ASequenceTapsEachKeyGapMsApart) {
    Fixture f;
    EXPECT_EQ(f.run("disc_next", 1000), (Strings{"keys KEY_PAGEUP 1"}));
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_PAGEUP 0"}));
    EXPECT_EQ(f.tick(1150), (Strings{"keys KEY_PAGEDOWN 1"}));
    EXPECT_EQ(f.tick(1250), (Strings{"keys KEY_PAGEDOWN 0"}));
    EXPECT_EQ(f.tick(1300), (Strings{"keys KEY_PAGEUP 1"}));
    EXPECT_EQ(f.tick(1400), (Strings{"keys KEY_PAGEUP 0"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), 1450 * kMs);  // it ends a gap after its last key
    EXPECT_EQ(f.tick(1450), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, ALateTimerKeepsTheGap) {
    // padd stood still for a second: Disc Next and the tray's closing still come a gap apart, or
    // RetroArch would read both in one frame.
    Fixture f;
    f.run("disc_next", 1000);
    EXPECT_EQ(f.tick(2000), (Strings{"keys KEY_PAGEUP 0", "keys KEY_PAGEDOWN 1"}));
    EXPECT_EQ(f.tick(2100), (Strings{"keys KEY_PAGEDOWN 0"}));
    EXPECT_EQ(f.tick(2149), Strings{});
    EXPECT_EQ(f.tick(2150), (Strings{"keys KEY_PAGEUP 1"}));
}

TEST(HotkeyRouter, TwoDiscSwapsAreTwoWholeSequences) {
    // The left button pressed twice, two discs on: the second swap's Page Up comes after the first's
    // was let go, a press of its own. Let go and pressed at one instant it is no press to RetroArch,
    // the tray's state turns over and it stays open at the end.
    for (int64_t second : {1200, 1350, 1420}) {  // while it runs, its last key down, just let go
        Fixture f;
        f.run("disc_next", 1000);
        Strings all;
        for (int64_t ms = 1010; ms <= 2000; ms += 10) {
            if (ms == second) {
                EXPECT_EQ(f.run("disc_next", ms), Strings{});
            }
            for (const std::string& l : f.tick(ms)) all.push_back(std::to_string(ms) + " " + l);
        }
        EXPECT_EQ(all, (Strings{"1100 keys KEY_PAGEUP 0", "1150 keys KEY_PAGEDOWN 1", "1250 keys KEY_PAGEDOWN 0",
                                "1300 keys KEY_PAGEUP 1", "1400 keys KEY_PAGEUP 0", "1450 keys KEY_PAGEUP 1",
                                "1550 keys KEY_PAGEUP 0", "1600 keys KEY_PAGEDOWN 1", "1700 keys KEY_PAGEDOWN 0",
                                "1750 keys KEY_PAGEUP 1", "1850 keys KEY_PAGEUP 0"}))
            << second;
    }
}

TEST(HotkeyRouter, ALateTimerKeepsTwoDiscSwapsApart) {
    // padd stood still from before the last Page Up's release (due 1400) until after the swap's end (due
    // 1450). The second swap's Page Up still comes 50 ms after the release, not in the same instant.
    for (bool pressedBefore : {true, false}) {  // the second press before the stall, or read after it
        Fixture f;
        f.run("disc_next", 1000);
        f.tick(1100);
        f.tick(1150);
        f.tick(1250);
        f.tick(1300);
        if (pressedBefore) {
            EXPECT_EQ(f.run("disc_next", 1350), Strings{});
        }
        EXPECT_EQ(f.tick(1500), (Strings{"keys KEY_PAGEUP 0"})) << pressedBefore;
        if (!pressedBefore) {
            EXPECT_EQ(f.run("disc_next", 1500), Strings{});
        }
        EXPECT_EQ(f.r.nextDeadlineNs(), 1550 * kMs) << pressedBefore;
        EXPECT_EQ(f.tick(1549), Strings{}) << pressedBefore;
        EXPECT_EQ(f.tick(1550), (Strings{"keys KEY_PAGEUP 1"})) << pressedBefore;
    }
}

TEST(HotkeyRouter, ASwapAskedAsTheMenuOpensAfterTheLastKeyIsNotLost) {
    // Every key of the first has gone when the menu opens: the next press is a swap of its own, not
    // "the waiting keys now".
    Fixture f;
    f.run("disc_next", 1000);
    f.tick(1150);
    f.tick(1300);
    f.tick(1400);
    f.r.setHeld(true, false, 1420 * kMs, &f.out);
    f.r.setHeld(false, false, 3000 * kMs, &f.out);
    EXPECT_EQ(f.run("disc_next", 3100), Strings{});
    EXPECT_EQ(f.r.queued(), 1u);
    EXPECT_EQ(f.tick(3500), (Strings{"keys KEY_PAGEUP 1"}));
}

TEST(HotkeyRouter, AnotherActionWaitsForTheSequence) {
    Fixture f;
    f.run("disc_next", 1000);
    EXPECT_EQ(f.run("save_state", 1010), Strings{});
    EXPECT_EQ(f.r.queued(), 1u);
    f.tick(1100);
    f.tick(1150);
    f.tick(1250);
    EXPECT_EQ(f.tick(1300), (Strings{"keys KEY_PAGEUP 1"}));
    EXPECT_EQ(f.tick(1400), (Strings{"keys KEY_PAGEUP 0"}));
    // A gap after the last key of the sequence, what waited.
    EXPECT_EQ(f.tick(1450), (Strings{"keys KEY_F2 1"}));
    EXPECT_EQ(f.r.queued(), 0u);
}

TEST(HotkeyRouter, TheMenuHoldsBackASequencesRest) {
    Fixture f;
    f.run("disc_next", 1000);
    f.tick(1100);
    f.out.clear();
    f.r.menuOpened(1120 * kMs, &f.out);
    f.r.setHeld(true, false, 1120 * kMs, &f.out);
    EXPECT_TRUE(f.r.sequenceWaiting());
    EXPECT_EQ(f.tick(5000), Strings{});
    // The menu closes: the rest goes once the game has been resumed (kThawNs).
    f.out.clear();
    f.r.setHeld(false, false, 6000 * kMs, &f.out);
    EXPECT_EQ(f.r.nextDeadlineNs(), 6500 * kMs);
    EXPECT_EQ(f.tick(6499), Strings{});
    EXPECT_EQ(f.tick(6500), (Strings{"keys KEY_PAGEDOWN 1"}));
    EXPECT_EQ(f.tick(6600), (Strings{"keys KEY_PAGEDOWN 0"}));
    EXPECT_EQ(f.tick(6650), (Strings{"keys KEY_PAGEUP 1"}));
}

TEST(HotkeyRouter, TheSameActionSendsWaitingKeysAtOnce) {
    Fixture f;
    f.run("disc_next", 1000);
    f.tick(1100);
    f.r.setHeld(false, /*asleep=*/true, 1120 * kMs, &f.out);
    f.r.setHeld(false, false, 9000 * kMs, &f.out);
    // Before the thaw wait is over: no second sequence, the rest now.
    EXPECT_EQ(f.run("disc_next", 9100), (Strings{"keys KEY_PAGEDOWN 1"}));
    EXPECT_EQ(f.tick(9200), (Strings{"keys KEY_PAGEDOWN 0"}));
    EXPECT_EQ(f.tick(9250), (Strings{"keys KEY_PAGEUP 1"}));
}

TEST(HotkeyRouter, AnotherLaunchDropsWaitingKeys) {
    Fixture f;
    f.run("disc_next", 1000);
    f.run("save_state", 1010);  // queued
    f.out.clear();
    f.r.setGame("retroarch", "stage 2", 1020 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"keys KEY_PAGEUP 0"}));  // let go at once
    EXPECT_EQ(f.r.queued(), 0u);
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, ThenRunsOnlyIfTheSameLaunchStillRuns) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    EXPECT_EQ(f.run("quit", 1000), (Strings{"keys KEY_LEFTCTRL 1 KEY_Q 1"}));
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_Q 0 KEY_LEFTCTRL 0"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), 4000 * kMs);
    EXPECT_EQ(f.tick(4000), (Strings{"stage close"}));
    // The game closed in time: nothing.
    f.run("quit", 5000);
    f.tick(5100);
    f.r.setGame("", "", 6000 * kMs, &f.out);
    EXPECT_EQ(f.tick(8000), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, ASwitchTakesTheOldGamesQuitWithIt) {
    // Another game of the same emulator in the same launch: neither the definition nor the launch changes.
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    f.run("quit", 1000);
    f.tick(1100);
    f.out.clear();
    f.r.gameGone(&f.out);
    EXPECT_EQ(f.tick(4000), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
    // The next game's own quit still closes it, at its own time.
    f.run("quit", 5000);
    f.tick(5100);
    EXPECT_EQ(f.tick(7999), Strings{});
    EXPECT_EQ(f.tick(8000), (Strings{"stage close"}));
}

TEST(HotkeyRouter, AGameGoneAfterItsCloseLeavesTheNextOneItsSequences) {
    // RetroArch's quit is the exit, which holds sequences back until another game is there.
    Fixture f;
    EXPECT_EQ(f.run("quit", 1000), (Strings{"stage close"}));
    f.r.gameGone(&f.out);
    EXPECT_EQ(f.run("disc_next", 5000), (Strings{"keys KEY_PAGEUP 1"}));
}

TEST(HotkeyRouter, AnExitDueWhileTheGameClosesIsLeftOut) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    f.run("quit", 1000);
    f.tick(1100);
    EXPECT_FALSE(f.r.thenDue(3999 * kMs));
    EXPECT_TRUE(f.r.thenDue(4000 * kMs));
    f.r.setClosing(true);
    EXPECT_EQ(f.tick(4000), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, AQuitPressedWhileTheGameClosesExitsAtOnce) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    f.r.setClosing(true);
    EXPECT_EQ(f.run("quit", 1000), (Strings{"stage close"}));
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, ExitAndForceStopGoToTheStageElseTheSession) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    EXPECT_EQ(f.run("disc_next", 1000), (Strings{"stage close now"}));  // force_stop
    f.r.setStage(false);
    EXPECT_EQ(f.run("disc_next", 1100), (Strings{"quit-game"}));
    f.r.setGame("retroarch", "game 4242", 1200 * kMs, &f.out);
    EXPECT_EQ(f.run("quit", 1300), (Strings{"quit-game"}));
}

TEST(HotkeyRouter, RetroArchCommandsGoThroughTheStage) {
    Fixture f;
    EXPECT_EQ(f.run("load_state", 1000), (Strings{"stage ra LOAD_STATE"}));
    EXPECT_EQ(f.run("menu", 1100), (Strings{"stage ra MENU_TOGGLE"}));
    // Never the UDP port: without a stage the command is not sent.
    f.r.setStage(false);
    EXPECT_EQ(f.run("load_state", 1200), Strings{});
    EXPECT_NE(notes(f.out).back().find("no stage"), std::string::npos);
}

TEST(HotkeyRouter, WhatCannotRunIsOnlyNoted) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);
    EXPECT_EQ(f.run("save_state", 1000), Strings{});  // intent: Android's
    EXPECT_NE(notes(f.out).back().find("intent"), std::string::npos);
    EXPECT_EQ(f.run("load_state", 1100), Strings{});  // an unknown driver
    EXPECT_EQ(f.run("rewind", 1200), Strings{});      // an unknown key name
    EXPECT_EQ(f.run("menu", 1300), Strings{});        // not in the profile
    EXPECT_NE(notes(f.out).back().find("not available"), std::string::npos);
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, QuitAlwaysCloses) {
    // A profile without a quit action still quits: the stage's close (fallback.json's exit).
    HotkeyProfiles set;
    set.add(parsed(R"({"id": "x", "actions": {"save_state": {"driver": "none"}}})"));
    HotkeyRouter r;
    r.setProfiles(set);
    r.setStage(true);
    std::vector<HotkeyOut> out;
    r.setGame("x", "stage 1", 0, &out);
    r.run("quit", 0, &out);
    EXPECT_EQ(lines(out), (Strings{"stage close"}));
}

TEST(HotkeyRouter, AQuitThatCannotBeSentCloses) {
    // A slip in a user's profile (a key or driver name not known, Android's intent, no command) must
    // not leave a game the quit hotkey cannot end; nor does its "then" come on top.
    for (const char* quit : {R"({"driver": "key", "key": "ESC", "then": "exit", "timeout_ms": 3000})",
                             R"({"driver": "keys", "key": "F8", "then": "exit"})", R"({"driver": "intent"})",
                             R"({"driver": "retroarch_cmd", "command": "quit"})"}) {
        HotkeyProfiles set;
        set.add(parsed(std::string(R"({"id": "x", "actions": {"quit": )") + quit + "}}"));
        HotkeyRouter r;
        r.setProfiles(set);
        r.setStage(true);
        std::vector<HotkeyOut> out;
        r.setGame("x", "stage 1", 0, &out);
        r.run("quit", 0, &out);
        EXPECT_EQ(lines(out), (Strings{"stage close"})) << quit;
        EXPECT_EQ(r.nextDeadlineNs(), -1) << quit;
    }
}

TEST(HotkeyRouter, AQuitTheEmulatorAsksAboutLeavesTheHotkeysWorking) {
    // The profile's quit is the emulator's own key, twice, with no "then"; the player answers no. The
    // quit's own keys go, and the disc swap and the save after it do not wait for another launch.
    HotkeyProfiles set;
    set.add(parsed(R"({"id": "x", "actions": {
        "quit": {"driver": "key_sequence", "keys": ["ESCAPE", "ENTER"], "gap_ms": 200},
        "save_state": {"driver": "key", "key": "F2"},
        "disc_next": {"driver": "key_sequence", "keys": ["PAGE_UP", "PAGE_DOWN"], "gap_ms": 150}}})"));
    Fixture f;
    f.r.setProfiles(set);
    f.r.setGame("x", "stage 1", 0, &f.out);
    EXPECT_EQ(f.run("quit", 1000), (Strings{"keys KEY_ESC 1"}));
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_ESC 0"}));
    EXPECT_EQ(f.tick(1200), (Strings{"keys KEY_ENTER 1"}));
    EXPECT_EQ(f.tick(1300), (Strings{"keys KEY_ENTER 0"}));
    f.tick(1400);
    EXPECT_EQ(f.run("disc_next", 5000), (Strings{"keys KEY_PAGEUP 1"}));
    EXPECT_EQ(f.run("save_state", 5010), Strings{});
    EXPECT_EQ(f.tick(5150), (Strings{"keys KEY_PAGEUP 0", "keys KEY_PAGEDOWN 1"}));
    EXPECT_EQ(f.tick(5250), (Strings{"keys KEY_PAGEDOWN 0"}));
    EXPECT_EQ(f.tick(5300), (Strings{"keys KEY_F2 1"}));
}

TEST(HotkeyRouter, ASequenceWaitsWhileTheGameCloses) {
    // RetroArch's quit is the stage's close: the tray's keys still to come are not sent into it.
    Fixture f;
    f.run("disc_next", 1000);
    EXPECT_EQ(f.run("quit", 1050), (Strings{"keys KEY_PAGEUP 0", "stage close"}));
    EXPECT_TRUE(f.r.sequenceWaiting());
    EXPECT_EQ(f.tick(5000), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

TEST(HotkeyRouter, TheOverlaysKeyRequestIsATap) {
    Fixture f;
    EXPECT_TRUE(f.r.tapKey(KEY_ESC, 1000 * kMs, &f.out));
    EXPECT_EQ(lines(f.out), (Strings{"keys KEY_ESC 1"}));
    EXPECT_EQ(f.tick(1100), (Strings{"keys KEY_ESC 0"}));
    f.out.clear();
    EXPECT_FALSE(f.r.tapKey(BTN_SOUTH, 1200 * kMs, &f.out));  // not a key Thimsy Keys has
    EXPECT_FALSE(f.r.tapKey(KEY_POWER, 1200 * kMs, &f.out));
    EXPECT_EQ(lines(f.out), Strings{});
}

// The overlay's action request (tap "action menu", the Quick Menu's "<Emulator> Menu" row, parity item
// 21): the action runs kThawNs after the menu lets the pad go, never while it is shown.
TEST(HotkeyRouter, AnActionAskedAsTheMenuClosesWaitsForTheThaw) {
    Fixture f;
    f.r.menuOpened(1000 * kMs, &f.out);
    f.r.setHeld(true, false, 1000 * kMs, &f.out);
    f.out.clear();
    // The overlay's "intercept off", then its "action menu", in one batch.
    f.r.setHeld(false, false, 2000 * kMs, &f.out);
    f.r.runAfterThaw("menu", 2000 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), Strings{});
    EXPECT_EQ(f.r.actionWaiting(), "menu");
    EXPECT_EQ(f.r.nextDeadlineNs(), 2500 * kMs);
    EXPECT_EQ(f.tick(2499), Strings{});
    EXPECT_EQ(f.tick(2500), (Strings{"stage ra MENU_TOGGLE"}));
    EXPECT_EQ(f.r.actionWaiting(), "");
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
}

// Each emulator's own menu as mods/hotkeys/linux/<id>.json gives it (CU-ARCD-PAD-MENUS-2; that the image
// ships these is linux/tests/test_hotkey_profiles.py's): what the row sends, once the game has thawed.
// RetroArch has no row (CU-ARCD-RA-MENU); its action is the function tap's while no Nano menu reaches the game.
TEST(HotkeyRouter, EveryEmulatorsMenuActionReachesIt) {
    const struct {
        const char* id;
        const char* menu;
        Strings sent, after;
    } cases[] = {
        {"retroarch", R"({"driver": "retroarch_cmd", "command": "MENU_TOGGLE"})", {"stage ra MENU_TOGGLE"}, {}},
        {"ppsspp", R"({"driver": "key", "key": "ESCAPE"})", {"keys KEY_ESC 1"}, {"keys KEY_ESC 0"}},
        {"flycast", R"({"driver": "key", "key": "TAB"})", {"keys KEY_TAB 1"}, {"keys KEY_TAB 0"}},
        {"scummvm", R"({"driver": "key", "key": "F5", "mods": ["CTRL"]})",
         {"keys KEY_LEFTCTRL 1 KEY_F5 1"}, {"keys KEY_F5 0 KEY_LEFTCTRL 0"}},
        {"joey64", R"({"driver": "key", "key": "BACK"})", {"keys KEY_BACK 1"}, {"keys KEY_BACK 0"}},
        {"seedlessds", R"({"driver": "key", "key": "ESCAPE"})", {"keys KEY_ESC 1"}, {"keys KEY_ESC 0"}},
    };
    for (const auto& c : cases) {
        HotkeyRouter r;
        HotkeyProfiles set;
        set.add(parsed(std::string(R"({"id": ")") + c.id + R"(", "packages": ["x"], "actions": {"menu": )" + c.menu + "}}"));
        r.setProfiles(set);
        r.setStage(true);
        std::vector<HotkeyOut> out;
        r.setGame(c.id, "stage 1", 0, &out);
        // L1 + R1 + Start + Select sends it, but not to RetroArch, whose own setting opens its menu with them.
        EXPECT_EQ(r.opensMenu(), std::string(c.id) != "retroarch") << c.id;
        r.setHeld(true, false, 1000 * kMs, &out);
        r.setHeld(false, false, 2000 * kMs, &out);
        r.runAfterThaw("menu", 2000 * kMs, &out);
        EXPECT_EQ(lines(out), Strings{}) << c.id;
        r.tick(2500 * kMs, &out);
        EXPECT_EQ(lines(out), c.sent) << c.id;
        out.clear();
        r.tick(2700 * kMs, &out);
        EXPECT_EQ(lines(out), c.after) << c.id;
    }
}

TEST(HotkeyRouter, OnlyAKeyItCanSendOpensAMenu) {
    const struct {
        const char* actions;
        bool opens;
    } cases[] = {
        {R"({"menu": {"driver": "key", "key": "TAB"}})", true},
        {R"({"menu": {"driver": "key_sequence", "keys": ["TAB", "F1"]}})", true},
        {R"({"menu": {"driver": "none"}})", false},
        {R"({"menu": {"driver": "exit"}})", false},
        {R"({"menu": {"driver": "key", "key": "NO_SUCH_KEY"}})", false},
        {R"({"menu": {"driver": "key"}})", false},
        {R"({"save_state": {"driver": "key", "key": "F2"}})", false},
    };
    for (const auto& c : cases) {
        HotkeyRouter r;
        HotkeyProfiles set;
        set.add(parsed(std::string(R"({"id": "emu", "packages": ["x"], "actions": )") + c.actions + "}"));
        r.setProfiles(set);
        std::vector<HotkeyOut> out;
        EXPECT_FALSE(r.opensMenu()) << c.actions;   // no game
        r.setGame("emu", "stage 1", 0, &out);
        EXPECT_EQ(r.opensMenu(), c.opens) << c.actions;
        r.setGame("another", "stage 2", 0, &out);
        EXPECT_FALSE(r.opensMenu()) << c.actions;   // a program with no profile
    }
}

TEST(HotkeyRouter, TheButtonThatOpensTheMenuByItself) {
    const struct {
        const char* menu;
        int button;
    } cases[] = {
        {R"({"driver": "key", "key": "TAB"})", -1},
        {R"({"driver": "key", "key": "TAB", "own_button": "BUTTON_SELECT"})", BTN_SELECT},
        {R"({"driver": "key", "key": "TAB", "own_button": "BUTTON_START"})", BTN_START},
        {R"({"driver": "key", "key": "TAB", "own_button": "BUTTON_A"})", -1},
    };
    for (const auto& c : cases) {
        HotkeyRouter r;
        HotkeyProfiles set;
        set.add(parsed(std::string(R"({"id": "emu", "packages": ["x"], "actions": {"menu": )") + c.menu + "}}"));
        r.setProfiles(set);
        std::vector<HotkeyOut> out;
        EXPECT_EQ(r.menuButton(), -1) << c.menu;   // no game
        r.setGame("emu", "stage 1", 0, &out);
        EXPECT_EQ(r.menuButton(), c.button) << c.menu;
    }
}

TEST(HotkeyRouter, AnActionAskedWhileTheMenuIsShownWaitsForItToClose) {
    // Another client still holds a lease: the action waits for the menu to close, then the thaw.
    Fixture f;
    f.r.setHeld(true, false, 1000 * kMs, &f.out);
    f.out.clear();
    f.r.runAfterThaw("menu", 1100 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), Strings{});
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
    EXPECT_EQ(f.tick(5000), Strings{});
    f.r.setHeld(false, false, 6000 * kMs, &f.out);
    EXPECT_EQ(f.r.nextDeadlineNs(), 6500 * kMs);
    // The menu shown again before the thaw is over: it waits again.
    f.r.setHeld(true, false, 6200 * kMs, &f.out);
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
    f.r.setHeld(false, false, 7000 * kMs, &f.out);
    EXPECT_EQ(f.tick(7499), Strings{});
    EXPECT_EQ(f.tick(7500), (Strings{"stage ra MENU_TOGGLE"}));
}

TEST(HotkeyRouter, AnActionAskedLongAfterTheMenuRunsAtOnce) {
    Fixture f;
    // Never held: at once.
    f.out.clear();
    f.r.runAfterThaw("menu", 1000 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"stage ra MENU_TOGGLE"}));
    // The menu let go more than kThawNs ago: at once too.
    f.r.setHeld(true, false, 2000 * kMs, &f.out);
    f.r.setHeld(false, false, 3000 * kMs, &f.out);
    f.out.clear();
    f.r.runAfterThaw("menu", 3600 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), (Strings{"stage ra MENU_TOGGLE"}));
    // Asleep: it waits for the wake, then the thaw.
    f.r.setHeld(false, /*asleep=*/true, 4000 * kMs, &f.out);
    f.out.clear();
    f.r.runAfterThaw("menu", 4100 * kMs, &f.out);
    EXPECT_EQ(lines(f.out), Strings{});
    f.r.setHeld(false, false, 9000 * kMs, &f.out);
    EXPECT_EQ(f.tick(9500), (Strings{"stage ra MENU_TOGGLE"}));
}

TEST(HotkeyRouter, AnotherLaunchDropsAWaitingAction) {
    Fixture f;
    f.r.setHeld(true, false, 1000 * kMs, &f.out);
    f.r.setHeld(false, false, 2000 * kMs, &f.out);
    f.r.runAfterThaw("menu", 2000 * kMs, &f.out);
    f.r.setGame("retroarch", "stage 2", 2100 * kMs, &f.out);
    EXPECT_EQ(f.r.actionWaiting(), "");
    EXPECT_EQ(f.r.nextDeadlineNs(), -1);
    EXPECT_EQ(f.tick(3000), Strings{});
}

TEST(HotkeyRouter, AWaitingActionTheProfileLacksIsOnlyNoted) {
    Fixture f;
    f.r.setGame("scummvm", "stage 2", 0, &f.out);  // its profile has no menu action
    f.r.setHeld(true, false, 1000 * kMs, &f.out);
    f.r.setHeld(false, false, 2000 * kMs, &f.out);
    f.r.runAfterThaw("menu", 2000 * kMs, &f.out);
    EXPECT_EQ(f.tick(2500), Strings{});
    EXPECT_NE(notes(f.out).back().find("not available"), std::string::npos);
}

TEST(HotkeyRouter, OverlappingKeysArePressedOnce) {
    // A hold of R, and the overlay asking for R: one press, and the key stays down while either holds it.
    Fixture f;
    f.run("rewind", 1000);
    f.out.clear();
    EXPECT_TRUE(f.r.tapKey(KEY_R, 1010 * kMs, &f.out));
    EXPECT_EQ(lines(f.out), Strings{});
    EXPECT_EQ(f.tick(1110), Strings{});  // the hold still has it
    EXPECT_EQ(f.run("rewind", 1200), (Strings{"keys KEY_R 0"}));
}

// SYNC54 slice 3 (m64hk53's ScummVM half): the shipped ScummVM profile's quick-slot-9 keys
// through this router -- Alt+9 saves, Ctrl+9 loads, Ctrl+F5 is the Linux overlay's menu.
// The modifier goes down before the 9 and up after it, so ScummVM sees the chord, not a 9.
TEST(HotkeyRouter, ScummvmQuickSlot9IsAltAndCtrl9) {
    HotkeyProfiles set;
    set.add(parsed(R"({
      "id": "scummvm", "packages": ["org.scummvm.scummvm"], "definitions": ["scummvm"],
      "actions": {
        "save_state": {"driver": "key", "key": "9", "mods": ["ALT"]},
        "load_state": {"driver": "key", "key": "9", "mods": ["CTRL"]},
        "fast_forward": {"driver": "key_toggle", "key": "F", "mods": ["CTRL"]},
        "menu": {"driver": "key", "key": "F5", "mods": ["CTRL"]}
      }
    })"));
    HotkeyRouter r;
    r.setProfiles(set);
    r.setStage(true);
    std::vector<HotkeyOut> out;
    r.setGame("scummvm", "stage 1", 0, &out);
    out.clear();
    r.run("save_state", 1000 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_LEFTALT 1 KEY_9 1"}));
    out.clear();
    r.tick(1100 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_9 0 KEY_LEFTALT 0"}));
    out.clear();
    r.run("load_state", 2000 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_LEFTCTRL 1 KEY_9 1"}));
    out.clear();
    r.tick(2100 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_9 0 KEY_LEFTCTRL 0"}));
    out.clear();
    r.run("menu", 3000 * kMs, &out);
    EXPECT_EQ(lines(out), (Strings{"keys KEY_LEFTCTRL 1 KEY_F5 1"}));
    // Thimsy Keys must declare the digit and both modifiers it sends.
    EXPECT_TRUE(routerKeys().count(KEY_9));
    EXPECT_TRUE(routerKeys().count(KEY_LEFTALT));
    EXPECT_TRUE(routerKeys().count(KEY_LEFTCTRL));
}
