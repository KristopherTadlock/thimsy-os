// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Who may do what with an evdev node (ROOT-ORDERS-5).
//
// Writing to an event node is the same as pressing its buttons: every reader gets the event as if the
// device had sent it. A launched program that could write to the power key's node, or to a node Nano
// reads, could press what only the user may. So a node may be read by group input and written by
// nobody, but for two kinds of device:
//
//   padd's gamepads   a game's force feedback is written to them. No Nano that runs beside a game
//                     reads these nodes (nano/platform/linux/InputPolicy.h's wantsDevice): it gets the
//                     pads from padd's tap.
//   a port's own      made through /dev/uinput, which only a port has (OA-45): gptokeyb's keyboard,
//                     say. The port's group reads and writes it; Nano and the session do not read it,
//                     so it presses nothing but the port's own game.
//
// A virtual device is padd's when padd's list says so (thimsy/input_devices.h). Any other one that
// appears while a port's launch lives is taken for the port's: nothing tells a headset's remote
// control buttons, which BlueZ makes the same way, from them, so those wait until the port has ended.
// A port can hand its open /dev/uinput to a program that runs beside it, so "a port runs" lasts until
// no launched program is left (modules/Launch.h guardsPortDevices). After that only root can make
// one, and it is read as any other device.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/NodePolicy.h"
#include "core/Types.h"
#include "io/Sysfs.h"
#include "thimsy/input_devices.h"

namespace thimsy {
namespace session {

enum class NodeUse {
    Read,      // the rule's own: group input reads
    Pad,       // group input reads and writes
    Foreign,   // a port's: group uinput only, and not read by the session
    Later,     // a virtual device padd may be about to list: left root's own until then
    Unsure,    // the same while a port runs: the port may read it at once, and nobody write it. A
               // program that looks for keyboards once, as it starts, finds the port's
};
const char* toString(NodeUse u);

struct InputNode {
    std::string event;        // "event7"
    std::string input;        // "input12"; "" when sysfs does not say
    bool isVirtual = false;   // made through uinput (or by a driver with no parent device)
};

// Every event node sysfs shows, by name.
std::vector<InputNode> inputNodes(const Sysfs& sysfs);
// One of them, "" as its input when it is not there.
InputNode inputNode(const Sysfs& sysfs, const std::string& event);

class InputNodes {
 public:
    // How long an unlisted virtual device waits for padd's list.
    static constexpr Ms kListWaitMs = 250;

    void setListed(thimsy::padd::InputDeviceList listed) { listed_ = std::move(listed); }
    // A port's launch lives, parked ones included.
    void setPortRuns(bool on) { portRuns_ = on; }

    // Decides every node; devices that have gone are forgotten. settle: nothing waits (the session's
    // start, before Nano and with no launch).
    void update(const std::vector<InputNode>& nodes, Ms now, bool settle);
    // The answer for a node of the last update; Later for one it did not have.
    NodeUse use(const std::string& event) const;
    // When a waiting device is decided without the list; kNever for none.
    Ms nextDeadline() const;

    // The rule's action (planNode) for a node of this use; false when the node is left alone.
    // uinputGid: /etc/group's, or 0 when it has none (a port's node is then root's own).
    static bool actionFor(NodeUse use, gid_t uinputGid, NodeAction* action);

 private:
    NodeUse decide(const InputNode& n, Ms now, bool settle);

    thimsy::padd::InputDeviceList listed_;
    bool portRuns_ = false;
    std::map<std::string, NodeUse> uses_;    // by event node
    std::map<std::string, Ms> waiting_;      // input name -> since when
    std::set<std::string> known_;            // virtual, unlisted, and not a port's
    std::set<std::string> foreign_;
};

}  // namespace session
}  // namespace thimsy
