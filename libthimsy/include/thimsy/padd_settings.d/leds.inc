// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// RGB-LED's padd keys (docs/linux/DECISIONS.md CU-RGB-LED-7, CU-RGB-LED-12): Start+Select LED.
// Not a THIMSY_PADD_SETTING: Nano's row for it is settings.d/rgb.inc's, shown only on a device with
// RGB LEDs (Cap::Leds), not on every device as kPaddSettings' rows are.
THIMSY_PADD_KEY(kStartSelectLedKey, "persist.gammaos.startselectled")
// What padd publishes while the setting is on: "1" while Start and Select are held together on one
// pad, "0" after (core/StartSelect.h); thimsy-session's Leds module flashes on its turning "1".
THIMSY_PADD_KEY(kStartSelectKey, "sys.thimsy.padd.startselect")
THIMSY_PADD_WATCH(kStartSelectLedKey)
