// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The replay goldens (tests/traces/*.trace against *.golden) in-process, and the trace reader's
// own errors. The Makefile also runs padd-replay itself on every trace.
#include "core/Replay.h"

#include <dirent.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"

using namespace padd;

namespace {

std::vector<std::string> traces() {
    std::vector<std::string> out;
    DIR* d = opendir(padd_test::tracesDir().c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() > 6 && n.compare(n.size() - 6, 6, ".trace") == 0) out.push_back(n.substr(0, n.size() - 6));
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

std::string replay(const std::string& text, std::string* err, const std::string& dir = "") {
    std::istringstream in(text);
    std::ostringstream out;
    *err = "";
    if (!runReplay(in, dir.empty() ? padd_test::tracesDir() : dir, out, err)) return "FAILED: " + out.str();
    return out.str();
}

const std::string kArc = "device ../../../../board/rk3566/devices/anbernic-rg-arc-d.json\n";
// Nano's menu reaches the game (sys.thimsy.overlay.path, overlay.md 4.5): without it a summon is
// the game's own menu instead (PADD-CHORDS, C-7a).
const std::string kOverlay = "set sys.thimsy.overlay.path=a\n";

}  // namespace

TEST(Replay, GoldensMatch) {
    std::vector<std::string> names = traces();
    // The F.2 set: the ARC's three sources, a rocknix-joypad single source, an external pad
    // mirrored (controls.md 4), the hotkey layer (controls.md 6), a pad unplugged mid-chord, Merge
    // Controllers (controls.md 4.11), the drivers' code families (controls.md 5.1, OA-76 Q10) and the
    // hotkey router with intercept as a lease (overlay.md 5.2 and section 8, PADD-ROUTER), and the
    // overlay's action request (the Quick Menu's "<Emulator> Menu" row, parity item 21).
    for (const char* want : {"arc-d", "rocknix-joypad", "external-pad", "qemu-virt", "chords", "chords-unplug",
                             "merge", "xbox-faces", "chords-back", "chords-fallback", "chords-nostage", "router",
                             "action-menu"}) {
        EXPECT_TRUE(std::find(names.begin(), names.end(), want) != names.end()) << want;
    }
    for (const std::string& n : names) {
        SCOPED_TRACE(n);
        std::string text, golden;
        ASSERT_TRUE(thimsy::readFile(padd_test::tracesDir() + "/" + n + ".trace", &text));
        ASSERT_TRUE(thimsy::readFile(padd_test::tracesDir() + "/" + n + ".golden", &golden)) << "no golden";
        std::string err;
        std::string got = replay(text, &err);
        EXPECT_EQ(err, "");
        EXPECT_EQ(got, golden);
    }
}

TEST(Replay, LabelsBindBySourceIdWithoutNodeLines) {
    std::string err;
    std::string got = replay(kArc +
                                 "10 gpio-keys-control EV_KEY BTN_EAST 1\n"
                                 "10 gpio-keys-control EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("bind gpio-keys-control -> gpio-keys-control\n10 pad EV_MSC MSC_SERIAL 1\n"
                       "10 pad EV_KEY BTN_SOUTH 1\n10 pad EV_SYN SYN_REPORT 0\n"),
              std::string::npos)
        << got;
}

TEST(Replay, Errors) {
    std::string err;
    replay("10 x EV_KEY BTN_A 1\n", &err);
    EXPECT_EQ(err, "line 1: no device line");
    replay(kArc + "frobnicate\n", &err);
    EXPECT_EQ(err, "line 2: unknown statement 'frobnicate'");
    replay(kArc + "20 intercept 1\n10 intercept 0\n", &err);
    EXPECT_EQ(err, "line 3: time goes backwards");
    replay(kArc + "10 intercept 1\nnode a name=b\n", &err);
    EXPECT_EQ(err, "line 3: 'node' must come before the first timed line");
    replay(kArc + "10 gpio-keys-control EV_KEY BTN_NOPE 1\n", &err);
    EXPECT_EQ(err, "line 2: bad event 'EV_KEY BTN_NOPE 1'");
    replay(kArc + "caps x keys BTN_NOPE\n", &err);
    EXPECT_EQ(err, "line 2: caps: unknown key 'BTN_NOPE'");
    replay(kArc + "node a phys=b\n", &err);
    EXPECT_EQ(err, "line 2: node: name= is needed");
    replay(kArc + "caps x props 99\n", &err);
    EXPECT_EQ(err, "line 2: caps: bad property '99'");
    replay(kArc + "node a name=b virtual=2\n", &err);
    EXPECT_EQ(err, "line 2: node: bad 'virtual=2'");
    replay(kArc + "10 swap 2\n", &err);
    EXPECT_EQ(err, "line 2: unknown statement 'swap'");
    replay(kArc + "node a name=b late=2\n", &err);
    EXPECT_EQ(err, "line 2: node: bad 'late=2'");
    replay(kArc + "10 plug gpio-keys-control\n", &err);
    EXPECT_EQ(err, "line 2: plug: 'gpio-keys-control' is no late node, or it came already");
    replay(kArc + "node p name=Pad late=1\ncaps p keys BTN_SOUTH\n10 p EV_KEY BTN_SOUTH 1\n", &err);
    EXPECT_EQ(err, "line 4: 'p' has not been plugged in");
    // Merging no longer follows a monitor (OA-77 F2): the statement is gone.
    replay(kArc + "monitor 1\n", &err);
    EXPECT_EQ(err, "line 2: unknown statement 'monitor'");
    replay(kArc + "10 tap x connect\n", &err);
    EXPECT_EQ(err, "line 2: tap: 'x' is no client number");
    replay(kArc + "10 assign nobody 2\n", &err);
    EXPECT_EQ(err, "line 2: assign: 'nobody' is no external pad here, or '2' no number");
    replay("device nowhere.json\n", &err);
    EXPECT_NE(err.find("nowhere.json: can't read"), std::string::npos) << err;
}

