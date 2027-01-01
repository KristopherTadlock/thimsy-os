// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PADD-XFORM's padd settings (docs/linux/controls.md 11.8; DECISIONS.md CU-PADD-XFORM): the pad
// transforms, remaps, combos, axis-to-button, button-to-axis, blacklist, user calibration and the
// built-in motor, Android's keys (gammapad's; nano/NanoPadTransform.h names the same, and padd's
// core/Xform.cpp checks each against it). Each is a setting Nano's Gamepad Settings row writes on
// Linux, so it shows there; persist.gammaos.gamepad. is already watched as a prefix. The calibrating
// key is Nano's runtime key while its wizard is open, watched on its own. No include guard: the
// header reads this file three times.
THIMSY_PADD_KEY(kInvertLeftKey, "persist.gammaos.gamepad.invert_left")
THIMSY_PADD_KEY(kInvertRightKey, "persist.gammaos.gamepad.invert_right")
THIMSY_PADD_KEY(kAnalogToDpadKey, "persist.gammaos.gamepad.analog_to_dpad")
THIMSY_PADD_KEY(kDpadToAnalogKey, "persist.gammaos.gamepad.dpad_to_analog")
THIMSY_PADD_KEY(kDpadThresholdKey, "persist.gammaos.gamepad.dpad_threshold")
THIMSY_PADD_KEY(kSensitivityKey, "persist.gammaos.gamepad.global_sensitivity")
THIMSY_PADD_KEY(kRemapButtonsKey, "persist.gammaos.gamepad.remap_btn")
THIMSY_PADD_KEY(kRemapAxesKey, "persist.gammaos.gamepad.remap_axis")
THIMSY_PADD_KEY(kComboMapKey, "persist.gammaos.gamepad.combo_map")
THIMSY_PADD_KEY(kAxisButtonsKey, "persist.gammaos.gamepad.axis_btn")
THIMSY_PADD_KEY(kButtonAxesKey, "persist.gammaos.gamepad.btn_axis")
THIMSY_PADD_KEY(kBlacklistKey, "persist.gammaos.gamepad.blacklist_pass")
THIMSY_PADD_KEY(kCalAxisLeftXKey, "persist.gammaos.gamepad.cal_axis0")
THIMSY_PADD_KEY(kCalAxisLeftYKey, "persist.gammaos.gamepad.cal_axis1")
THIMSY_PADD_KEY(kCalAxisRightXKey, "persist.gammaos.gamepad.cal_axis3")
THIMSY_PADD_KEY(kCalAxisRightYKey, "persist.gammaos.gamepad.cal_axis4")
THIMSY_PADD_KEY(kPwmEnableKey, "persist.gammaos.gamepad.pwm_enable")
THIMSY_PADD_KEY(kPwmIntensityKey, "persist.gammaos.gamepad.pwm_intensity")
// D-pad Acts As (nano/NanoDpadAxis.h names the same, checked in core/Router.cpp; CU-DPAD-AXIS). The reset is
// Nano's row. The kept mode is padd's own, with the reset off. The mode in use is written by padd and Nano's
// Quick Menu; the said key is padd's word to the session, for the notice.
// The default is Nano's, written with each launch.
THIMSY_PADD_KEY(kDpadAxisResetKey, "persist.gammaos.gamepad.dpad_axis_reset")
THIMSY_PADD_KEY(kDpadAxisKeptKey, "persist.gammaos.gamepad.dpad_axis_kept")
THIMSY_PADD_KEY(kDpadAxisKey, "sys.gammaos.gamepad.dpad_axis")
THIMSY_PADD_KEY(kDpadAxisSaidKey, "sys.gammaos.gamepad.dpad_axis_said")
THIMSY_PADD_KEY(kDpadAxisDefaultKey, "sys.gammaos.gamepad.dpad_axis_default")
THIMSY_PADD_KEY(kCalibratingKey, "sys.gammaos.gamepad.calibrating")
THIMSY_PADD_SETTING(kInvertLeftKey)
THIMSY_PADD_SETTING(kInvertRightKey)
THIMSY_PADD_SETTING(kAnalogToDpadKey)
THIMSY_PADD_SETTING(kDpadToAnalogKey)
THIMSY_PADD_SETTING(kDpadThresholdKey)
THIMSY_PADD_SETTING(kSensitivityKey)
THIMSY_PADD_SETTING(kRemapButtonsKey)
THIMSY_PADD_SETTING(kRemapAxesKey)
THIMSY_PADD_SETTING(kComboMapKey)
THIMSY_PADD_SETTING(kAxisButtonsKey)
THIMSY_PADD_SETTING(kButtonAxesKey)
THIMSY_PADD_SETTING(kBlacklistKey)
THIMSY_PADD_SETTING(kCalAxisLeftXKey)
THIMSY_PADD_SETTING(kCalAxisLeftYKey)
THIMSY_PADD_SETTING(kCalAxisRightXKey)
THIMSY_PADD_SETTING(kCalAxisRightYKey)
THIMSY_PADD_SETTING(kPwmEnableKey)
THIMSY_PADD_SETTING(kPwmIntensityKey)
THIMSY_PADD_SETTING(kDpadAxisResetKey)
THIMSY_PADD_WATCH(kDpadAxisKey)
THIMSY_PADD_WATCH(kCalibratingKey)
