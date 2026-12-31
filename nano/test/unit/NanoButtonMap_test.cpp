// The button map's core (button_map_overlay_plan.md §9.2): the pad model and ABXY Swap (T3), the
// context (T4), the trigger rules, the art catalogue and retropad.json, the browser list's drift
// guard against gammapad's BrowserMode (T7) and the Button Map Button setting (T8).

#include <gtest/gtest.h>

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>

#include "NanoButtonLabels.h"
#include "NanoButtonMap.h"
#include "NanoButtonMapArcade.h"
#include "NanoDeviceKeys.h"
#include "NanoJson.h"
#include "NanoPadStandard.h"
#include "NanoSystemsHeal.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;
using namespace android::bmap;

namespace bmaptest {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The Nano folder as installed (<bin>/ps3xmb/...) or in the source tree.
std::string nanoDir() { return nanotest::fixtureDir() + "/../.."; }

const Catalog& catalog() {
    static Catalog c = [] {
        Catalog cat;
        EXPECT_TRUE(loadCatalogFrom(nanoDir() + "/ps3xmb/controllers", nanoDir() + "/ps3xmb/buttonmap", &cat));
        return cat;
    }();
    return c;
}

PadSpec cubeSpec() {
    PadSpec s;
    EXPECT_TRUE(padSpecFromJson(slurp(nanotest::fixture("buttonmap/pads/rg_cube.json")), &s));
    return s;
}

PadModel cube(bool gammapad = false, bool swap = false, const std::string& remap = std::string()) {
    GamepadState gp;
    gp.running = gammapad;
    gp.swap = swap;
    gp.remap = remap;
    return padModel(cubeSpec(), gp);
}

Phys firstPhys(const PadModel& m, const Input& in) {
    const auto p = m.physFor(in);
    return p.empty() ? Phys::kCount : p[0];
}

}  // namespace bmaptest

using namespace bmaptest;

// ---- T3: the pad model ----

TEST(ButtonMapPad, SpecParsesTheCubesTable) {
    const PadSpec s = cubeSpec();
    EXPECT_EQ(0x484b, s.vendor);
    EXPECT_EQ(0x1101, s.product);
    EXPECT_EQ(13u, s.buttons.size());
    EXPECT_EQ(8u, s.axes.size());
    PadSpec bad;
    EXPECT_FALSE(padSpecFromJson("{", &bad));
    EXPECT_FALSE(padSpecFromJson("{\"buttons\": []}", &bad));
    EXPECT_FALSE(padSpecFromJson("[1,2]", &bad));
}

// §1.1's table, for the built-in pad in each gammapad state. gammapad gives apps the face buttons by
// position, as the pad's own layout does with it off, and ABXY Swap swaps them; Nano reads them by
// print in every state (NanoAbxy.h).
TEST(ButtonMapPad, FaceButtonsThroughGammapadAndSwap) {
    struct Want { Phys p; int off, offEv, on, onEv, swap, swapEv; };
    const Want kWant[] = {
        {Phys::South, 96, 305, 96, 305, 97, 305},
        {Phys::East, 97, 304, 97, 304, 96, 304},
        {Phys::North, 100, 307, 100, 307, 99, 307},
        {Phys::West, 99, 308, 99, 308, 100, 308},
    };
    const PadModel off = cube(false), on = cube(true), sw = cube(true, true);
    for (const auto& w : kWant) {
        SCOPED_TRACE(physId(w.p));
        EXPECT_EQ(w.off, off.input(w.p, Input::kKey).code);
        EXPECT_EQ(w.offEv, off.input(w.p, Input::kEvKey).code);
        EXPECT_EQ(w.on, on.input(w.p, Input::kKey).code);
        EXPECT_EQ(w.onEv, on.input(w.p, Input::kEvKey).code);
        EXPECT_EQ(w.swap, sw.input(w.p, Input::kKey).code);
        EXPECT_EQ(w.swapEv, sw.input(w.p, Input::kEvKey).code);
    }
    // Labels are always the print, whatever the codes.
    for (const PadModel* m : {&off, &on, &sw}) {
        EXPECT_EQ("B", m->labelOf(Phys::South));
        EXPECT_EQ("A", m->labelOf(Phys::East));
        EXPECT_EQ("X", m->labelOf(Phys::North));
        EXPECT_EQ("Y", m->labelOf(Phys::West));
    }
}

TEST(ButtonMapPad, SwapDoesNothingWhileGammapadIsStopped) {
    const PadModel a = cube(false, false), b = cube(false, true);
    for (int i = 0; i < kPhysCount; i++) {
        EXPECT_EQ(a.input((Phys)i, Input::kKey), b.input((Phys)i, Input::kKey)) << physId((Phys)i);
        EXPECT_EQ(a.input((Phys)i, Input::kEvKey), b.input((Phys)i, Input::kEvKey)) << physId((Phys)i);
    }
}

TEST(ButtonMapPad, RemapBtnAppliesAfterTheSwap) {
    // With the swap on, the bottom button stays BTN_B; remap_btn then sends it to BTN_A, which Nano
    // reads as it is.
    const PadModel m = cube(true, true, "304:305,305:304");
    EXPECT_EQ(304, southEvdev(m));
    EXPECT_EQ(96, southKeycode(m));
    EXPECT_EQ(Phys::South, firstPhys(m, Input::key(96)));
    const PadModel junk = cube(true, false, "x:y,,:,999999:1,304:");
    EXPECT_EQ(305, southEvdev(junk));
}

TEST(ButtonMapPad, AxesHatAndTriggers) {
    for (const PadModel& m : {cube(false), cube(true)}) {
        EXPECT_EQ(Phys::DUp, firstPhys(m, Input::axis(aaxis::kHatY, -1)));
        EXPECT_EQ(Phys::DRight, firstPhys(m, Input::axis(aaxis::kHatX, 1)));
        EXPECT_EQ(Phys::DLeft, firstPhys(m, Input::key(akey::kDpadLeft)));   // Android's hat keys
        EXPECT_EQ(Phys::LUp, firstPhys(m, Input::axis(aaxis::kY, -1)));
        EXPECT_EQ(Phys::RRight, firstPhys(m, Input::axis(aaxis::kZ, 1)));
        EXPECT_EQ(Phys::RDown, firstPhys(m, Input::axis(aaxis::kRZ, 1)));
        EXPECT_EQ(Phys::L2, firstPhys(m, Input::axis(aaxis::kLTrigger, 1)));
        EXPECT_EQ(Phys::R2, firstPhys(m, Input::axis(aaxis::kRTrigger, 1)));
        EXPECT_TRUE(m.physFor(Input::axis(aaxis::kLTrigger, -1)).empty());   // a trigger has one half
    }
    // gammapad's virtual pad: the right stick on ABS_Z/ABS_RZ, the triggers on ABS_BRAKE/ABS_GAS.
    const PadModel on = cube(true);
    EXPECT_EQ(Phys::RLeft, firstPhys(on, Input::evAbs(2, -1)));
    EXPECT_EQ(Phys::L2, firstPhys(on, Input::evAbs(10, 1)));
    EXPECT_EQ(Phys::R2, firstPhys(on, Input::evAbs(9, 1)));
    const PadModel off = cube(false);
    EXPECT_EQ(Phys::RLeft, firstPhys(off, Input::evAbs(3, -1)));
    EXPECT_EQ(Phys::L2, firstPhys(off, Input::evAbs(2, 1)));
}

// xboxpad52: gammapad's virtual pad has the triggers as axes only (no BTN_TL2 / BTN_TR2 unless
// persist.gammaos.gamepad.digital_triggers=1), as a real Xbox pad. Apps get LTRIGGER and BRAKE, never
// key 104; Nano still gets BTN_TL2 (it makes it from the axis, NanoTriggerKeys.h).
TEST(ButtonMapPad, VirtualPadTriggersAreAxesOnly) {
    const PadModel on = cube(true);
    EXPECT_TRUE(on.physFor(Input::key(akey::kL2)).empty());
    EXPECT_TRUE(on.physFor(Input::key(akey::kR2)).empty());
    EXPECT_EQ(Input::kNone, on.input(Phys::L2, Input::kKey).kind);
    EXPECT_EQ(Phys::L2, firstPhys(on, Input::axis(aaxis::kLTrigger, 1)));
    EXPECT_EQ(Phys::L2, firstPhys(on, Input::axis(aaxis::kBrake, 1)));
    EXPECT_EQ(Phys::R2, firstPhys(on, Input::axis(aaxis::kRTrigger, 1)));
    EXPECT_EQ(Phys::R2, firstPhys(on, Input::axis(aaxis::kGas, 1)));
    EXPECT_EQ(Phys::L2, firstPhys(on, Input::evKey(312)));   // Nano's trigger keys
    EXPECT_EQ(Phys::R2, firstPhys(on, Input::evKey(313)));
    EXPECT_EQ(Phys::L2, firstPhys(on, Input::evAbs(10, 1)));
    // The other buttons are unchanged.
    EXPECT_EQ(Phys::L1, firstPhys(on, Input::key(akey::kL1)));
    EXPECT_EQ(Phys::Start, firstPhys(on, Input::key(akey::kStart)));
    // digital_triggers=1: the old keys are back, the axes stay.
    GamepadState gp;
    gp.running = true;
    gp.l2Key = gp.r2Key = true;
    const PadModel dig = padModel(cubeSpec(), gp);
    EXPECT_EQ(Phys::L2, firstPhys(dig, Input::key(akey::kL2)));
    EXPECT_EQ(Phys::R2, firstPhys(dig, Input::key(akey::kR2)));
    EXPECT_EQ(Phys::L2, firstPhys(dig, Input::axis(aaxis::kLTrigger, 1)));
    // One side only (as the node's key bits may say).
    gp.r2Key = false;
    const PadModel half = padModel(cubeSpec(), gp);
    EXPECT_EQ(Phys::L2, firstPhys(half, Input::key(akey::kL2)));
    EXPECT_TRUE(half.physFor(Input::key(akey::kR2)).empty());
    // gammapad off: the built-in pad's own key layout keeps the keys.
    const PadModel off = cube(false);
    EXPECT_EQ(Phys::L2, firstPhys(off, Input::key(akey::kL2)));
    EXPECT_EQ(Phys::R2, firstPhys(off, Input::key(akey::kR2)));
    EXPECT_EQ(Phys::L2, firstPhys(off, Input::axis(aaxis::kBrake, 1)));
}

TEST(ButtonMapPad, DigitalTriggersProperty) {
    std::map<std::string, std::string> props;
    auto prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    GamepadState g = gamepadStateFrom(prop);
    EXPECT_FALSE(g.l2Key);
    EXPECT_FALSE(g.r2Key);
    // As gammapad reads it: GetIntProperty(..., 0) != 0.
    for (const char* on : {"1", "2", "-1", "0x1", "010"}) {
        props["persist.gammaos.gamepad.digital_triggers"] = on;
        g = gamepadStateFrom(prop);
        EXPECT_TRUE(g.l2Key && g.r2Key) << on;
    }
    for (const char* off : {"0", "", "0x0", "true", "yes", "on", "y", "1x", " "}) {
        props["persist.gammaos.gamepad.digital_triggers"] = off;
        g = gamepadStateFrom(prop);
        EXPECT_FALSE(g.l2Key || g.r2Key) << "'" << off << "'";
    }
    props.erase("persist.gammaos.gamepad.digital_triggers");
    // The identity is fixed (padmerge56 Q3, player_slots_plan.md 6.1): every slot is "Thimsy Player N"
    // at 045e:0b13, the Xbox Wireless Controller that has the triggers as axes only, and gammapad
    // (GamepadManager::readTriggerMode) never reads device_vid / device_pid again. So whatever the old
    // properties still hold (they are left in the data partition by an update), the keys follow
    // digital_triggers alone; Nano must not apply a retired identity gammapad ignores.
    struct Id { const char* vid; const char* pid; };
    for (const Id& id : {Id{"0x045e", "0x0b13"}, Id{"0x045e", "0x02fd"}, Id{"0x045e", "0x028e"},
                         Id{"0x045e", "0x02ea"}, Id{"0x054c", "0x05c4"}, Id{"0x057e", "0x2009"}, Id{"", ""}}) {
        props["persist.gammaos.gamepad.device_vid"] = id.vid;
        props["persist.gammaos.gamepad.device_pid"] = id.pid;
        g = gamepadStateFrom(prop);
        EXPECT_EQ(0x045e, g.vid) << id.vid << ":" << id.pid;
        EXPECT_EQ(0x0b13, g.pid) << id.vid << ":" << id.pid;
        EXPECT_EQ("Thimsy Player 1", g.name) << id.vid << ":" << id.pid;
        EXPECT_FALSE(g.l2Key || g.r2Key) << id.vid << ":" << id.pid;
        props["persist.gammaos.gamepad.digital_triggers"] = "1";
        g = gamepadStateFrom(prop);
        EXPECT_TRUE(g.l2Key && g.r2Key) << id.vid << ":" << id.pid;
        props.erase("persist.gammaos.gamepad.digital_triggers");
    }
    props.erase("persist.gammaos.gamepad.device_vid");
    props.erase("persist.gammaos.gamepad.device_pid");
    // The pure rule keeps its identity arguments: only the default identity drops the keys, and the
    // state above always passes the default one.
    EXPECT_FALSE(virtualPadTriggerKeys("0", 0x045e, 0x0b13));
    EXPECT_TRUE(virtualPadTriggerKeys("1", 0x045e, 0x0b13));
    EXPECT_TRUE(virtualPadTriggerKeys("0", 0x045e, 0x02fd));
    EXPECT_TRUE(virtualPadTriggerKeys("0", 0x054c, 0x05c4));
    // padModelFor gives the virtual device's pad with the switch.
    props["init.svc.gammapad"] = "running";
    props["persist.gammaos.gamepad.digital_triggers"] = "1";
    DeviceId v;
    v.vendor = 0x045e;
    v.product = 0x0b13;
    EXPECT_EQ(Phys::L2, firstPhys(padModelFor(v, {cubeSpec()}, gamepadStateFrom(prop)), Input::key(akey::kL2)));
    props.erase("persist.gammaos.gamepad.digital_triggers");
    EXPECT_TRUE(padModelFor(v, {cubeSpec()}, gamepadStateFrom(prop)).physFor(Input::key(akey::kL2)).empty());
}

// The hotkey settings keep naming the triggers BUTTON_L2 / BUTTON_R2: on the axes-only pad they are the
// triggers by position, so the rows, the duplicate rule and the Button Map Button's codes still work.
TEST(ButtonMapSetting, TriggerNamesOnAnAxesOnlyPad) {
    const PadModel on = cube(true);
    EXPECT_EQ(Phys::L2, settingButton("BUTTON_L2", on));
    EXPECT_EQ(Phys::R2, settingButton("BUTTON_R2", on));
    EXPECT_EQ(Phys::R2, settingButton("KEYCODE_BUTTON_R2", on));
    EXPECT_TRUE(sameButton("BUTTON_R2", "BUTTON_R2", on));
    EXPECT_FALSE(sameButton("BUTTON_L2", "BUTTON_R2", on));
    EXPECT_EQ(104, buttonMapKeycode("BUTTON_L2", on));   // what PhoneWindowManager makes of MACRO_1
    EXPECT_EQ(312, buttonMapEvdev("BUTTON_L2", on));     // what Nano makes of the axis
    EXPECT_EQ(313, buttonMapEvdev("BUTTON_R2", on));
    // An Xbox pad with gammapad off: its triggers are ABS_Z / ABS_RZ only. PhoneWindowManager never
    // gets key 104/105 from it and there is no Trigger Keys device, so BUTTON_L2 / BUTTON_R2 name no
    // button there (as before xboxpad52) and the Anbernic + L2/R2 rows are not shown.
    DeviceId x;
    x.vendor = 0x045e;
    x.product = 0x02ea;
    const PadModel xbox = padModel(standardPadSpec(x), GamepadState());
    EXPECT_EQ(Phys::kCount, settingButton("BUTTON_L2", xbox));
    EXPECT_EQ(Phys::kCount, settingButton("BUTTON_R2", xbox));
    EXPECT_EQ(0, buttonMapEvdev("BUTTON_L2", xbox));
    EXPECT_FALSE(sameButton("BUTTON_R2", "BUTTON_R2", xbox));
    EXPECT_EQ(Phys::L2, firstPhys(xbox, Input::axis(aaxis::kBrake, 1)));
    EXPECT_EQ(Phys::L2, firstPhys(xbox, Input::evKey(312)));   // Nano's own trigger key is still drawn
    {
        std::map<std::string, std::string> p = {{"persist.gammaos.hotkeys.buttonmap", "BUTTON_R2"}};
        ReaderEnv env;
        env.prop = [&](const std::string& k) { auto it = p.find(k); return it == p.end() ? std::string() : it->second; };
        const std::map<std::string, std::string> acts = {{"fast_forward", "retroarch"}, {"rewind", "retroarch"}};
        const std::vector<HotkeyRow> xr = chordRows(acts, env, xbox, "Home");
        for (const auto& r : xr) {
            EXPECT_EQ(std::string::npos, r.keys.find("L2")) << r.keys;
            EXPECT_EQ(std::string::npos, r.keys.find("R2")) << r.keys;
        }
        // The virtual pad (gammapad running) lists them: its Trigger Keys reach PhoneWindowManager.
        int n = 0;
        for (const auto& r : chordRows(acts, env, on, "Anbernic"))
            n += r.keys == "Anbernic + L2" || r.keys == "Anbernic + R2";
        EXPECT_EQ(3, n);   // Rewind, Fast forward, Button map
    }
    // A pad with no triggers at all: no button.
    PadSpec bare;
    bare.buttons = cubeSpec().buttons;
    bare.buttons.erase(std::remove_if(bare.buttons.begin(), bare.buttons.end(),
                                      [](const PadSpec::Button& b) { return b.phys == Phys::L2 || b.phys == Phys::R2; }),
                       bare.buttons.end());
    const PadModel none = padModel(bare, GamepadState());
    EXPECT_EQ(Phys::kCount, settingButton("BUTTON_L2", none));
    EXPECT_EQ(0, buttonMapEvdev("BUTTON_L2", none));
    // Setting Rewind to R1 swaps it with Load state's L1, and Fast forward to L2 swaps it with Rewind's.
    const std::vector<ButtonRow> rows = {{"BUTTON_R1", false}, {"BUTTON_L1", false}, {"BUTTON_R2", false},
                                         {"BUTTON_L2", false}, {"FACE_SOUTH", true}};
    auto took = takeButton(rows, 3, "BUTTON_R1", on);
    ASSERT_EQ(1u, took.size());
    EXPECT_EQ(0, took[0].first);
    EXPECT_EQ("BUTTON_L2", took[0].second);
    took = takeButton(rows, 2, "BUTTON_L2", on);
    ASSERT_EQ(1u, took.size());
    EXPECT_EQ(3, took[0].first);
    EXPECT_EQ("BUTTON_R2", took[0].second);
    // The Button Map Button on L2 is held by the Rewind hotkey there too.
    std::string log;
    EXPECT_EQ("FACE_SOUTH", migrateButtonMap("BUTTON_L2", {"BUTTON_R1", "BUTTON_L1", "BUTTON_R2", "BUTTON_L2"}, on, &log));
}

