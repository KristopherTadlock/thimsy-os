// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Accel module (modules/Accel.h; IIO-ACCEL) on a fake IIO bus, with the fake clock:
// device.json's sensors.accel block (the name, the mount matrix and what it refuses),
// finding the sensor by name among other IIO devices, a sample's raw/scale/offset
// arithmetic, the turn for each pose with its flat and diagonal refusals, the stability
// run, and the module itself: present/turn published, the poll only in Auto, a stable new
// turn asking for restart-nano only while the home shows on the panel awake with no game,
// the cooldown, a sensor that probes late, stops reading or goes away, a scale that is
// not a positive factor, and a device without one.
#include <math.h>
#include <string>

#include "gtest/gtest.h"
#include "modules/Accel.h"
#include "session_sys_fake.h"
#include "thimsy/uevent.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kDir = "/sys/bus/iio/devices/iio:device1";
const char* kDevice = R"({"id": "test-accel", "sensors": {"accel": {"name": "mxc4005"}}})";

// The raw counts of a pose: x right, y up in landscape, z out of the screen (Accel.h).
void pose(FakeServices& s, int x, int y, int z) {
    s.write(std::string(kDir) + "/in_accel_x_raw", std::to_string(x) + "\n");
    s.write(std::string(kDir) + "/in_accel_y_raw", std::to_string(y) + "\n");
    s.write(std::string(kDir) + "/in_accel_z_raw", std::to_string(z) + "\n");
}

// A SARADC (the board check's) and a trigger beside the accelerometer, as on a real bus.
void fakeHardware(FakeServices& s) {
    s.write("/sys/bus/iio/devices/iio:device0/name", "saradc\n");
    s.write("/sys/bus/iio/devices/iio:device0/in_voltage0_raw", "512\n");
    s.write("/sys/bus/iio/devices/trigger0/name", "mxc4005-dev1\n");
    s.write(std::string(kDir) + "/name", "mxc4005\n");
    s.write(std::string(kDir) + "/in_accel_scale", "0.00981\n");   // raw 1000 is 1 g
    pose(s, 0, 1000, 0);                                          // landscape upright
}


accel::Sample sample(double x, double y, double z, bool scaled = true) {
    accel::Sample s;
    s.x = x;
    s.y = y;
    s.z = z;
    s.scaled = scaled;
    return s;
}

}  // namespace

TEST(AccelRules, ParseTheBlock) {
    FakeServices s;
    accel::Config c;
    std::string err;
    ASSERT_TRUE(s.setDevice(kDevice));
    ASSERT_TRUE(accel::parseConfig(s.device(), &c, &err)) << err;
    EXPECT_EQ(c.name, "mxc4005");
    EXPECT_EQ(c.mount[0], 1);   // the identity until a device says otherwise
    EXPECT_EQ(c.mount[4], 1);
    EXPECT_EQ(c.mount[8], 1);

    // No name, and a mount matrix that swaps x and y and flips z.
    ASSERT_TRUE(s.setDevice(R"({"sensors": {"accel": {"mount_matrix": [0,1,0, 1,0,0, 0,0,-1]}}})"));
    ASSERT_TRUE(accel::parseConfig(s.device(), &c, &err)) << err;
    EXPECT_EQ(c.name, "");
    EXPECT_EQ(c.mount[1], 1);
    EXPECT_EQ(c.mount[3], 1);
    EXPECT_EQ(c.mount[8], -1);

    for (const char* bad : {
             R"({"id": "none"})",                                            // no block
             R"({"sensors": {}})",                                           // no accel
             R"({"sensors": {"accel": "mxc4005"}})",                         // not an object
             R"({"sensors": {"accel": {"name": ""}}})",
             R"({"sensors": {"accel": {"name": "a/b"}}})",
             R"({"sensors": {"accel": {"name": "a b"}}})",
             R"({"sensors": {"accel": {"mount_matrix": [1,0,0]}}})",         // not 9
             R"({"sensors": {"accel": {"mount_matrix": [2,0,0, 0,1,0, 0,0,1]}}})",
             R"({"sensors": {"accel": {"mount_matrix": [1,1,0, 0,0,1, 0,0,0]}}})",  // no permutation
             R"({"sensors": {"accel": {"mount_matrix": [1,0,0, 1,0,0, 0,0,1]}}})",  // a column twice
         }) {
        ASSERT_TRUE(s.setDevice(bad)) << bad;
        EXPECT_FALSE(accel::parseConfig(s.device(), &c, &err)) << bad;
        EXPECT_FALSE(err.empty()) << bad;
    }
}

