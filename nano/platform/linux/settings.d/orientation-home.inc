// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// ORIENT's home rows (W40-D4b, FEATURE-GAPS D-6a; DECISIONS.md CU-W40-D4-2): rows of Settings.cpp's
// fragment table (README.md).

// Display > Screen Orientation: Nano's own home, turned on the panel by display/Display.cpp from
// Nano's next start (a change starts Nano again: Settings.cpp's restartForTurn). Android's
// WindowManager reads the key there; on Linux Nano is its only reader. Its Auto choice shows only with
// Cap::Accelerometer (NanoMenuPS3Menu.cpp's ps3BindingOptions): the session's Accel module
// reads the IIO accelerometer, publishes its turn (sys.thimsy.accel.turn) and asks for a new
// Nano when it changes under the home (IIO-ACCEL, CU-IIO-ACCEL-1).
THIMSY_SETTING(Prop, "persist.gammaos.nano.orientation", "", AsIs)
// Display > Force Orientation (parity item 20): forces every app and ROM game, above its per-app
// entry (NanoOrientToken.h rule 2; the Launcher and the overlay's live turn read it). Shown only
// where per-app orientation is in the image (Cap::AppOrientation's marker).
THIMSY_SETTING_IF(AppOrientation, Prop, "persist.gammaos.nano.orient_mode", "", AsIs)
