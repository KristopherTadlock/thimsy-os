"""gammapad after lost events and after a change of its button rules.

A controller that connects holds gammapad's one thread for 100 ms per input node; another controller's
kernel queue runs over meanwhile and the kernel throws its events away (SYN_DROPPED). GamepadManager's own reading,
slot and gate functions run in a stand-in class over the real InputTransformer, PadSlots.h and TriggerGate.h, with
nodes that queue, drop and answer EVIOCGKEY and EVIOCGABS as drivers/input/evdev.c does: a button let go in the gap
comes up, a stick goes home, one still held is not pressed twice. The same class for syncSources: ABXY Swap, a
remap or a conversion changed while controls are held: what goes out as something else now is let go of, the rest
stays down."""
from tests.unit import test_dual_screen as dual
from tests.unit import test_padmerge56_fix_r6_native as r6
from tests.unit.test_gammapad import texts_or_skip

CUT = ("static bool keysDownOn(", "static struct input_event sourceEvent(", "bool GamepadManager::gateEvent(",
       "void GamepadManager::flushTriggerKeys() {", "void GamepadManager::readState(",
       "void GamepadManager::letGoOfChanged(", "void GamepadManager::axesHeldOver(",
       "void GamepadManager::handleInputEvent(int fd) {", "bool GamepadManager::slotWrite(",
       "void GamepadManager::syncSources() {", "void GamepadManager::followCalibrating() {")
RECOVER_FILES = ("GamepadManager.cpp", "InputTransformer.cpp", "InputTransformer.h", "KeyLayoutParser.h", "PadAxes.h",
                 "AnalogTriggers.h", "PadSlots.h", "TriggerGate.h", "TriggerThreshold.h", "RumbleRoute.h")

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
#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include "AnalogTriggers.h"
#include "InputTransformer.h"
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
    void setSource(int) {}
    bool writeEvent(const struct input_event& ev) {
        ++written;
        if (ev.type == EV_KEY && ev.value) { down.insert(ev.code); ++presses[ev.code]; }
        if (ev.type == EV_KEY && !ev.value) { down.erase(ev.code); ++releases[ev.code]; }
        if (ev.type == EV_ABS) axes[ev.code] = ev.value;
        return true;
    }
    void writeSyn() {}
};
struct VirtualKeyboard {
    std::set<int> down;
    bool isValid() const { return true; }
    void emitKey(int code, bool d) { if (d) down.insert(code); else down.erase(code); }
};
struct Mode {
    bool isActive() const { return false; }
    bool processEvent(const struct input_event&) { return false; }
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
    bool letGo = false, resendAxes = false;
};
struct ForceFeedback {
    void setLastPad(int, const PhysicalDevice&) {}
};

class GamepadManager {
public:
    struct SlotMember {
        int id = 0, slot = 0, mapsFd = -1, mapsGen = -1;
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
    std::unique_ptr<Mode> mBrowserMode, mMouseMode = std::make_unique<Mode>(), mScreenMapMode;
    VirtualGamepad* mVirtualGamepad = &mPads[1];
    android::base::CachedProperty mCalibratingProp{"sys.gammaos.gamepad.calibrating"};
    bool mIdentifyActive = false, mF9Function = false;
    int mMapsGen = 1;

    GamepadManager() {
        gNodes.clear();
        gAsked.clear();
        gDropped = 0;
        TriggerGate::Config c;
        c.keyL = c.keyR = c.enabled = true;
        mTriggerGate.configure(c, &mPendingTriggerKeys);
        mTriggerGate.setCombo(BTN_SELECT, BTN_START);
        mTransformer->loadConfig();
    }

    // What the harness has no use for.
    void drainCompanion(int) {}
    void updateBrowserMode() {}
    void drainBrowserPadEvents() {}
    void drainMouseFlushEvents() {}
    void dockWakeOnPress() {}
    void identifyReport(SlotMember&, const struct input_event&, PhysicalDevice&) {}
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
    noAxisRemapWhileTheSticksAreCalibrated();
    theDpadSwapWhileControlsAreHeld();
    aHeldStickIsNotUndoneByTheDpadOnIt();
    aChangeOfNoRuleLeavesHeldButtonsAlone();
    aNodeThatIsGoneTakesItsMemberWithIt();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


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