TEST(AccelRules, FindAndReadTheSensor) {
    FakeServices s;
    fakeHardware(s);
    accel::Config c;
    c.name = "mxc4005";
    EXPECT_EQ(accel::findDevice(s.sysfs(), c), kDir);
    c.name = "lis2dh";
    EXPECT_EQ(accel::findDevice(s.sysfs(), c), "");
    c.name = "";   // the first with accel channels: the SARADC has none
    EXPECT_EQ(accel::findDevice(s.sysfs(), c), kDir);

    accel::Sample v;
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_TRUE(v.scaled);
    EXPECT_NEAR(v.x, 0, 1e-9);
    EXPECT_NEAR(v.y, 9.81, 1e-9);
    EXPECT_NEAR(v.z, 0, 1e-9);

    // A per-axis scale and an offset win over the shared scale: (100 + 900) * 0.00981.
    s.write(std::string(kDir) + "/in_accel_x_raw", "100\n");
    s.write(std::string(kDir) + "/in_accel_x_offset", "900\n");
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_NEAR(v.x, 9.81, 1e-9);
    s.write(std::string(kDir) + "/in_accel_x_scale", "0.001\n");
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_NEAR(v.x, 1.0, 1e-9);

    // The mount matrix: sensor y is the device's x, sensor x its y, z flipped.
    c.mount[0] = 0; c.mount[1] = 1; c.mount[3] = 1; c.mount[4] = 0; c.mount[8] = -1;
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_NEAR(v.x, 9.81, 1e-9);
    EXPECT_NEAR(v.y, 1.0, 1e-9);

    // What does not read: a raw channel's garbage, a scale that is there and bad, and a
    // scale that is not a positive factor (zero would read present over a dead sensor).
    s.write(std::string(kDir) + "/in_accel_y_raw", "garbage\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));
    pose(s, 0, 1000, 0);
    s.write(std::string(kDir) + "/in_accel_scale", "fast\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));
    s.write(std::string(kDir) + "/in_accel_scale", "0\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));
    s.write(std::string(kDir) + "/in_accel_scale", "-0.00981\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));
    s.write(std::string(kDir) + "/in_accel_scale", "0.00981\n");
    s.write(std::string(kDir) + "/in_accel_x_scale", "0\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));

    // The IIO ABI's normal case: a shared scale with one per-axis override is scaled.
    s.write(std::string(kDir) + "/in_accel_x_scale", "0.001\n");
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_TRUE(v.scaled);

    // Some axes scaled and no shared scale: m/s^2 beside raw counts, where neither the
    // magnitude nor the ratios mean anything (a wrong turn, not just none), so refused.
    unlink((s.root() + kDir + "/in_accel_scale").c_str());
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));   // one of three: mixed units refused
    s.write(std::string(kDir) + "/in_accel_y_scale", "0.001\n");
    EXPECT_FALSE(accel::readSample(s.sysfs(), kDir, c, &v));   // two of three: mixed units refused
    s.write(std::string(kDir) + "/in_accel_z_scale", "0.001\n");
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_TRUE(v.scaled);   // every axis scaled, per-axis

    // No scale file at all: raw counts on every axis, read for their ratios alone.
    for (const char* axis : {"x", "y", "z"}) {
        unlink((s.root() + kDir + "/in_accel_" + axis + "_scale").c_str());
    }
    ASSERT_TRUE(accel::readSample(s.sysfs(), kDir, c, &v));
    EXPECT_FALSE(v.scaled);
}

TEST(AccelRules, TheTurnForEachPose) {
    EXPECT_EQ(accel::turnForSample(sample(0, 9.81, 0), -1), 0);      // landscape
    EXPECT_EQ(accel::turnForSample(sample(9.81, 0, 0), -1), 90);     // Portrait (reverse)
    EXPECT_EQ(accel::turnForSample(sample(0, -9.81, 0), -1), 180);   // Landscape (reverse)
    EXPECT_EQ(accel::turnForSample(sample(-9.81, 0, 0), -1), 270);   // Portrait
    EXPECT_EQ(accel::turnForSample(sample(0, 0, 9.81), -1), -1);     // flat, face up
    EXPECT_EQ(accel::turnForSample(sample(0, 0, -9.81), 90), -1);    // flat, face down
    EXPECT_EQ(accel::turnForSample(sample(0, 0, 0), -1), -1);
    // Shaken, or a scale that is not m/s^2: no decision while scaled, ratios alone without.
    EXPECT_EQ(accel::turnForSample(sample(0, 30, 0), -1), -1);
    EXPECT_EQ(accel::turnForSample(sample(0, 2, 0), -1), -1);
    EXPECT_EQ(accel::turnForSample(sample(0, 1000, 0, false), -1), 0);
    // Near a diagonal a new turn must win by half again; the current turn holds its side.
    const double d = 9.81 / sqrt(2);
    EXPECT_EQ(accel::turnForSample(sample(d, d, 0), -1), -1);
    EXPECT_EQ(accel::turnForSample(sample(d, d, 0), 0), 0);
    EXPECT_EQ(accel::turnForSample(sample(8, 5.6, 0), 0), -1);   // winning, but not by half again
    EXPECT_EQ(accel::turnForSample(sample(8.5, 4.9, 0), 0), 90);
    EXPECT_EQ(accel::parseTurn("270"), 270);
    EXPECT_EQ(accel::parseTurn(""), -1);
    EXPECT_EQ(accel::parseTurn("45"), -1);
}

TEST(AccelRules, ANewTurnNeedsStableReads) {
    accel::StableTurn t;
    EXPECT_EQ(t.stable(), -1);
    t.seed(0);
    EXPECT_EQ(t.stable(), 0);
    EXPECT_FALSE(t.feed(270));
    EXPECT_FALSE(t.feed(270));
    EXPECT_FALSE(t.feed(-1));    // flat breaks the run
    EXPECT_FALSE(t.feed(270));
    EXPECT_FALSE(t.feed(90));    // another candidate restarts it
    EXPECT_FALSE(t.feed(90));
    EXPECT_TRUE(t.feed(90));
    EXPECT_EQ(t.stable(), 90);
    EXPECT_FALSE(t.feed(90));    // the stable turn itself is no change
}

TEST(Accel, PresentAndTurnArePublishedAndAutoPolls) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.svc.store().set(accel::kOrientationKey, "landscape");
    rig.start(makeAccelModule());
    ASSERT_TRUE(rig.running("Accel"));
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "0");   // seeded by the first reading
    EXPECT_EQ(rig.host->nextDeadline(), kNever);             // a fixed row does not poll

    // Auto: the poll starts, and a stable Portrait asks for a new Nano over the landscape home.
    rig.svc.store().set(accel::kShownKey, "panel");
    rig.svc.store().set(accel::kHomeTurnKey, "0");
    rig.setKey(accel::kOrientationKey, "auto");
    EXPECT_EQ(rig.host->nextDeadline(), rig.svc.clock + accel::kPollMs);
    pose(rig.svc, -1000, 0, 0);   // turned a quarter clockwise: Portrait, 270
    rig.advance(accel::kPollMs);
    rig.advance(accel::kPollMs);
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "0");   // not stable yet
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.advance(accel::kPollMs);
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "270");
    ASSERT_EQ(rig.svc.requests.size(), 1u);
    EXPECT_EQ(rig.svc.requests[0], "restart-nano");

    // The new Nano shows 270: no more asks. Back to a fixed row: the poll stops.
    rig.svc.store().set(accel::kHomeTurnKey, "270");
    rig.advance(accel::kPollMs * 4);
    EXPECT_EQ(rig.svc.requests.size(), 1u);
    rig.setKey(accel::kOrientationKey, "portrait");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
}

