// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The browser controls' layouts for a device that lacks a stick (nano/NanoBrowserPad.h; DECISIONS.md
// CU-BROWSER-PADS), in the Router with a fake host: every control of the three tables, in cursor mode and without,
// on the RG ARC's pad and on the same pad with one stick; the external controller's own layout; what is held over
// each change; the hint. browser_mode_test.cpp has the layout for two sticks.
#include <linux/input.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "NanoBrowserPad.h"
#include "core/Router.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace pp = thimsy::padd;
namespace bp = android::browserpad;
namespace da = android::dpadaxis;

namespace {

constexpr int64_t kMs = 1000000;

class Host : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::vector<std::string> calls;       // "KEY_ENTER 1", "BTN_LEFT 1": keys and clicks, in order
    std::map<std::string, int> moved;     // the sums of REL_X, REL_Y, REL_WHEEL and REL_HWHEEL
    std::map<std::string, int> down;      // keys and clicks held
    int padKeys = 0;                      // presses that reached Thimsy Gamepad
    void padEvents(const std::vector<OutEvent>& evs) override {
        for (const OutEvent& e : evs) {
            const std::string name = eventCodeName(e.type, e.code);
            if (e.dev == Dev::Pad && e.type == EV_KEY && e.value) ++padKeys;
            if (e.dev != Dev::Keys && e.dev != Dev::Mouse) continue;
            if (e.type == EV_REL) moved[name] += e.value;
            if (e.type != EV_KEY) continue;
            down[name] = e.value;
            calls.push_back(name + " " + std::to_string(e.value));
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
    void chord(const ChordAction&, int) override {}
    bool has(const std::string& call) const {
        for (const std::string& c : calls)
            if (c == call) return true;
        return false;
    }
    bool nothingHeld() const {
        for (const auto& d : down)
            if (d.second) return false;
        return true;
    }
};

// The RG ARC-D's pad (printed A is BTN_EAST, B BTN_SOUTH, X BTN_NORTH, Y BTN_WEST there), or the same with the
// sticks given, whose axes then come as if from the pad's own.
struct Web {
    Host host;
    std::unique_ptr<Router> router;
    int buttons = -1;
    int64_t t = 10;

    explicit Web(da::Sticks sticks = {false, false}, bool lowMemory = false) {
        host.store[pp::kOverlayPathKey] = "a";
        // Chosen: Hotkey Combo is Off by default (CU-COMBO-DEFAULT).
        host.store[pp::kHotkeyComboKey] = "BUTTON_START+BUTTON_SELECT";
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        s.sticks = sticks;
        const int own = s.sourceIndex("gpio-keys-control");
        const auto add = [&](uint16_t x, uint16_t y) {
            for (uint16_t code : {x, y}) {
                AxisMap a;
                a.source = own;
                a.code = code;
                a.to = code;
                s.axes.push_back(a);
            }
        };
        if (sticks.left) add(ABS_X, ABS_Y);
        if (sticks.right) add(ABS_RX, ABS_RY);
        router.reset(new Router(s, &host));
        router->setBrowserLowMemory(lowMemory);
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START, BTN_TL, BTN_TR, BTN_TL2,
                  BTN_TR2, BTN_C, BTN_Z, BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
        for (const AxisMap& a : spec.axes) b.abs[a.code] = AbsInfo{0, kStickMin, kStickMax, 0, 0, 0};
        caps[buttons] = b;
        SourceCaps h;
        h.keys = {BTN_BACK};
        caps[spec.sourceIndex("adc-keys-home")] = h;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
        open("4242");
    }
    void open(const std::string& pid) {
        host.store[pp::kGameKindKey] = "app";
        host.store[pp::kGameBrowserKey] = "1";
        host.store[pp::kGamePidKey] = pid + "1";
        set(pp::kStagePidKey, pid);
        EXPECT_TRUE(router->browser().active());
    }
    void set(const std::string& k, const std::string& v) {
        host.store[k] = v;
        t += 16;
        router->applySettings(t * kMs);
    }
    void send(uint16_t type, uint16_t code, int value) {
        t += 16;
        for (int i = 0; i < 2; ++i) router->padEvent(event(i ? EV_SYN : type, i ? SYN_REPORT : code, i ? 0 : value), t * kMs);
    }
    static SourceEvent event(uint16_t type, uint16_t code, int value) {
        SourceEvent e;
        e.type = type;
        e.code = code;
        e.value = value;
        return e;
    }
    SourceEvent own(SourceEvent e) const {
        e.source = buttons;
        return e;
    }
    void key(uint16_t code, int value) {
        t += 16;
        router->padEvent(own(event(EV_KEY, code, value)), t * kMs);
        router->padEvent(own(event(EV_SYN, SYN_REPORT, 0)), t * kMs);
    }
    void fn(int value) {
        t += 16;
        for (int i = 0; i < 2; ++i) {
            SourceEvent e = event(i ? EV_SYN : EV_KEY, i ? SYN_REPORT : BTN_BACK, i ? 0 : value);
            e.source = router->spec().sourceIndex("adc-keys-home");
            router->padEvent(e, t * kMs);
        }
    }
    void axis(uint16_t code, int value) {
        t += 16;
        router->padEvent(own(event(EV_ABS, code, value)), t * kMs);
        router->padEvent(own(event(EV_SYN, SYN_REPORT, 0)), t * kMs);
    }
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
        router->padArrived(0, n, c, 0);
        ASSERT_EQ(router->playerOf(0), Players::kBuiltIn);
    }
    void other(uint16_t type, uint16_t code, int value) {
        t += 16;
        router->externalEvent(0, event(type, code, value), t * kMs);
        router->externalEvent(0, event(EV_SYN, SYN_REPORT, 0), t * kMs);
    }
    // The steps of MS milliseconds, as the daemon's loop runs them.
    void run(int64_t ms) {
        for (const int64_t end = t + ms; t < end; t += 16) router->tick(t * kMs);
    }
    // A press alone, let go again: what it made.
    std::vector<std::string> tap(uint16_t code) {
        host.calls.clear();
        key(code, 1);
        key(code, 0);
        EXPECT_TRUE(host.nothingHeld()) << eventCodeName(EV_KEY, code);
        return host.calls;
    }
    void cursorKeys() {
        key(BTN_SELECT, 1);
        key(BTN_EAST, 1);
        key(BTN_EAST, 0);
        key(BTN_SELECT, 0);
        host.calls.clear();
    }
    bool cursor() const { return router->browser().cursorMode(); }
    int moved(const char* rel) { return host.moved[rel]; }
    void still() { host.moved.clear(); }
};

using Calls = std::vector<std::string>;
Calls ctrl(const std::string& key, bool shift = false) {
    Calls c = {"KEY_LEFTCTRL 1"};
    if (shift) c.push_back("KEY_LEFTSHIFT 1");
    c.push_back(key + " 1");
    c.push_back(key + " 0");
    if (shift) c.push_back("KEY_LEFTSHIFT 0");
    c.push_back("KEY_LEFTCTRL 0");
    return c;
}
const Calls kLeftClick = {"BTN_LEFT 1", "BTN_LEFT 0"}, kRightClick = {"BTN_RIGHT 1", "BTN_RIGHT 0"};
const Calls kEnter = {"KEY_ENTER 1", "KEY_ENTER 0"}, kBack = {"KEY_BACK 1", "KEY_BACK 0"};
const da::Sticks kNone{false, false}, kLeft{true, false}, kRight{false, true}, kTwo{true, true};

}  // namespace

