"""padmerge56 round 6 fixes in gammapad (R2A-1 .. R2A-3).

ManagerBehaviour runs GamepadManager's own functions in round 5's stand-in class (test_padmerge56_fix_r5_native),
with cases of its own. ModeBehaviour builds the real MouseMode.cpp and ScreenMapMode.cpp against a mouse and a
touchscreen that record what they were sent. placeNode's cases are also in gammapad's PadSlots_test.cpp."""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_padmerge56_fix_r5_native as r5
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier
from tests.unit.test_gammapad import AOSP_CXX, PLANNER, STUBS, texts_or_skip, write_all, write_shared

WARN = ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter"]
COMPANIONS = ("bool GamepadManager::considerCompanionPath(", "bool GamepadManager::companionMatches(")

# Fake evdev nodes for considerCompanionPath: fake calls in the namespace, found before the C library's.
FAKE_EVDEV = r'''
struct FakeNode { std::string phys, uniq; uint16_t vendor = 0, product = 0; };
static std::map<std::string, FakeNode> gNodes;
static std::map<int, FakeNode> gOpen;
static int open(const char* path, int) {
    const auto it = gNodes.find(path);
    if (it == gNodes.end()) return -1;
    gOpen[500000] = it->second;
    return 500000;
}
static int close(int fd) { return gOpen.erase(fd) ? 0 : ::close(fd); }
static std::string ioctlString(int fd, unsigned long request) {
    return request == EVIOCGPHYS(256) ? gOpen[fd].phys : gOpen[fd].uniq;
}
static int ioctl(int fd, unsigned long request, void* out) {
    const auto it = gOpen.find(fd);
    if (it == gOpen.end() || request != EVIOCGID) return -1;
    auto* id = static_cast<struct input_id*>(out);
    id->vendor = it->second.vendor;
    id->product = it->second.product;
    return 0;
}
static constexpr size_t BITS_PER_LONG = sizeof(long) * 8;
static bool test_bit(int bit, const unsigned long* array) {
    return (array[bit / BITS_PER_LONG] >> (bit % BITS_PER_LONG)) & 1;
}

class GamepadManager {'''

