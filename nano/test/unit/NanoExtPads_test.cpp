// External Controllers (NanoExtPads.h, player_slots_plan.md section 10) on
// the host: rows and their order, composed descriptions, the picker,
// Left/Right settling, row lights, the Vibrate prompt and answers, the
// slots-file list and the still-screen frame-tick rule (T-N23..T-N33,
// T-N37..T-N39 in section 20.4; the menu/input/render halves are device
// checks). A gammaos_nano_unit_tests test (test/unit/*_test.cpp glob):
// GoogleTest provides main. The repo's test_padmerge56.py also builds it on
// the host with the nano_gtest stand-in.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoExtPads.h"

using namespace android::extpads;

namespace {

Pad pad(int id, const char* name, int player, bool manual = false,
        bool canVibrate = true, int order = 0) {
    Pad p;
    p.id = id;
    p.name = name;
    p.player = player;
    p.manual = manual;
    p.canVibrate = canVibrate;
    p.order = order;
    return p;
}
Pad builtIn(int id = 1) {
    Pad p = pad(id, "retrogame_joypad", 1, false, false, -1);
    p.builtIn = true;
    return p;
}
bool contains(const std::string& s, const char* sub) {
    return s.find(sub) != std::string::npos;
}

}  // namespace

// T-N23: order, same-name suffixes, shared description, built-in always
// Player 1, Waiting, the note rows.
TEST(ExtPads, Rows) {
    std::vector<Pad> pads = {
        builtIn(),
        pad(7, "Xbox Wireless Controller", 1, false, true, 0),
        pad(9, "DualSense Wireless Controller", 2, false, true, 1),
        pad(12, "Pro Controller", 3, true, true, 2),
        pad(13, "8BitDo SN30 Pro", 3, true, false, 3),
        pad(14, "Xbox Wireless Controller", 4, false, true, 4),
        pad(15, "Wireless Gamepad", 0, false, true, 5),
    };
    for (bool merge : {true, false}) {
        auto rows = buildRows(pads, merge, true, identityTr);
        ASSERT_EQ(rows.size(), 8u);
        EXPECT_EQ(rows[0].kind, RowKind::Merge);
        EXPECT_EQ(rows[0].value, merge ? "On" : "Off");
        EXPECT_EQ(rows[1].kind, RowKind::BuiltIn);
        EXPECT_EQ(rows[1].label, "Built-in controls");
        EXPECT_EQ(rows[1].value, "Player 1");
        EXPECT_FALSE(rows[1].canVibrate);
        EXPECT_EQ(rows[2].id, 7);
        EXPECT_EQ(rows[2].value, "Player 1");
        EXPECT_EQ(rows[3].id, 9);
        EXPECT_EQ(rows[4].id, 12);
        EXPECT_EQ(rows[4].value, "Player 3 *");
        EXPECT_EQ(rows[5].id, 13);
        EXPECT_FALSE(rows[5].canVibrate);
        EXPECT_TRUE(contains(rows[4].desc, "Shares player 3 with 8BitDo SN30 Pro."));
        EXPECT_TRUE(contains(rows[5].desc, "Shares player 3 with Pro Controller."));
        EXPECT_EQ(rows[6].label, "Xbox Wireless Controller (2)");
        EXPECT_EQ(rows[7].id, 15);
        EXPECT_EQ(rows[7].value, "Waiting");
    }
    auto none = buildRows({builtIn()}, true, true, identityTr);
    ASSERT_EQ(none.size(), 3u);
    EXPECT_EQ(none[2].label, "No external controllers connected");
    auto off = buildRows(pads, true, false, identityTr);
    ASSERT_EQ(off.size(), 2u);
    EXPECT_EQ(off[1].label, "Needs Controller Enable (Settings > Gamepad Settings).");
}

