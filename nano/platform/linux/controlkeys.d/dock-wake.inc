// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// DOCK-WAKE's control key (CU-W40-D7-4): a row of ControlKeys.cpp's table (README.md), also a row of
// tools/nano-tree/control-keys.d/dock-wake.json.

// Nano's wake from its home's own sleep loop: on Android it injects KEYCODE_WAKEUP, so PowerManager
// wakes. On Linux a real sleep is woken by the kernel and the session restores it; but docked on
// outside power the session dozes (its Doze module), and a controller's button wakes only Nano's
// loop, so the same write ends the session's doze: its request "wake". Outside a doze the session
// does nothing with it. Replaces kControlRows' Reset row; the reset to "0" stays.
{"sys.gammaos.nano.dowake", "1", Action::Session, "wake", "0"},
