// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// AUDIO-BT's settings (S-25e, S-1/audio; docs/linux/DECISIONS.md CU-AUDIO-BT): rows of Settings.cpp's
// fragment table (README.md).

// Multi-Volume (Settings > Thimsy Toolbox, the PS3 menu's row; "true" or "false", off by default):
// Android's key, kept under its own name. thimsy-session reads it at each volume key and each change
// of output: while it is on, the speaker, the headphones, HDMI and a Bluetooth sink each keep their
// own level (persist.thimsy.audio.volume.<output>), and the Jack module follows the headphone jack
// for it. Shown while the image ships the session's support and its marker (Cap::MultiVolume,
// /usr/share/thimsy/features/multi-volume).
THIMSY_SETTING_IF(MultiVolume, Prop, "persist.gammaos.audio.multivolume", "", AsIs)
