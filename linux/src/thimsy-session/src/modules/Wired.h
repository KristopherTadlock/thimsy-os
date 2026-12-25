// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Wired: a USB Ethernet adapter or a dock (and QEMU's eth0) gets an address by itself while its
// cable is in, as Android's EthernetService does (DECISIONS.md CU-FIRST-BOOT-9 to 12;
// linux/docs/session.md "Wired network"). The kernel tells of adapters and cables on a route netlink
// socket; the module then looks at /sys/class/net and runs, as root and one at a time,
//
//   sh /usr/share/thimsy/net/wired-action ethN link   a new adapter: its link up, so the kernel
//                                                     sees the cable
//   ... up                                            the cable is in: DHCP
//   ... down                                          the cable or the adapter is out
//
// A wired adapter is eth0 to eth9, as Android's default eth\d, with no DEVTYPE in its uevent file.
// The kernel names usbN what is a link to one computer or phone: this device's own gadget (USB
// Debugging's NCM), a tethering phone.
//
//   - It starts at Nano's first frame (sys.thimsy.nano.first_frame), beside rcD, whose later scripts
//     are slow on a new card; or at rcD's end when no first frame came. Never before that, and never
//     on a charge-screen boot.
//   - A cable that went out and in again since the last look (carrier_changes), an adapter with a
//     new ifindex, and a wake from sleep each ask for the address anew: it may be another network.
//   - Airplane mode does not touch it: on Android it turns radios off, not Ethernet.
//   - Nothing polls. A burst of messages gives one look, kSettleMs after the first. A script still
//     running after 30 s is ended.
//   - A script that failed is tried again after 5 s, three times; then the next change is waited for.
//     A link that could not be set up shows no cable, so for it that is an interface coming or going
//     (a "net" uevent) or a wake; not a netlink message, which every Wi-Fi scan gives too.
//   - Root alone steers it: the names come from the kernel and no request or key is read but those
//     two, which only decide when it starts.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace wired {

constexpr const char kAction[] = "/usr/share/thimsy/net/wired-action";
constexpr const char kNetRun[] = "/run/thimsy/net";
constexpr Ms kSettleMs = 300;
constexpr Ms kScriptMs = 30000;
constexpr Ms kRetryMs = 5000;
constexpr int kRetries = 3;
constexpr const char kFirstFrameKey[] = "sys.thimsy.nano.first_frame";

// "eth0" to "eth9".
bool wiredName(const std::string& name);

}  // namespace wired

std::unique_ptr<Module> makeWiredModule();

}  // namespace session
}  // namespace thimsy