TEST(Replay, QuotedNamesAndComments) {
    std::string err;
    std::string got = replay(
        "# a comment\n"
        "device ../../../../board/qemu-aarch64-virt/devices/qemu-virt.json\n"
        "node kbd name=\"QEMU Virtio Keyboard\"\n"
        "caps kbd keys KEY_ENTER\n"
        "   # an indented comment\n"
        "\n"
        "5 kbd EV_KEY KEY_ENTER 1\n"
        "5 kbd EV_SYN SYN_REPORT 0\n",
        &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("bind kbd -> virtio-keyboard\n"), std::string::npos) << got;
    EXPECT_NE(got.find("5 pad EV_KEY BTN_SOUTH 1\n"), std::string::npos) << got;
}

// Thimsy Gamepad always has FF_RUMBLE (room for a merged pad's, core/Merger.h): on a device without a
// motor its rumble goes nowhere until a pad is merged.
TEST(Replay, APadWithoutAMotorStillTakesRumble) {
    std::string err;
    std::string got =
            replay("device ../../../../board/qemu-aarch64-virt/devices/qemu-virt.json\n10 ff upload 0 100 0 20\n"
                   "10 ff play 0 1\n",
                   &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("setup pad ff FF_RUMBLE FF_GAIN effects=16\n"), std::string::npos) << got;
    EXPECT_NE(got.find("10 vib - on strong=0x0064 weak=0x0000 for=20\n30 vib - off\n"), std::string::npos) << got;
}

TEST(Replay, RumbleRunsOutAfterTheLastLine) {
    std::string err;
    std::string got = replay(kArc + "10 ff upload 2 100 200 40\n10 ff play 2 1\n", &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("10 vib pwm-vibrator on strong=0x0064 weak=0x00c8 for=40\n50 vib pwm-vibrator off\n"),
              std::string::npos)
        << got;
}

