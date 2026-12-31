// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// USB file transfer's rules (core/UsbGadget.h; mtp_plan.md M4): the cable from extcon and the UDC,
// device.json's gadget block, the sixteen slots and which drive takes which, the messages a slot
// change needs, umtprd.conf, the hashed serial, and the connection's life: after Nano's first
// frame, one responder per connection, the bind window, the back-off, unplug, chargers and sleep.
#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "core/UsbGadget.h"
#include "gtest/gtest.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session::usb;
using thimsy::session::Ms;

namespace {

json::Value parsed(const std::string& text) {
    json::Value v;
    EXPECT_TRUE(json::parse(text, &v)) << text;
    return v;
}

std::string volume(const std::string& id, const std::string& kind, bool boot, const std::string& state = "mounted",
                   bool ro = false, const std::string& ownership = "") {
    return "{\"id\":\"" + id + "\",\"state\":\"" + state + "\",\"path\":\"/storage/" + id + "\",\"kind\":\"" + kind +
           "\",\"boot_disk\":" + (boot ? "true" : "false") + ",\"read_only\":" + (ro ? "true" : "false") +
           (ownership.empty() ? "" : ",\"ownership\":\"" + ownership + "\"") + "}";
}

std::vector<Drive> drives(const std::vector<std::string>& vols) {
    std::string text = "{\"version\":1,\"volumes\":[";
    for (size_t i = 0; i < vols.size(); ++i) text += (i ? "," : "") + vols[i];
    return mountedDrives(parsed(text + "]}"));
}

}  // namespace

TEST(UsbCable, ExtconLines) {
    Cable c = Cable::Dcp;
    ASSERT_TRUE(extconCable("USB=1\nUSB-HOST=0\nSDP=1\nCDP=0\nDCP=0\n", &c));
    EXPECT_EQ(c, Cable::Sdp);
    ASSERT_TRUE(extconCable("USB=1\nCDP=1\n", &c));
    EXPECT_EQ(c, Cable::Cdp);
    ASSERT_TRUE(extconCable("USB=0\nDCP=1\n", &c));   // a charger, whatever else is set
    EXPECT_EQ(c, Cable::Dcp);
    ASSERT_TRUE(extconCable("USB=1\n", &c));           // a PHY that reports USB alone
    EXPECT_EQ(c, Cable::Sdp);
    ASSERT_TRUE(extconCable("USB=0\nUSB-HOST=0\nSDP=0\n", &c));
    EXPECT_EQ(c, Cable::None);
    // Not the device port's: a jack, the host port's.
    EXPECT_FALSE(extconCable("HEADPHONE=1\nMICROPHONE=0\n", &c));
    EXPECT_FALSE(extconCable("USB-HOST=1\n", &c));
    EXPECT_FALSE(extconCable("", &c));
    EXPECT_TRUE(isComputer(Cable::Sdp));
    EXPECT_TRUE(isComputer(Cable::Cdp));
    EXPECT_FALSE(isComputer(Cable::Dcp));
    EXPECT_FALSE(isComputer(Cable::None));
}

TEST(UsbCable, TheUdcState) {
    EXPECT_EQ(udcCable("not attached\n"), Cable::None);
    EXPECT_EQ(udcCable(""), Cable::None);
    EXPECT_EQ(udcCable("powered"), Cable::Sdp);
    EXPECT_EQ(udcCable("configured\n"), Cable::Sdp);
}

TEST(UsbDevice, TheGadgetBlock) {
    Gadget g;
    std::string why;
    ASSERT_TRUE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"extcon",
                                     "max_speed":"high-speed"}}})"),
                           &g, &why))
        << why;
    EXPECT_EQ(g.udc, "fcc00000.usb");
    EXPECT_EQ(g.cable, "extcon");
    EXPECT_EQ(g.maxSpeed, "high-speed");
    // The schema's defaults.
    ASSERT_TRUE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"musb-hdrc.2.auto"}}})"), &g, &why));
    EXPECT_EQ(g.cable, "extcon");
    EXPECT_EQ(g.maxSpeed, "high-speed");

    EXPECT_FALSE(gadgetFrom(parsed("{}"), &g, &why));
    EXPECT_NE(why.find("no usb.gadget"), std::string::npos);
    EXPECT_FALSE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"../../x"}}})"), &g, &why));
    EXPECT_FALSE(gadgetFrom(parsed(R"({"usb":{"gadget":{}}})"), &g, &why));
    EXPECT_FALSE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"a.usb","role":"host"}}})"), &g, &why));
    EXPECT_NE(why.find("only peripheral"), std::string::npos);
    EXPECT_FALSE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"a.usb","cable":"typec"}}})"), &g, &why));
    EXPECT_FALSE(gadgetFrom(parsed(R"({"usb":{"gadget":{"udc":"a.usb","max_speed":"warp"}}})"), &g, &why));
}

TEST(UsbSlots, SixteenFixedSlots) {
    ASSERT_EQ(slots().size(), 16u);
    EXPECT_STREQ(slots()[0].name, "Game card");
    EXPECT_EQ(slotPath(0), "/run/thimsy/mtp/game");
    EXPECT_STREQ(slots()[1].name, "SD card");
    EXPECT_STREQ(slots()[4].name, "SD card 4");
    EXPECT_STREQ(slots()[5].name, "USB drive 1");
    EXPECT_EQ(slotPath(15), "/run/thimsy/mtp/usb11");
    int sd = 0, usb = 0;
    for (const SlotDef& s : slots()) {
        if (s.kind == SlotKind::Sd) ++sd;
        if (s.kind == SlotKind::Usb) ++usb;
    }
    EXPECT_EQ(sd, 4);
    EXPECT_EQ(usb, 11);
}