CASES = r'''
static PhysicalDevice serial(const std::string& path, const std::string& name, const std::string& phys,
                             int interface = 0, int bus = BUS_USB) {
    PhysicalDevice d = pad(path, name, phys, bus == BUS_USB ? interface : -1);
    d.uniq = "000000000001";
    d.bus = bus;
    return d;
}

static void sameSerial() {   // R2A-2
    for (bool merge : {true, false}) {   // two pads, of one model or two, on two ports
        for (const char* other : {"X", "Y"}) {
            GamepadManager m(merge);
            m.plugged = {builtIn(), serial("x", "X", "usb-1/input0"), serial("y", other, "usb-2/input0")};
            m.boot();
            const int first = merge ? 1 : 2;
            EXPECT(m.mMembers.size() == 3);
            EXPECT(m.player("x") == first && m.player("y") == first + 1);
            EXPECT(m.of("x").key == "000000000001");
            m.assign("y", 7);   // each has a number of its own, kept when it comes back
            EXPECT(m.player("x") == first && m.player("y") == 7);
            m.releaseDevice(m.fdOf("y"));
            m.grab(m.plugged[2]);
            EXPECT(m.player("x") == first && m.player("y") == 7 && m.manual("y"));
        }
    }
    {   // Two pads of one adapter with a serial.
        GamepadManager m(false);
        m.plugged = {builtIn(), serial("a", "A", "usb-1/input0", 0), serial("b", "A", "usb-1/input1", 1)};
        m.boot();
        EXPECT(m.player("a") == 2 && m.player("b") == 3 && m.of("b").key == "000000000001:if1");
    }
    {   // One pad on its cable and on Bluetooth, whichever is first: one player, and one key wherever it is (a
        // DualSense's pad is on interface 3), so it comes back to its number on the other bus.
        for (bool cableFirst : {true, false}) {
            GamepadManager m(false);
            const PhysicalDevice usb = serial("u", "D", "usb-1/input3", 3);
            const PhysicalDevice bt = serial("t", "D", "00:11", 0, BUS_BLUETOOTH);
            m.plugged = {builtIn(), cableFirst ? usb : bt};
            m.boot();
            m.assign(cableFirst ? "u" : "t", 6);
            m.grab(cableFirst ? bt : usb);
            EXPECT(&m.of("u") == &m.of("t") && m.player("u") == 6);
            m.releaseDevice(m.fdOf("u"));
            m.releaseDevice(m.fdOf("t"));
            m.grab(cableFirst ? bt : usb);
            EXPECT(m.player(cableFirst ? "t" : "u") == 6);
        }
    }
    {   // A pad that re-enumerates joins its own member, the other pad's is not touched.
        GamepadManager m(false);
        m.plugged = {builtIn(), serial("x", "X", "usb-1/input0"), serial("y", "X", "usb-2/input0")};
        m.boot();
        const int old = m.fdOf("y");
        GamepadManager::dead.insert(old);
        m.grab(serial("y2", "X", "usb-2/input0"));
        EXPECT(&m.of("y2") == &m.of("y") && m.player("y2") == 3 && m.player("x") == 2);
        m.releaseDevice(old);
        EXPECT(m.player("y2") == 3 && m.mMembers.size() == 3);
        GamepadManager::dead.clear();
    }
    {   // A key-only node goes to the pad on its own USB device.
        GamepadManager m(false);
        PhysicalDevice keys = serial("k", "X", "usb-2/input1", 1);
        keys.pad = false; keys.discoveredAxes = {};
        m.plugged = {builtIn(), serial("x", "X", "usb-1/input0"), serial("y", "X", "usb-2/input0"), keys};
        m.boot();
        EXPECT(&m.of("k") == &m.of("y") && m.mMembers.size() == 3);
    }
}

static void companionOfItsPad() {   // R2A-2: the Consumer Control node on another interface of the second pad
    using gammapad::gNodes;
    GamepadManager m(false);
    m.plugged = {builtIn(), serial("x", "X", "usb-1/input0"), serial("y", "X", "usb-2/input0")};
    m.boot();
    gNodes["cc2"] = {"usb-2/input1", "000000000001", 0x045e, 0x0719};
    gNodes["cc1"] = {"usb-1/input1", "000000000001", 0x045e, 0x0719};
    gNodes["same"] = {"usb-2/input0", "000000000001", 0x045e, 0x0719};
    gNodes["bt"] = {"00:11", "000000000001", 0x045e, 0x0719};
    gNodes["keyboard"] = {"usb-3/input0", "", 0x1234, 0x0001};
    EXPECT(m.considerCompanionPath("cc2") && m.of("y").companions.size() == 1 && m.of("x").companions.empty());
    EXPECT(m.considerCompanionPath("cc1") && m.of("x").companions.size() == 1);
    EXPECT(m.considerCompanionPath("same") && m.of("y").companions.size() == 2);
    EXPECT(m.considerCompanionPath("bt") && m.of("x").companions.size() == 2);
    EXPECT(!m.considerCompanionPath("cc2") && !m.considerCompanionPath("keyboard"));
}

static void lostNode() {   // R2A-3
    prop("sys.gammaos.gamepad.fg_pkg", "some.game");   // players 2 to 16 reach a game, not a menu
    for (bool merge : {false, true}) {
        GamepadManager m(merge);
        m.plugged = {builtIn(), pad("old", "X", "usb-1/input0")};
        m.boot();
        const int slot = merge ? 1 : 2;
        EXPECT(m.player("old") == slot);
        m.press("old", BTN_A);
        m.send("old", EV_ABS, ABS_X, 20000);
        m.press("b", BTN_B);
        const int old = m.fdOf("old");
        GamepadManager::dead.insert(old);
        m.grab(pad("new", "X", "usb-1/input0"));
        EXPECT(&m.of("new") == &m.of("old"));
        const int resets = m.of("new").source->resets;
        EXPECT(m.mPads[slot]->down.count(BTN_A) == 1);
        m.releaseDevice(old);
        EXPECT(m.player("new") == slot);
        EXPECT(m.mPads[slot]->down.count(BTN_A) == 0 && m.mPads[slot]->axes[ABS_X] == 0);
        EXPECT(m.of("new").source->resets == resets + 1);
        EXPECT(m.mPads[1]->down.count(BTN_B) == 1);   // the built-in controls' own hold stays
        m.press("new", BTN_A);
        EXPECT(m.mPads[slot]->down.count(BTN_A) == 1);
        GamepadManager::dead.clear();
    }
    {   // A key-only node of the pad goes: what the pad holds stays held.
        GamepadManager m(false);
        PhysicalDevice keys = pad("k", "X", "usb-1/input0", 1);
        keys.pad = false; keys.discoveredAxes = {};
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0"), keys};
        m.boot();
        EXPECT(&m.of("k") == &m.of("x"));
        m.press("x", BTN_A);
        m.releaseDevice(m.fdOf("k"));
        EXPECT(m.mPads[2]->down.count(BTN_A) == 1);
    }
    {   // A waiting controller has no slot to let go of.
        GamepadManager m(false);
        m.plugged = {builtIn()};
        for (int i = 0; i < 16; ++i) {
            const std::string n = std::to_string(i + 10);
            m.plugged.push_back(pad(n, "P", "usb-" + n + "/input0"));
        }
        m.boot();
        EXPECT(m.player("25") == 0);
        const int old = m.fdOf("25");
        GamepadManager::dead.insert(old);
        m.grab(pad("new", "P", "usb-25/input0"));
        EXPECT(&m.of("new") == &m.of("25"));
        m.releaseDevice(old);
        EXPECT(m.player("new") == 0);
        GamepadManager::dead.clear();
    }
}

static void modesForget() {   // R2A-1: every way out of player 1 reaches the mouse and the screen mapper
    for (int how = 0; how < 4; ++how) {
        GamepadManager m(how != 3);
        m.mMouseMode = std::make_unique<gammapad::Mode>();
        m.mScreenMapMode = std::make_unique<gammapad::Mode>();
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        if (how == 0) m.applyPlanChanges(m.mPlan.setMerge(false));
        if (how == 1) m.assign("x", 2);
        if (how >= 2) m.releaseDevice(m.fdOf("x"));
        const int lost = how == 3 ? 0 : 1;   // 3: it was player 2, whose input the modes never had
        EXPECT(m.mMouseMode->lost == lost && m.mScreenMapMode->lost == lost);
    }
}

int main() {
    sameSerial();
    companionOfItsPad();
    lostNode();
    modesForget();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''

RECORDERS = {
    "VirtualMouse.h": r'''#pragma once