TEST(Replay, SettingsReachTheHotkeyLayer) {
    std::string err;
    // Universal Hotkeys off: function + R1 runs nothing, but R1 is still kept from the game.
    std::string got = replay(kArc +
                                 "10 game 1\n"
                                 "20 set persist.gammaos.hotkeys.enable=0\n"
                                 "30 adc-keys-home EV_KEY BTN_BACK 1\n"
                                 "30 adc-keys-home EV_SYN SYN_REPORT 0\n"
                                 "40 gpio-keys-control EV_KEY BTN_TR 1\n"
                                 "40 gpio-keys-control EV_SYN SYN_REPORT 0\n"
                                 "50 gpio-keys-control EV_KEY BTN_TR 0\n"
                                 "50 gpio-keys-control EV_SYN SYN_REPORT 0\n"
                                 "60 adc-keys-home EV_KEY BTN_BACK 0\n"
                                 "60 adc-keys-home EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_EQ(got.find("chord"), std::string::npos) << got;
    EXPECT_EQ(got.find("30 pad"), std::string::npos) << got;  // the function button: withheld
    EXPECT_EQ(got.find("40 pad"), std::string::npos) << got;  // R1: withheld
    EXPECT_EQ(got.find("50 pad"), std::string::npos) << got;  // and their releases
    EXPECT_EQ(got.find("60 pad"), std::string::npos) << got;
}

// The router's store writes for a summon from a mirror: the button map names that pad, as Nano's
// overlay reads sys.gammaos.nano.bmap_dev (overlay.md 4.2), and the tap carries the summon.
TEST(Replay, AMirrorsButtonMapSummonNamesItsPad) {
    std::string err;
    // Merge Controllers off (OA-77): merged, the one external pad would be player 1 through the
    // Thimsy Gamepad, and the button map would name that.
    std::string got = replay(kArc + kOverlay + "set persist.gammaos.gamepad.merge_external=0\n" +
                                 "node pad name=\"8BitDo Pro 2\" bus=0x03 vendor=0x2dc8 product=0x6006\n"
                                 "caps pad keys BTN_SOUTH BTN_EAST BTN_NORTH BTN_WEST BTN_START BTN_SELECT BTN_MODE\n"
                                 "caps pad abs ABS_X 0 255\n"
                                 "caps pad abs ABS_Y 0 255\n"
                                 "10 game 1\n"
                                 "20 pad EV_KEY BTN_MODE 1\n"
                                 "20 pad EV_SYN SYN_REPORT 0\n"
                                 "30 pad EV_KEY BTN_SOUTH 1\n"
                                 "30 pad EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("30 chord summon 3 player 2\n"
                       "30 set sys.gammaos.nano.bmap_dev=\"2dc8:6006::8BitDo Pro 2\"\n"
                       "30 set sys.gammaos.nano.qs_summon=\"3\"\n"
                       "30 set sys.gammaos.nano.show_overlay=\"1\"\n"
                       "30 tap summon 3 player 2 seq 1\n"),
              std::string::npos)
        << got;
    EXPECT_EQ(got.find("30 p2"), std::string::npos) << got;  // the chord never reaches the game
}

const std::string kXbox =
        "node xbox name=\"Xbox Wireless Controller\" bus=0x05 vendor=0x045e product=0x0b13\n"
        "caps xbox keys BTN_SOUTH BTN_EAST BTN_NORTH BTN_WEST BTN_TL BTN_TR BTN_SELECT BTN_START BTN_MODE\n"
        "caps xbox abs ABS_X 0 65535\n"
        "caps xbox abs ABS_Y 0 65535\n"
        "caps xbox abs ABS_Z 0 65535\n"
        "caps xbox abs ABS_RZ 0 65535\n"
        "caps xbox abs ABS_GAS 0 1023\n"
        "caps xbox abs ABS_BRAKE 0 1023\n"
        "caps xbox ff FF_RUMBLE\n";

// Merge Controllers off, as a header line sets it before padd starts.
const std::string kMergeOff = "set persist.gammaos.gamepad.merge_external=0\n";

const std::string kEightBitDo =
        "node pad name=\"8BitDo Pro 2\" bus=0x03 vendor=0x2dc8 product=0x6006\n"
        "caps pad keys BTN_SOUTH BTN_EAST BTN_NORTH BTN_WEST BTN_START BTN_SELECT BTN_MODE\n"
        "caps pad abs ABS_X 0 255\n"
        "caps pad abs ABS_Y 0 255\n";

// Merge Controllers is on unless its one key says 0, in every display mode (OA-77 F2 and F3): no
// monitor, Dual Screen and Mirror merge the same as Docked.
TEST(Replay, MergeIsOnInEveryDisplayModeAndFollowsItsKey) {
    std::string err;
    std::string got = replay(kArc + kXbox, &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("merge xbox -> p1\n"), std::string::npos) << got;
    EXPECT_NE(got.find("set sys.thimsy.padd.merged=\"- 045e:0b13 Xbox Wireless Controller\"\n"), std::string::npos)
            << got;
    EXPECT_EQ(got.find("setup p2"), std::string::npos) << got;
    got = replay(kArc + kXbox + "10 set persist.gammaos.display.mode=dual\n20 set persist.gammaos.display.mode=mirror\n",
                 &err);
    EXPECT_EQ(err, "");
    EXPECT_EQ(got.find("unmerge"), std::string::npos) << got;
    got = replay(kArc + kMergeOff + kXbox, &err);
    EXPECT_NE(got.find("mirror xbox -> p2\n"), std::string::npos) << got;
    EXPECT_EQ(got.find("merge xbox"), std::string::npos) << got;
    got = replay(kArc + kXbox + "10 set persist.gammaos.gamepad.merge_external=0\n", &err);
    EXPECT_NE(got.find("10 unmerge xbox\n10 mirror xbox -> p2\n"), std::string::npos) << got;
}