TEST(UsbSlots, OnlyMountedDrivesAreOffered) {
    const std::vector<Drive> d = drives({volume("AAAA-0001", "sd", true), volume("BBBB-0002", "sd", false, "checking"),
                                         volume("CCCC-0003", "usb", false, "ejected"),
                                         volume("DDDD-0004", "usb", false, "duplicate"), volume("", "usb", false)});
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0].id, "AAAA-0001");
    EXPECT_EQ(slotKindFor(d[0]), SlotKind::Game);
    // A path outside /storage is never bound.
    std::vector<Drive> bad = mountedDrives(parsed(R"({"volumes":[{"id":"X","state":"mounted","path":"/etc"}]})"));
    EXPECT_TRUE(bad.empty());
}

TEST(UsbSlots, ADrivesBlockDeviceIsReadFromVolumesJson) {
    const std::vector<Drive> d = mountedDrives(parsed(
        R"({"volumes":[{"id":"A","state":"mounted","path":"/storage/A","dev":"/dev/mmcblk1p6"},)"
        R"({"id":"B","state":"mounted","path":"/storage/B","dev":"/dev/../etc/x"},)"
        R"({"id":"C","state":"mounted","path":"/storage/C"}]})"));
    ASSERT_EQ(d.size(), 3u);
    EXPECT_EQ(d[0].dev, "/dev/mmcblk1p6");
    EXPECT_EQ(d[1].dev, "");
    EXPECT_EQ(d[2].dev, "");
}

TEST(UsbSlots, EachKindTakesTheLowestFreeSlotAndKeepsIt) {
    SlotTable t;
    std::vector<std::string> unplaced;
    auto ch = t.update(drives({volume("G", "sd", true), volume("S1", "sd", false), volume("S2", "sd", false),
                               volume("U1", "usb", false), volume("V1", "virtio", false)}),
                       &unplaced);
    EXPECT_TRUE(unplaced.empty());
    EXPECT_EQ(ch.size(), 5u);
    EXPECT_EQ(t.at(0).id, "G");
    EXPECT_EQ(t.at(1).id, "S1");
    EXPECT_EQ(t.at(2).id, "S2");
    EXPECT_EQ(t.at(5).id, "U1");
    EXPECT_EQ(t.at(6).id, "V1");
    const uint64_t u1 = t.at(5).gen;

    // U1 stays; S1 goes; a new USB drive takes usb3 (usb1 and usb2 are taken).
    ch = t.update(drives({volume("G", "sd", true), volume("S2", "sd", false), volume("U1", "usb", false),
                          volume("V1", "virtio", false), volume("U2", "usb", false)}));
    ASSERT_EQ(ch.size(), 2u);
    EXPECT_EQ(ch[0].slot, 1u);              // the emptying first
    EXPECT_EQ(ch[0].before.id, "S1");
    EXPECT_TRUE(ch[0].after.empty());
    EXPECT_EQ(ch[1].slot, 7u);
    EXPECT_EQ(ch[1].after.id, "U2");
    EXPECT_EQ(t.at(5).gen, u1);
    EXPECT_TRUE(t.at(1).empty());

    // A new SD partition fills the freed "SD card" slot.
    ch = t.update(drives({volume("G", "sd", true), volume("S2", "sd", false), volume("S3", "sd", false),
                          volume("U1", "usb", false), volume("V1", "virtio", false), volume("U2", "usb", false)}));
    ASSERT_EQ(ch.size(), 1u);
    EXPECT_EQ(ch[0].slot, 1u);
    EXPECT_EQ(ch[0].after.id, "S3");
}

TEST(UsbSlots, AFullKindLeavesTheDriveOut) {
    SlotTable t;
    std::vector<std::string> vols;
    for (int i = 0; i < 12; ++i) vols.push_back(volume("U" + std::to_string(i), "usb", false));
    std::vector<std::string> unplaced;
    t.update(drives(vols), &unplaced);
    ASSERT_EQ(unplaced.size(), 1u);
    EXPECT_EQ(unplaced[0], "U11");
    // U3 goes: the waiting drive takes its slot (usb4).
    vols.erase(vols.begin() + 3);
    unplaced.clear();
    auto ch = t.update(drives(vols), &unplaced);
    EXPECT_TRUE(unplaced.empty());
    ASSERT_EQ(ch.size(), 1u);   // one change: the slot went from U3 to U11
    EXPECT_EQ(ch[0].slot, 8u);
    EXPECT_EQ(ch[0].before.id, "U3");
    EXPECT_EQ(ch[0].after.id, "U11");
}

TEST(UsbSlots, ARemountedDriveIsANewFilling) {
    SlotTable t;
    t.update(drives({volume("U", "usb", false)}));
    const uint64_t first = t.at(5).gen;
    auto ch = t.update(drives({volume("U", "usb", false, "mounted", true)}));   // now read-only
    ASSERT_EQ(ch.size(), 1u);
    EXPECT_EQ(ch[0].before.gen, first);
    EXPECT_NE(ch[0].after.gen, first);
    EXPECT_TRUE(t.at(5).readOnly);
}

