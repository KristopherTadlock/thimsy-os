// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Fan module (modules/Fan.h) on a fake hwmon and thermal zone, with the fake clock: device.json's
// fan block (by hwmon name or path, the thermal zone by type, the importer's sensor, curves, a bad
// curve left out), the curve arithmetic and its hysteresis, each Fan Speed mode (auto to the
// kernel, off, max, cool's 2 s loop, auto's loop on a device without kernel control), an unreadable
// temperature, the re-write after a wake, and a device without a fan.
#include <string>

#include "gtest/gtest.h"
#include "modules/Fan.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kPwm = "/sys/class/hwmon/hwmon1/pwm1";
constexpr const char* kEnable = "/sys/class/hwmon/hwmon1/pwm1_enable";
constexpr const char* kTemp = "/sys/class/thermal/thermal_zone2/temp";

const char* kDevice = R"({
  "id": "test-fan",
  "fan": {
    "hwmon": "pwmfan",
    "pwm": "pwm1",
    "auto_enable": 2,
    "min": 60,
    "max": 255,
    "thermal_zone": "soc-thermal",
    "curves": {"cool": [[40, 20], [60, 60], [80, 100]]}
  }
})";

void fakeHardware(FakeServices& s) {
    s.write("/sys/class/hwmon/hwmon0/name", "cpu_thermal\n");
    s.write("/sys/class/hwmon/hwmon1/name", "pwmfan\n");
    s.write(kPwm, "0\n");
    s.write(kEnable, "2\n");
    s.write("/sys/class/thermal/thermal_zone0/type", "gpu-thermal\n");
    s.write("/sys/class/thermal/thermal_zone0/temp", "99000\n");
    s.write("/sys/class/thermal/thermal_zone2/type", "soc-thermal\n");
    s.write(kTemp, "45000\n");
}

fan::Config config() {
    fan::Config c;
    c.min = 60;
    c.max = 255;
    return c;
}

const std::vector<fan::Point> kCurve = {{40, 20}, {60, 60}, {80, 100}};

}  // namespace

TEST(FanRules, PercentsAndPwm) {
    const fan::Config c = config();
    EXPECT_EQ(fan::pwmForPercent(c, 0), 0);     // off, not the lowest running speed
    EXPECT_EQ(fan::pwmForPercent(c, 100), 255);
    EXPECT_EQ(fan::pwmForPercent(c, 30), 119);  // 60 + 195 * 30 %
    EXPECT_EQ(fan::percentAt(kCurve, 30000), 20);   // below the first point
    EXPECT_EQ(fan::percentAt(kCurve, 45000), 30);
    EXPECT_EQ(fan::percentAt(kCurve, 65000), 70);
    EXPECT_EQ(fan::percentAt(kCurve, 90000), 100);  // above the last
    EXPECT_EQ(fan::percentAt({}, 45000), 100);
}

TEST(FanRules, AFallWaitsThreeDegrees) {
    const fan::Config c = config();
    EXPECT_EQ(fan::loopPwm(c, kCurve, 45000, -1), 119);
    EXPECT_EQ(fan::loopPwm(c, kCurve, 65000, 119), 197);   // rising: at once
    EXPECT_EQ(fan::loopPwm(c, kCurve, 63000, 197), 197);   // 2 °C lower: held (66 °C's 200 is above)
    EXPECT_EQ(fan::loopPwm(c, kCurve, 58000, 197), 181);   // down to the curve at 61 °C
    EXPECT_EQ(fan::loopPwm(c, kCurve, 30000, 181), 99);
}

TEST(FanRules, ParseTheBlock) {
    FakeServices s;
    fakeHardware(s);
    ASSERT_TRUE(s.setDevice(kDevice));
    fan::Config c;
    std::string err;
    ASSERT_TRUE(fan::parseConfig(s.device(), s.sysfs(), &c, &err)) << err;
    EXPECT_EQ(c.pwm, kPwm);
    EXPECT_EQ(c.enable, kEnable);   // found beside the PWM
    EXPECT_EQ(c.manualEnable, 1);
    EXPECT_EQ(c.autoEnable, 2);
    EXPECT_EQ(c.min, 60);
    EXPECT_EQ(c.max, 255);
    EXPECT_EQ(c.sensor, kTemp);
    ASSERT_EQ(c.curves.count("cool"), 1u);
    EXPECT_EQ(c.curves["cool"].size(), 3u);

    // By path, with the importer's sensor, a curve out of order left out.
    ASSERT_TRUE(s.setDevice(R"({"thermal": {"sensor": "/sys/class/thermal/thermal_zone0/temp"},
        "fan": {"pwm": "/sys/class/hwmon/hwmon1/pwm1", "curves": {"cool": [[50, 10], [40, 20]], "auto": [[30, 0], [90, 100]]}}})"));
    ASSERT_TRUE(fan::parseConfig(s.device(), s.sysfs(), &c, &err)) << err;
    EXPECT_EQ(c.pwm, kPwm);
    EXPECT_EQ(c.autoEnable, -1);
    EXPECT_EQ(c.sensor, "/sys/class/thermal/thermal_zone0/temp");
    EXPECT_EQ(c.curves.count("cool"), 0u);
    EXPECT_EQ(c.curves.count("auto"), 1u);

    // No usable fan.
    ASSERT_TRUE(s.setDevice(R"({"fans": [{"type": "pwm", "path": "/sys/class/hwmon/hwmon1/pwm1"}]})"));
    EXPECT_FALSE(fan::parseConfig(s.device(), s.sysfs(), &c, &err));   // the importer's array is not the block
    ASSERT_TRUE(s.setDevice(R"({"fan": {"hwmon": "nope"}})"));
    EXPECT_FALSE(fan::parseConfig(s.device(), s.sysfs(), &c, &err));
    EXPECT_EQ(err, "no hwmon named nope");
    ASSERT_TRUE(s.setDevice(R"({"fan": {"pwm": "/sys/class/hwmon/hwmon9/pwm1"}})"));
    EXPECT_FALSE(fan::parseConfig(s.device(), s.sysfs(), &c, &err));
    ASSERT_TRUE(s.setDevice(R"({"fan": {"pwm": "/etc/passwd"}})"));
    EXPECT_FALSE(fan::parseConfig(s.device(), s.sysfs(), &c, &err));
}

