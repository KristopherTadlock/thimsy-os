/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// A gammaos_nano_unit_tests test (test/unit/*_test.cpp glob): NanoSlots.h,
// padmerge56 phase 6's pure readers (player_slots_plan.md sections 7.8, 12,
// 13, 14, 15.2; T-N2/T-N3/T-N4/T-N18/T-N34..T-N37 as far as they are pure).
#include <gtest/gtest.h>

#include <sys/stat.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "NanoSlots.h"
#include "nano_test_fs.h"

using namespace android::nanoslots;
using nanotest::TempDir;

namespace {

const char* kSlotsText =
        "boot 6f1c0b2e-1234\n"
        "session 41\n"
        "merge 1\n"
        "slot 1 live\n"
        "slot 2 live\n"
        "slot 3 live\n"
        "slot 4 idle\n"
        "slot 5 standby\n"
        "pad 1 1 builtin auto norumble 484b:1101:0100 - retrogame_joypad\n"
        "pad 7 1 ext auto rumble 045e:0b13:0517 aa:bb:cc:dd:ee:ff Xbox Wireless Controller\n"
        "pad 9 2 ext auto rumble 054c:0ce6:8111 11:22:33:44:55:66 DualSense Wireless Controller\n"
        "pad 12 3 ext manual rumble 057e:2009:0111 77:88:99:aa:bb:cc Pro Controller\n"
        "pad 14 0 ext waiting rumble 045e:0b13:0517 dd:ee:ff:00:11:22 Xbox Wireless Controller\n"
        "seen 2 auto 12:34:56:78:9a:bc\n";

}  // namespace

TEST(NanoSlots, ParsesTheSlotsFile) {
    Slots s = parseSlots(kSlotsText);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.sessionSeq, 41);
    EXPECT_TRUE(s.merge);
    EXPECT_EQ(s.slotState[4], "idle");
    EXPECT_EQ(s.slotState[5], "standby");
    ASSERT_EQ(s.members.size(), 5u);
    EXPECT_TRUE(s.members[0].builtin);
    EXPECT_EQ(s.members[0].vid, 0x484b);
    EXPECT_EQ(s.members[1].name, "Xbox Wireless Controller");
    EXPECT_TRUE(s.members[3].manual);
    EXPECT_TRUE(s.members[4].waiting);
    EXPECT_EQ(s.members[4].player, 0);
}

