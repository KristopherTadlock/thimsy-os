// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/AudioRoute.h"

namespace thimsy {
namespace session {
namespace {

bool isAlnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

AudioRoute builtin(const AudioCards& cards, const std::string& why) {
    AudioRoute r;
    r.out = AudioOut::Builtin;
    r.card = cards.builtin.empty() ? "0" : cards.builtin;
    r.why = why;
    return r;
}

}  // namespace

std::string_view trimLikeJava(std::string_view v) {
    while (!v.empty() && static_cast<unsigned char>(v.front()) <= ' ') v.remove_prefix(1);
    while (!v.empty() && static_cast<unsigned char>(v.back()) <= ' ') v.remove_suffix(1);
    return v;
}

AudioRoute chooseAudioRoute(const AudioCards& cards, const AudioFacts& facts) {
    if (trimLikeJava(facts.value) == "speakers") return builtin(cards, "Audio Output is Built-in Speakers");
    if (!facts.hdmiConnected) return builtin(cards, "no HDMI connector is connected");
    if (!facts.docked) return builtin(cards, "the HDMI monitor shows no picture from Nano (Docked, D-2)");
    if (cards.hdmi.empty()) return builtin(cards, "device.json names no HDMI sound card");
    if (cards.hdmi == cards.builtin) return builtin(cards, "device.json's HDMI sound card is the built-in one");
    if (!facts.hdmiCardFound) return builtin(cards, "HDMI sound card " + cards.hdmi + " is not there");
    if (!cards.hdmiName.empty() && facts.hdmiCardId != alsaCardId(cards.hdmiName)) {
        return builtin(cards, "card " + cards.hdmi + " is '" + facts.hdmiCardId + "', not device.json's HDMI card " +
                                  cards.hdmiName);
    }
    AudioRoute r;
    r.out = AudioOut::Hdmi;
    r.card = cards.hdmi;
    r.why = "Audio Output is Monitor and Nano is docked on HDMI";
    return r;
}

bool isHdmiConnector(std::string_view name) {
    // card<N>-<type>-<n>: the connector type follows the first '-'.
    size_t dash = name.find('-');
    if (dash == std::string_view::npos || name.compare(0, 4, "card") != 0) return false;
    return name.compare(dash + 1, 5, "HDMI-") == 0;
}

bool connectorConnected(std::string_view status) {
    while (!status.empty() && (status.back() == '\n' || status.back() == '\r' || status.back() == ' ' ||
                               status.back() == '\t')) {
        status.remove_suffix(1);
    }
    return status == "connected";
}

std::string alsaCardId(std::string_view name) {
    std::string id;
    for (char c : name) {
        if (id.size() >= 15) break;
        if (isAlnum(c)) id += c;
    }
    return id;
}

}  // namespace session
}  // namespace thimsy