TEST(Fan, EachMode) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.start(makeFanModule());
    ASSERT_TRUE(rig.running("Fan"));
    // Auto (unset): the kernel's control; the session sets nothing else and keeps no timer.
    EXPECT_EQ(rig.svc.read(kEnable), "2");
    EXPECT_EQ(rig.svc.read(kPwm), "0\n");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);

    rig.setKey(fan::kModeKey, "off");
    EXPECT_EQ(rig.svc.read(kEnable), "1");
    EXPECT_EQ(rig.svc.read(kPwm), "0");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    rig.setKey(fan::kModeKey, "max");
    EXPECT_EQ(rig.svc.read(kPwm), "255");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);

    // Cool: device.json's curve, every 2 s.
    rig.setKey(fan::kModeKey, "cool");
    EXPECT_EQ(rig.svc.read(kPwm), "119");
    EXPECT_EQ(rig.host->nextDeadline(), rig.svc.clock + fan::kIntervalMs);
    rig.svc.write(kTemp, "65000\n");
    rig.advance(1000);
    EXPECT_EQ(rig.svc.read(kPwm), "119");   // not yet
    rig.advance(1000);
    EXPECT_EQ(rig.svc.read(kPwm), "197");
    rig.svc.write(kTemp, "63000\n");
    rig.advance(2000);
    EXPECT_EQ(rig.svc.read(kPwm), "197");
    rig.svc.write(kTemp, "58000\n");
    rig.advance(2000);
    EXPECT_EQ(rig.svc.read(kPwm), "181");

    // Back to auto: the kernel again, and the loop stops.
    rig.setKey(fan::kModeKey, "auto");
    EXPECT_EQ(rig.svc.read(kEnable), "2");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    // An unknown value is auto.
    rig.setKey(fan::kModeKey, "turbo");
    EXPECT_EQ(rig.svc.read(kEnable), "2");
}

TEST(Fan, AnUnreadableTemperatureRunsAtMax) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.svc.store().set(fan::kModeKey, "cool");
    rig.svc.write(kTemp, "garbage\n");
    rig.start(makeFanModule());
    EXPECT_EQ(rig.svc.read(kPwm), "255");
    EXPECT_TRUE(rig.svc.logged("cannot read the temperature"));
    rig.svc.write(kTemp, "45000\n");
    rig.advance(2000);
    EXPECT_EQ(rig.svc.read(kPwm), "130");   // falling from max: the curve at 48 °C first
}

TEST(Fan, AutoWithoutKernelControlRunsTheLoop) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(R"({"fan": {"hwmon": "pwmfan", "min": 60, "thermal_zone": "soc-thermal"}})"));
    rig.start(makeFanModule());
    EXPECT_EQ(rig.svc.read(kEnable), "1");   // the session drives it
    EXPECT_EQ(rig.svc.read(kPwm), "0");      // the built-in auto curve is quiet at 45 °C
    EXPECT_EQ(rig.host->nextDeadline(), rig.svc.clock + fan::kIntervalMs);
    rig.svc.write(kTemp, "65000\n");
    rig.advance(2000);
    EXPECT_EQ(rig.svc.read(kPwm), "167");    // 55 % at 65 °C
}

TEST(Fan, AWakeWritesTheModeAgain) {
    Rig rig;
    fakeHardware(rig.svc);
    ASSERT_TRUE(rig.svc.setDevice(kDevice));
    rig.svc.store().set(fan::kModeKey, "max");
    rig.start(makeFanModule());
    EXPECT_EQ(rig.svc.read(kPwm), "255");
    rig.svc.write(kEnable, "0\n");   // the driver forgot in the suspend
    rig.svc.write(kPwm, "0\n");
    rig.wake();
    EXPECT_EQ(rig.svc.read(kEnable), "1");
    EXPECT_EQ(rig.svc.read(kPwm), "255");
}

TEST(Fan, NoFanNoWork) {
    Rig rig;
    ASSERT_TRUE(rig.svc.setDevice(R"({"id": "no-fan"})"));
    rig.start(makeFanModule());
    ASSERT_TRUE(rig.running("Fan"));
    EXPECT_TRUE(rig.svc.logged("no fan to drive"));
    rig.setKey(fan::kModeKey, "max");
    rig.wake();
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    EXPECT_FALSE(rig.svc.exists(kPwm));
}