TEST(NanoSlots, PlayersWithMemberSkipsIdleStandbyAndWaiting) {
    Slots s = parseSlots(kSlotsText);
    EXPECT_EQ(playersWithMember(s), (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(membersOf(s, 1).size(), 2u);   // built-in + merged pad
    EXPECT_TRUE(membersOf(s, 4).empty());
    EXPECT_FALSE(parseSlots("").ok);
    EXPECT_TRUE(playersWithMember(parseSlots("boot x\n")).empty());
}

TEST(NanoSlots, EnableAndMergeDefaults) {
    // Q1/Q2: on where unset, a stored Off kept in either form.
    EXPECT_TRUE(enableOn(""));
    EXPECT_TRUE(enableOn("1"));
    EXPECT_FALSE(enableOn("0"));
    EXPECT_FALSE(enableOn("false"));
    // Section 14: the new key wins once stored; the old key until then.
    EXPECT_TRUE(mergeOn("", ""));
    EXPECT_FALSE(mergeOn("", "0"));
    EXPECT_TRUE(mergeOn("1", "0"));
    EXPECT_FALSE(mergeOn("0", "1"));
}

TEST(NanoSlots, RunnerPorts) {
    // T-N4: slot N is port N-1 to the limit; above it, no game input.
    EXPECT_EQ(runnerPort(1, true), 0);
    EXPECT_EQ(runnerPort(2, true), 1);
    EXPECT_EQ(runnerPort(8, true), 7);
    EXPECT_EQ(runnerPort(9, true), -1);
    EXPECT_EQ(runnerPort(-1, true), -1);   // raw pad while a slot exists
    EXPECT_EQ(runnerPort(0, true), -1);    // non-gamepad node
    // Q18: no slot, every fd is port 0 as today.
    EXPECT_EQ(runnerPort(-1, false), 0);
    EXPECT_EQ(runnerPort(0, false), 0);
    // Back/chords: player 1 only.
    EXPECT_TRUE(runnerBackAllowed(1, true));
    EXPECT_TRUE(runnerBackAllowed(0, true));
    EXPECT_FALSE(runnerBackAllowed(2, true));
    EXPECT_FALSE(runnerBackAllowed(-1, true));
    EXPECT_TRUE(runnerBackAllowed(-1, false));
}

TEST(NanoSlots, SessionValues) {
    EXPECT_EQ(sessionSeqOf("41;runner:libretro"), 41);
    EXPECT_EQ(sessionSeqOf(""), 0);
    EXPECT_EQ(sessionSeqOf("garbage"), 0);
    EXPECT_EQ(nextSessionValue("41;runner:libretro", ""), "42;");
    EXPECT_EQ(nextSessionValue("", "runner:libretro"), "1;runner:libretro");
}

TEST(NanoSlots, DeviceTypesFromChain) {
    // T-N18: retroarch.cfg, then overrides, then the remap file in force.
    std::vector<unsigned> t = deviceTypesFromChain({
            "input_libretro_device_p1 = \"1\"\ninput_libretro_device_p2 = \"5\"\n",
            "input_libretro_device_p2 = \"261\"\n",
            "input_libretro_device_p1 = \"517\"\ninput_libretro_device_p3 = \"5\"\n"});
    EXPECT_EQ(t[0], 517u);
    EXPECT_EQ(t[1], 261u);
    EXPECT_EQ(t[2], 5u);
    EXPECT_EQ(t[3], 1u);   // unset: RetroPad
    // A value RetroArch would not take leaves the earlier one.
    t = deviceTypesFromChain({"input_libretro_device_p1 = \"5\"\n",
                              "input_libretro_device_p1 = \"-1\"\n"});
    EXPECT_EQ(t[0], 5u);
    EXPECT_EQ(raConfigValue("# input_libretro_device_p1 = \"9\"\n", "input_libretro_device_p1"), "");
}

// ---- the runner's input state (T-N4): writes follow the fd being drained, reads never do ----

TEST(NanoSlots, RunnerInputWritesGoToTheDrainedPort) {
    RunnerInput in;
    // The loop drains slot 3's fd (port 2) and writes "port 0" as it always did.
    in.setWritePort(2);
    in.setButton(0, 0 /* B */, true);
    in.setAnalog(0, 0, 1, -1234);
    in.setAnalogButton(0, 14 /* R2 */, 0x4000);
    in.setWritePort(-1);
    EXPECT_EQ(in.button(2, 0), 1);
    EXPECT_EQ(in.analog(2, 0, 1), -1234);
    EXPECT_EQ(in.analogButton(2, 14), 0x4000);
    // Nothing leaked onto port 0, and a core reading port 0 sees port 0 whatever was drained last.
    EXPECT_EQ(in.button(0, 0), 0);
    EXPECT_EQ(in.analog(0, 0, 1), 0);
    EXPECT_EQ(in.analogButton(0, 14), 0);
}

TEST(NanoSlots, RunnerInputReadsAreNeverRedirected) {
    // The redirect left set (a loop that broke out of a drain) must not turn the core's read of port 0
    // into player 3's pad: only writes follow setWritePort.
    RunnerInput in;
    in.setButton(0, 4, true);     // player 1 up
    in.setWritePort(2);
    in.setButton(0, 5, true);     // player 3 down
    EXPECT_EQ(in.button(0, 4), 1);
    EXPECT_EQ(in.button(0, 5), 0);
    EXPECT_EQ(in.button(2, 5), 1);
    EXPECT_EQ(in.button(2, 4), 0);
}

TEST(NanoSlots, RunnerInputPortOneIsItself) {
    RunnerInput in;
    in.setWritePort(0);           // slot 1: port 0 as itself
    in.setButton(0, 8, true);
    EXPECT_EQ(in.button(0, 8), 1);
    in.setWritePort(7);           // slot 8: the last port
    in.setButton(0, 8, true);
    EXPECT_EQ(in.button(7, 8), 1);
    in.setWritePort(8);           // past the limit: written as port 0, never out of range
    in.setButton(0, 9, true);
    EXPECT_EQ(in.button(0, 9), 1);
    in.setWritePort(-5);
    in.setButton(0, 10, true);
    EXPECT_EQ(in.button(0, 10), 1);
    // An explicit port is never redirected.
    in.setWritePort(3);
    in.setButton(1, 1, true);
    EXPECT_EQ(in.button(1, 1), 1);
    EXPECT_EQ(in.button(3, 1), 0);
}

TEST(NanoSlots, RunnerInputRangesAndReleases) {
    RunnerInput in;
    in.setButton(8, 0, true);      // port 8 does not exist
    in.setButton(0, 16, true);     // nor button 16
    in.setAnalog(0, 2, 0, 5);
    in.setAnalog(0, 0, 2, 5);
    EXPECT_EQ(in.button(8, 0), 0);
    EXPECT_EQ(in.button(0, 16), 0);
    EXPECT_EQ(in.button(0, 256), 0);   // RETRO_DEVICE_ID_JOYPAD_MASK: never asked for, never answered
    EXPECT_EQ(in.analog(0, 2, 0), 0);
    EXPECT_EQ(in.analog(0, 0, 2), 0);
    in.setButton(0, 15, true);         // bit 15 of the field (R3 side)
    EXPECT_EQ(in.button(0, 15), 1);
    in.setButton(0, 15, false);
    EXPECT_EQ(in.button(0, 15), 0);
    in.setButton(0, 3, true);
    in.setButton(0, 3, false);
    EXPECT_EQ(in.button(0, 3), 0);
}

TEST(NanoSlots, RunnerInputAnalogButtonFallsBackToTheDigitalState) {
    // As RetroArch gives it: the axis's pull when it has one, else the button at full scale.
    RunnerInput in;
    EXPECT_EQ(in.analogButton(0, 12), 0);
    in.setButton(0, 12, true);                 // L2 with no axis
    EXPECT_EQ(in.analogButton(0, 12), 0x7fff);
    in.setAnalogButton(0, 12, 0x1000);         // the axis says a light pull
    EXPECT_EQ(in.analogButton(0, 12), 0x1000);
    in.setAnalogButton(0, 12, -7);             // a negative pull is none
    EXPECT_EQ(in.analogButton(0, 12), 0x7fff);
    in.setButton(0, 12, false);
    EXPECT_EQ(in.analogButton(0, 12), 0);
}

// ---- Quick Resume's preview: events lost, or a device opened or closed (NanoMenu::quickResumeReadInput) ----

namespace {
// The axes of a device as EVIOCGABS gives them; one not listed cannot be read.
using Axes = std::map<int, int>;
auto readerOf(const Axes& axes) {
    return [axes](int code, int* value) {
        const auto it = axes.find(code);
        if (it == axes.end()) return false;
        *value = it->second;
        return true;
    };
}
// The virtual pad's sticks, both of which have moved.
StickRanges virtualPad() {
    StickRanges r;
    r.x = r.y = r.z = r.rz = {-32768, 32767};
    r.sent = (1u << ABS_X) | (1u << ABS_Y) | (1u << ABS_Z) | (1u << ABS_RZ);
    return r;
}
}  // namespace

// A, the D-pad's right and R2 held as the queue overflows; A and the D-pad are let go in what was dropped.
TEST(NanoSlots, ALostReleaseIsLetGoWhenTheDevicesAreReadAgain) {
    RunnerInput in;
    in.setWritePort(1);
    in.setButton(0, (unsigned)retroPadButton(BTN_A), true);
    in.setButton(0, (unsigned)retroPadButton(KEY_RIGHT), true);
    in.setButton(0, (unsigned)retroPadButton(BTN_TR2), true);
    in.setAnalogButton(0, 13, 0x7000);
    in.releaseAll();
    for (unsigned port = 0; port < 8; port++)
        for (unsigned id = 0; id < 16; id++) {
            EXPECT_EQ(in.button(port, id), 0) << port << " " << id;
            EXPECT_EQ(in.analogButton(port, id), 0) << port << " " << id;
        }
    // The device has R2 down, and the D-pad now up: they go to the port being read, still set.
    in.setButton(0, (unsigned)retroPadButton(BTN_TR2), true);
    padAxesNow(virtualPad(), readerOf({{ABS_HAT0X, 0}, {ABS_HAT0Y, -1}}), in);
    EXPECT_EQ(in.button(1, 13), 1);
    EXPECT_EQ(in.button(1, 4), 1);    // up
    EXPECT_EQ(in.button(1, 7), 0);    // right
    EXPECT_EQ(in.button(1, 8), 0);    // A
    EXPECT_EQ(in.button(0, 4), 0);
    EXPECT_EQ(retroPadButton(KEY_VOLUMEUP), -1);
    EXPECT_EQ(retroPadButton(BTN_MODE), -1);
}

// The left stick back to its middle, the right one pushed full down and held there: no event would follow.
TEST(NanoSlots, AStickLetGoOrHeldDuringLostEventsReadsAsItIsNow) {
    RunnerInput in;
    in.setAnalog(0, 0, 0, -32768);
    in.releaseAll();
    padAxesNow(virtualPad(), readerOf({{ABS_X, 0}, {ABS_Y, 0}, {ABS_Z, 0}, {ABS_RZ, 32767}}), in);
    EXPECT_EQ(in.analog(0, 0, 0), 0);
    EXPECT_EQ(in.analog(0, 1, 0), 0);
    EXPECT_EQ(in.analog(0, 1, 1), 32767);
}

// A pad of 0..255 axes whose ABS_RX sends nothing and stays at 0.
TEST(NanoSlots, AnAxisThatNeverSentAnEventIsNotFullLeft) {
    StickRanges r;
    r.sent = 1u << ABS_X;
    RunnerInput in;
    padAxesNow(r, readerOf({{ABS_X, 0}, {ABS_Y, 0}, {ABS_RX, 0}}), in);
    EXPECT_EQ(in.analog(0, 0, 0), -32768);
    EXPECT_EQ(in.analog(0, 0, 1), 0);
    EXPECT_EQ(in.analog(0, 1, 0), 0);
}

// Controller Enable off: every pad is port 0, and the one read last is at rest.
TEST(NanoSlots, APadAtRestLetsGoOfNothingAnotherPadHolds) {
    RunnerInput in;
    padAxesNow(virtualPad(), readerOf({{ABS_X, 32767}, {ABS_HAT0Y, 1}}), in);
    padAxesNow(virtualPad(), readerOf({{ABS_X, 0}, {ABS_HAT0Y, 0}}), in);
    EXPECT_EQ(in.analog(0, 0, 0), 32767);
    EXPECT_EQ(in.button(0, 5), 1);
}

TEST(NanoSlots, ALostBackReleaseIsNoHold) {
    // Pressed at 1000 ms, let go in what was lost: the hold ends, so 3 s later nothing is cancelled.
    bool wasDown = true;
    int64_t start = 1000;
    backNow(false, 1500, &wasDown, &start);
    EXPECT_FALSE(wasDown);
    EXPECT_EQ(start, 0);
    // The press was lost and it is held: the hold counts from now.
    backNow(true, 5000, &wasDown, &start);
    EXPECT_TRUE(wasDown);
    EXPECT_EQ(start, 5000);
    // Held all along while another device's events were lost: it still ends 3 s after its press.
    backNow(true, 7000, &wasDown, &start);
    EXPECT_TRUE(wasDown);
    EXPECT_EQ(start, 5000);
}

// ---- retro_set_controller_port_device (T-N18) ----

namespace {
std::vector<std::pair<unsigned, unsigned>> gSetCalls;
void fakeSetDevice(unsigned port, unsigned device) { gSetCalls.emplace_back(port, device); }
}  // namespace

TEST(NanoSlots, DeviceTypesAreAppliedOnlyWhereTheyDiffer) {
    gSetCalls.clear();
    const std::vector<unsigned> types{1, 257, 1, 1, 1, 1, 1, 0};   // port 2 a multitap, port 8 none
    EXPECT_EQ(applyDeviceTypes(types, fakeSetDevice), 2u);
    ASSERT_EQ(gSetCalls.size(), 2u);
    EXPECT_EQ(gSetCalls[0], (std::pair<unsigned, unsigned>(1, 257)));
    EXPECT_EQ(gSetCalls[1], (std::pair<unsigned, unsigned>(7, 0)));
    // A chain that sets nothing makes no call at all; neither does a core without the symbol.
    gSetCalls.clear();
    EXPECT_EQ(applyDeviceTypes(std::vector<unsigned>(8, 1), fakeSetDevice), 0u);
    EXPECT_EQ(applyDeviceTypes(types, nullptr), 0u);
    EXPECT_TRUE(gSetCalls.empty());
    // Never past the runner's 8 ports, whatever the vector holds.
    EXPECT_EQ(applyDeviceTypes(std::vector<unsigned>(12, 5), fakeSetDevice), 8u);
}

// ---- the remap chain, by the library name RetroArch names its folders with (review XM2) ----

namespace {
void put(const std::string& path, const std::string& text) {
    std::ofstream(path) << text;
}
std::string identityRaw(const std::string& p) { return p; }
std::string prefixRaw(const std::string& p) { return "/nonexistent-root" + p; }

struct Chain {
    TempDir t{"chain"};
    std::string cfgDir = t / "config";
    std::string remapDir = t / "config/remaps";
    std::string cfg = t / "retroarch.cfg";
    Chain() {
        mkdir(cfgDir.c_str(), 0755);
        mkdir(remapDir.c_str(), 0755);
        put(cfg, "rgui_config_directory = \"" + cfgDir + "\"\n");
    }
    void folder(const std::string& base, const std::string& lib) { mkdir((base + "/" + lib).c_str(), 0755); }
};
}  // namespace

TEST(NanoSlots, ChainFindsTheFoldersByTheLibraryNameNotTheSoName) {
    Chain c;
    c.folder(c.remapDir, "Genesis Plus GX");
    put(c.remapDir + "/Genesis Plus GX/Sonic 3.rmp", "input_libretro_device_p2 = \"1793\"\n");
    // The name the core reports: found.
    std::vector<unsigned> t = runnerDeviceTypes(c.cfg, "Genesis Plus GX", "/roms/md/Sonic 3.md", identityRaw);
    EXPECT_EQ(t[1], 1793u);
    // The .so's name ("genesis_plus_gx", mednafen_psx_hw for Beetle PSX HW): no such folder, RetroPad.
    t = runnerDeviceTypes(c.cfg, "genesis_plus_gx", "/roms/md/Sonic 3.md", identityRaw);
    EXPECT_EQ(t[1], 1u);
}

TEST(NanoSlots, ChainPrefersGameThenFolderThenCoreRemapAndStacksOverrides) {
    Chain c;
    c.folder(c.remapDir, "Snes9x");
    c.folder(c.cfgDir, "Snes9x");
    put(c.remapDir + "/Snes9x/Snes9x.rmp", "input_libretro_device_p1 = \"2\"\ninput_libretro_device_p2 = \"3\"\n");
    put(c.remapDir + "/Snes9x/Super Snes.rmp", "input_libretro_device_p2 = \"4\"\n");
    // Remaps do not stack: the content folder's file replaces the core's.
    std::vector<unsigned> t = runnerDeviceTypes(c.cfg, "Snes9x", "/roms/Super Snes/Game.sfc", identityRaw);
    EXPECT_EQ(t[0], 1u);
    EXPECT_EQ(t[1], 4u);
    // A game's own remap beats both.
    put(c.remapDir + "/Snes9x/Game.rmp", "input_libretro_device_p3 = \"5\"\n");
    t = runnerDeviceTypes(c.cfg, "Snes9x", "/roms/Super Snes/Game.sfc", identityRaw);
    EXPECT_EQ(t[1], 1u);
    EXPECT_EQ(t[2], 5u);
    // Overrides do stack, in rising precedence, on top of retroarch.cfg.
    put(c.cfg, "rgui_config_directory = \"" + c.cfgDir + "\"\ninput_libretro_device_p4 = \"6\"\n");
    put(c.cfgDir + "/Snes9x/Snes9x.cfg", "input_libretro_device_p4 = \"7\"\ninput_libretro_device_p5 = \"8\"\n");
    put(c.cfgDir + "/Snes9x/Game.cfg", "input_libretro_device_p5 = \"9\"\n");
    t = runnerDeviceTypes(c.cfg, "Snes9x", "/roms/Super Snes/Game.sfc", identityRaw);
    EXPECT_EQ(t[3], 7u);
    EXPECT_EQ(t[4], 9u);
}

TEST(NanoSlots, ChainHonoursTheSwitchesAndTheRawPathHook) {
    Chain c;
    c.folder(c.remapDir, "Mesen");
    put(c.remapDir + "/Mesen/Mesen.rmp", "input_libretro_device_p3 = \"257\"\n");
    put(c.cfg, "rgui_config_directory = \"" + c.cfgDir + "\"\nauto_remaps_enable = \"false\"\n");
    EXPECT_EQ(runnerDeviceTypes(c.cfg, "Mesen", "/roms/g.nes", identityRaw)[2], 1u);   // remaps off: RetroPad
    put(c.cfg, "rgui_config_directory = \"" + c.cfgDir + "\"\n");
    EXPECT_EQ(runnerDeviceTypes(c.cfg, "Mesen", "/roms/g.nes", identityRaw)[2], 257u);
    // Every file is opened through the hook (the app-visible path is not what root reads).
    EXPECT_EQ(runnerDeviceTypes(c.cfg, "Mesen", "/roms/g.nes", prefixRaw)[2], 1u);
    // No config at all: RetroPad everywhere, as before this feature.
    EXPECT_EQ(runnerDeviceTypes(c.t / "missing.cfg", "Mesen", "/roms/g.nes", identityRaw),
              std::vector<unsigned>(8, 1));
    // A library name that could leave the folder is never used.
    EXPECT_EQ(runnerDeviceTypes(c.cfg, "../Mesen", "/roms/g.nes", identityRaw)[2], 1u);
}

// The runner session's acknowledgement is bounded and never blocks (review XM5).
TEST(NanoSlots, SessionAckIsBoundedAndEventDriven) {
    using Result = SessionAck::Result;
    SessionAck ack;
    EXPECT_FALSE(ack.pending());
    EXPECT_EQ(ack.step(5, 1000), Result::None);           // nothing pending: a no-op
    ack.start(42, 1000);
    EXPECT_TRUE(ack.pending());
    EXPECT_EQ(ack.step(-1, 1010), Result::None);          // slots_gen has not moved: file not read
    EXPECT_EQ(ack.step(41, 1020), Result::None);          // an older session's line: not our answer
    EXPECT_EQ(ack.step(42, 1030), Result::Acked);
    EXPECT_FALSE(ack.pending());
    EXPECT_EQ(ack.step(42, 5000), Result::None);          // told once, never timed out afterwards
    // A later session's line answers too.
    ack.start(42, 1000);
    EXPECT_EQ(ack.step(43, 1005), Result::Acked);
    // Nobody answers (Controller Enable off, gammapad down): one TimedOut at 300 ms, not before.
    ack.start(7, 1000);
    EXPECT_EQ(ack.step(-1, 1299), Result::None);
    EXPECT_EQ(ack.step(-1, 1300), Result::TimedOut);
    EXPECT_FALSE(ack.pending());
    EXPECT_EQ(ack.step(-1, 1400), Result::None);
    // The answer beats the clock when both are due; a cancel (the runner ended) and seq 0 wait for nothing.
    ack.start(7, 1000);
    EXPECT_EQ(ack.step(7, 2000), Result::Acked);
    ack.start(7, 1000);
    ack.cancel();
    EXPECT_EQ(ack.step(-1, 5000), Result::None);
    ack.start(0, 1000);
    EXPECT_FALSE(ack.pending());
}

// ---- padmerge56 round 3: review X1, NR-1, NR-5/NM-9, NR-6, NR-8 ----

// X1: what Nano's own app launches write, and when the home ends it.
namespace {
// An excerpt of mods/gammapad/players.txt (the rows' shape, `menu` and `standby=` included).
const char* kPlayersText =
        "# comment\n"
        "com.retroarch.aarch64                        8\n"
        "com.joeysretro.joey64                        4      standby=4  # players 1-4 present\n"
        "runner:libretro                              8\n"
        "com.android.tv.settings                      1      menu       # TvSettings\n"
        "org.es_de.frontend                           1      menu\n";
}  // namespace

TEST(NanoSlots, ALaunchWritesTheSessionOfAPlainAppNotOfAMenuApp) {
    EXPECT_EQ(launchSessionTarget("com.joeysretro.joey64", kPlayersText), "com.joeysretro.joey64");
    EXPECT_EQ(launchSessionTarget("com.retroarch.aarch64", kPlayersText), "com.retroarch.aarch64");
    EXPECT_EQ(launchSessionTarget("com.unlisted.app", kPlayersText), "com.unlisted.app");   // unknown: 16 players
    // gammapad never starts a session for a menu app (slotTick: `row.menu`), so Nano does not either:
    // Settings opened over a suspended game must not end that game's session.
    EXPECT_EQ(launchSessionTarget("com.android.tv.settings", kPlayersText), "");
    EXPECT_EQ(launchSessionTarget("org.es_de.frontend", kPlayersText), "");
    // Nothing a property value cannot hold.
    EXPECT_EQ(launchSessionTarget("", kPlayersText), "");
    EXPECT_EQ(launchSessionTarget("runner:libretro", kPlayersText), "");
    EXPECT_EQ(launchSessionTarget("a;b", kPlayersText), "");
    EXPECT_EQ(launchSessionTarget(std::string(65, 'a'), kPlayersText), "");
    // Linux's programs with no Android package (the emulator definitions'): by their id, which may hold
    // '-', with their own rows; nowhere else is '-' a package's.
    const char* linuxRows = "emu:some-app 4 standby=4\nemu:cog 1 menu\n";
    EXPECT_EQ(launchSessionTarget("emu:some-app", linuxRows), "emu:some-app");
    EXPECT_EQ(launchSessionTarget("emu:portmaster", linuxRows), "emu:portmaster");
    EXPECT_EQ(launchSessionTarget("emu:cog", linuxRows), "");
    for (const char* bad : {"emu:", "emu:a;b", "emu:a:b", "emu:a b", "com.foo-bar"})
        EXPECT_EQ(launchSessionTarget(bad, linuxRows), "") << bad;
    // The value gammapad parses: "<seq>;<package>", the seq moving on.
    EXPECT_EQ(nextSessionValue("41;", launchSessionTarget("com.joeysretro.joey64", kPlayersText)),
              "42;com.joeysretro.joey64");
    EXPECT_FALSE(playersRowIsMenu(kPlayersText, "com.joeysretro.joey64"));
    EXPECT_TRUE(playersRowIsMenu(kPlayersText, "org.es_de.frontend"));
    EXPECT_FALSE(playersRowIsMenu("", "org.es_de.frontend"));
}

// The names the readers use are Android's until a platform says otherwise (Linux: externalpads_test.cpp).
TEST(NanoSlots, TheNamesAreGammapadsByDefault) {
    const Names n;
    EXPECT_STREQ(n.slotsFile, kSlotsFile);
    EXPECT_STREQ(n.slotsGen, kSlotsGenProp);
    EXPECT_STREQ(n.playersFile, "/system/etc/gammapad/players.txt");
    EXPECT_STREQ(n.enableKey, kEnableKey);
    EXPECT_STREQ(n.serviceKey, "init.svc.gammapad");
    EXPECT_STREQ(names().slotsFile, kSlotsFile);
}

TEST(NanoSlots, TheHomeEndsAnAppSessionOnlyWhenNoAppIsLeft) {
    // Nano is the home (the DRM home starting, the overlay raised as the launcher): the session of an
    // app it launched ends...
    EXPECT_TRUE(appSessionEndWanted("42;com.joeysretro.joey64", false, ""));
    // ...not while an app is launched,
    EXPECT_FALSE(appSessionEndWanted("42;com.joeysretro.joey64", true, ""));
    // not for the app a quit left running behind the home (a resume keeps its idle slots),
    EXPECT_FALSE(appSessionEndWanted("42;com.joeysretro.joey64", false, "com.joeysretro.joey64"));
    // but another app kept behind the home does not hold this session up,
    EXPECT_TRUE(appSessionEndWanted("42;com.joeysretro.joey64", false, "org.ppsspp.ppsspp"));
    // and there is nothing to end for an ended session, no value, or a runner (its own end path).
    EXPECT_FALSE(appSessionEndWanted("43;", false, ""));
    EXPECT_FALSE(appSessionEndWanted("", false, ""));
    EXPECT_FALSE(appSessionEndWanted("44;runner:libretro", false, ""));
    EXPECT_EQ(sessionTarget("44;runner:libretro"), "runner:libretro");
    EXPECT_TRUE(isRunnerTarget("runner:libretro"));
    EXPECT_FALSE(isRunnerTarget("com.retroarch.aarch64"));
    EXPECT_EQ(nextSessionValue("42;com.joeysretro.joey64", ""), "43;");
}

TEST(NanoSlots, ALaunchWaitsForTheSlotsFilesSessionLineToReachItsSeq) {
    // What the worker polls (Nano waits up to 300 ms for the line to reach ITS seq, not any move).
    const std::string at41 = "boot b\nsession 41\nslot 1 live\n";
    EXPECT_FALSE(slotsAckedSession(at41, 42));
    EXPECT_TRUE(slotsAckedSession(at41, 41));
    EXPECT_TRUE(slotsAckedSession("boot b\nsession 43\n", 42));   // a later session answers too
    EXPECT_FALSE(slotsAckedSession("session 42\n", 42));          // no boot line: not gammapad's file
    EXPECT_FALSE(slotsAckedSession("", 1));
}

TEST(NanoSlots, ALaunchWaitsForAnAnswerOnlyWhileGammapadRuns) {
    EXPECT_TRUE(sessionAnswerExpected(true, "1"));
    EXPECT_TRUE(sessionAnswerExpected(true, ""));        // on where unset
    EXPECT_FALSE(sessionAnswerExpected(true, "0"));      // turned Off since: slots_gen stays until a restart
    EXPECT_FALSE(sessionAnswerExpected(true, "true"));   // stored, and shown Off: the service is stopped
    EXPECT_FALSE(sessionAnswerExpected(false, "1"));     // never published
    EXPECT_FALSE(sessionAnswerExpected(false, "0"));
}

// NR-1: a session written before gammapad started is never acted on by it (it treats a value already
// set at start as an earlier run's); Nano writes it again once the answer window is over.
namespace {
// gammapad's side of section 7.8 as documented: it starts from the session property's current value
// (that seq is never acted on), then acts on each new seq and publishes `session <seq>`.
struct FakeGammapad {
    bool running = false;
    int seed = 0;
    int applied = 0;
    std::string sessionPkg;
    std::string slotsFile;   // "" until it runs
    void start(const std::string& prop) {
        running = true;
        seed = sessionSeqOf(prop);
        publish();
    }
    void tick(const std::string& prop) {
        if (!running) return;
        const int seq = sessionSeqOf(prop);
        if (seq != seed && seq != applied && seq != 0) {
            applied = seq;
            sessionPkg = sessionTarget(prop);
            publish();
        }
    }
    void publish() { slotsFile = "boot b\nsession " + std::to_string(applied) + "\nslot 1 live\n"; }
};
}  // namespace

TEST(NanoSlots, ARunnerSessionWrittenBeforeGammapadStartedIsWrittenAgain) {
    FakeGammapad gp;
    std::string prop = "";
    SessionRetry retry;
    int64_t t = 1000;
    // Quick Resume starts: the session is written; gammapad is not up.
    prop = nextSessionValue(prop, "runner:libretro");
    retry.begin(sessionSeqOf(prop), t);
    EXPECT_TRUE(retry.needsDeadlineCheck());
    // Nothing to read: the file is not there (slotsOk false), nothing is rewritten.
    EXPECT_FALSE(retry.rewrite(false, -1, t + 10));
    // gammapad comes up INSIDE the answer window: it seeds itself from the value and ignores it. A
    // slots_gen move in the window must not rewrite (gammapad may be about to answer).
    t += 100;
    gp.start(prop);
    gp.tick(prop);
    EXPECT_EQ(gp.sessionPkg, "");   // the pre-set value was not acted on: menu context for the runner
    Slots s = parseSlots(gp.slotsFile);
    EXPECT_TRUE(s.ok);
    EXPECT_FALSE(retry.rewrite(s.ok, s.sessionSeq, t));
    // The window ends: one read is due, once.
    EXPECT_FALSE(retry.deadlineDue(t + 199));
    t += 200;
    ASSERT_TRUE(retry.deadlineDue(t));
    EXPECT_FALSE(retry.deadlineDue(t + 1));
    EXPECT_FALSE(retry.needsDeadlineCheck());
    s = parseSlots(gp.slotsFile);
    ASSERT_TRUE(retry.rewrite(s.ok, s.sessionSeq, t));   // gammapad runs and is behind our seq: again
    prop = nextSessionValue(prop, "runner:libretro");
    retry.wrote(sessionSeqOf(prop), t);
    gp.tick(prop);
    EXPECT_EQ(gp.sessionPkg, "runner:libretro");   // acted on this time: slots 2..8 pass
    s = parseSlots(gp.slotsFile);
    EXPECT_FALSE(retry.rewrite(s.ok, s.sessionSeq, t + 5000));   // answered: nothing more
}

TEST(NanoSlots, TheRunnerSessionRewriteIsBounded) {
    SessionRetry retry;
    retry.begin(1, 0);
    int64_t t = 0;
    int writes = 0;
    // A gammapad that never answers (running, stuck behind our seq): three more writes at most.
    for (int i = 0; i < 10; i++) {
        t += 300;
        if (retry.rewrite(true, 0, t)) {
            writes++;
            retry.wrote(retry.seq() + 1, t);
        }
    }
    EXPECT_EQ(writes, SessionRetry::kMaxRewrites);
    // No gammapad (no boot line in a file): never a rewrite, however long it takes.
    SessionRetry none;
    none.begin(1, 0);
    EXPECT_FALSE(none.rewrite(false, -1, 100000));
    // An ended runner writes nothing.
    SessionRetry ended;
    ended.begin(1, 0);
    ended.end();
    EXPECT_FALSE(ended.active());
    EXPECT_FALSE(ended.rewrite(true, 0, 100000));
    EXPECT_FALSE(ended.needsDeadlineCheck());
}

// NR-5 / NM-9: the runner's sticks from each axis's own range, the right stick on ABS_Z/ABS_RZ of a
// bipolar pad.
TEST(NanoSlots, SticksScaleFromTheAxisOwnRange) {
    // The built-in pad's 0..255: rest 128 is 0, the ends the full throw (as before).
    EXPECT_EQ(scaleStick(128, 0, 255), 0);
    EXPECT_EQ(scaleStick(0, 0, 255), -32768);
    EXPECT_EQ(scaleStick(255, 0, 255), 32767);
    // gammapad's virtual pad, -32768..32767: the identity. The old (v - 128) * 256 turned 16384 into
    // (int16_t)0x3F8000 = -32768 (full left for half right) and made rest, 0, -32768 (pinned).
    EXPECT_EQ(scaleStick(0, -32768, 32767), 0);
    EXPECT_EQ(scaleStick(16384, -32768, 32767), 16384);
    EXPECT_EQ(scaleStick(-16384, -32768, 32767), -16384);
    EXPECT_EQ(scaleStick(32767, -32768, 32767), 32767);
    EXPECT_EQ(scaleStick(-32768, -32768, 32767), -32768);
    // Out of range values clamp; a degenerate range is 0.
    EXPECT_EQ(scaleStick(999999, -32768, 32767), 32767);
    EXPECT_EQ(scaleStick(-999999, -32768, 32767), -32768);
    EXPECT_EQ(scaleStick(5, 3, 3), 0);
    // A symmetric -127..127 pad: rest is 0.
    EXPECT_EQ(scaleStick(0, -127, 127), 0);
    EXPECT_EQ(scaleStick(127, -127, 127), 32767);
}

TEST(NanoSlots, TheRightStickOfASlotDeviceIsOnZAndRz) {
    StickRanges slot;   // gammapad's virtual pad: every stick axis -32768..32767, no ABS_RX/ABS_RY
    for (AbsRange* r : {&slot.x, &slot.y, &slot.z, &slot.rz}) { r->min = -32768; r->max = 32767; }
    StickTarget t;
    ASSERT_TRUE(stickEvent(slot, ABS_X, 16384, &t));
    EXPECT_EQ(t.index, 0u); EXPECT_EQ(t.id, 0u); EXPECT_EQ(t.value, 16384);
    ASSERT_TRUE(stickEvent(slot, ABS_Y, -16384, &t));
    EXPECT_EQ(t.index, 0u); EXPECT_EQ(t.id, 1u); EXPECT_EQ(t.value, -16384);
    ASSERT_TRUE(stickEvent(slot, ABS_Z, 32767, &t));    // right stick X: not dead as it was
    EXPECT_EQ(t.index, 1u); EXPECT_EQ(t.id, 0u); EXPECT_EQ(t.value, 32767);
    ASSERT_TRUE(stickEvent(slot, ABS_RZ, -32768, &t));  // right stick Y
    EXPECT_EQ(t.index, 1u); EXPECT_EQ(t.id, 1u); EXPECT_EQ(t.value, -32768);
    EXPECT_FALSE(stickEvent(slot, ABS_HAT0X, 1, &t));
    EXPECT_FALSE(stickEvent(slot, ABS_BRAKE, 100, &t));   // a trigger axis is not a stick
    // The built-in pad (0..255, right stick on ABS_RX/ABS_RY): as before, now exact at the ends.
    StickRanges builtin;
    ASSERT_TRUE(stickEvent(builtin, ABS_RX, 128, &t));
    EXPECT_EQ(t.index, 1u); EXPECT_EQ(t.id, 0u); EXPECT_EQ(t.value, 0);
    ASSERT_TRUE(stickEvent(builtin, ABS_RY, 255, &t));
    EXPECT_EQ(t.id, 1u); EXPECT_EQ(t.value, 32767);
    // A pad whose ABS_Z is a unipolar trigger (0..255) is not given a stick it does not have.
    EXPECT_FALSE(stickEvent(builtin, ABS_Z, 200, &t));
    EXPECT_FALSE(stickEvent(builtin, ABS_RZ, 200, &t));
}

// The menus' steps from a left stick at VALUE on axis CODE of a device with ranges R.
static StickStep menuStep(StickRanges& r, int code, int value) {
    StickTarget t;
    if (!stickEvent(r, code, value, &t)) return StickStep::None;
    return menuStickStep(t.value, code == ABS_X ? &r.pushedX : &r.pushedY);
}

// Controller Enable off: a pad read directly reports its own range, which never reached the 29490 of the
// virtual pad's.
TEST(NanoSlots, AStickOf0To255MovesTheMenusAt90Percent) {
    StickRanges pad;
    pad.x = pad.y = {0, 255};
    EXPECT_EQ(menuStep(pad, ABS_X, 128), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_X, 242), StickStep::None);    // 89%
    EXPECT_EQ(menuStep(pad, ABS_X, 243), StickStep::Plus);    // 90%
    EXPECT_EQ(menuStep(pad, ABS_X, 255), StickStep::None);    // still held: the repeat is the menu's
    EXPECT_EQ(menuStep(pad, ABS_X, 130), StickStep::LetGo);
    EXPECT_EQ(menuStep(pad, ABS_X, 128), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_X, 0), StickStep::Minus);
    EXPECT_EQ(menuStep(pad, ABS_Y, 0), StickStep::Minus);     // up, beside the held left
    EXPECT_EQ(menuStep(pad, ABS_Y, 128), StickStep::LetGo);
}

