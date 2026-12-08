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

#include "EqGate.h"

namespace thimsyeq {

bool eqOn(const GateFacts& f) {
    return f.enable && (f.force || !f.speakerOnly || (f.speakerRouted && !f.headphones));
}

int streamCard(bool live, int routeCard, int openCard) {
    return live && routeCard >= 0 ? routeCard : openCard;
}

GateFacts gateFacts(const Snapshot& snap, bool live, int openCard, int builtinCard) {
    GateFacts f;
    f.enable = androidBool(snap.find(kKeyEnable), false);
    f.force = androidBool(snap.find(kKeyForce), false);
    f.speakerOnly = androidBool(snap.find(kKeySpeakerOnly), true);
    f.speakerRouted = streamCard(live, snap.routeCard, openCard) == builtinCard;
    const std::string* hp = snap.find(kKeyHeadphones);
    f.headphones = hp != nullptr && *hp == "1";
    return f;
}

}  // namespace thimsyeq
