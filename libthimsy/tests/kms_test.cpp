// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy/kms.h against testing/fake_kms.h: the card's listing (no probe), the lease plan, and the
// lease and master calls.
#include "thimsy/kms.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include "../testing/fake_kms.h"

using thimsy::kms::Card;
using thimsy::kms::LeaseSet;
using thimsy::kms::PlaneType;
using thimsy::testing::FakeKms;

namespace {

Card read(FakeKms& k) {
    Card c;
    std::string err;
    EXPECT_TRUE(thimsy::kms::readCard(3, k.fn(), &c, &err)) << err;
    return c;
}

std::vector<uint32_t> ids(std::initializer_list<uint32_t> v) { return std::vector<uint32_t>(v); }

}  // namespace

TEST(Kms, ConnectorNames) {
    EXPECT_EQ(thimsy::kms::connectorName(DRM_MODE_CONNECTOR_HDMIA, 1), "HDMI-A-1");
    EXPECT_EQ(thimsy::kms::connectorName(DRM_MODE_CONNECTOR_DSI, 2), "DSI-2");
    EXPECT_EQ(thimsy::kms::connectorName(DRM_MODE_CONNECTOR_DisplayPort, 1), "DP-1");
    EXPECT_STREQ(thimsy::kms::connectorTypeName(999), "Unknown");
}

TEST(Kms, ReadsTheCardWithoutProbing) {
    FakeKms k = FakeKms::handheld();
    k.conns[1].connected = false;
    const Card c = read(k);
    EXPECT_EQ(k.probes, 0);
    EXPECT_TRUE(k.universal);
    EXPECT_EQ(c.crtcs, ids({68, 85}));
    ASSERT_EQ(c.connectors.size(), 2u);
    EXPECT_EQ(c.connectors[0].name, "DSI-1");
    EXPECT_TRUE(c.connectors[0].connected);
    EXPECT_EQ(c.connectors[0].crtcs, ids({68, 85}));
    EXPECT_EQ(c.connectors[1].name, "HDMI-A-1");
    EXPECT_FALSE(c.connectors[1].connected);
    ASSERT_EQ(c.planes.size(), 4u);
    EXPECT_EQ(c.planes[0].type, PlaneType::Primary);
    EXPECT_EQ(c.planes[0].crtcs, ids({68}));
    EXPECT_EQ(c.planes[2].type, PlaneType::Overlay);
    EXPECT_EQ(c.planes[2].crtcs, ids({68, 85}));
    EXPECT_EQ(c.planes[3].type, PlaneType::Cursor);
    ASSERT_NE(c.connector("HDMI-A-1"), nullptr);
    EXPECT_EQ(c.connector("HDMI-A-1")->id, 172u);
    EXPECT_EQ(c.connector("DP-1"), nullptr);
}

TEST(Kms, AFailingCallIsReported) {
    FakeKms k = FakeKms::handheld();
    k.encs.pop_back();   // HDMI's encoder is gone: GETENCODER fails
    Card c;
    std::string err;
    EXPECT_FALSE(thimsy::kms::readCard(3, k.fn(), &c, &err));
    EXPECT_NE(err.find("GETENCODER 171"), std::string::npos) << err;
}

// Main on HDMI: its first CRTC (68) and that CRTC's own primary; the panel the other. The overlay
// plane both can use goes to the main screen, the cursor that only 68 takes with it.
TEST(Kms, PlansTwoLeases) {
    FakeKms k = FakeKms::handheld();
    const Card c = read(k);
    std::vector<LeaseSet> sets;
    std::string why;
    ASSERT_TRUE(thimsy::kms::planLeases(c, {"HDMI-A-1", "DSI-1"}, &sets, &why)) << why;
    ASSERT_EQ(sets.size(), 2u);
    EXPECT_EQ(sets[0].connector, "HDMI-A-1");
    EXPECT_EQ(sets[0].crtcId, 68u);
    EXPECT_EQ(sets[0].planes, ids({50, 64, 80}));
    EXPECT_EQ(sets[0].objects(), ids({172, 68, 50, 64, 80}));
    EXPECT_EQ(sets[1].connector, "DSI-1");
    EXPECT_EQ(sets[1].crtcId, 85u);
    EXPECT_EQ(sets[1].planes, ids({57}));
}