TEST(ButtonMapPad, ExternalPadsKeepTheirOwnPrint) {
    struct Case { int vendor; const char* south; const char* east; const char* north; const char* west; const char* drawing; };
    const Case kCases[] = {
        {0x045e, "A", "B", "Y", "X", "xbox"},
        {0x054c, "Cross", "Circle", "Triangle", "Square", "dualshock"},
        {0x057e, "B", "A", "X", "Y", "switch"},
        {0x1234, "Bottom", "Right", "Top", "Left", ""},
    };
    for (const auto& c : kCases) {
        DeviceId d;
        d.vendor = c.vendor;
        const PadModel m = padModel(standardPadSpec(d), GamepadState());
        SCOPED_TRACE(c.vendor);
        EXPECT_EQ(c.south, m.labelOf(Phys::South));
        EXPECT_EQ(c.east, m.labelOf(Phys::East));
        EXPECT_EQ(c.north, m.labelOf(Phys::North));
        EXPECT_EQ(c.west, m.labelOf(Phys::West));
        EXPECT_EQ(c.drawing, m.drawing);
        // The Linux convention: BTN_SOUTH is the bottom button, BUTTON_A in Android's layouts.
        EXPECT_EQ(304, southEvdev(m));
        EXPECT_EQ(96, southKeycode(m));
    }
}

// The same Xbox pad on Linux: padd's trigger gate gives the hotkeys its L2/R2 at half pull
// (axisHotkeys), so the names are its triggers and the function button + L2/R2 rows are shown.
TEST(ButtonMapSetting, TriggerNamesOnAnAxesOnlyPadWhereThePlatformPressesThem) {
    DeviceId x;
    x.vendor = 0x045e;
    x.product = 0x02ea;
    GamepadState gp;
    gp.axisHotkeys = true;
    const PadModel xbox = padModel(standardPadSpec(x), gp);
    EXPECT_FALSE(xbox.viaGammapad);
    EXPECT_EQ(Phys::L2, settingButton("BUTTON_L2", xbox));
    EXPECT_EQ(Phys::R2, settingButton("BUTTON_R2", xbox));
    EXPECT_EQ(312, buttonMapEvdev("BUTTON_L2", xbox));   // Nano's own key from the axis
    EXPECT_TRUE(sameButton("BUTTON_R2", "BUTTON_R2", xbox));
    EXPECT_FALSE(sameButton("BUTTON_L2", "BUTTON_R2", xbox));
    ReaderEnv env;
    env.prop = [](const std::string&) { return std::string(); };
    const std::map<std::string, std::string> acts = {{"fast_forward", "retroarch"}, {"rewind", "retroarch"}};
    std::string keys;
    for (const auto& r : chordRows(acts, env, xbox, "Home")) keys += r.keys + "|";
    EXPECT_NE(std::string::npos, keys.find("LT")) << keys;
    EXPECT_NE(std::string::npos, keys.find("RT")) << keys;
    // A pad with neither the key nor the axis still names no button.
    PadSpec bare = standardPadSpec(x);
    bare.axes.clear();
    EXPECT_EQ(Phys::kCount, settingButton("BUTTON_L2", padModel(bare, gp)));
}

// NanoPadStandard.h's table is what settingButton reads on a pad with no table entry: thimsy-padd
// resolves the hotkey and Button Map settings with standardSettingButton on Linux, so it names the
// same button as Nano's menus and as Android's keycode (BUTTON_Y the top one, BUTTON_X the left).
TEST(ButtonMapPad, StandardTableIsWhatSettingButtonReads) {
    for (int vendor : {0x045e, 0x054c, 0x057e, 0x2dc8, 0}) {
        SCOPED_TRACE(vendor);
        DeviceId d;
        d.vendor = vendor;
        const PadModel m = padModel(standardPadSpec(d), GamepadState());
        for (const StandardButton& b : kStandardButtons) {
            SCOPED_TRACE(b.name);
            EXPECT_EQ(keycodeFromName(b.name), b.keycode);
            EXPECT_EQ(standardSettingButton(b.name), b.phys);
            EXPECT_EQ(standardSettingButton(std::string("KEYCODE_") + b.name), b.phys);
            EXPECT_EQ(standardPhysOf(b.evdev), b.phys);
            EXPECT_EQ(standardEvdevOf(b.phys), b.evdev);
            // L2 and R2 too: a standard pad's triggers are keys as well as axes (BTN_TL2/BUTTON_L2). An
            // Xbox pad's are the axes only: no button by that name there (TriggerNamesOnAnAxesOnlyPad),
            // though Nano's own trigger key is still drawn.
            EXPECT_EQ(settingButton(b.name, m), !b.key && vendor == 0x045e ? Phys::kCount : b.phys);
            const Input ev = m.input(b.phys, Input::kEvKey);
            EXPECT_EQ(ev.kind, Input::kEvKey);
            EXPECT_EQ(ev.code, b.evdev);
            if (!b.key) {
                // ... and still the trigger axis, labelled by the pad's print.
                const Input ax = m.input(b.phys, Input::kEvAbs);
                EXPECT_EQ(ax.kind, Input::kEvAbs);
                EXPECT_EQ(ax.code, b.phys == Phys::L2 ? 2 : 5);   // ABS_Z, ABS_RZ
                EXPECT_EQ(m.labelOf(b.phys), vendor == 0x045e   ? (b.phys == Phys::L2 ? "LT" : "RT")
                                             : vendor == 0x057e ? (b.phys == Phys::L2 ? "ZL" : "ZR")
                                                                : (b.phys == Phys::L2 ? "L2" : "R2"));
            }
        }
        for (const char* face : {"FACE_SOUTH", "FACE_EAST", "FACE_NORTH", "FACE_WEST"}) {
            EXPECT_EQ(standardSettingButton(face), settingButton(face, m)) << face;
        }
        for (const char* none : {"NONE", "DPAD_UP", "KEYCODE_DPAD_LEFT", "", "BUTTON_C", "bogus"}) {
            EXPECT_EQ(standardSettingButton(none), Phys::kCount) << none;
        }
    }
    EXPECT_EQ(standardSettingButton("BUTTON_Y"), Phys::North);
    EXPECT_EQ(standardSettingButton("BUTTON_X"), Phys::West);
    EXPECT_EQ(standardPhysOf(307), Phys::North);   // BTN_NORTH (= BTN_X)
    EXPECT_EQ(standardPhysOf(306), Phys::kCount);  // BTN_C
    EXPECT_EQ(swappedPhys(Phys::South), Phys::East);
    EXPECT_EQ(swappedPhys(Phys::West), Phys::North);
    EXPECT_EQ(swappedPhys(Phys::R1), Phys::R1);
}

// Slot 1's model by member (padmerge56 section 12, review round 5 nano-1 and nano-2). gammapad swaps only the
// built-in (Nintendo-layout) pad's face buttons to give them by position, so an Xbox-layout pad on player 1
// reaches apps with the same code per position as the built-in pad, ABXY Swap off and on; Nano reads each by
// its own print (bottom and right; the top and left ones at BTN_NORTH and BTN_WEST on every pad, OA-76 Q10,
// where nano-144 read them by print too). The chord's wanted code is padModelFor's (the built-in model's), the space of
// nanoabxy::modelCode.
TEST(ButtonMapPad, SlotModelsByMember) {
    nanoslots::Slots merged;
    merged.ok = true;
    nanoslots::Member own, xbox;
    own.id = 1; own.player = 1; own.builtin = true;
    own.vid = 0x484b; own.pid = 0x1101; own.name = "retrogame_joypad";
    xbox.id = 7; xbox.player = 1;
    xbox.vid = 0x045e; xbox.pid = 0x0b13; xbox.name = "Xbox Wireless Controller";
    merged.members = {own, xbox};
    nanoslots::Slots alone = merged;
    alone.members = {xbox};
    EXPECT_EQ(7, slotMemberByTag(merged, 1, 2));
    EXPECT_EQ(1, slotMemberByTag(merged, 1, 1));
    EXPECT_EQ(1, slotMemberByTag(merged, 1, 0));   // no face button yet: the built-in controls
    EXPECT_EQ(-1, slotMemberByTag(alone, 1, 1));
    EXPECT_EQ(-1, slotMemberByTag(merged, 2, 2));

    struct Want { Phys p; const char* face; int app, appSwap, ownEv, xboxEv; const char* ownLabel; const char* xboxLabel; };
    const Want kWant[] = {
        {Phys::South, "FACE_SOUTH", 96, 97, 305, 304, "B", "A"},
        {Phys::East, "FACE_EAST", 97, 96, 304, 305, "A", "B"},
        {Phys::North, "FACE_NORTH", 100, 99, 307, 307, "X", "Y"},
        {Phys::West, "FACE_WEST", 99, 100, 308, 308, "Y", "X"},
    };
    const std::vector<PadSpec> specs = {cubeSpec()};
    DeviceId dev;
    dev.vendor = 0x045e;
    dev.product = 0x0b13;
    dev.name = "Thimsy Player 1";
    for (bool swap : {false, true}) {
        SCOPED_TRACE(swap ? "ABXY Swap on" : "ABXY Swap off");
        GamepadState gp;
        gp.running = true;
        gp.swap = swap;
        const PadModel built = padModelForSlot(1, merged, specs, gp, slotMemberByTag(merged, 1, 1));
        const PadModel ext = padModelForSlot(1, merged, specs, gp, slotMemberByTag(merged, 1, 2));
        const PadModel only = padModelForSlot(1, alone, specs, gp, slotMemberByTag(alone, 1, 0));
        const PadModel chord = padModelFor(dev, specs, gp);
        EXPECT_EQ("rg_cube", built.id);
        EXPECT_EQ("xbox", ext.id);
        EXPECT_EQ("xbox", only.id);
        for (const auto& w : kWant) {
            SCOPED_TRACE(w.face);
            const int app = swap ? w.appSwap : w.app;
            for (const PadModel* m : {&built, &ext, &only}) {
                EXPECT_EQ(app, m->input(w.p, Input::kKey).code);
                EXPECT_EQ(app, buttonMapKeycode(w.face, *m));
                EXPECT_EQ(w.p, firstPhys(*m, Input::key(app)));
            }
            EXPECT_EQ(w.ownEv, built.input(w.p, Input::kEvKey).code);
            EXPECT_EQ(w.xboxEv, ext.input(w.p, Input::kEvKey).code);
            EXPECT_EQ(w.xboxEv, only.input(w.p, Input::kEvKey).code);
            EXPECT_EQ(w.ownEv, buttonMapEvdev(w.face, chord));   // modelCode's space, for every member
            EXPECT_EQ(w.ownLabel, built.labelOf(w.p));
            EXPECT_EQ(w.xboxLabel, ext.labelOf(w.p));
        }
    }
    // Player 2: ABXY Swap is player 1's only.
    nanoslots::Slots two = alone;
    two.members[0].player = 2;
    GamepadState gp;
    gp.running = gp.swap = true;
    EXPECT_EQ(96, southKeycode(padModelForSlot(2, two, specs, gp)));
    EXPECT_EQ(304, southEvdev(padModelForSlot(2, two, specs, gp)));
}

// Linux: thimsy-padd's device for a player (one layout, whatever pad is behind it). The codes stay the
// device's; the printed names and the drawing are the external member's when it is in hand.
TEST(ButtonMapPad, PaddsDeviceIsNamedByItsMember) {
    DeviceId dev;
    dev.vendor = 0x5448;
    dev.product = 0x0001;
    dev.name = "Thimsy Gamepad";
    EXPECT_EQ(1, paddPlayerOf(dev));
    DeviceId two = dev;
    two.name = "Thimsy Player 2";
    EXPECT_EQ(2, paddPlayerOf(two));
    two.name = "Some Pad";
    EXPECT_EQ(0, paddPlayerOf(two));
    DeviceId android;
    android.vendor = 0x045e;
    android.product = 0x0b13;
    android.name = "Thimsy Player 1";
    EXPECT_EQ(0, paddPlayerOf(android));

    nanoslots::Slots slots;
    slots.ok = true;
    nanoslots::Member own, xbox;
    own.id = 0; own.player = 1; own.builtin = true;
    own.vid = 0x5448; own.pid = 0x0001; own.name = "Thimsy Gamepad";
    xbox.id = 7; xbox.player = 1;
    xbox.vid = 0x045e; xbox.pid = 0x0b13; xbox.name = "Xbox Wireless Controller";
    slots.members = {own, xbox};
    const GamepadState gp;
    const PadModel plain = padModelFor(dev, {}, gp);
    const PadModel built = padModelForPadd(dev, slots, {}, gp, slotMemberByTag(slots, 1, 1));
    const PadModel ext = padModelForPadd(dev, slots, {}, gp, slotMemberByTag(slots, 1, 2));
    EXPECT_EQ(plain.id, built.id);
    EXPECT_EQ(plain.labelOf(Phys::South), built.labelOf(Phys::South));
    EXPECT_EQ("xbox", ext.id);
    EXPECT_EQ("Xbox Wireless Controller", ext.name);
    EXPECT_EQ("A", ext.labelOf(Phys::South));
    EXPECT_EQ("LT", ext.labelOf(Phys::L2));
    for (const char* face : {"FACE_SOUTH", "FACE_EAST", "FACE_NORTH", "FACE_WEST"})
        EXPECT_EQ(buttonMapEvdev(face, plain), buttonMapEvdev(face, ext)) << face;
    // L2 is a key on padd's device though an Xbox pad's own is an axis only.
    EXPECT_EQ(Phys::L2, settingButton("BUTTON_L2", ext));
    // No member line (padd is starting): the device's own.
    EXPECT_EQ(plain.id, padModelForPadd(dev, nanoslots::Slots(), {}, gp, -1).id);
    // The handheld's printed names (Linux: device.json's), for its own controls only: the RG ARC's C and Z
    // are its stick clicks. A button they leave out keeps its name by position, and the codes stay.
    const auto printed = [](int evdev) -> std::string {
        switch (evdev) {
            case 304: return "B";
            case 305: return "A";
            case 317: return "Z";
            case 318: return "C";
            default: return std::string();
        }
    };
    const PadModel arc = padModelForPadd(dev, slots, {}, gp, slotMemberByTag(slots, 1, 1), printed);
    EXPECT_EQ("B", arc.labelOf(Phys::South));
    EXPECT_EQ("A", arc.labelOf(Phys::East));
    EXPECT_EQ("Z", arc.labelOf(Phys::L3));
    EXPECT_EQ("C", arc.labelOf(Phys::R3));
    EXPECT_EQ("Top", arc.labelOf(Phys::North));
    EXPECT_EQ(buttonMapEvdev("FACE_SOUTH", plain), buttonMapEvdev("FACE_SOUTH", arc));
    EXPECT_EQ("B", padModelForPadd(dev, nanoslots::Slots(), {}, gp, -1, printed).labelOf(Phys::South));
    EXPECT_EQ("A", padModelForPadd(dev, slots, {}, gp, slotMemberByTag(slots, 1, 2), printed).labelOf(Phys::South));   // the Xbox pad's own
    DeviceId other = dev;
    other.name = "Thimsy Player 2";   // no member yet: no handheld's buttons
    EXPECT_EQ("Bottom", padModelForPadd(other, slots, {}, gp, -1, printed).labelOf(Phys::South));
    // A Bluetooth pad that tells no id (0000:0000): its own name and the names by position, not the RG
    // Cube's letters, the first of the handhelds' own pads.
    slots.members[1].vid = slots.members[1].pid = 0;
    slots.members[1].name = "Bluetooth Gamepad";
    const PadModel noId = padModelForPadd(dev, slots, {cubeSpec()}, gp, slotMemberByTag(slots, 1, 2));
    EXPECT_EQ("generic", noId.id);
    EXPECT_EQ("Bluetooth Gamepad", noId.name);
    EXPECT_EQ("Bottom", noId.labelOf(Phys::South));
}

// The Quick Menu's row on Linux: its key names no input device, and the map is for player 1's. An unknown
// device is the first of pads.json, whose bottom button is 305: a game's B, bound to the bottom button (304),
// was drawn on the right one.
TEST(ButtonMapPad, PaddsPlayerOneIsNotTheFirstHandheld) {
    const GamepadState gp;
    const std::vector<PadSpec> specs = {cubeSpec()};
    EXPECT_EQ(Phys::East, firstPhys(padModelFor(DeviceId(), specs, gp), Input::evKey(304)));
    const DeviceId dev = paddPlayerOne();
    EXPECT_EQ(1, paddPlayerOf(dev));
    const PadModel m = padModelForPadd(dev, nanoslots::Slots(), specs, gp);
    EXPECT_EQ(Phys::South, firstPhys(m, Input::evKey(304)));
    EXPECT_EQ(Phys::East, firstPhys(m, Input::evKey(305)));
}

