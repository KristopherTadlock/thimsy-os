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

// The Linux nanoplat::GamePause (W28-android-pause; docs/linux/overlay.md 2A.5, 4.4 and section 6).
// The stage is the only owner of the game's run state: pause and resume send its `pause` and
// `resume` verbs on stage.sock (SOCK_SEQPACKET, $THIMSY_STAGE_SOCK or /run/thimsy/stage.sock), and
// the stage adds and removes reason `menu`: RetroArch's PAUSE_TOGGLE after GET_STATUS, so a game the
// player paused stays paused. The plane hook's gate (`pause on` / `pause off` on overlay.sock) goes
// with the overlay layer's show and hide (nanoplat::OverlayLayer, overlay.md section 10, O5), which
// is not written yet; neither is the stage, so today the verbs find no socket and are logged.
//
// The verbs go out on a non-blocking socket from the caller's thread (the render thread), so a busy
// stage never stalls a frame: a connect or send that would wait (the stage's backlog is full) drops
// the request with a log line, and the game keeps running, as it does with no stage at all.
//
// resumeKept is resume: the game is kept running under the next app, so the stage removes reason
// `menu` and hands RetroArch its PAUSE_TOGGLE back.
//
// abandon sends nothing: Close Current App's `close` makes the stage drop reason `menu` with the
// game, without handing RetroArch its PAUSE_TOGGLE back (RetroArch quits while paused; the gate
// lifts at the hide so the exit key reaches the game, overlay.md 5.5). recover sends nothing: when an
// overlay dies, the stage's heartbeat watchdog removes reason `menu` and the hook lifts its gate
// (overlay.md section 8, guard 2).
#pragma once

#include <memory>
#include <mutex>
#include <string>

#include "NanoPlatform.h"

namespace nanolinux {
namespace gamepause {

constexpr const char* kDefaultStagePath = "/run/thimsy/stage.sock";
constexpr const char* kStageEnv = "THIMSY_STAGE_SOCK";

struct Options {
    std::string stagePath;   // "" = $THIMSY_STAGE_SOCK, else kDefaultStagePath
};

class LinuxGamePause : public nanoplat::GamePause {
 public:
    explicit LinuxGamePause(Options options);

    void pause(const std::string& package) override;
    void resume() override;
    void abandon(bool exitKey) override;
    void resumeKept() override { resume(); }
    void recover() override {}

    // Whether a `pause` the stage took is outstanding (for tests).
    bool paused() const;

 private:
    bool send(const char* verb);   // one packet on a fresh non-blocking connection; false when the
                                   // stage is absent or would make the caller wait

    const std::string stagePath_;
    mutable std::mutex mu_;
    bool paused_ = false;   // guarded by mu_
};

std::unique_ptr<LinuxGamePause> create(Options options = Options());

}  // namespace gamepause
}  // namespace nanolinux