// T-N37: composed descriptions, and only connected controllers listed.
TEST(ExtPads, DescriptionsAndSeen) {
    auto rows = buildRows({builtIn(), pad(7, "Pad", 2), pad(8, "Pad2", 3, true),
                           pad(9, "Pad3", 0), pad(10, "Pad4", 4, false, false)},
                          true, true, identityTr);
    EXPECT_TRUE(contains(rows[2].desc, "gets its old player back if it is free"));
    EXPECT_TRUE(contains(rows[3].desc, "kept until the handheld restarts"));
    EXPECT_FALSE(contains(rows[3].desc, "gets its old player back if it is free"));
    EXPECT_TRUE(contains(rows[5].desc, "Waiting for a free player"));
    EXPECT_TRUE(rows[4].desc.rfind("No vibration motor.", 0) == 0);
    EXPECT_TRUE(contains(rows[4].desc, "press a button on it: its row lights up"));
    SlotsFile slots = parseSlots(
        "boot abc\nmerge 1\nslot 1 live\n"
        "pad 1 1 builtin auto norumble 484b:1101:0100 - retrogame_joypad\n"
        "pad 7 2 ext auto rumble 045e:0b13:0517 aa:bb Xbox Wireless Controller\n"
        "seen 5 manual 2dc8:3106:8BitDo Ultimate 2.4G:usb-1.2\n");
    ASSERT_TRUE(slots.ok);
    ASSERT_EQ(slots.pads.size(), 2u);  // no row for the seen controller
    EXPECT_TRUE(slots.pads[0].builtIn);
    EXPECT_EQ(slots.pads[0].player, 1);
    EXPECT_TRUE(slots.pads[1].canVibrate);  // T-N26: from the rumble field
    EXPECT_EQ(slots.pads[1].name, "Xbox Wireless Controller");
}

// T-N24: the picker and Left/Right settling.
TEST(ExtPads, PickerAndStepper) {
    std::vector<Pad> pads = {builtIn(), pad(7, "A", 2, false, true, 0),
                             pad(9, "B", 3, false, true, 1),
                             pad(11, "C", 3, false, true, 2),
                             pad(15, "W", 0, false, true, 3)};
    for (bool merge : {true, false}) {
        (void)merge;  // Player 1 is offered in both Merge modes
        Picker pick = buildPicker(pads, 7, identityTr);
        ASSERT_EQ(pick.rows.size(), 17u);
        EXPECT_EQ(pick.rows[0].label, "Automatic");
        EXPECT_EQ(pick.rows[1].label, "Player 1");
        EXPECT_EQ(pick.rows[16].label, "Player 16");
        EXPECT_EQ(pick.rows[2].value, "This controller");
        EXPECT_EQ(pick.rows[3].value, "2 controllers");
        EXPECT_EQ(pick.sel, 2);
    }
    Picker waiting = buildPicker(pads, 15, identityTr);
    EXPECT_EQ(waiting.sel, 0);  // opens on Automatic
    Stepper st;
    int id = -1;
    for (int i = 0; i < 5; i++) st.press(7, 2, +1, 1000 + i * 100);
    EXPECT_EQ(st.shown, 7);
    EXPECT_FALSE(st.due(1000 + 400 + 699));
    EXPECT_TRUE(st.due(1000 + 400 + 700));
    EXPECT_EQ(st.flush(&id), 7);
    EXPECT_EQ(id, 7);
    st.press(7, 2, +1, 0);
    st.press(7, 2, -1, 10);  // back to the current number: sends nothing
    EXPECT_EQ(st.flush(&id), -1);
    st.press(7, 16, +1, 0);
    EXPECT_EQ(st.shown, 1);  // wraps, no assign for 1 on the way past
    st.press(15, 0, +1, 0);
    EXPECT_EQ(st.shown, 1);
    Stepper left;
    left.press(15, 0, -1, 0);
    EXPECT_EQ(left.shown, 16);
}

