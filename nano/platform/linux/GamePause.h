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

// The Linux nanoplat::GamePause (W28-android-pause; docs/linux/overlay.md 2A.5, 2A.8, 4.4, 5.5 and
// section 6). Two things hold the game, and this class drives both, so the gate follows the pause
// and not the overlay layer's show and hide:
//   - the stage, the only owner of the game's run state: `pause` and `resume` on stage.sock
//     (SOCK_SEQPACKET, $THIMSY_STAGE_SOCK or /run/thimsy/stage.sock) add and remove reason `menu`,
//     which is RetroArch's PAUSE_TOGGLE after GET_STATUS, so a game the player paused stays paused;
//   - the plane hook's gate in the game: `pause on` and `pause off` on the overlay's own connection
//     to the hook (overlay.sock, 2A.3), through the Gate the overlay layer gives (setGate;
//     nanoplat::OverlayLayer's plane-hook implementation, overlay.md section 10, O2 and O5).
// Both are written (the stage: CU-STAGE-CORE; the overlay layer's link to the hook: CU-OVERLAY-NANO),
// uncompiled. With no stage the stage verbs find no socket and are logged; with no Gate set (no hook
// connection, or a process that is not the overlay) the gate's verbs are logged too.
//
// pause: the stage's `pause`, then `pause on` (RetroArch stops its audio cleanly before its loop is
// gated). resume, and resumeKept (the game kept running under the next app): `pause off` first, then
// `resume` (2A.5: the gate is lifted before the game is sent anything). abandon(true), before the
// exit key, and stopping, before a stop without one (the stage's `close`, which sends QUIT or
// SIGTERM and then waits): `pause off` and no `resume`, so the game reads the key, QUIT or SIGTERM
// and RetroArch gets no PAUSE_TOGGLE back (it quits paused). Both return once `pause off` is sent:
// the hook acts on it before the game's next swap returns, and a key sent meanwhile waits in the
// game's input queue. abandon(false), after such a stop, finds nothing left (stopping opened the
// gate) and sends nothing. This matters where shared code lets go with the overlay still up (a
// launch over the game, the overlay-home quit, Kill All, the microSD move's RetroArch stop);
// the hook's own lift at `hide` (2A.6) covers only the exits that hide first. The stage's `close`
// later drops reason `menu` with the game. recover sends nothing: when an overlay dies, the stage's
// heartbeat watchdog removes reason `menu` and the hook lifts its gate (overlay.md section 8, guard 2).
//
// One pause for any set of reasons: a pause while one is outstanding (the clock's reason joining the
// menu's, kChange) sends nothing. letRun sends nothing and returns true: the gate holds the game only
// until an exit lifts it (abandon, stopping), which is always before the game is sent anything. Close
// Game / Close App closes at once, as nano-144 does (DECISIONS.md OA-80, "Close at once"): the shared
// No / Yes confirm first (closeAsksFirst true), then closeGame sends the stage's `close now`, not its
// ladder. The stage writes cgroup.kill at once: SIGKILL to the game's whole cgroup, with no QUIT, Esc
// or SIGTERM, so the game does not save (a SIGTERM step would let RetroArch and SDL games save as they
// quit). Android's terminate is a hard kill too. The other exits keep the stage's `close`, its ladder.
//
// A game that was asked to end is not held (kClosingKey): the Quick Menu opened over it while it saves
// shows with the game running. At the gate it would stand still until the stage's ladder kills it, and
// what it had not written yet would be lost.
//
// Every verb goes out without waiting, from the caller's thread (the render thread), so a busy stage
// never stalls a frame: a stage connect or send that would wait (its backlog is full) drops the
// request with a log line. A dropped `pause` leaves the game running, ungated, as it does with no
// stage at all: the gate is closed only after the stage took the `pause`. `resume` alone may wait: it is
// tried again for up to 100 ms, since the menu has just closed and a game left frozen is worse. One still
// dropped leaves the game held, the gate closed again and the hold kept, and the next hide sends it
// again, as the firmware's failed resume does. So pause and resume stay paired.
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "NanoPlatform.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace gamepause {

constexpr const char* kDefaultStagePath = "/run/thimsy/stage.sock";
constexpr const char* kStageEnv = "THIMSY_STAGE_SOCK";
// thimsy-stage's: "1" once the game was asked to end, "" from the next launch or the stage's exit
// (linux/src/thimsy-stage/src/core/StageCore.h kKeyGameClosing; stage_core_test pins the name). A menu
// raised meanwhile does not hold the game.
constexpr const char* kClosingKey = thimsy::padd::kGameClosingKey;

// The stage's socket: Options::stagePath when set, else $THIMSY_STAGE_SOCK, else kDefaultStagePath.
std::string stagePath(const std::string& configured = std::string());

