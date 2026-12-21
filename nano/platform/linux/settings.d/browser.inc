// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// BROWSER's setting (parity item 18, docs/linux/DECISIONS.md CU-BROWSER): a row of Settings.cpp's
// fragment table (README.md).

// Network > Default Browser: the browser package the user picked (Linux: a browser definition's
// "emu:<id>", such as emu:cog). The audit counts it among the keys Android's other processes act on
// (test_nano_ratchets.py's ANDROID_CONSUMED_KEYS), so it is a gated row here, not one of
// kNanoPreferences. On Linux Nano's launchUrl is its only reader (padd takes the browser from the
// session's sys.thimsy.game.browser). Supported only on an image carrying a browser
// (Cap::WebBrowser, the web-browser marker), where the row shows.
THIMSY_SETTING_IF(WebBrowser, Prop, "persist.gammaos.nano.browser_pkg", "", AsIs)
