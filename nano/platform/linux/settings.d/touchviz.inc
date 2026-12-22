// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Developer Options' Show Touches and Pointer Location (parity-13; FEATURE-GAPS S-21): Android's
// system show_touches and pointer_location, kept as properties Nano reads when it draws them
// (NanoTouchViz.h). Shown only where the device has a touchscreen and thimsy-nano installs the
// touch-viz marker (Cap::TouchViz); the ARC-S has no panel touch, so both rows hide there.
THIMSY_SETTING_IF(TouchViz, System, "show_touches", "persist.thimsy.touch.show", AsIs)
THIMSY_SETTING_IF(TouchViz, System, "pointer_location", "persist.thimsy.touch.pointer", AsIs)
