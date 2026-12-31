"""padmerge56 review round 5, nano-1 and nano-2: the Button Map with the built-in controls and an external pad
both on player 1 (Merge Controllers, the default).

nano-1: the external member's model had the face swap meant for the built-in (Nintendo-layout) pad, so its
bottom and right buttons were exchanged in the map, and the chords, which compared nanoabxy::modelCode (the
built-in pad's codes) with that model, opened the map from the wrong button of either pad.
nano-2: nothing said which member pressed, so the map was always the external pad's.

What runs here is the shipped code: NanoButtonMap.cpp and NanoAbxy.h whole, gammapad's own swap rule
(PadSlots.h), and the functions of NanoMenuButtonMap.cpp and NanoMenuOverlay.cpp that
join them, sliced out of the patch, against a stand-in for the evdev node of slot 1. Every face button of
both pads goes the whole way, raw code -> gammapad -> Nano, with ABXY Swap off and on, and with remap_btn.
The chords run once more on Linux's device (thimsy-padd's Thimsy Gamepad, which sends gamepad.rst codes), at
Nano's home, where Nano reads them itself: the bottom button did nothing there and the right one opened the map.
(The models alone: ButtonMapPad.SlotModelsByMember in NanoButtonMap_test.cpp, run by test_nano_units.)
"""
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_padmerge56 import live_patch
from tests.unit.test_padmerge56_fix_nanomenus import function_text, section

NANO = "frameworks/base/cmds/gammaos-nano"
LOG_STUBS = pathlib.Path(util.TESTS) / "fixtures" / "nano_filejob" / "stubs"
# NanoButtonMap.cpp and what it includes; the readers it can call are never reached (dropped at link).
SHIPPED = [f"{NANO}/{n}" for n in (
    "NanoButtonMap.h", "NanoButtonMap.cpp", "NanoButtonMapReaders.h", "NanoAppFiles.h", "NanoButtonLabels.h",
    "NanoBrowserPad.h", "NanoDpadAxis.h", "NanoEsdeSystemName.h", "NanoHotkeyCombo.h",
    "NanoJson.h", "NanoJson.cpp", "NanoSystemsHeal.h", "NanoSlots.h", "NanoAbxy.h",
    "NanoPackageMatch.h", "NanoPadMerge.h", "NanoPadRemap.h", "NanoPadStandard.h", "NanoPadTransform.h",
)] + ["frameworks/native/services/gammapad/PadSlots.h"]

PROPERTIES = """
#pragma once
#include <cstdint>
#include <cstring>
#define PROPERTY_VALUE_MAX 92
int32_t property_get_int32(const char* key, int32_t def);
"""