TEST(BrowserPads, TheLayoutIsTheDevicesOwn) {
    const struct { da::Sticks sticks; bp::Layout layout; } cases[] = {
        {kNone, bp::Layout::None}, {kLeft, bp::Layout::Left}, {kRight, bp::Layout::Right}, {kTwo, bp::Layout::Two}};
    for (const auto& c : cases) {
        Web w(c.sticks);
        EXPECT_EQ(w.router->browser().padLayout(), c.layout) << bp::name(c.layout);
        EXPECT_EQ(w.cursor(), c.layout != bp::Layout::Two) << bp::name(c.layout);   // as the browser opens
    }
}

// The rows that are the same in the three layouts, in cursor mode and without it.
TEST(BrowserPads, TheButtonsOfEveryLayout) {
    for (const da::Sticks& s : {kNone, kLeft, kRight}) {
        for (const bool cursor : {true, false}) {
            Web w(s);
            if (!cursor) w.cursorKeys();
            ASSERT_EQ(w.cursor(), cursor);
            const std::string where = std::string(da::sticksValue(s)) + (cursor ? " cursor" : " links");
            EXPECT_EQ(w.tap(BTN_EAST), cursor ? kLeftClick : kEnter) << where;       // A
            EXPECT_EQ(w.tap(BTN_SOUTH), kBack) << where;                             // B
            EXPECT_EQ(w.tap(BTN_NORTH), cursor ? kRightClick : ctrl("KEY_R")) << where;   // X
            EXPECT_EQ(w.tap(BTN_WEST), ctrl("KEY_B", true)) << where;                // Y: the ad filter
            EXPECT_EQ(w.tap(BTN_TL), ctrl("KEY_TAB", true)) << where;
            EXPECT_EQ(w.tap(BTN_TR), ctrl("KEY_TAB")) << where;
            EXPECT_EQ(w.tap(BTN_START), ctrl("KEY_L")) << where;
            EXPECT_EQ(w.tap(BTN_SELECT), (Calls{"KEY_F13 1", "KEY_F13 0"})) << where;   // the tab bar
            EXPECT_EQ(w.tap(BTN_Z), ctrl("KEY_W")) << where;                         // L3
            EXPECT_EQ(w.tap(BTN_C), ctrl("KEY_T")) << where;                         // R3
            w.key(BTN_SELECT, 1);
            for (const auto& c : std::vector<std::pair<uint16_t, Calls>>{{BTN_TL, ctrl("KEY_W")},
                                                                         {BTN_TR, ctrl("KEY_T")},
                                                                         {BTN_NORTH, ctrl("KEY_R")},
                                                                         {BTN_WEST, ctrl("KEY_M", true)}}) {
                w.host.calls.clear();
                w.key(c.first, 1);
                w.key(c.first, 0);
                EXPECT_EQ(w.host.calls, c.second) << where << " Select + " << eventCodeName(EV_KEY, c.first);
            }
            w.key(BTN_SELECT, 0);
            EXPECT_EQ(w.host.padKeys, 0) << where;   // the page sees no gamepad
            w.cursorKeys();
            EXPECT_EQ(w.cursor(), !cursor) << where;
        }
    }
}

