// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// D-pad Acts As (nano/NanoDpadAxis.h; DECISIONS.md CU-DPAD-AXIS): in the Router, on the RG ARC's pad with a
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
constexpr char kStartSelect[] = "BUTTON_START+BUTTON_SELECT";
constexpr char kStickClicks[] = "BUTTON_THUMBL+BUTTON_THUMBR";   // Z and C on the ARC

class Host : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::map<std::string, int> pad;  // the state of Thimsy Gamepad: BTN_* and ABS_*
    std::vector<std::string> presses;
    std::vector<std::string> chords;
    HotkeyProfiles profiles;
    bool hotkeyProfiles(bool, HotkeyProfiles* out) override {
        *out = profiles;
        return true;
    }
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

    explicit Arc(std::map<std::string, std::string> store = {}, std::optional<da::Sticks> sticks = std::nullopt,
                 const char* faces = nullptr) {
        host.store = std::move(store);
        // Chosen: Hotkey Combo is Off by default (CU-COMBO-DEFAULT). A case that wants it so stores "".
        host.store.emplace(pp::kHotkeyComboKey, kStartSelect);
        host.store[pp::kOverlayPathKey] = "a";
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        if (sticks) s.sticks = *sticks;
        if (faces) s.faceLayout = faces;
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
    // The stage alone: the game is still loading.
    void loading(const std::string& pid) { set(pp::kStagePidKey, pid); }
    void game(const std::string& pid = "4242") {
        host.store[pp::kGamePidKey] = pid.empty() ? "" : pid + "1";
        set(pp::kStagePidKey, pid);
    }
    // An external controller, merged into player 1 with its own D-pad (a hat) and sticks.
    void plug() {
        NodeInfo n;
        n.name = "Pad";
        n.bus = BUS_USB;
        n.vendor = 0x1234;
        n.product = 1;
        SourceCaps c;
        c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START};
        for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) c.abs[a] = AbsInfo{0, kStickMin, kStickMax, 0, 0, 0};
        for (uint16_t a : {ABS_HAT0X, ABS_HAT0Y}) c.abs[a] = AbsInfo{0, -1, 1, 0, 0, 0};
        router->padArrived(0, n, c, t * kMs);
        ASSERT_EQ(router->playerOf(0), Players::kBuiltIn);
    }
    void other(uint16_t type, uint16_t code, int value) {
        t += 20;
        for (int i = 0; i < 2; ++i) {
            SourceEvent e;
            e.type = i ? EV_SYN : type;
            e.code = i ? SYN_REPORT : code;
            e.value = i ? 0 : value;
            router->externalEvent(0, e, t * kMs);
        }
    }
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

// RetroArch's profile on Linux: its menu action is a command.
HotkeyProfiles retroarch() {
    HotkeyProfiles set;
    HotkeyProfile p;
    std::string err;
    EXPECT_TRUE(parseHotkeyProfile(R"({"id": "retroarch", "definitions": ["retroarch"],
        "actions": {"menu": {"driver": "retroarch_cmd", "command": "MENU_TOGGLE"}}})", &p, &err)) << err;
    set.add(p);
    return set;
}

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

// ---- with the hotkey combo's own rules (CU-COMBO-DEFAULT, CU-HOTKEY-HOLD) ----

// Hotkey Combo Off, the default: no pair of buttons chooses anything, and a direction with them is the game's at the
// press. The function button chooses each mode.
TEST(DpadAxis, WithTheComboOffOnlyTheFunctionButtonChooses) {
    Arc a({{pp::kHotkeyComboKey, ""}});
    a.game();
    const std::pair<uint16_t, uint16_t> pairs[] = {{BTN_SELECT, BTN_START}, {BTN_Z, BTN_C}};
    for (const auto& pair : pairs) {
        a.host.presses.clear();
        a.key(pair.first, 1);
        a.key(pair.second, 1);
        EXPECT_EQ(a.host.presses.size(), 2u);
        a.key(BTN_DPAD_LEFT, 1);
        EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
        a.key(BTN_DPAD_LEFT, 0);
        a.key(pair.first, 0);
        a.key(pair.second, 0);
    }
    EXPECT_EQ(a.mode(), "dpad");
    EXPECT_TRUE(a.host.chords.empty());
    const struct { uint16_t code; const char* mode; } cases[] = {
        {BTN_DPAD_LEFT, "left"}, {BTN_DPAD_RIGHT, "right"}, {BTN_DPAD_UP, "both"}, {BTN_DPAD_DOWN, "dpad"}};
    for (const auto& c : cases) {
        a.fn(1);
        a.key(c.code, 1);
        EXPECT_TRUE(a.host.atRest()) << c.mode;
        a.key(c.code, 0);
        a.fn(0);
        EXPECT_EQ(a.mode(), c.mode);
        EXPECT_TRUE(a.host.atRest()) << c.mode;
    }
    EXPECT_EQ(a.host.chords, (std::vector<std::string>{"left", "right", "both", "dpad"}));
}

