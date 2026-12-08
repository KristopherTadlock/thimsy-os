// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Sounds module (SESSION-POWER; FEATURE-GAPS S-24; DECISIONS.md CU-SESSION-POWER): Settings >
// Sound Settings' Charging Sounds and Screen Lock Sounds, the Android system sounds Nano mode keeps.
//
//   charging  outside power goes from out to in (a power_supply uevent): charging.wav, when
//             persist.thimsy.sound.charging is not "0" (Nano's Charging Sounds row, Android's
//             secure charging_sounds_enabled; unset is on, as on Android).
//   lock      before the device sleeps: lock.wav (waited for, under a second, so it is heard before
//             the suspend); after the wake, once the screen is lit: unlock.wav. Neither while the
//             screen is kept dark (PlugWake's dark wake and the sleep again after it). When
//             persist.thimsy.sound.lock is not "0" (Screen Lock Sounds, Android's system
//             lockscreen_sounds_enabled; unset is on, as Nano's row and Android read it).
//
// Each needs its feature marker (/usr/share/thimsy/features/charging-sounds, lock-sounds), which
// also shows the Settings row (Cap::ChargingSounds, Cap::LockSounds), and its sound file in
// /usr/share/thimsy/sounds. The lock-sounds marker is not installed until the Cube shows that Screen
// Lock Sounds play on sleep and wake in Nano mode (TODO.md, SESSION-POWER): until then nothing plays
// and the row stays hidden, so the lock sounds' default is off on Linux today (the plan's default 0)
// while an unset key still reads as Nano's row shows it once the marker comes (CU-SESSION-POWER-8).
// A doze runs no module step, so it plays no lock sound.
//
// Sounds play with aplay on ALSA's "default" (the dmix), with the ALSA_CARD Nano was given (read
// from Nano's environment at its start), so they mix with Nano's and a game's sound.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {

constexpr const char kSoundsDir[] = "/usr/share/thimsy/sounds";
constexpr const char kFeaturesDir[] = "/usr/share/thimsy/features";
constexpr const char kChargingSoundKey[] = "persist.thimsy.sound.charging";
constexpr const char kLockSoundKey[] = "persist.thimsy.sound.lock";

// Whether a sound is on, from its marker and its key's value ("" when unset).
bool chargingSoundOn(bool marker, const std::string& value);
bool lockSoundOn(bool marker, const std::string& value);

std::unique_ptr<Module> makeSoundsModule();

}  // namespace session
}  // namespace thimsy