TEST(BrowserPads, OneStickKeepsTheTriggersClicks) {
    for (const da::Sticks& s : {kLeft, kRight}) {
        for (const bool cursor : {true, false}) {
            Web w(s);
            if (!cursor) w.cursorKeys();
            EXPECT_EQ(w.tap(BTN_TR2), kLeftClick);
            EXPECT_EQ(w.tap(BTN_TL2), kRightClick);
        }
    }
}

TEST(BrowserPads, TheOneStickIsThePointer) {
    const struct { da::Sticks sticks; uint16_t x, y; } cases[] = {{kLeft, ABS_X, ABS_Y}, {kRight, ABS_RX, ABS_RY}};
    for (const auto& c : cases) {
        for (const bool cursor : {true, false}) {
            Web w(c.sticks);
            if (!cursor) w.cursorKeys();
            w.axis(c.x, kStickMax);
            w.run(160);
            EXPECT_EQ(w.moved("REL_X"), 120) << da::sticksValue(c.sticks);
            w.axis(c.x, 0);
            w.axis(c.y, kStickMin);
            w.run(160);
            EXPECT_LT(w.moved("REL_Y"), -100) << da::sticksValue(c.sticks);
            EXPECT_EQ(w.moved("REL_WHEEL"), 0);
            EXPECT_EQ(w.moved("REL_HWHEEL"), 0);
        }
    }
}

TEST(BrowserPads, WithOneStickTheDpadScrollsAllFourWays) {
    const struct { uint16_t code; const char* rel; int sign; } ways[] = {
        {BTN_DPAD_UP, "REL_WHEEL", 1}, {BTN_DPAD_DOWN, "REL_WHEEL", -1},
        {BTN_DPAD_LEFT, "REL_HWHEEL", -1}, {BTN_DPAD_RIGHT, "REL_HWHEEL", 1}};
    for (const da::Sticks& s : {kLeft, kRight}) {
        for (const auto& c : ways) {
            Web w(s);
            w.key(c.code, 1);
            w.run(1000);
            EXPECT_GT(w.moved(c.rel) * c.sign, 10) << c.rel << c.sign;   // held it goes on
            EXPECT_EQ(w.moved("REL_X") + w.moved("REL_Y"), 0);
            EXPECT_TRUE(w.host.calls.empty());   // no arrow keys
            w.key(c.code, 0);
            w.run(32);
            w.still();
            w.run(200);
            EXPECT_EQ(w.moved(c.rel), 0);
        }
    }
}

