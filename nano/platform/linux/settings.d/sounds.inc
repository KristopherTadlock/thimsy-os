// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// SESSION-POWER's settings (docs/linux/DECISIONS.md CU-SESSION-POWER): rows of Settings.cpp's
// fragment table (README.md). Settings > Sound Settings' two Android system sounds, kept as
// properties thimsy-session's Sounds module reads when it would play one (FEATURE-GAPS S-24).

// Charging Sounds (S-2/chargingsounds, S-24b): Android's secure charging_sounds_enabled, "1" or "0".
// The Sounds module plays charging.wav when outside power comes unless it reads "0" (unset is on, as
// Nano's row shows it). Shown once the image ships the sound and its marker (Cap::ChargingSounds).
THIMSY_SETTING_IF(ChargingSounds, Secure, "charging_sounds_enabled", "persist.thimsy.sound.charging", AsIs)

// Screen Lock Sounds (S-2/locksounds, S-24c): Android's system lockscreen_sounds_enabled, "1" or "0".
// The Sounds module plays lock.wav before a sleep and unlock.wav after the wake unless it reads "0".
// Hidden until the Cube shows the sounds play on sleep and wake in Nano mode (Cap::LockSounds, whose
// marker comes only then; TODO.md, SESSION-POWER).
THIMSY_SETTING_IF(LockSounds, System, "lockscreen_sounds_enabled", "persist.thimsy.sound.lock", AsIs)
