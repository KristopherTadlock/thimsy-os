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

// What waits while emulator files move to the microSD card, and for how long (NanoSdMove.cpp,
// NanoMenuOverlay.cpp). Test 43: after a game, the overlay's look for new emulator files moved
// 726 MB of hakuX's files without a word, and every launch from the overlay, Android Settings too,
// was refused until it ended. Now only what the move touches waits, the wait shows the move, a big
// move is offered instead of run silently, and a launch waits for the card emulator files are kept
// on to mount. No Android code here: the same rules on every build, and host tests.
#pragma once

#include <stdint.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanomovegate {

// The look after a game moves an emulator's new files silently only up to this much. More is
// offered (Game Settings > Move Emulator Files to microSD): that look is for an emulator's first
// settings, not a hard disk image.
constexpr uint64_t kQuietMoveMaxBytes = 64ull << 20;
// A launch waiting on a move: the card counts as slow after this long with nothing moved.
constexpr int64_t kStallMs = 30000;
// A move the look after a game started counts as slow after this long, launch or not.
constexpr int64_t kQuietSlowMs = 120000;
// A launch waits this long at most for the card emulator files are kept on to mount.
constexpr int64_t kCardWaitMs = 15000;

// The packages whose files a move of emulator files or a settings sync touches: the emulators of
// NanoSdMove.cpp's kGroupPkg and NanoEmuSync.cpp's items.
inline const std::vector<std::string>& emulatorPkgs() {
    static const std::vector<std::string> kPkgs = {
        "com.retroarch.aarch64", "org.ppsspp.ppsspp", "com.flycast.emulator",
        "org.mupen64plusae.v3.fzurita", "com.armsx2", "org.scummvm.scummvm", "org.vita3k.emulator",
        "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar", "com.rfandango.haku_x", "com.seedlessds.app",
        "me.magnum.melondualds", "com.joeysretro.joey64"};
    return kPkgs;
}

inline bool isEmulatorPkg(const std::string& pkg) {
    const auto& all = emulatorPkgs();
    return std::find(all.begin(), all.end(), pkg) != all.end();
}

// Game frontends a player may install and open from the overlay: they start any emulator past Nano's
// own launch, so they wait as a game does. ES-DE (mainline, pointed at Nano's folder: NanoEsdeStore)
// and Daijisho (GammaOS's frontend before Thimsy).
inline const std::vector<std::string>& frontendPkgs() {
    static const std::vector<std::string> kPkgs = {"org.es_de.frontend", "com.magneticchen.daijishou"};
    return kPkgs;
}

inline bool isFrontendPkg(const std::string& pkg) {
    const auto& all = frontendPkgs();
    return std::find(all.begin(), all.end(), pkg) != all.end();
}

// Whether a launch from the overlay waits for emulator files.
//   game:      a game (its emulator reads its files and its settings sync at the start): waits for
//              any move or sync, as before. So does a frontend (isFrontendPkg), which can start any
//              emulator while its folder is half moved or its link is being swapped.
//   ownMove:   this Nano's move of emulator files runs; moving: the packages whose files it moves.
//   otherBusy: the other Nano's move, or a card's settings sync.
// Anything else (Android Settings, a browser, a plain app) starts at once.
inline bool launchWaits(const std::string& pkg, bool game, bool ownMove, const std::vector<std::string>& moving,
                        bool otherBusy) {
    if (!ownMove && !otherBusy) return false;
    if (game || isFrontendPkg(pkg)) return true;
    if (ownMove && std::find(moving.begin(), moving.end(), pkg) != moving.end()) return true;
    return otherBusy && isEmulatorPkg(pkg);
}

// The groups the look after a game moves silently: each group (its bytes, in the move's order) while
// the total stays at or under cap. The others go to *offered, in order.
inline std::vector<int> quietGroupsKept(const std::vector<std::pair<int, uint64_t>>& groupBytes, uint64_t cap,
                                        std::vector<int>* offered) {
    std::vector<int> kept;
    uint64_t total = 0;
    for (const auto& gb : groupBytes) {
        if (gb.second <= cap && total + gb.second <= cap) {
            kept.push_back(gb.first);
            total += gb.second;
        } else if (offered) {
            offered->push_back(gb.first);
        }
    }
    return kept;
}

// A move's progress, watched for a slow card.
class MoveWatch {
public:
    void start(int64_t nowMs) { startMs_ = lastMs_ = nowMs; done_ = 0; on_ = true; }
    void stop() { on_ = false; }
    bool on() const { return on_; }
    void progress(uint64_t done, int64_t nowMs) {
        if (!on_) start(nowMs);
        if (done != done_) { done_ = done; lastMs_ = nowMs; }
    }
    // A launch waits and nothing moved for kStallMs, or the move has run kQuietSlowMs.
    bool slow(bool launchWaiting, int64_t nowMs) const {
        if (!on_) return false;
        return (launchWaiting && nowMs - lastMs_ >= kStallMs) || nowMs - startMs_ >= kQuietSlowMs;
    }

private:
    bool on_ = false;
    int64_t startMs_ = 0, lastMs_ = 0;
    uint64_t done_ = 0;
};

// A launch waiting for the card emulator files are kept on to mount: it mounts seconds after the
// system says storage is ready. Once the card was there, or a launch waited kCardWaitMs for it, this
// Nano does not wait again (a card taken out is the user's choice).
class CardWait {
public:
    // expected: emulator files are kept on a card and a removable volume is there; ready: that card
    // is mounted. Returns whether the launch waits.
    bool waits(bool expected, bool ready, int64_t nowMs) {
        if (over_ || !expected) return false;
        if (ready) { over_ = true; return false; }
        if (startMs_ < 0) startMs_ = nowMs;
        if (nowMs - startMs_ < kCardWaitMs) return true;
        over_ = timedOut_ = true;
        return false;
    }
    bool timedOut() const { return timedOut_; }
    bool waiting() const { return startMs_ >= 0 && !over_; }   // a launch waits, or did until it was dropped

private:
    bool over_ = false, timedOut_ = false;
    int64_t startMs_ = -1;
};

}  // namespace nanomovegate
}  // namespace android
