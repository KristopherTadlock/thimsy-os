// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// SafeMode: Quick Menu > Power > Safe Mode on Linux (FEATURE-GAPS S-26; DECISIONS.md
// CU-SESSION-SYS). Android's safe mode boots with third-party code turned off; Linux's sets aside
// what the user added to the image, for one boot:
//
//   reboot:safe   persist.thimsy.safe_mode_next=1, then the reboot
//
// At the next start the module moves the flag to sys.thimsy.safe_mode=1 (linux/docs/session.md,
// "Shared runtime keys") and clears it, so safe mode lasts one boot. While that key is 1:
// SHADER-PKG's ShaderPreload puts no LD_PRELOAD in a game's environment (no plane hook, so no
// global or user shaders), and EMU-DEFS' NanoEmuDefs loads only the image's emulator definitions
// (no user definition folders, no ports). A respawned session keeps the run key it finds.
// Cap::RebootSafeMode is the marker /usr/share/thimsy/features/safe-mode.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace safemode {

constexpr const char* kNextKey = "persist.thimsy.safe_mode_next";
constexpr const char* kKey = "sys.thimsy.safe_mode";

}  // namespace safemode

std::unique_ptr<Module> makeSafeModeModule();

}  // namespace session
}  // namespace thimsy
