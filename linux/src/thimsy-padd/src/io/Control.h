// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's control plane:
//   - sys.thimsy.padd.intercept: padd's mirror of its intercept state ("1" or "0"). Since
//     PADD-ROUTER intercept is a lease held by tap connections (core/Router.h; overlay.md section 8,
//     guard 3), so writing the key changes nothing.
//   - sys.thimsy.padd.ready, set to "1" once the pad exists and cleared on exit.
//   - the intercept tap: a SOCK_SEQPACKET socket (default /run/thimsy/padd-tap.sock) on which
//     every client gets, while intercept is on, one packet per batch of the pad's events, each
//     event 8 bytes (TapRecord), the batch ending with SYN_REPORT. Nano's menu reads it
//     (G7-input); the game gets nothing meanwhile. A client also sends padd requests on its own
//     connection, one ASCII packet each (thimsy/padd_protocol.h's padd_settings.d/router.inc):
//     "intercept on", "intercept off", "key <code>" and "action menu" (readRequests). While
//     intercept is on the keyboards padd grabbed send their batches here too, led by a pad record
//     for player kTapKeyboardPlayer (0: no pad).
//   - stage.sock, the stage's verbs (sendStageVerb): one SOCK_SEQPACKET connection per verb, as the
//     stage answers each packet at once and a client may close after sending
//     (linux/src/thimsy-stage/README.md).
//   - the settings the controls follow (docs/linux/controls.md): ABXY Swap, the hotkeys, Devices
//     to Capture, Controller Bindings, Merge Controllers, the pad settings (transforms, remaps,
//     combos, blacklist, user calibration, PWM Enable and Intensity: padd_settings.d/xform.inc, all
//     under the watched persist.gammaos.gamepad. prefix), whether Nano's calibration wizard is open
//     (sys.gammaos.gamepad.calibrating, watched on its own), whether a game's stage runs and Nano's
//     reassignment requests (sys.thimsy.padd.assign). Any change to them makes fd() readable too;
//     the loop then reads them all again (never per event).
//
// Every tap batch starts with a pad record (TapRecord type kTapPadRecord, code the player number:
// Thimsy Gamepad's, 1, the only one that reaches the tap (OA-85); value the pad's code family,
// nano/NanoPadStandard.h's PadCodes: always 0, gamepad.rst, since padd's devices send by position). A
// summon (the hotkey layer's) is a batch of its own: the pad record, then type kTapSummonRecord
// with code 1 (Quick Menu), 2 (Applications) or 3 (button map) and a sequence number as the
// value (docs/linux/overlay.md 4.2), then SYN_REPORT.
#pragma once

#include <sys/types.h>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/Merger.h"
#include "thimsy/config.h"
#include "thimsy/padd_protocol.h"

namespace thimsy {
class Watcher;
}

namespace padd {

// The names and numbers Nano on Linux uses too: libthimsy's thimsy/padd_protocol.h, which both
// compile. kWatchedKeys: the keys and prefixes whose changes wake the loop.
using thimsy::padd::kTapActionRequest;
using thimsy::padd::kTapKeyRequest;
using thimsy::padd::kTapLeaseOff;
using thimsy::padd::kTapLeaseOn;
using thimsy::padd::kDefaultTapPath;
using thimsy::padd::kDevicesKey;
using thimsy::padd::kInterceptKey;
using thimsy::padd::kReadyKey;
using thimsy::padd::kSwapKey;
using thimsy::padd::kTapPadRecord;
using thimsy::padd::kTapSummonRecord;
using thimsy::padd::kWatchedKeys;

class Control {
 public:
    // watcher: nullptr for inotify (the device); a FakeWatcher in tests.
    static std::unique_ptr<Control> create(const thimsy::ConfigStore::Roots& roots,
                                           std::unique_ptr<thimsy::Watcher> watcher, std::string* err);
    ~Control();
    Control(const Control&) = delete;
    Control& operator=(const Control&) = delete;

    int fd() const { return eventFd_; }
    // Clears fd()'s readiness; call when it is readable.
    void drain();
    void setReady(bool ready);
    // Any key: the settings the Router reads (ABXY Swap, the hotkeys, the stage's pid), and the keys
    // padd publishes.
    std::string get(std::string_view key, std::string_view def = {}) const { return store_->get(key, def); }
    bool set(std::string_view key, std::string_view value) { return store_->set(key, value); }

