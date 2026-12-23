// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/TriggerGate.h"

namespace padd {

namespace {

nanotrig::ChordGate::SideConfig sideOf(const TriggerSide& s) { return {s.present, s.hasKey, kTriggerMax}; }

}  // namespace

void TriggerGate::configure(TriggerSide left, TriggerSide right) {
    gate_.configure(sideOf(left), sideOf(right));
    keyCode_[0] = left.keyCode;
    keyCode_[1] = right.keyCode;
}

int TriggerGate::onAxis(int t, int v255, std::vector<KeyEdge>* edges, bool* drop) {
    append(gate_.onAxis(t, v255), edges);
    if (drop) *drop = gate_.blocked(t);
    return gate_.present(t) ? gate_.output(t) : v255;
}

void TriggerGate::setChord(bool on, std::vector<std::pair<int, int>>* outputs) {
    const int before[2] = {output(0), output(1)};
    gate_.setChord(on);
    if (!outputs) return;
    for (int t = 0; t < 2; ++t)
        if (output(t) != before[t]) outputs->push_back({t, output(t)});
}

void TriggerGate::append(const nanotrig::ChordGate::Edges& e, std::vector<KeyEdge>* edges) const {
    if (!edges) return;
    for (int t = 0; t < 2; ++t)
        if (e.side[t] != 0) edges->push_back({keyCode_[t], e.side[t] > 0});
}

}  // namespace padd