HARNESS = r"""
#include <cstdio>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

// The evdev node of slot 1: its ids and what is queued on it. gPadd: it is thimsy-padd's (Linux).
static const int kFd = 7;
static bool gPadd = false;
static std::vector<input_event> gQueue;
static int fakeIoctl(int fd, unsigned long req, void* arg) {
    if (fd != kFd) return -1;
    const unsigned nr = _IOC_NR(req), size = _IOC_SIZE(req);
    if (nr == _IOC_NR(EVIOCGID)) {
        input_id id{};
        id.vendor = gPadd ? 0x5448 : 0x045e; id.product = gPadd ? 0x0001 : 0x0b13;
        *(input_id*)arg = id;
        return 0;
    }
    const char* text = nr == _IOC_NR(EVIOCGPHYS(1)) ? (gPadd ? "thimsy-padd/p1" : "gammapad-virtual:p1")
                       : nr == _IOC_NR(EVIOCGNAME(1)) ? (gPadd ? "Thimsy Gamepad" : "Thimsy Player 1") : nullptr;
    if (!text) return -1;
    snprintf((char*)arg, size, "%s", text);
    return (int)size;
}
static ssize_t fakeRead(int fd, void* out, size_t n) {
    if (fd != kFd || gQueue.empty() || n != sizeof(input_event)) return -1;
    *(input_event*)out = gQueue.front();
    gQueue.erase(gQueue.begin());
    return (ssize_t)n;
}
#define ioctl fakeIoctl
#include "NanoAbxy.h"
#include "NanoButtonMap.h"
#include "NanoHotkeyCombo.h"
#include "NanoPadRemap.h"
#include "PadSlots.h"
#include "NanoSystemsHeal.h"

// Which system a game is of is not what is tested here (it would pull in the systems catalogue).
namespace android::nanosys {
std::vector<std::string> romFolderAliases(const std::string&) { return {}; }
}
// Nor which file in an archive, or under which of its names, a game is.
namespace android::bmap {
std::string rawPath(const std::string& p) { return p; }
namespace labels { std::string withoutMember(const std::string& path) { return path; } }
}  // namespace android::bmap

// The handheld's printed names are the platform's (Linux); this one's come from its PadSpec.
// The menu feed is Linux's too (gFeed): a socket, so no ioctl answers on it.
static bool gFeed = false;
static const int kFeedFd = 9;
namespace nanoseam {
std::string builtInButtonLabel(int code) {
    return code == BTN_A ? "B" : code == BTN_B ? "A" : code == BTN_X ? "X" : code == BTN_Y ? "Y" : "";
}
bool menuFeedPresent() { return gFeed; }
int menuFeedFd() { return gFeed ? kFeedFd : -1; }
}  // namespace nanoseam

static std::map<std::string, std::string> gProps;
int32_t property_get_int32(const char* key, int32_t def) {
    auto it = gProps.find(key);
    return it == gProps.end() ? def : atoi(it->second.c_str());
}
static std::string propValue(const std::string& k) {
    auto it = gProps.find(k);
    return it == gProps.end() ? std::string() : it->second;
}
static android::nanoslots::Slots gSlots;
static std::vector<android::bmap::PadSpec> gSpecs;

#define ALOGI(...) do {} while (0)

// ---- Nano: the pad, the chords and the two ways the map opens ----
namespace android {
namespace base {
std::string GetProperty(const std::string& k, const std::string& def) { const std::string v = propValue(k); return v.empty() ? def : v; }
bool GetBoolProperty(const std::string&, bool def) { return def; }
}  // namespace base
namespace devkeys {
struct Key { std::string label; };
struct Keys { std::vector<Key> function; dpadaxis::Sticks sticks; };
const Keys& current() { static const Keys k{{{"Anbernic"}}, {}}; return k; }
}  // namespace devkeys
namespace nanohotkeys { int loadProfiles() { return 0; } }
namespace nanogate {
enum class Chord { ButtonMap };
enum class Verdict { Open, Swallow };
}  // namespace nanogate
namespace nanotrig { void observe(int, const input_event&) {} }
enum class NavDir { None };
constexpr const char* kButtonMapProp = "persist.gammaos.hotkeys.buttonmap";
std::string prop(const std::string& k) { return propValue(k); }
bmap::GamepadState gamepadState() { return bmap::gamepadStateFrom(prop); }
nanoslots::Slots readSlots() { return gSlots; }
const std::vector<bmap::PadSpec>& padSpecs() { return gSpecs; }
@PADFOR@

struct NanoBmapUi {
    bool open = false, overApp = false, editing = false, editClosesMap = false;
    bmap::Catalog cat;
    bmap::PadModel pad;
    bmap::GamepadState gp;
    std::map<std::pair<int, int>, bmap::PadModel> fdPads;
    std::set<int> swallowUp;
    std::string romPath, gameTitle;
    struct { int fonts = 0, held = 0; } assets;   // the letters lent to the map's drawing, which is not here
    void startInput() { fdPads.clear(); }   // every pad read again; the sticks and the scrolling are not here
};
void bmapLoadAssets(NanoBmapUi*) {}
std::vector<bmap::ProfileRef> profileRefs(int) { return {}; }
int themePalette(bool, bool) { return 0; }
int bmapLabelStore(bool, bool, const std::string&) { return 0; }
bool bmapLayout(NanoBmapUi*, int, int) { return true; }
// What bmapBuild does with the device and the tag it is given: the map's pad.
struct BmapPlaces { struct { std::string portsSystem; } paths; };
BmapPlaces bmapPlaces(std::string (*)()) { return BmapPlaces(); }
bool bmapBuild(NanoBmapUi* ui, const bmap::Context&, const bmap::DeviceId& dev, int devTag, int, const BmapPlaces&,
               int, int, int, int) {
    ui->gp = gamepadState();
    ui->pad = padFor(dev, ui->gp, devTag);
    return true;
}
bmap::ContextInputs overAppInputs(const std::string&, const BmapPlaces&, std::string (*)(const std::string&)) {
    return bmap::ContextInputs();
}
void browserInputs(bmap::ContextInputs*) {}
struct NanoMenu {
    std::shared_ptr<NanoBmapUi> mBmap;
    int mFonts = 0, mFontFiles = 0;
    std::vector<int> mInputFds{3, kFd};
    std::string mOverlayPausedPkg;
    bool mDualPanel = true, mKeyReplaying = false, mAnbernicHeld = true, mOverlayMode = false, mOverlayShown = false;
    bool mOverlayWallpaper = false, mNdsTheme = false, mMinimaTheme = false, mDisplayDirty = false;
    int mWidth = 0, mHeight = 0;
    static std::string rawStoragePath(const std::string& s) { return s; }
    static std::string retroarchConfigFile() { return ""; }
    std::string esdeDataDir() { return ""; }
    bool esdeStoreMode() { return false; }
    bool esdeStoreReady() { return false; }
    bool anbernicPhysicallyDown() { return true; }
    bool bmapActive() const { return mBmap && mBmap->open; }
    void bmapClose(bool, const char*) { mBmap->open = false; }
    void navRelease(NavDir) {}
    void touchResync(int, bool) {}
    void refreshUserFontScale() {}
    void ssReleaseTaken(const input_event&) {}
    bmap::MenuFocus bmapMenuFocus() { return bmap::MenuFocus(); }
    nanogate::Verdict overlayGate(nanogate::Chord) { return nanogate::Verdict::Open; }
    int fdPlayer(int fd) { return fd == kFd ? 1 : 0; }
    int padModelCode(int fd, int code) const;
    bool screenChordKey(int fd, int code);
    hkcombo::Waits mChordWaits;
    bool mBmapChordPair = false;
    bool bmapChordKey(int fd, int code, int value);
    void bmapChordRun(int fd);
    void bmapOpenForChord(int fd, int code, const bmap::DeviceId& dev, bool notAnbernic);
    bool bmapOpenHere(int fd, const bmap::DeviceId& dev, bool notAnbernic, bool overGame);
    void bmapOpenOverApp(const bmap::DeviceId* rowDev = nullptr);
    void drainAtShow();
    void drainOnRaisedLayer();
    // bmapKey's model for one event: the position of a face button by the pad that sent it.
    bmap::Phys keyPhys(int fd, int type, int code) {
        NanoBmapUi* ui = mBmap.get();
@KEYPAD@
        const std::vector<bmap::Phys> ps = pad.physFor(bmap::Input::evKey(code));
        return ps.empty() ? bmap::Phys::kCount : ps[0];
    }
};
@MENU@
#define read fakeRead
void NanoMenu::drainAtShow() {
@DRAIN_SHOW@
}
void NanoMenu::drainOnRaisedLayer() {
        struct input_event ev;
@DRAIN_RAISED@
}
#undef read
}  // namespace android

using namespace android;
using bmap::Input;
using bmap::Phys;

static int gChecks = 0, gFailed = 0;
static std::string gWhere;
static void check(bool ok, const char* what) {
    gChecks++;
    if (!ok) { gFailed++; std::printf("FAIL %s: %s\n", gWhere.c_str(), what); }
}

// A pad of player 1, by position: the codes its key layout gives gammapad.
struct Pad { const char* name; bool nintendo; int raw[4]; const char* label[4]; };
static const Phys kPhys[4] = {Phys::South, Phys::East, Phys::North, Phys::West};
static const char* const kFace[4] = {"FACE_SOUTH", "FACE_EAST", "FACE_NORTH", "FACE_WEST"};
static const Pad kCube = {"built-in", true, {BTN_B, BTN_A, BTN_X, BTN_Y}, {"B", "A", "X", "Y"}};
static const Pad kXbox = {"xbox", false, {BTN_A, BTN_B, BTN_Y, BTN_X}, {"A", "B", "Y", "X"}};
// The Android keycode of each position, ABXY Swap off and on: what test 56 gave the built-in pad.
static const int kApp[2][4] = {{96, 97, 100, 99}, {97, 96, 99, 100}};
// The built-in pad's codes in Nano, in every state (test 56).
static const int kOwnEv[4] = {305, 304, 307, 308};

static std::string gRemap;
// Button Remap: its rules name gammapad's codes, so padd turns its own (gamepad.rst) into those and back.
static int remap(int c) {
    const std::map<int, int> rules = padremap::parseRemap(gRemap);
    const auto rule = rules.find(gPadd ? nanoabxy::ruleFromStandard(c) : c);
    if (rule == rules.end()) return c;
    return gPadd ? nanoabxy::ruleFromStandard(rule->second) : rule->second;
}

// What thimsy-padd sends for them, whatever pad is behind it (controls.md 5.5).
static const int kPaddRaw[4] = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST};

// What gammapad's virtual pad sends for a face button (InputTransformer, VirtualGamepad::writeEvent), or padd's.
// tagOf: the pad the tag names, p unless gammapad itself releases p's button after another pad was used.
static std::vector<input_event> sent(const Pad& p, int i, bool swap, int value, const Pad* tagOf = nullptr) {
    int code = gPadd ? kPaddRaw[i] : p.raw[i];
    if (gPadd ? swap : padslots::abxySwapped(p.nintendo, swap, 1)) code = nanoabxy::swapped(code);
    input_event tag{}, key{}, syn{};
    tag.type = EV_MSC; tag.code = MSC_SERIAL; tag.value = (tagOf ? tagOf : &p)->nintendo ? 1 : 2;
    key.type = EV_KEY; key.code = (unsigned short)remap(code); key.value = value;
    return {tag, key, syn};
}
// The key as Nano reads it.
static int readKey(const Pad& p, int i, bool swap, int value, int* appCode = nullptr, const Pad* tagOf = nullptr) {
    int out = 0;
    for (input_event ev : sent(p, i, swap, value, tagOf)) {
        if (ev.type == EV_KEY && appCode) *appCode = ev.code;
        nanoabxy::unswap(kFd, ev);
        if (ev.type == EV_KEY) out = ev.code;
    }
    return out;
}
static int androidKey(int evdev) { return evdev == BTN_A ? 96 : evdev == BTN_B ? 97 : evdev == BTN_X ? 99 : 100; }

static void setProps(bool swap) {
    gProps = {{"init.svc.gammapad", "running"}, {"persist.gammaos.gamepad.abxy_swap", swap ? "1" : "0"},
              {"persist.gammaos.gamepad.remap_btn", gRemap}};
}

static void chords(bool swap, const Pad& p, int i) {
    for (int want = 0; want < 4; want++) {
        gWhere = std::string(p.name) + (swap ? " swap" : " noswap") + (gRemap.empty() ? " " : " remap ") + kFace[i] +
                 " for " + kFace[want];
        gProps["persist.gammaos.hotkeys.buttonmap"] = gProps["persist.gammaos.hotkeys.screen"] = kFace[want];
        const int code = readKey(p, i, swap, 1);
        NanoMenu menu;
        check(menu.screenChordKey(kFd, code) == (i == want), "the Switch Screen Button is by position");
        check(menu.bmapChordKey(kFd, code, 1) == (i == want), "the Button Map Button is by position");
        check(!menu.bmapActive(), "nothing opens at the press");
        check(readKey(p, i, swap, 0) == code, "the release is the same button's");
        check(menu.mChordWaits.letGo(kFd, code) == (i == want ? hkcombo::kButtonMap : hkcombo::kNoHotkey), "its release runs it");
        if (i == want) {
            menu.bmapChordRun(kFd);
            check(menu.bmapActive() && menu.mBmap->pad.labelOf(kPhys[i]) == p.label[i], "the map is the pad's that pressed the chord");
            readKey(p, i, swap, 1);
            check(menu.bmapChordKey(kFd, code, 1) && menu.bmapActive(), "the chord again, not yet at the press");
            readKey(p, i, swap, 0);
            menu.bmapChordRun(kFd);
            check(!menu.bmapActive(), "the chord again closes it");
        }
    }
}

static void models(bool swap, const Pad& p, int i) {
    gWhere = std::string(p.name) + (swap ? " swap " : " noswap ") + (gRemap.empty() ? "" : "remap ") + kFace[i];
    int sentCode = 0;
    const int code = readKey(p, i, swap, 1, &sentCode);
    const bmap::PadModel m = padFor(deviceOfFd(kFd), gamepadState(), nanoabxy::sourceTag(kFd, code));
    check(m.labelOf(kPhys[i]) == p.label[i], "the label is the pad's own");
    check(m.input(kPhys[i], Input::kEvKey).code == code, "Nano's code is the model's");
    check(m.input(kPhys[i], Input::kKey).code == androidKey(sentCode), "the app's key is the model's");
    if (gRemap.empty()) {
        check(m.input(kPhys[i], Input::kKey).code == kApp[swap][i], "the app's key by position");
        if (p.nintendo) check(code == kOwnEv[i], "the built-in pad's code in Nano is test 56's");
    }
    readKey(p, i, swap, 0);
}

static void overApp(bool swap, bool raised) {
    // The chord pressed over a game: PhoneWindowManager names the slot device, and the events queued on
    // Nano's idle fd are dropped at the raise. The pad that pressed last is the map's.
    gProps["sys.gammaos.nano.bmap_dev"] = "45e:b13:0123:Thimsy Player 1";
    const Pad* order[] = {&kCube, &kXbox, &kCube};
    for (const Pad* p : order) {
        gWhere = std::string("over a game, ") + p->name + (raised ? " raised" : " hidden");
        const Pad& other = p == &kCube ? kXbox : kCube;
        for (const Pad* q : {&other, p})
            for (int v : {1, 0})
                for (const input_event& ev : sent(*q, 0, swap, v)) gQueue.push_back(ev);
        NanoMenu menu;
        if (raised) menu.drainOnRaisedLayer(); else menu.drainAtShow();
        check(gQueue.empty(), "the queued events are dropped");
        menu.bmapOpenOverApp();
        check(menu.bmapActive() && menu.mBmap->pad.labelOf(Phys::South) == p->label[0], "the map is the pad's that pressed");
    }
}

static void keysWhileOpen(bool swap) {
    // Both pads used while the map is up: each key is read by its own pad's print, a release by its press's.
    setProps(swap);
    NanoMenu menu;
    readKey(kCube, 0, swap, 1);
    readKey(kCube, 0, swap, 0);
    menu.bmapOpenHere(kFd, deviceOfFd(kFd), false, false);
    check(menu.mBmap->pad.id == "rg_cube", "opened by the built-in controls");
    for (int round = 0; round < 2; round++)
        for (const Pad* p : {&kCube, &kXbox})
            for (int i = 0; i < 4; i++) {
                gWhere = std::string("map open, ") + p->name + " " + kFace[i];
                check(menu.keyPhys(kFd, EV_KEY, readKey(*p, i, swap, 1)) == kPhys[i], "press");
                // The other pad's button in between moves the tag, and a release gammapad sends itself
                // (round 1) carries that pad's tag.
                const Pad& other = p == &kCube ? kXbox : kCube;
                readKey(other, (i + 2) % 4, swap, 1);
                readKey(other, (i + 2) % 4, swap, 0);
                check(menu.keyPhys(kFd, EV_KEY, readKey(*p, i, swap, 0, nullptr, round ? &other : p)) == kPhys[i],
                      "release");
            }
}

// Linux: over a game player 1's keys come on the menu feed, and the overlay opens none of padd's pads. The
// Quick Menu's row (a key on the feed, or a touch with none) and the chord draw padd's device, by the pad used.
static void onTheFeed() {
    gFeed = true;
    gProps.clear();
    const nanoslots::Slots before = gSlots;
    gSlots.members[0].vid = 0x5448;
    gSlots.members[0].pid = 0x0001;
    gSlots.members[0].name = "Thimsy Gamepad";
    auto shows = [](const NanoMenu& menu, bool external) {
        const bmap::PadModel& m = menu.mBmap->pad;
        check(m.labelOf(Phys::South) == (external ? "A" : "B"), "the bottom button's name");
        check(m.labelOf(Phys::East) == (external ? "B" : "A"), "the right button's name");
        check(m.input(Phys::South, Input::kEvKey).code == BTN_SOUTH, "the bottom button's code is padd's");
        check(m.readByPrint == !external, "whose print Nano reads");
    };
    for (int tag : {0, 2, 1}) {   // no key yet, the external pad, the built-in controls
        if (tag != 0) {
            input_event ev{};
            ev.type = EV_MSC;
            ev.code = MSC_SERIAL;
            ev.value = tag;
            nanoabxy::unswapTagged(nanoabxy::tapKey(1), ev);
        }
        for (int fd : {-1, kFeedFd}) {
            gWhere = "the row on the feed, tag " + std::to_string(tag) + ", fd " + std::to_string(fd);
            const bmap::DeviceId dev = bmapRowDevice(fd);
            NanoMenu over;
            over.mInputFds = {3};
            over.bmapOpenOverApp(&dev);
            shows(over, tag == 2);
            NanoMenu here;
            here.bmapOpenHere(fd, dev, false, false);
            shows(here, tag == 2);
        }
        for (bool external : {true, false}) {   // whatever pad was seen on the feed last
            gWhere = "the chord, tag " + std::to_string(tag) + (external ? ", external" : ", built-in");
            gProps["sys.gammaos.nano.bmap_dev"] =
                    external ? "5448:0001:ext:Thimsy Gamepad" : "5448:0001:builtin:Thimsy Gamepad";
            NanoMenu menu;
            menu.mInputFds = {3};
            menu.bmapOpenOverApp();
            shows(menu, external);
        }
    }
    gSlots = before;
    gFeed = false;
    gWhere = "no feed (Android)";
    check(bmapRowDevice(kFd).name == "Thimsy Player 1", "the row's device is the key's");
    check(bmapRowDevice(-1).name.empty() && bmapRowDevice(-1).vendor == 0, "no key yet: the built-in pad");
}

// Linux, Nano's home: padd leaves the chords to Nano, which reads Thimsy Gamepad itself.
static void chordsOnPadd() {
    const nanoslots::Slots before = gSlots;
    gSlots.members[0].vid = 0x5448;
    gSlots.members[0].pid = 0x0001;
    gSlots.members[0].name = "Thimsy Gamepad";
    gFeed = gPadd = true;
    nanoabxy::forget(kFd);   // another device on the same number
    // Button Remap is on at the home too: none, the bottom and right buttons exchanged, the bottom and top.
    for (const char* r : {"", "304:305,305:304", "304:308,308:304"}) for (bool swap : {false, true}) {
        gRemap = r;
        gProps = {{"persist.gammaos.gamepad.abxy_swap", swap ? "1" : "0"},   // no gammapad
                  {"persist.gammaos.gamepad.remap_btn", gRemap}};
        for (const Pad* p : {&kCube, &kXbox})
            for (int i = 0; i < 4; i++) chords(swap, *p, i);
        gWhere = std::string("padd's L1") + (swap ? " swap" : " noswap");
        gProps["persist.gammaos.hotkeys.buttonmap"] = gProps["persist.gammaos.hotkeys.screen"] = "BUTTON_L1";
        NanoMenu menu;
        check(menu.bmapChordKey(kFd, BTN_TL, 1) && menu.screenChordKey(kFd, BTN_TL), "a shoulder button is itself");
        check(!menu.bmapChordKey(kFd, BTN_TR, 1), "and no other");
    }
    gRemap.clear();
    gSlots = before;
    gFeed = gPadd = false;
    nanoabxy::forget(kFd);
}

int main() {
    bmap::PadSpec cube;
    cube.id = "rg_cube";
    cube.vendor = 0x484b;
    cube.product = 0x1101;
    for (int i = 0; i < 4; i++) {
        bmap::PadSpec::Button b;
        b.phys = kPhys[i]; b.label = kCube.label[i]; b.evdev = kCube.raw[i]; b.android = kApp[0][i];
        cube.buttons.push_back(b);
    }
    gSpecs = {cube};
    nanoslots::Member own, xbox;
    own.id = 1; own.player = 1; own.builtin = true; own.vid = 0x484b; own.pid = 0x1101; own.name = "retrogame_joypad";
    xbox.id = 7; xbox.player = 1; xbox.vid = 0x045e; xbox.pid = 0x02ea; xbox.name = "Xbox One S pad";
    gSlots.ok = true;
    gSlots.members = {own, xbox};
    for (const char* r : {"", "304:308,308:304"}) {
        gRemap = r;
        for (bool swap : {false, true})
            for (const Pad* p : {&kCube, &kXbox})
                for (int i = 0; i < 4; i++) {
                    setProps(swap);
                    models(swap, *p, i);
                    chords(swap, *p, i);
                }
    }
    gRemap.clear();
    for (bool swap : {false, true}) {
        setProps(swap);
        overApp(swap, false);
        overApp(swap, true);
        keysWhileOpen(swap);
    }
    onTheFeed();
    chordsOnPadd();
    std::printf("%d checks, %d failed\n", gChecks, gFailed);
    return gFailed ? 1 : 0;
}
"""