// A card pulled and put in again unseen reads the same in volumes.json; its new mount is a new filling
// in the same slot, and the other drives keep theirs.
TEST(UsbSlots, ADriveMountedAnewAtTheSamePathIsANewFilling) {
    SlotTable t;
    const std::vector<Drive> d = drives({volume("G", "sd", true), volume("S", "sd", false)});
    t.update(d);
    const uint64_t game = t.at(0).gen, card = t.at(1).gen;
    std::array<bool, kSlotCount> replaced{};
    replaced[1] = true;
    const auto ch = t.update(d, nullptr, replaced);
    ASSERT_EQ(ch.size(), 1u);
    EXPECT_EQ(ch[0].slot, 1u);
    EXPECT_EQ(ch[0].before.gen, card);
    EXPECT_EQ(ch[0].after.id, "S");
    EXPECT_NE(ch[0].after.gen, card);
    EXPECT_EQ(t.at(0).gen, game);
}

// OA-29: an ext4 drive the session mounted read-only for nano (no decision yet, declined, or a
// filesystem that went read-only) has "read_only" false in volumes.json, since the device is
// writable. Its slot was writable all the same: the bind's remount set no read-only flag.
TEST(UsbSlots, ADriveReadOnlyForNanoIsReadOnlyForTheComputer) {
    const std::vector<Drive> d =
        drives({volume("A", "usb", false, "mounted", false, "needs_decision"), volume("B", "usb", false, "mounted", false, "declined"),
                volume("C", "usb", false, "mounted", false, "fs_error"), volume("D", "usb", false, "mounted", false, "nano"),
                volume("E", "usb", false, "mounted", false, "idmapped"), volume("F", "usb", false),
                volume("G", "usb", false, "mounted", true)});
    ASSERT_EQ(d.size(), 7u);
    EXPECT_TRUE(d[0].readOnly);
    EXPECT_TRUE(d[1].readOnly);
    EXPECT_TRUE(d[2].readOnly);
    EXPECT_FALSE(d[3].readOnly);
    EXPECT_FALSE(d[4].readOnly);
    EXPECT_FALSE(d[5].readOnly);
    EXPECT_TRUE(d[6].readOnly);

    // take-ownership makes it writable for Nano: a new filling, so the slot is bound again writable.
    SlotTable t;
    t.update(drives({volume("A", "usb", false, "mounted", false, "needs_decision")}));
    EXPECT_TRUE(t.at(5).readOnly);
    const uint64_t first = t.at(5).gen;
    auto ch = t.update(drives({volume("A", "usb", false, "mounted", false, "nano")}));
    ASSERT_EQ(ch.size(), 1u);
    EXPECT_NE(ch[0].after.gen, first);
    EXPECT_FALSE(t.at(5).readOnly);
}

TEST(UsbSlots, TheMessagesASlotChangeNeeds) {
    SlotTable t;
    t.update(drives({volume("G", "sd", true)}));
    SlotSync s;
    s.started(t.gens());
    EXPECT_TRUE(s.pending().empty());

    t.update(drives({volume("G", "sd", true), volume("U", "usb", false)}));
    s.want(t.gens());
    auto m = s.pending();
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "mount:USB drive 1");   // unquoted: uMTP compares the name with strcmp
    s.sent(m[0]);
    EXPECT_TRUE(s.inStep());

    t.update(drives({volume("G", "sd", true), volume("U2", "usb", false)}));   // another drive in usb1
    s.want(t.gens());
    m = s.pending();
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "unmount:USB drive 1");
    s.sent(m[0]);
    m = s.pending();
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "mount:USB drive 1");
    s.sent(m[0]);
    EXPECT_TRUE(s.inStep());

    t.update(drives({volume("G", "sd", true)}));
    s.want(t.gens());
    m = s.pending();
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "unmount:USB drive 1");
    EXPECT_LE(m[0].text.size() + 1, 128u);   // uMTP's message size
}

TEST(UsbConf, TheResponderConfig) {
    std::array<bool, kSlotCount> filled{};
    filled[0] = true;
    filled[5] = true;
    ConfInfo info;
    info.product = "Kris's \"ARC\" #1";
    info.serial = "0123456789ABCDEF";
    info.version = "0.4.0";
    const std::string c = renderConf(info, filled);
    EXPECT_NE(c.find("loop_on_disconnect 0\n"), std::string::npos);
    EXPECT_NE(c.find("storage \"/run/thimsy/mtp/game\" \"Game card\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(c.find("storage \"/run/thimsy/mtp/sd\" \"SD card\" \"rw,removable,notmounted\"\n"), std::string::npos);
    EXPECT_NE(c.find("storage \"/run/thimsy/mtp/usb1\" \"USB drive 1\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(c.find("storage \"/run/thimsy/mtp/usb11\" \"USB drive 11\" \"rw,removable,notmounted\"\n"),
              std::string::npos);
    size_t storages = 0;
    for (size_t p = c.find("\nstorage "); p != std::string::npos; p = c.find("\nstorage ", p + 1)) ++storages;
    EXPECT_EQ(storages, 16u);
    EXPECT_NE(c.find("manufacturer \"Thimsy\"\n"), std::string::npos);
    EXPECT_NE(c.find("product \"Kris's ARC 1\"\n"), std::string::npos);   // no quote or # in a value
    EXPECT_NE(c.find("serial \"0123456789ABCDEF\"\n"), std::string::npos);
    EXPECT_NE(c.find("firmware_version \"0.4.0\"\n"), std::string::npos);
    EXPECT_NE(c.find("usb_functionfs_mode 0x1\n"), std::string::npos);
    EXPECT_NE(c.find("usb_dev_path \"/run/thimsy/usb/ffs/ep0\"\n"), std::string::npos);
    EXPECT_NE(c.find("usb_epint_path \"/run/thimsy/usb/ffs/ep3\"\n"), std::string::npos);
    EXPECT_NE(c.find("usb_vendor_id 0x1D6B\n"), std::string::npos);
    EXPECT_NE(c.find("usb_product_id 0x0100\n"), std::string::npos);
    // nano-144 mtpjam-4: no fsync per file.
    EXPECT_EQ(c.find("sync_when_close"), std::string::npos);

    // A filled slot whose drive is read-only is offered read-only; the flag of an empty slot is not
    // used (its line stays as it was: the drive that fills it later is not known yet).
    std::array<bool, kSlotCount> readOnly{};
    readOnly[5] = true;
    readOnly[6] = true;
    const std::string r = renderConf(info, filled, readOnly);
    EXPECT_NE(r.find("storage \"/run/thimsy/mtp/game\" \"Game card\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(r.find("storage \"/run/thimsy/mtp/usb1\" \"USB drive 1\" \"ro,removable\"\n"), std::string::npos);
    EXPECT_NE(r.find("storage \"/run/thimsy/mtp/usb2\" \"USB drive 2\" \"rw,removable,notmounted\"\n"), std::string::npos);

    const std::string bare = renderConf(ConfInfo(), {});
    EXPECT_NE(bare.find("product \"Thimsy\"\n"), std::string::npos);
    EXPECT_EQ(bare.find("serial \""), std::string::npos);
}

