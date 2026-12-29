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
//                                   the HDMI card when an HDMI connector reads "connected", the
//                                   monitor has the picture (sys.thimsy.display.docked is "1", or it
//                                   is Dual Screen's main screen) and the HDMI card device.json names
//                                   is there; else the built-in card.
//
// A connected Bluetooth sink comes first (AUDIO-BT, below): its loopback card, whatever the key says.
//
// The same rule as Android's GammaosMonitorAudio.register(present, value): only "speakers" keeps the
// sound off a monitor in the display arrangement, and the value is trimmed first (Java's trim(): every
// char <= ' ' at either end), so " speakers" and "speakers\n" are Built-in Speakers too. A connected
// monitor counts only while Nano and the games show on it: Docked (the DisplayRoute module sets the
// key, DISP-OUT; W38-audio-7, CU-DISP-OUT-10), or Dual Screen with the monitor as the main screen (the
// DualScreen module's sys.gammaos.display.main_now reads "monitor"; .docked is "0" then). With the
// built-in screen as the main one the sound stays on the handheld, unlike Android: the monitor is dark
// beside a game until the Quick Menu opens there (CU-DUAL-12), and HDMI carries no sound without a
// picture. device.json's audio.card_index is the built-in card (0 without one);
// audio.hdmi_card_index the HDMI card (none without one: such a device always uses the built-in card),
// and audio.hdmi_card, when given, the card's name, which /proc/asound/card<N>/id must match.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "thimsy/json.h"