// The External Controllers sub-section (OA-77 F1): Nano's request in sys.thimsy.padd.assign gives a
// pad a number once, swapping with the pad that had it, and sys.thimsy.padd.pads says every pad's id
// and number. A request the rule refuses changes nothing; one already in the store when padd starts
// is an earlier padd's and is not acted on.
TEST(Replay, TheExternalControllersSubSectionReassigns) {
    std::string err;
    std::string got = replay(kArc + "set sys.thimsy.padd.assign=\"7 0 2\"\n" + kXbox + kEightBitDo +
                                     "10 assign pad 1\n"
                                     "20 assign pad 1\n"
                                     "30 assign xbox 9\n"
                                     "40 set persist.gammaos.gamepad.merge_external=0\n"
                                     "50 assign xbox 1\n",
                             &err);
    EXPECT_EQ(err, "");
    // At start: the Xbox pad (id 0) joins player 1, the 8BitDo pad (id 1) is player 2; the old
    // request is left alone.
    EXPECT_NE(got.find("set sys.thimsy.padd.pads=\"0:1 1:2\"\n"), std::string::npos) << got;
    EXPECT_LT(got.find("10 assign pad"), got.find("unmerge")) << got;
    // The 8BitDo pad to player 1: the two swap, every place given up before one is taken.
    EXPECT_NE(got.find("10 assign pad -> p1\n10 unmirror pad (p2)\n10 unmerge xbox\n10 merge pad -> p1\n"
                       "10 mirror xbox -> p2\n"),
              std::string::npos)
            << got;
    EXPECT_NE(got.find("10 set sys.thimsy.padd.player.2=\"- 045e:0b13 Xbox Wireless Controller\"\n"
                       "10 set sys.thimsy.padd.merged=\"- 2dc8:6006 8BitDo Pro 2\"\n"
                       "10 set sys.thimsy.padd.pads=\"1:1 0:2\"\n"),
              std::string::npos)
            << got;
    // The number it has, and one past the published players: nothing.
    EXPECT_NE(got.find("20 assign pad -> p1\n30 assign xbox -> p9\n40 "), std::string::npos) << got;
    // Merge off: the 8BitDo pad takes the lowest free number, 3; the Xbox pad stays 2 and cannot take 1.
    EXPECT_NE(got.find("40 unmerge pad\n40 mirror pad -> p3\n"), std::string::npos) << got;
    EXPECT_NE(got.find("40 set sys.thimsy.padd.pads=\"0:2 1:3\"\n"), std::string::npos) << got;
    EXPECT_EQ(got.substr(got.find("50 assign")), "50 assign xbox -> p1\n") << got;
}

// Player LEDs (controls.md 4.12): the pad's LEDs are asked to show its player whenever it changes,
// after its mirror or merge and before the players are published; merged, it shows 1. A leds line with
// no names (an Xbox One pad) prints none; a node with no leds line prints nothing.
TEST(Replay, LedsFollowThePlayer) {
    std::string err;
    std::string got = replay(kArc + kMergeOff + kXbox + "leds xbox xpad0\n" +
                                     "10 set persist.gammaos.gamepad.merge_external=1\n" +
                                     "20 set persist.gammaos.gamepad.merge_external=0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("led xbox -> p2: xpad0/brightness=\"7\"\nset sys.thimsy.padd.player.2="), std::string::npos)
            << got;
    EXPECT_NE(got.find("10 merge xbox -> p1\n10 led xbox -> p1: xpad0/brightness=\"6\"\n"), std::string::npos) << got;
    EXPECT_NE(got.find("20 led xbox -> p2: xpad0/brightness=\"7\"\n"), std::string::npos) << got;
    got = replay(kArc + kMergeOff + kXbox + "leds xbox\n", &err);
    EXPECT_NE(got.find("led xbox -> p2: none\n"), std::string::npos) << got;
    got = replay(kArc + kMergeOff + kXbox, &err);
    EXPECT_EQ(got.find("led xbox"), std::string::npos) << got;
}

