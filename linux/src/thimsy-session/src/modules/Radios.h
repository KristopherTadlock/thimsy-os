// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Radios: Nano's Wi-Fi and Bluetooth switches and a Wi-Fi network's settings, run as root for Nano
// (OA-27, OA-30; nonroot_nano_plan.md "New session verbs"; DECISIONS.md CU-W40-D14-7). Nano will run
// as user nano, which cannot start wpa_supplicant, udhcpc, D-Bus or bluetoothd, set an address or
// write /etc/resolv.conf, so Linux's platform layer asks for them here:
//
//   wifi:on | wifi:off           sh D30net start | stop
//   wifi:follow                  sh D30net follow, asked by the Wlan module (modules/Wlan.h)
//   wifi:apply:<iface>:<id>      sh wpa-action <iface> APPLY <id>, for a wireless interface only
//                                (/sys/class/net/<iface>/wireless)
//   bt:on | bt:off               sh D35bluetooth start | stop; bt:on answers error:none when the
//                                device has no Bluetooth (the script's status 3, or no script)
//
// Each request is answered when its script ends ("ok" or "error:<why>"; core/RadioVerbs.h). The
// scripts run one at a time, in the order asked, as Nano's own worker ran them; one still running
// after 30 s is ended and answered error:timed out. Nothing runs unless Nano or the Wlan module asks, but
// for one thing: a wlan interface that appears after Nano's first frame while the Wi-Fi switch is on runs
// D30net start at once, which had given up waiting for it. The Wlan module's follow comes half a second
// later and then finds Wi-Fi running; it is what stops Wi-Fi when an interface goes.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeRadiosModule();

}  // namespace session
}  // namespace thimsy