// The responder runs as Nano's user, so Nano's transfer watch can read its threads' io counts
// (/proc shows them to the same user only) and FunctionFS's files must be that user's.
TEST(UsbDevice, FunctionFsIsMountedForTheRespondersUser) {
    EXPECT_TRUE(kRunAsNano);
    EXPECT_EQ(ffsMountData(true, 1000, 1000), "uid=1000,gid=1000");
    EXPECT_EQ(ffsMountData(kRunAsNano, kNanoUid, kNanoGid), "uid=1000,gid=1000");
    EXPECT_EQ(ffsMountData(false, 1000, 1000), "");   // root's: the kernel's defaults
}

TEST(UsbConf, StringsFitUmtpsParser) {
    EXPECT_EQ(confString("a\"b#c\nd\te"), "abcde");
    EXPECT_EQ(confString(""), "");
    std::string longName;
    for (int i = 0; i < 70; ++i) longName += "\xc3\xa9";   // é, two bytes
    const std::string cut = confString(longName);
    EXPECT_LE(cut.size(), 126u);
    EXPECT_EQ(cut.size() % 2, 0u);   // cut at a whole character
}

TEST(UsbConf, TheSerialIsAHash) {
    const std::string a = serialFor("c3d9b8674f4b94f6\n");
    EXPECT_EQ(a.size(), 16u);
    EXPECT_EQ(a.find_first_not_of("0123456789ABCDEF"), std::string::npos);
    EXPECT_EQ(a, serialFor(std::string("c3d9b8674f4b94f6") + '\0'));   // the device tree's NUL
    EXPECT_NE(a, serialFor("c3d9b8674f4b94f7"));
    EXPECT_EQ(a.find("c3d9"), std::string::npos);
    EXPECT_EQ(a, "F01D8ECA70FDE889");   // written out: another value makes every unit new to its computers
    EXPECT_EQ(serialFor(""), "");
    EXPECT_EQ(serialFor(" \n"), "");
}

TEST(UsbConnection, TheBackOff) {
    EXPECT_EQ(retryDelay(1), 1000);
    EXPECT_EQ(retryDelay(2), 2000);
    EXPECT_EQ(retryDelay(3), 5000);
    EXPECT_EQ(retryDelay(4), 10000);
    EXPECT_EQ(retryDelay(5), 30000);
    EXPECT_EQ(retryDelay(40), 30000);
}

namespace {

// A connection driven to "connected" at t.
struct Conn {
    Connection c{true};
    Ms t = 1000;

    std::vector<Act> take() { return c.take(); }
    void up() {
        c.setReady(t);
        c.setCable(Cable::Sdp, t);
        EXPECT_EQ(take(), (std::vector<Act>{Act::StartResponder}));
        c.started(500, t);
        t += kBindFirstMs;
        c.tick(t);
        EXPECT_EQ(take(), (std::vector<Act>{Act::Bind}));
        c.bindDone(BindResult::Ok, t);
        c.setUdcState("configured\n", t);
        EXPECT_EQ(c.state(), "connected");
    }
};

}  // namespace

TEST(UsbConnection, NothingBeforeNanosFirstFrame) {
    Connection c(true);
    c.setCable(Cable::Sdp, 0);
    EXPECT_TRUE(c.take().empty());
    EXPECT_EQ(c.state(), "connecting");   // due once Nano has drawn
    c.setReady(10);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));

    Connection none(false);   // no gadget: never
    none.setReady(0);
    none.setCable(Cable::Sdp, 0);
    EXPECT_TRUE(none.take().empty());
}

