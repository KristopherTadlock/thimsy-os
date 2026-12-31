"""padmerge56 second-review fixes, gammapad cluster (R2G-1 .. R2G-4).

The behaviour runs on the host: the real BrowserMode.cpp and PadSlots.h, with GamepadManager's own
slotWrite, writeSlot1Direct, the two drains, slot1ButtonSet and collectBuiltInKeys cut out of
GamepadManager.cpp and compiled into a stand-in class whose pad records which buttons are down.
What cannot run (registerMemberNode and publishSlots need real devices) is held by wiring checks."""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit.test_gammapad import AOSP_CXX, GP, STUBS, texts_or_skip, write_all, write_shared
from tests.unit.padmerge56_tier import slow_tier

FILES = ("GamepadManager.cpp", "PadSlots.h", "BrowserMode.h", "BrowserMode.cpp", "TriggerGate.h", "TriggerThreshold.h",
         "VirtualKeyboard.h", "VirtualMouse.h")

CUT = ("bool GamepadManager::slotWrite(", "void GamepadManager::writeSlot1Direct(",
       "void GamepadManager::drainBrowserPadEvents() {", "void GamepadManager::drainMouseFlushEvents() {",
       "std::set<int> GamepadManager::slot1ButtonSet() const {", "void GamepadManager::collectBuiltInKeys(")

