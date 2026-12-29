// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A launched program that ends at once must not leave only a menu that is back (CU-ARCD-APPS-PM-2):
// which ends are written to the log with the program's last lines, and which ones the home says
// "The game did not start" or "The app did not start" for. Pure.
#pragma once

#include <sys/wait.h>

#include <string>
#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {
namespace launch {

// An end sooner than this after the start is an early one.
constexpr Ms kEarlyEndMs = 10000;
// An error sooner than this is a start that failed: the time Nano gives a start (nano/NanoLaunchGuard.h,
// kStartWatchMs). PortMaster unpacks itself for longer than kEarlyEndMs the first time.
constexpr Ms kFailedStartMs = 30000;
constexpr size_t kEndLogLines = 20;
constexpr size_t kEndLogColumns = 300;
// How much of the end of game.log is read for them.
constexpr size_t kEndLogBytes = 16384;
// "1" while the stage closes the game (thimsy-stage's core/stage_core.rs). RetroArch is asked on its own
// socket, which the session does not see.
constexpr const char* kKeyGameClosing = "sys.thimsy.game.closing";

struct ProgramEnd {
    bool ended = false;       // the program ran and its end was seen
    int status = 0;           // waitpid's
    Ms ran = 0;
    bool asked = false;       // the user, the stage or a power-off closed it
    bool neverDrew = false;   // the stage's status 5: it ended by itself without a frame
};

inline bool endedWithError(int status) { return !WIFEXITED(status) || WEXITSTATUS(status) != 0; }

// The reason goes to the log: it ended by itself, at once or with an error.
inline bool logsReason(const ProgramEnd& e) {
    return e.ended && !e.asked && (e.neverDrew || e.ran < kEarlyEndMs || endedWithError(e.status));
}

// The home says that it did not start. An error after a while is a crash, not a start that failed, and a
// program that drew and ended well at once was closed in its own menu.
inline bool didNotStart(const ProgramEnd& e) {
    return e.ended && !e.asked && (e.neverDrew || (e.ran < kFailedStartMs && endedWithError(e.status)));
}

// The last lines of a program's output that have text, oldest first: `lines` at most, each cut to
// `columns`, control characters (a console's colours) as spaces.
inline std::vector<std::string> lastLines(const std::string& text, size_t lines = kEndLogLines,
                                          size_t columns = kEndLogColumns) {
    std::vector<std::string> out;
    size_t end = text.size();
    while (out.size() < lines && end > 0) {
        const size_t nl = text.rfind('\n', end - 1);
        const size_t from = nl == std::string::npos ? 0 : nl + 1;
        std::string line = text.substr(from, end - from);
        for (char& c : line) {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
        }
        const size_t last = line.find_last_not_of(' ');
        line.resize(last == std::string::npos ? 0 : last + 1);
        if (line.size() > columns) line.resize(columns);
        if (!line.empty()) out.insert(out.begin(), line);
        if (nl == std::string::npos) break;
        end = nl;
    }
    return out;
}

}  // namespace launch
}  // namespace session
}  // namespace thimsy
