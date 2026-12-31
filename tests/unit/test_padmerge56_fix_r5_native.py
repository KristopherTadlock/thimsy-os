"""padmerge56 round 5 fixes in gammapad (R57N-1 .. R57N-4) and the TV product's default (R57-JAVA-2).

GamepadManager's own member, planning, gate and release functions are cut out of GamepadManager.cpp and run in a
stand-in class: the real PadSlots.h, TriggerGate.h and planner (NanoPadMerge.h), with fake nodes in place of
/dev/input and a pad that records what it was sent. The pure parts (placeNode, usbInterfaceNumber,
PlayerPlan::comeBack) also have cases of their own in gammapad's PadSlots_test.cpp and PlannerLink_test.cpp.

ProductHomes: every home app of the products that ship gammapad is a menu row of mods/gammapad/players.txt. In
normal Android the app in front alone decides the focus (R57N-1), so a home without a row takes players 2 to 16."""
import os
import re
import shutil
import subprocess
import tempfile

from scripts import make_test_aosp_tree
from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier
from tests.unit.test_gammapad import AOSP_CXX, GTEST, PLANNER, STUBS, texts_or_skip, write_all, write_shared

FILES = ("GamepadManager.cpp", "PadSlots.h", "TriggerGate.h", "TriggerThreshold.h")

CUT = ("bool GamepadManager::gateEvent(", "void GamepadManager::flushTriggerKeys() {",
       "void GamepadManager::resetTriggerGate() {", "void GamepadManager::releaseDevice(int fd) {",
       "bool GamepadManager::drivesTrigger(", "void GamepadManager::playerOneInputLost(",
       "void GamepadManager::releaseAllDevices() {", "void GamepadManager::checkConfigChange() {",
       "void GamepadManager::registerMemberNode(int fd) {", "void GamepadManager::unregisterMemberNode(int fd) {",
       "void GamepadManager::planPendingMembers() {", "void GamepadManager::releaseMemberSlot(",
       "void GamepadManager::applyPlanChanges(", "void GamepadManager::setSlotGated(",
       "bool GamepadManager::identifyEffective() {", "void GamepadManager::updateGate() {",
       "bool GamepadManager::menuTakesPad() {", "bool GamepadManager::slotWrite(")