// L3 + R3 chosen: it does, and Start + Select does not. A stick click of the combo is no press for the game.
TEST(DpadAxis, TheStickClicksChooseWhereTheyAreTheCombo) {
    Arc a({{pp::kHotkeyComboKey, kStickClicks}});
    a.game();
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    a.key(BTN_DPAD_LEFT, 0);
    a.key(BTN_START, 0);
    a.key(BTN_SELECT, 0);
    EXPECT_EQ(a.mode(), "dpad");
    a.host.presses.clear();
    const struct { uint16_t code; const char* mode; } cases[] = {
        {BTN_DPAD_LEFT, "left"}, {BTN_DPAD_RIGHT, "right"}, {BTN_DPAD_UP, "both"}, {BTN_DPAD_DOWN, "dpad"}};
    for (const auto& c : cases) {
        a.key(BTN_Z, 1);
        a.key(BTN_C, 1);
        a.key(c.code, 1);
        EXPECT_TRUE(a.host.atRest()) << c.mode;
        a.key(c.code, 0);
        EXPECT_EQ(a.mode(), c.mode);
        a.key(BTN_C, 0);
        a.key(BTN_Z, 0);
    }
    EXPECT_TRUE(a.host.presses.empty());
    EXPECT_TRUE(a.host.atRest());
}

// The direction stays from the game until it is let go, in every mode and by every way, also when the buttons of the
// chord went first; the next press is the game's again.
TEST(DpadAxis, ADirectionIsKeptUntilItIsLetGo) {
    for (const char* mode : {"dpad", "left", "right", "both"}) {
        for (const char* way : {"function", "start select", "stick clicks"}) {
            const std::string w = way;
            Arc a({{pp::kHotkeyComboKey, w == "function" ? "" : w == "stick clicks" ? kStickClicks : kStartSelect}});
            a.game();
            a.set(pp::kDpadAxisKey, mode);
            const uint16_t first = w == "stick clicks" ? BTN_Z : BTN_SELECT, second = w == "stick clicks" ? BTN_C : BTN_START;
            const auto hold = [&](int down) {
                if (w == "function") return a.fn(down);
                a.key(first, down);
                a.key(second, down);
            };
            hold(1);
            a.key(BTN_DPAD_DOWN, 1);
            EXPECT_TRUE(a.host.atRest()) << mode << ", " << way;
            hold(0);
            EXPECT_TRUE(a.host.atRest()) << mode << ", " << way;
            EXPECT_EQ(a.mode(), mode) << way;   // nothing before the release
            a.key(BTN_DPAD_DOWN, 0);
            EXPECT_TRUE(a.host.atRest()) << mode << ", " << way;
            EXPECT_EQ(a.mode(), "dpad") << mode << ", " << way;
            a.key(BTN_DPAD_DOWN, 1);
            EXPECT_EQ(a.host.at("ABS_HAT0Y"), 1) << mode << ", " << way;
        }
    }
}

// One of the combo's buttons was let go already: a direction is no hotkey then, and still not the game's, neither as
// a D-pad nor as a stick, until it is let go.
TEST(DpadAxis, WithOneComboButtonLeftADirectionIsNobodys) {
    for (const char* mode : {"dpad", "left", "right", "both"}) {
        Arc a;
        a.game();
        a.set(pp::kDpadAxisKey, mode);
        a.key(BTN_SELECT, 1);
        a.key(BTN_START, 1);
        a.key(BTN_START, 0);
        a.key(BTN_DPAD_LEFT, 1);
        EXPECT_TRUE(a.host.atRest()) << mode;
        a.key(BTN_SELECT, 0);
        EXPECT_TRUE(a.host.atRest()) << mode;
        a.key(BTN_DPAD_LEFT, 0);
        EXPECT_TRUE(a.host.atRest()) << mode;
        EXPECT_EQ(a.mode(), mode);
        EXPECT_TRUE(a.host.chords.empty());
        a.key(BTN_DPAD_LEFT, 1);
        EXPECT_FALSE(a.host.atRest()) << mode;
    }
}