// The chords at Nano's home on Linux: the code Nano reads for the button at a position, which padd sends after
// ABXY Swap and Button Remap. With the bottom and right buttons exchanged by Button Remap, the bottom one did
// not open the Button Map and the right one did.
TEST(ButtonMapPad, PaddsButtonAfterButtonRemap) {
    struct Want { const char* remap; bool swap; int south, east, north, west, l1; };
    const Want kWant[] = {
        {"", false, 304, 305, 307, 308, 310},
        {"", true, 304, 305, 307, 308, 310},
        {"304:305,305:304", false, 305, 304, 307, 308, 310},
        {"304:305,305:304", true, 305, 304, 307, 308, 310},
        // The rules' own codes: 308 is the top button, which padd sends as 307.
        {"304:308,308:304", false, 307, 305, 304, 308, 310},
        {"304:308,308:304", true, 304, 308, 307, 305, 310},   // after the swap: the right and left buttons
        {"304:310,310:304", false, 310, 305, 307, 308, 304},
    };
    for (const Want& w : kWant) {
        SCOPED_TRACE(std::string(w.remap) + (w.swap ? " swap" : ""));
        GamepadState gp;
        gp.axisHotkeys = true;   // Linux
        gp.swap = w.swap;
        gp.remap = w.remap;
        const PadModel m = padModelFor(paddPlayerOne(), {cubeSpec()}, gp);
        EXPECT_EQ(w.south, paddButtonEvdev("FACE_SOUTH", m, gp));
        EXPECT_EQ(w.east, paddButtonEvdev("FACE_EAST", m, gp));
        EXPECT_EQ(w.north, paddButtonEvdev("FACE_NORTH", m, gp));
        EXPECT_EQ(w.west, paddButtonEvdev("FACE_WEST", m, gp));
        EXPECT_EQ(w.l1, paddButtonEvdev("BUTTON_L1", m, gp));
        EXPECT_EQ(0, paddButtonEvdev("NONE", m, gp));
    }
}

// bmap_dev names the pad of player 1's that pressed the chord. The word goes: Joey64's reader compares the
// descriptor with the saved one.
TEST(ButtonMapPad, PaddNamesThePadThatPressed) {
    DeviceId dev;
    ASSERT_TRUE(parseDeviceId("5448:0001:ext:Thimsy Gamepad", &dev));
    EXPECT_EQ(2, takePaddTag(&dev));
    EXPECT_EQ("", dev.descriptor);
    EXPECT_EQ("Thimsy Gamepad", dev.name);
    EXPECT_EQ(0, takePaddTag(&dev));
    ASSERT_TRUE(parseDeviceId("5448:0001:builtin:Thimsy Gamepad", &dev));
    EXPECT_EQ(1, takePaddTag(&dev));
    ASSERT_TRUE(parseDeviceId("045e:0b13:ext:Thimsy Player 1", &dev));   // no padd device: its own descriptor
    EXPECT_EQ(0, takePaddTag(&dev));
    EXPECT_EQ("ext", dev.descriptor);
}

TEST(ButtonMapPad, SouthResolution) {
    EXPECT_EQ(96, southKeycode(cube(false)));
    EXPECT_EQ(305, southEvdev(cube(false)));
    EXPECT_EQ(96, southKeycode(cube(true)));
    EXPECT_EQ(305, southEvdev(cube(true)));
    EXPECT_EQ(97, southKeycode(cube(true, true)));
    EXPECT_EQ(305, southEvdev(cube(true, true)));   // Nano swaps the swap back
    PadModel none;
    EXPECT_EQ(0, southKeycode(none));
    EXPECT_EQ(0, southEvdev(none));
}

TEST(ButtonMapPad, DeviceIdFromTheProperty) {
    DeviceId d;
    ASSERT_TRUE(parseDeviceId("484b:1101:abc123:retrogame_joypad", &d));
    EXPECT_EQ(0x484b, d.vendor);
    EXPECT_EQ(0x1101, d.product);
    EXPECT_EQ("abc123", d.descriptor);
    EXPECT_EQ("retrogame_joypad", d.name);
    ASSERT_TRUE(parseDeviceId("045e:0b13:d:Xbox: Wireless", &d));
    EXPECT_EQ("Xbox: Wireless", d.name);
    EXPECT_FALSE(parseDeviceId("", &d));
    EXPECT_FALSE(parseDeviceId("zz:11:x:y", &d));
    EXPECT_FALSE(parseDeviceId("12345:1:x:y", &d));
    EXPECT_FALSE(parseDeviceId("484b", &d));
}

TEST(ButtonMapPad, Labels) {
    const PadModel m = cube();
    EXPECT_EQ("D-pad", physLabel({Phys::DUp, Phys::DDown, Phys::DLeft, Phys::DRight}, m));
    EXPECT_EQ("D-pad / Left stick", physLabel({Phys::DUp, Phys::LUp, Phys::DDown, Phys::LDown, Phys::DLeft, Phys::LLeft,
                                               Phys::DRight, Phys::LRight}, m));
    EXPECT_EQ("B / L1", physLabel({Phys::L1, Phys::South}, m));
    EXPECT_EQ("D-pad Up", physLabel({Phys::DUp}, m));
    EXPECT_EQ("\xE2\x80\x94", physLabel({}, m));
    EXPECT_EQ("Anbernic", m.labelOf(Phys::Home));
}

// ---- T8: the setting ----

TEST(ButtonMapSetting, FaceButtonsCollideWithKeycodesOnTheSamePhysicalButton) {
    const PadModel off = cube(false), on = cube(true), sw = cube(true, true);
    EXPECT_TRUE(sameButton("FACE_SOUTH", "BUTTON_A", off));   // gammapad off: BUTTON_A is the bottom button
    EXPECT_FALSE(sameButton("FACE_SOUTH", "BUTTON_B", off));
    EXPECT_TRUE(sameButton("FACE_SOUTH", "BUTTON_A", on));    // gammapad on: the same
    EXPECT_TRUE(sameButton("FACE_SOUTH", "BUTTON_B", sw));    // with ABXY Swap it sends BUTTON_B
    EXPECT_TRUE(sameButton("BUTTON_R1", "BUTTON_R1", off));
    EXPECT_FALSE(sameButton("NONE", "NONE", off));
    EXPECT_FALSE(sameButton("FACE_SOUTH", "", off));
    EXPECT_EQ(Phys::East, settingButton("FACE_EAST", off));
    EXPECT_EQ(Phys::kCount, settingButton("BUTTON_Z", off));
}

TEST(ButtonMapSetting, MigrationMovesOffAHotkeysButton) {
    const PadModel m = cube(false);
    std::string log;
    EXPECT_EQ("FACE_SOUTH", migrateButtonMap("FACE_SOUTH", {"BUTTON_R1", "BUTTON_L1", "BUTTON_R2", "BUTTON_L2", "NONE"}, m, &log));
    EXPECT_EQ("", log);
    EXPECT_EQ("FACE_EAST", migrateButtonMap("FACE_SOUTH", {"BUTTON_A", "BUTTON_L1"}, m, &log));
    EXPECT_NE(std::string::npos, log.find("BUTTON_A"));
    EXPECT_EQ("FACE_NORTH", migrateButtonMap("FACE_SOUTH", {"BUTTON_A", "BUTTON_B"}, m, &log));
    EXPECT_EQ("NONE", migrateButtonMap("FACE_SOUTH", {"BUTTON_A", "BUTTON_B", "BUTTON_X", "BUTTON_Y"}, m, &log));
    EXPECT_EQ("NONE", migrateButtonMap("NONE", {"BUTTON_A"}, m, &log));
}

// ---- the decided trigger rules ----

TEST(ButtonMapTrigger, ComboOnlyInNanosMenus) {
    EXPECT_TRUE(triggerOpens(Trigger::kFunctionSouth, Where::kNanoMenus));
    EXPECT_TRUE(triggerOpens(Trigger::kFunctionSouth, Where::kOverGame));
    EXPECT_TRUE(triggerOpens(Trigger::kComboSouth, Where::kNanoMenus));
    EXPECT_FALSE(triggerOpens(Trigger::kComboSouth, Where::kOverGame));
    static_assert(kPausesGame, "OA-71: the map pauses the game, as the Quick Menu does");
    static_assert(kBlocksGameInput, "the game gets no input while the map is up");
    static_assert(!kTurnsOnGammapad, "gammapad is never turned on for the browser list");
}

TEST(ButtonMapTrigger, BrowserStateAndHint) {
    EXPECT_EQ(BrowserState::kNeedsControllerEnable, browserState(false, true));
    EXPECT_EQ(BrowserState::kNeedsControllerEnable, browserState(false, false));
    EXPECT_EQ(BrowserState::kBindingsOff, browserState(true, false));
    EXPECT_EQ(BrowserState::kActive, browserState(true, true));
    // thimsy-padd has no Controller Enable: only Controller Bindings can stop it.
    EXPECT_EQ(BrowserState::kActive, browserState(false, true, true));
    EXPECT_EQ(BrowserState::kBindingsOff, browserState(false, false, true));
    EXPECT_STREQ("", browserHint(BrowserState::kActive));
    EXPECT_NE(std::string::npos, std::string(browserHint(BrowserState::kNeedsControllerEnable)).find("Controller Enable"));
}

// ---- T4: the context ----

namespace {

std::vector<ProfileRef> profiles() {
    return {
        {"retroarch", {"com.retroarch.aarch64", "com.retroarch", "com.retroarch.ra32"}},
        {"ppsspp", {"org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"}},
        {"dolphin", {"org.dolphinemu.dolphinemu", "org.dolphinemu.mmjr"}},
        {"watermelonds", {"me.magnum.melondualds"}},
        {"yabasanshiro2", {"org.devmiyax.yabasanshioro2"}},
        {"fallback", {"*"}},
    };
}

ContextInputs menus(ContextInputs::Focus f, const std::string& sys) {
    ContextInputs in;
    in.where = Where::kNanoMenus;
    in.focus = f;
    in.systemId = sys;
    in.profiles = profiles();
    return in;
}

ContextInputs over(const std::string& pkg) {
    ContextInputs in;
    in.where = Where::kOverGame;
    in.fgPkg = pkg;
    in.profiles = profiles();
    return in;
}

}  // namespace

TEST(ButtonMapContext, NanoMenus) {
    ContextInputs in = menus(ContextInputs::kFocusSystem, "snes");
    in.coreSo = "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so";
    Context c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("retroarch", c.emulator);
    EXPECT_EQ("snes9x", c.core);
    EXPECT_EQ("snes", c.systemId);
    EXPECT_EQ("", c.romPath);   // a system row has no game

    in = menus(ContextInputs::kFocusGame, "snes");   // a per-game emulator choice
    in.launchPkg = "me.magnum.melondualds";
    in.romPath = "/storage/emulated/0/ROMs/snes/a.sfc";
    c = resolveContext(in, catalog());
    EXPECT_EQ("watermelonds", c.emulator);
    EXPECT_EQ("/storage/emulated/0/ROMs/snes/a.sfc", c.romPath);

    in = menus(ContextInputs::kFocusRecent, "psp");
    in.launchPkg = "org.ppsspp.ppsspp";
    c = resolveContext(in, catalog());
    EXPECT_EQ("ppsspp", c.emulator);
    EXPECT_EQ("psp", c.systemId);

    in = menus(ContextInputs::kFocusGame, "nds");
    in.launchPkg = "me.magnum.melondualds";
    EXPECT_EQ("watermelonds", resolveContext(in, catalog()).emulator);
}

TEST(ButtonMapContext, NothingForAndroidGamesAppsAndSettings) {
    ContextInputs in = menus(ContextInputs::kFocusSystem, "androidgames");
    in.launchPkg = "org.thimsy.androidgames";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    in.focus = ContextInputs::kFocusGame;
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    EXPECT_EQ(Context::kNone, resolveContext(menus(ContextInputs::kFocusOther, ""), catalog()).kind);
    in = menus(ContextInputs::kFocusAppRow, "");
    in.appPkg = "com.android.settings";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    in.appPkg = "com.brave.browser";
    const Context c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kBrowser, c.kind);
    EXPECT_EQ("com.brave.browser", c.browserPkg);
}

TEST(ButtonMapContext, OverAnApp) {
    ContextInputs in = over("com.retroarch.aarch64");
    in.launchCore = "/data/data/com.retroarch.aarch64/cores/mgba_libretro_android.so";
    Context c = resolveContext(in, catalog());
    EXPECT_EQ("mgba", c.core);
    EXPECT_EQ("gba", c.systemId);
    in.launchSystem = "gb";   // Nano launched a Game Boy game on mGBA
    EXPECT_EQ("gb", resolveContext(in, catalog()).systemId);
    in.launchSystem = "psx";  // not a system mGBA plays: its own first
    EXPECT_EQ("gba", resolveContext(in, catalog()).systemId);

    in = over("com.retroarch.aarch64");
    in.launchCore = "/x/mgba_libretro_android.so";
    in.historyNewer = true;
    in.historyCore = "/data/user/0/com.retroarch.aarch64/cores/snes9x_libretro_android.so";
    in.historyPath = "/r/game.sfc";
    c = resolveContext(in, catalog());
    EXPECT_EQ("snes9x", c.core);
    EXPECT_EQ("snes", c.systemId);
    EXPECT_EQ("/r/game.sfc", c.romPath);

    EXPECT_EQ("psp", resolveContext(over("org.ppsspp.ppsspp"), catalog()).systemId);
    in = over("org.dolphinemu.dolphinemu");
    in.launchApp = "org.dolphinemu.dolphinemu";
    in.launchSystem = "wii";
    EXPECT_EQ("wii", resolveContext(in, catalog()).systemId);
    EXPECT_FALSE(resolveContext(in, catalog()).gameUnknown);
    EXPECT_EQ("gc", resolveContext(over("org.dolphinemu.dolphinemu"), catalog()).systemId);
    // Dolphin started outside Nano: its game is not known (the reader shows Wii Remote 1 first).
    EXPECT_TRUE(resolveContext(over("org.dolphinemu.dolphinemu"), catalog()).gameUnknown);
    in.launchSystem.clear();   // launched by Nano with no record of the game
    EXPECT_TRUE(resolveContext(in, catalog()).gameUnknown);
    EXPECT_EQ(Context::kBrowser, resolveContext(over("com.brave.browser"), catalog()).kind);
    EXPECT_EQ(Context::kBrowser, resolveContext(over("net.slions.fulguris.debug"), catalog()).kind);
    EXPECT_EQ(Context::kNone, resolveContext(over("com.shatteredpixel.shatteredpixeldungeon"), catalog()).kind);
    EXPECT_EQ(Context::kNone, resolveContext(over(""), catalog()).kind);
    EXPECT_EQ("watermelonds", resolveContext(over("me.magnum.melondualds"), catalog()).emulator);
    // An app the user installed that no hotkey profile names has no map of its own.
    EXPECT_EQ(Context::kNone, resolveContext(over("org.example.ds"), catalog()).kind);
    in = over("org.mozilla.firefox");
    in.browserPkgs = "org.mozilla.*, com.brave.browser";
    EXPECT_EQ(Context::kBrowser, resolveContext(in, catalog()).kind);
}

// Systems the emulator catalogue made (the microSD move's auto-add): named by its platform ("ws",
// "wsc") or their folder ("gamecube"), maybe with a player Thimsy doesn't ship (WonderSwan's first
// is the SwanEmu app, which has no profile).
TEST(ButtonMapContext, CatalogMadeSystems) {
    ReaderEnv env;
    env.root = nanotest::fixture("buttonmap/none");
    const char* const kSwan = "com.explusalpha.SwanEmu";
    ContextInputs in = menus(ContextInputs::kFocusSystem, "wsc");
    in.launchPkg = kSwan;
    Context c = resolveContext(in, catalog());
    ASSERT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("", c.emulator);
    MapResult r = build(env, c, cube(), catalog());
    EXPECT_EQ("WonderSwan Color", r.consoleName);
    EXPECT_EQ("wonderswan", r.drawing);
    EXPECT_EQ(kSwan, r.emulatorName);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ(std::string("No reader for ") + kSwan, r.notes[0]);
    in.systemId = "gamecube";   // a system named by its folder
    EXPECT_EQ("gamecube", build(env, resolveContext(in, catalog()), cube(), catalog()).drawing);
    in.systemId = "androidgames";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    in.systemId = "kodi";   // an app the catalogue draws no console for
    in.launchPkg = "org.xbmc.kodi";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);

    // RetroArch on a catalog id: the core's own system.
    in = menus(ContextInputs::kFocusSystem, "wsc");
    in.coreSo = "mednafen_wswan_libretro_android.so";
    r = build(env, resolveContext(in, catalog()), cube(), catalog());
    EXPECT_EQ("wonderswancolor", r.console);
    EXPECT_EQ("WonderSwan Color", r.consoleName);
    EXPECT_EQ("RetroArch Beetle WonderSwan", r.emulatorName);
    in = over("com.retroarch.aarch64");
    in.launchCore = "/data/user/0/com.retroarch.aarch64/cores/mednafen_wswan_libretro_android.so";
    in.launchSystem = "wsc";
    EXPECT_EQ("wonderswancolor", build(env, resolveContext(in, catalog()), cube(), catalog()).console);

    // Over the game: the app Nano launched for that system, and no other.
    in = over(kSwan);
    in.launchApp = kSwan;
    in.launchSystem = "ws";
    in.launchGame = "/storage/1234-ABCD/ROMs/ws/game.ws";
    c = resolveContext(in, catalog());
    ASSERT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("ws", c.systemId);
    EXPECT_EQ("/storage/1234-ABCD/ROMs/ws/game.ws", c.romPath);
    EXPECT_EQ("WonderSwan", build(env, c, cube(), catalog()).consoleName);
    in.launchApp = "org.ppsspp.ppsspp";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    in = over("com.shatteredpixel.shatteredpixeldungeon");
    in.launchApp = "com.shatteredpixel.shatteredpixeldungeon";
    in.launchSystem = "androidgames";
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    OverAppState s;
    launchStateFrom([&](const std::string& k) { return k == "sys.gammaos.nano.launch_app" ? std::string(kSwan) : std::string(); }, &s);
    EXPECT_EQ(kSwan, s.launchApp);
    EXPECT_EQ(kSwan, overAppContextInputs(s).launchApp);
}

