/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Whether the speaker EQ runs on a stream (FEATURE-GAPS S-15; DECISIONS.md CU-EQ-3, CU-EQ-4).
//
// Android's rule, as DrasticRunner's AAudio sink applies it (aaApplyGammaEq) on top of
// GammaEqDsp.h's switches:
//
//     on = enable && (force || !speakerOnly || (speakerRouted && !headphones))
//
// enable is persist.sys.gammaeq.enable (default off), force persist.sys.gammaeq.force (default
// off), speakerOnly persist.sys.gammaeq.spk_only (default on, the Speaker Only row). On Android
// speakerRouted is AudioFlinger's sys.gammaeq.route.spk and headphones the jack's extcon. On Linux:
//   - speakerRouted: the stream plays on the built-in card (device.json's audio.card_index). With
//     THIMSY_AUDIO_ROUTE=live (AUDIO-ROUTE's routing PCM moves the stream) that is the card the
//     session chose, sys.thimsy.audio.card; otherwise the card the stream opened on.
//   - headphones: sys.thimsy.audio.headphones is "1" (the session's Jack module: the jack's extcon
//     or its input switch).
#pragma once

#include "EqProps.h"

namespace thimsyeq {

struct GateFacts {
    bool enable = false;
    bool force = false;
    bool speakerOnly = true;
    bool speakerRouted = true;
    bool headphones = false;
};

bool eqOn(const GateFacts& f);

// The card the stream plays on now: with live routing the session's card (when the key names one),
// else the card it opened on.
int streamCard(bool live, int routeCard, int openCard);

// The gate's facts from a snapshot, for a stream that opened on openCard, on a device whose built-in
// card is builtinCard.
GateFacts gateFacts(const Snapshot& snap, bool live, int openCard, int builtinCard);

}  // namespace thimsyeq