// The first connector's first CRTC would leave the second with none it can drive: it takes its
// second, so both are served.
TEST(Kms, PlanBacktracksForTheSecond) {
    FakeKms k = FakeKms::handheld();
    k.encs[0].possibleCrtcs = 0x1;   // the panel can use 68 only
    const Card c = read(k);
    std::vector<LeaseSet> sets;
    std::string why;
    ASSERT_TRUE(thimsy::kms::planLeases(c, {"HDMI-A-1", "DSI-1"}, &sets, &why)) << why;
    EXPECT_EQ(sets[0].crtcId, 85u);
    EXPECT_EQ(sets[0].planes, ids({57, 64}));
    EXPECT_EQ(sets[1].crtcId, 68u);
    EXPECT_EQ(sets[1].planes, ids({50, 80}));
}

TEST(Kms, PlanFailsWhenTheCardCannotServeBoth) {
    FakeKms k = FakeKms::handheld();
    k.encs[0].possibleCrtcs = 0x1;
    k.encs[1].possibleCrtcs = 0x1;   // one CRTC for both
    const Card c = read(k);
    std::vector<LeaseSet> sets;
    std::string why;
    EXPECT_FALSE(thimsy::kms::planLeases(c, {"HDMI-A-1", "DSI-1"}, &sets, &why));
    EXPECT_NE(why.find("no CRTC and primary plane"), std::string::npos) << why;
    EXPECT_TRUE(thimsy::kms::planLeases(c, {"HDMI-A-1"}, &sets, &why)) << why;
    EXPECT_FALSE(thimsy::kms::planLeases(c, {"DP-1"}, &sets, &why));
    EXPECT_EQ(why, "DP-1 is not on the card");
    EXPECT_FALSE(thimsy::kms::planLeases(c, {"DSI-1", "DSI-1"}, &sets, &why));
}

// A primary plane that only one CRTC has is not taken from it by a CRTC that could use another.
TEST(Kms, PlanLeavesAPrimaryForTheCrtcThatNeedsIt) {
    FakeKms k = FakeKms::handheld();
    k.planes = {{50, 1, 0x3}, {57, 1, 0x1}};
    const Card c = read(k);
    std::vector<LeaseSet> sets;
    std::string why;
    ASSERT_TRUE(thimsy::kms::planLeases(c, {"HDMI-A-1", "DSI-1"}, &sets, &why)) << why;
    EXPECT_EQ(sets[0].crtcId, 68u);
    EXPECT_EQ(sets[0].planes, ids({57}));
    EXPECT_EQ(sets[1].crtcId, 85u);
    EXPECT_EQ(sets[1].planes, ids({50}));
}

