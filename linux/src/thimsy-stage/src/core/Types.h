// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Small types shared by thimsy-stage's cores. As in thimsy-session, the cores never read a clock:
// every call that depends on time takes "now" in milliseconds of CLOCK_MONOTONIC (tests pass a fake
// clock; CLOCK_MONOTONIC does not advance in suspend), and every core reports its next deadline, so
// the epoll loop sleeps until then and the stage has no timer while nothing is pending.
//
// The cores answer events with actions (Act); the shell (Stage.cpp) carries them out. A core never
// touches a file, a socket or a process.
#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace thimsy {
namespace stage {

using Ms = int64_t;
constexpr Ms kNever = std::numeric_limits<Ms>::max();

inline Ms earliest(Ms a, Ms b) { return a < b ? a : b; }

enum class ActKind {
    SpawnGame,      // send `spawn` on the launch channel, with the pipes (Stage.cpp makes them)
    WriteRa,        // text + "\n" on RetroArch's stdin pipe
    SignalGame,     // num: the signal, to the game's process group
    CgroupKill,     // write "1" to the game cgroup's cgroup.kill
    CgroupFreeze,   // num: 1 freeze, 0 thaw (the game cgroup's cgroup.freeze)
    StartOverlay,   // fork `nano --overlay` (parked)
    SignalOverlay,  // num: the signal, to the overlay's process group
    StartRescue,    // fork `thimsy-rescue` (overlay.md 8.1, RESCUE)
    SignalRescue,   // num: the signal, to thimsy-rescue's process group
    SetKey,         // text: the key, value: its value ("" removes it)
    ChannelSend,    // text: a packet to the session on the launch channel
    Log,            // text: one line for the stage's log
    Miss,           // text: persist.thimsy.overlay.miss.<key>, value: the reason (MissRecord.h;
                    // the shell adds the date with missValue)
    Exit,           // num: the stage's exit status
    // Keep Running (parity item 19, the park):
    Reply,          // text: the deferred answer to the stage.sock connection that asked `park`
    CheckCgroup,    // read the game cgroup's cgroup.events again (the freeze's progress)
    // The clean close (CU-CLOSE58-1):
    ReadWork,       // read the processor time the launch has used, for Ladder::work
    ServeSock,      // num: 1 serve stage.sock (bind it again), 0 stop serving it (a parked launch)
    DropHeartbeat,  // remove the heartbeat an earlier launch's overlay left (Options::overlayHb)
};

const char* toString(ActKind k);

struct Act {
    ActKind kind;
    int num = 0;
    std::string text;
    std::string value;

    static Act spawnGame() { return Act{ActKind::SpawnGame, 0, {}, {}}; }
    static Act writeRa(std::string cmd) { return Act{ActKind::WriteRa, 0, std::move(cmd), {}}; }
    static Act signalGame(int sig) { return Act{ActKind::SignalGame, sig, {}, {}}; }
    static Act cgroupKill() { return Act{ActKind::CgroupKill, 0, {}, {}}; }
    static Act cgroupFreeze(bool on) { return Act{ActKind::CgroupFreeze, on ? 1 : 0, {}, {}}; }
    static Act startOverlay() { return Act{ActKind::StartOverlay, 0, {}, {}}; }
    static Act signalOverlay(int sig) { return Act{ActKind::SignalOverlay, sig, {}, {}}; }
    static Act startRescue() { return Act{ActKind::StartRescue, 0, {}, {}}; }
    static Act signalRescue(int sig) { return Act{ActKind::SignalRescue, sig, {}, {}}; }
    static Act setKey(std::string key, std::string value) {
        return Act{ActKind::SetKey, 0, std::move(key), std::move(value)};
    }
    static Act channel(std::string text) { return Act{ActKind::ChannelSend, 0, std::move(text), {}}; }
    static Act log(std::string text) { return Act{ActKind::Log, 0, std::move(text), {}}; }
    static Act miss(std::string key, std::string value) {
        return Act{ActKind::Miss, 0, std::move(key), std::move(value)};
    }
    static Act exit(int status) { return Act{ActKind::Exit, status, {}, {}}; }
    static Act reply(std::string text) { return Act{ActKind::Reply, 0, std::move(text), {}}; }
    static Act checkCgroup() { return Act{ActKind::CheckCgroup, 0, {}, {}}; }
    static Act readWork() { return Act{ActKind::ReadWork, 0, {}, {}}; }
    static Act serveSock(bool on) { return Act{ActKind::ServeSock, on ? 1 : 0, {}, {}}; }
    static Act dropHeartbeat() { return Act{ActKind::DropHeartbeat, 0, {}, {}}; }
};

using Acts = std::vector<Act>;

inline void append(Acts* to, Acts more) {
    for (Act& a : more) to->push_back(std::move(a));
}

}  // namespace stage
}  // namespace thimsy