HARNESS = r'''
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <linux/input.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include "NanoDpadAxis.h"
#include "NanoPadMerge.h"
#include "PadSlots.h"
#include "TriggerGate.h"

namespace gammapad {
static constexpr const char* DEV_INPUT_PATH = "/dev/input";
static int plannerBus(int bus) { return bus == BUS_USB ? 0 : bus == BUS_BLUETOOTH ? 1 : 2; }
static bool is1(android::base::CachedProperty& p) { return strcmp(p.Get(), "1") == 0; }
static bool isRunning(android::base::CachedProperty& p) { return strcmp(p.Get(), "running") == 0; }
static std::set<int> identityAxes(int) { return {ABS_X, ABS_Y, ABS_Z, ABS_RZ, ABS_GAS, ABS_BRAKE}; }
static std::string slot1Signature(const std::set<int>&, const std::set<int>&) { return ""; }

struct VirtualGamepad {
    static constexpr int kSourceNintendo = 1, kSourceXbox = 2;
    std::set<int> down, buttons, axisCodes;
    std::map<int, int> axes;
    int written = 0;
    void setSource(int) {}
    bool writeEvent(const struct input_event& ev) {
        if (ev.type == EV_KEY) { if (ev.value) down.insert(ev.code); else down.erase(ev.code); }
        if (ev.type == EV_ABS) axes[ev.code] = ev.value;
        ++written;
        return true;
    }
    void writeSyn() {}
    const std::set<int>& getButtons() const { return buttons; }
    const std::set<int>& getAxes() const { return axisCodes; }
};
struct VirtualKeyboard {
    std::set<int> down;
    bool isValid() const { return true; }
    void emitKey(int code, bool d) { if (d) down.insert(code); else down.erase(code); }
};
struct InputTransformer {
    int resets = 0;
    void adoptConfig(const InputTransformer&) {}
    void setBuiltInSource(bool) {}
    void setSlot(int) {}
    void resetHeldState(bool) { ++resets; }
    void loadConfig() {}
};
struct Mode { int lost = 0; void inputLost() { ++lost; } void loadConfig() {} };
struct PhysicalDevice {
    std::string path, name, uniq, phys;
    uint16_t vendor = 0x045e, product = 0x0719;
    bool slotBuiltIn = false, motor = false, pad = true, triggerL = false, triggerR = false;
    std::set<int> discoveredAxes, discoveredKeys;
    int memberId = 0, bus = BUS_USB, usbInterface = -1;
};
struct ForceFeedback {
    void cancelDevice(int, PhysicalDevice&) {}
    void clearDeviceEffects(int, PhysicalDevice&, bool) {}
    void connectBridge() {}
};

class GamepadManager {
public:
    static constexpr int kIdentityPid = 0x0b13;
    struct SlotMember {
        int id = 0;
        std::string key, baseKey;
        bool builtIn = false;
        int slot = 0;
        std::vector<int> nodeFds;
        struct Companion { int fd = -1; };
        std::vector<Companion> companions;
        bool planned = false;
        std::unique_ptr<InputTransformer> source;
    };
    int mEpollFd = -1, mConfigVersion = 0, mNextMemberId = 1;
    std::unordered_map<int, PhysicalDevice> mDevices;
    std::map<int, SlotMember> mMembers;
    android::padmerge::PlayerPlan mPlan, mReloadPlan;
    android::padslots::SlotLifecycle mLifecycle;
    std::unique_ptr<VirtualGamepad> mPads[17];
    std::array<android::padslots::SlotOutput, 17> mSlotOut;
    std::array<android::padslots::SlotAxisOwners, 17> mAxisOwners;
    android::padslots::PlayersTable mPlayers;
    android::padslots::GateDecision mGate;
    android::padslots::SlotsFile mRestored;
    bool mRestoredValid = false, mFirstPlan = false, mSlotInitDone = true, mPlanDeferred = false, mReloading = false;
    bool mSlotsDirty = false, mIdentifyOn = false, mIdentifyActive = false, mF9Function = false;
    std::string mSessionPkg, mSlot1Caps;
    std::set<int> mBuiltInKeys;
    TriggerGate mTriggerGate;
    std::vector<KeyEdge> mPendingTriggerKeys;
    std::vector<struct input_event> mGateSynth;
    std::unique_ptr<VirtualKeyboard> mTriggerKeys = std::make_unique<VirtualKeyboard>();
    std::unique_ptr<InputTransformer> mTransformer = std::make_unique<InputTransformer>();
    std::unique_ptr<ForceFeedback> mForceFeedback = std::make_unique<ForceFeedback>();
    std::unique_ptr<Mode> mBrowserMode = std::make_unique<Mode>(), mMouseMode, mScreenMapMode;
    VirtualGamepad* mVirtualGamepad;
    android::base::CachedProperty mMinimalBootProp{"sys.gammaos.minimal_boot"};
    android::base::CachedProperty mAppLaunchedProp{"sys.gammaos.nano.app_launched"};
    android::base::CachedProperty mFgPkgProp{"sys.gammaos.gamepad.fg_pkg"};
    android::base::CachedProperty mOverlaySvcProp{"init.svc.gammaos-nano-overlay"};
    android::base::CachedProperty mNanoSvcProp{"init.svc.gammaos-nano"};
    android::base::CachedProperty mShowOverlayProp{"sys.gammaos.nano.show_overlay"};
    android::base::CachedProperty mTouchOnlyProp{"sys.gammaos.nano.touch_only"};
    android::dpadaxis::Sticks mSticks;   // the device has both
    int mDpadWait = 0;
    bool mGameHasPad = false;
    android::base::CachedProperty mDropInputProp{"sys.gammaos.nano.drop_input"};
    android::base::CachedProperty mRescueProp{"sys.gammaos.nano.rescue_active"};

    explicit GamepadManager(bool merge = true) : mPlan(merge) {
        for (auto& p : mPads) p = std::make_unique<VirtualGamepad>();
        mVirtualGamepad = mPads[1].get();
        TriggerGate::Config c;
        c.keyL = c.keyR = c.enabled = true;
        mTriggerGate.configure(c, &mPendingTriggerKeys);
        mTriggerGate.setCombo(BTN_SELECT, BTN_START);
    }

    // What the harness has no use for.
    void drainBrowserPadEvents() {}
    void triggerChordAllowed(int, bool* fn, bool* combo) { *fn = *combo = true; }
    void dpadForMenu() {}
    void restoreDeviceNode(PhysicalDevice&) {}
    void closeCompanion(SlotMember::Companion&) {}
    void applyCompanionGrabs() {}
    void scanCompanions() {}
    void publishSlots() {}
    void ensureSlotDevice(int) {}
    void reconcileSlotDevices() {}
    void settleSlots() {}
    void loadConfig() {}
    void rebuildGlobalMaps() {}
    void createVirtualGamepadFromDiscovery() {}
    void recreateVirtualGamepad(const std::set<int>&, const std::set<int>&) {}
    std::pair<std::set<int>, std::set<int>> computeRequiredCodes() const { return {}; }
    void refreshSlotCaps() {}
    void captureGlobalRemaps() {}
    void syncSources() {}
    void refreshVirtualKeyboard() {}
    static bool isGamepadButton(int code) { return code >= 0x100; }
    int64_t slotNowMs() const { return 0; }
    VirtualGamepad* slotPad(int slot) { return mPads[slot].get(); }

    bool gateEvent(struct input_event& ev);
    void flushTriggerKeys();
    void resetTriggerGate();
    void releaseDevice(int fd);
    static bool drivesTrigger(const PhysicalDevice& dev);
    void playerOneInputLost(bool droveTrigger);
    void releaseAllDevices();
    void checkConfigChange();
    void registerMemberNode(int fd);
    void unregisterMemberNode(int fd);
    void planPendingMembers();
    void releaseMemberSlot(int slot, int memberId);
    void applyPlanChanges(const std::vector<android::padmerge::PlayerPlan::Change>& changes);
    void setSlotGated(int slot, bool gated);
    bool identifyEffective();
    void updateGate();
    bool menuTakesPad();
    bool slotWrite(int slot, int memberId, const struct input_event& ev, bool sourceNintendo);

    // The nodes that are plugged in, in the order a scan meets them; dead: gone, not yet noticed.
    std::vector<PhysicalDevice> plugged;
    static std::set<int> dead;
    static bool nodeConnected(int fd) { return dead.count(fd) == 0; }
    int nextFd = 100000;   // never a real descriptor
    void scanDevices() { for (const auto& dev : plugged) grab(dev); }
    int grab(const PhysicalDevice& dev) {   // grabDevice, after the node was opened
        const int fd = ++nextFd;
        mDevices[fd] = dev;
        registerMemberNode(fd);
        if (mSlotInitDone && !mPlanDeferred) planPendingMembers();
        return fd;
    }
    void boot() { mPlanDeferred = true; scanDevices(); mPlanDeferred = false; planPendingMembers(); }
    void reload() {
        android::base::SetProperty("persist.gammaos.gamepad.full_reload", "1");
        android::base::SetProperty("persist.gammaos.gamepad.config_version", std::to_string(mConfigVersion + 1));
        checkConfigChange();
    }
    int fdOf(const std::string& path) const {
        for (const auto& [fd, dev] : mDevices) if (dev.path == path) return fd;
        return -1;
    }
    SlotMember& of(const std::string& path) { return mMembers.at(mDevices.at(fdOf(path)).memberId); }
    int player(const std::string& path) { return of(path).slot; }
    bool manual(const std::string& path) { return mPlan.manualOf(of(path).id); }
    void assign(const std::string& path, int n) { applyPlanChanges(mPlan.assign(of(path).id, n)); }
    // handleInputEvent's route of one transformed event.
    void send(const std::string& path, int type, int code, int value) {
        SlotMember& m = of(path);
        struct input_event ev = {};
        ev.type = type; ev.code = code; ev.value = value;
        if (m.slot != 1 || gateEvent(ev)) slotWrite(m.slot, m.id, ev, false);
        for (const auto& synth : mGateSynth) {
            if (synth.type == EV_ABS) mAxisOwners[1].forget(synth.code);
            slotWrite(m.slot, m.id, synth, false);
        }
        mGateSynth.clear();
        if (m.slot == 1) flushTriggerKeys();
    }
    void press(const std::string& path, int code, int value = 1) { send(path, EV_KEY, code, value); }
    bool macro(int code) const { return mTriggerKeys->down.count(code) != 0; }
};
std::set<int> GamepadManager::dead;

@CUT@
}  // namespace gammapad

using gammapad::GamepadManager;
using gammapad::PhysicalDevice;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static void prop(const char* name, const char* value) { android::base::SetProperty(name, value); }
static PhysicalDevice builtIn() {
    PhysicalDevice d;
    d.path = "b"; d.name = "retrogame_joypad"; d.slotBuiltIn = true; d.triggerL = d.triggerR = true;
    d.discoveredAxes = {ABS_X}; d.bus = BUS_HOST;
    return d;
}
static PhysicalDevice pad(const std::string& path, const std::string& name, const std::string& phys, int interface = 0) {
    PhysicalDevice d;
    d.path = path; d.name = name; d.phys = phys; d.usbInterface = interface;
    d.discoveredAxes = {ABS_X, ABS_Y}; d.discoveredKeys = {BTN_A}; d.triggerL = d.triggerR = true;
    return d;
}
// A pad of an Xbox 360 wireless receiver: xpad gives all four one name, one phys and no uniq.
static PhysicalDevice receiver(const std::string& path, int interface) {
    return pad(path, "Xbox 360 Wireless Receiver", "usb-xhci-1/input0", interface);
}

static void normalAndroid() {   // R57N-1
    GamepadManager m;
    m.plugged = {builtIn(), pad("x", "X", "usb-1/input0"), pad("y", "Y", "usb-2/input0")};
    m.boot();
    m.mPlayers["com.retroarch.aarch64"].limit = 8;
    m.mPlayers["com.android.settings"].limit = 1;
    m.mPlayers["com.android.settings"].menu = true;
    EXPECT(m.player("y") == 2);
    auto reaches = [&](const char* pkg) {
        prop("sys.gammaos.gamepad.fg_pkg", pkg);
        m.updateGate();
        m.press("y", BTN_A);
        const bool got = m.mPads[2]->down.count(BTN_A) != 0;
        m.press("y", BTN_A, 0);
        return got;
    };
    // Boot Android: minimal_boot is never set, no overlay service, no app_launched.
    EXPECT(reaches("com.retroarch.aarch64"));
    EXPECT(m.mGate.appLimit == 8);
    EXPECT(reaches("some.unlisted.game"));
    EXPECT(!reaches("com.android.launcher3"));
    EXPECT(!reaches("com.android.settings"));
    EXPECT(!reaches("com.android.systemui"));
    EXPECT(!reaches(""));
    m.mIdentifyOn = true;
    EXPECT(reaches("some.unlisted.game") && !m.mIdentifyActive);
    EXPECT(!reaches("com.android.launcher3") && m.mIdentifyActive);
    m.mIdentifyOn = false;
    // Nano mode stays as it was: a package alone is no focus while Nano's home runs.
    prop("sys.gammaos.minimal_boot", "1");
    EXPECT(!reaches("some.unlisted.game"));
    prop("init.svc.gammaos-nano-overlay", "running");
    EXPECT(reaches("some.unlisted.game"));
    prop("init.svc.gammaos-nano", "running");
    EXPECT(!reaches("some.unlisted.game"));
    prop("sys.gammaos.nano.app_launched", "1");
    EXPECT(reaches("some.unlisted.game"));
    for (const char* p : {"sys.gammaos.minimal_boot", "init.svc.gammaos-nano-overlay", "init.svc.gammaos-nano",
                          "sys.gammaos.nano.app_launched", "sys.gammaos.gamepad.fg_pkg"}) prop(p, "");
}

static void reloadKeepsNumbers() {   // R57N-2
    {   // Y (by hand) shares player 2 with X (automatic) and sorts first.
        GamepadManager m(false);
        m.plugged = {builtIn(), pad("x", "X", "usb-9/input0"), pad("y", "Y", "usb-1/input0")};
        m.boot();
        m.assign("y", 3);   // out of the way: boot order gave it 2
        m.assign("x", 0);
        EXPECT(m.player("x") == 2);
        m.assign("y", 2);
        EXPECT(m.player("x") == 2 && !m.manual("x") && m.player("y") == 2 && m.manual("y"));
        for (int i = 0; i < 2; ++i) {
            std::swap(m.plugged[1], m.plugged[2]);
            m.reload();
            EXPECT(m.player("x") == 2 && !m.manual("x"));
            EXPECT(m.player("y") == 2 && m.manual("y"));
            EXPECT(m.player("b") == 1);
            EXPECT(m.mPlan.remembered().empty());   // no stale `seen` line of a pad that is here
        }
    }
    {   // The merged pad stays player 1 next to one that was set to Player 1.
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-9/input0")};
        m.boot();
        m.plugged.push_back(pad("y", "Y", "usb-1/input0"));
        m.grab(m.plugged.back());
        m.assign("y", 1);
        EXPECT(m.player("x") == 1 && m.player("y") == 1);
        m.reload();
        EXPECT(m.player("x") == 1 && !m.manual("x") && m.player("y") == 1 && m.manual("y"));
    }
    {   // A pad that is gone after the reload keeps its remembered number; a new one takes what is free.
        GamepadManager m(false);
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0"), pad("y", "Y", "usb-2/input0")};
        m.boot();
        m.plugged[1] = pad("z", "Z", "usb-3/input0");
        m.reload();
        EXPECT(m.player("y") == 3 && m.player("z") == 2);
        EXPECT(m.mPlan.remembered().size() == 1);
        m.plugged = {};
    }
    {   // A 17th controller still waits, and nobody took its place.
        GamepadManager m(false);
        m.plugged = {builtIn()};
        for (int i = 0; i < 16; ++i) {
            const std::string n = std::to_string(i + 10);
            m.plugged.push_back(pad(n, "P" + n, "usb-" + n + "/input0"));
        }
        m.boot();
        EXPECT(m.player("24") == 16 && m.player("25") == 0);
        std::reverse(m.plugged.begin(), m.plugged.end());
        m.reload();
        for (int i = 0; i < 15; ++i) EXPECT(m.player(std::to_string(i + 10)) == i + 2);
        EXPECT(m.player("25") == 0);
    }
    {   // Merge On finds the pad that was merged before it went off, reload or not.
        GamepadManager m;
        m.plugged = {builtIn(), pad("w", "W", "usb-1/input0")};
        m.boot();
        m.assign("w", 2);
        m.plugged.push_back(pad("x", "X", "usb-9/input0"));
        m.grab(m.plugged.back());
        m.assign("w", 0);   // automatic and the earliest, but x is the merged pad
        EXPECT(m.player("x") == 1 && m.player("w") == 2);
        m.applyPlanChanges(m.mPlan.setMerge(false));
        m.reload();
        m.applyPlanChanges(m.mPlan.setMerge(true));
        EXPECT(m.player("x") == 1 && m.player("w") == 2);
    }
}

static void receiverPads() {   // R57N-3
    for (bool merge : {true, false}) {
        GamepadManager m(merge);
        m.plugged = {builtIn(), receiver("r0", 0), receiver("r2", 2), receiver("r4", 4)};
        m.boot();
        const int first = merge ? 1 : 2;
        EXPECT(m.player("r0") == first && m.player("r2") == first + 1 && m.player("r4") == first + 2);
        EXPECT(m.mMembers.size() == 4);
        // Each can be given a number of its own, which is kept for that pad when all come back in any order.
        m.assign("r2", 7);
        const std::string key = m.of("r2").key;
        for (const char* p : {"r0", "r2", "r4"}) m.releaseDevice(m.fdOf(p));
        for (int i : {3, 2, 1}) m.grab(m.plugged[i]);
        EXPECT(m.player("r2") == 7 && m.manual("r2") && m.of("r2").key == key);
        EXPECT(m.player("r4") == first + 2);
        m.reload();
        EXPECT(m.player("r2") == 7 && m.player("r4") == first + 2);
    }
    {   // Two pads on one interface (or no sysfs): told apart by order.
        GamepadManager m(false);
        m.plugged = {builtIn(), receiver("h1", 0), receiver("h2", 0), receiver("n1", -1)};
        m.boot();
        EXPECT(m.player("h1") == 2 && m.player("h2") == 3 && m.player("n1") == 4);
    }
    {   // A pad and its key-only node are one controller, whichever is met first, and whichever interface.
        PhysicalDevice keys = receiver("k", 1);
        keys.pad = false; keys.discoveredAxes = {};
        for (bool keysFirst : {true, false}) {
            GamepadManager m(false);
            m.plugged = {builtIn(), receiver("p", 0), keys, receiver("q", 2)};
            if (keysFirst) std::swap(m.plugged[1], m.plugged[2]);
            m.boot();
            EXPECT(m.mMembers.size() == 3);
            EXPECT(&m.of("k") == &m.of("p") && m.player("p") == 2 && m.player("q") == 3);
            EXPECT(m.of("p").key == android::padslots::controllerKey("", 0x045e, 0x0719, "Xbox 360 Wireless Receiver",
                                                                     "usb-xhci-1/input0"));
        }
        // The key is the pad's place even when its key-only node made the member.
        GamepadManager m(false);
        m.plugged = {builtIn(), keys, receiver("p", 2)};
        m.boot();
        const std::string key = m.of("p").key;
        std::swap(m.plugged[1], m.plugged[2]);
        m.reload();
        EXPECT(m.mMembers.size() == 2 && m.of("p").key == key && key.find(":if2") != std::string::npos);
    }
    {   // A pad that re-enumerates before its old node was let go is the same controller, not a new player.
        GamepadManager m(false);
        m.plugged = {builtIn(), receiver("old", 0)};
        m.boot();
        const int fd = m.fdOf("old");
        GamepadManager::dead.insert(fd);
        m.grab(receiver("new", 0));
        EXPECT(&m.of("new") == &m.of("old") && m.player("new") == 2);
        m.releaseDevice(fd);
        EXPECT(m.player("new") == 2);
        GamepadManager::dead.clear();
    }
    {   // Pads with a uniq (Bluetooth) group by it alone, as before.
        GamepadManager m(false);
        PhysicalDevice a = receiver("a", -1), b = receiver("c", -1);
        a.uniq = b.uniq = "aa:bb";
        a.bus = b.bus = BUS_BLUETOOTH;
        m.plugged = {builtIn(), a, b};
        m.boot();
        EXPECT(&m.of("a") == &m.of("c"));
    }
}

static void leavingPlayerOne() {   // R57N-4
    for (int how = 0; how < 3; ++how) {
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        EXPECT(m.player("x") == 1);
        m.send("x", EV_ABS, ABS_GAS, 32767);
        m.press("x", BTN_A);
        EXPECT(m.macro(gammapad::kTriggerKeyR) && m.mVirtualGamepad->axes[ABS_GAS] == 32767);
        const int lost = m.mBrowserMode->lost;
        if (how == 0) m.applyPlanChanges(m.mPlan.setMerge(false));
        if (how == 1) m.assign("x", 2);
        if (how == 2) m.releaseDevice(m.fdOf("x"));
        EXPECT(!m.macro(gammapad::kTriggerKeyR) && m.mVirtualGamepad->axes[ABS_GAS] == 0);
        EXPECT(m.mBrowserMode->lost == lost + 1);
        if (how < 2) {
            EXPECT(m.player("x") == 2);
            m.press("x", BTN_A, 0);
            m.send("x", EV_ABS, ABS_GAS, 0);
        }
        // Start + Select on the built-in controls chords at once: neither its A nor its R2 is still counted.
        m.press("b", BTN_SELECT);
        m.press("b", BTN_START);
        EXPECT(m.mTriggerGate.chordActive());
    }
    {   // A button alone: A pressed on the Merge row, let go as player 2.
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        m.press("x", BTN_A);
        m.applyPlanChanges(m.mPlan.setMerge(false));
        m.press("x", BTN_A, 0);
        m.press("b", BTN_SELECT);
        m.press("b", BTN_START);
        EXPECT(m.mTriggerGate.chordActive());
    }
    {   // A trigger resting short of the press point is centred for the gate too: no chord brings it back.
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        m.send("x", EV_ABS, ABS_GAS, 3000);
        m.assign("x", 2);
        for (int v : {1, 0}) for (int c : {BTN_SELECT, BTN_START}) m.press("b", c, v);
        EXPECT(m.mVirtualGamepad->axes[ABS_GAS] == 0);
    }
    {   // A pad with no triggers moving away leaves the one held on the built-in controls.
        GamepadManager m;
        PhysicalDevice x = pad("x", "X", "usb-1/input0");
        x.triggerL = x.triggerR = false;
        m.plugged = {builtIn(), x};
        m.boot();
        m.send("b", EV_ABS, ABS_GAS, 32767);
        m.assign("x", 2);
        EXPECT(m.macro(gammapad::kTriggerKeyR) && m.mVirtualGamepad->axes[ABS_GAS] == 32767);
    }
    {   // A trigger held on both: the one that stays has it.
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        m.send("b", EV_ABS, ABS_GAS, 32767);
        m.send("x", EV_ABS, ABS_GAS, 30000);
        EXPECT(m.mVirtualGamepad->axes[ABS_GAS] == 30000);
        m.assign("x", 2);
        EXPECT(m.mVirtualGamepad->axes[ABS_GAS] == 32767);
    }
    {   // A pad lying on the table, its stick resting off the middle, does not take the built-in one.
        GamepadManager m;
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        m.send("b", EV_ABS, ABS_X, 32767);
        for (int rest : {800, 760, 815}) m.send("x", EV_ABS, ABS_X, rest);
        EXPECT(m.mVirtualGamepad->axes[ABS_X] == 32767);
        m.send("b", EV_ABS, ABS_X, 0);
        EXPECT(m.mVirtualGamepad->axes[ABS_X] == 0);
        m.send("x", EV_ABS, ABS_X, -20000);
        EXPECT(m.mVirtualGamepad->axes[ABS_X] == -20000);
    }
    {   // A move between other players is none of player 1's business.
        GamepadManager m(false);
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        m.send("b", EV_ABS, ABS_GAS, 32767);
        const int lost = m.mBrowserMode->lost;
        m.assign("x", 5);
        EXPECT(m.macro(gammapad::kTriggerKeyR) && m.mBrowserMode->lost == lost);
    }
}

// Test 57 on the Cube: player 2's pad vibrated without end in Super Mario Galaxy. The kernel gives a command
// written to a pad's node back as an event; passed on to the player's device, it comes round again.
static void aVibrationNeverComesRoundAgain() {
    for (bool merge : {true, false}) {   // player 1's merged pad, then player 2
        GamepadManager m(merge);
        m.plugged = {builtIn(), pad("x", "X", "usb-1/input0")};
        m.boot();
        const int player = m.player("x");
        EXPECT(player == (merge ? 1 : 2));
        auto* out = m.slotPad(player);
        m.mSlotOut[player].setGated(false);   // a game is in front, no menu
        const int before = out->written;
        for (int value : {1, 0, 1}) m.send("x", EV_FF, 0, value);
        m.send("x", EV_LED, 0, 1);
        EXPECT(out->written == before);
        m.press("x", BTN_A);   // its buttons still go out
        EXPECT(out->written == before + 1 && out->down.count(BTN_A));
    }
}

int main() {
    aVibrationNeverComesRoundAgain();
    normalAndroid();
    reloadKeepsNumbers();
    receiverPads();
    leavingPlayerOne();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


@slow_tier
class Behaviour(util.TestCase):
    def test_the_managers_own_functions(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        texts = texts_or_skip(self, FILES)
        planner = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
        cut = "".join(dual.function(texts[0], signature) + "\n}\n" for signature in CUT)
        work = tempfile.mkdtemp(prefix="thimsy-r5-native-")
        try:
            write_all(work, FILES[1:] + ("NanoPadMerge.h", "harness.cpp"),
                      texts[1:] + [planner, HARNESS.replace("@CUT@", cut)])
            write_shared(work)
            exe = os.path.join(work, "harness")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-I", STUBS,
                                    "-I", work, os.path.join(work, "harness.cpp"), "-o", exe], timeout=300))
            proc = util.run([exe])
            self.assertNotIn("FAILED", proc.stdout)
            self.assertOk(proc)
            self.assertIn("done, 0 failed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_the_planner_cases_of_gammapads_own_suite(self):
        """gammapad's PlannerLink_test.cpp, which only an AOSP host build ran."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        test = texts_or_skip(self, ("test/PlannerLink_test.cpp",))[0]
        planner = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
        work = tempfile.mkdtemp(prefix="thimsy-r5-planner-")
        try:
            write_all(work, ["NanoPadMerge.h", "t.cpp"], [planner, test])
            exe = os.path.join(work, "t")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-Wall", "-Wextra", "-Werror", "-I", GTEST, "-I", work,
                                    os.path.join(work, "t.cpp"), "-o", exe], timeout=300))
            out = self.assertOk(util.run([exe])).stdout
            self.assertIn("[       OK ] PlannerLink.ComingBackFromAFullReloadChangesNoNumber", out)
            self.assertNotIn("FAILED", out)
        finally:
            util.rmtree(work)

    def test_the_grab_reads_what_tells_the_pads_apart(self):
        """What the harness cannot run: grabDevice fills usbInterface before the node joins a member, and a scan
        goes in event-node order, which is what the "#2" of a shared interface counts."""
        manager = texts_or_skip(self, ("GamepadManager.cpp",))[0]
        grab = dual.function(manager, "bool GamepadManager::grabDevice(const std::string& path) {")
        self.assertLess(grab.index("dev.usbInterface = android::padslots::usbInterfaceNumber("),
                        grab.index("registerMemberNode(fd);"))
        scan = dual.function(manager, "void GamepadManager::scanDevices() {")
        self.assertLess(scan.index("std::sort(nodes.begin(), nodes.end());"), scan.index("grabDevice("))


def assignments(makefile):
    """VARIABLE -> its words, over every `VAR += ...` and `VAR := ...` of a makefile, comments dropped."""
    text = re.sub(r"(?m)^\s*#.*\n", "", makefile).replace("\\\n", " ")
    out = {}
    for name, value in re.findall(r"(?m)^\s*([A-Z_]+)\s*[+:]?=(.*)$", text):
        out.setdefault(name, []).extend(value.split())
    return out


class ProductDefault(util.TestCase):
    def test_every_product_with_gammapad_ships_controller_enable_on(self):
        """R57-JAVA-2: the TV product installs gammapad without inheriting base.mk, so it had no default: every
        settings screen read On (unset is On) while init never started the daemon (it wants a 1)."""
        patch = util.thimsy_patch(text=True)
        seen = []
        for rel in re.findall(r"(?m)^diff --git a/(\S+\.mk) b/", patch):
            text = arrangement.shipped_text(patch, rel)
            if text is None:
                self.skipTest(f"no copy of {rel} as the patch leaves it")
            values = assignments(text)
            if "gammapad" not in values.get("PRODUCT_PACKAGES", []):
                continue
            seen.append(rel)
            if "device/phh/treble/base.mk" in re.sub(r"(?m)^\s*#.*\n", "", text):
                continue
            props = [w for name in values if name.endswith("_PROPERTIES") for w in values[name]]
            self.assertIn("persist.gammaos.gamepad.enable=1", props, rel)
        self.assertIn("device/phh/treble/lineage_tv_arm64_bvN.mk", seen)


# The home apps the products can install: module -> package. The packages are those of the modules' manifests at
# BASE (packages/apps/Trebuchet, packages/apps/SecondaryHome, device/google/atv/TvSampleLeanbackLauncher and
# TvProvision, packages/apps/SetupWizard) and of device/lineage/atv/apps/TVLauncherNoGMS/TVLauncherNoGMS.apk.
HOME_MODULES = {
    "TrebuchetQuickStep": "com.android.launcher3", "TrebuchetQuickStepGo": "com.android.launcher3",
    "Launcher3QuickStep": "com.android.launcher3", "LineageSetupWizard": "org.lineageos.setupwizard",
    "SecondaryHome": "com.gammaos.secondaryhome", "TvSampleLeanbackLauncher": "com.example.sampleleanbacklauncher",
    "TVLauncherNoGMS": "com.google.android.tvlauncher", "TvProvision": "com.android.tv.provision",
}
HOME_NAME = re.compile(r"(Launcher|Home|Trebuchet|Provision$|SetupWizard$)(?!.*Overlay$)")
NOT_A_HOME = {
    "Provision",   # LineageSetupWizard overrides it
}
PLAYERS = os.path.join(util.MODS, "gammapad", "players.txt")

HOMES = r'''
#include <cstdio>
#include <fstream>
#include <string>
#include "PadSlots.h"
#include "TriggerGate.h"
using namespace android::padslots;
int main(int, char** argv) {
    PlayersTable table;
    std::ifstream f(argv[1]);
    std::string line, pkg;
    while (std::getline(f, line)) {
        PlayerLimit row;
        if (parsePlayersLine(line, pkg, row)) table[pkg] = row;
    }
    for (int i = 2; argv[i]; ++i) {
        GateInputs in;
        in.fgPkg = argv[i];
        in.appFocus = gammapad::gateAppFocus(/*minimalBoot=*/false, false, in.fgPkg, false, false);
        const GateDecision android = decideGate(table, in);
        in.appFocus = gammapad::gateAppFocus(/*minimalBoot=*/true, /*appLaunched=*/true, in.fgPkg, true, false);
        const GateDecision nano = decideGate(table, in);
        std::printf("%s %d %d\n", argv[i], android.menuContext ? 1 : android.appLimit,
                    nano.menuContext ? 1 : nano.appLimit);
    }
    return 0;
}
'''


class ProductHomes(util.TestCase):
    def test_players_2_to_16_navigate_no_home(self):
        """The shipped players.txt through gammapad's own parser, focus rule and gate, for each home in front:
        in normal Android and in Nano mode. Daijisho is no product's, but a user may have kept it."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        headers = ("PadSlots.h", "TriggerGate.h", "TriggerThreshold.h")
        texts = texts_or_skip(self, headers)
        homes = sorted(set(HOME_MODULES.values()) | {"com.magneticchen.daijishou"})
        work = tempfile.mkdtemp(prefix="thimsy-r5-homes-")
        try:
            write_all(work, headers + ("homes.cpp",), texts + [HOMES])
            exe = os.path.join(work, "homes")
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-Wall", "-Wextra", "-Werror", "-I", work,
                                    os.path.join(work, "homes.cpp"), "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe, PLAYERS] + homes + ["com.retroarch.aarch64", "some.unlisted.game"]))
        finally:
            util.rmtree(work)
        want = ["%s 1 1" % h for h in homes] + ["com.retroarch.aarch64 8 8", "some.unlisted.game 16 16"]
        self.assertEqual(proc.stdout.splitlines(), want)

    def test_the_products_install_no_other_home(self):
        """HOME_MODULES against the products: the makefiles each patched lineage_* product pulls in, read from
        the AOSP repository's BASE as the patch leaves them. A new launcher module there needs an entry (and
        so a row); an entry no product installs is stale."""
        try:
            repo = make_test_aosp_tree.find_repo()[0]
        except make_test_aosp_tree.Failure as e:
            self.skipTest(str(e))
        patch = util.thimsy_patch(text=True)
        patched = set(re.findall(r"(?m)^diff --git a/(\S+\.mk) b/", patch))
        products = sorted(m for m in patched if re.match(r"device/phh/treble/lineage_\w+\.mk$", m))
        self.assertIn("device/phh/treble/lineage_arm64_bgN.mk", products)
        self.assertIn("device/phh/treble/lineage_tv_arm64_bvN.mk", products)
        found, seen, todo = set(), set(), list(products)
        while todo:
            rel = todo.pop()
            if rel in seen:
                continue
            seen.add(rel)
            if rel in patched:
                text = arrangement.shipped_text(patch, rel)
                if text is None:
                    self.skipTest(f"no copy of {rel} as the patch leaves it")
            else:
                shown = subprocess.run(["git", "-c", "safe.directory=*", "-C", repo, "show",
                                        f"{make_test_aosp_tree.BASE}:{rel}"], capture_output=True, text=True)
                if shown.returncode:   # an -if-exists file this source does not have
                    continue
                text = shown.stdout
            for name, words in assignments(text).items():
                if name.startswith("PRODUCT_PACKAGES"):
                    found.update(w for w in words if HOME_NAME.search(w))
            for inc in re.findall(r"(?m)^[^#\n]*?(?:include\s+|inherit-product(?:-if-exists)?,\s*)([^\s,]+\.mk)", text):
                inc = inc.replace("$(SRC_TARGET_DIR)", "build/make/target")
                inc = inc.replace("$(LOCAL_PATH)", os.path.dirname(rel))
                if "$" not in inc:
                    todo.append(inc)
        self.assertIn("device/google/atv/products/gsi_tv_base.mk", seen)
        self.assertIn("vendor/lineage/config/common_mobile.mk", seen)
        self.assertEqual(found - NOT_A_HOME, set(HOME_MODULES))
