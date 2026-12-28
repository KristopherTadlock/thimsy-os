// NanoFirstPad.h: who has the hotkeys Nano takes itself while Controller Enable is off. The same states are
// PhoneWindowManager's in tests/fixtures/device_keys/player_one.json.

#include <gtest/gtest.h>

#include "NanoFirstPad.h"

using namespace android::nanofirstpad;

namespace {
Node node(int fd, int order, int player, bool external, unsigned model, const char* name, const char* unit) {
    Node n;
    n.fd = fd;
    n.order = order;
    n.player = player;
    n.external = external;
    n.model = model;
    n.name = name;
    n.unit = unit;
    return n;
}
const Node kKeys = node(3, 0, 0, false, 0x00010001, "gpio-keys", "gpio-keys");
const Node kBuiltIn = node(4, 1, -1, false, 0x484b1101, "retrogame_joypad", "");
const Node kXbox = node(5, 5, -1, true, 0x045e0b13, "Xbox Wireless Controller", "aa:aa");
const Node kXbox2 = node(6, 6, -1, true, 0x045e0b13, "Xbox Wireless Controller", "bb:bb");
const Node k8BitDo = node(7, 7, -1, true, 0x2dc83106, "8BitDo Ultimate Wireless", "usb-1.2");
const Node k8BitDoKeys = node(8, 8, 0, true, 0x2dc83106, "8BitDo Ultimate Wireless Keyboard", "usb-1.2");
const Node kKeyboard = node(9, 9, 0, true, 0x046dc33f, "Keyboard", "usb-1.3");
}  // namespace

TEST(FirstPad, TheHandheldAndTheFirstControllerArePlayer1s) {
    FirstPad p;
    p.update({kXbox2, kKeyboard, kKeys, kXbox, kBuiltIn}, true);   // in any order
    for (int own : {kKeys.fd, kBuiltIn.fd, kXbox.fd, kKeyboard.fd}) EXPECT_FALSE(p.guest(own)) << own;
    EXPECT_TRUE(p.guest(kXbox2.fd));
}

TEST(FirstPad, MergeControllersOffLeavesTheHandheldAlone) {
    FirstPad p;
    p.update({kKeys, kBuiltIn, kXbox}, false);
    EXPECT_TRUE(p.guest(kXbox.fd));
    EXPECT_FALSE(p.guest(kBuiltIn.fd));
    p.update({kKeys, kBuiltIn, kXbox}, true);   // switched on
    EXPECT_FALSE(p.guest(kXbox.fd));
}

TEST(FirstPad, TheFirstOneLeavesAndComesBack) {
    FirstPad p;
    p.update({kBuiltIn, kXbox, kXbox2}, true);
    p.update({kBuiltIn, kXbox2}, true);
    EXPECT_TRUE(p.guest(kXbox2.fd));   // nobody moves up
    Node back = kXbox;
    back.fd = 11;
    back.order = 12;
    p.update({kBuiltIn, kXbox2, back}, true);
    EXPECT_FALSE(p.guest(back.fd));
    EXPECT_TRUE(p.guest(kXbox2.fd));
}

TEST(FirstPad, AControllerConnectedBeforeTheHandheldsOwnCounts) {
    FirstPad p;
    Node late = kBuiltIn;
    late.order = 20;
    p.update({kXbox, kXbox2, late}, true);
    EXPECT_FALSE(p.guest(kXbox.fd));
    EXPECT_TRUE(p.guest(kXbox2.fd));
}

TEST(FirstPad, AControllersOtherNodesAreItsOwn) {
    FirstPad p;
    p.update({kBuiltIn, kXbox, k8BitDo, k8BitDoKeys}, true);
    EXPECT_TRUE(p.guest(k8BitDo.fd));
    EXPECT_TRUE(p.guest(k8BitDoKeys.fd));   // its Home button may be on this one
    FirstPad q;
    q.update({kBuiltIn, k8BitDo, k8BitDoKeys}, true);
    EXPECT_FALSE(q.guest(k8BitDo.fd));
    EXPECT_FALSE(q.guest(k8BitDoKeys.fd));
    // A second pad node, named after the first.
    const Node wii = node(20, 5, -1, true, 0x057e0306, "Nintendo Wii Remote", "cc:cc");
    const Node classic = node(21, 6, -1, true, 0x057e0306, "Nintendo Wii Remote Classic Controller", "cc:cc");
    FirstPad r;
    r.update({kBuiltIn, wii, classic}, true);
    EXPECT_FALSE(r.guest(wii.fd));
    EXPECT_FALSE(r.guest(classic.fd));
}

TEST(FirstPad, TwoOnOneReceiverAreTwo) {
    const Node one = node(20, 5, -1, true, 0x045e0719, "Xbox 360 Wireless Receiver", "usb-1.1");
    const Node two = node(21, 6, -1, true, 0x045e0719, "Xbox 360 Wireless Receiver", "usb-1.1");
    FirstPad p;
    p.update({kBuiltIn, one, two}, true);
    EXPECT_FALSE(p.guest(one.fd));
    EXPECT_TRUE(p.guest(two.fd));
}

TEST(FirstPad, NobodyIsLockedOutWhereNoBuiltInPadIsKnown) {
    FirstPad p;
    p.update({kKeys, kXbox, kXbox2}, false);
    EXPECT_FALSE(p.guest(kXbox.fd));
    EXPECT_FALSE(p.guest(kXbox2.fd));
}

TEST(FirstPad, WhichNodesAreExternal) {
    EXPECT_TRUE(externalNode(BUS_USB, 0x045e, 0x028e));
    EXPECT_TRUE(externalNode(BUS_BLUETOOTH, 0x045e, 0x0b13));
    EXPECT_FALSE(externalNode(BUS_HOST, 1, 1));
    EXPECT_FALSE(externalNode(BUS_USB, 0x484b, 0x1101));   // the built-in pad
    EXPECT_EQ(unitOf("aa:aa", "usb-1.2/input0"), "aa:aa");
    EXPECT_EQ(unitOf("", "usb-1.2/input0"), "usb-1.2");
    EXPECT_EQ(unitOf("", ""), "");
}
