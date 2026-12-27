// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// DISPLAY-2's settings (docs/linux/DECISIONS.md CU-DISPLAY-2): rows of Settings.cpp's fragment table
// (README.md). Linux's display (display/Display.cpp) reads them when one is written and sets the
// colour on the CRTC Nano shows on (display/Display.h, "The colour"; linux/docs/display-colour.md).

// Display Settings > LiveDisplay > Night Light and Night Light Temperature (S-2/nightlight, D-3):
// Android's secure night_display_activated and night_display_color_temperature, which
// ColorDisplayService applies. Linux keeps them in two properties of its own. Shown where the CRTC
// Nano shows on has a CTM, or a gamma table alone that device.json lets Nano use (Cap::DisplayGains:
// the display's sys.thimsy.display.gains): they are a gain per channel, which either can hold.
THIMSY_SETTING_IF(DisplayGains, Secure, "night_display_activated", "persist.thimsy.night_display.activated", AsIs)
THIMSY_SETTING_IF(DisplayGains, Secure, "night_display_color_temperature", "persist.thimsy.night_display.temperature", AsIs)

// LiveDisplay > Colour Calibration's Red, Green and Blue, Saturation and Reading Mode (D-3,
// S-1/kms-colour): Nano's own keys, which LiveDisplay and the colour matrix apply on Android. On
// Linux the display composes them into the CTM and the gamma LUT, as Android composes them
// (nano/NanoDisplayColour.h). The calibration is a gain per channel too; Saturation and Reading Mode
// mix the channels, which only a CTM does (Cap::DisplayColour: sys.thimsy.display.colour).
THIMSY_SETTING_IF(DisplayGains, Prop, "persist.gammaos.nano.display.cal_r", "", AsIs)
THIMSY_SETTING_IF(DisplayGains, Prop, "persist.gammaos.nano.display.cal_g", "", AsIs)
THIMSY_SETTING_IF(DisplayGains, Prop, "persist.gammaos.nano.display.cal_b", "", AsIs)
THIMSY_SETTING_IF(DisplayColour, Prop, "persist.gammaos.nano.display.saturation", "", AsIs)
THIMSY_SETTING_IF(DisplayColour, Prop, "persist.gammaos.nano.display.reading", "", AsIs)

// Thimsy Toolbox > DC Dimming Emulation (S-25h): below device.json's panels.pwm_floor the backlight
// stays at the floor and the rest of the dimming is done in the picture, through the same colour
// properties, as a gain on every channel. Shown where those gains work and Nano shows on the built-in panel
// (Cap::DcDimming: sys.thimsy.display.dcdimming): on a monitor it would do nothing.
THIMSY_SETTING_IF(DcDimming, Prop, "persist.gammaos.dcdimmingemulation", "", AsIs)

// Thimsy Toolbox > Refresh Rate Lock and Refresh Rate (S-25b): Nano lights the panel, or the
// monitor, at the locked rate when its connector lists a mode of the same size at that rate, from
// its next start; the plane hook does the same for a game's modeset (PLANE-DISPLAY). Shown where the
// image ships both halves (Cap::RefreshLock: the marker refresh-lock, which PLANE-DISPLAY installs
// with the hook's half).
THIMSY_SETTING_IF(RefreshLock, Prop, "persist.gammaos.refresh.lock", "", AsIs)
THIMSY_SETTING_IF(RefreshLock, Prop, "persist.gammaos.refresh.rate", "", AsIs)