// bmapyaba53: YabaSanshiro 2 over its game is the Saturn, started from Nano or outside it.
TEST(ButtonMapContext, YabaSanshiro2IsTheSaturn) {
    EXPECT_EQ("saturn", defaultSystemFor("yabasanshiro2"));
    ContextInputs in = over("org.devmiyax.yabasanshioro2");
    Context c = resolveContext(in, catalog());
    ASSERT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("yabasanshiro2", c.emulator);
    EXPECT_EQ("saturn", c.systemId);
    in.launchApp = "org.devmiyax.yabasanshioro2";
    in.launchSystem = "saturn";
    in.launchGame = "/storage/emulated/0/ROMs/saturn/Nights.chd";
    c = resolveContext(in, catalog());
    EXPECT_EQ("saturn", c.systemId);
    EXPECT_EQ("/storage/emulated/0/ROMs/saturn/Nights.chd", c.romPath);
    in = menus(ContextInputs::kFocusSystem, "saturn");
    in.launchPkg = "org.devmiyax.yabasanshioro2";
    c = resolveContext(in, catalog());
    EXPECT_EQ("yabasanshiro2", c.emulator);
    EXPECT_EQ("saturn", c.systemId);
}

// bmapyaba53: Nano's launch record (launch_system, launch_game) is that of the app Nano launched last.
// Over an app started outside Nano afterwards it is not this app's: the emulator's own console, no ROM.
TEST(ButtonMapContext, StaleLaunchSystemIgnoredForOtherApp) {
    ContextInputs in = over("org.devmiyax.yabasanshioro2");
    in.launchApp = "org.ppsspp.ppsspp";
    in.launchSystem = "psp";
    in.launchGame = "/storage/emulated/0/ROMs/psp/game.iso";
    Context c = resolveContext(in, catalog());
    EXPECT_EQ("yabasanshiro2", c.emulator);
    EXPECT_EQ("saturn", c.systemId);
    EXPECT_EQ("", c.romPath);
    // Dolphin started by hand after Nano launched a Wii game in it is still Dolphin: the record stands
    // while the app is the one launched.
    in = over("org.dolphinemu.dolphinemu");
    in.launchApp = "org.dolphinemu.dolphinemu";
    in.launchSystem = "wii";
    EXPECT_EQ("wii", resolveContext(in, catalog()).systemId);
    // ... and is not when another app was launched since: its first console.
    in.launchApp = "org.ppsspp.ppsspp";
    in.launchSystem = "psp";
    EXPECT_EQ("gc", resolveContext(in, catalog()).systemId);
    // No launch record at all (a Quick Resume boot): the first console, as before.
    in.launchApp.clear();
    in.launchSystem.clear();
    EXPECT_EQ("gc", resolveContext(in, catalog()).systemId);
    // Two packages of one profile (Dolphin and its MMJR fork): Nano's launch stands.
    in = over("org.dolphinemu.mmjr");
    in.launchApp = "org.dolphinemu.mmjr";
    in.launchSystem = "wii";
    EXPECT_EQ("wii", resolveContext(in, catalog()).systemId);
    in = over("org.dolphinemu.mmjr");
    in.launchApp = "org.dolphinemu.dolphinemu";
    in.launchSystem = "wii";
    in.launchGame = "/storage/emulated/0/ROMs/wii/game.wbfs";
    c = resolveContext(in, catalog());
    EXPECT_EQ("wii", c.systemId);
    EXPECT_EQ("/storage/emulated/0/ROMs/wii/game.wbfs", c.romPath);
    // RetroArch keeps its own rule (its core from the launch or content_history.lpl).
    in = over("com.retroarch.aarch64");
    in.launchApp = "org.ppsspp.ppsspp";
    in.launchCore = "/x/mgba_libretro_android.so";
    in.launchSystem = "gb";
    EXPECT_EQ("gb", resolveContext(in, catalog()).systemId);
}

TEST(ButtonMapContext, ComboDoesNothingOverAGame) {
    ContextInputs in = over("org.ppsspp.ppsspp");
    in.trigger = Trigger::kComboSouth;
    EXPECT_EQ(Context::kNone, resolveContext(in, catalog()).kind);
    in = menus(ContextInputs::kFocusRecent, "psp");
    in.launchPkg = "org.ppsspp.ppsspp";
    in.trigger = Trigger::kComboSouth;
    EXPECT_EQ(Context::kGame, resolveContext(in, catalog()).kind);
}

// The labels' key has the ROM's own system (wiibmap53 review): Game Options and the running game agree on
// a multi-system core. Over the game RetroArch's history is newer than the launch (it is written at every
// load), so the drawing is the core's first system; the key keeps Nano's launch system for Nano's ROM, and
// a game RetroArch loaded itself has its folder's name.
TEST(ButtonMapContext, LabelsKeyHasTheRomsOwnSystem) {
    const std::string rom = "/storage/emulated/0/ROMs/gbc/Pokemon Gold.gbc";
    ContextInputs m = menus(ContextInputs::kFocusGame, "gbc");
    m.coreSo = "/data/data/com.retroarch.aarch64/cores/mgba_libretro_android.so";
    m.romPath = rom;
    const Context fromList = resolveContext(m, catalog());
    EXPECT_EQ("gbc", fromList.keySystem);
    ContextInputs in = over("com.retroarch.aarch64");
    in.launchCore = m.coreSo;
    in.launchSystem = "gbc";
    in.launchRom = in.launchGame = rom;
    in.historyNewer = true;
    in.historyCore = m.coreSo;
    in.historyPath = "/sdcard/ROMs/gbc/Pokemon Gold.gbc";   // as RetroArch wrote it
    const Context running = resolveContext(in, catalog());
    EXPECT_EQ("mgba", running.core);
    EXPECT_EQ("gbc", running.keySystem);
    ReaderEnv env;
    EXPECT_EQ(labels::gameKey(env, fromList, &catalog()), labels::gameKey(env, running, &catalog()));
    EXPECT_EQ("gbc:pokemon gold", labels::gameKey(env, running, nullptr));
    // Without the history (it is off, or not written yet) the same key.
    in.historyNewer = false;
    EXPECT_EQ("gbc:pokemon gold", labels::gameKey(env, resolveContext(in, catalog()), nullptr));
    // A game RetroArch loaded itself (its own menu): its folder's name.
    in.historyNewer = true;
    in.historyPath = "/storage/ABCD-1234/ROMs/GameGear/Sonic.gg";
    in.historyCore = "/data/data/com.retroarch.aarch64/cores/genesis_plus_gx_libretro_android.so";
    const Context other = resolveContext(in, catalog());
    EXPECT_EQ("gamegear", other.keySystem);
    EXPECT_EQ("gamegear:sonic", labels::gameKey(env, other, nullptr));
    // In a subfolder of the list's (Scan ROM Subfolders): the folder that names a system the core plays.
    in.historyPath = "/storage/ABCD-1234/ROMs/GameGear/Hacks/Sonic.gg";
    EXPECT_EQ("gamegear", resolveContext(in, catalog()).keySystem);
    // A Quick Resume boot into such a game records no list; before RetroArch's history is written too.
    ContextInputs qr = over("com.retroarch.aarch64");
    qr.launchCore = m.coreSo;
    qr.launchRom = qr.launchGame = "/storage/emulated/0/ROMs/gbc/Hacks/Pokemon Gold.gbc";
    EXPECT_EQ("gbc:pokemon gold", labels::gameKey(env, resolveContext(qr, catalog()), &catalog()));
    qr.historyNewer = true;
    qr.historyCore = m.coreSo;
    qr.historyPath = qr.launchRom;
    EXPECT_EQ("gbc:pokemon gold", labels::gameKey(env, resolveContext(qr, catalog()), &catalog()));
    // The same path in its other spellings; an archive member is its archive.
    EXPECT_TRUE(sameRomPath("/sdcard/a/b.zip#c.bin", "/storage/emulated/0/a/b.zip"));
    EXPECT_TRUE(sameRomPath("/storage/self/primary/a.gb", "/storage/emulated/0/a.gb"));
    EXPECT_TRUE(sameRomPath("/data/media/0/ROMs/a.gb", "/sdcard/ROMs/a.gb"));   // as the lists have it
    EXPECT_TRUE(sameRomPath("/mnt/media_rw/ABCD-1234/a.gb", "/storage/ABCD-1234/a.gb"));
    EXPECT_FALSE(sameRomPath("/sdcard/Game #2.gb", "/sdcard/Game #3.gb"));   // no archive member
    EXPECT_FALSE(sameRomPath("/storage/ABCD-1234/a.gb", "/storage/emulated/0/a.gb"));
    EXPECT_FALSE(sameRomPath("", ""));
}

// A second system of a platform (Add System names it "psx_2") is drawn and read as the first; its labels keep
// the key they were saved under.
TEST(ButtonMapContext, ASecondSystemIsDrawnAsTheFirst) {
    const std::string rom = "/storage/emulated/0/ROMs/PSX Hacks/Crash Hack.cue";
    ReaderEnv env;
    // From the list, in an app no profile names.
    ContextInputs in = menus(ContextInputs::kFocusGame, "psx_2");
    in.launchPkg = "com.example.playstation";
    in.romPath = rom;
    Context c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("psx", c.systemId);
    EXPECT_EQ("psx_2:crash hack", labels::gameKey(env, c, &catalog()));
    // Over the same game.
    in = over("com.example.playstation");
    in.launchApp = in.fgPkg;
    in.launchSystem = "psx_2";
    in.launchGame = rom;
    c = resolveContext(in, catalog());
    EXPECT_EQ("psx", c.systemId);
    EXPECT_EQ("psx_2:crash hack", labels::gameKey(env, c, &catalog()));
    // A core of several systems: the game's, not the core's first (genesis).
    in = over("com.retroarch.aarch64");
    in.launchCore = "/x/genesis_plus_gx_libretro_android.so";
    in.launchSystem = "gamegear_2";
    in.launchRom = in.launchGame = "/storage/emulated/0/ROMs/GG Hacks/Sonic.gg";
    c = resolveContext(in, catalog());
    EXPECT_EQ("gamegear", c.systemId);
    EXPECT_EQ("gamegear_2:sonic", labels::gameKey(env, c, &catalog()));
    // An emulator with a profile.
    in = over("org.dolphinemu.dolphinemu");
    in.launchApp = in.fgPkg;
    in.launchSystem = "wii_2";
    c = resolveContext(in, catalog());
    EXPECT_EQ("wii", c.systemId);
    EXPECT_EQ("wii_2", c.keySystem);
    // No platform's name: as it was.
    in = menus(ContextInputs::kFocusGame, "new_system_2");
    in.launchPkg = "org.ppsspp.ppsspp";
    EXPECT_EQ("new_system_2", resolveContext(in, catalog()).systemId);
}

// The Quick Menu's Button Map row (wiibmap53 review): over a game, an emulator or a browser, not over
// other apps (YouTube, a file manager).
TEST(ButtonMapContext, QuickMenuMapRow) {
    const std::vector<ProfileRef> p = profiles();
    EXPECT_TRUE(quickMenuMapRow(true, "", p, ""));   // a native game: no package
    EXPECT_TRUE(quickMenuMapRow(false, "com.retroarch.aarch64", p, ""));   // RetroArch from its own icon
    EXPECT_TRUE(quickMenuMapRow(false, "org.dolphinemu.dolphinemu", p, ""));
    EXPECT_TRUE(quickMenuMapRow(false, "com.brave.browser", p, ""));
    EXPECT_FALSE(quickMenuMapRow(false, "com.google.android.youtube", p, ""));
    EXPECT_FALSE(quickMenuMapRow(false, "", p, ""));
}

TEST(ButtonMapContext, ContentHistory) {
    HistoryEntry h;
    ASSERT_TRUE(parseContentHistory(slurp(nanotest::fixture("buttonmap/retroarch/history/content_history.lpl")), &h));
    EXPECT_EQ("mGBA", h.coreName);
    EXPECT_EQ("mgba", coreFromSo(h.corePath));
    EXPECT_FALSE(parseContentHistory("{\"version\":\"1.5\",\"items\":[]}", &h));
    EXPECT_FALSE(parseContentHistory("{\"items\":[{\"path\":\"x\"", &h));
    EXPECT_FALSE(parseContentHistory("{\"items\":[{\"path\":\"x\",\"core_path\":\"DETECT\"}]}", &h));
    EXPECT_FALSE(parseContentHistory("", &h));
}

TEST(ButtonMapContext, PackageMatching) {
    EXPECT_TRUE(packageMatches("net.slions.fulguris.*", "net.slions.fulguris.full.fdroid"));
    EXPECT_FALSE(packageMatches("net.slions.fulguris.*", "net.slions.fulgurisx"));
    EXPECT_TRUE(packageMatches("com.brave.browser", "com.brave.browser"));
    EXPECT_FALSE(packageMatches("com.brave.browser", "com.brave.browser.beta"));
    EXPECT_FALSE(packageMatches("", ""));
    EXPECT_TRUE(isBrowserPackage("", "com.brave.browser"));
    EXPECT_FALSE(isBrowserPackage("", ""));
}

// ---- the catalogue ----

TEST(ButtonMapCatalog, ArtLoads) {
    const Catalog& c = catalog();
    EXPECT_EQ(54u, c.drawings.size());   // wiictl53: wii_remote, wii_sideways, wii_classic
    const Drawing* snes = c.drawing("snes");
    ASSERT_NE(nullptr, snes);
    ASSERT_NE(nullptr, snes->find("btn-a"));
    EXPECT_EQ("A", snes->find("btn-a")->name);
    ASSERT_NE(nullptr, c.drawing("dualshock"));
    EXPECT_EQ("stick-l", c.drawing("dualshock")->find("btn-l3")->id);   // an alias
    EXPECT_EQ("megadrive", c.systems.at("genesis").drawing);
    EXPECT_EQ("Upper fire", c.systems.at("atari5200").names.at("btn-1"));
    Catalog bad;
    EXPECT_FALSE(loadCatalog("{", "", "", &bad));
    EXPECT_TRUE(loadCatalog("{}", "{\"cores\":5}", "[]", &bad));
}

// Every anchor retropad.json names exists on the drawing of each system the core plays.
TEST(ButtonMapCatalog, RetropadAnchorsExist) {
    const Catalog& c = catalog();
    ASSERT_GE(c.cores.size(), 30u);
    auto anchorLike = [](const std::string& v) {
        for (const char* p : {"btn-", "dpad", "stick-", "c-", "key-", "rpad"})
            if (v.compare(0, strlen(p), p) == 0) return true;
        return false;
    };
    for (const auto& kv : c.cores) {
        const CoreMap& cm = kv.second;
        EXPECT_FALSE(cm.systems.empty()) << cm.core;
        for (const auto& sys : cm.systems) {
            std::string drawing = cm.drawing;
            if (drawing.empty()) {
                auto it = c.systems.find(sys);
                ASSERT_NE(c.systems.end(), it) << cm.core << " plays unknown system " << sys;
                drawing = it->second.drawing;
            }
            const Drawing* dr = c.drawing(drawing);
            ASSERT_NE(nullptr, dr) << cm.core << " " << sys;
            std::map<std::string, std::string> map = cm.map;
            for (const auto& v : cm.variants)
                if (v.option == "@system" && v.value == sys)
                    for (const auto& o : v.map) map[o.first] = o.second;
            for (const auto& m : map) {
                if (m.first == "dpad" && m.second.empty()) continue;
                const std::string base = m.second.substr(0, m.second.find(':'));
                if (!anchorLike(base) || base == "dpad") continue;
                EXPECT_NE(nullptr, dr->find(base)) << cm.core << "/" << sys << ": " << m.first << " -> " << m.second;
            }
        }
    }
}

// Every core the build ships (the build repo's mods/retroarch-cores.txt) has a table.
TEST(ButtonMapCatalog, EveryShippedCoreHasATable) {
    const std::string thimsy = nanotest::buildRepo("mods/retroarch-cores.txt");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/retroarch-cores.txt is not reachable (THIMSY_DIR)";
    std::istringstream in(slurp(thimsy + "/mods/retroarch-cores.txt"));
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        line = line.substr(0, line.find('#'));
        std::istringstream ls(line);
        std::string w;
        std::vector<std::string> words;
        while (ls >> w) words.push_back(w);
        if (words.empty()) continue;
        const std::string core = words.size() >= 3 && words[0] == "D" && words[1] == "-" ? words[2] : words[0];
        EXPECT_NE(nullptr, catalog().core(core)) << core << " ships without a retropad.json entry";
        n++;
    }
    EXPECT_GE(n, 30);
}

// Every perGame core (the game names its own buttons) has its per-game table in the build repo's
// mods/buttonmap-arcade (arcade_controls_plan.md §7.1), which 51-buttonmap-arcade.sh installs, and the
// table says it is that core's (FinalBurn Neo's from phase 2's harness, with its licence beside it).
TEST(ButtonMapCatalog, EveryPerGameCoreHasAnArcadeTable) {
    const std::string thimsy = nanotest::buildRepo("mods/retroarch-cores.txt");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo is not reachable (THIMSY_DIR)";
    int n = 0;
    for (const auto& kv : catalog().cores) {
        if (!kv.second.perGame) continue;
        const std::string table = android::bmap::arcade::tableFor(kv.first);
        EXPECT_FALSE(table.empty()) << kv.first << " is perGame but names no arcade table";
        if (table.empty()) continue;
        android::bmap::arcade::ArcadeHeader h;
        EXPECT_TRUE(android::bmap::arcade::readArcadeHeader(thimsy + "/mods/buttonmap-arcade/" + table, &h))
            << kv.first << ": no " << table;
        EXPECT_EQ(kv.first, h.core);
        EXPECT_FALSE(h.layouts.empty()) << table;
        n++;
    }
    EXPECT_GE(n, 3);
    EXPECT_EQ(0, access((thimsy + "/mods/buttonmap-arcade/LICENSE.fbneo.txt").c_str(), R_OK));
}