#include <linux/input.h>
#include <set>
namespace gammapad {
struct VirtualMouse {
    static inline std::set<int> down;
    static inline int moves = 0, scrolls = 0;
    bool create() { return true; }
    bool isValid() const { return true; }
    void move(int, int) { ++moves; }
    void scroll(int, int) { ++scrolls; }
    void buttonDown(int b) { down.insert(b); }
    void buttonUp(int b) { down.erase(b); }
};
}
''',
    "VirtualTouchscreen.h": r'''#pragma once
#include <linux/input.h>
#include <set>
namespace gammapad {
struct VirtualTouchscreen {
    static constexpr int MAX_SLOTS = 16;
    static inline std::set<int> down;
    bool create(int, int) { return true; }
    bool isValid() const { return true; }
    void touchDown(int, int) { down.insert(0); }
    void touchMove(int, int) {}
    void touchUp() { down.erase(0); }
    bool isTouching() const { return down.count(0) != 0; }
    void touchDown(int slot, int, int) { down.insert(slot); }
    void touchMove(int, int, int) {}
    void touchUp(int slot) { down.erase(slot); }
    bool isSlotTouching(int slot) const { return down.count(slot) != 0; }
};
}
''',
}

MODES = r'''
#include <android-base/properties.h>
#include <unistd.h>
#include <cstdio>
#include "MouseMode.h"
#include "ScreenMapMode.h"
using namespace gammapad;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
static void prop(const char* name, const char* value) { android::base::SetProperty(name, value); }
template <typename M> static bool send(M& m, int type, int code, int value) {
    struct input_event ev = {};
    ev.type = type; ev.code = code; ev.value = value;
    return m.processEvent(ev);
}
template <typename M> static void tick(M& m) { usleep(25000); m.tick(); }   // the 16 ms timer has fired