// One step on the links without leaving cursor mode, and the wheel without entering it.
TEST(BrowserPads, WithOneStickSelectTurnsTheDpadOver) {
    for (const da::Sticks& s : {kLeft, kRight}) {
        Web w(s);
        w.key(BTN_SELECT, 1);
        w.host.calls.clear();
        w.key(BTN_DPAD_DOWN, 1);
        w.key(BTN_DPAD_DOWN, 0);
        EXPECT_EQ(w.host.calls, (Calls{"KEY_DOWN 1", "KEY_DOWN 0"}));
        w.key(BTN_DPAD_RIGHT, 1);
        w.key(BTN_SELECT, 0);   // Select let go first: the arrow with it
        EXPECT_TRUE(w.host.nothingHeld());
        w.key(BTN_DPAD_RIGHT, 0);
        EXPECT_TRUE(w.cursor());
        w.cursorKeys();
        EXPECT_EQ(w.tap(BTN_DPAD_LEFT), (Calls{"KEY_LEFT 1", "KEY_LEFT 0"}));
        w.key(BTN_SELECT, 1);
        w.host.calls.clear();
        w.still();
        w.key(BTN_DPAD_DOWN, 1);
        w.run(500);
        EXPECT_LT(w.moved("REL_WHEEL"), 0);
        EXPECT_TRUE(w.host.calls.empty());
    }
}

TEST(BrowserPads, WithNoStickTheDpadIsThePointerFromTheStart) {
    const struct { uint16_t code; const char* rel; int sign; } ways[] = {
        {BTN_DPAD_UP, "REL_Y", -1}, {BTN_DPAD_DOWN, "REL_Y", 1},
        {BTN_DPAD_LEFT, "REL_X", -1}, {BTN_DPAD_RIGHT, "REL_X", 1}};
    for (const auto& c : ways) {
        Web w;
        w.key(c.code, 1);
        w.run(16);
        EXPECT_EQ(w.moved(c.rel) * c.sign, 2) << c.rel;   // slowly at first
        w.run(1000);
        EXPECT_GT(w.moved(c.rel) * c.sign, 400) << c.rel;   // most of the ARC's 640 pixels in a second
        EXPECT_TRUE(w.host.calls.empty());
        w.key(c.code, 0);
        w.run(32);
        EXPECT_EQ(w.router->browser().nextDeadlineNs(), -1);   // and nothing runs while nothing is held
    }
}

TEST(BrowserPads, WithoutCursorModeTheDpadGoesFromLinkToLink) {
    Web w;
    w.cursorKeys();
    EXPECT_EQ(w.tap(BTN_DPAD_UP), (Calls{"KEY_UP 1", "KEY_UP 0"}));
    EXPECT_EQ(w.tap(BTN_DPAD_DOWN), (Calls{"KEY_DOWN 1", "KEY_DOWN 0"}));
    EXPECT_EQ(w.tap(BTN_DPAD_LEFT), (Calls{"KEY_LEFT 1", "KEY_LEFT 0"}));
    EXPECT_EQ(w.tap(BTN_DPAD_RIGHT), (Calls{"KEY_RIGHT 1", "KEY_RIGHT 0"}));
    EXPECT_EQ(w.moved("REL_X"), 0);
}

TEST(BrowserPads, ADiagonalIsNoFasterAndRollingTheThumbKeepsTheSpeed) {
    Web w;
    w.key(BTN_DPAD_RIGHT, 1);
    w.run(1200);
    w.still();
    w.key(BTN_DPAD_DOWN, 1);   // to the diagonal, at full speed: 12 on the way, 8.5 on each axis
    w.run(160);
    EXPECT_NEAR(w.moved("REL_X"), 85, 2);
    EXPECT_NEAR(w.moved("REL_Y"), 85, 2);
    w.key(BTN_DPAD_RIGHT, 0);
    w.still();
    w.run(160);
    EXPECT_NEAR(w.moved("REL_Y"), 120, 2);
    w.key(BTN_DPAD_DOWN, 0);   // let go: slowly again
    w.run(32);
    w.still();
    w.key(BTN_DPAD_DOWN, 1);
    w.run(16);
    EXPECT_EQ(w.moved("REL_Y"), 2);
}

TEST(BrowserPads, AHeldAndTheDpadDrag) {
    Web w;
    w.key(BTN_EAST, 1);
    w.key(BTN_DPAD_DOWN, 1);
    w.run(200);
    EXPECT_GT(w.moved("REL_Y"), 20);
    EXPECT_EQ(w.host.down["BTN_LEFT"], 1);
    w.key(BTN_DPAD_DOWN, 0);
    w.key(BTN_EAST, 0);
    EXPECT_EQ(w.host.calls, kLeftClick);
}