// T-N25/T-N29..T-N33: lights, the prompt, answers, command formats.
TEST(ExtPads, LightsVibrateAnswers) {
    Lights lights;
    lights.light(9, 1000);
    EXPECT_NEAR(lights.alpha(9, 1000), 1.0f, 0.001f);
    EXPECT_NEAR(lights.alpha(9, 1750), 1.0f, 0.001f);
    EXPECT_NEAR(lights.alpha(9, 1875), 0.5f, 0.01f);
    EXPECT_NEAR(lights.alpha(9, 2000), 0.0f, 0.001f);
    lights.light(9, 1600);  // a second report starts the second again
    EXPECT_NEAR(lights.alpha(9, 2300), 1.0f, 0.001f);
    std::vector<Pad> pads = {builtIn(), pad(7, "A", 1), pad(9, "B", 2), pad(15, "W", 0)};
    EXPECT_EQ(pickerLightRow(pads, 9), 2);
    EXPECT_EQ(pickerLightRow(pads, 15), -1);  // waiting: nothing in the picker
    EXPECT_EQ(pickerLightRow(pads, 99), -1);
    // The built-in controls hold Player 1 but no picker row names them (the rows' values are the
    // external holders): their press must not light "Player 1" (review Xm2).
    EXPECT_EQ(pickerLightRow(pads, builtIn().id), -1);
    EXPECT_EQ(pickerLightRow(pads, 7), 1);    // the merged pad's press lights Player 1's row
    EXPECT_STREQ(yActionLabel(kExtPadsKind, RowKind::Controller, true, false), "Vibrate");
    EXPECT_EQ(yActionLabel(kExtPadsKind, RowKind::Controller, false, false), nullptr);
    EXPECT_EQ(yActionLabel(kExtPadsKind, RowKind::Merge, true, false), nullptr);
    EXPECT_EQ(yActionLabel(kExtPadsKind, RowKind::BuiltIn, true, false), nullptr);
    EXPECT_EQ(yActionLabel(kExtPadsKind, RowKind::Note, true, false), nullptr);
    EXPECT_STREQ(yActionLabel(kExtPadPickKind, RowKind::Note, false, true), "Vibrate");
    EXPECT_EQ(yActionLabel(kExtPadPickKind, RowKind::Note, false, false), nullptr);
    EXPECT_EQ(nextSeq(""), 1);
    EXPECT_EQ(nextSeq("41 9"), 42);
    EXPECT_EQ(formatAssign(42, 9, 7), "42 9 7");    // T-N26
    EXPECT_EQ(formatVibrate(42, 9), "42 9");
    EXPECT_EQ(formatIdentify(42, true), "42 on");
    EXPECT_EQ(parseVibrated("42 ok", 42), Vibrated::Ok);
    EXPECT_EQ(parseVibrated("42 busy", 42), Vibrated::Busy);
    EXPECT_EQ(parseVibrated("42 nomotor", 42), Vibrated::NoMotor);
    EXPECT_EQ(parseVibrated("42 gone", 42), Vibrated::Gone);
    EXPECT_EQ(parseVibrated("42 fail", 42), Vibrated::Fail);
    EXPECT_EQ(parseVibrated("41 ok", 42), Vibrated::Ignore);
    int seq = -1;
    std::vector<int> ids;
    EXPECT_TRUE(parsePressed("5 7 9", 4, &seq, &ids));
    EXPECT_EQ(seq, 5);
    ASSERT_EQ(ids.size(), 2u);
    EXPECT_FALSE(parsePressed("5 7", 5, &seq, &ids));
    // gammapad restarted: a lower seq is a new report, not a stale one.
    EXPECT_TRUE(parsePressed("2 7", 5, &seq, &ids));
    EXPECT_EQ(seq, 2);
}

// T-N39: the still-screen frame-tick rule.
TEST(ExtPads, FrameTicks) {
    Lights lights;
    EXPECT_FALSE(frameTicks(true, lights, 0, 1000));
    EXPECT_FALSE(frameTicks(false, lights, 5000, 1000));
    lights.light(9, 1000);
    EXPECT_TRUE(frameTicks(true, lights, 0, 1500));
    EXPECT_FALSE(frameTicks(true, lights, 0, 2001));
    EXPECT_TRUE(frameTicks(true, lights, 3000, 2500));  // answer awaited
    EXPECT_FALSE(frameTicks(true, lights, 3000, 3001));
}

// X3 / NM-2: "All 16 players are taken" is Nano's (translated), once per waiting controller.
TEST(ExtPads, TheWaitingNoticeIsAnnouncedOncePerWaitingController) {
    WaitingAnnouncer a;
    EXPECT_FALSE(a.primed());
    // Nano's first look: a controller already waiting is taken as announced (a Nano restart does not repeat it).
    EXPECT_FALSE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 0)}));
    EXPECT_TRUE(a.primed());
    EXPECT_FALSE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 0)}));   // still waiting: not again
    // A new one starts waiting: announced.
    EXPECT_TRUE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 0), pad(6, "Pad", 0)}));
    EXPECT_FALSE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 0), pad(6, "Pad", 0)}));
    // 5 gets a player (another left): nothing to say; 6 still waits.
    EXPECT_FALSE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 2), pad(6, "Pad", 0)}));
    // 5 waits again later: announced again.
    EXPECT_TRUE(a.update({pad(1, "Built-in", 1), pad(5, "Pad", 0), pad(6, "Pad", 0)}));
    // Nobody waiting, and the built-in row (never waiting) says nothing.
    EXPECT_FALSE(a.update({pad(1, "Built-in", 1)}));
    EXPECT_FALSE(a.update({}));
    // The first look with nothing waiting: the next waiting controller is announced.
    WaitingAnnouncer b;
    EXPECT_FALSE(b.update({pad(1, "Built-in", 1)}));
    EXPECT_TRUE(b.update({pad(1, "Built-in", 1), pad(9, "Pad", 0)}));
}

