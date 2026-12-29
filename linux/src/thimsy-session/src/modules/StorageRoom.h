// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// StorageRoom: tells the player when internal storage (/storage, the card's data partition) runs out of
// room (CU-DATA-ROOM-6). Until now it filled silently: settings were no longer saved, and nothing said so.
//
//   storage_low    less free than 5 % of it, at most 500 MB (Android's rule) and at least 16 MiB; in
//                  Nano, Android's words for its own low-storage notification.
//   storage_full   1 MiB or less free, or a program could not save a setting: Nano's property layer sets
//                  sys.thimsy.storage.write_failed then (nano/compat/src/properties.cpp), and the old
//                  settings file stays whole.
//
// Free is what games and apps can still take (statvfs's f_bavail): on a card with a reserve
// (CU-DATA-ROOM-4) Nano can still save for a while after that. Looked at as the session starts and every
// 60 s, as Battery does.
//
// Each is said once, through the shared banner (Battery.h), and again only after there was room (one and
// a half times the low limit) in between; what was said is kept in /run/thimsy/session, so a session
// started again does not repeat it. Not over a game: it waits until the player is back in Nano. The home
// also shows it when it finds it at its first look (nanoprompt::startNotice). Nothing is said when
// /storage is S00base's tmpfs: VolatileStorage has said what matters there.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace storageroom {

constexpr const char* kLowNotice = "storage_low";     // Nano's kStorageLowKey (nano/NanoPrompt.h)
constexpr const char* kFullNotice = "storage_full";   // Nano's kStorageFullKey
constexpr const char* kWriteFailedKey = "sys.thimsy.storage.write_failed";   // nanocompat's; "1"
constexpr const char* kToldFile = "/run/thimsy/session/storage-room-told";
constexpr Ms kPollMs = 60000;
constexpr Ms kAfterLaunchMs = 5000;   // the home is up again, and its own launch_failed has been shown
constexpr Ms kShownMs = 10000;        // the longest Nano shows a banner

enum class State { Ok, Low, Full };

struct Room {
    uint64_t total = 0;       // bytes of the file system
    uint64_t available = 0;   // bytes a game or app can still write
};

// Free bytes under which storage is low.
uint64_t lowLimit(uint64_t total);
State stateOf(const Room& room);

// What to say, once each.
class Teller {
 public:
    // The state now (Full also when a write failed): the notice to give, or Ok for none. It counts as
    // given only with told().
    State update(const Room& room, bool writeFailed);
    void told(State s);
    // As kept in kToldFile: "", "low" or "full".
    std::string text() const;
    void restore(const std::string& text);

 private:
    State told_ = State::Ok;
};

// The file system of a path; false when it cannot be read. A test gives its own.
using Probe = std::function<bool(const std::string& path, Room* room)>;

}  // namespace storageroom

std::unique_ptr<Module> makeStorageRoomModule();
std::unique_ptr<Module> makeStorageRoomModule(storageroom::Probe probe);

}  // namespace session
}  // namespace thimsy