// A held D-pad that turns from the wheel to the pointer or back starts slowly again: Select let go first, Select
// pressed, and the hotkey combo over.
TEST(BrowserPads, ADpadThatChangesItsUseStartsSlowly) {
    Web w;
    w.key(BTN_SELECT, 1);
    w.key(BTN_DPAD_RIGHT, 1);
    w.run(1200);
    w.key(BTN_SELECT, 0);
    w.still();
    w.run(32);
    EXPECT_LE(w.moved("REL_X"), 5);
    w.run(1200);
    w.key(BTN_SELECT, 1);
    w.still();
    w.run(320);
    EXPECT_LE(w.moved("REL_HWHEEL"), 6);   // at full speed it would be 10
    w.key(BTN_SELECT, 0);
    w.run(1200);
    w.key(BTN_SELECT, 1);
    w.key(BTN_START, 1);
    w.run(1200);
    w.key(BTN_START, 0);
    w.key(BTN_SELECT, 0);
    w.still();
    w.run(32);
    EXPECT_LE(w.moved("REL_X"), 5);
    // With two sticks nothing is new.
    Web two(kTwo);
    two.cursorKeys();
    two.key(BTN_SELECT, 1);
    two.key(BTN_DPAD_RIGHT, 1);
    two.run(1200);
    two.key(BTN_SELECT, 0);
    two.still();
    two.run(32);
    EXPECT_GE(two.moved("REL_X"), 20);
}

// Select + X with two sticks is X, as before: the right click in cursor mode, else the reload.
TEST(BrowserPads, WithTwoSticksSelectAndXIsX) {
    for (const bool cursor : {true, false}) {
        Web w(kTwo);
        if (cursor) w.cursorKeys();
        w.key(BTN_SELECT, 1);
        w.host.calls.clear();
        w.key(BTN_NORTH, 1);
        w.key(BTN_NORTH, 0);
        EXPECT_EQ(w.host.calls, cursor ? kRightClick : ctrl("KEY_R"));
        w.key(BTN_SELECT, 0);
    }
}

// L2 up and R2 down, in cursor mode and without: a tap is one step, held it goes on, both at once stand still.
TEST(BrowserPads, WithNoStickTheTriggersScroll) {
    for (const bool cursor : {true, false}) {
        for (const auto& c : {std::make_pair(uint16_t(BTN_TL2), 1), std::make_pair(uint16_t(BTN_TR2), -1)}) {
            Web w;
            if (!cursor) w.cursorKeys();
            w.key(c.first, 1);
            w.run(32);
            w.key(c.first, 0);
            w.run(32);
            EXPECT_EQ(w.moved("REL_WHEEL"), c.second);
            w.still();
            w.key(c.first, 1);
            w.run(1000);
            EXPECT_GT(w.moved("REL_WHEEL") * c.second, 10);
            w.key(c.first == BTN_TL2 ? BTN_TR2 : BTN_TL2, 1);
            w.run(32);
            w.still();
            w.run(200);
            EXPECT_EQ(w.moved("REL_WHEEL"), 0);
            EXPECT_TRUE(w.host.calls.empty());   // no clicks
            w.key(BTN_TL2, 0);
            w.key(BTN_TR2, 0);
            w.run(32);
            EXPECT_EQ(w.router->browser().nextDeadlineNs(), -1);
        }
    }
}

TEST(BrowserPads, WithNoStickSelectAndTheDpadScrollSidewaysToo) {
    for (const bool cursor : {true, false}) {
        Web w;
        if (!cursor) w.cursorKeys();
        w.key(BTN_SELECT, 1);
        w.key(BTN_DPAD_RIGHT, 1);
        w.run(500);
        EXPECT_GT(w.moved("REL_HWHEEL"), 0);
        EXPECT_EQ(w.moved("REL_X"), 0);
        w.key(BTN_DPAD_RIGHT, 0);
        w.key(BTN_DPAD_UP, 1);
        w.run(500);
        EXPECT_GT(w.moved("REL_WHEEL"), 0);
    }
}

TEST(BrowserPads, OnALowMemoryDeviceTheTabsStaySilent) {
    Web w(kNone, /*lowMemory=*/true);
    for (uint16_t c : {BTN_TL, BTN_TR, BTN_Z, BTN_C}) EXPECT_EQ(w.tap(c), Calls{}) << c;
    EXPECT_EQ(w.tap(BTN_EAST), kLeftClick);
    w.key(BTN_TR2, 1);
    w.run(100);
    EXPECT_LT(w.moved("REL_WHEEL"), 0);
}

