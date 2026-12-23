// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Who may read and write each evdev node (core/InputNodes.h; ROOT-ORDERS-5): hardware, padd's pads,
// keys and mouse, a port's own device, a headset's buttons, and padd's list (thimsy/input_devices.h).
#include "core/InputNodes.h"

#include <stdlib.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "session_sys_fake.h"
#include "thimsy/atomic_file.h"

using namespace thimsy;
using namespace thimsy::session;
using sessionsys_test::FakeServices;
using thimsy::padd::DeviceKind;
using thimsy::padd::InputDeviceList;

namespace {

constexpr Ms kNow = 1000;

InputNode hw(const std::string& event, const std::string& input) { return {event, input, false}; }
InputNode virt(const std::string& event, const std::string& input) { return {event, input, true}; }

// The mode a node of this use gets from the image's own rule (root:input 0640, input = 104).
NodeAction acted(NodeUse use, gid_t uinput = 106) {
    NodeAction a{"input/event9", 0, 104, 0640};
    EXPECT_TRUE(InputNodes::actionFor(use, uinput, &a));
    return a;
}

}  // namespace

TEST(InputDevices, TheListIsWrittenAndReadBack) {
    const InputDeviceList list = {{"input5", DeviceKind::Pad}, {"input6", DeviceKind::Keys}, {"input12", DeviceKind::Mouse}};
    const std::string text = thimsy::padd::inputDevicesText(list);
    EXPECT_EQ(text, "input12 mouse\ninput5 pad\ninput6 keys\n");
    EXPECT_EQ(thimsy::padd::parseInputDevices(text), list);
    EXPECT_TRUE(thimsy::padd::parseInputDevices("").empty());
    // A device whose name padd could not read is not listed, so it stays closed to games.
    EXPECT_EQ(thimsy::padd::inputDevicesText({{"", DeviceKind::Pad}}), "");
}

TEST(InputDevices, ALineOfAnotherFormIsNoDevice) {
    for (const char* bad : {"input5", "input5 pad ", "input5  pad", "input5 Pad", "event5 pad", "input pad",
                            "input5x pad", "input5 joystick", " input5 pad", "input5 pad\r"}) {
        EXPECT_TRUE(thimsy::padd::parseInputDevices(std::string(bad) + "\n").empty()) << bad;
    }
    // The last line needs no newline, and a bad line hides none of the others.
    EXPECT_EQ(thimsy::padd::parseInputDevices("junk\ninput5 pad").size(), 1u);
}

TEST(InputNodes, HardwareIsReadAndWrittenByNobody) {
    InputNodes n;
    n.setPortRuns(true);   // even then
    n.update({hw("event0", "input0")}, kNow, false);
    EXPECT_EQ(n.use("event0"), NodeUse::Read);
    const NodeAction a = acted(NodeUse::Read);
    EXPECT_EQ(a.gid, 104u);
    EXPECT_EQ(a.mode, 0640u);
}

TEST(InputNodes, PaddsPadIsWrittenByGamesAndItsKeysAreNot) {
    InputNodes n;
    n.setPortRuns(true);
    n.setListed({{"input5", DeviceKind::Pad}, {"input6", DeviceKind::Keys}, {"input7", DeviceKind::Mouse}});
    n.update({virt("event5", "input5"), virt("event6", "input6"), virt("event7", "input7")}, kNow, false);
    EXPECT_EQ(n.use("event5"), NodeUse::Pad);
    EXPECT_EQ(n.use("event6"), NodeUse::Read);   // Thimsy Keys: its Volume and Power are the session's
    EXPECT_EQ(n.use("event7"), NodeUse::Read);
    const NodeAction a = acted(NodeUse::Pad);
    EXPECT_EQ(a.gid, 104u);
    EXPECT_EQ(a.mode, 0660u);
}

