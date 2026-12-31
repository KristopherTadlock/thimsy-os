"""gammapad's browser layouts for a device whose own pad lacks a stick (docs/linux/DECISIONS.md CU-BROWSER-PADS).

The real BrowserMode.cpp of the patch runs on the host with stand-ins for the virtual devices that record, for every layout and
in cursor mode and without; its rules are Nano's NanoBrowserPad.h, which thimsy-padd's own tests
(linux/src/thimsy-padd/tests/browser_pads_test.cpp) hold for Linux. GamepadManager's three calls are held as text:
handleInputEvent and the sessions need real devices."""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_gammapad import AOSP_CXX, GP, STUBS, texts_or_skip, write_all, write_shared

FILES = ("BrowserMode.h", "BrowserMode.cpp", "TriggerGate.h", "TriggerThreshold.h")   # new files of the patch: no AOSP base needed
DEVICES = {
    "VirtualKeyboard.h": """#pragma once
#include <set>
namespace gammapad {
struct VirtualKeyboard {
    bool create(const std::set<int>&, const char*, int) { return true; }
    bool emitKey(int code, bool down);
};
}
""",
    "VirtualMouse.h": """#pragma once
namespace gammapad {
struct VirtualMouse {
    bool create() { return true; }
    void move(int x, int y);
    void buttonDown(int code);
    void buttonUp(int code);
    void scroll(int vertical, int horizontal);
};
}
""",
}

