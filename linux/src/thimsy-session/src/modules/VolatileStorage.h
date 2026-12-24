// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// VolatileStorage: tells the player that nothing is kept this boot. When the card's data partition is
// missing or does not mount, even after a check, S00base mounts a tmpfs on /storage: Nano starts as on a
// new device, and every setting, and every save an emulator keeps in internal storage, is gone at the
// next restart. Only the kernel log said so.
//
// Once per boot the shared banner says it (the storage_volatile notice; Battery.h has the format). The
// notice is written here, before the boot's first Nano starts, and waits: it is one of the two the home
// shows though it finds them at its first look (nanoprompt::shownAtStart), so a slow start, or a Nano that
// ends before that look, does not lose it. With the data partition mounted the module does nothing.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace volatilestorage {

constexpr const char* kFirstFrameKey = "sys.thimsy.nano.first_frame";
constexpr const char* kNotice = "storage_volatile";   // Nano's kStorageVolatileKey (nano/NanoPrompt.h)
constexpr Ms kShownMs = 10000;   // the longest Nano shows a banner

}  // namespace volatilestorage

std::unique_ptr<Module> makeVolatileStorageModule();

}  // namespace session
}  // namespace thimsy
