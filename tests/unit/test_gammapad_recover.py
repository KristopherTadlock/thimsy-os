"""gammapad after lost events and after a change of its button rules.

A controller that connects holds gammapad's one thread for 100 ms per input node; another controller's
kernel queue runs over meanwhile and the kernel throws its events away (SYN_DROPPED). GamepadManager's own reading,
slot and gate functions run in a stand-in class over the real InputTransformer, PadSlots.h and TriggerGate.h, with
nodes that queue, drop and answer EVIOCGKEY and EVIOCGABS as drivers/input/evdev.c does: a button let go in the gap
comes up, a stick goes home, one still held is not pressed twice. The same class for syncSources: ABXY Swap, a
remap or a conversion changed while controls are held: what goes out as something else now is let go of, the rest
stays down. Mouse mode and the screen mapper: what is held as they start or end, the hotkeys in them, and Nano's
menu over them. Seeded random sequences of all of it last. PlanRestore: the numbers of controllers that are away as
gammapad starts again."""
from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_padmerge56_fix_r6_native as r6
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_gammapad import PLANNER, texts_or_skip

CUT = ("static bool keysDownOn(", "static struct input_event sourceEvent(", "bool GamepadManager::gateEvent(",
       "void GamepadManager::flushTriggerKeys() {", "void GamepadManager::readState(",
       "void GamepadManager::letGoOfChanged(", "void GamepadManager::axesHeldOver(",
       "void GamepadManager::handleInputEvent(int fd) {", "bool GamepadManager::slotWrite(",
       "void GamepadManager::syncSources() {", "void GamepadManager::followCalibrating() {",
       "void GamepadManager::writeSlot1Direct(", "void GamepadManager::followModes() {",
       "void GamepadManager::letGoOfPlayerOne() {", "bool GamepadManager::mouseModeOn() const {",
       "bool GamepadManager::screenMapOn() const {", "bool GamepadManager::hotkeyPress(",
       "bool GamepadManager::mouseEvent(", "void GamepadManager::updateBrowserMode() {",
       "bool GamepadManager::menuTakesPad() {", "bool GamepadManager::menuTakesPadFromModes() {",
       "void GamepadManager::handToPad(int code) {", "void GamepadManager::mappedRelease(")
RECOVER_FILES = ("GamepadManager.cpp", "InputTransformer.cpp", "InputTransformer.h", "KeyLayoutParser.h", "PadAxes.h",
                 "AnalogTriggers.h", "PadSlots.h", "TriggerGate.h", "TriggerThreshold.h", "RumbleRoute.h", "DpadAxis.h")