// Every system the build ships (mods/nano-systems.txt, each player resolved in Nano's emulator
// catalog as nano_systems.py does) has a map in the menus and over its game: a context, a reader,
// the console's name and drawing. So does each system the microSD move's auto-add makes for those
// ROM folders from the catalog (NanoMenuXmb.cpp gsAutoAddTick): named by the catalog platform
// ("ws", "wsc", "coleco"), with the platform's first player that runs here, or, made before that
// rule, its first player whatever it is (WonderSwan's SwanEmu app): the console's drawing, no reader.
TEST(ButtonMapContext, EveryShippedSystemHasAMap) {
    const std::string thimsy = nanotest::buildRepo("mods/nano-systems.txt");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/nano-systems.txt is not reachable (THIMSY_DIR)";
    auto jsonFiles = [](const std::string& dir, const std::function<void(const njson::Value&)>& each) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            njson::Value v;
            if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0 && njson::parse(slurp(dir + "/" + n), &v)) each(v);
        }
        closedir(d);
    };
    // The shipped catalogue is GammaOS's own folder (the patch edits only some of its files): a host
    // runner that copies only the files the patch makes has none of it (review53). The runners that lay the
    // base's folders out (check-unit, ctest) name it in NANO_DAIJISHOU_DIR: there it must be.
    if (access((nanoDir() + "/ps3xmb/daijishou").c_str(), R_OK) != 0) {
        ASSERT_TRUE(getenv("NANO_DAIJISHOU_DIR") == nullptr) << "the shipped ps3xmb/daijishou catalogue is missing";
        GTEST_SKIP() << "the shipped ps3xmb/daijishou catalogue is not here (check-unit and ctest run this test)";
    }
    std::map<std::string, std::string> players;                                   // uniqueId -> am start arguments
    std::map<std::string, std::vector<std::string>> platformPlayers;              // platform id -> its players, in order
    jsonFiles(nanoDir() + "/ps3xmb/daijishou", [&](const njson::Value& v) {
        const njson::Value* pf = v.find("platform");
        const std::string pid = pf ? pf->getString("uniqueId") : std::string();
        if (const njson::Value* pl = v.find("playerList"); pl && pl->isArray())
            for (const auto& p : pl->arr) {
                players[p.getString("uniqueId")] = p.getString("amStartArguments");
                if (!pid.empty()) platformPlayers[pid].push_back(p.getString("uniqueId"));
            }
    });
    ASSERT_FALSE(players.empty());
    std::vector<ProfileRef> profs;
    std::set<std::string> profiled;
    jsonFiles(thimsy + "/mods/hotkeys", [&](const njson::Value& v) {
        ProfileRef r{v.getString("id"), {}};
        if (const njson::Value* pk = v.find("packages"); pk && pk->isArray())
            for (const auto& x : pk->arr) r.packages.push_back(x.asString());
        if (r.id != "fallback") profiled.insert(r.packages.begin(), r.packages.end());
        profs.push_back(r);
    });
    std::set<std::string> shippedCores;
    {
        std::istringstream cores(slurp(thimsy + "/mods/retroarch-cores.txt"));
        std::string l;
        while (std::getline(cores, l)) {
            std::istringstream ls(l.substr(0, l.find('#')));
            std::vector<std::string> w;
            for (std::string x; ls >> x;) w.push_back(x);
            if (!w.empty()) shippedCores.insert(w.size() >= 3 && w[0] == "D" && w[1] == "-" ? w[2] : w[0]);
        }
    }
    nanotest::TempDir t("bmapsystems");
    ReaderEnv env;
    env.root = t.path();
    const PadModel pad = cube();
    const std::regex fieldSep(" {2,}"), pkgRe("-n (\\S+?)/"),
        coreRe("-e LIBRETRO (?:\\S*/)?([A-Za-z0-9_\\-]+?)(?:_libretro_android\\.so)?(?:\\s|$)");
    // A player as Nano's emulator picker applies it (applyEmuEntryToSystem): a RetroArch core, else an app.
    auto launchOf = [&](const std::string& player, std::string* coreSo, std::string* pkg) {
        const std::string& args = players[player];
        std::smatch m;
        coreSo->clear();
        pkg->clear();
        if (std::regex_search(args, m, pkgRe)) *pkg = m[1].str();
        if (pkg->find("retroarch") != std::string::npos && std::regex_search(args, m, coreRe)) {
            *coreSo = m[1].str() + "_libretro_android.so";
            pkg->clear();
        }
    };
    // The map for a system, in the menus and over its game; reader: whether a reader must read it.
    auto check = [&](const std::string& sys, const std::string& coreSo, const std::string& pkg, bool reader) {
        SCOPED_TRACE(sys + " " + coreSo + pkg);
        MenuFocus mf;
        mf.item = MenuFocus::kSystem;
        mf.systemId = sys;
        mf.coreSo = coreSo;
        mf.launchPkg = pkg;
        ContextInputs menu = menuContextInputs(mf, Trigger::kFunctionSouth);
        menu.profiles = profs;
        OverAppState os;
        os.fgPkg = os.launchApp = coreSo.empty() ? pkg : "com.retroarch.aarch64";
        os.launchSystem = sys;
        os.launchGame = "/storage/emulated/0/ROMs/" + sys + "/game";
        if (!coreSo.empty()) os.launchCore = "/data/user/0/com.retroarch.aarch64/cores/" + coreSo;
        ContextInputs over = overAppContextInputs(os);
        over.profiles = profs;
        for (const ContextInputs& ci : {menu, over}) {
            const Context c = resolveContext(ci, catalog());
            if (sys == "androidgames") {   // the Android games: nothing to map
                EXPECT_EQ(Context::kNone, c.kind);
                continue;
            }
            ASSERT_EQ(Context::kGame, c.kind);
            const MapResult r = build(env, c, pad, catalog());
            bool noReader = false;
            for (const auto& note : r.notes) noReader = noReader || note.find("No reader") != std::string::npos;
            if (reader) EXPECT_FALSE(noReader) << c.emulator;
            EXPECT_TRUE(catalog().systems.count(r.console)) << r.console;
            EXPECT_NE(r.console, r.consoleName);
            if (c.emulator != "scummvm") EXPECT_NE(nullptr, catalog().drawing(r.drawing)) << r.drawing;   // ScummVM: a table
            if (!noReader) EXPECT_FALSE(r.rows.empty());
        }
    };
    std::istringstream in(slurp(thimsy + "/mods/nano-systems.txt"));
    std::string line;
    int n = 0, made = 0;
    std::set<std::string> wsMade;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line.find_first_not_of(' ') == std::string::npos) continue;
        const std::vector<std::string> parts(std::sregex_token_iterator(line.begin(), line.end(), fieldSep, -1),
                                             std::sregex_token_iterator());
        const std::string sys = parts[0];
        std::map<std::string, std::string> f;
        for (size_t i = 1; i < parts.size(); i++) {
            const size_t eq = parts[i].find('=');
            if (eq != std::string::npos) f[parts[i].substr(0, eq)] = parts[i].substr(eq + 1);
        }
        std::string coreSo, pkg = f["package"];
        if (f.count("player")) {
            ASSERT_TRUE(players.count(f["player"])) << sys;
            launchOf(f["player"], &coreSo, &pkg);
        }
        n++;
        check(sys, coreSo, pkg, true);
        if (sys == "androidgames") continue;
        // The catalog platforms the auto-add can make of this system's ROM folder.
        for (const auto& alias : nanosys::romFolderAliases(sys)) {
            auto pp = platformPlayers.find(alias);
            if (pp == platformPlayers.end() || pp->second.empty()) continue;
            made++;
            if (alias == "ws" || alias == "wsc") wsMade.insert(alias);
            std::string firstCore, firstPkg, readyCore, readyPkg;
            launchOf(pp->second[0], &firstCore, &firstPkg);
            check(alias, firstCore, firstPkg, false);
            // RetroArch cores first, as emuPlatformChoices orders the ones that run here.
            for (int pass = 0; pass < 2 && readyCore.empty() && readyPkg.empty(); pass++)
                for (const auto& p : pp->second) {
                    std::string cso, pk;
                    launchOf(p, &cso, &pk);
                    const bool ok = pass == 0 ? !cso.empty() && shippedCores.count(cso.substr(0, cso.find("_libretro")))
                                              : !pk.empty() && profiled.count(pk);
                    if (ok) { readyCore = cso; readyPkg = pk; break; }
                }
            if (!readyCore.empty() || !readyPkg.empty()) check(alias, readyCore, readyPkg, true);
            // bmapyaba53: any player with a hotkey profile, not only the first ready one (YabaSanshiro 2
            // for the Saturn, whose system plays on RetroArch), has a reader.
            for (const auto& p : pp->second) {
                std::string cso, pk;
                launchOf(p, &cso, &pk);
                if (cso.empty() && !pk.empty() && profiled.count(pk)) check(alias, "", pk, true);
            }
        }
    }
    EXPECT_GE(n, 40);
    EXPECT_GE(made, 30);
    EXPECT_EQ((std::set<std::string>{"ws", "wsc"}), wsMade);
}

// ---- T7: the browser list follows gammapad's BrowserMode ----

TEST(ButtonMapBrowser, CoversEveryCaseOfBrowserModeOnButton) {
    std::string src;
    for (const std::string& top : {std::string(getenv("ANDROID_BUILD_TOP") ? getenv("ANDROID_BUILD_TOP") : ""),
                                   nanoDir() + "/../../../.."}) {
        if (top.empty()) continue;
        src = slurp(top + "/frameworks/native/services/gammapad/BrowserMode.cpp");
        if (!src.empty()) break;
    }
    if (src.empty())
        GTEST_SKIP() << "BrowserMode.cpp is in the Android build tree (ANDROID_BUILD_TOP) or, for the quick tests "
                        "(test_nano_units.py), which fail without it, in the patch";
    const size_t a = src.find("void BrowserMode::onButton(");
    ASSERT_NE(std::string::npos, a);
    const size_t b = src.find("\nvoid BrowserMode::", a + 10);
    const std::string body = src.substr(a, b == std::string::npos ? std::string::npos : b - a);
    std::set<std::string> cases;
    const std::regex re("case (BTN_[A-Z0-9_]+)");
    for (auto it = std::sregex_iterator(body.begin(), body.end(), re); it != std::sregex_iterator(); ++it)
        cases.insert((*it)[1]);
    ASSERT_GE(cases.size(), 10u);
    std::set<std::string> listed;
    for (const auto& r : catalog().browser) {
        std::string rest = r.control;
        while (!rest.empty()) {
            const size_t plus = rest.find('+');
            listed.insert(rest.substr(0, plus));
            rest = plus == std::string::npos ? std::string() : rest.substr(plus + 1);
        }
    }
    for (const auto& c : cases) EXPECT_TRUE(listed.count(c)) << c << " is handled by BrowserMode but not in browser.json";
    for (const auto& l : listed)
        if (l.compare(0, 4, "BTN_") == 0) EXPECT_NE(std::string::npos, src.find(l)) << l << " is in browser.json but not in BrowserMode";
    // The bookmark key differs per browser.
    EXPECT_NE(std::string::npos, src.find(catalog().browserBookmarkCtrlB));
}

TEST(ButtonMapBrowser, RowsLabelledThroughThePadModel) {
    Context ctx;
    ctx.kind = Context::kBrowser;
    ctx.browserPkg = "com.brave.browser";
    ReaderEnv env;
    // BrowserMode sees gammapad's codes: BTN_A is the bottom button with the swap off.
    const MapResult r = build(env, ctx, cube(true), catalog());
    EXPECT_EQ("Brave", r.emulatorName);
    ASSERT_FALSE(r.rows.empty());
    EXPECT_EQ("Enter", r.rows[0].consoleName);
    EXPECT_EQ("B", rowKeys(r.rows[0], cube(true)));
    const MapResult s = build(env, ctx, cube(true, true), catalog());
    EXPECT_EQ("A", rowKeys(s.rows[0], cube(true, true)));
    bool chord = false;
    for (const auto& row : r.rows) chord = chord || row.keys == "Select + L1";
    EXPECT_TRUE(chord);
}

// Linux: thimsy-padd's Browser Mode reads the buttons by position after ABXY Swap, whatever the pad in hand
// is (Thimsy Gamepad, a pad no spec knows) and with no gammapad running: the rows name the button that does
// it. X reloads: the left button.
TEST(ButtonMapBrowser, RowsNameThePositionsPaddReads) {
    Context ctx;
    ctx.kind = Context::kBrowser;
    ctx.browserPkg = "emu:cog";
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    env.paths.browserPadAlways = true;
    DeviceId thimsy, unknown;
    thimsy.vendor = 0x5448;
    thimsy.product = 1;
    unknown.vendor = 0x1234;
    unknown.product = 0x5678;
    for (const char* swap : {"0", "1"}) {
        props["persist.gammaos.gamepad.abxy_swap"] = swap;
        const bool on = std::string(swap) == "1";
        const GamepadState gp = gamepadStateFrom(env.prop);
        ASSERT_EQ(on, gp.swap);
        for (const DeviceId& d : {thimsy, unknown}) {
            const PadModel pad = padModelFor(d, {cubeSpec()}, gp);
            std::map<std::string, std::vector<Phys>> phys;
            for (const Row& row : build(env, ctx, pad, catalog()).rows)
                if (row.keys.empty()) phys[row.consoleName] = row.phys;   // a button alone
            const auto want = [&](Phys p) { return std::vector<Phys>{on ? swappedPhys(p) : p}; };
            EXPECT_TRUE(phys["Enter"] == want(Phys::South)) << swap << " " << d.vendor;
            EXPECT_TRUE(phys["Back"] == want(Phys::East)) << swap << " " << d.vendor;
            EXPECT_TRUE(phys["Refresh"] == want(Phys::West)) << swap << " " << d.vendor;
            EXPECT_TRUE(phys["Bookmark this page"] == want(Phys::North)) << swap << " " << d.vendor;
            Context cog = ctx;   // what thimsy-padd sends for it to Cog
            cog.browserNoBookmarks = true;
            for (const Row& row : build(env, cog, pad, catalog()).rows)
                if (row.keys.empty()) phys[row.consoleName] = row.phys;
            EXPECT_TRUE(phys["Block ads on/off"] == want(Phys::North)) << swap << " " << d.vendor;
        }
    }
}

// CU-BROWSER-PADS: the map shows the layout in use, by the sticks of the pad in hand. Where one is missing the browser
// opens in cursor mode, so that is the row's text and the other the note. The RG ARC's own letters.
TEST(ButtonMapBrowser, TheLayoutOfADeviceThatLacksAStick) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    env.paths.browserPadAlways = true;
    env.paths.facesByPrint = true;
    Context web;
    web.kind = Context::kBrowser;
    web.browserPkg = "emu:cog";
    web.browserNoBookmarks = true;
    const auto printed = [](int evdev) -> std::string {
        return evdev == 304 ? "B" : evdev == 305 ? "A" : evdev == 307 ? "X" : evdev == 308 ? "Y" : "";
    };
    using Table = std::map<std::string, std::string>;   // the buttons -> the text, "text / note" with one
    const auto table = [&](const dpadaxis::Sticks& sticks, std::string* hint = nullptr) {
        GamepadState gp = gamepadStateFrom(env.prop);
        gp.axisHotkeys = true;
        PadModel m = padModelForPadd(paddPlayerOne(), nanoslots::Slots(), {}, gp, -1, printed);
        m.givenByPrint = givenByPrint(env.paths, web, m);
        m.sticks = sticks;
        Table out;
        for (const Row& row : build(env, web, m, catalog()).rows) {
            if (row.dim) continue;
            EXPECT_TRUE(out.emplace(rowKeys(row, m), row.consoleName + (row.note.empty() ? "" : " / " + row.note)).second)
                    << rowKeys(row, m);
        }
        if (hint) *hint = browserHintText(browserpad::hint(browserpad::layoutOf(sticks)), env, m);
        return out;
    };
    const std::string combo = "Passes through to the system (hotkeys, hold to quit)";
    const Table same = {
        {"A", "Left click (hold to drag) / Cursor mode off: Enter"}, {"B", "Back"},
        {"X", "Right click / Cursor mode off: Refresh"}, {"Y", "Block ads on/off"}, {"L1", "Previous tab"},
        {"R1", "Next tab"}, {"L3", "Close tab"}, {"R3", "New tab"}, {"Start", "Address bar"},
        {"Select + L1", "Close tab"}, {"Select + R1", "New tab"}, {"Select + X", "Refresh"},
        {"Select + Y", "Mobile or desktop pages"}, {"Select + A", "Cursor mode on/off"}};
    const auto with = [](Table t, const Table& more) { t.insert(more.begin(), more.end()); return t; };
    std::string hint;
    EXPECT_EQ(with(same, {{"D-pad", "Move the cursor / Cursor mode off: Arrow keys"}, {"L2", "Scroll up"},
                          {"R2", "Scroll down"}, {"Select + D-pad", "Scroll"}}),
              table({false, false}, &hint));
    EXPECT_EQ("D-pad: cursor. A: click. L2 / R2: scroll. Select + A: arrow keys.", hint);
    const Table one = with(same, {{"D-pad", "Scroll / Cursor mode off: Arrow keys"}, {"L2", "Right click (hold to drag)"},
                                  {"R2", "Left click (hold to drag)"},
                                  {"Select + D-pad", "Arrow keys / Cursor mode off: Scroll"}});
    EXPECT_EQ(with(one, {{"Left stick", "Mouse cursor"}}), table({true, false}, &hint));
    EXPECT_EQ("Stick: cursor. D-pad: scroll. A: click. Select + A: arrow keys.", hint);
    EXPECT_EQ(with(one, {{"Right stick", "Mouse cursor"}}), table({false, true}));
    // A hotkey combo has its row in every layout once it is chosen: none is by default.
    for (const dpadaxis::Sticks& sticks : {dpadaxis::Sticks{false, false}, dpadaxis::Sticks{true, false},
                                           dpadaxis::Sticks{false, true}, dpadaxis::Sticks{true, true}}) {
        props.clear();
        const Table off = table(sticks);
        props["persist.gammaos.hotkeys.combo"] = "BUTTON_START+BUTTON_SELECT";
        EXPECT_EQ(with(off, {{"Start + Select", combo}}), table(sticks));
        props["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBL+BUTTON_THUMBR";
        EXPECT_EQ(with(off, {{"L3 + R3", combo}}), table(sticks));
        props.clear();
    }
    const Table two = table({true, true});
    EXPECT_EQ("Enter / Cursor mode: Left click (hold to drag)", two.at("A"));
    EXPECT_EQ("Arrow keys / Cursor mode: Move the cursor", two.at("D-pad"));
    EXPECT_EQ("Scroll", two.at("Left stick"));
    EXPECT_EQ("Mouse cursor", two.at("Right stick"));
    EXPECT_EQ("Left click (hold to drag)", two.at("R2"));
    EXPECT_EQ(0u, two.count("Select + X"));   // X itself there
    // Every text of every layout is one the user's language has, and every layout named is one there is.
    const std::set<std::string> ui(uiStrings().begin(), uiStrings().end());
    for (const BrowserRow& r : catalog().browser) {
        for (const std::string& s : {r.action, r.cursorAction, r.noBookmarks}) EXPECT_TRUE(s.empty() || ui.count(s)) << s;
        browserpad::Layout l;
        for (const std::string& n : r.layouts) EXPECT_TRUE(browserpad::parse(n, &l)) << n;
    }
}