TEST(Kms, LeasesNeedMaster) {
    FakeKms k = FakeKms::handheld();
    const Card c = read(k);
    std::vector<LeaseSet> sets;
    ASSERT_TRUE(thimsy::kms::planLeases(c, {"HDMI-A-1", "DSI-1"}, &sets, nullptr));
    std::string err;
    uint32_t lessee = 0;
    EXPECT_EQ(thimsy::kms::createLease(3, k.fn(), sets[0].objects(), &lessee, &err), -1);
    EXPECT_NE(err.find("CREATE_LEASE"), std::string::npos);
    int error = 0;
    EXPECT_EQ(thimsy::kms::createLease(3, k.fn(), sets[0].objects(), &lessee, &err, &error), -1);
    EXPECT_EQ(error, EACCES);

    k.masterHeldElsewhere = true;
    EXPECT_FALSE(thimsy::kms::setMaster(3, k.fn(), &err));
    k.masterHeldElsewhere = false;
    ASSERT_TRUE(thimsy::kms::setMaster(3, k.fn(), &err)) << err;

    uint32_t a = 0, b = 0;
    const int fa = thimsy::kms::createLease(3, k.fn(), sets[0].objects(), &a, &err, &error);
    ASSERT_GE(fa, 0) << err;
    EXPECT_EQ(error, 0);
    const int fb = thimsy::kms::createLease(3, k.fn(), sets[1].objects(), &b, &err);
    ASSERT_GE(fb, 0) << err;
    EXPECT_NE(a, b);
    EXPECT_EQ(k.calls, std::vector<std::string>({"set_master", "set_master", "lease 172,68,50,64,80", "lease 170,85,57"}));
    // An object already out is refused.
    EXPECT_EQ(thimsy::kms::createLease(3, k.fn(), sets[1].objects(), nullptr, &err), -1);
    EXPECT_TRUE(thimsy::kms::revokeLease(3, k.fn(), a, &err)) << err;
    EXPECT_FALSE(thimsy::kms::revokeLease(3, k.fn(), a, &err));
    EXPECT_TRUE(thimsy::kms::revokeLease(3, k.fn(), b, &err)) << err;
    EXPECT_TRUE(k.leases.empty());
    EXPECT_TRUE(thimsy::kms::dropMaster(3, k.fn(), &err)) << err;
    EXPECT_FALSE(k.master);
    close(fa);
    close(fb);
}

// The lighting calls (DUAL-1b2): modes without a probe, a free CRTC, a modeset, flips that wait for
// the last one, and the CRTC turned off.
TEST(Kms, ReadsModesWithoutProbing) {
    FakeKms k = FakeKms::handheld();
    k.conns[1].modes = {FakeKms::mode(3840, 2160, 30, false), FakeKms::mode(1920, 1080, 60, true),
                        FakeKms::mode(1280, 720, 60, false)};
    std::vector<thimsy::kms::Mode> modes;
    std::string err;
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/false, &modes, &err)) << err;
    EXPECT_EQ(k.probes, 0);
    ASSERT_EQ(modes.size(), 3u);
    EXPECT_EQ(modes[1].width, 1920u);
    EXPECT_EQ(modes[1].height, 1080u);
    EXPECT_EQ(modes[1].refreshHz, 60u);
    EXPECT_TRUE(modes[1].preferred);
    EXPECT_FALSE(modes[0].preferred);
    EXPECT_EQ(modes[1].info.size(), sizeof(struct drm_mode_modeinfo));
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 170, /*probe=*/false, &modes, &err)) << err;
    EXPECT_TRUE(modes.empty());
    EXPECT_FALSE(thimsy::kms::readModes(3, k.fn(), 999, /*probe=*/false, &modes, &err));
}

// A monitor plugged in while a program is the card's master: the kernel has listed nothing for it yet,
// or still the last monitor's modes, until it is asked to probe.
TEST(Kms, AProbeListsWhatIsPluggedInNow) {
    FakeKms k = FakeKms::handheld();
    k.probeFinds[172] = {FakeKms::mode(1920, 1080, 60, true), FakeKms::mode(1280, 720, 60, false)};
    std::vector<thimsy::kms::Mode> modes;
    std::string err;
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/false, &modes, &err)) << err;
    EXPECT_TRUE(modes.empty());
    EXPECT_EQ(k.probes, 0);
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/true, &modes, &err)) << err;
    EXPECT_EQ(k.probes, 1);
    ASSERT_EQ(modes.size(), 2u);
    EXPECT_EQ(modes[0].width, 1920u);
    // Another one in its place, with a shorter list.
    k.probeFinds[172] = {FakeKms::mode(1366, 768, 60, true)};
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/true, &modes, &err)) << err;
    ASSERT_EQ(modes.size(), 1u);
    EXPECT_EQ(modes[0].width, 1366u);
    // Unplugged meanwhile: none, and one that is not on the card is an error.
    k.probeFinds[172].clear();
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/true, &modes, &err)) << err;
    EXPECT_TRUE(modes.empty());
    EXPECT_FALSE(thimsy::kms::readModes(3, k.fn(), 999, /*probe=*/true, &modes, &err));
    EXPECT_NE(err.find("GETCONNECTOR 999"), std::string::npos) << err;
}