RECOVER = r'''
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <errno.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "AnalogTriggers.h"
#include "InputTransformer.h"
#include "NanoBrowserPad.h"
#include "PadSlots.h"
#include "RumbleRoute.h"
#include "TriggerGate.h"

namespace gammapad {
// An evdev node and one reader's queue: a full queue is thrown away but for SYN_DROPPED and the newest event, and
// only whole frames are read (drivers/input/evdev.c, __pass_event and evdev_read).
struct Node {
    std::deque<struct input_event> queue;
    std::set<int> keys;
    std::map<int, struct input_absinfo> abs;
    bool gone = false;
};
static constexpr size_t kRoom = 64;
static std::map<int, Node> gNodes;
static int gDropped = 0;             // times a queue ran over
static std::vector<int> gAsked;      // the EVIOC numbers asked
static bool isReport(const struct input_event& ev) { return ev.type == EV_SYN && ev.code == SYN_REPORT; }

struct Ev { int type, code, value; };
static void frame(int fd, std::initializer_list<Ev> events) {
    Node& node = gNodes[fd];
    auto pass = [&](int type, int code, int value) {
        struct input_event ev = {};
        ev.type = static_cast<uint16_t>(type);
        ev.code = static_cast<uint16_t>(code);
        ev.value = value;
        node.queue.push_back(ev);
        if (node.queue.size() < kRoom) return;
        struct input_event dropped = {};
        dropped.type = EV_SYN;
        dropped.code = SYN_DROPPED;
        node.queue.clear();
        node.queue.push_back(dropped);
        node.queue.push_back(ev);
        ++gDropped;
    };
    bool any = false;
    for (const Ev& e : events) {   // the input core passes on what changed
        if (e.type == EV_KEY) {
            if ((node.keys.count(e.code) != 0) == (e.value != 0)) continue;
            if (e.value != 0) node.keys.insert(e.code); else node.keys.erase(e.code);
        } else if (e.type == EV_ABS) {
            if (node.abs[e.code].value == e.value) continue;
            node.abs[e.code].value = e.value;
        }
        pass(e.type, e.code, e.value);
        any = true;
    }
    if (any) pass(EV_SYN, SYN_REPORT, 0);
}

static ssize_t read(int fd, struct input_event* out, size_t size) {
    Node& node = gNodes[fd];
    if (node.gone || std::none_of(node.queue.begin(), node.queue.end(), isReport)) {
        errno = node.gone ? ENODEV : EAGAIN;
        return -1;
    }
    *out = node.queue.front();
    node.queue.pop_front();
    return static_cast<ssize_t>(size);
}
static int ioctl(int fd, unsigned long request, void* out) {
    Node& node = gNodes[fd];
    const int nr = static_cast<int>(_IOC_NR(request));
    gAsked.push_back(nr);
    if (node.gone) {
        errno = ENODEV;
        return -1;
    }
    if (nr == 0x18) {   // EVIOCGKEY: the state, and the button events still queued go (evdev_handle_get_val)
        std::deque<struct input_event> left;
        for (const auto& ev : node.queue) if (ev.type != EV_KEY) left.push_back(ev);
        node.queue = left;
        auto* bits = static_cast<unsigned long*>(out);
        const int word = static_cast<int>(sizeof(long) * 8);
        for (int key : node.keys) bits[key / word] |= 1UL << (key % word);
        return 0;
    }
    if (nr >= 0x40 && nr < 0x80 && node.abs.count(nr - 0x40)) {   // EVIOCGABS
        *static_cast<struct input_absinfo*>(out) = node.abs[nr - 0x40];
        return 0;
    }
    errno = EINVAL;
    return -1;
}
static constexpr size_t BITS_PER_LONG = sizeof(long) * 8;
static bool test_bit(int bit, const unsigned long* array) {
    return (array[bit / BITS_PER_LONG] >> (bit % BITS_PER_LONG)) & 1;
}

struct VirtualGamepad {
    static constexpr int kSourceNintendo = 1, kSourceXbox = 2;
    std::set<int> down;
    std::map<int, int> axes, presses, releases;
    int written = 0;
    bool unread = false;   // events with no SYN after them, which Android does not see
    void setSource(int) {}
    bool writeEvent(const struct input_event& ev) {
        ++written;
        unread = true;
        if (ev.type == EV_KEY && ev.value) { down.insert(ev.code); ++presses[ev.code]; }
        if (ev.type == EV_KEY && !ev.value) { down.erase(ev.code); ++releases[ev.code]; }
        if (ev.type == EV_ABS) axes[ev.code] = ev.value;
        return true;
    }
    void writeSyn() { unread = false; }
};
struct VirtualKeyboard {
    std::set<int> down;
    int releases = 0;   // each runs what waits for the key
    bool isValid() const { return true; }
    void emitKey(int code, bool d) { if (d) down.insert(code); else releases += static_cast<int>(down.erase(code)); }
};
struct Mode {   // takes everything, or the ONLY controls given
    bool on = false;
    std::set<std::pair<int, int>> only;   // type and code
    std::map<int, int> axes;              // the axes it was given
    std::set<int> held;                   // and the buttons
    int presses = 0, lost = 0;
    bool isActive() const { return on; }
    bool update(bool) { return false; }
    void setAllowed(bool) {}
    void setOwnLayout(android::browserpad::Layout) {}   // test_gammapad_browser_pads has these two
    void use(bool, const struct input_event&, bool) {}
    void inputLost() {
        axes.clear();
        held.clear();
        ++lost;
    }
    bool processEvent(const struct input_event& ev) {
        if (!on || (!only.empty() && only.count({ev.type, ev.code}) == 0)) return false;
        if (ev.type == EV_ABS) axes[ev.code] = ev.value;
        if (ev.type == EV_KEY && ev.value != 0) { held.insert(ev.code); ++presses; }
        if (ev.type == EV_KEY && ev.value == 0) held.erase(ev.code);
        return true;
    }
};
struct PhysicalDevice {
    std::string path;
    uint16_t vendor = 0x045e, product = 0x0b13;
    bool pad = true, triggerL = false, triggerR = true, nodeHidden = false;
    std::set<int> discoveredAxes, discoveredKeys;
    std::unordered_map<int, AxisInfo> absInfo;
    std::unordered_map<int, int> absMap, keyMap;
    int memberId = 0;
    static constexpr int kAxisUntold = INT_MIN;
    android::padslots::KeyBits keysDown;
    std::vector<int> axisTold = std::vector<int>(ABS_CNT, kAxisUntold);
    bool letGo = false, resendAxes = false, modeChanged = false;
};
struct ForceFeedback {
    void setLastPad(int, const PhysicalDevice&) {}
};
static bool is1(android::base::CachedProperty& p) { return strcmp(p.Get(), "1") == 0; }

class GamepadManager {
public:
    struct SlotMember {
        int id = 0, slot = 0, mapsFd = -1, mapsGen = -1;
        bool builtIn = false;
        std::vector<int> nodeFds;
        std::unique_ptr<InputTransformer> source;
    };
    std::unordered_map<int, PhysicalDevice> mDevices;
    std::map<int, SlotMember> mMembers;
    std::map<int, int> mCompanionOwner;
    std::vector<std::string> mPendingRescanPaths;
    std::array<VirtualGamepad, 17> mPads;
    std::array<android::padslots::SlotOutput, 17> mSlotOut;
    std::array<android::padslots::SlotAxisOwners, 17> mAxisOwners;
    TriggerGate mTriggerGate;
    std::vector<KeyEdge> mPendingTriggerKeys;
    std::vector<struct input_event> mGateSynth;
    std::unique_ptr<VirtualKeyboard> mTriggerKeys = std::make_unique<VirtualKeyboard>();
    std::unique_ptr<InputTransformer> mTransformer = std::make_unique<InputTransformer>();
    std::unique_ptr<ForceFeedback> mForceFeedback = std::make_unique<ForceFeedback>();
    std::unique_ptr<Mode> mBrowserMode = std::make_unique<Mode>(), mMouseMode = std::make_unique<Mode>();
    std::unique_ptr<Mode> mScreenMapMode = std::make_unique<Mode>();
    bool mMouseSeen = false, mScreenMapSeen = false, mMenuSeen = false, mMenuHasPad = false;
    android::base::CachedProperty mBindingsProp{"sys.gammaos.bindings.enabled"};
    android::base::CachedProperty mShowOverlayProp{"sys.gammaos.nano.show_overlay"};
    android::base::CachedProperty mTouchOnlyProp{"sys.gammaos.nano.touch_only"};
    android::base::CachedProperty mDropInputProp{"sys.gammaos.nano.drop_input"};
    android::base::CachedProperty mRescueProp{"sys.gammaos.nano.rescue_active"};
    android::base::CachedProperty mMinimalBootProp{"persist.gammaos.minimal_boot"};
    VirtualGamepad* mVirtualGamepad = &mPads[1];
    android::dpadaxis::Sticks mSticks;   // the device has both
    android::base::CachedProperty mCalibratingProp{"sys.gammaos.gamepad.calibrating"};
    bool mIdentifyActive = false, mF9Function = false;
    int mMapsGen = 1;

    GamepadManager() {
        gNodes.clear();
        gAsked.clear();
        gDropped = 0;
        TriggerGate::Config c;
        c.keyL = c.keyR = true;
        mTriggerGate.configure(c, &mPendingTriggerKeys);
        mTriggerGate.setCombo(BTN_SELECT, BTN_START);
        mTransformer->loadConfig();
    }

    // What the harness has no use for.
    void drainCompanion(int) {}
    void drainBrowserPadEvents() {}
    void drainMouseFlushEvents() {}
    void dockWakeOnPress() {}
    void identifyReport(SlotMember&, const struct input_event&, PhysicalDevice&) {}
    void dpadHotkeys(InputTransformer&) {}
    void dpadForMenu() {}
    void triggerChordAllowed(int, bool* fn, bool* combo) { *fn = *combo = true; }
    static bool isGamepadButton(int code) { return code >= 0x100; }
    VirtualGamepad* slotPad(int slot) { return slot >= 1 && slot <= 16 ? &mPads[slot] : nullptr; }
    void releaseDevice(int fd) {   // a controller of one node
        mMembers.erase(mDevices.at(fd).memberId);
        mDevices.erase(fd);
    }

    bool gateEvent(struct input_event& ev);
    void flushTriggerKeys();
    void readState(int fd, PhysicalDevice& dev, const InputTransformer& source, std::vector<struct input_event>* out);
    void letGoOfChanged(const PhysicalDevice& dev, InputTransformer& source, std::vector<struct input_event>* out,
                        std::vector<struct input_event>* outputs);
    void axesHeldOver(const PhysicalDevice& dev, const InputTransformer& source, std::vector<struct input_event>* out);
    void handleInputEvent(int fd);
    bool slotWrite(int slot, int memberId, const struct input_event& ev, bool sourceNintendo);
    void syncSources();
    void followCalibrating();
    void writeSlot1Direct(const struct input_event& ev);
    void followModes();
    void letGoOfPlayerOne();
    bool mouseModeOn() const;
    bool screenMapOn() const;
    bool hotkeyPress(const struct input_event& ev);
    void handToPad(int code);
    void mappedRelease(int memberId, const struct input_event& ev, bool sourceNintendo);
    bool mouseEvent(int memberId, const struct input_event& ev, bool sourceNintendo);
    void updateBrowserMode();
    bool menuTakesPad();
    bool menuTakesPadFromModes();
    void turn(Mode& mode, bool on) {   // as run() sees it
        mode.on = on;
        followModes();
    }
    void menu(const char* prop, bool up) {   // one of Nano's keys, and the property thread wakes run()
        android::base::SetProperty(prop, up ? "1" : "0");
        updateBrowserMode();
        followModes();
    }

    // A pad playing SLOT, as grabDevice leaves it: two sticks' worth of axes, a trigger, a D-pad hat, an axis it
    // never moves (0 of 0..65535) and a touch axis. UNSIGNEDSTICK: the left stick is 0..65535 and reads 0, its left
    // and upper end, until its first report.
    int add(int slot, std::set<int> heldAtOpen = {}, bool unsignedStick = false);
    void changeRules() { mTransformer->loadConfig(); syncSources(); }
};

@CUT@

int GamepadManager::add(int slot, std::set<int> heldAtOpen, bool unsignedStick) {
    const int fd = 100000 + slot;   // never a real descriptor
    Node& node = gNodes[fd];
    node.keys = heldAtOpen;
    PhysicalDevice dev;
    dev.path = "pad" + std::to_string(slot);
    dev.memberId = slot + 40;
    for (int key : {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) {
        dev.discoveredKeys.insert(key);
        dev.keyMap[key] = key;
    }
    auto axis = [&](int code, int min, int max) {
        dev.discoveredAxes.insert(code);
        node.abs[code].minimum = dev.absInfo[code].min = min;
        node.abs[code].maximum = dev.absInfo[code].max = max;
    };
    for (int code : {ABS_X, ABS_Y}) axis(code, unsignedStick ? 0 : -32768, unsignedStick ? 65535 : 32767);
    axis(ABS_RZ, 0, 65535);
    axis(ABS_GAS, 0, 255);
    axis(ABS_HAT0X, -1, 1);
    axis(ABS_MT_POSITION_X, 0, 1919);
    keysDownOn(fd, &dev.keysDown);
    SlotMember member;
    member.id = dev.memberId;
    member.slot = slot;
    member.nodeFds = {fd};
    member.source = std::make_unique<InputTransformer>();
    member.source->adoptConfig(*mTransformer);
    member.source->setBuiltInSource(false);
    member.source->setSlot(slot);
    mMembers.emplace(member.id, std::move(member));
    mDevices[fd] = dev;
    gAsked.clear();
    return fd;
}
}  // namespace gammapad

using gammapad::GamepadManager;
using gammapad::frame;
using gammapad::gNodes;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

struct Prop {   // a gammapad setting for as long as it stands here
    std::string name;
    Prop(const char* key, const char* value) : name(std::string("persist.gammaos.gamepad.") + key) {
        android::base::SetProperty(name, value);
    }
    ~Prop() { android::base::SetProperty(name, ""); }
};

// Moves the left stick up and down, FRAMES times, back to the middle: more than the queue holds.
static void moveAbout(int fd, int frames = 100) {
    for (int i = 1; i <= frames; ++i) frame(fd, {{EV_ABS, ABS_Y, i * 100}});
    frame(fd, {{EV_ABS, ABS_Y, 0}});
}

static void whatWasLetGoInTheGapComesUp() {
    for (int slot : {1, 2}) {
        for (int more = 0; more < 5; ++more) {   // the queue runs over at any event of a frame
            GamepadManager m;
            const int fd = m.add(slot);
            auto& pad = m.mPads[slot];
            frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_GAS, 255}, {EV_ABS, ABS_HAT0X, -1}});
            m.handleInputEvent(fd);
            EXPECT(pad.down.count(BTN_A) == 1 && pad.axes[ABS_X] == 32767 && pad.axes[ABS_GAS] == 32767);
            EXPECT(pad.axes[ABS_HAT0X] == -1);
            EXPECT(gammapad::gAsked.empty());   // nothing lost: the kernel is not asked
            moveAbout(fd, more);
            frame(fd, {{EV_KEY, BTN_A, 0}, {EV_ABS, ABS_X, 0}, {EV_ABS, ABS_GAS, 0}, {EV_ABS, ABS_HAT0X, 0}});
            moveAbout(fd);
            EXPECT(gammapad::gDropped > 0);
            m.handleInputEvent(fd);
            EXPECT(pad.down.empty() && pad.presses[BTN_A] == 1 && pad.releases[BTN_A] == 1);
            EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_Y] == 0 && pad.axes[ABS_GAS] == 0);
            EXPECT(pad.axes[ABS_HAT0X] == 0);
            EXPECT(m.mTriggerKeys->down.empty());
            EXPECT(pad.axes.count(ABS_RZ) == 0);   // the axis that never moves is no stick held over
            for (int nr : gammapad::gAsked) EXPECT(nr != 0x40 + ABS_MT_POSITION_X);
            // And the pad plays on as before.
            frame(fd, {{EV_KEY, BTN_A, 1}});
            m.handleInputEvent(fd);
            EXPECT(pad.down.count(BTN_A) == 1 && pad.presses[BTN_A] == 2);
        }
    }
}

static void whatIsHeldThroughTheGapStaysHeld() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_X, 32767}});
    m.handleInputEvent(fd);
    frame(fd, {{EV_KEY, BTN_B, 1}});   // pressed in the gap and still down
    frame(fd, {{EV_KEY, BTN_X, 1}});   // a tap in the gap is lost
    frame(fd, {{EV_KEY, BTN_X, 0}});
    moveAbout(fd);
    EXPECT(gammapad::gDropped > 0);
    m.handleInputEvent(fd);
    EXPECT((pad.down == std::set<int>{BTN_A, BTN_B}));
    EXPECT(pad.presses[BTN_A] == 1 && pad.releases[BTN_A] == 0 && pad.presses[BTN_B] == 1 && pad.presses[BTN_X] == 0);
    EXPECT(pad.axes[ABS_X] == 32767);
    frame(fd, {{EV_KEY, BTN_A, 0}, {EV_KEY, BTN_B, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.down.empty());
}

static void aButtonLetGoMakesNoChordWithOnePressed() {
    Prop combo("combo_map", "304+305=310");   // A+B -> TL
    GamepadManager m;
    const int fd = m.add(1);
    frame(fd, {{EV_KEY, BTN_B, 1}});
    m.handleInputEvent(fd);
    frame(fd, {{EV_KEY, BTN_B, 0}});
    frame(fd, {{EV_KEY, BTN_A, 1}});
    moveAbout(fd);
    EXPECT(gammapad::gDropped > 0);
    m.handleInputEvent(fd);
    EXPECT((m.mPads[1].down == std::set<int>{BTN_A}));
}

static void aButtonDownAtOpenIsNoPress() {
    GamepadManager m;
    const int fd = m.add(1, {BTN_START});   // held as the pad connected
    moveAbout(fd);
    EXPECT(gammapad::gDropped > 0);
    m.handleInputEvent(fd);
    EXPECT(m.mPads[1].down.empty());
    frame(fd, {{EV_KEY, BTN_START, 0}});
    frame(fd, {{EV_KEY, BTN_START, 1}});
    m.handleInputEvent(fd);
    EXPECT(m.mPads[1].presses[BTN_START] == 1);
}

static void aWaitingPadStaysSilent() {
    GamepadManager m;
    const int fd = m.add(0);
    frame(fd, {{EV_KEY, BTN_A, 1}});
    moveAbout(fd);
    m.handleInputEvent(fd);
    for (const auto& pad : m.mPads) EXPECT(pad.written == 0);
}

static void aStickAtTheEndItReadAtOpenIsHeldOver() {
    for (int slot : {1, 2}) {
        GamepadManager m;
        const int fd = m.add(slot, {}, /*unsignedStick=*/true);
        auto& pad = m.mPads[slot];
        frame(fd, {{EV_ABS, ABS_X, 32768}});
        frame(fd, {{EV_ABS, ABS_X, 65535}});
        m.handleInputEvent(fd);
        EXPECT(pad.axes[ABS_X] == 32767);
        frame(fd, {{EV_ABS, ABS_X, 0}});   // swung to full left in the gap, and held there
        moveAbout(fd);
        EXPECT(gammapad::gDropped > 0);
        m.handleInputEvent(fd);
        EXPECT(pad.axes[ABS_X] == -32768);
        EXPECT(pad.axes.count(ABS_RZ) == 0);
        {
            Prop other("remap_btn", "304:307");
            m.changeRules();
            EXPECT(pad.axes[ABS_X] == -32768);
            Prop swap("analog_to_dpad", "1");
            m.changeRules();
            EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_HAT0X] == -1);
        }
        m.changeRules();
        EXPECT(pad.axes[ABS_X] == -32768 && pad.axes[ABS_HAT0X] == 0);
        EXPECT(pad.axes.count(ABS_RZ) == 0);
    }
}

static void aStickFirstMovedInTheGapAndLostAgain() {
    GamepadManager m;
    const int fd = m.add(1, {}, /*unsignedStick=*/true);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_ABS, ABS_X, 65535}});   // no event of it ever arrives
    moveAbout(fd);
    m.handleInputEvent(fd);
    EXPECT(gammapad::gDropped > 0 && pad.axes[ABS_X] == 32767);
    gammapad::gDropped = 0;
    frame(fd, {{EV_ABS, ABS_X, 0}});
    moveAbout(fd);
    m.handleInputEvent(fd);
    EXPECT(gammapad::gDropped > 0 && pad.axes[ABS_X] == -32768);
}

static void aButtonThatPullsATriggerKeepsItThroughTheGap() {
    Prop pull("btn_axis", "310:9");   // TL -> the right trigger, whose own axis is at rest
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_KEY, BTN_TL, 1}});
    m.handleInputEvent(fd);
    const int pulled = pad.axes[ABS_GAS];
    EXPECT(pulled > 0);
    moveAbout(fd);
    EXPECT(gammapad::gDropped > 0);
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_GAS] == pulled);
}

static void aButtonOnAStickKeepsItAgainstTheStick() {
    Prop push("btn_axis", "310:0");   // TL -> the left stick to the right
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_KEY, BTN_TL, 1}});
    frame(fd, {{EV_ABS, ABS_X, 20000}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 32767);
    Prop other("remap_btn", "304:307");
    m.changeRules();
    EXPECT(pad.axes[ABS_X] == 32767);
    frame(fd, {{EV_KEY, BTN_TL, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 20000);
}

static void aButtonOnAStickKeepsItAsTheStickGoesElsewhere() {
    Prop push("btn_axis", "310:0");
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_KEY, BTN_TL, 1}, {EV_ABS, ABS_X, 128}});   // where a stick of 0..255 rests
    m.handleInputEvent(fd);
    Prop dpad("analog_to_dpad", "1");
    m.changeRules();
    EXPECT(pad.axes[ABS_X] == 32767 && pad.axes[ABS_HAT0X] == 0);
    frame(fd, {{EV_KEY, BTN_TL, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 0);
}

static void swapWhileHeld() {
    GamepadManager m;
    const int one = m.add(1), two = m.add(2);
    for (int fd : {one, two}) {
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_KEY, BTN_TL, 1}, {EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_GAS, 255}});
        m.handleInputEvent(fd);
    }
    auto& pad = m.mPads[1];
    const int written = m.mPads[2].written;
    Prop swap("abxy_swap", "1");
    m.changeRules();
    EXPECT((pad.down == std::set<int>{BTN_TL}) && pad.releases[BTN_A] == 1 && pad.releases[BTN_TL] == 0);
    EXPECT(pad.axes[ABS_X] == 32767 && pad.axes[ABS_GAS] == 32767 && m.mTriggerKeys->down.size() == 1);
    EXPECT(m.mPads[2].down.count(BTN_A) == 1 && m.mPads[2].written == written);    // player 1's setting
    frame(one, {{EV_KEY, BTN_A, 0}});
    m.handleInputEvent(one);
    EXPECT((pad.down == std::set<int>{BTN_TL}));
    frame(one, {{EV_KEY, BTN_A, 1}});
    m.handleInputEvent(one);
    EXPECT((pad.down == std::set<int>{BTN_B, BTN_TL}));
    frame(one, {{EV_KEY, BTN_A, 0}, {EV_KEY, BTN_TL, 0}, {EV_ABS, ABS_X, 0}});
    m.handleInputEvent(one);
    EXPECT(pad.down.empty() && pad.axes[ABS_X] == 0);
}

static void remapWhileHeld() {
    GamepadManager m;
    const int one = m.add(1), two = m.add(2);
    for (int fd : {one, two}) {
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_KEY, BTN_TR, 1}});
        m.handleInputEvent(fd);
    }
    Prop remap("remap_btn", "304:307");
    m.changeRules();
    for (int slot : {1, 2}) EXPECT((m.mPads[slot].down == std::set<int>{BTN_TR}) && m.mPads[slot].releases[BTN_TR] == 0);
    for (int value : {0, 1}) {
        for (int fd : {one, two}) {
            frame(fd, {{EV_KEY, BTN_A, value}});
            m.handleInputEvent(fd);
        }
    }
    for (int slot : {1, 2}) EXPECT((m.mPads[slot].down == std::set<int>{BTN_X, BTN_TR}));
}

static void aPressStillQueuedGoesOutByTheNewRules() {
    GamepadManager m;
    const int fd = m.add(1);
    frame(fd, {{EV_KEY, BTN_A, 1}});
    Prop remap("remap_btn", "304:307");
    m.changeRules();
    EXPECT((m.mPads[1].down == std::set<int>{BTN_X}));
    frame(fd, {{EV_KEY, BTN_A, 0}});
    m.handleInputEvent(fd);
    EXPECT(m.mPads[1].down.empty());
}

static void aHeldComboAndChangesOfRules(const char* keptBack) {
    Prop combo("combo_map", "304+305=310");   // A+B -> TL
    Prop blacklist("blacklist_pass", keptBack);
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    auto hold = [&](int value) {
        frame(fd, {{EV_KEY, BTN_A, value}});
        frame(fd, {{EV_KEY, BTN_B, value}});
        m.handleInputEvent(fd);
    };
    hold(1);
    EXPECT((pad.down == std::set<int>{BTN_TL}));
    Prop other("remap_btn", "307:308");       // X: not one of the combo's
    m.changeRules();
    EXPECT((pad.down == std::set<int>{BTN_TL}) && pad.releases[BTN_TL] == 0);
    hold(0);
    EXPECT(pad.down.empty());
    hold(1);
    EXPECT((pad.down == std::set<int>{BTN_TL}));
    Prop another("combo_map", "304+305=311");
    m.changeRules();
    EXPECT(pad.down.empty());
    hold(0);
    hold(1);
    EXPECT((pad.down == std::set<int>{BTN_TR}));
}

static void anAxisButtonWhileItsRuleChanges() {
    Prop first("axis_btn", "0:311:80:60:b");   // the stick to the right presses TR too
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_ABS, ABS_X, 32767}});
    m.handleInputEvent(fd);
    EXPECT((pad.down == std::set<int>{BTN_TR}) && pad.axes[ABS_X] == 32767);
    Prop second("axis_btn", "0:310:80:60:h");  // it presses TL, and is no stick
    m.changeRules();
    EXPECT((pad.down == std::set<int>{BTN_TL}) && pad.axes[ABS_X] == 0);
    frame(fd, {{EV_ABS, ABS_X, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.down.empty());
}

static void anAxisRemapWhileItsRuleChanges() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_ABS, ABS_X, 32767}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 32767);
    {
        Prop remap("remap_axis", "0:3");   // the left stick's X moves the right one's
        m.changeRules();
        EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_Z] == 32767);
    }
    m.changeRules();
    EXPECT(pad.axes[ABS_X] == 32767 && pad.axes[ABS_Z] == 0);
}

static void theDpadSwapUnderAnAxisRemapThatStays() {
    Prop remap("remap_axis", "4:0");   // the right stick's Y moves the left stick's X too
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_RZ, 32896}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 32767);
    Prop dpad("analog_to_dpad", "1");
    m.changeRules();
    EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_HAT0X] == 1);
    frame(fd, {{EV_ABS, ABS_X, 0}, {EV_ABS, ABS_RZ, 32768}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_HAT0X] == 0);
}

static void aStickTheNewRulesReadAsZeroIsLetGoOf() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_ABS, ABS_X, 14000}});   // under half travel: no press of the D-pad
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 14000);
    Prop dpad("analog_to_dpad", "1");
    Prop back("remap_axis", "16:0");       // and the D-pad's axis moves the stick
    m.changeRules();
    EXPECT(pad.axes[ABS_X] == 0);
}

static void noAxisRemapWhileTheSticksAreCalibrated() {
    Prop remap("remap_axis", "0:3");
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    auto wizard = [&](const char* open) {
        android::base::SetProperty("sys.gammaos.gamepad.calibrating", open);
        m.followCalibrating();   // as run() does before a pad's events
    };
    frame(fd, {{EV_ABS, ABS_X, 32767}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_Z] == 32767);
    wizard("1");   // opened and closed with the stick pushed
    EXPECT(pad.axes[ABS_X] == 32767 && pad.axes[ABS_Z] == 0);
    wizard("0");
    EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_Z] == 32767);
    frame(fd, {{EV_ABS, ABS_X, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_X] == 0 && pad.axes[ABS_Z] == 0);
}

static void theDpadSwapWhileControlsAreHeld() {
    GamepadManager m;
    for (int slot : {1, 2}) {
        const int fd = m.add(slot);
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_HAT0X, -1}, {EV_ABS, ABS_GAS, 255}});
        m.handleInputEvent(fd);
        EXPECT(m.mPads[slot].axes[ABS_HAT0X] == -1);
    }
    auto theRestStays = [&] {   // no other button and no trigger comes up
        for (int slot : {1, 2}) {
            EXPECT(m.mPads[slot].down.count(BTN_A) == 1 && m.mPads[slot].releases[BTN_A] == 0);
            EXPECT(m.mPads[slot].presses[BTN_A] == 1 && m.mPads[slot].axes[ABS_GAS] == 32767);
        }
        EXPECT(m.mTriggerKeys->down.size() == 1);
    };
    {
        Prop swap("dpad_to_analog", "1");
        m.changeRules();
        for (int slot : {1, 2}) EXPECT(m.mPads[slot].axes[ABS_HAT0X] == 0 && m.mPads[slot].axes[ABS_X] == -32767);
        theRestStays();
    }
    m.changeRules();
    for (int slot : {1, 2}) EXPECT(m.mPads[slot].axes[ABS_HAT0X] == -1 && m.mPads[slot].axes[ABS_X] == 0);
    theRestStays();
}

static void aHeldStickIsNotUndoneByTheDpadOnIt() {
    Prop both("dpad_to_analog", "1");   // the hat and the stick both go out as the left stick
    GamepadManager m;
    const int fd = m.add(1);
    frame(fd, {{EV_ABS, ABS_X, 32767}});
    m.handleInputEvent(fd);
    moveAbout(fd);
    EXPECT(gammapad::gDropped > 0);
    m.handleInputEvent(fd);
    EXPECT(m.mPads[1].axes[ABS_X] == 32767);
}

static void aChangeOfNoRuleLeavesHeldButtonsAlone() {
    GamepadManager m;
    const int fd = m.add(1);
    frame(fd, {{EV_KEY, BTN_A, 1}});
    m.handleInputEvent(fd);
    const int written = m.mPads[1].written;
    Prop slower("global_sensitivity", "-1");
    m.changeRules();
    EXPECT(m.mPads[1].down.count(BTN_A) == 1 && m.mPads[1].written == written);
}

static void aNodeThatIsGoneTakesItsMemberWithIt() {
    GamepadManager m;
    const int one = m.add(1), two = m.add(2);
    frame(two, {{EV_KEY, BTN_A, 1}});
    m.handleInputEvent(two);
    gNodes[one].gone = true;
    Prop remap("remap_btn", "304:307");
    m.changeRules();
    EXPECT(m.mMembers.size() == 1 && m.mDevices.count(one) == 0 && m.mPendingRescanPaths.size() == 1);
    EXPECT(m.mPads[2].down.empty());
}

// ---- mouse mode and the screen mapper ----
static bool centred(const gammapad::VirtualGamepad& pad) {
    return std::all_of(pad.axes.begin(), pad.axes.end(), [](const auto& axis) { return axis.second == 0; });
}

static void whatIsHeldAsAModeStartsIsLetGoOfOnce() {
    for (bool mouse : {true, false}) {
        GamepadManager m;
        const int fd = m.add(1);
        auto& pad = m.mPads[1];
        auto& mode = mouse ? *m.mMouseMode : *m.mScreenMapMode;
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_GAS, 255}, {EV_ABS, ABS_HAT0X, -1}});
        m.handleInputEvent(fd);
        EXPECT(pad.down.count(BTN_A) == 1 && !centred(pad));
        m.turn(mode, true);
        EXPECT(pad.down.empty() && pad.releases[BTN_A] == 1 && centred(pad));
        EXPECT(mode.axes[ABS_X] == 32767 && mode.presses == 0);   // the mode has the stick, not a press
        frame(fd, {{EV_KEY, BTN_A, 0}, {EV_ABS, ABS_X, 0}, {EV_ABS, ABS_GAS, 0}, {EV_ABS, ABS_HAT0X, 0}});
        m.handleInputEvent(fd);
        m.turn(mode, false);
        EXPECT(pad.down.empty() && centred(pad) && pad.releases[BTN_A] == 1);
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_HAT0X, -1}});
        m.handleInputEvent(fd);
        EXPECT(pad.presses[BTN_A] == 2 && pad.axes[ABS_HAT0X] == -1);
    }
}

static void whatIsHeldAsAModeEnds() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    frame(fd, {{EV_KEY, BTN_A, 1}});   // held all the time
    m.handleInputEvent(fd);
    m.turn(*m.mMouseMode, true);
    frame(fd, {{EV_KEY, BTN_B, 1}, {EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_GAS, 255}, {EV_ABS, ABS_HAT0X, -1}});
    m.handleInputEvent(fd);
    EXPECT(pad.down.empty() && centred(pad));
    m.turn(*m.mMouseMode, false);
    // The stick, the trigger and the D-pad are where they are; a button is no press.
    EXPECT(pad.axes[ABS_X] == 32767 && pad.axes[ABS_GAS] == 32767 && pad.axes[ABS_HAT0X] == -1);
    EXPECT(pad.down.empty() && pad.presses[BTN_A] == 1 && pad.presses[BTN_B] == 0);
    frame(fd, {{EV_KEY, BTN_A, 0}, {EV_KEY, BTN_B, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.down.empty() && pad.releases[BTN_A] == 1 && pad.releases[BTN_B] == 0);
    frame(fd, {{EV_KEY, BTN_A, 1}, {EV_KEY, BTN_B, 1}});
    m.handleInputEvent(fd);
    EXPECT(pad.presses[BTN_A] == 2 && pad.presses[BTN_B] == 1);
}

static void aStickThatPressesAButtonAcrossAMode() {
    Prop rule("axis_btn", "16:311:80:60:h");   // the D-pad to the right is TR
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    auto push = [&](int value) {
        frame(fd, {{EV_ABS, ABS_HAT0X, value}});
        m.handleInputEvent(fd);
    };
    push(1);
    EXPECT((pad.down == std::set<int>{BTN_TR}));
    m.turn(*m.mMouseMode, true);
    EXPECT(pad.down.empty());
    push(0);
    m.turn(*m.mMouseMode, false);
    push(1);
    EXPECT((pad.down == std::set<int>{BTN_TR}) && pad.presses[BTN_TR] == 2);   // this press is not lost
    m.turn(*m.mMouseMode, true);
    m.turn(*m.mMouseMode, false);   // held all the time: no press by itself
    EXPECT(pad.down.empty() && pad.presses[BTN_TR] == 2 && pad.axes[ABS_HAT0X] == 0);
    push(0);
    push(1);
    EXPECT((pad.down == std::set<int>{BTN_TR}) && pad.presses[BTN_TR] == 3);
}

static void aButtonOnATriggerAcrossAMode() {
    Prop pull("btn_axis", "310:9");   // TL -> the right trigger
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    auto press = [&](int value) {
        frame(fd, {{EV_KEY, BTN_TL, value}});
        m.handleInputEvent(fd);
    };
    press(1);
    EXPECT(pad.axes[ABS_GAS] == 32767);
    m.turn(*m.mMouseMode, true);
    EXPECT(pad.axes[ABS_GAS] == 0);
    m.turn(*m.mMouseMode, false);
    frame(fd, {{EV_ABS, ABS_GAS, 10}});   // the trigger's own event brings no pull of the held button
    m.handleInputEvent(fd);
    EXPECT(pad.axes[ABS_GAS] < 2000);
    press(0);
    press(1);
    EXPECT(pad.axes[ABS_GAS] == 32767);
}

static void anL2KeyPressedInAModeAndLetGoAfterIt() {
    Prop pull("btn_axis", "312:9");
    Prop remap("remap_axis", "10:9");
    GamepadManager m;
    m.mTransformer->setAnalogTriggers(true, ABS_BRAKE, ABS_GAS);
    const int fd = m.add(1);
    m.mDevices.at(fd).discoveredKeys.insert(BTN_TL2);
    m.mDevices.at(fd).keyMap[BTN_TL2] = BTN_TL2;
    m.turn(*m.mMouseMode, true);
    frame(fd, {{EV_KEY, BTN_TL2, 1}});
    m.handleInputEvent(fd);
    m.turn(*m.mMouseMode, false);
    frame(fd, {{EV_KEY, BTN_TL2, 0}});
    m.handleInputEvent(fd);
    EXPECT(centred(m.mPads[1]));
}

static void aRemappedTriggersPolicyKeyAcrossAMode() {
    Prop remap("remap_axis", "9:10");   // the right trigger is the left one, but not in the mode
    GamepadManager m;
    const int fd = m.add(1);
    auto pull = [&](int value) {
        frame(fd, {{EV_ABS, ABS_GAS, value}});
        m.handleInputEvent(fd);
    };
    auto& keys = m.mTriggerKeys->down;
    pull(255);
    const std::set<int> left = keys;
    EXPECT(left.size() == 1);
    m.turn(*m.mMouseMode, true);
    EXPECT(keys.size() == 1 && keys != left);
    m.turn(*m.mMouseMode, false);
    EXPECT(keys == left);
    pull(0);
    EXPECT(keys.empty());
    m.turn(*m.mMouseMode, true);
    pull(255);
    m.turn(*m.mMouseMode, false);
    pull(0);
    EXPECT(keys.empty());
}

static void aModeStartingInAChordRunsNoHotkeyTwice() {
    GamepadManager m;
    const int fd = m.add(1);
    m.mDevices.at(fd).discoveredKeys.insert(BTN_MODE);
    auto send = [&](int type, int code, int value) {
        frame(fd, {{type, code, value}});
        m.handleInputEvent(fd);
    };
    send(EV_KEY, BTN_MODE, 1);
    send(EV_ABS, ABS_GAS, 255);   // fast forward, once the trigger is let go
    for (bool on : {true, false}) {
        m.turn(*m.mMouseMode, on);
        EXPECT(m.mTriggerKeys->down.size() == 1 && m.mTriggerKeys->releases == 0);
    }
    send(EV_ABS, ABS_GAS, 0);
    EXPECT(m.mTriggerKeys->down.empty() && m.mTriggerKeys->releases == 1);
}

static void theSystemsKeysAreNotMouseModes() {
    for (int key : {static_cast<int>(KEY_BACK), static_cast<int>(BTN_MODE), static_cast<int>(KEY_VOLUMEUP)}) {
        GamepadManager m;
        const int fd = m.add(1);
        auto& pad = m.mPads[1];
        m.mDevices.at(fd).discoveredKeys.insert(key);
        auto press = [&](int code, int value) {
            frame(fd, {{EV_KEY, code, value}});
            m.handleInputEvent(fd);
        };
        press(key, 1);
        press(BTN_A, 1);
        m.turn(*m.mMouseMode, true);   // Back held for Nano stays held, and lets go when the player does
        EXPECT((pad.down == std::set<int>{key}) && pad.releases[key] == 0);
        press(key, 0);
        EXPECT(pad.down.empty() && pad.releases[key] == 1);
        press(key, 1);
        EXPECT((pad.down == std::set<int>{key}) && pad.presses[key] == 2);
        press(key, 0);
        press(BTN_B, 1);
        EXPECT(pad.down.empty() && m.mMouseMode->held.count(BTN_B) == 1);
    }
}

static void aButtonPressedWithTheFunctionButtonIsNoModes() {
    for (int key : {static_cast<int>(KEY_BACK), static_cast<int>(BTN_MODE), static_cast<int>(KEY_F10)}) {
        for (bool mouse : {true, false}) {
            GamepadManager m;
            const int fd = m.add(1);
            auto& pad = m.mPads[1];
            auto& mode = mouse ? *m.mMouseMode : *m.mScreenMapMode;
            m.mDevices.at(fd).discoveredKeys.insert(key);
            m.mScreenMapMode->only = {{EV_KEY, BTN_TR}, {EV_KEY, BTN_A}};
            m.turn(mode, true);
            auto press = [&](int code, int value) {
                frame(fd, {{EV_KEY, code, value}});
                m.handleInputEvent(fd);
            };
            press(key, 1);
            press(BTN_TR, 1);
            EXPECT((pad.down == std::set<int>{key, BTN_TR}) && mode.held.count(BTN_TR) == 0);
            press(BTN_TR, 0);
            press(key, 0);
            EXPECT(pad.down.empty() && pad.releases[BTN_TR] == 1 && mode.held.empty());
            // Let go in the other order, and one that was the mode's before.
            press(BTN_A, 1);
            press(key, 1);
            press(BTN_TR, 1);
            press(key, 0);
            EXPECT((pad.down == std::set<int>{BTN_TR}) && mode.held.count(BTN_A) == 1);
            press(BTN_TR, 0);
            press(BTN_A, 0);
            EXPECT(pad.down.empty() && mode.held.empty() && pad.presses[BTN_A] == 0);
            press(BTN_TR, 1);   // on its own it is the mode's again
            EXPECT(pad.down.empty() && mode.held.count(BTN_TR) == 1);
        }
    }
}

// The function button and Select is one hotkey, also with a Start held that a mode has.
static void aModesButtonIsNotPressedAgainUnderTheFunctionButton() {
    for (int key : {static_cast<int>(BTN_MODE), static_cast<int>(KEY_F10)}) {
        for (int held : {BTN_START, BTN_SELECT}) {
            for (bool mouse : {true, false}) {
                const int other = held == BTN_START ? BTN_SELECT : BTN_START;
                GamepadManager m;
                const int fd = m.add(1);
                auto& pad = m.mPads[1];
                auto& mode = mouse ? *m.mMouseMode : *m.mScreenMapMode;
                m.mDevices.at(fd).discoveredKeys.insert(key);
                m.mScreenMapMode->only = {{EV_KEY, held}};
                m.turn(mode, true);
                auto press = [&](int code, int value) {
                    frame(fd, {{EV_KEY, code, value}});
                    m.handleInputEvent(fd);
                };
                press(held, 1);
                press(key, 1);
                press(other, 1);
                EXPECT((pad.down == std::set<int>{key, other}) && (mode.held == std::set<int>{held}));
                for (int code : {other, held, key}) press(code, 0);
                EXPECT(pad.down.empty() && mode.held.empty() && pad.presses[held] == 0);
            }
        }
    }
}

static void theHotkeyComboInMouseMode() {
    for (int first : {BTN_SELECT, BTN_START}) {
        const int second = first == BTN_SELECT ? BTN_START : BTN_SELECT;
        GamepadManager m;
        const int fd = m.add(1);
        auto& pad = m.mPads[1];
        auto& mode = *m.mMouseMode;
        m.turn(mode, true);
        auto press = [&](int code, int value) {
            frame(fd, {{EV_KEY, code, value}});
            m.handleInputEvent(fd);
        };
        press(first, 1);
        EXPECT(pad.down.empty() && mode.held.count(first) == 1);
        press(second, 1);
        press(BTN_TR, 1);
        EXPECT((pad.down == std::set<int>{BTN_SELECT, BTN_START, BTN_TR}) && mode.held.count(BTN_TR) == 0);
        press(BTN_TR, 0);
        press(first, 0);
        // The combo goes on until both are let go (CU-HOTKEY-HOLD-1): B is the pad's, where PhoneWindowManager keeps it
        // from the game, and the button let go is not pressed again there.
        press(BTN_B, 1);
        EXPECT((pad.down == std::set<int>{second, BTN_B}) && mode.held.empty());
        press(second, 0);
        press(BTN_B, 0);
        EXPECT(pad.down.empty() && mode.held.empty());
        press(BTN_B, 1);   // the combo is over
        EXPECT(pad.down.empty() && (mode.held == std::set<int>{BTN_B}));
        press(BTN_B, 0);
        press(BTN_SELECT, 1);   // Select + R1 is mouse mode's own
        press(BTN_TR, 1);
        EXPECT(pad.down.empty() && (mode.held == std::set<int>{BTN_SELECT, BTN_TR}));
    }
}

static void theHotkeyComboWithTheScreenMapper() {
    for (bool both : {false, true}) {
        for (int first : {BTN_SELECT, BTN_START}) {
            const int second = first == BTN_SELECT ? BTN_START : BTN_SELECT;
            GamepadManager m;
            const int fd = m.add(1);
            auto& pad = m.mPads[1];
            auto& mode = *m.mScreenMapMode;
            mode.only = {{EV_KEY, BTN_START}, {EV_KEY, BTN_TR}};
            if (both) mode.only.insert({EV_KEY, BTN_SELECT});
            m.turn(mode, true);
            auto press = [&](int code, int value) {
                frame(fd, {{EV_KEY, code, value}});
                m.handleInputEvent(fd);
            };
            press(first, 1);
            EXPECT(mode.held.size() + pad.down.size() == 1);
            press(second, 1);
            EXPECT((pad.down == std::set<int>{BTN_SELECT, BTN_START}) && mode.held.empty());   // the finger is up
            press(BTN_TR, 1);
            EXPECT((pad.down == std::set<int>{BTN_SELECT, BTN_START, BTN_TR}) && mode.held.empty());
            for (int code : {static_cast<int>(BTN_TR), first, second}) press(code, 0);
            EXPECT(pad.down.empty() && pad.presses[first] == 1 && pad.releases[first] == 1);
            press(BTN_START, 1);
            EXPECT(pad.down.empty() && mode.held.count(BTN_START) == 1);   // on its own it is the mapper's again
        }
    }
}

// Mouse mode over the screen mapper: Android sees each button of a hotkey let go of, though mouse mode takes the SYNs.
static void aHotkeyWithBothModesOn() {
    std::vector<int> order = {BTN_TR, BTN_SELECT, BTN_START};
    do {
        GamepadManager m;
        const int fd = m.add(1);
        auto& pad = m.mPads[1];
        for (int code : order) m.mScreenMapMode->only.insert({EV_KEY, code});
        m.turn(*m.mScreenMapMode, true);
        m.turn(*m.mMouseMode, true);
        auto press = [&](int code, int value) {
            frame(fd, {{EV_KEY, code, value}});
            m.handleInputEvent(fd);
        };
        for (int code : {BTN_START, BTN_SELECT, BTN_TR}) press(code, 1);
        EXPECT((pad.down == std::set<int>{BTN_TR, BTN_SELECT, BTN_START}) && !pad.unread);
        for (int code : order) {
            press(code, 0);
            EXPECT(pad.down.count(code) == 0 && !pad.unread);
        }
    } while (std::next_permutation(order.begin(), order.end()));
}

// Select + R1 held for mouse mode ends with a hotkey's press that mouse mode is not told of.
static void theEmulatorsMenuEndsMouseModesCombo() {
    for (int last : {BTN_START, BTN_TL}) {
        GamepadManager m;
        const int fd = m.add(1);
        m.mScreenMapMode->only = {{EV_KEY, BTN_A}};
        if (last == BTN_TL) m.mScreenMapMode->only.insert({EV_KEY, BTN_START});
        m.turn(*m.mScreenMapMode, true);
        auto press = [&](int code) {
            frame(fd, {{EV_KEY, code, 1}});
            m.handleInputEvent(fd);
        };
        for (int code : {BTN_TR, BTN_SELECT, last == BTN_TL ? BTN_START : BTN_TL}) press(code);
        const int before = m.mMouseMode->lost;
        EXPECT(before == (last == BTN_TL ? 1 : 0));   // Start + Select is the hotkey combo, R1 held or not
        press(last);
        EXPECT((m.mPads[1].down == std::set<int>{BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) && m.mMouseMode->lost == before + 1);
    }
}

// L1 + R1 + Start + Select, the emulator's own menu: in any order, whatever the hotkey combo is.
static void theEmulatorsMenuInAMode() {
    const int combos[][2] = {{BTN_SELECT, BTN_START}, {BTN_THUMBL, BTN_THUMBR}, {0, 0}};
    std::vector<int> order = {BTN_TL, BTN_TR, BTN_SELECT, BTN_START};   // sorted: next_permutation has all 24
    const std::set<int> four(order.begin(), order.end());
    do {
        for (const auto& combo : combos) {
            for (bool mouse : {true, false}) {
                GamepadManager m;
                m.mTriggerGate.setCombo(combo[0], combo[1]);
                const int fd = m.add(1);
                auto& pad = m.mPads[1];
                auto& mode = mouse ? *m.mMouseMode : *m.mScreenMapMode;
                for (int code : order) m.mScreenMapMode->only.insert({EV_KEY, code});
                m.turn(mode, true);
                auto press = [&](int code, int value) {
                    frame(fd, {{EV_KEY, code, value}});
                    m.handleInputEvent(fd);
                };
                for (int code : order) press(code, 1);
                EXPECT(pad.down == four && mode.held.empty());
                for (int code : order) press(code, 0);
                EXPECT(pad.down.empty());
                for (int code : order) EXPECT(pad.presses[code] == 1 && pad.releases[code] == 1);
                press(BTN_TL, 1);
                EXPECT(pad.down.empty() && (mode.held == std::set<int>{BTN_TL}));
            }
        }
    } while (std::next_permutation(order.begin(), order.end()));
}

static void nanosMenuHasThePadWithAModeOn() {
    for (const char* prop : {"sys.gammaos.nano.drop_input", "sys.gammaos.nano.rescue_active"}) {
        for (bool mouse : {true, false}) {
            GamepadManager m;
            const int fd = m.add(1);
            auto& pad = m.mPads[1];
            auto& mode = mouse ? *m.mMouseMode : *m.mScreenMapMode;
            auto send = [&](int type, int code, int value) {
                frame(fd, {{type, code, value}});
                m.handleInputEvent(fd);
                m.followModes();
            };
            m.turn(mode, true);
            send(EV_KEY, BTN_A, 1);
            send(EV_ABS, ABS_X, 32767);
            EXPECT(pad.down.empty() && centred(pad) && mode.held.count(BTN_A) == 1);
            android::base::SetProperty(prop, "1");
            send(EV_ABS, ABS_HAT0X, -1);   // the first press is the menu's, before anything woke run()
            EXPECT(pad.axes[ABS_HAT0X] == -1 && mode.lost == 1 && mode.held.empty() && mode.axes.empty());
            EXPECT(pad.axes[ABS_X] == 32767 && pad.down.empty() && mode.on);
            send(EV_KEY, BTN_A, 0);
            send(EV_KEY, BTN_A, 1);
            EXPECT((pad.down == std::set<int>{BTN_A}) && mode.held.empty());
            m.menu(prop, false);
            EXPECT(pad.down.empty() && pad.releases[BTN_A] == 1 && centred(pad));
            EXPECT(mode.axes[ABS_X] == 32767 && mode.axes[ABS_HAT0X] == -1 && mode.held.empty());
            send(EV_KEY, BTN_A, 0);
            send(EV_KEY, BTN_A, 1);
            EXPECT(pad.down.empty() && pad.releases[BTN_A] == 1 && mode.held.count(BTN_A) == 1);
        }
    }
}

// Dual Screen: a menu that takes touch only leaves the pad to the game, and so to its mode, from the start.
static void aMenuOfTouchOnlyLeavesTheModeAlone() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& mode = *m.mMouseMode;
    m.turn(mode, true);
    frame(fd, {{EV_KEY, BTN_A, 1}});   // a drag
    m.handleInputEvent(fd);
    const char* const overlay = "sys.gammaos.nano.show_overlay";
    const char* const touchOnly = "sys.gammaos.nano.touch_only";
    const char* const drop = "sys.gammaos.nano.drop_input";
    m.menu(overlay, true);   // first, and touch_only once the menu is prepared (NanoMenu::overlayShow)
    m.menu(touchOnly, true);
    frame(fd, {{EV_KEY, BTN_B, 1}});
    m.handleInputEvent(fd);
    EXPECT(m.mPads[1].down.empty() && (mode.held == std::set<int>{BTN_A, BTN_B}) && mode.lost == 0);
    m.menu(touchOnly, false);
    m.menu(overlay, false);
    EXPECT(mode.lost == 0);
    m.menu(overlay, true);   // one that takes the pad keeps it as the gate opens for the game's Esc
    m.menu(drop, true);
    m.menu(drop, false);
    EXPECT(mode.lost == 1 && !m.mouseModeOn());
    m.menu(overlay, false);
    EXPECT(m.mouseModeOn());
}

static void theScreenMapperTakesOnlyItsOwn() {
    GamepadManager m;
    const int fd = m.add(1);
    auto& pad = m.mPads[1];
    m.mScreenMapMode->only = {{EV_KEY, BTN_A}, {EV_ABS, ABS_HAT0X}};
    frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_HAT0X, 1}});
    m.handleInputEvent(fd);
    m.turn(*m.mScreenMapMode, true);
    EXPECT(pad.down.empty() && pad.axes[ABS_HAT0X] == 0);
    EXPECT(pad.axes[ABS_X] == 32767);   // not mapped: the game has it still
    frame(fd, {{EV_KEY, BTN_A, 0}, {EV_ABS, ABS_HAT0X, 0}});
    frame(fd, {{EV_KEY, BTN_B, 1}});
    m.handleInputEvent(fd);
    EXPECT((pad.down == std::set<int>{BTN_B}) && pad.axes[ABS_HAT0X] == 0);
    // Another mapping takes B while it is down: its release still goes out.
    m.mScreenMapMode->only = {{EV_KEY, BTN_B}};
    frame(fd, {{EV_KEY, BTN_B, 0}});
    m.handleInputEvent(fd);
    EXPECT(pad.down.empty());
}

static void twoPadsOfPlayerOneAndOneOfPlayerTwo() {
    GamepadManager m;
    const int one = m.add(1), two = m.add(2), three = m.add(3);
    auto& merged = m.mMembers.at(43);   // the third pad is player 1's too
    merged.slot = 1;
    merged.source->setSlot(1);
    for (int fd : {one, two, three}) {
        frame(fd, {{EV_KEY, BTN_A, 1}, {EV_ABS, ABS_X, 32767}});
        m.handleInputEvent(fd);
    }
    const int written = m.mPads[2].written;
    m.turn(*m.mMouseMode, true);
    EXPECT(m.mPads[1].down.empty() && centred(m.mPads[1]));
    EXPECT(m.mPads[2].down.count(BTN_A) == 1 && m.mPads[2].written == written);
    for (int fd : {one, three}) {
        frame(fd, {{EV_KEY, BTN_A, 0}, {EV_ABS, ABS_X, 0}});
        m.handleInputEvent(fd);
    }
    m.turn(*m.mMouseMode, false);
    EXPECT(m.mPads[1].down.empty() && centred(m.mPads[1]));
    const int before = m.mPads[1].written;
    m.followModes();   // nothing changed: nothing is written
    EXPECT(m.mPads[1].written == before && m.mPads[2].written == written);
}

// ---- random sequences ----
// Rules of every kind change while controls are held, the stick wizard opens and closes, mouse mode starts and ends,
// Nano's menu opens and closes, the function button is held, events wait unread or are lost. At the end everything is
// let go: no button is down then and no axis is pushed. With no rules the pad's own state goes out, after every step.
// mt19937 and %, no library distribution: the same sequences on every machine.
struct Step {
    // e: an event; q: one not read yet; l: one that is lost; w: the stick wizard; m: mouse mode; o: Nano's menu;
    // f: the function button; r: other rules
    char what = 'e';
    int pad = 0;       // the slot of the pad
    gammapad::Ev ev = {0, 0, 0};
    std::map<std::string, std::string> rules;
};
struct Sequence {
    bool axesOnly = false;   // the virtual pad has trigger axes only: L2 is a full pull
    std::vector<int> slots;
    std::vector<Step> steps;
};
static const char* const kRuleNames[] = {"remap_btn",      "remap_axis",     "btn_axis",       "axis_btn", "combo_map",
                                         "blacklist_pass", "analog_to_dpad", "dpad_to_analog", "abxy_swap"};
static const std::vector<int> kPadKeys = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TL2};
static const std::vector<int> kPadAxes = {ABS_X, ABS_Y, ABS_RZ, ABS_GAS, ABS_HAT0X};

struct Dice {
    std::mt19937 engine;
    explicit Dice(unsigned seed) : engine(seed) {}
    int roll(int sides) { return static_cast<int>(engine() % static_cast<unsigned>(sides)); }
    int of(const std::vector<int>& list) { return list[static_cast<size_t>(roll(static_cast<int>(list.size())))]; }
};

// One statement per throw: the order in which an expression's parts are worked out is the compiler's.
static std::string aRule(Dice& dice, const std::string& name, const std::vector<int>& keys,
                         const std::vector<int>& axes) {
    if (name == "remap_axis") {
        const int from = dice.of(axes);
        const int to = dice.of(axes);
        return std::to_string(from) + ":" + std::to_string(to);
    }
    if (name == "axis_btn") {
        const int axis = dice.of(axes);
        const int key = dice.of(keys);
        const char* const percent = dice.roll(3) == 0 ? ":-50:40:" : ":50:40:";
        const char* const mode = dice.roll(2) == 0 ? "h" : "b";
        return std::to_string(axis) + ":" + std::to_string(key) + percent + mode;
    }
    if (name == "combo_map") {
        const size_t first = static_cast<size_t>(dice.roll(static_cast<int>(keys.size())));
        return std::to_string(keys[first]) + "+" + std::to_string(keys[(first + 1) % keys.size()]) + "=" +
               std::to_string(keys[(first + 2) % keys.size()]);
    }
    if (name == "btn_axis") {   // one button, or two that ABXY Swap or a remap may exchange, on one axis
        const int axis = dice.of(axes);
        const char* const full = dice.roll(4) == 0 ? ":20000" : ":32767";
        const char* const keep = dice.roll(4) == 0 ? ":1" : "";
        const std::string to = ":" + std::to_string(axis) + (axis == ABS_HAT0X ? ":1" : full) + keep;
        const std::string one = std::to_string(keys[0]) + to;
        return dice.roll(2) == 0 ? one + "," + std::to_string(keys[1]) + to : one;
    }
    const int key = dice.of(keys);
    if (name == "remap_btn") return std::to_string(key) + ":" + std::to_string(dice.of(keys));
    return name == "blacklist_pass" ? std::to_string(key) : "1";
}

static Sequence aSequence(Dice& dice, bool withRules) {
    static const std::vector<std::vector<int>> keySets = {
            {BTN_A, BTN_B, BTN_TL2}, {BTN_A, BTN_B, BTN_TL}, {BTN_X, BTN_Y, BTN_TL2}, {BTN_A, BTN_TL, BTN_TL2}};
    static const std::vector<std::vector<int>> axisSets = {
            {ABS_X, ABS_HAT0X}, {ABS_X, ABS_HAT0X}, {ABS_X, ABS_RY}, {ABS_GAS, ABS_BRAKE}, {ABS_X}};
    const std::vector<int>& keys = keySets[static_cast<size_t>(dice.roll(static_cast<int>(keySets.size())))];
    const std::vector<int>& axes = axisSets[static_cast<size_t>(dice.roll(static_cast<int>(axisSets.size())))];
    Sequence sequence;
    sequence.axesOnly = dice.roll(4) != 0;
    const int pads = dice.roll(6);
    sequence.slots = pads == 0 ? std::vector<int>{1, 2} : pads == 1 ? std::vector<int>{2} : std::vector<int>{1};
    std::vector<std::string> names;   // the kinds of rules it uses
    for (int i = 0; i < 3; ++i) names.push_back(kRuleNames[dice.roll(static_cast<int>(std::size(kRuleNames)))]);
    std::map<std::string, std::string> rules;
    const int length = 6 + dice.roll(10);
    for (int i = 0; i < length; ++i) {
        Step step;
        step.pad = dice.of(sequence.slots);
        const int kind = dice.roll(14);
        if (withRules && (i == 0 || kind < 4)) {   // the same rules but for one kind of them, or none
            step.what = 'r';
            const std::string& name = names[static_cast<size_t>(dice.roll(static_cast<int>(names.size())))];
            if (dice.roll(6) == 0) {
                rules.clear();
            } else if (rules.count(name) != 0 && dice.roll(2) == 0) {
                rules.erase(name);
            } else {
                rules[name] = aRule(dice, name, keys, axes);
                const bool list = name == "remap_btn" || name == "remap_axis" || name == "axis_btn";
                if (list && dice.roll(2) == 0) rules[name] += "," + aRule(dice, name, keys, axes);
            }
            step.rules = rules;
        } else if (kind == 4 || kind == 7 || kind > 11) {
            step.what = kind == 4 ? 'w' : kind == 7 ? 'm' : kind == 12 ? 'o' : 'f';
            step.ev.value = dice.roll(2);
            if (step.what == 'f') step.ev = {EV_KEY, BTN_MODE, step.ev.value};
        } else {
            step.what = kind == 5 ? 'l' : kind == 6 ? 'q' : 'e';
            if (dice.roll(2) == 0) {
                step.ev = {EV_KEY, dice.of(keys), 0};
                step.ev.value = dice.roll(3) != 0 ? 1 : 0;
            } else {
                int axis = dice.of(axes);
                if (axis == ABS_RY) axis = ABS_RZ;                              // the right stick, as the rules name it
                if (axis == ABS_BRAKE) axis = ABS_GAS;                          // L2 is a key here
                const int push = dice.roll(3);                                  // 0: at rest
                const int stick = push == 0 ? 0 : push == 1 ? 32767 : -15000;   // the second under half travel
                step.ev = {EV_ABS, axis, stick};
                if (axis == ABS_RZ) step.ev.value = stick + 32768;
                if (axis == ABS_GAS) step.ev.value = push == 0 ? 0 : push == 1 ? 255 : 90;
                if (axis == ABS_HAT0X) step.ev.value = push == 0 ? 0 : push == 1 ? 1 : -1;
            }
        }
        sequence.steps.push_back(step);
    }
    return sequence;
}

static void setRules(const std::map<std::string, std::string>& rules) {
    for (const char* name : kRuleNames) {
        const auto rule = rules.find(name);
        const std::string value = rule == rules.end() ? "" : rule->second;
        android::base::SetProperty(std::string("persist.gammaos.gamepad.") + name, value);
    }
}

// What a pad with no rules must show and does not: "" when it is the pad's own state.
static std::string notItsOwn(const gammapad::Node& node, const gammapad::VirtualGamepad& pad, bool axesOnly) {
    std::set<int> keys = node.keys;
    std::map<int, int> axes;
    if (axesOnly) axes[ABS_BRAKE] = keys.erase(BTN_TL2) != 0 ? 32767 : 0;
    for (const auto& [code, info] : node.abs) {
        if (code == ABS_RZ && info.value == 0) continue;   // it has not moved yet
        axes[code] = code == ABS_RZ ? info.value - 32768 : code == ABS_GAS ? info.value * 32767 / 255 : info.value;
    }
    if (pad.down != keys) return "other buttons than the pad's";
    for (const auto& [code, value] : axes) {
        const auto shown = pad.axes.find(code);
        const int now = shown == pad.axes.end() ? 0 : shown->second;
        if (now != value) return "axis " + std::to_string(code) + " reads " + std::to_string(now);
    }
    return "";
}

// What is wrong after SEQUENCE: "" when nothing is.
static std::string wrongAfter(const Sequence& sequence) {
    setRules({});
    android::base::SetProperty("sys.gammaos.gamepad.calibrating", "0");
    android::base::SetProperty("sys.gammaos.nano.drop_input", "0");
    GamepadManager m;
    if (sequence.axesOnly) m.mTransformer->setAnalogTriggers(true, ABS_BRAKE, ABS_GAS);
    std::map<int, int> fds;   // by slot
    for (int slot : sequence.slots) {
        const int fd = m.add(slot);
        for (int key : {BTN_TL2, BTN_MODE}) {
            m.mDevices.at(fd).discoveredKeys.insert(key);
            m.mDevices.at(fd).keyMap[key] = key;
        }
        fds[slot] = fd;
    }
    auto readPad = [&m](int fd) {   // as run() does
        m.followCalibrating();
        m.handleInputEvent(fd);
        m.followModes();
    };
    auto holds = [&m] {   // but for a button pressed with the function button, which is a hotkey
        const auto& pad = m.mPads[1];
        return pad.down.count(BTN_MODE) == 0 && !(pad.down.empty() && centred(pad));
    };
    bool ruled = false;
    for (const Step& step : sequence.steps) {
        const int fd = fds.at(step.pad);
        if (step.what == 'r') {
            ruled = true;
            setRules(step.rules);
            m.changeRules();
            continue;
        }
        if (step.what == 'w') {
            android::base::SetProperty("sys.gammaos.gamepad.calibrating", step.ev.value != 0 ? "1" : "0");
            continue;
        }
        if (step.what == 'm') {
            ruled = true;   // a button held across it is not the pad's own state
            const bool was = m.mouseModeOn();
            m.turn(*m.mMouseMode, step.ev.value != 0);
            if (!was && m.mouseModeOn() && holds()) return "player 1 holds something in mouse mode";
            continue;
        }
        if (step.what == 'o') {   // seen at the next event, or at once as the property thread wakes run()
            const bool was = m.mouseModeOn();
            android::base::SetProperty("sys.gammaos.nano.drop_input", step.ev.value != 0 ? "1" : "0");
            if (step.pad == 2) continue;
            m.updateBrowserMode();
            m.followModes();
            if (!was && m.mouseModeOn() && holds()) return "player 1 holds something as the menu closes";
            continue;
        }
        if (step.what == 'f') ruled = true;   // a trigger is held back from the game in its chord
        frame(fd, {step.ev});
        if (step.what == 'q') continue;
        if (step.what == 'l') {   // the whole queue goes, as when it runs over
            auto& queue = gNodes[fd].queue;
            queue.assign(2, input_event{});
            queue[0].type = EV_SYN;
            queue[0].code = SYN_DROPPED;
            queue[1].type = EV_SYN;
            queue[1].code = SYN_REPORT;
        }
        readPad(fd);
        if (ruled) continue;
        const std::string other = notItsOwn(gNodes[fd], m.mPads[static_cast<size_t>(step.pad)], sequence.axesOnly);
        if (!other.empty()) return "with no rules " + other;
    }
    android::base::SetProperty("sys.gammaos.gamepad.calibrating", "0");
    m.menu("sys.gammaos.nano.drop_input", false);
    m.turn(*m.mMouseMode, false);
    for (const auto& [slot, fd] : fds) {
        frame(fd, {{EV_KEY, BTN_MODE, 0}});
        for (int key : kPadKeys) frame(fd, {{EV_KEY, key, 0}});
        for (int axis : kPadAxes) {
            int rest = axis == ABS_RZ ? 32768 : 0;
            const bool stick = axis == ABS_X || axis == ABS_Y || axis == ABS_RZ;
            if (stick && gNodes[fd].abs[axis].value == rest) ++rest;   // a stick at rest sends events too
            frame(fd, {{EV_ABS, axis, rest}});
        }
        readPad(fd);
    }
    for (const auto& [slot, fd] : fds) {
        const auto& pad = m.mPads[static_cast<size_t>(slot)];
        const std::string where = " in slot " + std::to_string(slot);
        if (!pad.down.empty()) return "button " + std::to_string(*pad.down.begin()) + " stays down" + where;
        for (const auto& [axis, value] : pad.axes) {
            if (std::abs(value) > (axis == ABS_HAT0X || axis == ABS_HAT0Y ? 0 : 500)) {
                return "axis " + std::to_string(axis) + " stays at " + std::to_string(value) + where;
            }
        }
    }
    return m.mTriggerKeys->down.empty() ? "" : "a policy key stays down";
}

// SEQUENCE without the steps and rules that are not needed for something to be wrong.
static Sequence shortened(Sequence sequence) {
    for (bool shorter = true; shorter;) {
        shorter = false;
        for (size_t i = sequence.steps.size(); i-- > 0;) {
            Sequence without = sequence;
            without.steps.erase(without.steps.begin() + static_cast<std::ptrdiff_t>(i));
            if (!wrongAfter(without).empty()) {
                sequence = without;
                shorter = true;
                continue;
            }
            for (const char* name : kRuleNames) {
                without = sequence;
                if (without.steps[i].rules.erase(name) == 0 || wrongAfter(without).empty()) continue;
                sequence = without;
                shorter = true;
            }
        }
    }
    return sequence;
}

static void nothingStaysPushedWhateverTheRulesDo() {
    Dice dice(9);
    int wrong = 0;
    for (int run = 0; run < 4000 && wrong < 3; ++run) {
        const Sequence sequence = aSequence(dice, run % 8 != 0);   // one in eight has no rules
        if (wrongAfter(sequence).empty()) continue;
        ++wrong;
        ++failed;
        const Sequence least = shortened(sequence);
        std::printf("FAILED random sequence %d: %s%s\n", run, wrongAfter(least).c_str(),
                    least.axesOnly ? " (trigger axes only)" : "");
        for (const Step& step : least.steps) {
            std::printf("  pad %d %c type %d code %d value %d", step.pad, step.what, step.ev.type, step.ev.code,
                        step.ev.value);
            for (const auto& [name, rule] : step.rules) std::printf(" %s=%s", name.c_str(), rule.c_str());
            std::printf("\n");
        }
    }
    setRules({});
}

int main() {
    whatWasLetGoInTheGapComesUp();
    whatIsHeldThroughTheGapStaysHeld();
    aButtonLetGoMakesNoChordWithOnePressed();
    aButtonDownAtOpenIsNoPress();
    aWaitingPadStaysSilent();
    aStickAtTheEndItReadAtOpenIsHeldOver();
    aStickFirstMovedInTheGapAndLostAgain();
    aButtonThatPullsATriggerKeepsItThroughTheGap();
    aButtonOnAStickKeepsItAgainstTheStick();
    aButtonOnAStickKeepsItAsTheStickGoesElsewhere();
    swapWhileHeld();
    remapWhileHeld();
    aPressStillQueuedGoesOutByTheNewRules();
    aHeldComboAndChangesOfRules("");
    aHeldComboAndChangesOfRules("304,305");   // A and B are for the combo only
    anAxisButtonWhileItsRuleChanges();
    anAxisRemapWhileItsRuleChanges();
    theDpadSwapUnderAnAxisRemapThatStays();
    aStickTheNewRulesReadAsZeroIsLetGoOf();
    noAxisRemapWhileTheSticksAreCalibrated();
    theDpadSwapWhileControlsAreHeld();
    aHeldStickIsNotUndoneByTheDpadOnIt();
    aChangeOfNoRuleLeavesHeldButtonsAlone();
    aNodeThatIsGoneTakesItsMemberWithIt();
    whatIsHeldAsAModeStartsIsLetGoOfOnce();
    whatIsHeldAsAModeEnds();
    aStickThatPressesAButtonAcrossAMode();
    aButtonOnATriggerAcrossAMode();
    anL2KeyPressedInAModeAndLetGoAfterIt();
    aRemappedTriggersPolicyKeyAcrossAMode();
    aModeStartingInAChordRunsNoHotkeyTwice();
    theSystemsKeysAreNotMouseModes();
    aButtonPressedWithTheFunctionButtonIsNoModes();
    aModesButtonIsNotPressedAgainUnderTheFunctionButton();
    theHotkeyComboInMouseMode();
    theHotkeyComboWithTheScreenMapper();
    aHotkeyWithBothModesOn();
    theEmulatorsMenuEndsMouseModesCombo();
    theEmulatorsMenuInAMode();
    nanosMenuHasThePadWithAModeOn();
    aMenuOfTouchOnlyLeavesTheModeAlone();
    theScreenMapperTakesOnlyItsOwn();
    twoPadsOfPlayerOneAndOneOfPlayerTwo();
    nothingStaysPushedWhateverTheRulesDo();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


# gammapad starts again in the same boot (a crash, Controller Enable off and on): GamepadManager's own first plan
# over the real planner and the slots file as it was.
PLAN = r'''
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "NanoPadMerge.h"
#include "PadSlots.h"

