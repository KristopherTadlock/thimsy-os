// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// News of keyboards, mice and touch screens for the programs that already run (CU-ARCD-PAD-MENUS-4).
//
// SDL and RetroArch hear of an input device that joins or leaves from libudev's monitor. The image's
// libudev is libudev-zero, whose monitor listens to a netlink group (kUdevGroup, io/Netlink.h) that
// the kernel does not send to: a udev daemon would, and the image has none. So a mouse plugged in
// during a game, or the one thimsy-padd makes for Mouse Mode, did nothing until the program started
// again. The session, which reads the kernel's uevents already, repeats those of input event nodes to
// that group.
//
//   when       an "add" only once the node's owner and mode are set (Session::updateInputNodes): the
//              program opens the node as it hears of it, and RetroArch tries once. A "remove" at once.
//   what       the kernel's own message with the capabilities of the device above the node (EV, KEY,
//              REL, ABS, PROP). libudev-zero works out ID_INPUT_MOUSE and the others from them, and
//              looks for them in sysfs otherwise, where a removed device no longer is.
//   left out   what libudev-zero calls a joystick. thimsy-padd hides a controller's own node and gives
//              the programs its players' instead; SDL finds those by itself (CU-SEEDLESS-PIN-5), and
//              RetroArch would count both (docs/linux/controls.md 4.3).
//
// Pure: no system calls; Session sends what this returns.
#pragma once

#include <map>
#include <string>

#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

class InputRepeater {
 public:
    using Env = std::map<std::string, std::string>;   // a sysfs "uevent" file

    // A node that was there when the session started: its removal is repeated, its arrival is not.
    void present(const std::string& devname, const Env& device);
    // The kernel's "add" of an event node, with the uevent file of the input device above it.
    void added(const Uevent& ev, const Env& device);
    // The node may be opened now: the message to send, "" when none waits.
    std::string ready(const std::string& devname);
    // The kernel's "remove": the message to send, "" for a node that is left out.
    std::string removed(const Uevent& ev);

    // "input/event7": the only nodes repeated (not input/mouse0 or input/js0).
    static bool isEventNode(const std::string& devname);
    // The rule of libudev-zero 1.0.5's set_properties_from_evdev for ID_INPUT_JOYSTICK.
    static bool isJoystick(const Env& device);

 private:
    struct Node {
        Env caps;
        std::string waiting;   // the "add" to send once the node may be opened
    };
    std::map<std::string, Node> nodes_;   // by devname; joysticks are not in it
};

}  // namespace session
}  // namespace thimsy
