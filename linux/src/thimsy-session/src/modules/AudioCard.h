// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The AudioCard module (AUDIO-ROUTE; FEATURE-GAPS D-8; DECISIONS.md CU-AUDIO-ROUTE): the sound card
// follows External Display > Audio Output and the dock while the system runs, not only at Nano's
// start.
//
//   - It chooses the card again (core/AudioRoute.h, the same rule as Session.cpp's Nano start) when
//     persist.gammaos.display.audio, sys.thimsy.display.docked, sys.gammaos.display.main_now (Dual
//     Screen arranged or not) or sys.thimsy.audio.a2dp (AUDIO-BT:
//     thimsy-btaudio's "a Bluetooth sink is connected") changes, and 300 ms after a drm or
//     sound uevent (a connector plugged in, an HDMI sound card registering), and publishes it as
//     sys.thimsy.audio.card whenever it changes. Nano's AudioAlsa and the routing PCM read that key.
//   - Each game gets ALSA_CARD from it, chosen again at the launch: this contribution is the game's
//     one source of ALSA_CARD (session.md, "Shared runtime keys"). So a change made in the menu
//     reaches the next game.
//   - Nano and each game get THIMSY_AUDIO_ROUTE, which /etc/alsa/conf.d/20-route.conf reads: "live"
//     ends "default" in the routing PCM, which moves an open stream to the new card; "launch" ends
//     it in the card's own dmix, chosen when the stream opens. persist.thimsy.audio.route picks it
//     ("live" unless it says "launch"), and a program whose ABI has no routing plugin on the image
//     gets "launch".
//
//   - While sys.thimsy.audio.a2dp says "1" it also chooses again every 5 s, so a thimsy-btaudio
//     that died (its key left at "1") sends the sound back to the wired card (CU-AUDIO-BT-5).
//
// Nothing runs per frame: the module wakes on those key changes and uevents only, and on the 5 s
// check while a Bluetooth sink is said to be connected.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeAudioCardModule();

}  // namespace session
}  // namespace thimsy