// Start opens the address bar at the press, unless it is a chosen combo's button: then as it is let go, and in the
// combo not at all (CU-COMBO-DEFAULT-4). So in every layout, and the D-pad goes on with its work beside it.
TEST(BrowserPads, StartOpensTheAddressBarAtThePress) {
    for (const da::Sticks& sticks : {kNone, kLeft, kRight, kTwo}) {
        for (const char* combo : {"", "NONE", "BUTTON_THUMBL+BUTTON_THUMBR", "BUTTON_START+BUTTON_SELECT"}) {
            const bool waits = std::string(combo) == "BUTTON_START+BUTTON_SELECT";
            Web w(sticks);
            w.set(pp::kHotkeyComboKey, combo);
            w.host.calls.clear();
            w.key(BTN_START, 1);
            EXPECT_EQ(w.host.calls, waits ? Calls{} : ctrl("KEY_L")) << combo;
            w.host.calls.clear();
            w.key(BTN_START, 0);
            EXPECT_EQ(w.host.calls, waits ? ctrl("KEY_L") : Calls{}) << combo;
            // With Select: the combo where it is chosen, else the address bar.
            w.key(BTN_SELECT, 1);
            w.host.calls.clear();
            w.key(BTN_START, 1);
            w.key(BTN_START, 0);
            EXPECT_EQ(w.host.has("KEY_L 1"), !waits) << combo;
            w.key(BTN_SELECT, 0);
            EXPECT_TRUE(w.host.nothingHeld()) << combo;
            EXPECT_EQ(w.host.padKeys, 0) << combo;
        }
    }
    Web w;   // the D-pad's pointer goes on as Start opens the bar
    w.set(pp::kHotkeyComboKey, "");
    w.key(BTN_DPAD_RIGHT, 1);
    w.run(200);
    w.key(BTN_START, 1);
    w.still();
    w.run(200);
    EXPECT_GT(w.moved("REL_X"), 10);
}

// The function button + a direction: nothing here either, with the combo Off.
TEST(BrowserPads, TheFunctionButtonAndADirectionDoNothing) {
    Web w;
    w.set(pp::kHotkeyComboKey, "");
    w.fn(1);
    w.host.calls.clear();
    w.still();
    w.key(BTN_DPAD_LEFT, 1);
    w.run(300);
    w.fn(0);
    w.run(300);
    w.key(BTN_DPAD_LEFT, 0);
    EXPECT_EQ(w.moved("REL_X") + w.moved("REL_WHEEL") + w.moved("REL_HWHEEL"), 0);
    EXPECT_TRUE(w.host.calls.empty());
    EXPECT_EQ(w.host.store[pp::kDpadAxisKey], "dpad");
    w.key(BTN_DPAD_LEFT, 1);
    w.run(300);
    EXPECT_LT(w.moved("REL_X"), 0);
}

// The hotkey combo: D-pad Acts As has nothing to do here, and what was held stands still.
TEST(BrowserPads, TheComboAndADirectionDoNothing) {
    Web w;
    w.key(BTN_TR2, 1);
    w.key(BTN_SELECT, 1);
    w.key(BTN_START, 1);
    w.host.calls.clear();
    w.still();
    w.key(BTN_DPAD_LEFT, 1);
    w.run(300);
    w.key(BTN_DPAD_LEFT, 0);
    w.key(BTN_START, 0);
    w.key(BTN_SELECT, 0);
    w.run(300);
    EXPECT_EQ(w.moved("REL_X") + w.moved("REL_WHEEL") + w.moved("REL_HWHEEL"), 0);   // R2 waits for a new pull
    EXPECT_TRUE(w.host.calls.empty());
    EXPECT_EQ(w.host.store[pp::kDpadAxisKey], "dpad");
    EXPECT_EQ(w.host.store[pp::kDpadAxisSaidKey], "");
    w.key(BTN_TR2, 0);
    w.key(BTN_TR2, 1);
    w.run(100);
    EXPECT_LT(w.moved("REL_WHEEL"), 0);
}

// D-pad Acts As kept from before (Reset D-pad After Each Game off): the browser has the real D-pad.
TEST(BrowserPads, AKeptDpadDirectionWaitsForTheBrowser) {
    Web w;
    w.host.store[pp::kDpadAxisResetKey] = "0";
    w.set(pp::kDpadAxisKey, "both");
    w.key(BTN_DPAD_RIGHT, 1);
    w.run(160);
    EXPECT_GT(w.moved("REL_X"), 10);
    EXPECT_EQ(w.moved("REL_HWHEEL"), 0);
    w.key(BTN_DPAD_RIGHT, 0);
    EXPECT_EQ(w.tap(BTN_EAST), kLeftClick);
}