 private:
    Control() = default;
    std::unique_ptr<thimsy::ConfigStore> store_;
    int eventFd_ = -1;
    std::vector<int> observers_;
};

// The pad record's player for a keyboard's batch on the tap: no pad (players are 1 and up).
// TODO(OVERLAY-QM): Nano's readTap passes code 0's batches as keyboard keys, with no pad state.
constexpr uint16_t kTapKeyboardPlayer = 0;

// The stage's socket (linux/src/thimsy-stage/README.md): $THIMSY_STAGE_SOCK, else this path, as
// Nano's GamePause finds it.
constexpr const char* kDefaultStageSock = "/run/thimsy/stage.sock";
// Sends one verb on stage.sock ("close", "close now", "ra <COMMAND>", "overlay-reset") and reads the
// answer if it is already there (the stage answers at once; padd never waits on it). False, with
// *err, when the socket cannot be reached or the packet not sent.
bool sendStageVerb(const std::string& path, const std::string& verb, std::string* answer, std::string* err);

#pragma pack(push, 1)
struct TapRecord {
    uint16_t type;
    uint16_t code;
    int32_t value;
};
#pragma pack(pop)
static_assert(sizeof(TapRecord) == 8, "TapRecord is 8 bytes on the wire");

class TapServer {
 public:
    // The socket is 0660; with a group (not (gid_t)-1) it is chown'ed to root:<group>: group nano,
    // so Nano's menu and a game's plane hook can connect once they run as nano (OA-27,
    // nonroot_nano_plan.md 4.2). A failed chown is in *warn, and the socket still serves root.
    static std::unique_ptr<TapServer> create(const std::string& path, std::string* err,
                                             gid_t group = static_cast<gid_t>(-1), std::string* warn = nullptr);
    ~TapServer();
    TapServer(const TapServer&) = delete;
    TapServer& operator=(const TapServer&) = delete;

    int listenFd() const { return listenFd_; }
    // The connections served at once (Nano, its overlay, a game's plane hooks): one more is closed as
    // it comes, so no program can take every descriptor padd may open.
    static constexpr size_t kMaxClients = 32;
    // The packets taken from the listening socket or a client in one call. What is left keeps the
    // descriptor readable, so the pads are served in between.
    static constexpr int kPerCall = 64;
    // Accepts the pending clients (non-blocking); returns the new connections' fds, each a client's
    // handle (the daemon polls them for requests and for their close). With no descriptor left the
    // client is turned away, so the listening socket does not stay readable and spin the loop.
    std::vector<int> acceptClients();
    // Reads the requests queued on a client's connection (one packet each, its text). False when
    // the connection closed or failed: the caller then calls dropClient.
    bool readRequests(int client, std::vector<std::string>* out);
    // Closes a client's connection (one still served, or one a send found gone).
    void dropClient(int client);
    // The clients a send found gone since the last call (their leases must go too); they are closed
    // now, not before, so their fds cannot be reused meanwhile.
    std::vector<int> takeGone();
    // Sends the Dev::Tap events as packets, one per SYN_REPORT-ended batch, each starting with
    // the pad record for player, with codes (the device's PadCodes number) as its value. A client
    // that is too slow misses the packet (padd never waits for one) and is told so before anything
    // else it gets (tellMissed); a client that is gone is dropped.
    void send(const std::vector<OutEvent>& events, int player = 1, int codes = 0);
    // A summon batch (see above).
    void sendSummon(int player, int which, int32_t seq);
    // Tells a client that missed packets so, as the kernel tells a reader whose queue overflowed: a batch
    // of player kTapKeyboardPlayer (no pad) with SYN_DROPPED, then SYN_REPORT. The menu then lets go
    // what it held, as the release may be among what was missed. False while its connection has no room
    // even for that; true, sending nothing, for a client that missed nothing.
    bool tellMissed(int client);
    // The clients that began to miss packets since the last call. The daemon calls tellMissed when their
    // connection has room again: nothing else may follow that would tell them (a stick let go is the last
    // event for a while).
    std::vector<int> takeBehind();
    size_t clients() const { return clients_.size(); }

 private:
    TapServer() = default;
    void sendPacket(const std::vector<TapRecord>& batch);
    std::string path_;
    int listenFd_ = -1;
    int spareFd_ = -1;  // given up to turn a client away when there is no other descriptor
    std::vector<int> clients_;
    std::vector<int> gone_;
    std::set<int> behind_;          // missed a packet and not told yet
    std::vector<int> newlyBehind_;  // takeBehind's
};

}  // namespace padd
