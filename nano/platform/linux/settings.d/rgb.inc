// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// RGB-LED's settings (FEATURE-GAPS S-30a; docs/linux/DECISIONS.md CU-RGB-LED): rows of Settings.cpp's
// fragment table (README.md). On Android the vendor's GammaRGB daemon reads these keys; on Linux
// thimsy-session's Leds module does (rust/crates/thimsy-session/src/modules/leds.rs), on a device whose
// device.json has an RGB leds block it can drive: Cap::Leds, from ro.thimsy.device.leds, which
// thimsy-prop boot writes for that block only. Elsewhere the rows stay hidden (OA-4 R3/R4). Kept in
// the property store as they are; the module watches them and applies a change at once.
//
// Follow Screen's sampler rows, Sampling FPS (persist.gammaos.rgb.fps), Pre-FX Sampling
// (rgb.sample.pre_fx) and Saturation Boost (rgb.saturation_boost), are here too but behind
// Cap::LedFollow: RGB-FOLLOW's sampler reads them as Android's does (NanoMenuRgbFollow.cpp), and its
// led-follow marker shows them. The sampler's tuning keys (gray_tolerance, brightness_curve_exp)
// have no row and stay out. Toolbox > Start+Select LED (persist.gammaos.startselectled): thimsy-padd
// publishes Start and Select held together (sys.thimsy.padd.startselect) while it is on, and the
// Leds module flashes on it (CU-RGB-LED-7, CU-RGB-LED-12).

// Settings > RGB and Quick Menu > Device > RGB: Effect (gammargb.control "off", or rgb.effect
// "follow", "none" or "1" to "5"; Nano writes rgb.enable with it), LED Colour (the custom key and its
// mirror), LED Brightness, Scale with Brightness, Effect Speed, Fade, Split LEDs and Split Colours.
// Toolbox > RGB LED is rgb.enable; Toolbox > Start+Select LED is startselectled.
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.enable", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammargb.control", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.effect", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.effect_speed", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.led_brightness", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.min_led_brightness", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.scale_with_brightness", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.split", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.color_split", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.left_hex_custom", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.right_hex_custom", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.fade.enable", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.rgb.fade.fps", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.primary.rgb_hex", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.primary.rgb_hex_custom", "", AsIs)
THIMSY_SETTING_IF(Leds, Prop, "persist.gammaos.startselectled", "", AsIs)

// Settings > RGB's sampler rows (Follow Screen): shown once RGB-FOLLOW's sampler is installed.
THIMSY_SETTING_IF(LedFollow, Prop, "persist.gammaos.rgb.fps", "", AsIs)
THIMSY_SETTING_IF(LedFollow, Prop, "persist.gammaos.rgb.sample.pre_fx", "", AsIs)
THIMSY_SETTING_IF(LedFollow, Prop, "persist.gammaos.rgb.saturation_boost", "", AsIs)

// The Effect chooser offers effect N only while effectN.supported is "1" (ps3RgbEffectList, which
// reads the property directly). The Leds module writes them at start: read-only for Nano.
THIMSY_SETTING_IF(Leds, PropReadOnly, "persist.gammaos.rgb.effect1.supported", "", AsIs)
THIMSY_SETTING_IF(Leds, PropReadOnly, "persist.gammaos.rgb.effect2.supported", "", AsIs)
THIMSY_SETTING_IF(Leds, PropReadOnly, "persist.gammaos.rgb.effect3.supported", "", AsIs)
THIMSY_SETTING_IF(Leds, PropReadOnly, "persist.gammaos.rgb.effect4.supported", "", AsIs)
THIMSY_SETTING_IF(Leds, PropReadOnly, "persist.gammaos.rgb.effect5.supported", "", AsIs)