// Nano's menu or keyboard takes the pad: everything is let go, and what is held across does nothing.
TEST(BrowserPads, TheKeyboardTakesThePadAndGivesItBack) {
    Web w;
    w.key(BTN_EAST, 1);
    w.key(BTN_TR2, 1);
    w.key(BTN_DPAD_DOWN, 1);
    ASSERT_TRUE(w.router->tapRequest(7, pp::kTapLeaseOn, ++w.t * kMs));
    EXPECT_FALSE(w.router->browser().active());
    EXPECT_TRUE(w.host.nothingHeld());
    w.still();
    w.run(300);
    ASSERT_TRUE(w.router->tapRequest(7, pp::kTapLeaseOff, ++w.t * kMs));
    ASSERT_TRUE(w.router->browser().active());
    EXPECT_TRUE(w.cursor());
    w.run(300);
    EXPECT_EQ(w.moved("REL_Y") + w.moved("REL_WHEEL"), 0);
    for (uint16_t c : {BTN_EAST, BTN_TR2, BTN_DPAD_DOWN}) w.key(c, 0);
    EXPECT_EQ(w.tap(BTN_EAST), kLeftClick);
}

TEST(BrowserPads, EachBrowserOpensInCursorModeAgain) {
    Web w;
    w.cursorKeys();
    EXPECT_FALSE(w.cursor());
    ASSERT_TRUE(w.router->tapRequest(7, pp::kTapLeaseOn, ++w.t * kMs));
    ASSERT_TRUE(w.router->tapRequest(7, pp::kTapLeaseOff, ++w.t * kMs));
    EXPECT_FALSE(w.cursor());   // the menu changes nothing
    w.open("5353");
    EXPECT_TRUE(w.cursor());
    // With two sticks it stays as it was left.
    Web two(kTwo);
    two.cursorKeys();
    EXPECT_TRUE(two.cursor());
    two.open("5353");
    EXPECT_TRUE(two.cursor());
}

// ---- an external controller, merged into player 1 ----

TEST(BrowserPads, AnExternalControllerHasTheLayoutForTwoSticks) {
    Web w;
    w.plug();
    w.other(EV_KEY, BTN_SOUTH, 1);   // its first press already
    w.other(EV_KEY, BTN_SOUTH, 0);
    EXPECT_EQ(w.host.calls, kEnter);
    EXPECT_FALSE(w.cursor());
    w.host.calls.clear();
    w.other(EV_KEY, BTN_TR2, 1);
    w.other(EV_KEY, BTN_TR2, 0);
    EXPECT_EQ(w.host.calls, kLeftClick);
    w.host.calls.clear();
    w.other(EV_ABS, ABS_HAT0Y, 1);
    w.other(EV_ABS, ABS_HAT0Y, 0);
    EXPECT_EQ(w.host.calls, (Calls{"KEY_DOWN 1", "KEY_DOWN 0"}));
    // The handheld's own again.
    EXPECT_EQ(w.tap(BTN_EAST), kLeftClick);
    EXPECT_TRUE(w.cursor());
    EXPECT_EQ(w.router->browser().padLayout(), bp::Layout::None);
}

TEST(BrowserPads, AnExternalStickPastHalfWayIsAUse) {
    Web w(kLeft);
    w.plug();
    w.other(EV_ABS, ABS_Y, kStickMax / 4);
    EXPECT_EQ(w.router->browser().padLayout(), bp::Layout::Left);   // a stick that rests badly is none
    w.other(EV_ABS, ABS_Y, kStickMax);
    EXPECT_EQ(w.router->browser().padLayout(), bp::Layout::Two);
    w.still();
    w.run(300);
    EXPECT_LT(w.moved("REL_WHEEL"), 0);   // its left stick scrolls
    EXPECT_EQ(w.moved("REL_Y"), 0);
}