TEST(Accel, NoRestartOverAGameAMonitorOrSleepAndTheCooldown) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.svc.store().set(accel::kOrientationKey, "auto");
    rig.svc.store().set(accel::kShownKey, "panel");
    rig.svc.store().set(accel::kHomeTurnKey, "0");
    rig.start(makeAccelModule());
    pose(rig.svc, -1000, 0, 0);
    rig.svc.gamePgidValue = 4242;   // a game holds the card
    for (int i = 0; i < 4; i++) rig.advance(accel::kPollMs);
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "270");   // the turn still stands
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.svc.gamePgidValue = 0;
    rig.svc.store().set(accel::kShownKey, "HDMI-A-1");        // docked: never turned
    rig.advance(accel::kPollMs);
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.svc.store().set(accel::kShownKey, "panel");
    rig.svc.store().set(accel::kPowerStateKey, "sleeping");
    rig.advance(accel::kPollMs);
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.svc.store().set(accel::kPowerStateKey, "awake");
    rig.advance(accel::kPollMs);
    ASSERT_EQ(rig.svc.requests.size(), 1u);
    // The home still shows the old turn (the restart has not landed): the cooldown holds
    // the next ask, then it asks again.
    rig.advance(accel::kPollMs * 4);
    EXPECT_EQ(rig.svc.requests.size(), 1u);
    rig.advance(accel::kRestartCooldownMs);
    EXPECT_EQ(rig.svc.requests.size(), 2u);
}

