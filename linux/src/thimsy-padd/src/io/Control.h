// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's control plane:
//   - sys.thimsy.padd.intercept ("1" on, anything else off), watched through libthimsy's store;
//     a change makes fd() readable, so the epoll loop needs no thread of its own.
//   - sys.thimsy.padd.ready, set to "1" once the pad exists and cleared on exit.
//   - the intercept tap: a SOCK_SEQPACKET socket (default /run/thimsy/padd-tap.sock) on which
//     every client gets, while intercept is on, one packet per batch of the pad's events, each
//     event 8 bytes (TapRecord), the batch ending with SYN_REPORT. Nano's menu reads it
//     (G7-input); the game gets nothing meanwhile.
//   - the settings the controls follow (docs/linux/controls.md): ABXY Swap, the hotkeys, Devices
//     to Capture, Controller Bindings, Merge Controllers, the pad settings (transforms, remaps,
//     combos, blacklist, user calibration, PWM Enable and Intensity: padd_settings.d/xform.inc, all
//     under the watched persist.gammaos.gamepad. prefix), whether Nano's calibration wizard is open
//     (sys.gammaos.gamepad.calibrating, watched on its own), whether a game's stage runs and Nano's
//     reassignment requests (sys.thimsy.padd.assign). Any change to them makes fd() readable too;
//     the loop then reads them all again (never per event).
//
// Every tap batch starts with a pad record (TapRecord type kTapPadRecord, code the player number:
// Thimsy Gamepad is 1, a mirror its own; value the pad's code family, nano/NanoPadStandard.h's
// PadCodes: 0 for Thimsy Gamepad and gamepad.rst pads, 1 for an xpad or Xbox Bluetooth pad's mirror,
// 2 for 045e:02e0's), so Nano reads each pad's face buttons by its print and its top and left
// buttons at their positions (OA-76 Q10). A
// summon (the hotkey layer's) is a batch of its own: the pad record, then type kTapSummonRecord
// with code 1 (Quick Menu), 2 (Applications) or 3 (button map) and a sequence number as the
// value (docs/linux/overlay.md 4.2), then SYN_REPORT.
#pragma once

#include <cstdint>
#include <memory>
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
    bool intercept() const;
    void setReady(bool ready);
    // ABXY Swap (persist.gammaos.gamepad.abxy_swap, Android's boolean values).
    bool swap() const;
    // A game's stage runs (sys.thimsy.stage.pid is set): the hotkey layer acts.
    bool gameRunning() const;
    // Any key: the hotkey layer's settings, and the keys padd publishes.
    std::string get(std::string_view key, std::string_view def = {}) const { return store_->get(key, def); }
    bool set(std::string_view key, std::string_view value) { return store_->set(key, value); }

 private:
    Control() = default;
    std::unique_ptr<thimsy::ConfigStore> store_;
    int eventFd_ = -1;
    std::vector<int> observers_;
};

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
    static std::unique_ptr<TapServer> create(const std::string& path, std::string* err);
    ~TapServer();
    TapServer(const TapServer&) = delete;
    TapServer& operator=(const TapServer&) = delete;

    int listenFd() const { return listenFd_; }
    // Accepts every pending client (non-blocking).
    void acceptClients();
    // Sends the Dev::Tap events as packets, one per SYN_REPORT-ended batch, each starting with
    // the pad record for player, with codes (the device's PadCodes number) as its value. A client
    // that is too slow misses the packet; a client that is gone is dropped.
    void send(const std::vector<OutEvent>& events, int player = 1, int codes = 0);
    // A summon batch (see above).
    void sendSummon(int player, int which, int32_t seq);
    size_t clients() const { return clients_.size(); }

 private:
    TapServer() = default;
    void sendPacket(const std::vector<TapRecord>& batch);
    std::string path_;
    int listenFd_ = -1;
    std::vector<int> clients_;
};

}  // namespace padd
