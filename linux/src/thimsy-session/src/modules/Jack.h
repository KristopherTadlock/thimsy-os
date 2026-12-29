// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Jack module (EQ; FEATURE-GAPS S-15; DECISIONS.md CU-EQ-3, CU-EQ-6): whether something is
// plugged into the headphone jack, for the speaker EQ's Speaker Only switch (thimsy-eq) and later
// AUDIO-BT's Multi-Volume; and which end of "default" the EQ takes in each program the session
// starts.
//
//   - sys.thimsy.audio.headphones: "1" while a plug is in the 3.5 mm jack, else "0". Written only
//     when it changes. Two kernel sources, either one counting:
//       extcon  a /sys/class/extcon/extcon<N>/state with a HEADPHONE= line (Android's source: the
//               AAudio sink reads the same files): HEADPHONE=1 (a 3-pole plug) or MICROPHONE=1 (a
//               4-pole headset). A state without a HEADPHONE= line (a USB extcon) is not a jack.
//               Re-read at each extcon uevent: no polling.
//       switch  an input node whose capabilities/sw has SW_HEADPHONE_INSERT or SW_MICROPHONE_INSERT
//               (an ASoC jack, as the RK3566 codecs make): the state comes from EVIOCGSW. A switch
//               change makes no uevent and the session reads no such node, so it is polled every
//               kJackPollMs, only while a reader needs the key (jackNeeded: Enable EQ with Speaker
//               Only, or Multi-Volume), and re-read at each input uevent (a node added or removed).
//     The first look is the session loop's first round, after Nano's start: until then the key is
//     unset, which every reader takes for "0".
//     On fake hardware a switch node is a plain file of "SW_HEADPHONE_INSERT 1" lines (the last
//     line for a switch wins); a FIFO is never read.
//   - THIMSY_AUDIO_EQ in Nano's and each game's environment: "plugin" when thimsy-eq's alsa-lib
//     plugin for the program's ABI is on the image, else "plain" (/etc/alsa/conf.d/30-eq.conf then
//     skips it, so a program whose ABI has no plugin still plays).
//
// No device has been checked yet (Phase 0, TODO.md EQ): which source the ARC's rk817 jack has, and
// whether the H700 kernel's jack is an extcon as on Android.
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "core/Module.h"

namespace thimsy {
namespace session {
// The module's names live in their own namespace: every module is linked into one program, and
// AUDIO-BT will read the same key.
namespace jack {

constexpr const char kKeyHeadphones[] = "sys.thimsy.audio.headphones";
// The keys that decide whether the key must be kept current (jackNeeded).
constexpr const char kKeyEqEnable[] = "persist.sys.gammaeq.enable";
constexpr const char kKeyEqSpeakerOnly[] = "persist.sys.gammaeq.spk_only";
constexpr const char kKeyEqForce[] = "persist.sys.gammaeq.force";
// AUDIO-BT's Multi-Volume (a volume per output: the speaker's and the headphones' apart).
constexpr const char kKeyMultiVolume[] = "persist.gammaos.audio.multivolume";

// The variable /etc/alsa/conf.d/30-eq.conf reads, and its two values.
constexpr const char kEnvAudioEq[] = "THIMSY_AUDIO_EQ";
constexpr const char kEqEndPlugin[] = "plugin";
constexpr const char kEqEndPlain[] = "plain";
// thimsy-eq's plugin, where each alsa-lib looks for it. The armhf path is a guess until the 32-bit
// userland builds a copy (as AUDIO-ROUTE's routing plugin's): an armhf game gets "plain" meanwhile.
constexpr const char kEqPlugin64[] = "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so";
constexpr const char kEqPlugin32[] = "/usr/lib32/alsa-lib/libasound_module_pcm_thimsyeq.so";

// How often a switch node is read while a reader needs the key: the AAudio sink's gate on Android
// reads the jack every half second. An exception to src/modules/README.md's rate of seconds, for
// Android's gate; its idle cost on the H700 is a Phase 0 check (DECISIONS.md CU-EQ-9).
constexpr Ms kJackPollMs = 500;

enum class JackState { None, Out, In };

// An extcon state file: In for HEADPHONE=1 or MICROPHONE=1, Out for a jack with neither, None when
// there is no HEADPHONE= line (not a jack).
JackState extconJack(std::string_view stateText);

// The fake-hardware switch file: "SW_HEADPHONE_INSERT 1", "SW_MICROPHONE_INSERT 0" lines (also
// "5:2 1", type:code). False when it names neither switch.
bool parseFakeSwitches(std::string_view text, bool* headphone, bool* microphone);

// Whether something reads the key now: Enable EQ on, not forced onto every output, with Speaker
// Only on (its default); or Multi-Volume on. The values are read with Android's boolean rule
// (core/AudioRoute.h's androidBool).
bool jackNeeded(std::string_view eqEnable, std::string_view speakerOnly, std::string_view force,
                std::string_view multiVolume);

// The plugin's path for a program's ABI ("armhf", anything else is aarch64).
const char* eqPluginFor(std::string_view abi);

}  // namespace jack

std::unique_ptr<Module> makeJackModule();

}  // namespace session
}  // namespace thimsy