// A direction held as a stick before the chord stays the game's until it is let go.
TEST(DpadAxis, AStickHeldBeforeTheComboIsTheGames) {
    Arc a;
    a.game();
    a.set(pp::kDpadAxisKey, "left");
    a.key(BTN_DPAD_LEFT, 1);
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.key(BTN_DPAD_LEFT, 0);
    EXPECT_TRUE(a.host.atRest());
    a.key(BTN_START, 0);
    a.key(BTN_SELECT, 0);
    EXPECT_EQ(a.mode(), "left");
    EXPECT_TRUE(a.host.chords.empty());
}

// With a direction the hold to quit is over, by either combo and the function button.
TEST(DpadAxis, ADirectionEndsTheHoldToQuit) {
    for (const char* way : {"function", "start select", "stick clicks"}) {
        const std::string w = way;
        Arc a({{pp::kHotkeyComboKey, w == "function" ? "" : w == "stick clicks" ? kStickClicks : kStartSelect}});
        a.game();
        if (w == "function") {
            a.fn(1);
        } else {
            a.key(w == "stick clicks" ? BTN_Z : BTN_SELECT, 1);
            a.key(w == "stick clicks" ? BTN_C : BTN_START, 1);
        }
        a.key(BTN_DPAD_RIGHT, 1);
        a.key(BTN_DPAD_RIGHT, 0);
        a.t += 5000;
        a.router->tick(a.t * kMs);
        EXPECT_EQ(a.host.chords, (std::vector<std::string>{"right"})) << way;
    }
}

// L3 + R3 chosen and a controller without stick clicks merged in: its Start + Select is a combo too, for all of
// player 1's controls, the built-in D-pad among them. With the combo Off it brings none.
TEST(DpadAxis, StartAndSelectBesideTheStickClicksChooseToo) {
    for (const bool chosen : {true, false}) {
        Arc a({{pp::kHotkeyComboKey, chosen ? kStickClicks : ""}});
        a.plug();
        a.game();
        a.other(EV_KEY, BTN_SELECT, 1);
        a.other(EV_KEY, BTN_START, 1);
        a.key(BTN_DPAD_LEFT, 1);
        EXPECT_EQ(a.host.at("ABS_HAT0X"), chosen ? 0 : -1);
        a.key(BTN_DPAD_LEFT, 0);
        a.other(EV_KEY, BTN_START, 0);
        a.other(EV_KEY, BTN_SELECT, 0);
        EXPECT_EQ(a.mode(), chosen ? "left" : "dpad");
        EXPECT_TRUE(a.host.atRest());
    }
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
    // As printed on the ARC, whose block of four is a slanted square: A the lowest, B right, X left, Y the highest.
    const struct { uint16_t code; const char* axis; int sign; } ways[] = {
        {BTN_EAST, "ABS_RY", 1}, {BTN_SOUTH, "ABS_RX", 1}, {BTN_NORTH, "ABS_RX", -1}, {BTN_WEST, "ABS_RY", -1}};
    for (const auto& w : ways) {
        a.key(w.code, 1);
        for (const char* x : {"ABS_X", "ABS_Y", "ABS_RX", "ABS_RY"}) {
            if (std::string(x) == w.axis) EXPECT_GE(a.host.at(x) * w.sign, kFull) << w.code;
            else EXPECT_EQ(a.host.at(x), 0) << w.code << " " << x;
        }
        a.key(w.code, 0);
        EXPECT_TRUE(a.host.atRest());
    }
    EXPECT_TRUE(a.host.presses.empty());
    a.key(BTN_TL, 1);
    EXPECT_EQ(a.host.presses, (std::vector<std::string>{"BTN_TL"}));
    a.key(BTN_TL, 0);
}