TEST(UsbConnection, OneResponderThenTheBindIsRetriedWhileBusy) {
    Connection c(true);
    c.setReady(0);
    EXPECT_EQ(c.state(), "unplugged");
    c.setCable(Cable::Cdp, 1000);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
    c.started(500, 1000);
    EXPECT_EQ(c.responder(), 500);
    EXPECT_EQ(c.nextDeadline(), 1000 + kBindFirstMs);
    c.tick(1050);
    EXPECT_TRUE(c.take().empty());
    c.tick(1100);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Bind}));
    c.bindDone(BindResult::Busy, 1100);   // umtprd has not written its descriptors yet
    EXPECT_EQ(c.nextDeadline(), 1200);
    c.tick(1200);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Bind}));
    c.bindDone(BindResult::Ok, 1200);
    EXPECT_EQ(c.state(), "connecting");
    c.setUdcState("addressed", 1300);
    EXPECT_EQ(c.state(), "connecting");
    c.setUdcState("configured", 1400);
    EXPECT_EQ(c.state(), "connected");
    EXPECT_TRUE(c.configured());
    c.setUdcState("suspended", 1500);   // the computer sleeps: no messages until it is back
    EXPECT_FALSE(c.configured());
}

TEST(UsbConnection, ABindThatNeverTakesFails) {
    Connection c(true);
    c.setReady(0);
    c.setCable(Cable::Sdp, 0);
    c.take();
    c.started(500, 0);
    Ms t = kBindFirstMs;
    for (; t < kBindWindowMs; t += kBindRetryMs) {
        c.tick(t);
        ASSERT_EQ(c.take(), (std::vector<Act>{Act::Bind}));
        c.bindDone(BindResult::Busy, t);
    }
    c.tick(t);
    c.take();
    c.bindDone(BindResult::Busy, t);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StopResponder}));   // never bound: nothing to unbind
    EXPECT_EQ(c.state(), "failed:bind");
    EXPECT_EQ(c.responder(), 0);
    // Tried again after the back-off.
    c.tick(t + 999);
    EXPECT_TRUE(c.take().empty());
    c.tick(t + 1000);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
}

TEST(UsbConnection, UnplugAndChargers) {
    Conn k;
    k.up();
    k.c.setCable(Cable::None, k.t);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder, Act::BumpSerial}));
    EXPECT_EQ(k.c.state(), "unplugged");
    EXPECT_EQ(k.c.responder(), 0);
    k.c.setCable(Cable::Dcp, k.t);
    EXPECT_TRUE(k.take().empty());
    EXPECT_EQ(k.c.state(), "charger");
    k.c.setCable(Cable::Sdp, k.t);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::StartResponder}));   // a fresh responder per connection
}

TEST(UsbConnection, AResponderThatEndsIsStartedAgain) {
    Conn k;
    k.up();
    k.c.exited(499, k.t);   // not ours
    EXPECT_TRUE(k.take().empty());
    k.c.exited(500, k.t);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::Unbind, Act::BumpSerial}));
    EXPECT_EQ(k.c.state(), "failed:responder");
    k.c.tick(k.t + retryDelay(1));
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::StartResponder}));
    k.c.started(0, k.t + retryDelay(1));   // it could not even start
    EXPECT_EQ(k.c.state(), "failed:start");
    EXPECT_EQ(k.c.nextDeadline(), k.t + retryDelay(1) + retryDelay(2));
}

// The likeliest failure on a new unit: the responder ends at its start, or the kernel refuses the bind.
TEST(UsbConnection, AFailureBeforeTheBindIsTriedAgainToo) {
    Connection c(true);
    c.setReady(0);
    c.setCable(Cable::Sdp, 0);
    c.take();
    c.started(500, 0);
    c.exited(500, 50);   // never bound: nothing to unbind, no connection to report
    EXPECT_TRUE(c.take().empty());
    EXPECT_EQ(c.state(), "failed:responder");
    c.tick(50 + retryDelay(1));
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));

    c.started(501, 2000);
    c.tick(2000 + kBindFirstMs);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Bind}));
    c.bindDone(BindResult::Error, 2100);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StopResponder}));
    EXPECT_EQ(c.state(), "failed:bind");
    EXPECT_EQ(c.nextDeadline(), 2100 + retryDelay(2));

    // Unplugged and plugged in again: tried at once, and the back-off starts over.
    c.setCable(Cable::None, 2200);
    EXPECT_EQ(c.state(), "unplugged");
    EXPECT_EQ(c.nextDeadline(), session::kNever);
    c.setCable(Cable::Sdp, 2300);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
    c.started(-1, 2300);
    EXPECT_EQ(c.state(), "failed:start");
    EXPECT_EQ(c.nextDeadline(), 2300 + retryDelay(1));
}

TEST(UsbConnection, TransferOnRetriesAFailureNowAndKeepsAConnection) {
    Conn k;
    k.up();
    k.c.transferOn(k.t);   // Nano's row, or Nano started again: the computer keeps its session
    EXPECT_TRUE(k.take().empty());
    EXPECT_EQ(k.c.state(), "connected");
    k.c.exited(500, k.t);
    k.take();
    k.c.transferOn(k.t + 10);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::StartResponder}));
}

TEST(UsbConnection, SleepEndsTheConnectionAndWakeStartsAnother) {
    Conn k;
    k.up();
    k.c.sleep(k.t);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder, Act::BumpSerial}));
    EXPECT_FALSE(k.c.active());
    k.c.setCable(Cable::Sdp, k.t);   // nothing starts while asleep
    EXPECT_TRUE(k.take().empty());
    k.c.wake(k.t + 5000);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::StartResponder}));
}

TEST(UsbConnection, TheSessionsStopEndsIt) {
    Conn k;
    k.up();
    k.c.stop(k.t);
    EXPECT_EQ(k.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder, Act::BumpSerial}));
    k.c.setCable(Cable::Sdp, k.t);
    EXPECT_TRUE(k.take().empty());
}

