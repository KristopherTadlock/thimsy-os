// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// D-pad Direction (nano/NanoDpadAxis.h; DECISIONS.md CU-DPAD-AXIS): in the Router, on the RG ARC's pad with a
// fake host. The hotkeys (combo or function button + direction, at release), each mode's sticks, the face
// buttons as the right stick by position, held keys over a change, the menu, the reset and its switch, a padd
// restart, Mouse Mode, a device with sticks, and what the session is told.
#include <linux/input.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "NanoDpadAxis.h"
#include "core/Router.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace pp = thimsy::padd;
namespace da = android::dpadaxis;

namespace {

constexpr int64_t kMs = 1000000;
constexpr int kFull = 32767;

class Host : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::map<std::string, int> pad;  // the state of Thimsy Gamepad: BTN_* and ABS_*
    std::vector<std::string> presses;
    std::vector<std::string> chords;
    void padEvents(const std::vector<OutEvent>& evs) override {
        for (const OutEvent& e : evs) {
            if (e.dev != Dev::Pad || e.type == EV_SYN || e.type == EV_MSC) continue;
            pad[eventCodeName(e.type, e.code)] = e.value;
            if (e.type == EV_KEY && e.value == 1) presses.push_back(eventCodeName(e.type, e.code));
        }
    }
    void playerEvents(int, const std::vector<OutEvent>&) override {}
    std::string get(const std::string& key) override {
        auto it = store.find(key);
        return it == store.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override { store[key] = value; }
    void summonTap(int, int, int32_t) override {}
    bool createPlayer(int, const Layout&, std::string*) override { return false; }
    void destroyPlayer(int) override {}
    void mouseDevice(bool) override {}
    void chord(const ChordAction& a, int) override {
        if (a.kind == ChordAction::Kind::Quit) chords.push_back("quit");
        if (a.kind == ChordAction::Kind::GoHome) chords.push_back("go home");
        if (a.kind == ChordAction::Kind::Hotkey) chords.push_back("hotkey " + a.hotkey);
        if (a.kind == ChordAction::Kind::DpadAxis) chords.push_back(da::name(static_cast<da::Mode>(a.key)));
    }
    int at(const char* name) const {
        auto it = pad.find(name);
        return it == pad.end() ? 0 : it->second;
    }
    // Nothing pressed or tilted.
    bool atRest() const {
        for (const auto& p : pad) {
            if (p.second != 0) return false;
        }
        return true;
    }
};

struct Arc {
    Host host;
    std::unique_ptr<Router> router;
    int buttons = -1, home = -1;
    int64_t t = 10;

    explicit Arc(std::map<std::string, std::string> store = {}, std::optional<da::Sticks> sticks = std::nullopt) {
        host.store = std::move(store);
        host.store[pp::kOverlayPathKey] = "a";
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        if (sticks) s.sticks = *sticks;
        router.reset(new Router(s, &host));
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        home = spec.sourceIndex("adc-keys-home");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START, BTN_TL, BTN_TR, BTN_TL2,
                  BTN_TR2, BTN_C, BTN_Z, BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
        caps[buttons] = b;
        SourceCaps h;
        h.keys = {BTN_BACK};
        caps[home] = h;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
    }
    void send(int source, uint16_t code, int value) {
        t += 20;
        for (int i = 0; i < 2; ++i) {
            SourceEvent e;
            e.source = source;
            e.type = i ? EV_SYN : EV_KEY;
            e.code = i ? SYN_REPORT : code;
            e.value = i ? 0 : value;
            router->padEvent(e, t * kMs);
        }
    }
    void key(uint16_t code, int value) { send(buttons, code, value); }
    void fn(int value) { send(home, BTN_BACK, value); }
    void set(const std::string& k, const std::string& v) {
        host.store[k] = v;
        t += 20;
        router->applySettings(t * kMs);
    }
    void game(const std::string& pid = "4242") { set(pp::kStagePidKey, pid); }
    void combo(uint16_t direction) {
        key(BTN_SELECT, 1);
        key(BTN_START, 1);
        key(direction, 1);
        key(direction, 0);
        key(BTN_START, 0);
        key(BTN_SELECT, 0);
    }
    std::string mode() { return host.store[pp::kDpadAxisKey]; }
    std::string said() { return host.store[pp::kDpadAxisSaidKey]; }
};

}  // namespace