// The same on a pad whose four lie as their codes say.
TEST(DpadAxis, FaceButtonsOfADiamondPad) {
    Arc a({}, std::nullopt, "nintendo");
    a.game();
    a.combo(BTN_DPAD_UP);
    const struct { uint16_t code; const char* axis; int sign; } ways[] = {
        {BTN_SOUTH, "ABS_RY", 1}, {BTN_EAST, "ABS_RX", 1}, {BTN_WEST, "ABS_RX", -1}, {BTN_NORTH, "ABS_RY", -1}};
    for (const auto& w : ways) {
        a.key(w.code, 1);
        EXPECT_GE(a.host.at(w.axis) * w.sign, kFull) << w.code;
        a.key(w.code, 0);
        EXPECT_TRUE(a.host.atRest());
    }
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
    a.loading("100");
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

// Two sticks, or not known: no hotkeys, no mode, whatever the store says; the direction is the game's, but not in a
// chord, which keeps every control from it (CU-HOTKEY-HOLD-5).
TEST(DpadAxis, ADeviceWithBothSticksHasNone) {
    Arc a({{pp::kDpadAxisKey, "left"}}, da::Sticks{});
    a.game();
    a.key(BTN_SELECT, 1);
    a.key(BTN_START, 1);
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_TRUE(a.host.atRest());
    a.key(BTN_DPAD_LEFT, 0);
    a.key(BTN_START, 0);
    a.key(BTN_SELECT, 0);
    EXPECT_TRUE(a.host.chords.empty());
    EXPECT_EQ(a.said(), "");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    EXPECT_EQ(a.host.at("ABS_X"), 0);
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

// An emulator's own menu can't be worked without a D-pad ("right") or without its buttons ("both"): as it is opened
// the D-pad is a D-pad again, and that is said. RetroArch opens it by itself on the four buttons.
TEST(DpadAxis, AnEmulatorsMenuBringsTheDpadBack) {
    const struct { const char* mode; const char* then; } cases[] = {
        {"right", "dpad"}, {"both", "dpad"}, {"left", "left"}, {"dpad", "dpad"}};
    for (const auto& c : cases) {
        for (const char* way : {"four buttons", "menu row", "a game without a menu"}) {
            const bool none = std::string(way) == "a game without a menu";
            Arc a;
            a.host.profiles = none ? HotkeyProfiles() : retroarch();
            a.host.store[pp::kGameDefinitionKey] = "retroarch";
            a.game();
            a.set(pp::kDpadAxisKey, c.mode);
            const std::string said = a.said();
            if (std::string(way) == "menu row") {
                ASSERT_TRUE(a.router->tapRequest(7, "intercept on", (a.t += 20) * kMs));
                ASSERT_TRUE(a.router->tapRequest(7, std::string(pp::kTapActionRequest) + "menu", (a.t += 20) * kMs));
                EXPECT_EQ(a.said(), said);   // once the Quick Menu has closed
                a.router->tapRequest(7, "intercept off", (a.t += 20) * kMs);
            } else {
                for (uint16_t b : {BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) a.key(b, 1);
                for (uint16_t b : {BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) a.key(b, 0);
            }
            const std::string then = none ? c.mode : c.then;
            EXPECT_EQ(a.mode(), then) << way << " from " << c.mode;
            if (then == c.mode) EXPECT_EQ(a.said(), said) << way << " from " << c.mode;
            else EXPECT_EQ(a.said().substr(a.said().find(';')), ";dpad") << way << " from " << c.mode;
            EXPECT_TRUE(a.host.atRest());
        }
    }
}

// Chosen on the loading screen: in force at once, and said when the game runs, as nothing shows a notice before.
TEST(DpadAxis, AChoiceWhileTheGameLoadsIsSaidWhenItRuns) {
    Arc a;
    a.loading("100");
    a.combo(BTN_DPAD_LEFT);
    EXPECT_EQ(a.mode(), "left");
    EXPECT_EQ(a.said(), "");
    a.set(pp::kGamePidKey, "200");
    EXPECT_EQ(a.mode(), "left");
    EXPECT_EQ(a.said(), "1;left");
    a.set(pp::kSwapKey, "0");
    EXPECT_EQ(a.said(), "1;left");
    // It never came to run: nothing is said at the home, nor over the next one.
    Arc b;
    b.loading("100");
    b.combo(BTN_DPAD_LEFT);
    b.loading("");
    EXPECT_EQ(b.mode(), "dpad");
    b.game("101");
    EXPECT_EQ(b.said(), "");
}

// Keep Running: going home and back is no end of the app, so it has its D-pad as it was. Another one starts anew.
TEST(DpadAxis, AParkedAppKeepsItsOwn) {
    Arc a({{pp::kKeepRunningKey, "1"}});
    a.game("100");
    a.combo(BTN_DPAD_LEFT);
    a.set(pp::kStagePidKey, "");   // the session clears the two one after the other
    a.set(pp::kGamePidKey, "");
    EXPECT_EQ(a.mode(), "dpad");
    a.game("101");
    EXPECT_EQ(a.mode(), "dpad");
    a.combo(BTN_DPAD_RIGHT);
    a.game("");
    const std::string said = a.said();
    a.game("100");
    EXPECT_EQ(a.mode(), "left");
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.key(BTN_DPAD_LEFT, 0);
    a.game("101");
    EXPECT_EQ(a.mode(), "right");
    EXPECT_EQ(a.said(), said);
    // Where no app is kept the pid can only be a new launch's.
    Arc b;
    b.game("100");
    b.combo(BTN_DPAD_LEFT);
    b.game("");
    b.game("100");
    EXPECT_EQ(b.mode(), "dpad");
}

// ---- an external controller merged into player 1: never changed ----

TEST(DpadAxis, AMergedControllersOwnDpadAndButtonsStay) {
    for (const char* mode : {"dpad", "left", "right", "both"}) {
        Arc a;
        a.plug();
        a.game();
        a.set(pp::kDpadAxisKey, mode);
        a.other(EV_ABS, ABS_HAT0X, -1);
        a.other(EV_ABS, ABS_HAT0Y, 1);
        EXPECT_EQ(a.host.at("ABS_HAT0X"), -1) << mode;
        EXPECT_EQ(a.host.at("ABS_HAT0Y"), 1) << mode;
        for (const char* x : {"ABS_X", "ABS_Y", "ABS_RX", "ABS_RY"}) EXPECT_EQ(a.host.at(x), 0) << mode << " " << x;
        a.other(EV_ABS, ABS_HAT0X, 0);
        a.other(EV_ABS, ABS_HAT0Y, 0);
        for (uint16_t b : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST}) {
            a.host.presses.clear();
            a.other(EV_KEY, b, 1);
            EXPECT_EQ(a.host.presses.size(), 1u) << mode << " " << b;
            EXPECT_EQ(a.host.at("ABS_RX"), 0) << mode;
            EXPECT_EQ(a.host.at("ABS_RY"), 0) << mode;
            a.other(EV_KEY, b, 0);
        }
        EXPECT_TRUE(a.host.atRest()) << mode;
    }
}

// Its stick and the built-in D-pad drive one axis: the one moved last has it, and nothing stays when both let go.
TEST(DpadAxis, AMergedControllersStickAndTheDpadShareAnAxis) {
    Arc a;
    a.plug();
    a.game();
    a.set(pp::kDpadAxisKey, "left");
    a.other(EV_ABS, ABS_X, kStickMax);
    EXPECT_GE(a.host.at("ABS_X"), kFull);
    a.key(BTN_DPAD_LEFT, 1);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.other(EV_ABS, ABS_X, kStickMax / 2);
    EXPECT_GT(a.host.at("ABS_X"), 0);
    a.other(EV_ABS, ABS_X, 0);
    EXPECT_LE(a.host.at("ABS_X"), -kFull);
    a.key(BTN_DPAD_LEFT, 0);
    EXPECT_TRUE(a.host.atRest());
}

TEST(DpadAxis, AMergedControllersComboAndDirectionChooseNothing) {
    Arc a;
    a.plug();
    a.game();
    const struct { uint16_t axis; int value; } ways[] = {{ABS_HAT0X, -1}, {ABS_HAT0X, 1}, {ABS_HAT0Y, -1}};
    for (const auto& w : ways) {
        a.other(EV_KEY, BTN_SELECT, 1);
        a.other(EV_KEY, BTN_START, 1);
        a.other(EV_ABS, w.axis, w.value);
        a.other(EV_ABS, w.axis, 0);
        a.other(EV_KEY, BTN_START, 0);
        a.other(EV_KEY, BTN_SELECT, 0);
        EXPECT_EQ(a.mode(), "dpad") << w.axis << " " << w.value;
    }
    EXPECT_EQ(a.said(), "");
}

// The device sleeps with a direction held, under Nano's lease of the pad, and it is let go there.
TEST(DpadAxis, SleepWithADirectionHeld) {
    for (const char* mode : {"left", "right", "both"}) {
        Arc a;
        a.game();
        a.set(pp::kDpadAxisKey, mode);
        a.key(BTN_DPAD_RIGHT, 1);
        a.key(BTN_EAST, 1);
        a.set(pp::kPowerStateKey, "sleeping");
        ASSERT_TRUE(a.router->tapRequest(7, "intercept on", (a.t += 20) * kMs));
        for (const char* x : {"ABS_X", "ABS_RX", "ABS_RY"}) EXPECT_EQ(a.host.at(x), 0) << mode << " " << x;
        a.key(BTN_DPAD_RIGHT, 0);
        a.key(BTN_EAST, 0);
        a.set(pp::kPowerStateKey, "");
        a.router->tapRequest(7, "intercept off", (a.t += 20) * kMs);
        EXPECT_TRUE(a.host.atRest()) << mode;
        EXPECT_EQ(a.mode(), mode);
    }
}

// ---- defaults per platform and per game (CU-DPAD-AXIS-10 on): Nano publishes one with each launch ----

namespace {

void launch(Arc& a, const char* published, const char* pid) {
    a.host.store[pp::kDpadAxisDefaultKey] = published;
    a.game(pid);
}

}  // namespace

TEST(DpadDefault, AppliedAtAStartAndGoneAtItsEnd) {
    Arc a;
    launch(a, "left;builtin;p", "1");
    EXPECT_EQ(a.mode(), "left");
    EXPECT_EQ(a.said(), "");   // a default, like a reset, is not said
    launch(a, "dpad;builtin;p", "2");
    EXPECT_EQ(a.mode(), "dpad");
    launch(a, "right;game;p", "3");
    EXPECT_EQ(a.mode(), "right");
    a.game("");
    EXPECT_EQ(a.mode(), "dpad");
}

TEST(DpadDefault, ASwitchOfGameUnderOneStage) {
    Arc a;
    launch(a, "left;builtin;p", "1");
    a.host.store[pp::kDpadAxisDefaultKey] = "right;game;p";
    a.set(pp::kGamePidKey, "99");
    EXPECT_EQ(a.mode(), "right");
}

TEST(DpadDefault, TheSameGameKeepsAChoiceMadeInIt) {
    Arc a;
    launch(a, "left;builtin;p", "1");
    a.set(pp::kDpadAxisKey, "dpad");
    a.set(pp::kGamePidKey, "11");
    EXPECT_EQ(a.mode(), "dpad");
}

TEST(DpadDefault, WithResetOffOnlyAChoiceIsKept) {
    Arc a({{pp::kDpadAxisResetKey, "0"}});
    launch(a, "left;builtin;p", "1");
    EXPECT_EQ(a.mode(), "left");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "");
    a.set(pp::kDpadAxisKey, "right");   // the row
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "right");
    launch(a, "left;builtin;p", "2");
    EXPECT_EQ(a.mode(), "right");
    launch(a, "dpad;platform;p", "3");   // the player's setting for it comes first
    EXPECT_EQ(a.mode(), "dpad");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "right");
    launch(a, "dpad;shipped;p", "4");   // the kept choice over a shipped default
    EXPECT_EQ(a.mode(), "right");
}