TEST(UsbConnection, ALongConnectionResetsTheBackOff) {
    Conn k;
    k.up();
    k.c.exited(500, k.t + 10);   // a quick failure: first back-off
    k.take();
    Ms t = k.t + 10 + retryDelay(1);
    k.c.tick(t);
    k.take();
    k.c.started(501, t);
    k.c.tick(t + kBindFirstMs);
    k.take();
    k.c.bindDone(BindResult::Ok, t + kBindFirstMs);
    k.c.exited(501, t + kBindFirstMs + kSteadyMs);   // after a minute: the back-off starts over
    k.take();
    EXPECT_EQ(k.c.nextDeadline(), t + kBindFirstMs + kSteadyMs + retryDelay(1));
}

// ---- What a session that restarts finds (W40-D8d) ------------------------------------------------

TEST(UsbKept, RenderAndParse) {
    SlotTable t;
    Drive card{"9602-C755", "/storage/9602-C755", "sd", true, false};
    Drive stick{"AAAA-0001", "/storage/AAAA-0001", "usb", false, true};
    t.update({card, stick});
    std::array<uint64_t, kSlotCount> bound{}, have{};
    bound[0] = t.at(0).gen;
    bound[5] = t.at(5).gen;
    have[0] = bound[0];       // shown
    have[2] = 77;             // a drive no longer bound, still shown
    const std::string text = renderKept(t, bound, have);
    EXPECT_EQ(text,
              "0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n"
              "2\t0\tstale\t0\t-\t-\n"
              "5\t1\tnone\t1\tAAAA-0001\t/storage/AAAA-0001\n");
    const std::vector<KeptSlot> k = parseKept(text);
    ASSERT_EQ(k.size(), 3u);
    EXPECT_EQ(k[0].slot, 0u);
    EXPECT_TRUE(k[0].bound);
    EXPECT_EQ(k[0].shown, KeptSlot::Shown::Same);
    EXPECT_EQ(k[0].id, "9602-C755");
    EXPECT_FALSE(k[1].bound);
    EXPECT_EQ(k[1].shown, KeptSlot::Shown::Stale);
    EXPECT_TRUE(k[2].readOnly);
    EXPECT_EQ(k[2].shown, KeptSlot::Shown::None);
    EXPECT_EQ(k[2].path, "/storage/AAAA-0001");
}

TEST(UsbKept, BadLinesAreLeftOut) {
    const std::vector<KeptSlot> k = parseKept(
        "16\t1\tsame\t0\tX\t/storage/X\n"          // no such slot
        "1\t1\tsame\t0\tX\t/data/X\n"              // outside /storage
        "1\t1\tsame\t0\tX\t/storage/../etc\n"      // climbs out
        "1\t2\tsame\t0\tX\t/storage/X\n"           // bound is 0 or 1
        "1\t1\tmaybe\t0\tX\t/storage/X\n"          // shown is none, same or stale
        "2\t0\tnone\t0\t-\t-\n"                    // nothing to keep
        "x\t1\tsame\t0\tX\t/storage/X\n"
        "3\t1\tsame\t0\tX\n"                       // a field short
        "4\t1\tsame\t0\tY\t/storage/Y");           // no newline at the end: still a line
    ASSERT_EQ(k.size(), 1u);
    EXPECT_EQ(k[0].slot, 4u);
    EXPECT_EQ(k[0].id, "Y");
}

TEST(UsbKept, SeedGivesNewGenerationsAndSlotOfFindsTheDrive) {
    SlotTable t;
    const uint64_t g = t.seed(5, "AAAA-0001", "/storage/AAAA-0001", false);
    EXPECT_NE(g, 0u);
    EXPECT_EQ(t.slotOf("AAAA-0001"), 5u);
    EXPECT_EQ(t.slotOf("nope"), kSlotCount);
    // A drive that is still mounted keeps the seeded slot.
    Drive stick{"AAAA-0001", "/storage/AAAA-0001", "usb", false, false};
    Drive other{"BBBB-0002", "/storage/BBBB-0002", "usb", false, false};
    const std::vector<SlotTable::Change> c = t.update({other, stick});
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].slot, 6u);
    EXPECT_EQ(t.at(5).gen, g);
}

TEST(UsbConnection, AnAdoptedConnectionIsUp) {
    Connection c(true);
    c.adopt(4242, 1000);
    EXPECT_EQ(c.responder(), 4242);
    EXPECT_TRUE(c.take().empty());
    EXPECT_EQ(c.state(), "connecting");
    c.setUdcState("configured", 1000);
    EXPECT_EQ(c.state(), "connected");
    c.setCable(Cable::Sdp, 1000);
    EXPECT_TRUE(c.take().empty());   // kept
    c.setCable(Cable::None, 1100);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder, Act::BumpSerial}));
    Connection unsupported(false);
    unsupported.adopt(4242, 1000);
    EXPECT_EQ(unsupported.responder(), 0);
}

TEST(UsbCable, TheExtconThatShowsACableIsTheOneRead) {
    const std::string hostPort = "USB=0\nUSB-HOST=1\n";
    const std::string devicePort = "USB=1\nUSB-HOST=0\nSDP=1\n";
    // The host port's is listed first and has a USB line: the first one alone would hide the cable.
    EXPECT_EQ(pickExtcon({"HEADPHONE=1\n", hostPort, devicePort}), devicePort);
    EXPECT_EQ(pickExtcon({devicePort, hostPort}), devicePort);
    // No cable anywhere: the first with a USB device-side line.
    EXPECT_EQ(pickExtcon({"HEADPHONE=1\n", hostPort, "USB=0\nSDP=0\n"}), hostPort);
    EXPECT_EQ(pickExtcon({"HEADPHONE=1\n", "USB-HOST=1\n"}), "");
    EXPECT_EQ(pickExtcon({}), "");
}