HARNESS = r'''
#include "BrowserMode.h"
#include "PadSlots.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>

namespace gammapad {
// The virtual devices of the browser profile: the keys pressed on the keyboard are recorded.
static std::vector<int> gKeys;
VirtualKeyboard::VirtualKeyboard() {}
VirtualKeyboard::~VirtualKeyboard() {}
bool VirtualKeyboard::create(const std::set<int>&, const char*, uint16_t, const char*) { return true; }
void VirtualKeyboard::destroy() {}
bool VirtualKeyboard::emitKey(int code, bool down) { if (down) gKeys.push_back(code); return true; }
bool VirtualKeyboard::tapKey(int) { return true; }
VirtualMouse::VirtualMouse() {}
VirtualMouse::~VirtualMouse() {}
bool VirtualMouse::create() { return true; }
void VirtualMouse::destroy() {}
void VirtualMouse::move(int, int) {}
void VirtualMouse::buttonDown(int) {}
void VirtualMouse::buttonUp(int) {}
void VirtualMouse::scroll(int, int) {}

struct VirtualGamepad {
    static constexpr int kSourceNintendo = 1, kSourceXbox = 2;
    std::set<int> down;
    void setSource(int) {}
    bool writeEvent(const struct input_event& ev) {
        if (ev.type == EV_KEY) { if (ev.value) down.insert(ev.code); else down.erase(ev.code); }
        return true;
    }
};
struct MouseMode {
    std::vector<struct input_event> flush;
    const std::vector<struct input_event>& getFlushEvents() const { return flush; }
    void clearFlushEvents() { flush.clear(); }
};
struct PhysicalDevice {
    bool slotBuiltIn = false;
    std::set<int> discoveredKeys;
    std::unordered_map<int, int> keyMap;
};

class GamepadManager {
public:
    std::unique_ptr<VirtualGamepad> mVirtualGamepad = std::make_unique<VirtualGamepad>();
    std::unique_ptr<BrowserMode> mBrowserMode = std::make_unique<BrowserMode>();
    std::unique_ptr<MouseMode> mMouseMode = std::make_unique<MouseMode>();
    android::padslots::SlotOutput mSlotOut[17];
    android::padslots::SlotAxisOwners mAxisOwners[17];
    std::set<int> mBuiltInKeys, mBlacklistVpad;
    bool mF9Function = false;
    VirtualGamepad* slotPad(int) { return mVirtualGamepad.get(); }
    static bool isGamepadButton(int code) { return code >= 0x100; }
    std::set<int> slotButtonSet() const { return android::padslots::fixedSlotButtons({}); }
    bool slotWrite(int slot, int memberId, const struct input_event& ev, bool sourceNintendo);
    void writeSlot1Direct(const struct input_event& ev);
    void drainBrowserPadEvents();
    void drainMouseFlushEvents();
    std::set<int> slot1ButtonSet() const;
    void collectBuiltInKeys(const PhysicalDevice& dev);

    // handleInputEvent's routing while the browser profile runs.
    void key(int member, int code, int value) {
        struct input_event ev = {};
        ev.type = EV_KEY; ev.code = code; ev.value = value;
        if (!mBrowserMode->isActive() || !mBrowserMode->processEvent(ev) || value == 0) slotWrite(1, member, ev, false);
        drainBrowserPadEvents();
    }
    void browser(bool front) {
        android::base::SetProperty("sys.gammaos.gamepad.fg_pkg", front ? "com.brave.browser" : "game");
        if (mBrowserMode->update(true)) drainBrowserPadEvents();
    }
    bool down(int code) const { return mVirtualGamepad->down.count(code) != 0; }
};

@CUT@
}  // namespace gammapad

using gammapad::GamepadManager;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static void combo(const char* value) { android::base::SetProperty("persist.gammaos.hotkeys.combo", value); }
// How often Ctrl+L (the address bar) went out since the last call.
static int addressBar() {
    int n = 0;
    for (int k : gammapad::gKeys) n += k == KEY_L;
    gammapad::gKeys.clear();
    return n;
}

int main() {
    {   // CU-COMBO-DEFAULT-4: Start opens the address bar at the press, on the release only as a combo's button.
        for (const char* chosen : {"", "NONE", "BUTTON_THUMBL+BUTTON_THUMBR"}) {
            combo(chosen);
            GamepadManager m;
            m.browser(true);
            addressBar();
            m.key(1, BTN_START, 1);
            EXPECT(addressBar() == 1);
            m.key(1, BTN_SELECT, 1);   // no chord
            EXPECT(!m.down(BTN_START) && !m.down(BTN_SELECT));
            m.key(1, BTN_START, 0);
            m.key(1, BTN_SELECT, 0);
            EXPECT(addressBar() == 0);
        }
        for (bool beside : {false, true}) {   // chosen, and beside L3 + R3 for a controller without them
            combo(beside ? "BUTTON_THUMBL+BUTTON_THUMBR" : "BUTTON_START+BUTTON_SELECT");
            android::base::SetProperty("sys.gammaos.gamepad.no_sticks", beside ? "1" : "0");
            GamepadManager m;
            m.browser(true);
            addressBar();
            m.key(1, BTN_START, 1);
            EXPECT(addressBar() == 0);
            m.key(1, BTN_START, 0);
            EXPECT(addressBar() == 1);
        }
        android::base::SetProperty("sys.gammaos.gamepad.no_sticks", "0");
    }
    combo("BUTTON_START+BUTTON_SELECT");   // chosen: it is Off by default
    {   // R2G-1: the hotkey chord's buttons come up when they are let go (either order, merged pads).
        GamepadManager m;
        m.browser(true);
        m.key(1, BTN_SELECT, 1);
        m.key(1, BTN_START, 1);
        EXPECT(m.down(BTN_SELECT) && m.down(BTN_START));
        m.key(1, BTN_SELECT, 0);
        m.key(1, BTN_START, 0);
        EXPECT(!m.down(BTN_SELECT) && !m.down(BTN_START));
        m.key(1, BTN_SELECT, 1);
        m.key(2, BTN_START, 1);
        EXPECT(m.down(BTN_SELECT) && m.down(BTN_START));
        m.key(2, BTN_START, 0);
        m.key(1, BTN_SELECT, 0);
        EXPECT(!m.down(BTN_SELECT) && !m.down(BTN_START));
        // and the next press of one of them outside the browser goes out
        m.browser(false);
        m.key(1, BTN_START, 1);
        EXPECT(m.down(BTN_START));
    }
    {   // R4-GP-1: two merged pads press one button during a hotkey hold; the last release goes out.
        for (int first : {1, 2}) {
            GamepadManager m;
            m.browser(true);
            m.key(1, BTN_MODE, 1);
            m.key(1, BTN_X, 1);
            m.key(2, BTN_X, 1);
            EXPECT(m.down(BTN_X));
            m.key(1, BTN_MODE, 0);
            m.key(first, BTN_X, 0);
            EXPECT(m.down(BTN_X));
            m.key(3 - first, BTN_X, 0);
            EXPECT(!m.down(BTN_X));
            // a release whose press was never passed writes nothing while another member holds the code
            m.key(1, BTN_MODE, 1);
            m.key(1, BTN_X, 1);
            m.key(1, BTN_MODE, 0);
            m.key(2, BTN_X, 0);
            EXPECT(m.down(BTN_X));
        }
    }
    {   // R2G-1: input lost in the middle of a chord lets go of it.
        GamepadManager m;
        m.browser(true);
        m.key(1, BTN_SELECT, 1);
        m.key(1, BTN_START, 1);
        m.mBrowserMode->inputLost();
        m.drainBrowserPadEvents();
        EXPECT(!m.down(BTN_SELECT) && !m.down(BTN_START));
    }
    {   // R2G-2: a button held when the browser comes to the front is not lost afterwards.
        GamepadManager m;
        m.browser(false);
        m.key(1, BTN_A, 1);
        m.browser(true);
        EXPECT(!m.down(BTN_A));
        m.key(1, BTN_A, 0);   // the profile's
        m.browser(false);
        m.key(1, BTN_A, 1);
        EXPECT(m.down(BTN_A));
    }
    {   // R2G-2: mouse mode's flush, then its own consuming of the physical release.
        GamepadManager m;
        m.key(1, BTN_SELECT, 1);
        struct input_event rel = {};
        rel.type = EV_KEY; rel.code = BTN_SELECT; rel.value = 0;
        m.mMouseMode->flush.push_back(rel);
        m.drainMouseFlushEvents();
        EXPECT(!m.down(BTN_SELECT));
        m.key(1, BTN_SELECT, 1);
        EXPECT(m.down(BTN_SELECT));
    }
    {   // An action's tap of a button that is held: the device and the record agree afterwards.
        GamepadManager m;
        m.key(1, BTN_A, 1);
        struct input_event e = {};
        e.type = EV_KEY; e.code = BTN_A;
        for (int v : {1, 0}) { e.value = v; m.writeSlot1Direct(e); }
        EXPECT(!m.down(BTN_A));
        m.key(1, BTN_A, 0);
        m.key(1, BTN_A, 1);
        EXPECT(m.down(BTN_A));
    }
    {   // R2G-4: the handheld's own keys are on player 1's set, mapped, not BTN_ codes, not blacklisted.
        GamepadManager m;
        gammapad::PhysicalDevice builtIn, external;
        builtIn.slotBuiltIn = true;
        builtIn.discoveredKeys = {KEY_SLEEP, KEY_WAKEUP, KEY_BRIGHTNESSDOWN, KEY_BRIGHTNESSUP, BTN_TOUCH, 700};
        builtIn.keyMap = {{700, KEY_PROG1}};
        external.discoveredKeys = {KEY_COFFEE};
        m.collectBuiltInKeys(builtIn);
        m.collectBuiltInKeys(external);
        std::set<int> set = m.slot1ButtonSet();
        for (int c : {KEY_SLEEP, KEY_WAKEUP, KEY_BRIGHTNESSDOWN, KEY_BRIGHTNESSUP, KEY_PROG1, BTN_A})
            EXPECT(set.count(c));
        EXPECT(!set.count(BTN_TOUCH) && !set.count(KEY_COFFEE) && !set.count(700));
        EXPECT(!m.slotButtonSet().count(KEY_SLEEP));   // players 2..16 do not get them
        m.mBlacklistVpad = {KEY_SLEEP};
        EXPECT(!m.slot1ButtonSet().count(KEY_SLEEP));
    }
    {   // R2G-3: two identical pads keep their own lines whatever order they are read in.
        using namespace android::padslots;
        SlotsFile f;
        f.bootId = "b";
        for (int i = 0; i < 2; ++i) {
            SlotPadLine p;
            p.memberId = 2 + i;
            p.player = 2 + i;
            p.vid = 1; p.pid = 2;
            p.name = "Twin Pad";
            p.key = controllerKey("", 1, 2, p.name, "usb-1." + std::to_string(i + 1) + "/input0");
            f.pads.push_back(p);
        }
        SlotsFile back;
        EXPECT(parseSlotsFile(formatSlotsFile(f), back));
        EXPECT(back.pads.size() == 2 && back.pads[1].key == f.pads[1].key && back.pads[1].name == "Twin Pad");
        std::set<int> taken;
        auto isTaken = [&](int id) { return taken.count(id) != 0; };
        for (int i : {1, 0}) {
            const int id = restoredMemberId(back.pads, f.pads[i].key, "", 1, 2, "Twin Pad", isTaken);
            EXPECT(id == 2 + i);
            taken.insert(id);
        }
        // A pad that moved to another port, and a file without padkey lines: vid/pid/name still match.
        taken.clear();
        EXPECT(restoredMemberId(back.pads, "elsewhere", "", 1, 2, "Twin Pad", isTaken) == 2);
        for (auto& p : back.pads) p.key.clear();
        EXPECT(restoredMemberId(back.pads, f.pads[1].key, "", 1, 2, "Twin Pad", isTaken) == 2);
        EXPECT(restoredMemberId(back.pads, "x", "", 9, 9, "Other", isTaken) == 0);
    }
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


@slow_tier
class Behaviour(util.TestCase):
    def test_direct_writes_built_in_keys_and_restore(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        texts = texts_or_skip(self, FILES)
        manager = texts[0]
        cut = "".join(dual.function(manager, signature) + "\n}\n" for signature in CUT)   # function() stops before the brace
        work = tempfile.mkdtemp(prefix="thimsy-gammapad4-")
        try:
            write_all(work, FILES[1:], texts[1:])
            write_shared(work)
            write_all(work, ["harness.cpp"], [HARNESS.replace("@CUT@", cut)])
            exe = os.path.join(work, "harness")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-I", STUBS, "-I", work, os.path.join(work, "harness.cpp"),
                                    os.path.join(work, "BrowserMode.cpp"), "-o", exe], timeout=300))
            proc = util.run([exe])
            self.assertNotIn("FAILED", proc.stdout)
            self.assertOk(proc)
        finally:
            util.rmtree(work)

    def test_the_manager_uses_them(self):
        """The wiring the host harness cannot run."""
        manager = texts_or_skip(self, ("GamepadManager.cpp",))[0]
        for name in ("extra", "ev"):
            self.assertIn("if (!mBrowserMode->processEvent(%s) || (%s.type == EV_KEY && %s.value == 0)) {"
                          % (name, name, name), manager)
        register = dual.function(manager, "void GamepadManager::registerMemberNode(int fd) {")
        self.assertIn("android::padslots::restoredMemberId(", register)
        publish = dual.function(manager, "void GamepadManager::publishSlots() {")
        self.assertIn("if (!member.builtIn) pad.key = member.key;", publish)
        rebuild = dual.function(manager, "void GamepadManager::rebuildGlobalMaps() {")
        self.assertIn("collectBuiltInKeys(dev);", rebuild)
        self.assertEqual(1, manager.count("mBuiltInKeys.clear();"))
        action = dual.function(manager, "void GamepadManager::executeAction(")
        self.assertIn("writeSlot1Direct(e);", action)
        self.assertNotIn("mVirtualGamepad->writeEvent", action)

    def test_nano_skips_the_padkey_line(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        from tests.unit import test_screen_arrangement as arrangement
        header = arrangement.shipped_text(util.thimsy_patch(text=True),
                                          "frameworks/base/cmds/gammaos-nano/NanoSlots.h")
        if header is None:
            self.skipTest("no NanoSlots.h")
        program = ('#include "NanoSlots.h"\n#include <cstdio>\nint main() {\n'
                   '    auto s = android::nanoslots::parseSlots("boot b\\nformat 1\\n"\n'
                   '        "pad 2 2 ext auto norumble 0001:0002:0000 - Twin Pad\\npadkey 2 0001:0002:Twin Pad:usb\\n");\n'
                   '    std::printf("%d %zu %s\\n", s.ok, s.members.size(), s.members[0].name.c_str());\n}\n')
        work = tempfile.mkdtemp(prefix="thimsy-nanoslots4-")
        try:
            write_all(work, ["NanoSlots.h", "t.cpp"], [header, program])
            exe = os.path.join(work, "t")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-I", work, os.path.join(work, "t.cpp"), "-o", exe],
                                   timeout=300))
            self.assertEqual("1 1 Twin Pad\n", self.assertOk(util.run([exe])).stdout)
        finally:
            util.rmtree(work)