// The combo + each direction, over a game: the direction never reaches the game, and the mode changes as it is
// let go.
TEST(DpadAxis, TheComboChoosesEachMode) {
    const struct { uint16_t code; const char* mode; } cases[] = {
        {BTN_DPAD_LEFT, "left"}, {BTN_DPAD_RIGHT, "right"}, {BTN_DPAD_UP, "both"}, {BTN_DPAD_DOWN, "dpad"}};
    Arc a;
    a.game();
    EXPECT_EQ(a.mode(), "dpad");
    int n = 0;
    for (const auto& c : cases) {
        const std::string before = a.mode();
        a.key(BTN_SELECT, 1);
        a.key(BTN_START, 1);
        a.key(c.code, 1);
        EXPECT_EQ(a.mode(), before) << c.mode;  // not at the press
        for (const char* x : {"ABS_HAT0X", "ABS_HAT0Y", "ABS_X", "ABS_Y", "ABS_RX", "ABS_RY"}) {
            EXPECT_EQ(a.host.at(x), 0) << c.mode << " " << x;
        }
        a.key(c.code, 0);
        EXPECT_EQ(a.mode(), c.mode);
        a.key(BTN_START, 0);
        a.key(BTN_SELECT, 0);
        EXPECT_TRUE(a.host.atRest()) << c.mode;
        EXPECT_EQ(a.said(), std::to_string(++n) + ";" + c.mode);
    }
    EXPECT_EQ(a.host.chords, (std::vector<std::string>{"left", "right", "both", "dpad"}));
}

TEST(DpadAxis, TheFunctionButtonChoosesToo) {
    Arc a;
    a.game();
    a.fn(1);
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_DPAD_LEFT, 0);
    a.fn(0);
    EXPECT_EQ(a.mode(), "left");
    EXPECT_TRUE(a.host.atRest());
    EXPECT_EQ(a.host.chords, (std::vector<std::string>{"left"}));  // neither home nor the menu as well
}

// A thumb that rolls over two directions: the first one counts, both are kept from the game.
TEST(DpadAxis, TheFirstDirectionCounts) {
    Arc a;
    a.game();
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_DPAD_UP, 1);
    a.key(BTN_DPAD_LEFT, 0);
    a.key(BTN_DPAD_UP, 0);
    a.key(BTN_START, 0);
    a.key(BTN_SELECT, 0);
    EXPECT_EQ(a.host.chords, (std::vector<std::string>{"left"}));
    EXPECT_TRUE(a.host.atRest());
}

// A direction held by the game before the combo stays the game's, and chooses nothing.
TEST(DpadAxis, ADirectionHeldBeforeTheComboIsTheGames) {
    Arc a;
    a.game();
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    a.key(BTN_DPAD_LEFT, 0);
    a.key(BTN_START, 0);
    a.key(BTN_SELECT, 0);
    EXPECT_EQ(a.mode(), "dpad");
    EXPECT_TRUE(a.host.atRest());
}

TEST(DpadAxis, EachModesSticks) {
    Arc a;
    a.game();
    a.combo(BTN_DPAD_LEFT);
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_DPAD_UP, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    EXPECT_LE(a.host.at("ABS_Y"), -kFull);
    EXPECT_EQ(a.host.at("ABS_RX"), 0);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), 0);
    EXPECT_EQ(a.host.at("ABS_HAT0Y"), 0);
    a.key(BTN_DPAD_LEFT, 0);
    a.key(BTN_DPAD_UP, 0);
    EXPECT_TRUE(a.host.atRest());

    a.combo(BTN_DPAD_RIGHT);
    a.key(BTN_DPAD_RIGHT, 1);
    a.key(BTN_DPAD_DOWN, 1);
    EXPECT_GE(a.host.at("ABS_RX"), kFull);
    EXPECT_GE(a.host.at("ABS_RY"), kFull);
    EXPECT_EQ(a.host.at("ABS_X"), 0);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), 0);
    a.key(BTN_DPAD_RIGHT, 0);
    a.key(BTN_DPAD_DOWN, 0);
    EXPECT_TRUE(a.host.atRest());
}