HARNESS = r'''
#include "BrowserMode.h"
#include <poll.h>
#include <cstdio>
#include <map>
#include <set>

static std::string gOut;        // keys and clicks, "ENTER+ ENTER-"
static std::map<int, int> gDown;
static int gX, gY, gWheel, gSide;
static void out(int code, bool down) {
    static const std::map<int, const char*> names = {
        {KEY_LEFTCTRL, "C"}, {KEY_LEFTSHIFT, "S"}, {KEY_TAB, "TAB"}, {KEY_W, "W"}, {KEY_T, "T"}, {KEY_L, "L"},
        {KEY_D, "D"}, {KEY_B, "B"}, {KEY_R, "R"}, {KEY_ENTER, "ENTER"}, {KEY_UP, "UP"}, {KEY_DOWN, "DOWN"},
        {KEY_LEFT, "LEFT"}, {KEY_RIGHT, "RIGHT"}, {KEY_BACK, "BACK"}, {BTN_LEFT, "CLICK"}, {BTN_RIGHT, "MENU"}};
    gDown[code] = down;
    if (down) gOut += (gOut.empty() ? "" : " ") + std::string(names.at(code));
}
namespace gammapad {
bool VirtualKeyboard::emitKey(int code, bool down) { out(code, down); return true; }
void VirtualMouse::move(int x, int y) { gX += x; gY += y; }
void VirtualMouse::buttonDown(int code) { out(code, true); }
void VirtualMouse::buttonUp(int code) { out(code, false); }
void VirtualMouse::scroll(int v, int h) { gWheel += v; gSide += h; }
}  // namespace gammapad

namespace bp = android::browserpad;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s (%s)\n", __LINE__, #c, gOut.c_str()); } } while (0)

struct Web {
    gammapad::BrowserMode m;
    std::string toast;
    // The hotkey combo is Off unless the user has chosen one: the cases that need one take Start + Select.
    explicit Web(bp::Layout own, const char* combo = "BUTTON_START+BUTTON_SELECT") {
        android::base::SetProperty("persist.gammaos.hotkeys.combo", combo);
        android::base::SetProperty(bp::kHintShownKey, "");
        android::base::SetProperty(bp::kHintSaidKey, "");
        android::base::SetProperty("sys.gammaos.gamepad.fg_pkg", "com.brave.browser");
        m.setToastCallback([this](const std::string& s) { toast = s; });
        EXPECT(m.init() >= 0);
        m.setOwnLayout(own);
        m.opened();
        m.update(true);
        EXPECT(m.isActive() && m.layout() == own);
        clear();
        gDown.clear();
    }
    void clear() { gOut.clear(); gX = gY = gWheel = gSide = 0; }
    void send(int type, int code, int value, bool builtIn = true) {
        struct input_event ev = {};
        ev.type = type; ev.code = code; ev.value = value;
        m.use(builtIn, ev, true);
        m.processEvent(ev);
    }
    void key(int code, int value, bool builtIn = true) { send(EV_KEY, code, value, builtIn); }
    std::string tap(int code, bool builtIn = true) {
        gOut.clear();
        key(code, 1, builtIn);
        key(code, 0, builtIn);
        for (const auto& d : gDown) EXPECT(!d.second);
        return gOut;
    }
    void run(int ms) {
        for (int t = 0; t < ms; t += 16) {
            struct pollfd p = {m.timerFd(), POLLIN, 0};
            poll(&p, 1, 100);
            m.tick();
        }
    }
    void cursorKeys(bool builtIn = true) { key(BTN_SELECT, 1, builtIn); key(BTN_A, 1, builtIn); key(BTN_A, 0, builtIn); key(BTN_SELECT, 0, builtIn); }
};

static const bp::Layout kLacks[] = {bp::Layout::None, bp::Layout::Left, bp::Layout::Right};

int main() {
    for (bp::Layout l : kLacks) {   // the buttons of every layout, in cursor mode and without
        for (bool cursor : {true, false}) {
            Web w(l);
            EXPECT(w.m.cursorMode());
            if (!cursor) { w.cursorKeys(); EXPECT(w.toast == "Cursor mode OFF"); }
            EXPECT(w.m.cursorMode() == cursor);
            EXPECT(w.tap(BTN_A) == (cursor ? "CLICK" : "ENTER"));
            EXPECT(w.tap(BTN_B) == "BACK");
            EXPECT(w.tap(BTN_X) == (cursor ? "MENU" : "C R"));
            EXPECT(w.tap(BTN_Y) == "C D");
            EXPECT(w.tap(BTN_TL) == "C S TAB");
            EXPECT(w.tap(BTN_TR) == "C TAB");
            EXPECT(w.tap(BTN_THUMBL) == "C W");
            EXPECT(w.tap(BTN_THUMBR) == "C T");
            EXPECT(w.tap(BTN_START) == "C L");
            EXPECT(w.tap(BTN_SELECT) == "C S B");
            EXPECT(w.tap(BTN_TR2) == (l == bp::Layout::None ? "" : "CLICK"));
            EXPECT(w.tap(BTN_TL2) == (l == bp::Layout::None ? "" : "MENU"));
            w.key(BTN_SELECT, 1);
            EXPECT(w.tap(BTN_TL) == "C W");
            EXPECT(w.tap(BTN_TR) == "C T");
            EXPECT(w.tap(BTN_X) == "C R");
            gOut.clear();
            w.key(BTN_SELECT, 0);
            EXPECT(gOut.empty());   // Select was used: no bookmarks page
        }
    }
    // Start opens the address bar at the press, unless it is a chosen combo's button: then as it is let go, and in the
    // combo not at all.
    for (bp::Layout l : {bp::Layout::None, bp::Layout::Left, bp::Layout::Right, bp::Layout::Two}) {
        for (const char* combo : {"", "NONE", "BUTTON_THUMBL+BUTTON_THUMBR", "BUTTON_START+BUTTON_SELECT"}) {
            const bool waits = std::string(combo) == "BUTTON_START+BUTTON_SELECT";
            Web w(l, combo);
            w.key(BTN_START, 1);
            EXPECT(gOut == (waits ? "" : "C L"));
            w.clear();
            w.key(BTN_START, 0);
            EXPECT(gOut == (waits ? "C L" : ""));
            w.key(BTN_SELECT, 1);
            w.clear();
            w.key(BTN_START, 1);
            w.key(BTN_START, 0);
            EXPECT(gOut == (waits ? "" : "C L"));
            w.key(BTN_SELECT, 0);
            for (const auto& d : gDown) EXPECT(!d.second);
        }
    }
    {   // no stick: the D-pad is the pointer from the start, and L2/R2 scroll while held
        Web w(bp::Layout::None);
        w.send(EV_ABS, ABS_HAT0X, 1);
        w.run(16);
        EXPECT(gX == 2);
        w.run(300);
        EXPECT(gX > 40 && gY == 0 && gOut.empty());
        w.send(EV_ABS, ABS_HAT0Y, 1);
        w.run(32);   // no slower for the turn
        EXPECT(gY > 4);
        w.send(EV_ABS, ABS_HAT0X, 0);
        w.send(EV_ABS, ABS_HAT0Y, 0);
        w.clear();
        w.send(EV_ABS, ABS_GAS, 32767);   // R2, as an axis: one step at once
        w.run(32);
        EXPECT(gWheel == -1);
        w.run(400);
        EXPECT(gWheel < -4 && gOut.empty());
        w.send(EV_ABS, ABS_BRAKE, 32767);
        w.run(32);
        w.clear();
        w.run(100);
        EXPECT(gWheel == 0);   // both: still
        w.send(EV_ABS, ABS_GAS, 0);
        w.run(100);
        EXPECT(gWheel > 0);
        w.send(EV_ABS, ABS_BRAKE, 0);
        w.key(BTN_SELECT, 1);
        w.clear();
        w.send(EV_ABS, ABS_HAT0X, 1);
        w.run(100);
        EXPECT(gSide != 0 && gX == 0);
        w.send(EV_ABS, ABS_HAT0X, 0);
        w.key(BTN_SELECT, 0);
        EXPECT(gOut.empty());
        w.cursorKeys();
        w.send(EV_ABS, ABS_HAT0Y, 1);
        EXPECT(gOut == "DOWN");
    }
    {   // a held D-pad that turns from the wheel to the pointer starts slowly: Select let go first, and the combo over
        Web w(bp::Layout::None);
        w.key(BTN_SELECT, 1);
        w.send(EV_ABS, ABS_HAT0X, 1);
        w.run(1200);
        w.key(BTN_SELECT, 0);
        w.clear();
        w.run(32);
        EXPECT(gX > 0 && gX <= 6);
        w.run(1200);
        w.key(BTN_SELECT, 1);
        w.key(BTN_START, 1);
        w.run(1200);
        w.key(BTN_START, 0);
        w.key(BTN_SELECT, 0);
        w.clear();
        w.run(32);
        EXPECT(gX > 0 && gX <= 6);
        Web two(bp::Layout::Two);   // two sticks: as before
        two.cursorKeys();
        two.key(BTN_SELECT, 1);
        two.send(EV_ABS, ABS_HAT0X, 1);
        two.run(1200);
        two.key(BTN_SELECT, 0);
        two.clear();
        two.run(48);
        EXPECT(gX > 12);
    }
    {   // a drag, and the hotkey combo in the middle of it
        Web w(bp::Layout::None);
        w.key(BTN_A, 1);
        w.key(BTN_DPAD_DOWN, 1);
        w.run(100);
        EXPECT(gY > 5 && gDown[BTN_LEFT]);
        w.key(BTN_SELECT, 1);
        w.key(BTN_START, 1);
        EXPECT(!gDown[BTN_LEFT]);
        w.clear();
        w.run(100);
        EXPECT(gY == 0 && gWheel == 0);
    }
    for (bp::Layout l : {bp::Layout::Left, bp::Layout::Right}) {   // one stick: it points, the D-pad scrolls
        Web w(l);
        w.send(EV_ABS, l == bp::Layout::Left ? ABS_X : ABS_Z, 32767);
        w.run(100);
        EXPECT(gX > 60 && gSide == 0);
        w.send(EV_ABS, l == bp::Layout::Left ? ABS_X : ABS_Z, 0);
        w.clear();
        w.send(EV_ABS, ABS_HAT0Y, 1);
        w.run(100);
        EXPECT(gWheel < 0 && gY == 0 && gOut.empty());
        w.send(EV_ABS, ABS_HAT0Y, 0);
        w.key(BTN_SELECT, 1);
        w.send(EV_ABS, ABS_HAT0Y, -1);
        EXPECT(gOut == "UP");
        w.send(EV_ABS, ABS_HAT0Y, 0);
        w.key(BTN_SELECT, 0);
        EXPECT(gOut == "UP");   // Select was used
    }
    {   // two sticks: as before
        Web w(bp::Layout::Two);
        EXPECT(!w.m.cursorMode());
        EXPECT(w.tap(BTN_A) == "ENTER" && w.tap(BTN_TR2) == "CLICK" && w.tap(BTN_DPAD_LEFT) == "LEFT");
        w.send(EV_ABS, ABS_Y, 32767);
        w.run(100);
        EXPECT(gWheel < 0 && gY == 0);
        w.send(EV_ABS, ABS_Y, 0);
        w.cursorKeys();
        EXPECT(w.toast == "Cursor mode ON" && w.tap(BTN_X) == "MENU");
        w.key(BTN_SELECT, 1);
        EXPECT(w.tap(BTN_X) == "MENU");   // X itself, Select or not
        w.key(BTN_SELECT, 0);
        w.m.opened();
        EXPECT(w.m.cursorMode());   // stays as it was left
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "").empty());
    }
    {   // player 1's external controller: the layout for two sticks at its first press, once nothing is held
        Web w(bp::Layout::None);
        EXPECT(w.tap(BTN_A, false) == "ENTER" && w.m.layout() == bp::Layout::Two);
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "").empty());   // not the built-in pad's first use
        w.send(EV_ABS, ABS_X, 5000, true);
        EXPECT(w.m.layout() == bp::Layout::Two);
        EXPECT(w.tap(BTN_A) == "CLICK" && w.m.layout() == bp::Layout::None);
        w.key(BTN_A, 1);
        w.key(BTN_TR, 1, false);
        w.key(BTN_TR, 0, false);
        EXPECT(w.m.layout() == bp::Layout::None && gDown[BTN_LEFT]);
        w.key(BTN_A, 0);
        w.send(EV_ABS, ABS_GAS, 32767, false);
        EXPECT(w.m.layout() == bp::Layout::Two && gDown[BTN_LEFT]);
        w.send(EV_ABS, ABS_GAS, 0, false);
    }
    {   // cursor mode is on again in the next session, and stays off under Nano's menu
        Web w(bp::Layout::None);
        w.cursorKeys();
        android::base::SetProperty("sys.gammaos.nano.show_overlay", "1");
        w.m.update(true);
        EXPECT(!w.m.isActive());
        android::base::SetProperty("sys.gammaos.nano.show_overlay", "0");
        w.m.update(true);
        EXPECT(w.m.isActive() && !w.m.cursorMode());
        w.m.opened();
        EXPECT(w.m.cursorMode());
    }
    {   // the hint: at the built-in pad's first use, with Nano there, in each browser until Nano has shown it
        Web w(bp::Layout::Left);
        struct input_event ev = {};
        ev.type = EV_KEY; ev.code = BTN_B; ev.value = 1;
        w.m.use(true, ev, false);
        EXPECT(android::base::GetProperty(bp::kHintShownKey, "").empty());
        w.tap(BTN_B);
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "") == "left");
        EXPECT(android::base::GetProperty(bp::kHintShownKey, "").empty());   // Nano writes that
        w.m.opened();
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "").empty());   // the next one is a change
        w.tap(BTN_B);
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "") == "left");
        android::base::SetProperty(bp::kHintShownKey, "1");
        w.m.opened();
        w.tap(BTN_B);
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "").empty());
        gammapad::BrowserMode again;   // after a restart of the daemon
        android::base::SetProperty(bp::kHintSaidKey, "");
        again.setOwnLayout(bp::Layout::Left);
        EXPECT(again.init() >= 0);
        again.update(true);
        again.use(true, ev, true);
        EXPECT(android::base::GetProperty(bp::kHintSaidKey, "").empty());
    }
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


class BrowserPads(util.TestCase):
    def test_every_layout(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        texts = texts_or_skip(self, FILES)
        work = tempfile.mkdtemp(prefix="thimsy-browserpads-")
        try:
            write_all(work, FILES, texts)
            write_shared(work)
            write_all(work, list(DEVICES), DEVICES.values())
            write_all(work, ["harness.cpp"], [HARNESS])
            exe = os.path.join(work, "harness")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-I", STUBS, "-I", work, os.path.join(work, "harness.cpp"),
                                    os.path.join(work, "BrowserMode.cpp"), "-o", exe], timeout=300))
            proc = util.run([exe])
            self.assertNotIn("FAILED", proc.stdout)
            self.assertOk(proc)
        finally:
            util.rmtree(work)

    def test_the_manager_calls_it(self):
        """What the host harness cannot run: which pad an event is from, the device's sticks, a new session."""
        section = arrangement.section(util.thimsy_patch(text=True), f"{GP}/GamepadManager.cpp")
        manager = "\n".join(line[1:] for line in section.split("\n") if line[:1] == "+")   # what the patch adds
        self.assertIn("mBrowserMode->use(member.builtIn, ev, propBool(mMinimalBootProp.Get(), false));", manager)
        update = dual.function(manager, "void GamepadManager::updateBrowserMode() {")
        self.assertIn("mBrowserMode->setOwnLayout(android::browserpad::layoutOf(mSticks));", update)
        self.assertLess(update.index("setOwnLayout"), update.index("mBrowserMode->update("))
        session = dual.function(manager, "void GamepadManager::startSlotSession(")
        self.assertIn("mBrowserMode->opened();", session)


if __name__ == "__main__":
    import unittest
    unittest.main()
