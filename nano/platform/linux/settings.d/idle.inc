// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Developer Options' Stay Awake While Charging (parity-13; FEATURE-GAPS S-21): Android's global
// stay_on_while_plugged_in ("7" on, "0" off, as the XMB row writes), kept as a property Nano's
// idle timer reads (NanoIdlePolicy.h: pauseTimer while outside power is in). Shown once
// thimsy-nano installs the stay-awake marker (Cap::StayAwake).
THIMSY_SETTING_IF(StayAwake, Global, "stay_on_while_plugged_in", "persist.thimsy.power.stay_awake", AsIs)
