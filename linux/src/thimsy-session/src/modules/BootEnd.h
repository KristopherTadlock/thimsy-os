// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BootEnd: the end of the start (BOOT-1500; linux/docs/init.md "A faster start"; DECISIONS.md
// CU-BOOT-1500-1). When the menu's first frame is on the screen (sys.thimsy.nano.menu_shown=1) the
// module says in the log how often Nano had to wait for the card until then: its major page faults,
// from /proc/<pid>/stat. The read-ahead is there to bring that number near zero, and
// linux/tools/boot_times.py prints it, so its effect is read from one start.
//
// It also ends the start's quick RCU: S00base sets /sys/kernel/rcu_expedited to 1, which makes the kernel
// finish at once what it otherwise waits 10 to 30 ms for (each input device opened and grabbed, each driver
// loaded and mount made), at the price of interrupting every core. The menu and the games are not to pay
// that, so it is 0 again from the menu's first frame, or kGiveUpMs after the session's start when no menu
// comes (the charge screen, a Nano that cannot start). Not when Nano starts again: only a boot is hurried.
//
// Nothing runs per frame: the module acts once a boot, on one key or its timer.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace bootend {

constexpr const char* kMenuShownKey = "sys.thimsy.nano.menu_shown";   // Nano's display: "1", once a boot
constexpr const char* kRcuExpedited = "/sys/kernel/rcu_expedited";
constexpr Ms kGiveUpMs = 30000;
constexpr const char* kNanoPid = "/run/thimsy/nano.pid";

// The major page faults (the pages read from the card) in a /proc/<pid>/stat line; -1 when the line
// is not one. The program's name is between brackets and may hold spaces and brackets of its own.
long majorFaults(const std::string& stat);

}  // namespace bootend

std::unique_ptr<Module> makeBootEndModule();

}  // namespace session
}  // namespace thimsy
