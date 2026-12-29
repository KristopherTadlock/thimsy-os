// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// SleepNotice: tells the player what a deep sleep that did not wake leaves behind. The device was dark
// until Power was held, and from this start on it sleeps in s2idle (io/DeepSleepGuard.h), which uses more
// battery. Only session.log said so.
//
// The session sets sys.thimsy.power.deep_failed to "1" at the start that turns deep off, before the
// modules start; the banner is written then, before the boot's first Nano, and waits for the home's
// first look (nanoprompt::startNotice). "told" keeps a session started again from repeating it. A later
// start says nothing: the note on the card says "off" by then.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace sleepnotice {

constexpr const char* kDeepFailedKey = "sys.thimsy.power.deep_failed";
constexpr const char* kNotice = "deep_sleep_failed";   // Nano's kDeepSleepFailedKey (nano/NanoPrompt.h)
constexpr Ms kShownMs = 10000;   // the longest Nano shows a banner

}  // namespace sleepnotice

std::unique_ptr<Module> makeSleepNoticeModule();

}  // namespace session
}  // namespace thimsy