TEST(Accel, ASensorThatProbesLateOrStopsReading) {
    Rig rig;
    ASSERT_TRUE(rig.svc.setDevice(kDevice));   // declared, but no IIO bus yet
    rig.svc.store().set(accel::kOrientationKey, "auto");
    rig.svc.store().set(accel::kTurnKey, "90");   // an earlier session's, cleared
    rig.start(makeAccelModule());
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "0");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "");
    EXPECT_TRUE(rig.svc.logged("Auto stays hidden"));
    fakeHardware(rig.svc);
    rig.advance(accel::kRediscoverMs);
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "0");

    // Three failed readings in Auto: present falls, and discovery starts again.
    rig.svc.write(std::string(kDir) + "/in_accel_x_raw", "gone\n");
    for (int i = 0; i < accel::kStableReads; i++) rig.advance(accel::kPollMs);
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "0");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "");
    pose(rig.svc, 0, 1000, 0);
    rig.advance(accel::kRediscoverMs);
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
}

TEST(Accel, ASensorThatGoesAwayUnderAFixedRow) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.svc.store().set(accel::kOrientationKey, "landscape");   // nothing polls
    rig.start(makeAccelModule());
    ASSERT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
    Uevent ev;
    ev.action = "remove";
    ev.subsystem = "iio";
    rig.host->uevent(ev);   // still there: nothing changes, no re-seed
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "0");
    rig.svc.write(std::string(kDir) + "/name", "gone\n");   // the device went away
    rig.host->uevent(ev);
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "0");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "");
    rig.svc.write(std::string(kDir) + "/name", "mxc4005\n");   // and it probes again
    ev.action = "add";
    rig.host->uevent(ev);
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "1");
    EXPECT_EQ(rig.svc.store().get(accel::kTurnKey), "0");
}

TEST(Accel, NoAccelerometerNoWork) {
    Rig rig;
    fakeHardware(rig.svc);   // a sensor the device does not declare is not read
    ASSERT_TRUE(rig.svc.setDevice(R"({"id": "no-accel"})"));
    rig.start(makeAccelModule());
    ASSERT_TRUE(rig.running("Accel"));
    EXPECT_EQ(rig.svc.store().get(accel::kPresentKey), "0");
    EXPECT_TRUE(rig.svc.logged("no accelerometer to read"));
    rig.setKey(accel::kOrientationKey, "auto");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    EXPECT_TRUE(rig.svc.requests.empty());
}
