// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// External Display > Audio Output (FEATURE-GAPS D-8; DECISIONS.md W37-docs-3, W38-audio): the sound
// card Nano gets as ALSA_CARD, and so every game Nano starts (they inherit Nano's environment).
// Pure: the session reads the key, device.json and the connectors, and passes them in.
//
//   persist.gammaos.display.audio
//     "speakers"                    the built-in card;
//     "monitor" (the default), unset, or any other value
//                                   the HDMI card when an HDMI connector reads "connected", Nano
//                                   shows its picture there (sys.thimsy.display.docked is "1") and
//                                   the HDMI card device.json names is there; else the built-in card.
//
// The same rule as Android's GammaosMonitorAudio.register(present, value): only "speakers" keeps the
// sound off a monitor in the display arrangement, and the value is trimmed first (Java's trim(): every
// char <= ' ' at either end), so " speakers" and "speakers\n" are Built-in Speakers too. A connected
// monitor counts only while Docked shows the picture on it (D-2 sets the key; nothing sets it yet, so
// until D-2 lands the sound stays on the built-in card; W38-audio-7). Android likewise registers the
// monitor's sound only while the monitor is in the arrangement. device.json's audio.card_index is the
// built-in card (0 without one);
// audio.hdmi_card_index the HDMI card (none without one: such a device always uses the built-in card),
// and audio.hdmi_card, when given, the card's name, which /proc/asound/card<N>/id must match.
#pragma once

#include <string>
#include <string_view>

namespace thimsy {
namespace session {

constexpr const char kKeyDisplayAudio[] = "persist.gammaos.display.audio";
// "1" while Nano shows its picture on the HDMI monitor (Docked, FEATURE-GAPS D-2). D-2's Docked code
// sets it; nothing sets it yet.
constexpr const char kKeyDisplayDocked[] = "sys.thimsy.display.docked";

// device.json's audio cards.
struct AudioCards {
    std::string builtin = "0";   // audio.card_index
    std::string hdmi;            // audio.hdmi_card_index; empty when device.json names none
    std::string hdmiName;        // audio.hdmi_card (a card name); empty when not given
};

// What the session saw at this start.
struct AudioFacts {
    std::string value;             // persist.gammaos.display.audio
    bool hdmiConnected = false;    // an HDMI connector's status reads "connected"
    bool docked = false;           // sys.thimsy.display.docked is "1": the monitor shows Nano
    bool hdmiCardFound = false;    // /proc/asound/card<hdmi> exists
    std::string hdmiCardId;        // its id file's first line ("" when unread)
};

enum class AudioOut { Builtin, Hdmi };

struct AudioRoute {
    AudioOut out = AudioOut::Builtin;
    std::string card;   // the ALSA_CARD value
    std::string why;    // one line for the session's log
};

AudioRoute chooseAudioRoute(const AudioCards& cards, const AudioFacts& facts);

// The value as Android's GammaosMonitorAudio reads it: Java's String.trim(), every char <= ' ' cut
// from both ends.
std::string_view trimLikeJava(std::string_view v);

// A /sys/class/drm entry that is an HDMI connector ("card0-HDMI-A-1"), not a card ("card0") or
// another connector ("card0-DSI-1", "card0-eDP-1", "card0-DP-1").
bool isHdmiConnector(std::string_view name);

// A connector's status file: "connected" (any trailing whitespace ignored). "disconnected" and
// "unknown" are not.
bool connectorConnected(std::string_view status);

// The id the kernel makes of a card name, as D20sound's alsa_id: its letters and digits only, at
// most 15 ("rk817_ext" is "rk817ext").
std::string alsaCardId(std::string_view name);

}  // namespace session
}  // namespace thimsy