TEST(Kms, FindsAFreeCrtc) {
    FakeKms k = FakeKms::handheld();
    const Card c = read(k);
    std::string why;
    EXPECT_EQ(thimsy::kms::freeCrtc(c, "HDMI-A-1", {}, &why), 68u);
    EXPECT_EQ(thimsy::kms::freeCrtc(c, "HDMI-A-1", {68}, &why), 85u);
    EXPECT_EQ(thimsy::kms::freeCrtc(c, "HDMI-A-1", {68, 85}, &why), 0u);
    EXPECT_NE(why.find("every CRTC"), std::string::npos) << why;
    EXPECT_EQ(thimsy::kms::freeCrtc(c, "DP-1", {}, &why), 0u);
    EXPECT_EQ(why, "DP-1 is not on the card");
}

TEST(Kms, LightsFlipsAndTurnsOff) {
    FakeKms k = FakeKms::handheld();
    k.conns[1].modes = {FakeKms::mode(1920, 1080, 60, true)};
    k.fbs = {7, 8};
    std::vector<thimsy::kms::Mode> modes;
    std::string err;
    ASSERT_TRUE(thimsy::kms::readModes(3, k.fn(), 172, /*probe=*/false, &modes, &err)) << err;
    bool lit = true;
    ASSERT_TRUE(thimsy::kms::crtcLit(3, k.fn(), 85, &lit, &err)) << err;
    EXPECT_FALSE(lit);
    // A flip before the CRTC shows anything is refused.
    EXPECT_EQ(thimsy::kms::pageFlip(3, k.fn(), 85, 7), EINVAL);
    EXPECT_FALSE(thimsy::kms::setCrtc(3, k.fn(), 85, 172, 7, thimsy::kms::Mode(), &err));
    ASSERT_TRUE(thimsy::kms::setCrtc(3, k.fn(), 85, 172, 7, modes[0], &err)) << err;
    ASSERT_TRUE(thimsy::kms::crtcLit(3, k.fn(), 85, &lit, &err)) << err;
    EXPECT_TRUE(lit);
    EXPECT_EQ(thimsy::kms::pageFlip(3, k.fn(), 85, 8), 0);
    EXPECT_EQ(thimsy::kms::pageFlip(3, k.fn(), 85, 7), EBUSY);   // the last one has not landed
    k.vblank();
    EXPECT_EQ(thimsy::kms::pageFlip(3, k.fn(), 85, 7), 0);
    ASSERT_TRUE(thimsy::kms::crtcOff(3, k.fn(), 85, &err)) << err;
    ASSERT_TRUE(thimsy::kms::removeFb(3, k.fn(), 7, &err)) << err;
    EXPECT_FALSE(thimsy::kms::removeFb(3, k.fn(), 7, &err));
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"setcrtc 85 fb 7 conn 172 1920x1080", "flip 85 fb 8",
                                                    "flip 85 fb 7", "off 85", "rmfb 7"}));
    EXPECT_FALSE(thimsy::kms::crtcLit(3, k.fn(), 99, &lit, &err));
}