// "both": the four face buttons are the right stick by where they lie, and send no press; the rest are buttons.
TEST(DpadAxis, FaceButtonsAreTheRightStickByPosition) {
    Arc a;
    a.game();
    a.combo(BTN_DPAD_UP);
    ASSERT_EQ(a.mode(), "both");
    a.host.presses.clear();
    a.key(BTN_DPAD_RIGHT, 1);
    EXPECT_GE(a.host.at("ABS_X"), kFull);
    a.key(BTN_DPAD_RIGHT, 0);
    int up = 0, down = 0, left = 0, right = 0;
    for (uint16_t c : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST}) {
        a.key(c, 1);
        up += a.host.at("ABS_RY") <= -kFull;
        down += a.host.at("ABS_RY") >= kFull;
        left += a.host.at("ABS_RX") <= -kFull;
        right += a.host.at("ABS_RX") >= kFull;
        a.key(c, 0);
        EXPECT_TRUE(a.host.atRest());
    }
    EXPECT_EQ(up, 1);
    EXPECT_EQ(down, 1);
    EXPECT_EQ(left, 1);
    EXPECT_EQ(right, 1);
    EXPECT_TRUE(a.host.presses.empty());
    a.key(BTN_SOUTH, 1);
    EXPECT_GE(a.host.at("ABS_RY"), kFull);
    a.key(BTN_SOUTH, 0);
    a.key(BTN_TL, 1);
    EXPECT_EQ(a.host.presses, (std::vector<std::string>{"BTN_TL"}));
    a.key(BTN_TL, 0);
}

// Keys held while the mode changes (the row, over a running game): nothing stays pressed or tilted, and a held
// key does nothing until it is pressed again.
TEST(DpadAxis, NothingStaysHeldOverAChange) {
    for (const char* from : {"dpad", "left", "right", "both"}) {
        for (const char* to : {"dpad", "left", "right", "both"}) {
            if (std::string(from) == to) continue;
            Arc a;
            a.game();
            a.set(pp::kDpadAxisKey, from);
            a.key(BTN_DPAD_LEFT, 1);
            a.key(BTN_EAST, 1);
            a.set(pp::kDpadAxisKey, to);
            for (const char* x : {"ABS_HAT0X", "ABS_X", "ABS_RX", "ABS_RY"}) {
                EXPECT_EQ(a.host.at(x), 0) << from << " to " << to << ": " << x;
            }
            a.key(BTN_DPAD_LEFT, 0);
            a.key(BTN_EAST, 0);
            EXPECT_TRUE(a.host.atRest()) << from << " to " << to;
        }
    }
}

// The menu over the game: the game lets go of the stick, and the store and the mode stay.
TEST(DpadAxis, TheMenuLetsGoOfTheStick) {
    Arc a;
    a.game();
    a.set(pp::kDpadAxisKey, "left");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    ASSERT_TRUE(a.router->tapRequest(7, "intercept on", (a.t += 20) * kMs));
    EXPECT_EQ(a.host.at("ABS_X"), 0);
    a.key(BTN_DPAD_LEFT, 0);
    // Chosen in the menu: said once it closes.
    const std::string before = a.said();
    a.set(pp::kDpadAxisKey, "both");
    EXPECT_EQ(a.said(), before);
    a.router->tapRequest(7, "intercept off", (a.t += 20) * kMs);
    a.set(pp::kSwapKey, "0");
    EXPECT_EQ(a.said(), "2;both");
    EXPECT_TRUE(a.host.atRest());
}

// Back to the d-pad as a game or app starts and ends, and as the game in a launch is another one. Not said.
TEST(DpadAxis, ResetsAtEveryStartAndEnd) {
    Arc a;
    a.game("100");
    a.set(pp::kGamePidKey, "200");  // the launch's first game process is its start, not a switch
    a.combo(BTN_DPAD_LEFT);
    ASSERT_EQ(a.mode(), "left");
    a.set(pp::kSwapKey, "0");
    EXPECT_EQ(a.mode(), "left");  // any other setting leaves it
    a.set(pp::kGamePidKey, "201");
    EXPECT_EQ(a.mode(), "dpad");
    a.combo(BTN_DPAD_LEFT);
    const std::string said = a.said();
    a.game("");
    EXPECT_EQ(a.mode(), "dpad");
    a.set(pp::kDpadAxisKey, "left");  // at the home
    a.game("101");
    EXPECT_EQ(a.mode(), "dpad");
    a.combo(BTN_DPAD_RIGHT);
    a.game("102");  // straight from one to another
    EXPECT_EQ(a.mode(), "dpad");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "");
    EXPECT_NE(a.said(), said);  // the hotkey's own notices only
    EXPECT_EQ(a.said().substr(a.said().find(';')), ";right");
}

