// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The DualScreen module (DUAL-1, DECISIONS.md CU-DUAL; core/DualScreen.h has the rule): display
// leases for Dual Screen with a monitor.
//   - It probes whether leases work on the card (sys.thimsy.display.leases): at its start when Nano
//     is not running, else at the first launch, once Nano has let go of the card. The probe takes
//     the card's master, leases one output and revokes it, then drops master. A card that another
//     holds or that cannot be opened yet is no answer: the key stays unset and the launch tries.
//   - It publishes Cap::DualScreen (sys.thimsy.display.dual) and, while the screens are arranged as
//     Dual Screen, sys.gammaos.display.main_now.
//   - At a launch arranged so (Module::launchFds), for a KMS game that takes the plane hook (whose
//     open() turns /dev/dri/card* into the lease: libthimsy-plane's lease.c), it takes the card's
//     master and makes two leases with kms::planLeases: the main screen's for the game, the second
//     screen's for the overlay (thimsy-stage passes it on). It stays master, the lessor, until the
//     launch ends (onLaunchEnded): then it revokes both and drops master, before Nano is started
//     again and takes the card back. A game without the hook, or a Wayland one, runs as it would on
//     one screen (the card as it is, no leases); so does a launch whose hook will not run, by
//     ShaderPreload's own rule (safe mode, or no hook copy installed for the game's ABI).
// Its io is injectable (the card's open and ioctl), so the tests run it on testing/fake_kms.h.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "thimsy/kms.h"

namespace thimsy {
namespace session {

struct DualScreenIo {
    // Opens the card (read-write, close-on-exec): the descriptor, or -1 with errno.
    std::function<int(const std::string& path)> open;
    kms::IoctlFn ioctl;
    // Nano draws its home on two screens (DUAL-1b2). Until it does, Cap::DualScreen stays off and
    // the screens are never arranged as Dual Screen: the leases are made only in the tests.
    bool nanoTwoScreens = false;
};

// The card it opens, under the session's root (Context::path): libthimsy's, the one the plane hook
// answers with the game's lease.
constexpr const char* const kDualCardPath = kms::kLeaseCardPath;

std::unique_ptr<Module> makeDualScreenModule();
std::unique_ptr<Module> makeDualScreenModuleWith(DualScreenIo io);

}  // namespace session
}  // namespace thimsy