// An Xbox pad over Bluetooth, 0..65535: its rest, 32768, read as a push to the right and down.
TEST(NanoSlots, AStickOf0To65535RestsInTheMiddle) {
    StickRanges pad;
    pad.x = pad.y = {0, 65535};
    EXPECT_EQ(menuStep(pad, ABS_X, 32768), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_Y, 32768), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_X, 65535), StickStep::Plus);
}

// The virtual pad steps where it always did: past 29490, let go under it.
TEST(NanoSlots, TheVirtualPadsStickMovesTheMenusAsBefore) {
    StickRanges pad;
    pad.x = pad.y = {-32768, 32767};
    EXPECT_EQ(menuStep(pad, ABS_Y, 29490), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_Y, 29491), StickStep::Plus);
    EXPECT_EQ(menuStep(pad, ABS_Y, 29490), StickStep::None);
    EXPECT_EQ(menuStep(pad, ABS_Y, 29489), StickStep::LetGo);
    EXPECT_EQ(menuStep(pad, ABS_Y, -29491), StickStep::Minus);
}

// Two pads, both allowed with Controller Enable off: the one lying still sends its noise all the time.
TEST(NanoSlots, APadAtRestDoesNotEndAnothersPush) {
    StickRanges a, b;
    EXPECT_EQ(menuStep(a, ABS_X, 255), StickStep::Plus);
    EXPECT_EQ(menuStep(b, ABS_X, 129), StickStep::None);
    EXPECT_EQ(menuStep(a, ABS_X, 254), StickStep::None);
    EXPECT_EQ(menuStep(a, ABS_X, 128), StickStep::LetGo);
}