TEST(DpadAxis, ResetOffKeepsItOverGamesAndARestart) {
    Arc a({{pp::kDpadAxisResetKey, "0"}});
    a.game("100");
    a.combo(BTN_DPAD_LEFT);
    a.game("");
    EXPECT_EQ(a.mode(), "left");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "left");
    a.game("101");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.key(BTN_DPAD_LEFT, 0);
    // The device restarts: sys keys are gone, persist keys are not.
    Arc b({{pp::kDpadAxisResetKey, "0"}, {pp::kDpadAxisKeptKey, "left"}});
    EXPECT_EQ(b.mode(), "left");
    // With the reset on a kept value from before counts for nothing.
    Arc c({{pp::kDpadAxisKeptKey, "left"}});
    EXPECT_EQ(c.mode(), "dpad");
    EXPECT_EQ(c.host.store[pp::kDpadAxisKeptKey], "");
    // Turned on again: the mode in use stays until the next start or end.
    b.game("5");
    b.set(pp::kDpadAxisResetKey, "1");
    EXPECT_EQ(b.mode(), "left");
    EXPECT_EQ(b.host.store[pp::kDpadAxisKeptKey], "");
    b.game("");
    EXPECT_EQ(b.mode(), "dpad");
}

// padd itself starts again under a running game: the mode in use stays.
TEST(DpadAxis, PaddRestartsUnderAGame) {
    Arc a({{pp::kDpadAxisKey, "both"}, {pp::kStagePidKey, "4242"}, {pp::kGamePidKey, "7"}});
    EXPECT_EQ(a.mode(), "both");
    a.key(BTN_DPAD_UP, 1);
    EXPECT_LE(a.host.at("ABS_Y"), -kFull);
    a.key(BTN_DPAD_UP, 0);
}

// At Nano's home the d-pad is always the d-pad, and the combo + a direction is Nano's.
TEST(DpadAxis, TheHomeSeesTheRealDpad) {
    Arc a({{pp::kDpadAxisResetKey, "0"}, {pp::kDpadAxisKeptKey, "both"}});
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    EXPECT_EQ(a.host.at("ABS_X"), 0);
    a.key(BTN_DPAD_LEFT, 0);
    a.host.presses.clear();
    a.key(BTN_EAST, 1);
    EXPECT_EQ(a.host.presses.size(), 1u);
    a.key(BTN_EAST, 0);
    a.combo(BTN_DPAD_RIGHT);
    EXPECT_EQ(a.mode(), "both");
    EXPECT_TRUE(a.host.chords.empty());
}

// Mouse Mode has the d-pad: the mode waits, its hotkeys pass, and it is back when Mouse Mode goes.
TEST(DpadAxis, MouseModeHasTheDpad) {
    Arc a;
    a.game();
    a.combo(BTN_DPAD_LEFT);
    a.set(pp::kMouseActiveKey, "1");
    ASSERT_TRUE(a.router->mouse().active());
    a.combo(BTN_DPAD_RIGHT);
    EXPECT_EQ(a.mode(), "left");
    a.set(pp::kMouseActiveKey, "0");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.key(BTN_DPAD_LEFT, 0);
}

// Two sticks, or not known: no hotkeys, no mode, whatever the store says; the direction is the game's.
TEST(DpadAxis, ADeviceWithBothSticksHasNone) {
    Arc a({{pp::kDpadAxisKey, "left"}}, da::Sticks{});
    a.game();
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    EXPECT_EQ(a.host.at("ABS_X"), 0);
    a.key(BTN_DPAD_LEFT, 0);
    EXPECT_TRUE(a.host.chords.empty());
    EXPECT_EQ(a.said(), "");
}

// Only a left stick: no "left" and no "both"-less surprise, the rest works; a written "left" is put right.
TEST(DpadAxis, ADeviceWithALeftStickHasNoLeft) {
    Arc a({}, da::Sticks{true, false});
    a.game();
    a.combo(BTN_DPAD_LEFT);
    EXPECT_EQ(a.mode(), "dpad");
    EXPECT_EQ(a.said(), "");
    EXPECT_TRUE(a.host.atRest());
    a.set(pp::kDpadAxisKey, "left");
    EXPECT_EQ(a.mode(), "dpad");
    a.set(pp::kDpadAxisKey, "nonsense");
    EXPECT_EQ(a.mode(), "dpad");
    a.combo(BTN_DPAD_RIGHT);
    EXPECT_EQ(a.mode(), "right");
}

// Universal Hotkeys off: the direction is the game's. The row still works.
TEST(DpadAxis, HotkeysOff) {
    Arc a({{pp::kHotkeysEnableKey, "0"}});
    a.game();
    a.combo(BTN_DPAD_LEFT);
    EXPECT_EQ(a.mode(), "dpad");
    a.set(pp::kDpadAxisKey, "left");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
}

// RetroArch's menu combo (L1 + R1 + Start + Select) is a no-op here, its direction too.
TEST(DpadAxis, RetroArchsMenuComboChoosesNothing) {
    Arc a;
    a.game();
    a.key(BTN_TL, 1);
    a.key(BTN_TR, 1);
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_DPAD_LEFT, 0);
    EXPECT_EQ(a.mode(), "dpad");
}