def between(text, start, end, after=None):
    """The lines from START to END (END excluded), START looked for after AFTER."""
    i = text.index(start, text.index(after) if after else 0)
    return text[i:text.index(end, i)]


class SlotOneWithTwoPads(unittest.TestCase):
    def test_face_buttons_chords_and_the_maps_pad(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        texts = {rel: arrangement.shipped_text(patch, rel) for rel in SHIPPED}
        missing = [rel for rel, text in texts.items() if text is None]
        if missing:   # NanoJson is AOSP's file changed by the patch: it needs a tree at the patch's state
            self.skipTest("not in the patch or the AOSP tree: " + ", ".join(missing))
        menu = live_patch(section(patch, f"{NANO}/NanoMenuButtonMap.cpp"))
        overlay = live_patch(section(patch, f"{NANO}/NanoMenuOverlay.cpp"))
        # The two raises' loops that drop what queued on the input fds (overlayShow, then a summon on the
        # raised layer): the ones that read an event and forget the fd's held buttons.
        drains = [m.group(0) for m in re.finditer(
            r"        for \(int fd : mInputFds\) \{\n(?:(?!        \}\n).*\n)*?.*read\(fd, &ev.*\n"
            r"(?:(?!        \}\n).*\n)*?            nanoabxy::forget\(fd\);\n        \}\n", overlay)]
        self.assertEqual(2, len(drains), "the overlay's drains of the input fds")
        src = HARNESS
        for mark, text in {
            "@PADFOR@": "\n".join(function_text(menu, s) for s in (
                "bmap::DeviceId deviceOfFd(int fd) {",
                "bmap::PadModel padFor(const bmap::DeviceId& dev, const bmap::GamepadState& gp, int tag = 0) {",
                "bool onMenuFeed(int fd) {",
                "int bmapPadTag(bmap::DeviceId* dev, int fd) {",
                "static bmap::DeviceId bmapRowDevice(int lastKeyFd) {",
                "int chordCode(const std::string& setting, const bmap::DeviceId& dev, const bmap::GamepadState& gp) {")),
            "@MENU@": "\n".join(function_text(menu, s) for s in (
                "int NanoMenu::padModelCode(int fd, int code) const {",
                "bool NanoMenu::screenChordKey(int fd, int code) {",
                "bool NanoMenu::bmapChordKey(int fd, int code, int value) {",
                "void NanoMenu::bmapChordRun(int fd) {",
                "void NanoMenu::bmapOpenForChord(int fd,",
                "bool NanoMenu::bmapOpenHere(int fd,",
                "void NanoMenu::bmapOpenOverApp(const bmap::DeviceId* rowDev) {")),
            "@KEYPAD@": between(menu, "    const std::pair<int, int> from(fd,", "    if (type == EV_KEY) {",
                                after="bool NanoMenu::bmapKey("),
            "@DRAIN_SHOW@": "        struct input_event ev;\n" + drains[0],
            "@DRAIN_RAISED@": drains[1],
        }.items():
            self.assertIn(mark, src)
            src = src.replace(mark, text)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-r5-nano-"))
        try:
            for rel, text in texts.items():
                (work / pathlib.Path(rel).name).write_text(text)
            (work / "cutils").mkdir()
            (work / "cutils" / "properties.h").write_text(PROPERTIES)
            (work / "t.cpp").write_text(src)
            built = subprocess.run(
                ["g++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
                 "-Wno-unused-function", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                 "-I", str(work), "-I", str(LOG_STUBS), str(work / "t.cpp"), str(work / "NanoButtonMap.cpp"),
                 str(work / "NanoJson.cpp"), "-o", str(work / "t")], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            ran = subprocess.run([str(work / "t")], capture_output=True, text=True, timeout=60)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
            self.assertRegex(ran.stdout, r"^\d{3,} checks, 0 failed\n$")
        finally:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
