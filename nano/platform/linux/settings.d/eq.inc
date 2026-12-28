// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// EQ's settings (S-1/audio, S-15; docs/linux/DECISIONS.md CU-EQ-8): rows of Settings.cpp's fragment
// table (README.md). Settings > EQ and its four sub-pages write these keys (NanoMenuPS3Menu.cpp's
// GammaEQ bindings, the ps3BumpEqSeq counter), the Control Center's EQ tile writes Enable EQ,
// and thimsy-eq's alsa-lib plugin reads them (through nano/GammaEqDsp.h), as AudioFlinger does on
// Android. Kept under Android's names, as they are. Each row is supported only while the image ships the plugin (Cap::SpeakerEq: thimsy-eq installs the marker
// /usr/share/thimsy/features/speaker-eq), so without it the EQ rows stay hidden (OA-4 R3/R4).
//
// The 34 persist keys GammaEqDsp.h and the menu name. One more EQ name, sys.gammaeq.route.spk, is
// AudioFlinger's speaker-route flag, not a setting: on Linux the plugin works the route out from
// the session's sys.thimsy.audio.card (src/EqGate.h).

// The master switches (Enable EQ, Speaker Only, the hidden force-every-output switch) and the
// global gains (Preamp, Postgain).
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.gammaeq.enable", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.gammaeq.force", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.gammaeq.postgain_db", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.gammaeq.preamp_db", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.gammaeq.spk_only", "", AsIs)

// The five bands, in dB.
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.eq.bass", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.eq.high_mid", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.eq.low_mid", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.eq.mid", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.eq.treble", "", AsIs)

// Crystalizer.
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst.amount", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst.hz", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst.mix", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst.postgain_db", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.cryst.pregain_db", "", AsIs)

// Bass Limiter.
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.lbp", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.lbp.atk", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.lbp.fc", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.lbp.rel", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.lbp.thr", "", AsIs)

// Mid Protector.
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp.atk", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp.hpf", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp.lpf", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp.rel", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.mp.thr", "", AsIs)

// Stereo Widener.
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide.amount", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide.hpf", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide.limit", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide.mix", "", AsIs)
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.wide.pre", "", AsIs)

// The menu's counter, which tells Android's AudioFlinger to load the settings again (ps3BumpEqSeq).
THIMSY_SETTING_IF(SpeakerEq, Prop, "persist.sys.spk.peq.seq", "", AsIs)
