// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// VolatileStorage: tells the player that nothing is kept this boot. When the card's data partition is
// missing or does not mount, even after a check, S00base mounts a tmpfs on /storage: Nano starts as on a
// new device, and every setting, and every save an emulator keeps in internal storage, is gone at the
// next restart. Only the kernel log said so.
//
// Once per boot, a moment after Nano's first frame, the shared banner says it (the storage_volatile
// notice; Battery.h has the format). With the data partition mounted the module does nothing.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace volatilestorage {

constexpr const char* kFirstFrameKey = "sys.thimsy.nano.first_frame";
constexpr const char* kNotice = "storage_volatile";   // NanoMenuPrompt.cpp's bannerText has its text
// Nano takes a banner it finds at its first look for an old one, so the notice comes after that look.
constexpr Ms kDelayMs = 3000;
constexpr Ms kShownMs = 10000;   // the longest Nano shows a banner

}  // namespace volatilestorage

std::unique_ptr<Module> makeVolatileStorageModule();

}  // namespace session
}  // namespace thimsy
