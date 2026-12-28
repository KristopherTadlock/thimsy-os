// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Sounds module (modules/Sounds.h): Charging Sounds plays charging.wav when outside power comes
// (never on the charge screen), Screen Lock Sounds plays unlock.wav after a wake (each on unless its
// key is "0"), each only with its feature marker and its file; a wake kept dark plays no unlock, and
// the sleep again after it no lock;
// the sound goes to Nano's card. The lock sound before the suspend waits for aplay (runWait) and is
// left to the E2E and the device: here it would start a real process, so the tests below ship no
// lock.wav and read the module's "nothing played" line instead.
#include <memory>
#include <string>

#include "gtest/gtest.h"
#include "modules/Charge.h"
#include "modules/Sounds.h"
#include "session_power_fakes.h"

using namespace thimsy;
using namespace thimsy::session;
using power_test::Rig;

namespace {

void outside(Rig* r, bool online) { r->services.supply("usb", "USB", {{"online", online ? "1" : "0"}}); }

void ship(Rig* r, const char* marker, const char* file) {
    r->services.write(std::string(kFeaturesDir) + "/" + marker, "");
    r->services.write(std::string(kSoundsDir) + "/" + file, "RIFF");
}

}  // namespace

TEST(SoundsRules, ChargingIsOnUnlessOffLockOnlyWhenOn) {
    EXPECT_TRUE(chargingSoundOn(true, ""));
    EXPECT_TRUE(chargingSoundOn(true, "1"));
    EXPECT_FALSE(chargingSoundOn(true, "0"));
    EXPECT_FALSE(chargingSoundOn(false, "1"));
    EXPECT_TRUE(lockSoundOn(true, ""));     // as Nano's row reads an unset key
    EXPECT_TRUE(lockSoundOn(true, "1"));
    EXPECT_FALSE(lockSoundOn(true, "0"));
    EXPECT_FALSE(lockSoundOn(false, ""));   // no marker (the Cube check): off, the default today
}

TEST(SoundsModule, PluggingInPlaysTheChargingSoundOnNanosCard) {
    Rig r(makeSoundsModule(), "{\"audio\": {\"card_index\": 1}}");
    ship(&r, "charging-sounds", "charging.wav");
    outside(&r, false);
    r.start();
    outside(&r, true);
    r.uevent();
    ASSERT_EQ(r.services.spawned.size(), 1u);
    const SpawnSpec& s = r.services.spawned[0];
    ASSERT_EQ(s.argv.size(), 5u);
    EXPECT_EQ(s.argv[0], "/tools/aplay");
    EXPECT_EQ(s.argv[3], "default");
    EXPECT_EQ(s.argv[4], r.services.sysfs().path("/usr/share/thimsy/sounds/charging.wav"));
    ASSERT_EQ(s.env.size(), 1u);
    EXPECT_EQ(s.env[0], "ALSA_CARD=1");
    r.uevent();   // still in: no second sound
    EXPECT_EQ(r.services.spawned.size(), 1u);

    // Nano now plays on the HDMI card: so does the next sound.
    Env env;
    env.set("ALSA_CARD", "0");
    r.host->nanoEnvironment(env);
    outside(&r, false);
    r.uevent();
    outside(&r, true);
    r.uevent();
    ASSERT_EQ(r.services.spawned.size(), 2u);
    EXPECT_EQ(r.services.spawned[1].env[0], "ALSA_CARD=0");
}

// RK817's driver tells of the pulled cable while the battery still reads "Charging", and of nothing after.
TEST(SoundsModule, TheNextPlugInSoundsAfterAnUnplugWithAStaleStatus) {
    Rig r(makeSoundsModule());
    ship(&r, "charging-sounds", "charging.wav");
    r.services.supply("battery", "Battery", {{"capacity", "60"}, {"status", "Charging"}});
    outside(&r, true);
    r.start();
    outside(&r, false);
    r.uevent();
    EXPECT_TRUE(r.services.spawned.empty());
    r.services.supply("battery", "Battery", {{"status", "Discharging"}});   // no event for this
    outside(&r, true);
    r.uevent();
    EXPECT_EQ(r.services.spawned.size(), 1u);
}