TEST(BrowserPads, TheLayoutWaitsWhileSomethingIsHeld) {
    Web w;
    w.plug();
    w.key(BTN_EAST, 1);   // dragging on the handheld
    w.other(EV_KEY, BTN_TL, 1);
    w.other(EV_KEY, BTN_TL, 0);
    EXPECT_EQ(w.router->browser().padLayout(), bp::Layout::None);
    EXPECT_EQ(w.host.down["BTN_LEFT"], 1);
    w.key(BTN_EAST, 0);
    EXPECT_TRUE(w.host.nothingHeld());
    w.other(EV_KEY, BTN_TL, 1);
    EXPECT_EQ(w.router->browser().padLayout(), bp::Layout::Two);
    w.other(EV_KEY, BTN_TL, 0);
}

TEST(BrowserPads, OnADeviceWithTwoSticksBothPadsShareCursorMode) {
    Web w(kTwo);
    w.plug();
    w.cursorKeys();
    ASSERT_TRUE(w.cursor());
    w.other(EV_KEY, BTN_SOUTH, 1);
    w.other(EV_KEY, BTN_SOUTH, 0);
    EXPECT_EQ(w.host.calls, kLeftClick);
}

// ---- the settings of the pad ----

TEST(BrowserPads, DpadToAnalogAndAnalogToDpadWaitWhereAStickIsMissing) {
    Web w(kLeft);
    w.set(pp::kDpadToAnalogKey, "1");
    w.key(BTN_DPAD_DOWN, 1);
    w.run(300);
    EXPECT_LT(w.moved("REL_WHEEL"), 0);
    EXPECT_EQ(w.moved("REL_Y"), 0);
    w.key(BTN_DPAD_DOWN, 0);
    w.set(pp::kDpadToAnalogKey, "0");
    w.set(pp::kAnalogToDpadKey, "1");
    w.run(32);
    w.still();
    w.axis(ABS_Y, kStickMax);
    w.run(160);
    EXPECT_GT(w.moved("REL_Y"), 100);
    EXPECT_EQ(w.moved("REL_WHEEL"), 0);
}

// ---- the hint ----

TEST(BrowserPads, TheHintComesOnceAtTheFirstUse) {
    const struct { da::Sticks sticks; const char* said; } cases[] = {{kNone, "none"}, {kLeft, "left"}, {kRight, "right"}};
    for (const auto& c : cases) {
        Web w(c.sticks);
        EXPECT_EQ(w.host.store[bp::kHintSaidKey], "");   // not as it opens: it may still be starting
        w.key(BTN_DPAD_DOWN, 1);
        w.key(BTN_DPAD_DOWN, 0);
        EXPECT_EQ(w.host.store[bp::kHintSaidKey], c.said);
        EXPECT_EQ(w.host.store[bp::kHintShownKey], "");   // whoever shows it writes that
        // Nobody did: the next browser asks again, with a change the session hears.
        w.open("5353");
        EXPECT_EQ(w.host.store[bp::kHintSaidKey], "");
        w.key(BTN_DPAD_DOWN, 1);
        w.key(BTN_DPAD_DOWN, 0);
        EXPECT_EQ(w.host.store[bp::kHintSaidKey], c.said);
        w.host.store[bp::kHintShownKey] = "1";   // shown
        w.open("5454");
        w.key(BTN_DPAD_DOWN, 1);
        EXPECT_EQ(w.host.store[bp::kHintSaidKey], "");
    }
}

TEST(BrowserPads, NoHintWhenShownBeforeOrForTwoSticksOrBeforeTheBrowserRuns) {
    Web shown;
    shown.host.store[bp::kHintShownKey] = "1";
    shown.key(BTN_EAST, 1);
    EXPECT_EQ(shown.host.store[bp::kHintSaidKey], "");
    Web two(kTwo);
    two.key(BTN_EAST, 1);
    EXPECT_EQ(two.host.store[bp::kHintSaidKey], "");
    EXPECT_EQ(two.host.store[bp::kHintShownKey], "");
    Web external;
    external.plug();
    external.other(EV_KEY, BTN_SOUTH, 1);
    EXPECT_EQ(external.host.store[bp::kHintSaidKey], "");
    external.other(EV_KEY, BTN_SOUTH, 0);
    external.key(BTN_EAST, 1);   // the handheld's own, later
    EXPECT_EQ(external.host.store[bp::kHintSaidKey], "none");
    Web starting;
    starting.host.store[pp::kGamePidKey] = "";
    starting.key(BTN_EAST, 1);
    EXPECT_EQ(starting.host.store[bp::kHintShownKey], "");
    starting.key(BTN_EAST, 0);
    starting.host.store[pp::kGamePidKey] = "42421";
    starting.key(BTN_EAST, 1);
    EXPECT_EQ(starting.host.store[bp::kHintSaidKey], "none");
}