// The hotkey combo passes through to the system: its row names the combo chosen, and goes with Off.
TEST(ButtonMapBrowser, HotkeyComboRowFollowsTheSetting) {
    Context ctx;
    ctx.kind = Context::kBrowser;
    ctx.browserPkg = "com.brave.browser";
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    auto passes = [&] {
        for (const auto& row : build(env, ctx, cube(true), catalog()).rows)
            if (row.consoleName == "Passes through to the system (hotkeys, hold to quit)") return row.keys;
        return std::string("none");
    };
    EXPECT_EQ("none", passes());   // Off by default
    props["persist.gammaos.hotkeys.combo"] = "BUTTON_START+BUTTON_SELECT";
    EXPECT_EQ("Start + Select", passes());
    props["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBL+BUTTON_THUMBR";
    EXPECT_EQ("L3 + R3", passes());
    env.stickClicks = false;   // a handheld without L3 and R3
    EXPECT_EQ("Start + Select", passes());
    env.stickClicks = true;
    props["persist.gammaos.hotkeys.combo"] = "NONE";
    EXPECT_EQ("none", passes());
}

// CU-BROWSER: Cog is the Linux browser; its tab rows grey on the low-memory device and its
// bookmarks row greys everywhere on Linux, where Y has its own action (CU-BROWSER-SPEED-1).
TEST(ButtonMapBrowser, CogContextAndGreyedRows) {
    EXPECT_TRUE(isBrowserPackage("", "emu:cog", "emu:cog"));
    EXPECT_FALSE(isBrowserPackage("", "com.brave.browser", "emu:cog"));
    EXPECT_TRUE(isBrowserPackage("com.brave.browser", "com.brave.browser", "emu:cog"));
    Context ctx;
    ctx.kind = Context::kBrowser;
    ctx.browserPkg = "emu:cog";
    ctx.browserLabel = "Cog";   // the platform's name for it (Emulators::browsers)
    ctx.browserTabs = false;
    ctx.browserNoBookmarks = true;
    ReaderEnv env;
    const MapResult r = build(env, ctx, cube(true), catalog());
    EXPECT_EQ("Cog", r.emulatorName);
    std::map<std::string, const Row*> byAction;
    for (const Row& row : r.rows) byAction[row.consoleName] = &row;
    for (const char* action : {"Previous tab", "Next tab", "Close tab", "New tab"}) {
        ASSERT_TRUE(byAction.count(action)) << action;
        EXPECT_TRUE(byAction[action]->dim) << action;
        EXPECT_EQ("Not on this device", rowKeys(*byAction[action], cube(true))) << action;
    }
    ASSERT_TRUE(byAction.count("Bookmarks"));
    EXPECT_TRUE(byAction["Bookmarks"]->dim);
    EXPECT_EQ("Not in this browser", rowKeys(*byAction["Bookmarks"], cube(true)));
    EXPECT_FALSE(byAction.count("Bookmark this page"));
    // Y is the top button, printed X on the Cube.
    const std::map<std::string, std::string> own = {{"Block ads on/off", "X"}, {"Mobile or desktop pages", "Select + X"}};
    for (const auto& a : own) {
        ASSERT_TRUE(byAction.count(a.first)) << a.first;
        EXPECT_FALSE(byAction[a.first]->dim) << a.first;
        EXPECT_EQ(a.second, rowKeys(*byAction[a.first], cube(true))) << a.first;
        EXPECT_EQ(1, std::count_if(uiStrings().begin(), uiStrings().end(),
                                   [&](const char* s) { return a.first == s; })) << a.first;
    }
    const std::set<std::string> ui(uiStrings().begin(), uiStrings().end());
    for (const Row& row : r.rows)
        if (row.dim) EXPECT_TRUE(ui.count(row.keys)) << row.keys;   // shown in the user's language
    EXPECT_FALSE(byAction["Enter"]->dim);
    ctx.browserTabs = true;   // ARC-D: tabs live, bookmarks still greyed
    const MapResult d = build(env, ctx, cube(true), catalog());
    for (const Row& row : d.rows)
        if (row.consoleName == "Next tab") EXPECT_FALSE(row.dim);
    // Android's browsers keep their bookmark rows and have none of Cog's.
    ctx.browserNoBookmarks = false;
    std::set<std::string> android;
    for (const Row& row : build(env, ctx, cube(true), catalog()).rows) android.insert(row.consoleName);
    EXPECT_TRUE(android.count("Bookmark this page"));
    for (const auto& a : own) EXPECT_FALSE(android.count(a.first)) << a.first;
}

// CU-BROWSER: the platform's browser list (Linux's runnable browser definitions) is the default
// browser list, with its names; any of them gets Browser Controls, the user's list still wins, and
// Android's default (Brave, Fulguris) is unchanged where the platform lists none.
TEST(ButtonMapBrowser, PlatformListedBrowsersAndTheirNames) {
    ContextInputs in = over("emu:surf");
    in.defaultBrowserPkgs = "emu:cog,emu:surf";
    in.browserLabels = {{"emu:cog", "Cog"}, {"emu:surf", "Surf"}};
    in.browserTabs = false;
    in.browserNoBookmarks = true;
    Context c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kBrowser, c.kind);
    EXPECT_EQ("emu:surf", c.browserPkg);
    EXPECT_EQ("Surf", c.browserLabel);
    EXPECT_FALSE(c.browserTabs);
    EXPECT_TRUE(c.browserNoBookmarks);
    ReaderEnv env;
    EXPECT_EQ("Surf", build(env, c, cube(true), catalog()).emulatorName);
    in.fgPkg = "emu:cog";
    c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kBrowser, c.kind);
    EXPECT_EQ("Cog", c.browserLabel);
    in.browserPkgs = "emu:surf";   // the user's list wins over the platform's
    EXPECT_NE(Context::kBrowser, resolveContext(in, catalog()).kind);
    // Android: no platform list, gammapad's default.
    ContextInputs a = over("com.brave.browser");
    c = resolveContext(a, catalog());
    EXPECT_EQ(Context::kBrowser, c.kind);
    EXPECT_EQ("", c.browserLabel);
    EXPECT_TRUE(c.browserTabs);
    EXPECT_FALSE(c.browserNoBookmarks);
    EXPECT_EQ("Brave", build(env, c, cube(true), catalog()).emulatorName);
    EXPECT_NE(Context::kBrowser, resolveContext(over("emu:cog"), catalog()).kind);
}

// ---- the hotkeys section ----

// The Disc Swap Button's row: by position (the left button, printed Y, by default), only where the
// emulator's profile can change discs, and only with Universal Hotkeys on.
TEST(ButtonMapHotkeys, DiscSwapRowFollowsTheProfileAndPosition) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    const std::string fn = devkeys::builtin().functionPrompt();
    std::map<std::string, std::string> actions = {{"disc_next", "key_sequence"}};
    std::vector<HotkeyRow> rows;
    auto has = [&](const std::string& keys, const std::string& action) {
        for (const auto& r : rows) if (r.keys == keys && r.action == action) return true;
        return false;
    };
    auto discRows = [&] {
        int n = 0;
        for (const auto& r : rows) n += r.action == "Next disc";
        return n;
    };
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_TRUE(has("Anbernic + Y", "Next disc"));
    EXPECT_EQ(1, discRows());
    // Every hotkey row's text can be translated (the panel's trKey only takes uiStrings).
    std::set<std::string> ui(uiStrings().begin(), uiStrings().end());
    for (const auto& r : rows) EXPECT_TRUE(ui.count(r.action)) << r.action;
    // The hotkey combo works for it too, so its row shows with the disc row alone. None is chosen by default.
    EXPECT_FALSE(has("L3 + R3", "Works in place of the function button for these"));
    props["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBL+BUTTON_THUMBR";
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_TRUE(has("L3 + R3", "Works in place of the function button for these"));
    // By position: with ABXY Swap on, still the left button, under its own print.
    rows = chordRows(actions, env, cube(true, true), fn);
    EXPECT_TRUE(has("Anbernic + Y", "Next disc"));
    props["persist.gammaos.hotkeys.disc"] = "FACE_EAST";
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_TRUE(has("Anbernic + A", "Next disc"));
    props["persist.gammaos.hotkeys.disc"] = "BUTTON_R1";
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_TRUE(has("Anbernic + R1", "Next disc"));
    for (const char* off : {"NONE", "OFF"}) {
        props["persist.gammaos.hotkeys.disc"] = off;
        rows = chordRows(actions, env, cube(), fn);
        EXPECT_EQ(0, discRows()) << off;
    }
    props.erase("persist.gammaos.hotkeys.disc");
    // No row where the emulator can't change discs: "none", or no disc_next at all.
    actions["disc_next"] = "none";
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_EQ(0, discRows());
    rows = chordRows(profileActions(slurp(nanotest::fixture("buttonmap/profiles/mupen64plus-fz.json"))), env, cube(), fn);
    EXPECT_EQ(0, discRows());
    actions["disc_next"] = "key_sequence";
    props["persist.gammaos.hotkeys.enable"] = "0";
    rows = chordRows(actions, env, cube(), fn);
    EXPECT_EQ(0, discRows());
}

// Button Combo Map: L3 + R3 = Select gives the game Select, so the map says so, by the names on the pad.
TEST(ButtonMapHotkeys, EachButtonComboHasARow) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    const std::string fn = devkeys::builtin().functionPrompt();
    // The rows a combo map adds to the ones without it, as "keys=action|...".
    auto added = [&](const PadModel& pad, const std::string& map) {
        props.erase("persist.gammaos.gamepad.combo_map");
        const size_t before = chordRows({}, env, pad, fn).size();
        props["persist.gammaos.gamepad.combo_map"] = map;
        const std::vector<HotkeyRow> rows = chordRows({}, env, pad, fn);
        std::string out;
        for (size_t i = before; i < rows.size(); i++) out += (i > before ? "|" : "") + rows[i].keys + "=" + rows[i].action;
        return out;
    };
    EXPECT_EQ("L3 + R3=Select", added(cube(true), "317+318=314"));
    EXPECT_EQ("L3 + R3=Select|L1 + R1=Start", added(cube(true), "317+318=314,310+311=315"));
    EXPECT_EQ("", added(cube(true), "317+317=314,317=314,x"));   // no combos: malformed
    EXPECT_EQ("", added(cube(false), "317+318=314"));             // gammapad off: nothing carries it out
    // The codes are the ones after ABXY Swap (304 what the game takes for the bottom button) and Button Remap.
    EXPECT_EQ("L3 + B=X", added(cube(true), "317+304=308"));
    EXPECT_EQ("L3 + A=Y", added(cube(true, true), "317+304=308"));
    EXPECT_EQ("L3 + L1=Select", added(cube(true, false, "310:318,318:310"), "317+318=314"));
    EXPECT_EQ("L3 + R3=Select", added(cube(true, false, "310:314"), "317+318=314"));   // Select, not the L1 that gives it too
    // The virtual pad's L2 is an axis: a combo can pull it, and its switch starts none.
    EXPECT_EQ("L3 + R3=L2", added(cube(true), "317+318=312"));
    EXPECT_EQ("", added(cube(true), "312+318=314"));

    // Linux: thimsy-padd's device, whose rules use the same codes; only player 1 has combos.
    DeviceId padd;
    padd.vendor = 0x5448;
    padd.product = 0x0001;
    padd.name = "Thimsy Gamepad";
    GamepadState gp;
    gp.axisHotkeys = true;
    env.dev = padd;
    EXPECT_EQ("L3 + R3=Select", added(padModelFor(padd, {}, gp), "317+318=314"));
    EXPECT_EQ("L3 + Bottom=Top", added(padModelFor(padd, {}, gp), "317+304=308"));
    props["persist.gammaos.gamepad.remap_btn"] = "310:318,318:310";
    EXPECT_EQ("L3 + L1=Select", added(padModelFor(padd, {}, gp), "317+318=314"));
    props.erase("persist.gammaos.gamepad.remap_btn");
    gp.swap = true;
    EXPECT_EQ("L3 + Right=Left", added(padModelFor(padd, {}, gp), "317+304=308"));
    env.dev.name = "Thimsy Player 2";
    EXPECT_EQ("", added(padModelFor(env.dev, {}, gp), "317+318=314"));
}

// L1 + R1 + Start + Select: a row where the profile's "menu" action is a key, named for the emulator, whatever
// the hotkey combo is. None with Universal Hotkeys or Controller Bindings off, or for a program
// with no menu; RetroArch's own setting has its row from its reader, not from here.
TEST(ButtonMapHotkeys, TheMenuRowFollowsTheProfile) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    const std::string fn = devkeys::builtin().functionPrompt();
    auto keysOf = [&](const std::map<std::string, std::string>& actions, const PadModel& pad, const std::string& name) {
        std::string keys;
        for (const auto& r : chordRows(actions, env, pad, fn, false, name))
            if (r.action.size() > 5 && r.action.substr(r.action.size() - 5) == " Menu" && r.action != "Quick Menu") keys += r.keys + "=" + r.action;
        return keys;
    };
    const std::string four = "L1 + R1 + Start + Select=";
    for (const char* driver : {"key", "key_toggle", "key_hold", "key_sequence"})
        EXPECT_EQ(four + "Dolphin Menu", keysOf({{"menu", driver}}, cube(), "Dolphin")) << driver;
    EXPECT_EQ("", keysOf({{"menu", "retroarch_cmd"}}, cube(), "RetroArch"));
    EXPECT_EQ("", keysOf({{"menu", "none"}}, cube(), "Dolphin"));
    EXPECT_EQ("", keysOf({{"quit", "exit"}}, cube(), "Other apps"));
    const std::map<std::string, std::string> acts = {{"save_state", "key"}, {"menu", "key"}};
    EXPECT_EQ(four + "YabaSanshiro 2 Menu", keysOf(acts, cube(true, true), "YabaSanshiro 2"));   // ABXY Swap on
    for (const char* combo : {"BUTTON_THUMBL+BUTTON_THUMBR", "NONE"}) {
        props["persist.gammaos.hotkeys.combo"] = combo;
        EXPECT_EQ(four + "Dolphin Menu", keysOf(acts, cube(), "Dolphin")) << combo;
    }
    for (const char* off : {"persist.gammaos.hotkeys.enable", "sys.gammaos.bindings.enabled"}) {
        props.clear();
        props[off] = "0";
        EXPECT_EQ("", keysOf(acts, cube(), "Dolphin")) << off;
    }
}

TEST(ButtonMapHotkeys, ChordRowsFollowTheProfileAndProperties) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    const auto ra = profileActions(slurp(nanotest::fixture("buttonmap/profiles/retroarch.json")));
    EXPECT_EQ("key", ra.at("save_state"));
    const std::string fn = devkeys::builtin().functionPrompt();   // the RG Cube's
    EXPECT_EQ("Anbernic", fn);
    auto rows = chordRows(ra, env, cube(), fn);
    auto has = [&](const std::string& keys, const std::string& action) {
        for (const auto& r : rows) if (r.keys == keys && r.action == action) return true;
        return false;
    };
    EXPECT_TRUE(has("Anbernic + R1", "Save state"));
    EXPECT_TRUE(has("Anbernic + L2", "Rewind"));
    EXPECT_TRUE(has("Hold Anbernic for 3 s", "Quit game"));
    EXPECT_TRUE(has("Anbernic + B", "Button map"));   // the bottom button, printed B
    EXPECT_TRUE(has("Anbernic", "Quick Menu"));
    // gammapad's virtual pad, triggers as axes only (xboxpad52): the trigger rows stay.
    rows = chordRows(ra, env, cube(true), fn);
    EXPECT_TRUE(has("Anbernic + L2", "Rewind"));
    EXPECT_TRUE(has("Anbernic + R2", "Fast forward"));
    props["persist.gammaos.hotkeys.buttonmap"] = "BUTTON_R2";
    props["persist.gammaos.hotkeys.fastforward"] = "BUTTON_L1";
    rows = chordRows(ra, env, cube(true), fn);
    EXPECT_TRUE(has("Anbernic + R2", "Button map"));
    EXPECT_TRUE(has("Anbernic + L1", "Fast forward"));
    props.clear();
    props["persist.gammaos.hotkeys.save"] = "BUTTON_A";
    props["persist.gammaos.hotkeys.buttonmap"] = "FACE_EAST";
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_TRUE(has("Anbernic + B", "Save state"));
    EXPECT_TRUE(has("Anbernic + A", "Button map"));
    // M64Plus FZ: every action but quit is "none".
    rows = chordRows(profileActions(slurp(nanotest::fixture("buttonmap/profiles/mupen64plus-fz.json"))), env, cube(), fn);
    EXPECT_FALSE(has("Anbernic + R1", "Save state"));
    EXPECT_TRUE(has("Hold Anbernic for 3 s", "Quit game"));
    props["persist.gammaos.hotkeys.enable"] = "0";
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_FALSE(has("Anbernic + L1", "Load state"));
    EXPECT_TRUE(has("Anbernic + A", "Button map"));   // not a hotkey: works with hotkeys off
    // The hotkey combo's row follows Hotkey Combo, named from the pad in hand. None while it is Off, or
    // while Controller Bindings is off (the combo does nothing then).
    const std::string inPlace = "Works in place of the function button for these";
    props.clear();
    props["persist.gammaos.hotkeys.combo"] = "BUTTON_START+BUTTON_SELECT";
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_TRUE(has("Start + Select", inPlace));
    EXPECT_FALSE(has("L3 + R3", inPlace));
    props["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBL+BUTTON_THUMBR";
    // A controller without L3 or R3 has Start + Select, and so has a handheld without them.
    PadModel noSticks = cube();
    noSticks.present[(int)Phys::R3] = false;
    rows = chordRows(ra, env, noSticks, fn);
    EXPECT_TRUE(has("Start + Select", inPlace));
    env.stickClicks = false;
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_TRUE(has("Start + Select", inPlace));
    env.stickClicks = true;
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_TRUE(has("L3 + R3", inPlace));
    EXPECT_FALSE(has("Start + Select", inPlace));
    props["sys.gammaos.bindings.enabled"] = "0";
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_FALSE(has("L3 + R3", inPlace));
    props.erase("sys.gammaos.bindings.enabled");
    props["persist.gammaos.hotkeys.combo"] = "NONE";
    rows = chordRows(ra, env, cube(), fn);
    for (const auto& r : rows) EXPECT_NE(inPlace, r.action) << r.keys;
    props.clear();
    // Nothing chosen: no row, for a controller without L3 or R3 either.
    for (const PadModel& pad : {cube(), noSticks}) {
        rows = chordRows(ra, env, pad, fn);
        for (const auto& r : rows) EXPECT_NE(inPlace, r.action) << r.keys;
    }
    props["persist.gammaos.hotkeys.startselect"] = "1";   // the switch from before build 43, turned on
    rows = chordRows(ra, env, cube(), fn);
    EXPECT_TRUE(has("Start + Select", inPlace));
    // Where Back doubles as the function button, the chords are made with Back.
    const devkeys::Map back = devkeys::resolve(
            R"({"default": {"function": [], "back": [{"label": "Back", "linux": 158, "android": "BACK"}], "fallback": "back"}})",
            [](const std::string&) { return std::string(); });
    props.clear();
    rows = chordRows(ra, env, cube(), back.functionPrompt());
    EXPECT_TRUE(has("Back + R1", "Save state"));
    EXPECT_TRUE(has("Hold Back for 3 s", "Quit game"));
    EXPECT_TRUE(has("Back + B", "Button map"));
    EXPECT_TRUE(has("Back", "Quick Menu"));   // a caller whose Back tap opens its own menu
    // Over an app and in Nano's menus a tap is still Back; held 1 to 3 s it opens the Quick Menu.
    rows = chordRows(ra, env, cube(), back.functionPrompt(), back.sharedBack);
    EXPECT_TRUE(has("Hold Back for 1 s", "Quick Menu"));
    EXPECT_FALSE(has("Back", "Quick Menu"));
    EXPECT_TRUE(has("Back + R1", "Save state"));
    EXPECT_TRUE(has("Hold Back for 3 s", "Quit game"));
}

