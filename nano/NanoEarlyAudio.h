// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// When and how loud the menu sounds play straight to the sound card, before Android's audio service is
// up (NanoMenuPS3Boot.cpp; the card itself is NanoBootChime.cpp's). No Android code: host tested.
#pragma once

#include <math.h>
#include <stdlib.h>

namespace earlyaudio {

// Nano's volume before Android has ever saved one: what the volume bar shows then (NanoMenu's mVolume
// and mMaxVolume).
constexpr int kFirstVolume = 10;
constexpr int kFirstVolumeMax = 15;

// May this Nano use the card itself now? The card has one stream, so while Nano has it Android's audio
// service is silent.
//   overlay      the Quick Menu's process: it starts after a game or app did, and the card is theirs
//   esdeHome     the ES-DE home: its startup sound and its themes' sounds go through the audio service,
//                which is up some seconds before the boot is complete
//   setupWizard  the first setup, which has none of those sounds, whatever home is chosen
//   booted       sys.boot_completed: the card is the audio service's
inline bool cardIsOurs(bool overlay, bool esdeHome, bool setupWizard, bool booted) {
    return !overlay && !booted && (!esdeHome || setupWizard);
}

// A sound's own level times the saved volume, by the curve Android's audio service uses for music on a
// loudspeaker (AOSP's default table: 1 is -58 dB, 20 is -40, 60 is -17, 100 is 0). `savedMax` and
// `savedVolume` are persist.gammaos.nano.volmax and .volume as they are, "" when never saved.
inline float gain(float master, const char* savedMax, const char* savedVolume) {
    int max = savedMax[0] ? atoi(savedMax) : 0;
    if (max <= 0) max = kFirstVolumeMax;
    int volume = savedVolume[0] ? atoi(savedVolume) : kFirstVolume;
    if (volume <= 0) return 0.0f;   // muted
    if (volume > max) volume = max;
    const int at = (100 * volume) / max;
    float db;
    if (at <= 1) db = -58.0f;
    else if (at <= 20) db = -58.0f + (float)(at - 1) * (18.0f / 19.0f);
    else if (at <= 60) db = -40.0f + (float)(at - 20) * (23.0f / 40.0f);
    else db = -17.0f + (float)(at - 60) * (17.0f / 40.0f);
    return master * expf(db * 0.115129f);   // 10^(dB/20)
}

}  // namespace earlyaudio