// A finger on the right edge of a 0..719 panel, scaled, would be a full push.
TEST(NanoSlots, ATouchPanelsPositionIsNoStick) {
    StickRanges panel;
    panel.x = {0, 719};
    panel.stick = false;
    EXPECT_EQ(menuStep(panel, ABS_X, 719), StickStep::None);
    EXPECT_EQ(menuStep(panel, ABS_X, 0), StickStep::None);
    StickTarget t;
    EXPECT_FALSE(stickEvent(panel, ABS_X, 719, &t));   // nor the Quick Resume preview's left stick
}

// NR-6: a core asking with the type its port was set to means the RetroPad underneath.
TEST(NanoSlots, AnInputStateWithASubclassDeviceReadsTheUnderlyingDevice) {
    RunnerInput in;
    in.setButton(1, 5, true);                 // port 1 (player 2), RETRO_DEVICE_ID_JOYPAD_L
    in.setAnalog(1, 1, 0, 1234);              // right stick X
    in.setAnalogButton(1, 12, 0x4000);        // L2's pull
    const unsigned kJoypad = 1, kAnalog = 5;
    EXPECT_EQ(in.state(1, kJoypad, 0, 5), 1);
    for (unsigned subclass : {257u, 513u, 769u, 1281u, 1793u}) {   // multitap, Four Score, MD 6B ...
        EXPECT_EQ(in.state(1, subclass, 0, 5), 1) << subclass;
        EXPECT_EQ(in.state(1, subclass, 0, 6), 0) << subclass;
    }
    EXPECT_EQ(in.state(1, kAnalog | 0x100, 1, 0), 1234);
    EXPECT_EQ(in.state(1, kAnalog | 0x100, 2, 12), 0x4000);   // INDEX_ANALOG_BUTTON through a subclass
    EXPECT_EQ(in.state(1, kAnalog, 1, 0), 1234);
    // Another device type (a mouse, 2) reads nothing; a port past the 8 reads nothing.
    EXPECT_EQ(in.state(1, 2, 0, 5), 0);
    EXPECT_EQ(in.state(8, kJoypad, 0, 5), 0);
    // The subclass does not leak into the write side: the core's reads of port 0 stay port 0's.
    EXPECT_EQ(in.state(0, 257, 0, 5), 0);
}