namespace gammapad {
static int plannerBus(int bus) { return bus; }

class GamepadManager {
public:
    struct SlotMember {
        int id = 0;
        std::string key;
        bool builtIn = false, planned = false;
        std::vector<int> nodeFds;
    };
    struct PhysicalDevice {
        int bus = 0;
        std::string phys, uniq;
    };
    std::map<int, SlotMember> mMembers;
    std::map<int, PhysicalDevice> mDevices;
    android::padmerge::PlayerPlan mPlan, mReloadPlan;
    android::padslots::SlotsFile mRestored;
    bool mRestoredValid = false, mFirstPlan = true, mReloading = false, mSlotsDirty = false;

    GamepadManager(bool merge, std::vector<android::padslots::SlotPadLine> pads, bool valid = true)
          : mPlan(merge), mRestoredValid(valid) {
        if (valid) mRestored.pads = std::move(pads);   // slotInit
    }
    static int64_t slotNowMs() { return 0; }
    void applyPlanChanges(const std::vector<android::padmerge::PlayerPlan::Change>&) {}
    void scanCompanions() {}
    void planPendingMembers();

    void add(int id, const std::string& key) {
        SlotMember member;
        member.id = id;
        member.key = key;
        member.builtIn = id == 1;
        member.nodeFds = {id};
        mMembers[id] = member;
    }
    int arrives(int id, const std::string& key) {   // later than the first plan
        add(id, key);
        planPendingMembers();
        return mPlan.playerOf(id);
    }
};

@CUT@
}  // namespace gammapad