TEST(DpadDefault, AParkedGameComesBackAsItWasLeft) {
    for (const char* reset : {"1", "0"}) {
        Arc a({{pp::kDpadAxisResetKey, reset}, {pp::kKeepRunningKey, "1"}});
        launch(a, "right;game;p", "1");
        a.set(pp::kDpadAxisKey, "both");
        a.host.store[pp::kDpadAxisDefaultKey] = "";
        a.game("");
        launch(a, "dpad;builtin;p", "2");
        launch(a, "right;game;p", "1");
        EXPECT_EQ(a.mode(), "both") << reset;
    }
}

TEST(DpadDefault, NothingWithALeftStick) {
    Arc a({}, da::Sticks{true, false});
    launch(a, "left;builtin;p", "1");
    EXPECT_EQ(a.mode(), "dpad");
}

TEST(DpadDefault, AnExternalControllerStaysItsOwn) {
    Arc a;
    a.plug();
    launch(a, "left;builtin;p", "1");
    EXPECT_EQ(a.mode(), "left");
    a.other(EV_ABS, ABS_HAT0X, -1);
    EXPECT_EQ(a.host.at("ABS_HAT0X"), -1);
    EXPECT_EQ(a.host.at("ABS_X"), 0);
}

TEST(DpadDefault, TheResetTurnedOffKeepsTheChoiceAndNoDefault) {
    Arc a;
    launch(a, "left;builtin;p", "1");
    a.set(pp::kDpadAxisResetKey, "0");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "");
    a.set(pp::kDpadAxisResetKey, "1");
    a.set(pp::kDpadAxisKey, "right");   // the row
    a.set(pp::kDpadAxisResetKey, "0");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "right");
    launch(a, "left;builtin;p", "2");
    EXPECT_EQ(a.mode(), "right");
    a.set(pp::kDpadAxisResetKey, "1");   // and once more, the mode having come from the kept one
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "");
    a.set(pp::kDpadAxisResetKey, "0");
    EXPECT_EQ(a.host.store[pp::kDpadAxisKeptKey], "right");
}
