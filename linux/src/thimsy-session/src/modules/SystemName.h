// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// SystemName: System Settings > System Name on Linux (W40-C9, the owner's Linux settings split of
// 2026-12-11; FEATURE-GAPS S-11; linux/docs/session.md "SystemName"). Nano stores the name the user
// typed in persist.gammaos.nano.system_name (shared code, as on Android) and shows it, else the
// device's model (ro.product.model), else "Thimsy". On Android nothing else reads the key; on Linux
// the name is the device's name on the network and over Bluetooth:
//
//   - At the session's start and at each change, the module publishes the name it resolved in
//     sys.thimsy.system.name and sets the kernel's host name from it (hostnameFor: "Kris's RG35XX"
//     is kris-s-rg35xx). D30net's `hostname -F /etc/hostname` runs later (rcD) and only while the
//     kernel's name is still unset, so it no longer puts "thimsy" back. Under --fake-hw the host
//     name goes to <root>/run/fake-hw/hostname instead.
//   - While Bluetooth runs (device.json has it, persist.thimsy.bluetooth.enabled is 1 and bluetoothd
//     is alive by its pidfile and /proc comm, as D35bluetooth and BtSleep check), it runs
//     `bluetoothctl --timeout 5 system-alias <name>`: at the start, at each change of the name, when
//     the switch turns on and when the pairing agent becomes ready (bluetoothd is then on the bus).
//     BlueZ keeps the alias with the adapter's state on the data partition. A controller that is not
//     there yet (bluetoothctl fails) is asked again every kRetryMs, kTries times at most; one run at
//     a time, and a change during a run runs once more with the newest name. Without bluetoothctl
//     (exit 127) it stops asking until the next change.
//   - Syncthing takes the host name as its device name when it makes a fresh config; an existing
//     config keeps the name set in Nano's Syncthing menu (TODO.md W40-C9).
//
// Nothing per frame, and no timer while nothing is asked for.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace systemname {

// Nano's key (Android's name) and the model it falls back to.
constexpr const char kNameKey[] = "persist.gammaos.nano.system_name";
constexpr const char kModelKey[] = "ro.product.model";
// This module's: the name it resolved.
constexpr const char kResolvedKey[] = "sys.thimsy.system.name";
// Bluetooth's (D35bluetooth's and the pairing agent's).
constexpr const char kHasBluetooth[] = "ro.thimsy.device.bluetooth";
constexpr const char kBtEnabled[] = "persist.thimsy.bluetooth.enabled";
constexpr const char kAgentReady[] = "sys.thimsy.btagent.ready";
constexpr const char kBluetoothdPid[] = "/run/bluetoothd.pid";
// Where the host name goes under --fake-hw.
constexpr const char kFakeHostname[] = "/run/fake-hw/hostname";

constexpr Ms kRetryMs = 1000;
constexpr int kTries = 10;

// The name the device goes by: stored, else model, else "Thimsy" (a value of spaces only counts as
// unset).
std::string displayName(const std::string& stored, const std::string& model);

// The host name for a name (RFC 1123, one label): ASCII letters and digits, lowercased; every other
// run of characters becomes one '-'; no '-' at either end; at most 63 characters; "thimsy" when
// nothing is left ("Kris's RG-35XX Plus" -> "kris-s-rg-35xx-plus").
std::string hostnameFor(const std::string& name);

// The Bluetooth name for a name: the name without control characters, cut to BlueZ's 248 bytes at
// a whole UTF-8 character.
std::string bluetoothAlias(const std::string& name);

}  // namespace systemname

std::unique_ptr<Module> makeSystemNameModule();

}  // namespace session
}  // namespace thimsy