TEST(ButtonMapStrings, ListedOnceAndNonEmpty) {
    std::set<std::string> seen;
    for (const char* s : uiStrings()) {
        EXPECT_TRUE(s && *s);
        EXPECT_TRUE(seen.insert(s).second) << s;
    }
    EXPECT_TRUE(seen.count(browserHint(BrowserState::kNeedsControllerEnable)));
    EXPECT_TRUE(seen.count(browserHint(BrowserState::kBindingsOff)));
    for (const auto& r : catalog().browser) {
        EXPECT_FALSE(r.action.empty() && r.noBookmarks.empty()) << r.control;
        if (!r.action.empty()) EXPECT_TRUE(seen.count(r.action)) << r.action;
        if (!r.noBookmarks.empty()) EXPECT_TRUE(seen.count(r.noBookmarks)) << r.noBookmarks;
    }
}

// The arcade panels (arcade_controls_plan.md §7.4, phase 4): each drawing has the anchors the
// reader puts a game's controls on, and the anchor ids the reader's anchorLike knows.
TEST(ButtonMapCatalog, ArcadePanelsHaveTheirAnchors) {
    const Catalog& c = catalog();
    const std::map<std::string, std::vector<std::string>> kPanels = {
        {"arcade1", {"stick-l", "dpad-up", "btn-1", "btn-coin", "btn-start"}},
        {"arcade2", {"stick-l", "btn-1", "btn-2", "btn-coin", "btn-start"}},
        {"arcade3", {"stick-l", "btn-1", "btn-2", "btn-3", "btn-coin", "btn-start"}},
        {"arcade4", {"stick-l", "btn-1", "btn-2", "btn-3", "btn-4", "btn-coin", "btn-start"}},
        {"twinstick", {"stick-l", "stick-r", "dpad-left", "btn-1", "btn-2", "btn-coin", "btn-start"}},
        {"dial", {"dial", "btn-1", "btn-2", "btn-coin", "btn-start"}},
        {"trackball", {"trackball", "btn-1", "btn-2", "btn-3", "btn-coin", "btn-start"}},
        {"lightgun", {"gun", "btn-1", "btn-2", "btn-coin", "btn-start"}},
        {"driving", {"wheel", "pedal-gas", "pedal-brake", "btn-gear", "btn-coin", "btn-start"}},
        {"flight", {"stick-l", "throttle", "btn-1", "btn-2", "btn-3", "btn-4", "btn-coin", "btn-start"}},
    };
    for (const auto& p : kPanels) {
        const Drawing* d = c.drawing(p.first);
        ASSERT_NE(nullptr, d) << p.first;
        EXPECT_EQ("svg/" + p.first + ".svg", d->file);
        for (const auto& a : p.second) EXPECT_NE(nullptr, d->find(a)) << p.first << " " << a;
        // The anchors' shapes are in the SVG under the same ids (the panel lights them).
        const std::string svg = slurp(nanoDir() + "/ps3xmb/controllers/" + d->file);
        for (const auto& a : d->anchors)
            if (a.kind != "dpad-dir") EXPECT_NE(std::string::npos, svg.find("id=\"" + a.id + "\"")) << p.first << " " << a.id;
        // Every name the panel shows is translated, "Stick Up" too.
        for (const auto& a : d->anchors)
            if (a.name.size() > 1)
                EXPECT_NE(a.name, translate(a.name, [](const char*) -> const char* { return "x"; }))
                    << p.first << " " << a.name;
    }
}

// The players' note counts pads as RetroArch sees them: gammapad's merged virtual pad is one.
TEST(ButtonMapPad, PlayersFromThePads) {
    DeviceId cube, xbox, virt;
    cube.vendor = 0x484b;
    xbox.vendor = 0x045e;
    xbox.product = 0x02ea;
    virt.vendor = 0x045e;
    virt.product = 0x0b13;
    GamepadState gp;
    EXPECT_EQ(0, playersFrom({}, gp));
    EXPECT_EQ(1, playersFrom({cube}, gp));
    EXPECT_EQ(2, playersFrom({cube, xbox}, gp));
    gp.running = true;
    EXPECT_EQ(1, playersFrom({cube, xbox, virt}, gp));   // Merge Controllers on (the default)
    gp.merge = false;
    EXPECT_EQ(2, playersFrom({cube, xbox, virt}, gp));
}

// A key with two slots is translated with both arguments, in the translation's own order.
TEST(ButtonMapStrings, TwoSlotKeys) {
    const Translator tr = [](const char* k) -> const char* {
        if (!strcmp(k, "Insert a coin with %s, then press %s")) return "Münze mit %s, dann %s";
        if (!strcmp(k, "Start")) return "START";
        return nullptr;
    };
    EXPECT_EQ("Münze mit Select, dann START", translate("Insert a coin with Select, then press Start", tr));
    EXPECT_EQ("Core remap: x.rmp", translate("Core remap: x.rmp", nullptr));
}

// Linux: thimsy-padd stands in front of every pad with no gammapad running (axisHotkeys), and its hotkeys
// go by the position games see, after ABXY Swap, while the Button Map and Disc Swap buttons go by the
// position itself. A setting names the button that does it, so no hotkey looks taken when it is not.
TEST(ButtonMapSetting, HotkeysFollowTheSwapOnLinux) {
    DeviceId d;
    d.vendor = 0x5448;
    d.product = 1;
    GamepadState gp;
    gp.axisHotkeys = true;
    const PadModel plain = padModel(standardPadSpec(d), gp);
    gp.swap = true;
    const PadModel swapped = padModel(standardPadSpec(d), gp);
    EXPECT_EQ(Phys::South, settingButton("BUTTON_A", plain));
    EXPECT_EQ(Phys::East, settingButton("BUTTON_A", swapped));
    EXPECT_EQ(Phys::South, settingButton("BUTTON_B", swapped));
    EXPECT_EQ(Phys::North, settingButton("BUTTON_X", swapped));
    EXPECT_EQ(Phys::West, settingButton("BUTTON_Y", swapped));
    EXPECT_EQ(Phys::R1, settingButton("BUTTON_R1", swapped));
    EXPECT_EQ(Phys::South, settingButton("FACE_SOUTH", swapped));
    // Nano's own codes stay as they were.
    for (Phys p : {Phys::South, Phys::East, Phys::North, Phys::West})
        EXPECT_EQ(plain.input(p, Input::kEvKey), swapped.input(p, Input::kEvKey)) << physId(p);
    std::string log;
    EXPECT_EQ("FACE_EAST", migrateButtonMap("FACE_SOUTH", {"BUTTON_A"}, plain, &log));
    EXPECT_EQ("FACE_SOUTH", migrateButtonMap("FACE_SOUTH", {"BUTTON_A"}, swapped, &log));
    EXPECT_EQ("", log);
    EXPECT_EQ("FACE_SOUTH", migrateButtonMap("FACE_EAST", {"BUTTON_A"}, swapped, &log));
    std::map<std::string, std::string> props = {{"persist.gammaos.hotkeys.save", "BUTTON_A"}};
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    const std::map<std::string, std::string> acts = {{"save_state", "retroarch"}, {"disc_next", "key_sequence"}};
    std::map<std::string, std::string> keys;
    for (const auto& r : chordRows(acts, env, swapped, "Home")) keys[r.action] = r.keys;
    EXPECT_EQ("Home + Right", keys["Save state"]);
    EXPECT_EQ("Home + Left", keys["Next disc"]);
}

// Linux's emulators read what padd sends: ABXY Swap, then Button Remap (in gammapad's codes: 307 is the
// left button). The rows name the button in hand that does it. PPSSPP's built-in controls, by position.
TEST(ButtonMapSetting, RowsFollowTheSwapAndRemapOnLinux) {
    nanotest::TempDir t("bmaplinuxswap");
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.root = t.path();
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    env.paths.plainPaths = true;
    env.paths.sdlPads = true;
    env.paths.ppssppMemstick = "/storage/.config/ppsspp";
    Context ctx;
    ctx.kind = Context::kGame;
    ctx.emulator = "ppsspp";
    ctx.systemId = "psp";
    DeviceId d;
    d.vendor = 0x5448;
    d.product = 1;
    auto phys = [&](bool swap, const std::string& remap) {
        props["persist.gammaos.gamepad.remap_btn"] = remap;
        GamepadState gp;
        gp.axisHotkeys = true;
        gp.swap = swap;
        gp.remap = remap;
        std::map<std::string, std::vector<Phys>> m;
        for (const Row& row : build(env, ctx, padModel(standardPadSpec(d), gp), catalog()).rows)
            m[row.consoleId] = row.phys;
        return m;
    };
    using P = std::vector<Phys>;
    auto m = phys(false, "");
    EXPECT_TRUE(m["btn-cross"] == P{Phys::South});
    EXPECT_TRUE(m["btn-square"] == P{Phys::West});
    m = phys(true, "");
    EXPECT_TRUE(m["btn-cross"] == P{Phys::East});
    EXPECT_TRUE(m["btn-circle"] == P{Phys::South});
    EXPECT_TRUE(m["btn-square"] == P{Phys::North});
    EXPECT_TRUE(m["btn-triangle"] == P{Phys::West});
    EXPECT_TRUE(m["btn-l"] == P{Phys::L1});
    m = phys(false, "307:304");   // the left button is the bottom one too
    P cross = m["btn-cross"];
    std::sort(cross.begin(), cross.end());
    P want = {Phys::South, Phys::West};
    std::sort(want.begin(), want.end());
    EXPECT_TRUE(cross == want);
    EXPECT_TRUE(m["btn-square"].empty());
    EXPECT_TRUE(m["btn-triangle"] == P{Phys::North});
    m = phys(true, "310:311,311:310");
    EXPECT_TRUE(m["btn-l"] == P{Phys::R1});
    EXPECT_TRUE(m["btn-cross"] == P{Phys::East});
}

// The RG ARC on Linux: thimsy-padd gives its own A, B, X and Y by their print to every program but RetroArch
// (CU-ARCD-LABELS-1), so the map names those buttons. A controller in hand, and any other handheld, go by position.
TEST(ButtonMapSetting, TheArcsButtonsAreAsPrintedOutsideRetroArch) {
    nanotest::TempDir t("bmaparcprint");
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.root = t.path();
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    env.paths.plainPaths = true;
    env.paths.sdlPads = true;
    env.paths.browserPadAlways = true;
    env.paths.ppssppMemstick = "/storage/.config/ppsspp";
    env.paths.facesByPrint = true;
    Context psp, web, retro;
    psp.kind = retro.kind = Context::kGame;
    psp.emulator = "ppsspp";
    psp.systemId = "psp";
    web.kind = Context::kBrowser;
    web.browserPkg = "emu:cog";
    retro.emulator = "retroarch";
    const auto printed = [](int evdev) -> std::string {
        return evdev == 304 ? "B" : evdev == 305 ? "A" : evdev == 307 ? "X" : evdev == 308 ? "Y" : "";
    };
    nanoslots::Slots slots;
    slots.ok = true;
    nanoslots::Member own, xbox;
    own.id = 0; own.player = 1; own.builtin = true;
    xbox.id = 7; xbox.player = 1;
    xbox.vid = 0x045e; xbox.pid = 0x0b13; xbox.name = "Xbox Wireless Controller";
    slots.members = {own, xbox};
    // The pad in hand: 1 the ARC's own, 2 the controller.
    const auto pad = [&](int tag, const Context& ctx) {
        GamepadState gp = gamepadStateFrom(env.prop);
        gp.axisHotkeys = true;
        PadModel m = padModelForPadd(paddPlayerOne(), slots, {}, gp, slotMemberByTag(slots, 1, tag), printed);
        m.givenByPrint = givenByPrint(env.paths, ctx, m);
        return m;
    };
    const auto keys = [&](int tag, const Context& ctx) {
        const PadModel m = pad(tag, ctx);
        std::map<std::string, std::string> out;
        for (const Row& row : build(env, ctx, m, catalog()).rows)
            out.emplace(row.consoleId.empty() ? row.consoleName : row.consoleId, rowKeys(row, m));   // X before Select + X
        return out;
    };
    for (const int tag : {1, 2}) {   // the same letters on both pads
        auto m = keys(tag, psp);
        EXPECT_EQ("A", m["btn-cross"]) << tag;
        EXPECT_EQ("B", m["btn-circle"]) << tag;
        EXPECT_EQ("X", m["btn-square"]) << tag;
        EXPECT_EQ("Y", m["btn-triangle"]) << tag;
        m = keys(tag, web);
        EXPECT_EQ("A", m["Enter"]) << tag;
        EXPECT_EQ("B", m["Back"]) << tag;
        EXPECT_EQ("X", m["Refresh"]) << tag;
    }
    // Joey64 reads the top button as X by itself, and padd leaves X and Y to it (padd's xyCrossed): N64 B, its X.
    Context n64 = psp;
    n64.emulator = "joey64";
    n64.systemId = "n64";
    EXPECT_EQ("A", keys(1, n64)["btn-a"]);
    EXPECT_EQ("X", keys(1, n64)["btn-b"]);
    EXPECT_TRUE(pad(1, psp).givenByPrint);
    EXPECT_FALSE(pad(2, psp).givenByPrint);
    EXPECT_FALSE(pad(1, retro).givenByPrint);
    // ABXY Swap turns the ARC's round.
    props["persist.gammaos.gamepad.abxy_swap"] = "1";
    EXPECT_EQ("B", keys(1, psp)["btn-cross"]);
    EXPECT_EQ("Y", keys(1, psp)["btn-square"]);
    EXPECT_EQ("B", keys(1, web)["Enter"]);
    props.clear();
    // Button Remap is for the button the game gets: "A (South)", printed A, is L1 too.
    props["persist.gammaos.gamepad.remap_btn"] = "304:310";
    EXPECT_EQ("A / L1", keys(1, psp)["btn-l"]);
    props.clear();
    // Button Combo Map: its bottom and right buttons, and what they give, by the same names.
    props["persist.gammaos.gamepad.combo_map"] = "304+305=307";
    std::map<std::string, std::string> combos;
    const PadModel arc = pad(1, psp);
    for (const auto& r : chordRows({}, env, arc, "F")) combos[r.keys] = r.action;
    EXPECT_EQ("X", combos["A + B"]);
    props.clear();
    // Another handheld, or Android.
    env.paths.facesByPrint = false;
    EXPECT_EQ("B", keys(1, psp)["btn-cross"]);
    EXPECT_EQ("A", keys(2, psp)["btn-cross"]);
}

// Button Remap is read as gammapad and padd read it: hex as well as decimal, the last rule for a button.
TEST(ButtonMapPad, RemapReadsHexAndTheLastRule) {
    const PadModel dec = cube(true, false, "310:311"), hex = cube(true, false, "0x136:0x137");
    const PadModel last = cube(true, false, "310:304,310:311");
    EXPECT_EQ(103, dec.input(Phys::L1, Input::kKey).code);
    EXPECT_EQ(103, hex.input(Phys::L1, Input::kKey).code);
    EXPECT_EQ(103, last.input(Phys::L1, Input::kKey).code);
}

// A browser opened after a PortMaster port: the launch record is still the port's, the map is the browser's.
TEST(ButtonMapContext, ABrowserAfterAPortIsTheBrowser) {
    ContextInputs in = over("emu:cog");
    in.defaultBrowserPkgs = "emu:cog";
    in.portsSystem = "ports";
    in.launchSystem = "ports";
    in.launchGame = "/storage/roms/ports/Game.sh";
    EXPECT_EQ(Context::kBrowser, resolveContext(in, catalog()).kind);
    in.fgPkg = "emu:game";
    const Context c = resolveContext(in, catalog());
    EXPECT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("portmaster", c.emulator);
}

