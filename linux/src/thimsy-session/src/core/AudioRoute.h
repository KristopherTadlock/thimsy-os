// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// External Display > Audio Output (FEATURE-GAPS D-8; DECISIONS.md W37-docs-3, W38-audio,
// CU-AUDIO-ROUTE): the sound card the session chooses. Session.cpp gives it to Nano as ALSA_CARD at
// each Nano start; the AudioCard module (modules/AudioCard.h) publishes it as sys.thimsy.audio.card
// on every change and gives it to each game as ALSA_CARD. The rule is pure: readAudioFacts reads the
// keys, the connectors and the HDMI card for both callers, so they follow one rule.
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

#include "thimsy/json.h"

namespace thimsy {

class ConfigStore;

namespace session {

class Sysfs;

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

// device.json's audio cards (audio.card_index, audio.hdmi_card_index, audio.hdmi_card). Session.cpp
// and the AudioCard module both read them through this.
AudioCards audioCardsFromDevice(const json::Value& device);

// The facts the rule needs, read now: persist.gammaos.display.audio and sys.thimsy.display.docked
// from the store, the HDMI connectors' status under /sys/class/drm, and /proc/asound/card<hdmi> and
// its id (through fs, so a test reads a fake root). Session::chooseAudioCard and the AudioCard module
// both call it.
AudioFacts readAudioFacts(const ConfigStore& store, const Sysfs& fs, const AudioCards& cards);

// ---- Following the card (AUDIO-ROUTE; DECISIONS.md CU-AUDIO-ROUTE) ------------------------------

// The card the session chose ("0" to "7"), written by the AudioCard module on every change. Nano's
// AudioAlsa and the routing PCM (libthimsy-audioroute) read it.
constexpr const char kKeyAudioCard[] = "sys.thimsy.audio.card";
// How a running program follows a change of card: "live" (unset: the default) or "launch".
constexpr const char kKeyAudioRouteMode[] = "persist.thimsy.audio.route";
// The environment variable /etc/alsa/conf.d/20-route.conf reads to pick "default"'s end:
// "live" (the routing PCM) or "launch" (the card's dmix, chosen when the stream opens).
constexpr const char kEnvAudioRoute[] = "THIMSY_AUDIO_ROUTE";
// 20-route.conf gives cards 0 to 7 a dmix ipc_key each (thimsy.dmix_ipc_key.<N>).
constexpr int kMaxRouteCard = 7;
// The routing PCM's alsa-lib plugin, which each alsa-lib looks for in its own plugin directory.
// The aarch64 one is libthimsy-audioroute's install path. The armhf one is a guess until the 32-bit
// userland builds a copy (TODO.md, AUDIO-ROUTE): an armhf game gets "launch" while it is missing.
constexpr const char kRoutePlugin64[] = "/usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so";
constexpr const char kRoutePlugin32[] = "/usr/lib32/alsa-lib/libasound_module_pcm_thimsy_route.so";

enum class RouteMode { Live, Launch };

// persist.thimsy.audio.route's value, trimmed as trimLikeJava: "launch" is Launch, anything else
// (unset included) is Live.
RouteMode routeModeFrom(std::string_view value);
// "live" or "launch": the value of THIMSY_AUDIO_ROUTE.
const char* routeModeName(RouteMode mode);
// The mode a program gets: the one asked for, but Launch when the routing plugin for the program's
// ABI is not on the image (20-route.conf's live end would then fail to open).
RouteMode effectiveRouteMode(RouteMode wanted, bool pluginPresent);
// The routing plugin's path for a game's ABI ("armhf" or anything else, which is aarch64).
const char* routePluginFor(std::string_view abi);
// A card 20-route.conf serves: one digit, "0" to "7".
bool routableCard(std::string_view card);

}  // namespace session
}  // namespace thimsy