TEST(SoundsModule, ChargingSoundsOffOrNotShippedPlaysNothing) {
    Rig r(makeSoundsModule());
    ship(&r, "charging-sounds", "charging.wav");
    outside(&r, false);
    r.start();
    r.services.store().set(kChargingSoundKey, "0");
    outside(&r, true);
    r.uevent();
    EXPECT_TRUE(r.services.spawned.empty());

    Rig noMarker(makeSoundsModule());
    noMarker.services.write("/usr/share/thimsy/sounds/charging.wav", "RIFF");
    outside(&noMarker, false);
    noMarker.start();
    outside(&noMarker, true);
    noMarker.uevent();
    EXPECT_TRUE(noMarker.services.spawned.empty());

    Rig noFile(makeSoundsModule());
    noFile.services.write("/usr/share/thimsy/features/charging-sounds", "");
    outside(&noFile, false);
    noFile.start();
    outside(&noFile, true);
    noFile.uevent();
    EXPECT_TRUE(noFile.services.spawned.empty());
    EXPECT_TRUE(noFile.services.logged("nothing played"));
}

TEST(SoundsModule, NoChargingSoundOnTheChargeScreen) {
    Rig r(makeSoundsModule());
    ship(&r, "charging-sounds", "charging.wav");
    outside(&r, true);   // a charger-mode boot: the charger switched the device on
    r.start();
    r.services.store().set(kKeyChargeState, "charging");
    outside(&r, false);
    r.uevent();
    outside(&r, true);   // pulled out and plugged in again on the charge screen: Android plays nothing
    r.uevent();
    EXPECT_TRUE(r.services.spawned.empty());

    r.services.store().set(kKeyChargeState, "poweroff");   // the power-off after it: nothing either
    outside(&r, false);
    r.uevent();
    outside(&r, true);
    r.uevent();
    EXPECT_TRUE(r.services.spawned.empty());

    r.services.store().set(kKeyChargeState, "boot");   // Power held: the device booted, as any boot
    outside(&r, false);
    r.uevent();
    outside(&r, true);
    r.uevent();
    ASSERT_EQ(r.services.spawned.size(), 1u);
    EXPECT_EQ(r.services.spawned[0].argv[4], r.services.sysfs().path("/usr/share/thimsy/sounds/charging.wav"));
}

TEST(SoundsModule, UnlockAfterAWakeOnlyWhenOnAndLit) {
    Rig r(makeSoundsModule());
    ship(&r, "lock-sounds", "unlock.wav");
    r.start();
    r.services.store().set(kLockSoundKey, "0");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.spawned.empty());   // turned off
    r.services.store().set(kLockSoundKey, "1");
    r.sleepSteps(SleepPhase::PostWake);
    ASSERT_EQ(r.services.spawned.size(), 1u);
    EXPECT_EQ(r.services.spawned[0].argv[4], r.services.sysfs().path("/usr/share/thimsy/sounds/unlock.wav"));
    r.services.dark = true;   // PlugWake kept this wake dark
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(r.services.spawned.size(), 1u);
}

TEST(SoundsModule, ADarkScreenPlaysNoLockSound) {
    Rig r(makeSoundsModule());
    r.services.write(std::string(kFeaturesDir) + "/lock-sounds", "");   // no lock.wav: no runWait
    r.start();
    r.services.store().set(kLockSoundKey, "1");
    r.services.dark = true;   // the sleep again after a wake PlugWake kept dark
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_FALSE(r.services.logged("lock.wav"));
    EXPECT_TRUE(r.services.spawned.empty());
    r.services.dark = false;   // a lit screen going to sleep: the lock sound would play
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_TRUE(r.services.logged("/sounds/lock.wav: nothing played"));
}

TEST(SoundsModule, NoLockSoundWithoutItsMarker) {
    Rig r(makeSoundsModule());
    r.services.write("/usr/share/thimsy/sounds/unlock.wav", "RIFF");
    r.start();
    r.services.store().set(kLockSoundKey, "1");
    r.sleepSteps(SleepPhase::PostWake);
    r.sleepSteps(SleepPhase::PreSuspend);   // no marker: no runWait either
    EXPECT_TRUE(r.services.spawned.empty());
}
