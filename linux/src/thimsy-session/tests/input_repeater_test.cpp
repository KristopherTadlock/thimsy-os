// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Input devices that join or leave, told to the running programs (core/InputRepeater.h;
// CU-ARCD-PAD-MENUS-4), and the group they are sent to (io/Netlink.h's openUdevSink).
#include "core/InputRepeater.h"

#include <linux/netlink.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/Netlink.h"

using namespace thimsy;
using namespace thimsy::session;
using Env = InputRepeater::Env;

namespace {

// The uevent files the kernel writes for these devices (EV, KEY, REL and ABS as hexadecimal longs).
const Env kPaddMouse = {{"PRODUCT", "6/5448/4/1"}, {"NAME", "\"Thimsy Mouse\""}, {"PROP", "0"},
                        {"EV", "7"}, {"KEY", "70000 0 0 0 0"}, {"REL", "103"}};
const Env kKeyboard = {{"PROP", "0"}, {"EV", "120013"}, {"KEY", "1000000000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe"}};
const Env kTouch = {{"PROP", "2"}, {"EV", "b"}, {"KEY", "400 0 0 0 0 0"}, {"ABS", "260800000000003"}};
// BTN_SOUTH to BTN_THUMBR with two sticks: a controller's own node, or padd's.
const Env kPad = {{"PROP", "0"}, {"EV", "20000b"}, {"KEY", "7fff000000000000 0 0 0 0"}, {"ABS", "3003f"}};

Uevent event(const std::string& action, const std::string& node = "event7", const std::string& parent = "input12") {
    Uevent ev;
    ev.action = action;
    ev.devpath = "/devices/virtual/input/" + parent + "/" + node;
    ev.subsystem = "input";
    ev.devname = "input/" + node;
    ev.env = {{"ACTION", action}, {"DEVPATH", ev.devpath}, {"SUBSYSTEM", "input"}, {"DEVNAME", ev.devname},
              {"MAJOR", "13"}, {"MINOR", "71"}, {"SEQNUM", "4711"}};
    ev.seqnum = 4711;
    return ev;
}

Uevent parsed(const std::string& msg) {
    Uevent out;
    std::string err;
    EXPECT_TRUE(parseUevent(msg.data(), msg.size(), &out, &err)) << err;
    return out;
}

}  // namespace

TEST(InputRepeater, AMouseIsToldOnceItsNodeMayBeOpened) {
    InputRepeater r;
    r.added(event("add"), kPaddMouse);
    EXPECT_EQ(r.ready("input/event8"), "");   // another node
    const std::string msg = r.ready("input/event7");
    EXPECT_EQ(msg.substr(0, msg.find('\0')), "add@/devices/virtual/input/input12/event7");
    EXPECT_EQ(msg.back(), '\0');
    const Uevent ev = parsed(msg);
    EXPECT_EQ(ev.action, "add");
    EXPECT_EQ(ev.subsystem, "input");
    EXPECT_EQ(ev.devname, "input/event7");
    EXPECT_EQ(ev.seqnum, 4711u);
    EXPECT_EQ(ev.get("EV"), "7");
    EXPECT_EQ(ev.get("KEY"), "70000 0 0 0 0");
    EXPECT_EQ(ev.get("REL"), "103");
    EXPECT_EQ(ev.get("NAME"), "");   // the capabilities alone
    EXPECT_EQ(r.ready("input/event7"), "");   // once
}

// The removed device is no longer in sysfs, so the message brings what was read as it came.
TEST(InputRepeater, ARemovalBringsTheCapabilitiesToo) {
    InputRepeater r;
    r.added(event("add"), kPaddMouse);
    r.ready("input/event7");
    const Uevent ev = parsed(r.removed(event("remove")));
    EXPECT_EQ(ev.action, "remove");
    EXPECT_EQ(ev.get("KEY"), "70000 0 0 0 0");
    EXPECT_EQ(r.removed(event("remove")), "");
}

TEST(InputRepeater, OneThatLeavesBeforeItWasOpenedIsNotToldAsNew) {
    InputRepeater r;
    r.added(event("add"), kPaddMouse);
    EXPECT_NE(r.removed(event("remove")), "");   // nobody has it: the programs ignore this one
    EXPECT_EQ(r.ready("input/event7"), "");
}

TEST(InputRepeater, KeyboardsAndTouchScreensAreToldToo) {
    for (const Env& device : {kKeyboard, kTouch}) {
        InputRepeater r;
        r.added(event("add"), device);
        EXPECT_EQ(parsed(r.ready("input/event7")).get("EV"), device.at("EV"));
    }
}

TEST(InputRepeater, AControllerIsLeftOut) {
    EXPECT_TRUE(InputRepeater::isJoystick(kPad));
    for (const Env& other : {kPaddMouse, kKeyboard, kTouch, Env{}}) EXPECT_FALSE(InputRepeater::isJoystick(other));
    // Buttons without an axis are not a joystick to libudev-zero, nor is a touch screen with Select.
    EXPECT_FALSE(InputRepeater::isJoystick({{"EV", "3"}, {"KEY", "7fff000000000000 0 0 0 0"}}));
    EXPECT_FALSE(InputRepeater::isJoystick({{"EV", "b"}, {"KEY", "400 400000000000000 0 0 0 0"}}));
    InputRepeater r;
    r.added(event("add"), kPad);
    EXPECT_EQ(r.ready("input/event7"), "");
    EXPECT_EQ(r.removed(event("remove")), "");
    r.present("input/event7", kPad);
    EXPECT_EQ(r.removed(event("remove")), "");
}