// usb.gadget.cable "udc": the UDC reads "not attached" until a gadget is bound, so the gadget is
// bound first and the cable is read after.
TEST(UsbConnection, AUdcCableSourceBindsBeforeAnyCable) {
    Connection c(true, true);
    c.setCable(udcCable("not attached"), 0);
    EXPECT_TRUE(c.take().empty());   // not before Nano's first frame
    EXPECT_EQ(c.state(), "unplugged");
    c.setReady(10);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
    EXPECT_EQ(c.state(), "unplugged");
    c.started(500, 10);
    c.setCable(udcCable("not attached"), 50);   // the poll, still nothing bound
    EXPECT_TRUE(c.take().empty());
    c.tick(10 + kBindFirstMs);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Bind}));
    c.bindDone(BindResult::Ok, 110);
    // Bound and waiting: nothing ends it, however long.
    c.setCable(udcCable("not attached"), 5000);
    c.setUdcState("not attached", 5000);
    c.tick(5000);
    EXPECT_TRUE(c.take().empty());
    EXPECT_EQ(c.state(), "unplugged");
    EXPECT_EQ(c.responder(), 500);
    // A computer.
    c.setCable(udcCable("powered"), 6000);
    c.setUdcState("powered", 6000);
    EXPECT_EQ(c.state(), "connecting");
    c.setCable(udcCable("configured"), 7000);
    c.setUdcState("configured", 7000);
    EXPECT_EQ(c.state(), "connected");
    EXPECT_TRUE(c.take().empty());
}

TEST(UsbConnection, AUdcCableSourceStartsAFreshConnectionAfterAHostLeft) {
    Connection c(true, true);
    c.setReady(0);
    c.take();
    c.started(500, 0);
    c.tick(kBindFirstMs);
    c.take();
    c.bindDone(BindResult::Ok, kBindFirstMs);
    c.setCable(Cable::Sdp, 1000);
    c.setUdcState("configured", 1000);
    ASSERT_EQ(c.state(), "connected");
    // The host goes: the connection ends as at any unplug, and the next responder waits until
    // the old one has had its second to close ep0.
    c.setCable(udcCable("not attached"), 2000);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder, Act::BumpSerial}));
    EXPECT_EQ(c.state(), "unplugged");
    EXPECT_EQ(c.nextDeadline(), 2000 + kUdcRestartMs);
    c.setCable(udcCable("not attached"), 2500);
    EXPECT_TRUE(c.take().empty());
    c.setCable(udcCable("not attached"), 2000 + kUdcRestartMs);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
    // That one, never seen by a host, ends at sleep with no news for Nano's serial.
    c.started(501, 3000);
    c.tick(3000 + kBindFirstMs);
    c.take();
    c.bindDone(BindResult::Ok, 3100);
    c.sleep(4000);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Unbind, Act::StopResponder}));
    c.setCable(udcCable("not attached"), 5000);
    EXPECT_TRUE(c.take().empty());   // asleep
    c.wake(5000);
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
}

TEST(UsbConnection, AUdcCableSourcesResponderThatEndsIsStartedAgainAfterTheBackOff) {
    Connection c(true, true);
    c.setReady(0);
    c.take();
    c.started(500, 0);
    c.tick(kBindFirstMs);
    c.take();
    c.bindDone(BindResult::Ok, kBindFirstMs);
    c.exited(500, 200);   // no cable, and it must still come back: nothing else would ever bind
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::Unbind}));
    EXPECT_EQ(c.state(), "failed:responder");
    c.setCable(udcCable("not attached"), 300);   // the poll does not cut the back-off short
    EXPECT_TRUE(c.take().empty());
    EXPECT_EQ(c.nextDeadline(), 200 + retryDelay(1));
    c.tick(200 + retryDelay(1));
    EXPECT_EQ(c.take(), (std::vector<Act>{Act::StartResponder}));
    c.started(0, 1300);
    EXPECT_EQ(c.nextDeadline(), 1300 + retryDelay(2));
}

TEST(UsbDebug, GadgetPlan) {
    const GadgetPlan off = gadgetPlan(false);
    EXPECT_EQ(off.functions, std::vector<std::string>{"ffs.mtp"});
    EXPECT_EQ(off.productId, 0x0100u);
    EXPECT_STREQ(off.configuration, "MTP");
    EXPECT_EQ(off.deviceClass, 0x00u);
    EXPECT_EQ(off.deviceSubClass, 0x00u);
    EXPECT_EQ(off.deviceProtocol, 0x00u);
    const GadgetPlan on = gadgetPlan(true);
    EXPECT_EQ(on.functions, (std::vector<std::string>{"ffs.mtp", "ncm.usb0"}));
    EXPECT_EQ(on.productId, 0x0104u);
    EXPECT_STREQ(on.configuration, "MTP + Debug");
    // Misc/IAD while composite: Windows' composite driver binds NCM beside MTP by it.
    EXPECT_EQ(on.deviceClass, 0xEFu);
    EXPECT_EQ(on.deviceSubClass, 0x02u);
    EXPECT_EQ(on.deviceProtocol, 0x01u);
    EXPECT_STREQ(debugState(false, true), "off");
    EXPECT_STREQ(debugState(true, false), "waiting");
    EXPECT_STREQ(debugState(true, true), "up");
    // udhcpd serves the one computer on the NCM function's own network device.
    EXPECT_EQ(renderUdhcpdConf("usb1"),
              "start 10.73.0.2\nend 10.73.0.2\ninterface usb1\noption subnet 255.255.255.252\nmax_leases 1\n"
              "lease_file /run/thimsy/usb/udhcpd.leases\n");
    EXPECT_NE(renderUdhcpdConf("").find("interface usb0\n"), std::string::npos);
}