// Devices to Capture: a captured device's node is hidden, so its row comes from the setting, ticked;
// without it a keyboard ticked by mistake could never be let go.
TEST(ExtPads, ACapturedDeviceStaysInTheListToBeLetGo) {
    const std::vector<CaptureRow> rows = captureRows({"Thimsy Gamepad", "Mouse"}, {"USB Keyboard"});
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].name, "Mouse");
    EXPECT_FALSE(rows[0].on);
    EXPECT_EQ(rows[1].name, "Thimsy Gamepad");
    EXPECT_FALSE(rows[1].on);
    EXPECT_EQ(rows[2].name, "USB Keyboard");
    EXPECT_TRUE(rows[2].on);
    // One that still has its node (not taken yet, or Hide Source Device off) is one row.
    EXPECT_EQ(captureRows({"USB Keyboard"}, {"USB Keyboard"}).size(), 1u);
    EXPECT_TRUE(captureRows({}, {}).empty());
}

// Some old USB pads end their name with blanks; the setting's reader drops them.
TEST(ExtPads, ACapturedNameWithBlanksIsOneTickedRow) {
    const std::vector<CaptureRow> rows = captureRows({"usb gamepad           ", " "}, {"usb gamepad"});
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].name, "usb gamepad");
    EXPECT_TRUE(rows[0].on);
}

// At the press that lets a device go, neither its node (the service puts it back a moment later) nor the
// setting names it: its row stays, unticked, so the next press is not on the device below.
TEST(ExtPads, ADeviceJustLetGoKeepsItsRow) {
    const std::vector<CaptureRow> rows =
            captureRows({"Thimsy Gamepad", "Touch Screen"}, {}, {"Thimsy Gamepad", "Touch Screen", "USB Keyboard"});
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[2].name, "USB Keyboard");
    EXPECT_FALSE(rows[2].on);
    // Ticked again, it is one ticked row.
    const std::vector<CaptureRow> again = captureRows({}, {"USB Keyboard"}, {"USB Keyboard"});
    ASSERT_EQ(again.size(), 1u);
    EXPECT_TRUE(again[0].on);
}

// Vibration Device: a connected controller has no node to find (it is hidden), so the service's list
// gives the name of player 1's; one without a motor and the built-in controls are not offered.
TEST(ExtPads, TheVibrationDeviceListHasPlayerOnesControllers) {
    const std::vector<Pad> pads = {builtIn(), pad(2, "Xbox Wireless Controller", 1), pad(3, "Old Pad", 1, false, false),
                                   pad(4, "Xbox Wireless Controller", 3)};
    const std::vector<std::string> want = {"Thimsy Gamepad", "Xbox Wireless Controller"};
    EXPECT_EQ(vibrationNames({"Thimsy Gamepad"}, pads, ""), want);
    // The one chosen stays listed while it is not connected.
    const std::vector<std::string> gone = {"DualSense", "Thimsy Gamepad"};
    EXPECT_EQ(vibrationNames({"Thimsy Gamepad"}, {}, "DualSense"), gone);
}

// The setting is player 1's rumble, and gammapad finds the name among player 1's controllers only: another
// player's, or a waiting one, would get nothing and player 1's would fall silent.
TEST(ExtPads, TheVibrationDeviceListLeavesOutOtherPlayersControllers) {
    const std::vector<Pad> pads = {builtIn(), pad(2, "Xbox Wireless Controller", 1), pad(3, "DualSense Wireless Controller", 2),
                                   pad(4, "Pro Controller", 0)};
    const std::vector<std::string> want = {"Xbox Wireless Controller"};
    EXPECT_EQ(vibrationNames({}, pads, ""), want);
    // One chosen while it was player 1's stays listed, so the row shows what is set.
    const std::vector<std::string> chosen = {"DualSense Wireless Controller", "Xbox Wireless Controller"};
    EXPECT_EQ(vibrationNames({}, pads, "DualSense Wireless Controller"), chosen);
}