static void mouse() {
    MouseMode m;
    m.init();
    m.loadConfig();
    prop("sys.gammaos.gamepad.mouse_active", "1");
    EXPECT(m.checkExternalToggle() && m.isActive());
    // Held: B (Back), Y (right click), A (a touch), X (boost), both sticks and the D-pad.
    for (int code : {BTN_B, BTN_Y, BTN_A, BTN_X}) send(m, EV_KEY, code, 1);
    for (int code : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) send(m, EV_ABS, code, 32767);
    send(m, EV_ABS, ABS_HAT0X, 1);
    send(m, EV_ABS, ABS_HAT0Y, 1);
    for (int i = 0; i < 4; ++i) tick(m);
    EXPECT(VirtualMouse::down.size() == 2 && VirtualTouchscreen::down.count(0) && VirtualMouse::moves > 0 &&
           VirtualMouse::scrolls > 0);
    m.inputLost();
    EXPECT(VirtualMouse::down.empty() && VirtualTouchscreen::down.empty());
    const int moves = VirtualMouse::moves, scrolls = VirtualMouse::scrolls;
    for (int i = 0; i < 4; ++i) tick(m);
    EXPECT(VirtualMouse::moves == moves && VirtualMouse::scrolls == scrolls);
    EXPECT(m.isActive());   // the mode itself stays on, for the built-in controls
    send(m, EV_ABS, ABS_X, 32767);
    tick(m);
    EXPECT(VirtualMouse::moves == moves + 1);
    prop("sys.gammaos.gamepad.mouse_active", "0");
    EXPECT(m.checkExternalToggle() && !m.isActive());
}

static void halfHeldCombo() {
    prop("persist.gammaos.gamepad.mouse_hold_ms", "30");
    MouseMode m;
    m.init();
    m.loadConfig();
    send(m, EV_KEY, BTN_SELECT, 1);
    send(m, EV_KEY, BTN_TR, 1);
    m.inputLost();
    usleep(50000);
    EXPECT(!m.checkComboTimeout() && !m.isActive());
    send(m, EV_KEY, BTN_TR, 1);   // one button of the next press is no combo with the Select that is gone
    usleep(50000);
    EXPECT(!m.checkComboTimeout() && !m.isActive());
    send(m, EV_KEY, BTN_SELECT, 1);   // the combo still works
    usleep(50000);
    EXPECT(m.checkComboTimeout() && m.isActive());
    prop("sys.gammaos.gamepad.mouse_active", "0");
    m.checkExternalToggle();
}

static void startWithTheCombo() {   // Start + Select + R1 is Save State's, and with L1 the emulator's menu
    MouseMode m;
    m.init();
    m.loadConfig();   // 30 ms, as above
    auto held = [&m] {
        usleep(50000);
        return m.checkComboTimeout();
    };
    for (int code : {BTN_START, BTN_SELECT, BTN_TR}) send(m, EV_KEY, code, 1);
    EXPECT(!held());
    send(m, EV_KEY, BTN_START, 0);   // letting Start go is no press of the two
    EXPECT(!held() && !m.isActive());
    send(m, EV_KEY, BTN_TR, 0);
    send(m, EV_KEY, BTN_TR, 1);
    send(m, EV_KEY, BTN_START, 1);   // Start last
    EXPECT(!held());
    m.inputLost();   // and a Start whose pad went counts no more
    send(m, EV_KEY, BTN_SELECT, 1);
    send(m, EV_KEY, BTN_TR, 1);
    EXPECT(held() && m.isActive());
    send(m, EV_KEY, BTN_A, 1);   // once per hold
    EXPECT(!held() && m.isActive());
    prop("sys.gammaos.gamepad.mouse_active", "0");
    m.checkExternalToggle();
}

static void screenMap() {
    ScreenMapMode m;
    m.init();
    m.loadConfig();
    m.checkForegroundApp("game");
    EXPECT(m.hasConfig());
    prop("sys.gammaos.screenmap.active", "1");
    EXPECT(m.checkExternalToggle() && m.isActive());
    EXPECT(send(m, EV_KEY, BTN_A, 1) && send(m, EV_ABS, ABS_GAS, 32767));
    EXPECT(send(m, EV_ABS, ABS_X, 32767) && send(m, EV_ABS, ABS_RY, 32767) && send(m, EV_ABS, ABS_HAT0X, 1));
    tick(m);
    EXPECT(VirtualTouchscreen::down.size() == 5);
    m.inputLost();
    EXPECT(VirtualTouchscreen::down.empty());
    tick(m);
    EXPECT(VirtualTouchscreen::down.empty() && m.isActive());
    send(m, EV_KEY, BTN_A, 1);
    EXPECT(VirtualTouchscreen::down.size() == 1);
}