// NR-8: the runner serves the game's multitap core options (and only those) from RetroArch's chain.
TEST(NanoSlots, TheRunnerServesTheGamesMultitapOptionsFromItsOptionsFile) {
    Chain c;
    c.folder(c.cfgDir, "Beetle PSX HW");
    const std::string base = c.cfgDir + "/Beetle PSX HW/";
    const std::string rom = "/roms/psx/Micro Machines V3 (USA).chd";
    // No options file at all: nothing served.
    EXPECT_TRUE(runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", rom, identityRaw)).empty());
    // The core's file.
    put(base + "Beetle PSX HW.opt",
        "beetle_psx_hw_enable_multitap_port1 = \"disabled\"\nbeetle_psx_hw_renderer = \"vulkan\"\n");
    auto v = runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", rom, identityRaw));
    EXPECT_EQ(v["beetle_psx_hw_enable_multitap_port1"], "disabled");
    EXPECT_EQ(v.count("beetle_psx_hw_renderer"), 0u);   // a user's renderer is not served: only the multitap keys
    // The content folder's file replaces the core's (RetroArch reads one file, not a stack).
    put(base + "psx.opt", "pcsx_rearmed_multitap = \"port 2\"\n");
    v = runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", "/roms/psx/Micro Machines V3 (USA).chd", identityRaw));
    EXPECT_EQ(v.count("beetle_psx_hw_enable_multitap_port1"), 0u);
    EXPECT_EQ(v["pcsx_rearmed_multitap"], "port 2");
    // The game's own file, named by the content file's name (the .m3u's for a playlist), beats both.
    put(base + "Micro Machines V3 (USA).opt",
        "beetle_psx_hw_enable_multitap_port1 = \"enabled\"\nbeetle_psx_hw_enable_multitap_port2 = \"enabled\"\n");
    v = runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", rom, identityRaw));
    EXPECT_EQ(v["beetle_psx_hw_enable_multitap_port1"], "enabled");
    EXPECT_EQ(v["beetle_psx_hw_enable_multitap_port2"], "enabled");
    EXPECT_EQ(v.count("pcsx_rearmed_multitap"), 0u);
    // A multi-disc game launched through its playlist: the files are named by the .m3u.
    put(base + "Tales of Destiny II (USA).opt", "beetle_psx_hw_enable_multitap_port1 = \"enabled\"\n");
    v = runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", "/roms/psx/Tales of Destiny II (USA).m3u", identityRaw));
    EXPECT_EQ(v["beetle_psx_hw_enable_multitap_port1"], "enabled");
    // game_specific_options off: only the core's file (RetroArch reads no game or folder file then).
    put(c.cfg, "rgui_config_directory = \"" + c.cfgDir + "\"\ngame_specific_options = \"false\"\n");
    v = runnerOptionValues(runnerOptionsText(c.cfg, "Beetle PSX HW", rom, identityRaw));
    EXPECT_EQ(v["beetle_psx_hw_enable_multitap_port1"], "disabled");
    EXPECT_EQ(v.count("beetle_psx_hw_enable_multitap_port2"), 0u);
    // The library name picks the folder, and one that could leave it is never used.
    EXPECT_EQ(runnerOptionsText(c.cfg, "../Beetle PSX HW", rom, identityRaw), "");
    // The raw-path hook (FUSE-free reads) applies to every file read, as in the device-type chain.
    EXPECT_EQ(runnerOptionsText(c.cfg, "Beetle PSX HW", rom, prefixRaw), "");
}

TEST(NanoSlots, EveryOptionKeyTheMultitapTableWritesIsServedByTheRunner) {
    // The table (THIMSY_MULTITAP_TABLE, set by the host runner): each core option key a row writes is
    // in kRunnerOptionKeys, so Quick Resume plugs the same adapter RetroArch will.
    const char* path = getenv("THIMSY_MULTITAP_TABLE");
    if (!path) GTEST_SKIP() << "THIMSY_MULTITAP_TABLE is not set";
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(text.empty());
    std::set<std::string> served;
    for (const char* k : kRunnerOptionKeys) served.insert(k);
    // Every key under an "options" object: `"options": {` then `"key": "value"` pairs until `}`.
    size_t pos = 0, rows = 0;
    std::set<std::string> written;
    while ((pos = text.find("\"options\": {", pos)) != std::string::npos) {
        pos += 12;
        const size_t end = text.find('}', pos);
        ASSERT_NE(end, std::string::npos);
        const std::string body = text.substr(pos, end - pos);
        for (size_t k = body.find('"'); k != std::string::npos && k < body.size();) {
            const size_t k2 = body.find('"', k + 1);
            if (k2 == std::string::npos) break;
            written.insert(body.substr(k + 1, k2 - k - 1));
            const size_t v1 = body.find('"', k2 + 1);   // the value's quotes
            const size_t v2 = v1 == std::string::npos ? v1 : body.find('"', v1 + 1);
            if (v2 == std::string::npos) break;
            k = body.find('"', v2 + 1);
        }
        rows++;
    }
    EXPECT_GT(rows, 100u);
    for (const std::string& key : written) EXPECT_TRUE(served.count(key)) << key << " is written but not served";
}

// X7: the slots file's format line. A reader that does not know the file's format does not read it.
TEST(NanoSlots, ARefusesAFileOfANewerFormat) {
    // gammapad writes "format 1" second; no line at all is format 1 (the first writers).
    Slots s = parseSlots("boot b\nformat 1\nsession 3\nmerge 1\n");
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.format, 1);
    EXPECT_TRUE(parseSlots("boot b\nsession 3\nmerge 1\n").ok);
    // A higher number, or one that is not a number: not ok, whatever else the file says.
    EXPECT_FALSE(parseSlots("boot b\nformat 2\nsession 3\nmerge 1\npad 7 1 ext auto rumble 045e:0b13:0517 - Pad\n").ok);
    EXPECT_FALSE(parseSlots("boot b\nformat 12\n").ok);
    EXPECT_FALSE(parseSlots("boot b\nformat x\n").ok);
    // New data on lines of its own does not break an older reader.
    s = parseSlots("boot b\nformat 1\npadx 7 new data\npad 7 1 ext auto rumble 045e:0b13:0517 - Pad\n");
    EXPECT_TRUE(s.ok);
    ASSERT_EQ(s.members.size(), 1u);
    EXPECT_EQ(s.members[0].id, 7);
}
