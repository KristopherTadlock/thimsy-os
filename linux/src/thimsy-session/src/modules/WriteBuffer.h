// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// WriteBuffer: the kernel write buffer's size while storage is written (nano-144 wbuf-1 to wbuf-6;
// docs/linux/DECISIONS.md CU-W40-D8-6). Nano's shared controller (nano/NanoWriteBuffer.h) decides the
// size, so one slow card does not fill the page cache and hold up every thread that touches storage.
// On Android Nano writes /proc/sys/vm/dirty_bytes and dirty_background_bytes itself. On Linux Nano runs
// as user nano (OA-27) and cannot, so its WriteBuffer seam (nano/platform/linux/WriteBuffer.cpp) asks
// here through sys.thimsy.wbuf.cap. This module, root, applies the request by the same rules
// (nano/NanoWriteBufferCap.h: the range, half of it as the background part, the order of the two
// writes) and answers in sys.thimsy.wbuf.applied: the cap, or "error:<cap>" when a write failed.
// S00base sets the idle size at boot; this module only follows Nano's requests.
#pragma once

#include <stdint.h>

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace writebuffer {

// What one request does: the files in the order to write them, with their values; empty when the
// request is refused (`why` says why).
struct Plan {
    std::string firstPath, firstValue, secondPath, secondValue;
    std::string why;
    bool ok() const { return why.empty(); }
};

// The request's text (a whole number of bytes) and the cap in force now (-1 unknown).
Plan planFor(const std::string& request, int64_t was);

}  // namespace writebuffer

std::unique_ptr<Module> makeWriteBufferModule();

}  // namespace session
}  // namespace thimsy