// The Quick Menu's Button Map row over the platform's own browser (Linux's Cog); the user's list wins.
TEST(ButtonMapContext, QuickMenuRowOverThePlatformsBrowser) {
    EXPECT_TRUE(quickMenuMapRow(false, "emu:cog", profiles(), "", "emu:cog"));
    EXPECT_FALSE(quickMenuMapRow(false, "emu:cog", profiles(), ""));
    EXPECT_FALSE(quickMenuMapRow(false, "emu:cog", profiles(), "com.brave.browser", "emu:cog"));
}

// Nano's view of gammapad's settings, from the properties as they are stored.
TEST(ButtonMapPad, GamepadStateFromTheProperties) {
    std::map<std::string, std::string> props;
    auto prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    GamepadState g = gamepadStateFrom(prop);
    EXPECT_FALSE(g.running);
    EXPECT_FALSE(g.swap);
    EXPECT_FALSE(g.axisHotkeys);   // the caller's, from the platform
    EXPECT_EQ("", g.remap);
    props["init.svc.gammapad"] = "stopped";
    EXPECT_FALSE(gamepadStateFrom(prop).running);
    props["init.svc.gammapad"] = "running";
    props["persist.gammaos.gamepad.abxy_swap"] = "1";
    props["persist.gammaos.gamepad.remap_btn"] = "304:305";
    g = gamepadStateFrom(prop);
    EXPECT_TRUE(g.running);
    EXPECT_TRUE(g.swap);
    EXPECT_EQ("304:305", g.remap);
    props["persist.gammaos.gamepad.abxy_swap"] = "0";
    EXPECT_FALSE(gamepadStateFrom(prop).swap);
}

// The hotkeys section's fixed rows: Start opens Applications, Select switches the shader.
TEST(ButtonMapHotkeys, TheFixedRowsNameTheirButtons) {
    ReaderEnv env;
    std::map<std::string, std::string> keys;
    for (const auto& r : chordRows({}, env, cube(true), "Fn")) keys[r.action] = r.keys;
    EXPECT_EQ("Fn", keys["Quick Menu"]);
    EXPECT_EQ("Fn + Start", keys["Applications"]);
    EXPECT_EQ("Fn + Select", keys["Shader on/off"]);
    EXPECT_EQ("Fn + Volume", keys["Brightness"]);
    EXPECT_EQ("Fn + B", keys["Button map"]);
}

// ---- the pad settings that make one control give another (NanoPadTransform.h) ----

namespace {

struct PspMap {
    std::map<std::string, std::vector<Phys>> phys;   // by the PSP's control
    std::map<std::string, std::string> hotkeys;      // by action
    std::vector<std::string> notes;
};

// PPSSPP's built-in controls on a pad behind gammapad (Android) or thimsy-padd (Linux), with the settings
// RULES (their keys without "persist.gammaos.gamepad.").
PspMap pspWith(bool padd, const PadSpec& spec, const std::map<std::string, std::string>& rules,
               dpadaxis::Mode axis = dpadaxis::Mode::Dpad, dpadaxis::Faces faces = dpadaxis::Faces::Diamond) {
    nanotest::TempDir t("bmappadrules");
    const std::string prefix = "persist.gammaos.gamepad.";
    ReaderEnv env;
    env.root = t.path();
    env.prop = [&](const std::string& k) {
        const auto it = k.compare(0, prefix.size(), prefix) == 0 ? rules.find(k.substr(prefix.size())) : rules.end();
        return it == rules.end() ? std::string() : it->second;
    };
    GamepadState gp;
    if (padd) {
        gp.axisHotkeys = true;
        env.paths.plainPaths = true;
        env.paths.sdlPads = true;
        env.paths.ppssppMemstick = "/storage/.config/ppsspp";
    } else {
        gp.running = true;
    }
    Context ctx;
    ctx.kind = Context::kGame;
    ctx.emulator = "ppsspp";
    ctx.systemId = "psp";
    PspMap out;
    PadModel pad = padModel(spec, gp);
    pad.sticks = {false, false};
    pad.dpadAxis = axis;
    pad.faces = faces;
    const MapResult r = build(env, ctx, pad, catalog());
    out.notes = r.headerNotes;
    for (const Row& row : r.rows) out.phys[row.consoleId] = row.phys;
    for (const HotkeyRow& h : r.hotkeys) out.hotkeys[h.action] = h.keys;
    return out;
}

PadSpec specBehind(bool padd) {
    DeviceId d;
    d.vendor = 0x5448;
    d.product = 1;
    return padd ? standardPadSpec(d) : cubeSpec();
}

const std::vector<Phys> kDpadPhys = {Phys::DUp, Phys::DDown, Phys::DLeft, Phys::DRight};
const std::vector<Phys> kLeftPhys = {Phys::LUp, Phys::LDown, Phys::LLeft, Phys::LRight};
const std::vector<Phys> kRightPhys = {Phys::RUp, Phys::RDown, Phys::RLeft, Phys::RRight};

}  // namespace

TEST(ButtonMapPadRules, DpadAndLeftStick) {
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PspMap m = pspWith(padd, specBehind(padd), {});
        EXPECT_TRUE(m.phys["dpad"] == kDpadPhys);
        EXPECT_TRUE(m.phys["stick-l"] == kLeftPhys);
        // DPAD/Analog Swap: each drives the other.
        m = pspWith(padd, specBehind(padd), {{"analog_to_dpad", "1"}, {"dpad_to_analog", "1"}});
        EXPECT_TRUE(m.phys["dpad"] == kLeftPhys);
        EXPECT_TRUE(m.phys["stick-l"] == kDpadPhys);
        // Analog to D-Pad: both are the d-pad, nothing is the stick.
        m = pspWith(padd, specBehind(padd), {{"analog_to_dpad", "1"}});
        std::vector<Phys> both = kDpadPhys;
        both.insert(both.end(), kLeftPhys.begin(), kLeftPhys.end());
        EXPECT_TRUE(m.phys["dpad"] == both);
        EXPECT_EQ(1u, m.phys.count("stick-l:up"));
        EXPECT_TRUE(m.phys["stick-l:up"].empty());
    }
}

// A handheld with no stick, whose d-pad moves the virtual pad's left stick.
TEST(ButtonMapPadRules, DpadToAnalogWithoutAStick) {
    PadSpec s = cubeSpec();
    s.axes.erase(std::remove_if(s.axes.begin(), s.axes.end(),
                                [](const PadSpec::Axis& a) { return a.neg == Phys::LLeft || a.neg == Phys::LUp; }),
                 s.axes.end());
    PspMap m = pspWith(false, s, {{"dpad_to_analog", "1"}});
    EXPECT_TRUE(m.phys["stick-l"] == kDpadPhys);
    EXPECT_EQ(1u, m.phys.count("dpad-up"));
    EXPECT_TRUE(m.phys["dpad-up"].empty());
}

// D-pad Acts As (CU-DPAD-AXIS): the map shows what the d-pad and, with Both, the face buttons are to the game,
// and says so in its line.
TEST(ButtonMapPadRules, DpadDirection) {
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PadSpec s = specBehind(padd);
        s.axes.erase(std::remove_if(s.axes.begin(), s.axes.end(),
                                    [](const PadSpec::Axis& a) { return physIsLStick(a.pos) || physIsRStick(a.pos); }),
                     s.axes.end());
        EXPECT_TRUE(pspWith(padd, s, {}).notes.empty());
        PspMap m = pspWith(padd, s, {}, dpadaxis::Mode::Left);
        EXPECT_TRUE(m.phys["stick-l"] == kDpadPhys);
        EXPECT_TRUE(m.phys["dpad-up"].empty());
        EXPECT_FALSE(m.phys["btn-cross"].empty());
        ASSERT_EQ(1u, m.notes.size());
        EXPECT_EQ("D-pad: Left Stick", m.notes[0]);
        m = pspWith(padd, s, {}, dpadaxis::Mode::Both);
        EXPECT_TRUE(m.phys["stick-l"] == kDpadPhys);
        EXPECT_TRUE(m.phys["btn-cross"].empty());
        EXPECT_TRUE(m.phys["btn-triangle"].empty());
        m = pspWith(padd, s, {}, dpadaxis::Mode::Right);
        EXPECT_TRUE(m.phys["dpad-up"].empty());
        EXPECT_FALSE(m.phys["btn-cross"].empty());
    }
}

// With Both, which button pushes the right stick to the right: the one that lies there, on the ARC the printed B
// (BTN_SOUTH). Seen through an Axis to Button rule on that half of the axis.
TEST(ButtonMapPadRules, TheFaceButtonThatIsRight) {
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PadSpec s = specBehind(padd);
        s.axes.erase(std::remove_if(s.axes.begin(), s.axes.end(),
                                    [](const PadSpec::Axis& a) { return physIsLStick(a.pos) || physIsRStick(a.pos); }),
                     s.axes.end());
        const std::map<std::string, std::string> rule = {{"axis_btn", "3:311:50:40:h"}};
        const std::vector<Phys> diamond = {Phys::East, Phys::R1}, arc = {Phys::South, Phys::R1};
        EXPECT_TRUE(pspWith(padd, s, rule, dpadaxis::Mode::Both).phys["btn-r"] == diamond);
        EXPECT_TRUE(pspWith(padd, s, rule, dpadaxis::Mode::Both, dpadaxis::Faces::Saturn).phys["btn-r"] == arc);
    }
}

// Its hotkeys: the directions the device has, none with both sticks.
TEST(ButtonMapHotkeys, DpadDirectionsOnADeviceThatLacksAStick) {
    ReaderEnv env;
    const auto find = [&](const PadModel& pad) {
        std::map<std::string, std::string> keys;
        for (const auto& r : chordRows({}, env, pad, "F")) keys[r.action] = r.keys;
        return keys;
    };
    PadModel pad = cube(true);
    EXPECT_EQ(0u, find(pad).count("D-pad: Left Stick"));
    pad.sticks = {false, false};
    EXPECT_EQ("F + " + pad.labelOf(Phys::DLeft), find(pad)["D-pad: Left Stick"]);
    EXPECT_EQ("F + " + pad.labelOf(Phys::DRight), find(pad)["D-pad: Right Stick"]);
    EXPECT_EQ("F + " + pad.labelOf(Phys::DUp), find(pad)["D-pad: Left Stick, Buttons: Right Stick"]);
    EXPECT_EQ("F + " + pad.labelOf(Phys::DDown), find(pad)["D-pad: Normal"]);
    pad.sticks = {true, false};
    EXPECT_EQ(0u, find(pad).count("D-pad: Left Stick"));
    EXPECT_EQ(1u, find(pad).count("D-pad: Right Stick"));
}

// The left trigger presses R1. gammapad's rules name its virtual pad's axes (10 the left trigger, 2 the
// right stick), padd's Thimsy Gamepad's (2 the left trigger).
TEST(ButtonMapPadRules, AxisToButton) {
    const std::vector<Phys> withTrigger = {Phys::R1, Phys::L2}, withStick = {Phys::R1, Phys::RRight};
    EXPECT_EQ("L2", pspWith(false, specBehind(false), {}).hotkeys["Pause menu"]);
    PspMap m = pspWith(false, specBehind(false), {{"axis_btn", "10:311:50:40:h"}});
    EXPECT_TRUE(m.phys["btn-r"] == withTrigger);
    EXPECT_EQ(0u, m.hotkeys.count("Pause menu"));   // the trigger's own pull is kept from games
    m = pspWith(false, specBehind(false), {{"axis_btn", "10:311:50:40:b"}});
    EXPECT_TRUE(m.phys["btn-r"] == withTrigger);
    EXPECT_EQ("L2", m.hotkeys["Pause menu"]);
    for (const char* rule : {"2:311:50:40:h", "3:311:50:40:h"}) {   // Z (R-Stick X / LT), Right Stick X
        SCOPED_TRACE(rule);
        m = pspWith(false, specBehind(false), {{"axis_btn", rule}});
        EXPECT_TRUE(m.phys["btn-r"] == withStick);
    }
    // Both on one axis: gammapad takes the one with the axis's own code.
    m = pspWith(false, specBehind(false), {{"axis_btn", "3:310:50:40:h,2:311:50:40:h"}});
    EXPECT_TRUE(m.phys["btn-r"] == withStick);
    EXPECT_TRUE(m.phys["btn-l"] == std::vector<Phys>{Phys::L1});
    // Behind padd the triggers are keys; a rule names one by either name of its axis.
    for (const char* rule : {"2:311:50:40:h", "10:311:50:40:h"}) {
        SCOPED_TRACE(rule);
        m = pspWith(true, specBehind(true), {{"axis_btn", rule}});
        EXPECT_TRUE(m.phys["btn-r"] == withTrigger);
    }
    // The bottom button and the left trigger changed over: the button is L2 now, and the rule leaves it alone.
    m = pspWith(true, specBehind(true), {{"remap_btn", "304:312"}, {"axis_btn", "10:304:80:60:h"}});
    EXPECT_TRUE(m.phys["btn-cross"] == std::vector<Phys>{Phys::L2});
}

// L1 pushes the left stick right; the fourth field keeps the button too.
TEST(ButtonMapPadRules, ButtonToAxis) {
    const std::vector<Phys> l1 = {Phys::L1}, right = {Phys::L1, Phys::LRight};
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PspMap m = pspWith(padd, specBehind(padd), {{"btn_axis", "310:0"}});
        EXPECT_TRUE(m.phys["stick-l:right"] == right);
        EXPECT_TRUE(m.phys["btn-l"].empty());
        m = pspWith(padd, specBehind(padd), {{"btn_axis", "310:0:32767:1"}});
        EXPECT_TRUE(m.phys["stick-l:right"] == right);
        EXPECT_TRUE(m.phys["btn-l"] == l1);
    }
    // Right Stick X, which a PSP has not: L1 pushes it. Behind padd the push presses R1; gammapad's Axis to
    // Button reads the stick only.
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PspMap m = pspWith(padd, specBehind(padd), {{"btn_axis", "310:3"}, {"axis_btn", "3:311:50:40:h"}});
        EXPECT_TRUE(m.phys["btn-l"].empty());
        std::vector<Phys> r1 = {Phys::R1, Phys::RRight};
        if (padd) r1.insert(r1.begin(), Phys::L1);
        EXPECT_TRUE(m.phys["btn-r"] == r1);
    }
    // gammapad: L1 and the left stick's push to the right change places.
    PspMap m = pspWith(false, specBehind(false), {{"btn_axis", "310:0"}, {"axis_btn", "0:310:50:40:h"}});
    EXPECT_TRUE(m.phys["stick-l:right"] == l1);
    EXPECT_TRUE(m.phys["btn-l"] == std::vector<Phys>{Phys::LRight});
}

TEST(ButtonMapPadRules, AxisRemapSwapsTheSticks) {
    EXPECT_TRUE(pspWith(false, specBehind(false), {{"remap_axis", "0:2,1:5,2:0,5:1"}}).phys["stick-l"] == kRightPhys);
    EXPECT_TRUE(pspWith(true, specBehind(true), {{"remap_axis", "0:3,1:4,3:0,4:1"}}).phys["stick-l"] == kRightPhys);
    // The menu's Right Stick X and Y are gammapad's ABS_Z and ABS_RZ.
    EXPECT_TRUE(pspWith(false, specBehind(false), {{"remap_axis", "0:3,1:4,3:0,4:1"}}).phys["stick-l"] == kRightPhys);
    // Of two rules on one axis the one with the axis's own code counts.
    EXPECT_TRUE(pspWith(false, specBehind(false), {{"remap_axis", "0:2,1:5,2:0,5:1,3:9,4:10"}}).phys["stick-l"] == kRightPhys);
}

TEST(ButtonMapPadRules, BlacklistedButtonsDoNothing) {
    const std::vector<Phys> east = {Phys::East};
    for (bool padd : {false, true}) {
        SCOPED_TRACE(padd ? "padd" : "gammapad");
        PspMap m = pspWith(padd, specBehind(padd), {{"blacklist_pass", "304,310"}});
        EXPECT_EQ(1u, m.phys.count("btn-cross"));
        EXPECT_TRUE(m.phys["btn-cross"].empty());
        EXPECT_TRUE(m.phys["btn-l"].empty());
        EXPECT_TRUE(m.phys["btn-circle"] == east);
    }
}

// An inverted or scaled stick is still that stick, and a combo leaves its two buttons as they are.
TEST(ButtonMapPadRules, InversionSensitivityAndCombosMoveNothing) {
    const std::vector<Phys> l1 = {Phys::L1};
    PspMap m = pspWith(false, specBehind(false),
                       {{"invert_left", "1"}, {"global_sensitivity", "-3"}, {"combo_map", "310+311=316"}});
    EXPECT_TRUE(m.phys["stick-l"] == kLeftPhys);
    EXPECT_TRUE(m.phys["btn-l"] == l1);
}

// The hotkeys' switches are read as the hotkeys read them: any of property_get_bool's words for off.
TEST(ButtonMapHotkeys, SwitchesTakeEveryWordForOff) {
    std::map<std::string, std::string> props;
    ReaderEnv env;
    env.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    auto shown = [&](const std::string& action) {
        for (const auto& r : chordRows({{"quit", "key_sequence"}}, env, cube(), "Fn"))
            if (r.action == action) return true;
        return false;
    };
    const std::string combo = "Works in place of the function button for these";
    EXPECT_TRUE(shown("Quit game"));   // the function button's, with no combo chosen
    EXPECT_FALSE(shown(combo));
    const std::pair<const std::string, std::string> chosen = {"persist.gammaos.hotkeys.combo", "BUTTON_THUMBL+BUTTON_THUMBR"};
    props = {chosen};
    EXPECT_TRUE(shown(combo));
    for (const char* off : {"0", "n", "no", "off", "false"}) {
        SCOPED_TRACE(off);
        props = {{"persist.gammaos.hotkeys.quithold", off}};
        EXPECT_TRUE(shown("Quit game"));   // the Quit Game Button's setting; the 3 s hold stays
        props = {chosen, {"sys.gammaos.bindings.enabled", off}};
        EXPECT_TRUE(shown("Quit game"));
        EXPECT_FALSE(shown(combo));
        props = {{"persist.gammaos.hotkeys.enable", off}};
        EXPECT_FALSE(shown("Quit game"));   // the Quit hotkey itself is NONE by default
    }
}
