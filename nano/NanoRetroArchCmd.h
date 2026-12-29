// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// RetroArch's command port, the rules Thimsy pauses it by (OA-69 Q4, OA-71, OA-72, OA-73;
// docs/linux/overlay.md section 6 and 2A.8): what GET_STATUS answers, and when PAUSE_TOGGLE is sent
// at the pause and at the close, so a game the player paused stays paused. One copy for every user:
// Android's retroarch_cmd driver (nano/platform/firmware/GamePause.cpp, through NanoOverlayPause.h)
// and Linux's thimsy-stage (linux/src/thimsy-stage, not written yet), each with its own socket code.
//
// MIT, and standard C++ only, so the stage (an MIT program, IMPLEMENTATION.md I5) includes this file
// by path and stays single-licence. It lives in nano/ rather than libthimsy/ because the AOSP tree
// that builds the Android driver has Nano's folder (tools/nano-tree/upstream.json "path") and no
// libthimsy. Tested once, in nano/test/unit/NanoRetroArchCmd_test.cpp.
#pragma once

#include <cstddef>
#include <string>

namespace thimsyra {

// RetroArch's answer to GET_STATUS (RetroArch 1.22.2 command.c): "GET_STATUS PLAYING <system>,<game>,
// crc32=<x>", "GET_STATUS PAUSED ..." or "GET_STATUS CONTENTLESS"; kNoAnswer for nothing or anything
// else (the port is off: network_cmd_enable is not set).
enum class RaStatus { kNoAnswer, kPlaying, kPaused, kContentless };

inline RaStatus parseRaStatus(const std::string& reply) {
    static const std::string kHead = "GET_STATUS ";
    if (reply.compare(0, kHead.size(), kHead) != 0) return RaStatus::kNoAnswer;
    std::size_t end = kHead.size();
    while (end < reply.size() && reply[end] != ' ' && reply[end] != '\n' && reply[end] != '\r') end++;
    const std::string word = reply.substr(kHead.size(), end - kHead.size());
    if (word == "PLAYING") return RaStatus::kPlaying;
    if (word == "PAUSED") return RaStatus::kPaused;
    if (word == "CONTENTLESS") return RaStatus::kContentless;
    return RaStatus::kNoAnswer;
}

// PAUSE_TOGGLE at the pause only when RetroArch is playing: a game the player paused stays paused.
// RetroArch's own menu open without a player pause reads as PLAYING (GET_STATUS reports PAUSED only
// from RUNLOOP_FLAG_PAUSED), so it is toggled too, and toggled back at the close: harmless.
inline bool raToggleAtPause(RaStatus now) { return now == RaStatus::kPlaying; }
// PAUSE_TOGGLE back at the close only when Thimsy toggled it and RetroArch is still paused.
inline bool raToggleAtResume(bool toggledByUs, RaStatus now) { return toggledByUs && now == RaStatus::kPaused; }
// RetroArch answers GET_STATUS as it reads it and acts on a PAUSE_TOGGLE later in that frame. One that
// stood still under the menu reads both at once, so its first answer is PLAYING and it is paused right
// after (RG ARC-D, 2026-12-28: the game stayed paused with the menu gone). Each question more is read a
// frame later, so only this many PLAYING answers in a row mean that the player unpaused it.
constexpr int kRaPlayingAnswers = 3;
// The question at the close, asked again while the answer is PLAYING. True: send PAUSE_TOGGLE.
template <typename StatusNow>
inline bool raToggleBack(bool toggledByUs, StatusNow&& statusNow) {
    if (!toggledByUs) return false;
    for (int i = 0; i < kRaPlayingAnswers; i++) {
        const RaStatus now = statusNow();
        if (now != RaStatus::kPlaying) return raToggleAtResume(true, now);
    }
    return false;
}

// Quick Resume with RetroArch's Auto Save State off (docs/linux/DECISIONS.md CU-AUTOSAVE-OFF-2, patch
// 0009 of linux/gpl/patches/retroarch): this command, sent before the quit, makes that one quit write
// the auto state. No setting changes. The quit then prints what came of it on a line of its own:
// "THIMSY_STATE saved", or "THIMSY_STATE none" (a core without states, a failed write, another game
// than the one RetroArch was started with).
constexpr const char* kRaSaveOnQuit = "THIMSY_SAVE_ON_QUIT";

enum class RaState { kNotOne, kNone, kSaved };

inline RaState parseRaState(const std::string& line) {
    std::size_t end = line.size();
    while (end > 0 && (line[end - 1] == '\n' || line[end - 1] == '\r')) end--;
    const std::string s = line.substr(0, end);
    if (s == "THIMSY_STATE saved") return RaState::kSaved;
    if (s == "THIMSY_STATE none") return RaState::kNone;
    return RaState::kNotOne;
}

}  // namespace thimsyra