// Every player has a device of their own (SLOTS-1): a game reads each, and plays force feedback on it, also
// beside a port's keyboard and while a launch that is kept waits behind another.
TEST(InputNodes, EveryPlayersDeviceIsAGamesToWrite) {
    InputDeviceList list = {{"input40", DeviceKind::Keys}, {"input41", DeviceKind::Mouse}};
    std::vector<InputNode> nodes = {virt("event40", "input40"), virt("event41", "input41")};
    for (int p = 1; p <= 16; ++p) {
        const std::string n = std::to_string(p);
        list["input" + n] = DeviceKind::Pad;
        nodes.push_back(virt("event" + n, "input" + n));
    }
    // As padd writes it and the session reads it.
    const InputDeviceList read = thimsy::padd::parseInputDevices(thimsy::padd::inputDevicesText(list));
    ASSERT_EQ(read.size(), 18u);
    InputNodes n;
    n.setListed(read);
    n.update(nodes, kNow, false);
    n.setPortRuns(true);
    nodes.push_back(virt("event50", "input50"));   // a port's own, whatever it calls itself
    n.update(nodes, kNow + 1, true);
    for (int p = 1; p <= 16; ++p) {
        EXPECT_EQ(n.use("event" + std::to_string(p)), NodeUse::Pad) << p;
    }
    EXPECT_EQ(n.use("event40"), NodeUse::Read);
    EXPECT_EQ(n.use("event41"), NodeUse::Read);
    EXPECT_EQ(n.use("event50"), NodeUse::Foreign);
    // A player whose device went and one who joined during the launch.
    InputDeviceList later = read;
    later.erase("input16");
    later["input60"] = DeviceKind::Pad;
    nodes.push_back(virt("event60", "input60"));
    n.update(nodes, kNow + 2, false);
    EXPECT_EQ(n.use("event60"), NodeUse::Unsure);   // to read at once, to write once padd names it
    n.setListed(later);
    n.update(nodes, kNow + 3, false);
    EXPECT_EQ(n.use("event60"), NodeUse::Pad);
    EXPECT_EQ(n.use("event2"), NodeUse::Pad);
}

TEST(InputNodes, APortsDeviceIsThePortsAlone) {
    InputNodes n;
    n.setPortRuns(true);
    n.update({virt("event8", "input8")}, kNow, false);
    // While padd's list may still name it: the port reads it at once (a game that looks for keyboards
    // once, as it starts, must find gptokeyb's), and nobody writes it.
    EXPECT_EQ(n.use("event8"), NodeUse::Unsure);
    NodeAction early = acted(NodeUse::Unsure);
    EXPECT_EQ(early.gid, 106u);
    EXPECT_EQ(early.mode, 0640u);
    early = acted(NodeUse::Unsure, 0);
    EXPECT_EQ(early.gid, 0u);
    EXPECT_EQ(early.mode, 0600u);
    EXPECT_EQ(n.nextDeadline(), kNow + InputNodes::kListWaitMs);
    n.update({virt("event8", "input8")}, kNow + InputNodes::kListWaitMs, false);
    EXPECT_EQ(n.use("event8"), NodeUse::Foreign);
    EXPECT_EQ(n.nextDeadline(), kNever);
    NodeAction a = acted(NodeUse::Foreign);
    EXPECT_EQ(a.gid, 106u);   // group uinput, which Nano is not in
    EXPECT_EQ(a.mode, 0660u);
    // An image with no such group: root's own.
    a = acted(NodeUse::Foreign, 0);
    EXPECT_EQ(a.gid, 0u);
    EXPECT_EQ(a.mode, 0600u);
}

TEST(InputNodes, APadConnectedDuringAPortIsPaddsOnceListed) {
    InputNodes n;
    n.setPortRuns(true);
    n.update({virt("event8", "input8")}, kNow, false);
    EXPECT_EQ(n.use("event8"), NodeUse::Unsure);
    n.setListed({{"input8", DeviceKind::Pad}});
    n.update({virt("event8", "input8")}, kNow + 3, false);
    EXPECT_EQ(n.use("event8"), NodeUse::Pad);
    EXPECT_EQ(n.nextDeadline(), kNever);
    // Even when the list came after the wait.
    InputNodes late;
    late.setPortRuns(true);
    late.update({virt("event8", "input8")}, kNow, true);
    EXPECT_EQ(late.use("event8"), NodeUse::Foreign);
    late.setListed({{"input8", DeviceKind::Pad}});
    late.update({virt("event8", "input8")}, kNow + 1000, false);
    EXPECT_EQ(late.use("event8"), NodeUse::Pad);
}