// Sends one verb to the stage on a fresh non-blocking connection (one packet, then close; the stage
// answers every verb and loses nothing when the client has gone, CU-STAGE-CORE-9). false when the
// stage is absent or would make the caller wait (its backlog or its queue is full), which is logged
// unless logFailure is false (the heartbeat, every 500 ms, logs its own first failure only). Takes no
// lock, so any thread may call it: the overlay layer's link thread sends `heartbeat`, `heartbeat off`
// and `path` this way (OVERLAY-NANO, CU-OVERLAY-NANO-6).
bool sendStageVerb(const std::string& path, const char* verb, bool logFailure = true);

// Sends one verb to the stage and waits for its one-packet answer (at most 1024 bytes): KEEPRUN's
// `park`, answered `ok` once the game's cgroup is frozen, or `error <why>`, and a switch's `close keep`
// and `status` (OverlayLaunch.cpp). true with *reply when an answer came; false (logged) when the
// stage is absent or did not answer. timeoutMs covers the whole call: a stage whose backlog is full is
// tried again until then. *late (when given) tells the two apart: true when the verb was sent and the
// time ran out, so a stage that was only slow still carries it out. Blocks: never on the render
// thread's per-frame path (a park is a one-off way home; a switch closes the game on its worker thread).
bool requestStageVerb(const std::string& path, const char* verb, int timeoutMs, std::string* reply,
                      bool* late = nullptr);
// The wait for `park`'s answer: the stage's own wait for the freeze (500 ms) and a margin.
constexpr int kParkAnswerMs = 600;

// How long a caller of `close keep` waits for a stage that no longer says the old game is closing: the
// stage's ladder, from its `status` line (`close_ms=<n>`: the launch's close_grace_ms, then 3 s), and 2 s
// for the kill; 8 s when the line says none or less (CU-JOEY64-LINUX-13). Answers that show the close at
// work are waited on for as long as they come (OverlayLaunch.cpp).
int closeKeepWaitMs(const std::string& status);

// Whether the launcher's last picture is to stay on the screen once the game has gone (the plane hook's
// `keep`, CU-ARCD-19). The overlay layer gives the way to say it, nullptr for none; a switch says no, as
// the next game comes and not the home. Any thread.
void setKeepPicture(void (*tell)(bool keep));
void keepPicture(bool keep);

// Sends `pause on` (true) or `pause off` (false) to the hook in the game; false when it could not.
// Called with the class's lock held, so it must not wait and must not call back into the class.
using Gate = std::function<bool(bool on)>;

// Whether the image can keep an app running behind the home (Cap::KeepRunning: thimsy-session's
// keep-running marker and MemTotal above the low-memory cutoff). Asked at each park.
using KeepRunning = std::function<bool()>;

struct Options {
    std::string stagePath;   // "" = $THIMSY_STAGE_SOCK, else kDefaultStagePath
    Gate gate;               // none until the overlay layer sets one (setGate)
    KeepRunning keepRunning; // none: never (no park); LinuxPlatform.cpp passes Cap::KeepRunning
};

class LinuxGamePause : public nanoplat::GamePause {
 public:
    explicit LinuxGamePause(Options options);

    void pause(const std::string& package, unsigned reasons) override;
    void resume() override;
    void resumeTarget(const std::string& package) override;
    bool held(const std::string& package) override;
    void abandon(bool exitKey) override;
    void stopping() override { abandon(false); }   // the same `pause off`, before the stop rather than after
    void resumeKept() override { resume(); }
    bool letRun(int) override { return true; }
    bool waitSent(int) override { return true; }   // pause sends at once (no worker queue)
    bool closeAsksFirst() const override { return true; }   // nano-144's No / Yes (OA-80)
    void closeGame(const std::string& package) override;
    // KEEPRUN (parity item 19): the stage's `park`, only with Cap::KeepRunning; true when it
    // answered `ok` (the game's cgroup is frozen) within kParkAnswerMs.
    bool park() override;
    // Parking is how this image keeps an app (Cap::KeepRunning); asked at each way home.
    bool parks() const override { return keepRunning_ && keepRunning_(); }
    void recover() override {}
    bool turnLive(const std::string& token) override;

    // The overlay layer's connection to the hook (O5); an empty Gate takes it away.
    void setGate(Gate gate);
    // The same connection for whole overlay.sock lines (parity item 20's turn/rotation); empty
    // takes it away. Set beside the gate by the overlay layer.
    using VerbSender = std::function<bool(const std::string& line)>;
    void setVerbSender(VerbSender sender);

    // Whether a `pause` the stage took is outstanding, with the gate closed (for tests).
    bool paused() const;

 private:
    bool send(const char* verb) { return sendStageVerb(stagePath_, verb); }
    void gate(bool on);            // mu_ held
    void resumeLocked();           // mu_ held: resume() and resumeTarget() share it, so
                                   // resumeTarget's check and the resume are one lock

    const std::string stagePath_;
    const KeepRunning keepRunning_;
    mutable std::mutex mu_;
    Gate gate_;             // guarded by mu_
    VerbSender verbSender_; // guarded by mu_
    bool paused_ = false;   // guarded by mu_
    std::string package_;   // guarded by mu_: the game paused_ holds (held/resumeTarget)
};

std::unique_ptr<LinuxGamePause> create(Options options = Options());

}  // namespace gamepause
}  // namespace nanolinux