TEST(InputRepeater, ADeviceFromBeforeIsToldOnlyAsItLeaves) {
    InputRepeater r;
    r.present("input/event7", kPaddMouse);
    EXPECT_EQ(r.ready("input/event7"), "");
    EXPECT_NE(r.removed(event("remove")), "");
}

TEST(InputRepeater, OnlyEventNodesWithADevice) {
    for (const char* no : {"input/mouse0", "input/js0", "input/event", "input/event7x", "event7", "", "uinput"}) {
        EXPECT_FALSE(InputRepeater::isEventNode(no)) << no;
    }
    EXPECT_TRUE(InputRepeater::isEventNode("input/event0"));
    InputRepeater r;
    r.added(event("add", "mouse0"), kPaddMouse);
    EXPECT_EQ(r.ready("input/mouse0"), "");
    r.added(event("add"), {});   // gone again before its file was read
    EXPECT_EQ(r.ready("input/event7"), "");
    Uevent block = event("add");
    block.subsystem = "block";
    r.added(block, kPaddMouse);
    EXPECT_EQ(r.ready("input/event7"), "");
}

// The number of a device that left, without its removal having been read, belongs to the new one.
TEST(InputRepeater, ANodeNumberUsedAgainIsTheNewDevice) {
    InputRepeater r;
    r.added(event("add"), kPaddMouse);
    r.ready("input/event7");
    r.added(event("add", "event7", "input13"), kKeyboard);
    EXPECT_EQ(parsed(r.ready("input/event7")).get("EV"), "120013");
    r.added(event("add", "event7", "input14"), kPad);
    EXPECT_EQ(r.removed(event("remove", "event7", "input14")), "");
}

TEST(InputRepeater, AMessageWithoutANumberStillHasOne) {
    InputRepeater r;
    Uevent ev = event("add");
    ev.env.erase("SEQNUM");
    r.added(ev, kPaddMouse);
    EXPECT_NE(r.ready("input/event7").find(std::string("\0SEQNUM=0\0", 10)), std::string::npos);
}

TEST(UdevSink, FakeHardwareWritesARecord) {
    char dir[] = "/tmp/thimsy-udevsink-XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const std::string path = std::string(dir) + "/udev";
    InputRepeater r;
    r.added(event("add"), kPaddMouse);
    std::string err;
    auto sink = openTextSink(path);
    ASSERT_TRUE(sink->send(r.ready("input/event7"), &err)) << err;
    ASSERT_TRUE(sink->send(r.removed(event("remove")), &err)) << err;
    FILE* f = fopen(path.c_str(), "r");
    ASSERT_NE(f, nullptr);
    std::string text(4096, '\0');
    text.resize(fread(&text[0], 1, text.size(), f));
    fclose(f);
    std::vector<Uevent> out;
    parseTextUevents(&text, &out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].action, "add");
    EXPECT_EQ(out[1].get("REL"), "103");
    unlink(path.c_str());
    rmdir(dir);
}

// The real group, in a network namespace of the test's own: a listener as libudev-zero's gets the
// message as it was sent, from a sender it does not refuse (udev_monitor.c's nl_groups test). Exit 77:
// this system gives no such namespace.
TEST(UdevSink, AListenerOfUdevsGroupHearsIt) {
    const pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        if (unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) _exit(77);
        std::string err;
        auto sink = openUdevSink(&err);
        if (!sink) _exit(77);
        const std::string body("add@/devices/x\0ACTION=add\0", 26);
        if (!sink->send(body, &err)) _exit(2);   // nobody listens: not a failure
        const int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
        struct sockaddr_nl sa;
        memset(&sa, 0, sizeof sa);
        sa.nl_family = AF_NETLINK;
        sa.nl_groups = kUdevGroup;
        if (fd < 0 || bind(fd, reinterpret_cast<struct sockaddr*>(&sa), sizeof sa) != 0) _exit(3);
        if (!sink->send(body, &err)) _exit(4);
        char buf[256];
        struct sockaddr_nl from;
        socklen_t len = sizeof from;
        memset(&from, 0, sizeof from);
        const ssize_t n = recvfrom(fd, buf, sizeof buf, 0, reinterpret_cast<struct sockaddr*>(&from), &len);
        if (n != static_cast<ssize_t>(body.size()) || memcmp(buf, body.data(), body.size()) != 0) _exit(5);
        if (from.nl_groups == 0 || (from.nl_groups == 1 && from.nl_pid != 0)) _exit(6);
        _exit(0);
    }
    int st = 0;
    ASSERT_EQ(waitpid(pid, &st, 0), pid);
    ASSERT_TRUE(WIFEXITED(st));
    if (WEXITSTATUS(st) == 77) {
        printf("no network namespace here: not tried\n");
        return;
    }
    EXPECT_EQ(WEXITSTATUS(st), 0);
}