TEST(InputNodes, AHeadsetsButtonsAreReadUnlessAPortRuns) {
    // BlueZ makes the remote-control device through uinput as well.
    InputNodes n;
    n.update({virt("event9", "input9")}, kNow, false);
    EXPECT_EQ(n.use("event9"), NodeUse::Later);   // no port: nobody's while padd may list it
    NodeAction a{"input/event9", 0, 104, 0640};
    EXPECT_FALSE(InputNodes::actionFor(NodeUse::Later, 106, &a));
    n.update({virt("event9", "input9")}, kNow + InputNodes::kListWaitMs, false);
    EXPECT_EQ(n.use("event9"), NodeUse::Read);
    // A port that starts later does not take it.
    n.setPortRuns(true);
    n.update({virt("event9", "input9")}, kNow + 5000, false);
    EXPECT_EQ(n.use("event9"), NodeUse::Read);
    // Connected while a port runs: nobody's until the port has ended, then read.
    n.update({virt("event9", "input9"), virt("event10", "input10")}, kNow + 6000, true);
    EXPECT_EQ(n.use("event10"), NodeUse::Foreign);
    n.setPortRuns(false);
    n.update({virt("event9", "input9"), virt("event10", "input10")}, kNow + 7000, false);
    EXPECT_EQ(n.use("event10"), NodeUse::Read);
}

TEST(InputNodes, AReusedEventNumberIsAnotherDevice) {
    InputNodes n;
    n.setListed({{"input5", DeviceKind::Pad}});
    n.update({virt("event5", "input5")}, kNow, false);
    ASSERT_EQ(n.use("event5"), NodeUse::Pad);
    // padd ended; a port's device got its node number. The old list does not make it a pad.
    n.setPortRuns(true);
    n.update({virt("event5", "input40")}, kNow + 10, true);
    EXPECT_EQ(n.use("event5"), NodeUse::Foreign);
    // A known device that went does not speak for the next one in its place either.
    InputNodes k;
    k.update({virt("event3", "input3")}, kNow, true);
    ASSERT_EQ(k.use("event3"), NodeUse::Read);
    k.setPortRuns(true);
    k.update({}, kNow + 1, false);
    k.update({virt("event3", "input41")}, kNow + 2, true);
    EXPECT_EQ(k.use("event3"), NodeUse::Foreign);
}

TEST(InputNodes, WithNoListAPadIsReadOnly) {
    // padd wrote none (its folder could not be trusted): the pads still play, without rumble.
    InputNodes n;
    n.update({virt("event5", "input5")}, kNow, true);
    EXPECT_EQ(n.use("event5"), NodeUse::Read);
    // A node nobody has looked at yet is not read.
    EXPECT_EQ(n.use("event77"), NodeUse::Later);
}

TEST(InputNodes, SysfsTellsAVirtualDeviceFromARealOne) {
    FakeServices services;
    const std::string sys = services.root() + "/sys";
    ASSERT_TRUE(makeDirs(sys + "/class/input"));
    auto node = [&](const std::string& event, const std::string& dir) {
        ASSERT_TRUE(makeDirs(sys + dir));
        ASSERT_EQ(symlink((sys + dir).c_str(), (sys + "/class/input/" + event).c_str()), 0);
    };
    node("event0", "/devices/platform/gpio-keys/input/input0/event0");
    node("event5", "/devices/virtual/input/input5/event5");
    node("event11", "/devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11");   // a Bluetooth pad
    ASSERT_TRUE(makeDirs(sys + "/class/input/mouse0"));
    InputNode n = inputNode(services.sysfs(), "event5");
    EXPECT_TRUE(n.isVirtual);
    EXPECT_EQ(n.input, "input5");
    n = inputNode(services.sysfs(), "event0");
    EXPECT_FALSE(n.isVirtual);
    EXPECT_EQ(n.input, "input0");
    n = inputNode(services.sysfs(), "event11");
    EXPECT_FALSE(n.isVirtual);
    EXPECT_EQ(n.input, "input20");
    n = inputNode(services.sysfs(), "event99");
    EXPECT_FALSE(n.isVirtual);
    EXPECT_EQ(n.input, "");
    EXPECT_EQ(inputNodes(services.sysfs()).size(), 3u);
}