using gammapad::GamepadManager;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static android::padslots::SlotPadLine line(int id, int player, bool manual, const std::string& key) {
    android::padslots::SlotPadLine pad;
    pad.memberId = id;
    pad.player = player;
    pad.builtIn = id == 1;
    pad.manual = manual;
    pad.waiting = player == 0;
    pad.key = key;
    return pad;
}

static void aChosenNumberComesBackWithItsPad() {
    for (bool merge : {true, false}) {
        GamepadManager m(merge, {line(1, 1, false, ""), line(2, 3, true, "aa")});
        m.add(1, "builtin");
        m.planPendingMembers();
        EXPECT(m.mPlan.playerOf(1) == 1);
        EXPECT(m.mPlan.remembered().count("aa") == 1);   // so the slots file has it too, on a seen line
        EXPECT(m.arrives(3, "aa") == 3 && m.mPlan.manualOf(3));
        EXPECT(m.arrives(4, "bb") == (merge ? 1 : 2));    // another pad: the lowest free number
    }
}

static void anAutomaticNumberComesBackIfItIsFree() {
    const std::vector<android::padslots::SlotPadLine> pads = {line(1, 1, false, ""), line(2, 2, false, "aa"),
                                                              line(3, 3, false, "bb")};
    GamepadManager m(false, pads);
    m.add(1, "builtin");
    m.planPendingMembers();
    EXPECT(m.arrives(4, "bb") == 3 && !m.mPlan.manualOf(4));
    GamepadManager n(false, pads);
    n.add(1, "builtin");
    n.add(4, "cc");   // a new pad is there, and has the lowest number
    n.planPendingMembers();
    EXPECT(n.mPlan.playerOf(4) == 2);
    EXPECT(n.arrives(5, "aa") == 3 && n.mPlan.playerOf(4) == 2);
}

