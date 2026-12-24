// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What the stage reads of /run/thimsy/launch.json (docs/linux/overlay.md 4.2 and 4.4; Nano's
// launcher writes it, LAUNCH-NANO; the session reads the same file, SESSION-LAUNCH). Pure.
//
// The fields, all optional but "definition":
//   "definition"            the emulator definition's id (NanoEmuDefs), e.g. "retroarch"
//   "kind"                  retroarch, standalone, port or app (the session's GameInfo.kind)
//   "argv"                  the game's argv (an array of strings)
//   "rom"                   the content: a ROM path, or a port's launch script
//   "display"               "kms" (v1, the default) or "wayland" (O7)
//   "close"                 the graceful step: "retroarch" (QUIT on stdin) or "sigterm"; by
//                           default "retroarch" for kind retroarch or an argv[0] named retroarch
//   "close_grace_ms"        the graceful step's wait (the definition's close.grace_ms; default 3000)
//   "close_clean"           true: the program writes the end of a finished save only as it ends, so
//                           `close now` asks it first (the definition's close.clean; Ladder.h, Clean)
//   "first_frame_timeout_s" how long the hook has to reach the game (4.5; default 10)
//   "output"                the connector the game runs on (also the stage's --output)
//   "rotation"              0, 90, 180 or 270 (the panel turn; a switch takes the new one)
// Unknown fields are ignored, so the launcher may add more.
#pragma once

#include <string>
#include <vector>

namespace thimsy {
namespace stage {

struct LaunchInfo {
    std::string definition;
    std::string kind;
    std::vector<std::string> argv;
    std::string rom;
    std::string display = "kms";
    std::string close;
    int closeGraceMs = 3000;   // LadderConfig::graceMs of this launch
    bool closeClean = false;   // LadderConfig::clean of this launch
    int firstFrameTimeoutS = 10;
    std::string output;
    int rotation = 0;

    // The graceful step is RetroArch's QUIT on its stdin (and the stage makes the command pipes).
    bool retroarch() const;
    bool port() const { return kind == "port"; }
    // A port's launch script: rom, or else the last argv entry.
    std::string script() const;
};

// Parses launch.json's text. False (with *err) when it is not a JSON object, a field has the
// wrong type, or "definition" is missing.
bool parseLaunchInfo(const std::string& text, LaunchInfo* out, std::string* err = nullptr);

// The last path component ("/a/b/c.sh" -> "c.sh").
std::string baseName(const std::string& path);

}  // namespace stage
}  // namespace thimsy