// The merged pad is player 1's controller to the hotkey layer, as gammapad's one device is on
// Android: its function button summons as player 1 and the button map names Thimsy Gamepad. Its
// Bluetooth layout's right stick (ABS_Z, ABS_RZ) is the pad's right stick, its analog triggers
// (ABS_BRAKE, ABS_GAS) BTN_TL2 and BTN_TR2 past half travel.
TEST(Replay, TheMergedPadIsPlayerOne) {
    std::string err;
    std::string got = replay(kArc + kOverlay + kXbox +
                                     "10 game 1\n"
                                     "20 xbox EV_KEY BTN_MODE 1\n"
                                     "20 xbox EV_SYN SYN_REPORT 0\n"
                                     "30 xbox EV_KEY BTN_SOUTH 1\n"
                                     "30 xbox EV_SYN SYN_REPORT 0\n"
                                     "40 xbox EV_KEY BTN_SOUTH 0\n"
                                     "40 xbox EV_KEY BTN_MODE 0\n"
                                     "40 xbox EV_SYN SYN_REPORT 0\n"
                                     "50 xbox EV_ABS ABS_Z 65535\n"
                                     "50 xbox EV_ABS ABS_GAS 1023\n"
                                     "50 xbox EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("30 chord summon 3 player 1\n"
                       "30 set sys.gammaos.nano.bmap_dev=\"5448:0001::Thimsy Gamepad\"\n"),
              std::string::npos)
            << got;
    EXPECT_NE(got.find("50 pad EV_KEY BTN_TR2 1\n50 pad EV_ABS ABS_RX 32767\n50 pad EV_SYN SYN_REPORT 0\n"),
              std::string::npos)
            << got;
}

// The Vibration Device names the merged pad: its rumble goes there whatever was pressed last.
TEST(Replay, TheVibrationDeviceWins) {
    std::string err;
    std::string got = replay(kArc + kXbox +
                                     "5 set persist.gammaos.gamepad.ff_vibrate_device=\"Xbox Wireless Controller\"\n"
                                     "10 ff upload 0 100 0 20\n10 ff play 0 1\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("10 vib merged:xbox on strong=0x0064 weak=0x0000 for=20\n"), std::string::npos) << got;
    // Named after the motor's node: the built-in motor (the direct path).
    got = replay(kArc + "node event4 name=pwm-vibrator\ncaps event4 ff FF_RUMBLE\n" + kXbox +
                         "5 xbox EV_KEY BTN_SOUTH 1\n5 xbox EV_SYN SYN_REPORT 0\n"
                         "6 set persist.gammaos.gamepad.ff_vibrate_device=pwm-vibrator\n"
                         "10 ff upload 0 100 0 20\n10 ff play 0 1\n",
                 &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("10 vib direct:pwm-vibrator on"), std::string::npos) << got;
}

// The emergency hold drops every intercept lease (overlay.md 5.3, section 8 guard 3): the pad is the
// game's again at once, and the mirror key says so. With no stage there is no overlay-reset to send.
TEST(Replay, TheEmergencyHoldDropsEveryLease) {
    std::string err;
    std::string got = replay(kArc +
                                 "10 intercept 1\n"
                                 "20 adc-keys-home EV_KEY BTN_BACK 1\n"
                                 "20 adc-keys-home EV_SYN SYN_REPORT 0\n"
                                 "10100 gpio-keys-control EV_KEY BTN_TR 1\n"
                                 "10100 gpio-keys-control EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("10 intercept on\n10 set sys.thimsy.padd.intercept=\"1\"\n"), std::string::npos) << got;
    EXPECT_NE(got.find("10020 chord emergency player 1\n10020 set sys.thimsy.padd.intercept=\"0\"\n"),
              std::string::npos)
        << got;
    EXPECT_EQ(got.find("stage overlay-reset"), std::string::npos) << got;
    // R1 after it reaches the game, not the tap.
    EXPECT_NE(got.find("10100 pad EV_KEY BTN_TR 1\n"), std::string::npos) << got;
}

// Intercept is a lease, not the store's key (PADD-ROUTER, Q-5): a write of sys.thimsy.padd.intercept
// turns nothing on, and a tap client's close gives its lease back in the same call.
TEST(Replay, InterceptIsALeaseNotTheKey) {
    std::string err;
    std::string got = replay(kArc +
                                 "10 gpio-keys-control EV_KEY BTN_EAST 1\n"
                                 "10 gpio-keys-control EV_SYN SYN_REPORT 0\n"
                                 "20 set sys.thimsy.padd.intercept=1\n"
                                 "30 tap 4 intercept on\n"
                                 "40 tap 4 close\n",
                             &err);
    EXPECT_EQ(err, "");
    // The store write: the pad still the game's (nothing released at 20).
    EXPECT_EQ(got.find("20 pad"), std::string::npos) << got;
    // The lease: B let go in one batch, then the mirror key.
    EXPECT_NE(got.find("30 tap 4 intercept on\n30 pad EV_MSC MSC_SERIAL 1\n30 pad EV_KEY BTN_SOUTH 0\n"
                       "30 pad EV_SYN SYN_REPORT 0\n30 set sys.thimsy.padd.intercept=\"1\"\n"),
              std::string::npos)
        << got;
    EXPECT_NE(got.find("40 tap 4 close\n40 set sys.thimsy.padd.intercept=\"0\"\n"), std::string::npos) << got;
}