// What a program that had a plane turn its picture leaves behind (CU-TURN-11): the planes go off and
// upright, the others are not touched, and a second look finds nothing.
TEST(Kms, PutsPlanesUpright) {
    FakeKms k = FakeKms::handheld();
    k.rotation = {{50, DRM_MODE_ROTATE_0}, {57, DRM_MODE_ROTATE_90}, {64, DRM_MODE_ROTATE_0 | DRM_MODE_REFLECT_X}};
    k.planeCrtc = {{50, 68}, {57, 85}};
    std::string err;
    std::vector<uint32_t> planes;
    EXPECT_FALSE(thimsy::kms::uprightPlanes(3, k.fn(), &planes, &err));   // not the card's master
    EXPECT_NE(err.find("plane"), std::string::npos) << err;
    EXPECT_TRUE(planes.empty());
    ASSERT_TRUE(thimsy::kms::setMaster(3, k.fn(), &err)) << err;
    ASSERT_TRUE(thimsy::kms::uprightPlanes(3, k.fn(), &planes, &err)) << err;
    EXPECT_EQ(planes, std::vector<uint32_t>({57, 64}));
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"atomic 57 fb 0 crtc 0 rotation 1", "atomic 64 fb 0 crtc 0 rotation 1"}));
    EXPECT_EQ(k.planeCrtc, (std::map<uint32_t, uint32_t>{{50, 68}}));
    k.kmsCalls.clear();
    ASSERT_TRUE(thimsy::kms::uprightPlanes(3, k.fn(), &planes, &err)) << err;
    EXPECT_TRUE(planes.empty());
    EXPECT_TRUE(k.kmsCalls.empty());
}

// The launcher's last picture stays on a plane after its game (CU-ARCD-19): off before another program.
TEST(Kms, TurnsOverlayPlanesOff) {
    FakeKms k = FakeKms::handheld();
    k.planeCrtc = {{57, 85}, {64, 85}, {80, 68}};   // a primary, an overlay, a cursor
    std::string err;
    std::vector<uint32_t> planes;
    k.universal = true;   // each kind is listed
    EXPECT_FALSE(thimsy::kms::overlayPlanesOff(3, k.fn(), &planes, &err));   // not the card's master
    EXPECT_NE(err.find("64"), std::string::npos) << err;
    ASSERT_TRUE(thimsy::kms::setMaster(3, k.fn(), &err)) << err;
    ASSERT_TRUE(thimsy::kms::overlayPlanesOff(3, k.fn(), &planes, &err)) << err;
    EXPECT_EQ(planes, std::vector<uint32_t>({64}));
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"plane 64 off"}));
    EXPECT_EQ(k.planeCrtc, (std::map<uint32_t, uint32_t>{{57, 85}, {80, 68}}));
    ASSERT_TRUE(thimsy::kms::overlayPlanesOff(3, k.fn(), &planes, &err)) << err;
    EXPECT_TRUE(planes.empty());
}

TEST(Kms, TurnsTheCrtcOffWhereTheDriverKeepsItsPrimary) {
    FakeKms k = FakeKms::handheld();
    k.keepsPrimary = true;
    k.rotation = {{57, DRM_MODE_ROTATE_270}};
    k.planeCrtc = {{57, 85}};
    std::string err;
    std::vector<uint32_t> planes;
    ASSERT_TRUE(thimsy::kms::setMaster(3, k.fn(), &err)) << err;
    ASSERT_TRUE(thimsy::kms::uprightPlanes(3, k.fn(), &planes, &err)) << err;
    EXPECT_EQ(planes, std::vector<uint32_t>({57}));
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"refused atomic 57 fb 0 crtc 0 rotation 1", "off 85",
                                                    "atomic 57 fb 0 crtc 0 rotation 1"}));
}

TEST(Kms, ACardWithoutAtomicCallsHasNothingTurned) {
    FakeKms k = FakeKms::handheld();
    k.refuseAtomic = true;
    std::string err;
    std::vector<uint32_t> planes = {1};
    EXPECT_TRUE(thimsy::kms::uprightPlanes(3, k.fn(), &planes, &err)) << err;
    EXPECT_TRUE(planes.empty());
    EXPECT_TRUE(k.kmsCalls.empty());
}