TEST(UsbDebug, TogglingRestartsAConnectionThatIsUp) {
    Connection c(true, true);
    c.setReady(0);
    c.take();
    c.started(500, 0);
    c.tick(kBindFirstMs);
    c.take();
    c.bindDone(BindResult::Ok, kBindFirstMs);
    c.restart(1000);   // USB Debugging toggled: unbind, stop, start again
    const std::vector<Act> acts = c.take();
    EXPECT_NE(std::find(acts.begin(), acts.end(), Act::Unbind), acts.end());
    EXPECT_NE(std::find(acts.begin(), acts.end(), Act::StopResponder), acts.end());
}

TEST(HostHold, UnpluggedWhileItWaitsForTheComputerEndsSoon) {
    HostHold h;
    h.update(true, true, false, false, 0);
    h.update(false, true, false, false, 1000);   // not configured, the cable still a computer
    EXPECT_EQ(h.deadline(), 1000 + kHostGoneHoldMs);
    h.update(false, false, false, false, 2000);
    EXPECT_EQ(h.deadline(), 2000 + kUnplugHoldMs);
    h.update(false, false, false, false, 2000 + kUnplugHoldMs);
    EXPECT_FALSE(h.holds());
    EXPECT_EQ(h.deadline(), session::kNever);
}

TEST(HostHold, BackOnTheCableBeforeTheUnplugsTimeEndsHoldsAgain) {
    HostHold h;
    h.update(true, true, false, false, 0);
    h.update(false, false, false, false, 1000);   // pulled
    h.update(false, true, false, false, 2500);    // back in, not configured yet
    EXPECT_EQ(h.deadline(), 2500 + kHostGoneHoldMs);
    h.update(false, true, false, false, 1000 + kUnplugHoldMs);
    EXPECT_TRUE(h.holds());
    h.update(true, true, false, false, 4000);
    EXPECT_TRUE(h.holds());
    EXPECT_EQ(h.deadline(), session::kNever);
}

TEST(HostHold, UsedOnlyByAComputerThatConfiguredUntilASleepOrForget) {
    HostHold h;
    h.update(false, true, false, false, 0);
    EXPECT_FALSE(h.used());
    EXPECT_FALSE(h.lost());
    h.update(true, true, false, false, 10);
    h.update(false, false, false, false, 20);
    EXPECT_TRUE(h.used());
    EXPECT_TRUE(h.lost());
    h.forget();
    EXPECT_FALSE(h.used());
    h.update(true, true, false, false, 30);
    EXPECT_FALSE(h.lost());
    h.update(false, true, false, true, 40);
    EXPECT_FALSE(h.used());
}

TEST(HostHold, AsleepHoldsNothing) {
    HostHold h;
    h.update(true, true, false, false, 0);
    EXPECT_TRUE(h.holds());
    h.update(false, true, false, true, 10);
    EXPECT_FALSE(h.holds());
    EXPECT_EQ(h.deadline(), session::kNever);
}

TEST(HostHold, TheComputerIsGoneSinceThePullOrElseTheHoldsEnd) {
    HostHold h;
    h.update(true, true, false, false, 0);
    h.update(false, false, false, false, 1000);   // pulled
    h.update(false, false, false, false, 1000 + kUnplugHoldMs);
    EXPECT_EQ(h.goneSince(1000 + kUnplugHoldMs), 1000);
    h.update(false, true, false, false, 9000);    // back on the cable, never configured
    h.update(false, true, false, false, 9000 + kHostGoneHoldMs);
    EXPECT_EQ(h.goneSince(9000 + kHostGoneHoldMs), 9000 + kHostGoneHoldMs);
    h.update(false, false, false, false, 30000);  // and pulled: from that pull, not the first
    EXPECT_EQ(h.goneSince(31000), 30000);
}

TEST(ScreenTimeout, ReadAsNanoReadsIt) {
    EXPECT_EQ(screenTimeoutMs(""), 60000);
    EXPECT_EQ(screenTimeoutMs("15000"), 15000);
    EXPECT_EQ(screenTimeoutMs("-1"), session::kNever);
    EXPECT_EQ(screenTimeoutMs("0"), session::kNever);
    EXPECT_EQ(screenTimeoutMs("2147483647"), session::kNever);
    EXPECT_EQ(screenTimeoutMs("x"), session::kNever);
}

TEST(AfterHold, EndsTheTimeoutAfterTheComputerWent) {
    AfterHold a;
    EXPECT_FALSE(a.on());
    a.start(1000, 60000);
    EXPECT_EQ(a.deadline(), 61000);
    a.expire(60999);
    EXPECT_TRUE(a.on());
    a.expire(61000);
    EXPECT_FALSE(a.on());
    EXPECT_EQ(a.deadline(), session::kNever);
}

TEST(AfterHold, NeverStaysUntilCancelled) {
    AfterHold a;
    a.start(1000, session::kNever);
    a.expire(1000000000);
    EXPECT_TRUE(a.on());
    EXPECT_EQ(a.deadline(), session::kNever);
    a.cancel();
    EXPECT_FALSE(a.on());
}
