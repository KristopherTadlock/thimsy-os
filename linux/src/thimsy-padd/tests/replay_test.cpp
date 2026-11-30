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

}  // namespace

TEST(Replay, GoldensMatch) {
    std::vector<std::string> names = traces();
    // The F.2 set: the ARC's three sources, a rocknix-joypad single source, an external pad
    // mirrored (controls.md 4), the hotkey layer (controls.md 6) and a pad unplugged mid-chord.
    for (const char* want : {"arc-d", "rocknix-joypad", "external-pad", "qemu-virt", "chords", "chords-unplug"}) {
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
    replay("device ../../../../board/qemu-aarch64-virt/devices/qemu-virt.json\n10 ff play 0 1\n", &err);
    EXPECT_EQ(err, "line 2: ff: this pad has no rumble");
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
    std::string got = replay(kArc +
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

// A store write to a key padd watches applies every setting again, as the daemon's store wakes
// it: the emergency hold clears intercept, and the pad is the game's again at once.
TEST(Replay, TheEmergencyHoldsWriteTurnsInterceptOff) {
    std::string err;
    std::string got = replay(kArc +
                                 "10 intercept 1\n"
                                 "20 adc-keys-home EV_KEY BTN_BACK 1\n"
                                 "20 adc-keys-home EV_SYN SYN_REPORT 0\n"
                                 "10100 gpio-keys-control EV_KEY BTN_TR 1\n"
                                 "10100 gpio-keys-control EV_SYN SYN_REPORT 0\n",
                             &err);
    EXPECT_EQ(err, "");
    EXPECT_NE(got.find("10020 chord emergency player 1\n10020 set sys.thimsy.padd.intercept=\"\"\n"),
              std::string::npos)
        << got;
    // R1 after it reaches the game, not the tap.
    EXPECT_NE(got.find("10100 pad EV_KEY BTN_TR 1\n"), std::string::npos) << got;
}