int main() {
    prop("persist.gammaos.gamepad.screen_w", "720");
    prop("persist.gammaos.gamepad.screen_h", "720");
    { MouseMode off; ScreenMapMode none; off.inputLost(); none.inputLost(); }   // neither was ever on
    mouse();
    halfHeldCombo();
    startWithTheCombo();
    screenMap();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


def manager_harness(manager):
    """Round 5's stand-in class with the companion lookup added, and this round's cases."""
    text = r5.HARNESS[:r5.HARNESS.index("static void normalAndroid() {")] + CASES
    for old, new in (("class GamepadManager {", FAKE_EVDEV.lstrip("\n")),
                     ("struct Companion { int fd = -1; };", "struct Companion { int fd = -1; std::string path; };"),
                     ("    void unregisterMemberNode(int fd);\n",
                      "    void unregisterMemberNode(int fd);\n"
                      "    bool considerCompanionPath(const std::string& path);\n"
                      "    bool companionMatches(const SlotMember& member, uint16_t vid, uint16_t pid,\n"
                      "                          const std::string& uniq, const std::string& phys) const;\n")):
        assert text.count(old) == 1, old
        text = text.replace(old, new)
    cut = "".join(dual.function(manager, signature) + "\n}\n" for signature in r5.CUT + COMPANIONS)
    return text.replace("@CUT@", cut)


class HostCase(util.TestCase):
    def run_program(self, files, sources, extra=()):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-r6-native-")
        try:
            write_all(work, list(files), [text.replace("@WORK@", work) for text in files.values()])
            write_shared(work)
            exe = os.path.join(work, "t")
            self.assertOk(util.run([gxx] + AOSP_CXX + WARN + list(extra) + ["-I", STUBS, "-I", work] +
                                   [os.path.join(work, s) for s in sources] + ["-o", exe], timeout=300))
            proc = util.run([exe])
            self.assertNotIn("FAILED", proc.stdout)
            self.assertOk(proc)
            self.assertIn("done, 0 failed", proc.stdout)
        finally:
            util.rmtree(work)


@slow_tier
class ManagerBehaviour(HostCase):
    def test_the_managers_own_functions(self):
        texts = texts_or_skip(self, r5.FILES)
        files = dict(zip(r5.FILES[1:], texts[1:]))
        files["NanoPadMerge.h"] = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
        files["harness.cpp"] = manager_harness(texts[0])
        self.run_program(files, ["harness.cpp"], ["-Wno-unused-function"])   # round 5's helpers

    def test_the_grab_reads_the_interface_of_a_usb_pad_with_a_serial(self):
        """What the harness cannot run: grabDevice opens a real node."""
        manager = texts_or_skip(self, ("GamepadManager.cpp",))[0]
        grab = dual.function(manager, "bool GamepadManager::grabDevice(const std::string& path) {")
        self.assertIn("if (!dev.slotBuiltIn && (dev.uniq.empty() || dev.bus == BUS_USB)) {\n        dev.usbInterface",
                      grab)


@slow_tier
class ModeBehaviour(HostCase):
    def test_a_lost_pad_leaves_nothing_down_in_the_modes(self):
        rels = ("MouseMode.h", "MouseMode.cpp", "ScreenMapMode.h", "ScreenMapMode.cpp", "TriggerThreshold.h")
        files = dict(zip(rels, texts_or_skip(self, rels)))
        folder = '"/data/misc/gammapad/screenmap"'
        self.assertEqual(files["ScreenMapMode.cpp"].count(folder), 1)
        files["ScreenMapMode.cpp"] = files["ScreenMapMode.cpp"].replace(folder, '"@WORK@"')
        files["game.conf"] = ("button 100 100 40 304\nbutton 200 100 40 313\nstick_left 100 400 80 0\n"
                              "stick_right 600 400 80 0\ndpad 300 300 60 0\n")
        files.update(RECORDERS)
        files["modes.cpp"] = MODES
        # The device's logging.h brings strerror; ScreenMapMode's tick drains its timer without looking at the count.
        self.run_program(files, ["modes.cpp", "MouseMode.cpp", "ScreenMapMode.cpp"],
                         ["-Wno-unused-result", "-include", "cstring"])
