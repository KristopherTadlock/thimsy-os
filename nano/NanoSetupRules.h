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

// The setup wizard's rules that need no screen (NanoMenuSetupWizard.cpp): what the "Configuring
// Thimsy..." page shows and which buttons it takes, when the microSD moves can be cancelled, and the
// split of the install log into lines.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <utility>
#include <vector>

#include "platform/seams/SetupInstall.h"

namespace setuprules {

using nanoseam::setupinstall::Result;

// The installing page. Waiting: the step runs, "Please wait...". Slow: it runs, but has written
// nothing for a long time or was given up on; the user may go on or keep waiting. Done: finished,
// goes on by itself. Failed: finished with an error; the user goes on or tries again.
enum class Page : int { Waiting, Slow, Done, Failed };

// A running step with no new log line for this long is Slow. Well above any one step of setup.sh (a
// large archive unpacked to a slow card says nothing while it runs).
constexpr int64_t kQuietMs = 10 * 60 * 1000;

inline Page page(Result r, int64_t quietMs) {
    switch (r) {
    case Result::Done:    return Page::Done;
    case Result::Failed:  return Page::Failed;
    case Result::GaveUp:  return Page::Slow;
    case Result::Running: break;
    }
    return quietMs >= kQuietMs ? Page::Slow : Page::Waiting;
}

// A and Start go on: always once the page is more than waiting, so setup can never be stuck here.
inline bool mayContinue(Page p) { return p != Page::Waiting; }
// B tries again: only a step that ended, so two never run at once.
inline bool mayRetry(Page p) { return p == Page::Failed; }
// Only a finished step goes on without a press: the other two have something to read.
inline bool continuesByItself(Page p) { return p == Page::Done; }
// The step that went on without an end may still be writing the emulators' files: the microSD step,
// which moves them, is left out then (the settings have the same moves).
inline bool mayMoveFiles(Result r) { return r != Result::Running; }

// The page after `next` was chosen (going on) or `prev` (going back), on a device with or without
// Wi-Fi: without it the Wi-Fi page is left out. Going on lands on the globe (the date and time page
// asks the internet for the zone), going back on the page before Wi-Fi.
inline int skipWifiPage(int page, bool hasWifi, int wifiPage, int instead) {
    return page == wifiPage && !hasWifi ? instead : page;
}

// The steps of the microSD moves' page (NanoMenu::mSetupMovePhase), in this order: ES-DE's move, the
// emulators' settings brought in step with the card, the emulator files' move.
enum MoveStep : int { kMoveStart = 0, kMoveEsde = 1, kMoveNext = 2, kMoveEmulators = 3, kMoveDone = 4, kMoveSettings = 5 };
// B cancels what is left of them, once. A move that copies can be: every original is still in its place
// and the card gets back what it had. Past its copy (committed) it only finishes, as at the home.
inline bool mayCancelMove(int step, bool committed, bool asked) {
    if (asked || step == kMoveStart || step == kMoveDone) return false;
    return !committed || (step != kMoveEsde && step != kMoveEmulators);
}

// A cancelled move that has not got on for this long waits on the card, not on its files.
constexpr int64_t kCardQuietMs = 60 * 1000;
// The page then says that the card is not answering and that the device can be turned off. Only while
// that is so: before a move is committed every original is in its place and the marker on the card
// (nanofilejob::Mark) tells the next try which copies may be torn; the settings sync replaces one whole
// file at a time. quietMs: since the cancel, or since the move or the card (CardWatch) last got on if
// that was later.
inline bool cardNotAnswering(int step, bool committed, bool asked, int64_t quietMs) {
    if (!asked || quietMs < kCardQuietMs) return false;
    return step == kMoveSettings || ((step == kMoveEsde || step == kMoveEmulators) && !committed);
}

// Whether the card still writes for a cancelled move, by its drive's count of sectors written (the
// kernel's own, so a look never waits on the card): while one long flush or a big file is written the move
// reports nothing, though it goes on well.
struct CardWatch {
    int64_t sectors = -1, movedMs = 0, lookedMs = 0;
    bool due(int64_t nowMs) const { return nowMs - lookedMs >= 2000; }
    void look(int64_t written, int64_t nowMs) {   // -1: not known
        lookedMs = nowMs;
        if (written < 0 || written == sectors) return;
        sectors = written;
        movedMs = nowMs;
    }
};

// The install log's bytes as lines: a line is given out once its end is there, so one read while it is
// being written is not shown in two halves. Empty lines are left out.
class LogLines {
 public:
    // A line longer than this is given out in pieces.
    static constexpr size_t kMaxLine = 1000;

    void add(const char* data, size_t n, std::vector<std::string>* out) {
        for (size_t i = 0; i < n; i++) {
            const char c = data[i];
            if (c == '\n') { end(out); continue; }
            if (c == '\r' || c == '\0') continue;
            part_ += c;
            if (part_.size() >= kMaxLine) end(out);
        }
    }
    // The log has ended: what is left is its last line.
    void end(std::vector<std::string>* out) {
        if (!part_.empty()) out->push_back(std::move(part_));
        part_.clear();
    }
    void reset() { part_.clear(); }

 private:
    std::string part_;
};

// Adds `fresh` to the lines kept, the newest kMaxLines at most (the page shows the last screenful).
constexpr size_t kMaxLines = 400;
inline void keepNewest(std::vector<std::string>* lines, std::vector<std::string>&& fresh) {
    for (std::string& s : fresh) lines->push_back(std::move(s));
    if (lines->size() > kMaxLines) lines->erase(lines->begin(), lines->end() - (ptrdiff_t)kMaxLines);
}

}  // namespace setuprules