static void aPresentPadKeepsItsPlace() {
    GamepadManager m(true, {line(1, 1, false, ""), line(2, 1, false, "aa"), line(3, 2, false, "bb"),
                            line(4, 2, true, "cc")});
    m.add(1, "builtin");
    m.add(3, "bb");
    m.planPendingMembers();
    EXPECT(m.mPlan.playerOf(3) == 2 && m.mPlan.remembered().count("bb") == 0);
    EXPECT(m.arrives(5, "cc") == 2 && m.mPlan.playerOf(3) == 2);   // a chosen number is shared, as before
    EXPECT(m.arrives(6, "aa") == 1 && m.mPlan.playerOf(1) == 1);
}

static void theFirstPlanWithNobodyThere() {
    GamepadManager m(true, {line(2, 3, true, "aa")});
    m.planPendingMembers();
    m.add(1, "builtin");
    EXPECT(m.arrives(3, "aa") == 3);
}

static void whatIsNotRemembered() {
    GamepadManager waiting(true, {line(1, 1, false, ""), line(2, 0, false, "aa")});
    waiting.add(1, "builtin");
    waiting.planPendingMembers();
    EXPECT(waiting.mPlan.remembered().empty());
    GamepadManager merged(true, {line(2, 3, true, "aa")}, /*valid=*/false);   // Merge changed meanwhile
    merged.add(1, "builtin");
    merged.planPendingMembers();
    EXPECT(merged.arrives(3, "aa") == 1);
}

