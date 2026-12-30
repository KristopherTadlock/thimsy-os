// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The DualScreen module (DUAL-1, DECISIONS.md CU-DUAL; core/DualScreen.h has the rule): display
// leases for Dual Screen with a monitor.
//   - It learns whether leases work on the card (sys.thimsy.display.leases) from the first one a
//     launch needs, and expects them to work until then (CU-RESTART-6). It never touches the card at
//     its start, which Nano waits for. A card that another holds or that cannot be opened, or a
//     lease that failed for a passing reason (leaseErrorIsRefusal), is no answer: the key stays
//     unset, that launch runs on one screen and the next one tries again.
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

#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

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

// kms::createLease for a launch, here and in the Launch module's Keep Running: the first one that
// tells is kept as kKeyDisplayLeases (CU-RESTART-6). oneScreen: the objects are one screen's
// (leaseErrorIsRefusal). what: the screens, for the log.
int makeLease(Context& ctx, int card, const kms::IoctlFn& io, const std::vector<uint32_t>& objects, bool oneScreen,
              const std::string& what, uint32_t* lessee, std::string* err);

std::unique_ptr<Module> makeDualScreenModule();
std::unique_ptr<Module> makeDualScreenModuleWith(DualScreenIo io);

}  // namespace session
}  // namespace thimsy
