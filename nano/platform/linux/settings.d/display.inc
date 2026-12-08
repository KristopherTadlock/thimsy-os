// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// DISP-OUT's settings (CU-DISP-OUT): rows of Settings.cpp's fragment table (README.md).

// Display Settings > External Display's Docked, Dual Screen and Mirror rows, and the Quick Menu's
// copy of them (FEATURE-GAPS D-2): Android's GammaosScreenArrangement.MODE_PROP. On Linux
// thimsy-session's DisplayRoute module reads it: Nano goes on the HDMI monitor only for docked
// (unset, or any value but dual and mirror, as Android reads it). Supported where Nano can show on a
// monitor at all (Cap::ExternalDisplay: the session's sys.thimsy.display.external, set when
// device.json lists an output). The Dual Screen and Mirror rows hide by their own caps
// (NanoMenuPS3Menu.cpp's ps3FeatureRowAvailable) until DUAL-1 and MIRROR turn them on.
THIMSY_SETTING_IF(ExternalDisplay, Prop, "persist.gammaos.display.mode", "", AsIs)