int main() {
    aChosenNumberComesBackWithItsPad();
    anAutomaticNumberComesBackIfItIsFree();
    aPresentPadKeepsItsPlace();
    theFirstPlanWithNobodyThere();
    whatIsNotRemembered();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


class PlanRestore(r6.HostCase):
    def test_the_number_of_a_pad_that_is_away_as_gammapad_starts_again(self):
        manager, slots = texts_or_skip(self, ("GamepadManager.cpp", "PadSlots.h"))
        cut = dual.function(manager, "void GamepadManager::planPendingMembers() {") + "\n}\n"
        planner = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
        self.run_program({"PadSlots.h": slots, "NanoPadMerge.h": planner, "harness.cpp": PLAN.replace("@CUT@", cut)},
                         ["harness.cpp"], ["-Wno-extra", "-Wno-unused-function"])


class Recover(r6.HostCase):
    def test_lost_events_and_changed_rules_leave_nothing_held(self):
        texts = texts_or_skip(self, RECOVER_FILES)
        files = dict(zip(RECOVER_FILES[1:], texts[1:]))
        cut = "".join(dual.function(texts[0], signature) + "\n}\n" for signature in CUT)
        files["harness.cpp"] = RECOVER.replace("@CUT@", cut)
        self.run_program(files, ["harness.cpp", "InputTransformer.cpp"], ["-Wno-extra"])


class Wiring(dual.Sections):
    MANAGER = "frameworks/native/services/gammapad/GamepadManager.cpp"

    def test_what_the_harness_cannot_run(self):
        """grabDevice opens a real node."""
        added = self.added(self.MANAGER)
        # The buttons down at open are read before the clock is set, which throws the queue away.
        self.assertLess(added.index("keysDownOn(fd, &downAtOpen);"), added.index("ioctl(fd, EVIOCSCLOCKID, &clockId)"))
        self.assertIn("dev.keysDown = downAtOpen;", added)
        # Nano's stick wizard opening or closing is seen before a pad's events are read (run).
        self.assertIn("                followCalibrating();\n", added)
        # Nano's menu opening is seen as its property changes, not at the next event of the pad.
        self.assertIn("                updateBrowserMode();\n                slotTick();\n", added)
        # Once a turn, after everything that can switch a mode.
        run = added[added.index("                followCalibrating();\n"):]
        self.assertLess(run.index("            slotTick();\n"), run.index("        followModes();\n"))