namespace thimsy {

class ConfigStore;

namespace session {

class Sysfs;

constexpr const char kKeyDisplayAudio[] = "persist.gammaos.display.audio";
// "1" while Nano shows its picture on the HDMI monitor (Docked, FEATURE-GAPS D-2): the DisplayRoute
// module's.
constexpr const char kKeyDisplayDocked[] = "sys.thimsy.display.docked";

// device.json's audio cards.
struct AudioCards {
    std::string builtin = "0";   // audio.card_index
    std::string hdmi;            // audio.hdmi_card_index; empty when device.json names none
    std::string hdmiName;        // audio.hdmi_card (a card name); empty when not given
    // The Bluetooth output's loopback card (AUDIO-BT, below): audio.bt_card_index, else
    // kDefaultBtCard on a device whose device.json says "bluetooth": true; empty otherwise, or when
    // it is the built-in or the HDMI card.
    std::string bt;
};

// What the session saw at this start.
struct AudioFacts {
    std::string value;             // persist.gammaos.display.audio
    bool hdmiConnected = false;    // an HDMI connector's status reads "connected"
    bool docked = false;           // sys.thimsy.display.docked is "1": the monitor shows Nano
    bool dualMonitor = false;      // arranged as Dual Screen with the monitor as the main screen
    bool hdmiCardFound = false;    // /proc/asound/card<hdmi> exists
    std::string hdmiCardId;        // its id file's first line ("" when unread)
    // AUDIO-BT: a Bluetooth sink is connected and thimsy-btaudio forwards to it.
    bool btSink = false;           // sys.thimsy.audio.a2dp is "1"
    bool btForwarder = false;      // /run/thimsy-btaudio.pid names a running thimsy-btaudio
    bool btCardFound = false;      // /proc/asound/card<bt>/id is kBtCardId
};

enum class AudioOut { Builtin, Hdmi, Bluetooth };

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

// device.json's audio cards (audio.card_index, audio.hdmi_card_index, audio.hdmi_card; with
// "bluetooth": true, audio.bt_card_index or kDefaultBtCard). Session.cpp and the AudioCard module
// both read them through this.
AudioCards audioCardsFromDevice(const json::Value& device);

// The facts the rule needs, read now: persist.gammaos.display.audio, sys.thimsy.display.docked and
// sys.gammaos.display.main_now from the store, the HDMI connectors' status under /sys/class/drm, and
// /proc/asound/card<hdmi> and its id (through fs, so a test reads a fake root); while
// sys.thimsy.audio.a2dp is "1", also thimsy-btaudio's pidfile and /proc/<pid>/comm, and the Bluetooth
// card's id. Session::chooseAudioCard and the AudioCard module both call it.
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

// ---- Bluetooth audio (AUDIO-BT; FEATURE-GAPS N-5; DECISIONS.md CU-AUDIO-BT) --------------------
//
// bluez-alsa (bluealsa, A2DP source) plays to the headphones, but takes one client per device, and
// Nano and a game each keep several streams open. So the Bluetooth output is a sound card of its
// own: snd-aloop, loaded by D35bluetooth as card kDefaultBtCard with id kBtCardId. Its playback side
// is that card's dmix (20-route.conf's thimsy_card, as every card's), so every stream mixes there;
// thimsy-btaudio (libthimsy-audioroute) reads its capture side and writes it to bluealsa's PCM.
// thimsy-btaudio sets sys.thimsy.audio.a2dp to "1" while a sink is connected and it forwards.
//
// The rule: while the key says "1", thimsy-btaudio runs and the loopback card is there, the session
// chooses the loopback card, whatever Audio Output says and whether or not Nano is docked: Android's
// audio policy plays media on a connected Bluetooth sink before the speaker, the headphone jack and
// HDMI. So the routing PCM, Nano in "launch" mode, each game's ALSA_CARD and the EQ (not the
// speaker: CU-EQ) all follow it with no change of their own.

// "1" while thimsy-btaudio forwards to a connected A2DP sink; unset otherwise.
constexpr const char kKeyBtAudio[] = "sys.thimsy.audio.a2dp";
// thimsy-btaudio's pidfile, which D35bluetooth writes, and its name in /proc/<pid>/comm.
constexpr const char kBtAudioPidFile[] = "/run/thimsy-btaudio.pid";
constexpr const char kBtAudioComm[] = "thimsy-btaudio";
// The loopback card: D35bluetooth's "modprobe snd-aloop index=7 id=ThimsyBt". Card 7 is the last
// 20-route.conf serves; device.json's audio.bt_card_index moves it on a device that has a card 7.
constexpr int kDefaultBtCard = 7;
constexpr const char kBtCardId[] = "ThimsyBt";

// ---- A volume per output (Multi-Volume, FEATURE-GAPS S-25e; DECISIONS.md CU-AUDIO-BT) -----------
//
// The volume keys step one level, 0 to 100 (Session::stepVolume). With Multi-Volume off
// (persist.gammaos.audio.multivolume, Android's key, off by default) it is one level for every
// output, kept in persist.thimsy.audio.volume, as before. With it on, each output keeps its own,
// persist.thimsy.audio.volume.<output>, and a change of output brings that output's level back (one
// not set yet starts from the shared level). Turning the switch on or off changes nothing that is
// heard (volumeLevelStays). Either way the level is set on the mixer of the output that plays now, at
// each step and at each change of output:
//   - speaker and headphones: the built-in card's control (ro.thimsy.audio.volume_control, Master);
//   - HDMI: also the built-in card's (W38-audio-3: an HDMI card has no volume control);
//   - Bluetooth: bluez-alsa's control of the sink connected last, "A2DP" on the control device
//     "bluealsa:DEV=00:00:00:00:00:00" (bluealsa's soft volume, or the headphones' own volume).

// Android's Multi-Volume switch (Settings > Thimsy Toolbox; nano/NanoMenuSettingsTree.cpp).
constexpr const char kKeyMultiVolumeSwitch[] = "persist.gammaos.audio.multivolume";
// The one level, and the levels per output.
constexpr const char kKeySharedVolume[] = "persist.thimsy.audio.volume";
constexpr const char kKeyVolumeSpeaker[] = "persist.thimsy.audio.volume.speaker";
constexpr const char kKeyVolumeHeadphones[] = "persist.thimsy.audio.volume.headphones";
constexpr const char kKeyVolumeHdmi[] = "persist.thimsy.audio.volume.hdmi";
constexpr const char kKeyVolumeA2dp[] = "persist.thimsy.audio.volume.a2dp";
// "1" while something is in the headphone jack (EQ's Jack module, which publishes it while
// Multi-Volume is on: modules/Jack.h).
constexpr const char kKeyAudioHeadphones[] = "sys.thimsy.audio.headphones";
// bluez-alsa's control device (the sink connected last) and its control (single-device mode names
// a control by its profile). TODO(Phase 0, Bluetooth audio): read both from `amixer -D <device>
// scontrols` with headphones connected.
constexpr const char kBtMixerDevice[] = "bluealsa:DEV=00:00:00:00:00:00";
constexpr const char kBtMixerControl[] = "A2DP";

enum class VolumeOutput { Speaker, Headphones, Hdmi, Bluetooth };

// "speaker", "headphones", "hdmi", "a2dp": the key suffix and the log's name.
const char* volumeOutputName(VolumeOutput out);
// The output that plays now: the card the session published (sys.thimsy.audio.card) and the jack.
// The Bluetooth card is Bluetooth; the HDMI card (when it is not the built-in one) HDMI; else the
// headphones while headphones is "1", the speaker otherwise.
VolumeOutput volumeOutputFor(std::string_view card, const AudioCards& cards, std::string_view headphones);
// Android's property_get_bool: "1", "y", "yes", "on", "true" are true; "0", "n", "no", "off", "false"
// false; anything else (unset included) def.
bool androidBool(std::string_view value, bool def);
// The key a level is kept in: the shared one, or the output's own while Multi-Volume is on.
std::string volumeKeyFor(VolumeOutput out, bool multiVolume);
// Whether the level that plays stays, and is kept in the new key, when its key changes from keyWas to
// keyNow: Multi-Volume was turned on or off (one of the two is the shared key) and the sound stays on
// the same mixer. The new key may hold an older, much louder level, and only a volume key makes the
// sound louder. The speaker and the headphones share a mixer, so it holds too when the jack is first
// read as the switch goes on (modules/Jack.h): the plug was in before. Another output while the switch
// stays, or another mixer, brings the new key's own level.
bool volumeLevelStays(std::string_view keyWas, std::string_view keyNow, bool otherMixer);
// A level from the output's key, else the shared key, else fallback: 0 to 100, digits only.
int volumeLevelFrom(std::string_view own, std::string_view shared, int fallback);

// The start of the device with Multi-Volume on. D20sound restores the mixer as it was at power-off, after
// the jack was read, and that may be another output's level: headphones put in while the device was off
// would play at the speaker's. So the session asks for the built-in card's volume to be left at its lowest
// (kRestoreOwn, before Nano starts), D20sound says when it is there (kRestoreLowest), and the session then
// sets the level of the output that plays and empties the key. With Multi-Volume off the key stays unset
// and D20sound restores the level as before.
constexpr const char kKeyVolumeRestore[] = "sys.thimsy.audio.restore";
constexpr const char kRestoreOwn[] = "own";
constexpr const char kRestoreLowest[] = "lowest";
// Whether the session is to set the level now: D20sound has said so, or the deferred services are over
// and it never did (it could not write the key). An empty key: set already, or Multi-Volume was off, and
// the level that plays is not touched (a session started again in the same boot).
bool volumeDueAfterRestore(std::string_view restore, bool deferredOver);

// The mixer an output's level goes to: amixer's device arguments and the control.
struct VolumeMixer {
    std::vector<std::string> device;   // {"-c", "<card>"} or {"-D", "<ctl device>"}
    std::string control;
};
VolumeMixer volumeMixerFor(VolumeOutput out, const AudioCards& cards, const std::string& builtinControl);
// amixer -q -c <card> -M sset <control> playback <level>%, or -D <ctl device> sset <control> <level>%
std::vector<std::string> amixerArgv(const std::string& amixer, const VolumeMixer& mixer, int level);

}  // namespace session
}  // namespace thimsy
