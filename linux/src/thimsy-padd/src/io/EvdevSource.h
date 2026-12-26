// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The source side: finding evdev nodes, opening, grabbing and hiding them, reading their events,
// and driving a vibrator node's force feedback.
//
// Nodes are found through sysfs (<sys>/class/input/eventN: its dev number and device/name), so a
// node padd unlinked from /dev/input earlier (a restart) can still be opened: when
// /dev/input/eventN is gone, padd makes a private node in /dev/.thimsy-padd, opens it and
// removes it again. Hiding is unlinking /dev/input/eventN after opening it, so libudev-zero
// users never see it (plan 5.3; proved or disproved on the device, open question 4).
//
// External pads (docs/linux/controls.md 4): listNodes also reads what core/PadClass.h decides on
// from sysfs (phys, bus, capability bitmaps, properties, whether the node is uinput's), so a node padd
// does not take is never opened. A pad's other nodes (its consumer keys, a DualSense's touchpad) are found
// from there too (companionOf), without being opened.
//
// Keyboards (PADD-ROUTER; overlay.md 5.4): while intercept is on, padd grabs every keyboard
// (isKeyboardNode) and passes its keys to the tap, so a key typed in the menu never reaches the game.
// The keys a keyboard holds at that moment are let go for the game first (releaseHeld writes their
// releases into the node before the grab, so every reader of the node sees them), as Merger lets go
// of the pad's: held keys released within one frame. Closing the node ends the grab.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/Merger.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Rumble.h"

namespace padd {

// One input node as sysfs shows it.
struct NodeEntry {
    std::string event;  // "event3"
    std::string name;   // device/name, for a cheap first match
    unsigned major = 0, minor = 0;
    // device/phys, device/id/bustype, device/capabilities/{ev,key,abs}, device/properties, and
    // whether the node's real path is a uinput device's (isUinputPath, core/PadClass.h).
    NodeClassInput cls;
    // device/uniq, device/id/{vendor,product}: whose node it is (companionOf).
    std::string uniq;
    int vendor = 0, product = 0;
    // The node's real sysfs path (/sys/devices/.../inputN/eventM; "" when realpath failed), from which
    // its pad's LEDs are found (nano/NanoPadLights.h).
    std::string sysPath;
};

// Whether a node is a keyboard padd grabs while the menu is shown: real hardware (not uinput, not
// BUS_VIRTUAL, no padd phys: Thimsy Keys and a port's gptokeyb keyboard are never taken), with EV_KEY
// and every key from KEY_ESC to KEY_S (udev's own keyboard test: the first word of the key bitmap, bit
// 0 aside). The power and volume keys (gpio-keys, rk805-pwrkey) are not keyboards here: the session
// keeps reading them.
bool isKeyboardNode(const NodeClassInput& n);

// Whether a node is a companion of this pad (core/PadSlots.h's isCompanionNode): another node of the same
// controller that sends keys or touches of its own, which Android and libinput read as player 1's keyboard or
// mouse. Its motion sensor is left to games; a node padd would take as a pad is no companion.
bool companionOf(const NodeEntry& n, const NodeInfo& pad);

// The order the pads found together are placed in (nano/NanoPadMerge.h's bootOrder): USB before Bluetooth,
// then by where they are plugged in and by their own address, so a boot numbers them the same every time,
// whatever order the kernel found them in. Not the node's number.
bool bootsBefore(const NodeEntry& a, const NodeEntry& b);

// The USB interface a node is on, from sysfs (core/PadSlots.h's usbInterfaceNumber); -1 none.
int usbInterfaceOf(const std::string& sysDir, const std::string& event);

// Lists <sysDir>/class/input/event*; sorted by number.
std::vector<NodeEntry> listNodes(const std::string& sysDir);

// Reads a node's identity and capabilities from an open evdev fd. False if the ioctls fail.
// Also the node's driver (NodeInfo::driver), from sysfs by the node's device number.
bool queryNode(int fd, NodeInfo* info, SourceCaps* caps);

class EvdevSource {
 public:
    // On /dev, the image's only writable mount without nodev: a device node on /run or /tmp cannot be
    // opened, by root either. Root's alone (0700), and not in /dev/input, which programs watch.
    static constexpr const char* kPrivateDir = "/dev/.thimsy-padd";
    struct Paths {
        std::string devInputDir = "/dev/input";
        std::string privateDir = kPrivateDir;  // for nodes recreated with mknod
    };
    // Opens the node (read-write when it allows, for force feedback), non-blocking.
    static std::unique_ptr<EvdevSource> open(const NodeEntry& entry, const Paths& paths, std::string* err);
    // Wraps an fd that is already open (tests: a pipe or socket carrying struct input_event).
    static std::unique_ptr<EvdevSource> adopt(int fd, const std::string& path, const NodeInfo& info,
                                              const SourceCaps& caps);
    ~EvdevSource();
    EvdevSource(const EvdevSource&) = delete;
    EvdevSource& operator=(const EvdevSource&) = delete;

    int fd() const { return fd_; }
    const std::string& path() const { return path_; }
    const NodeInfo& info() const { return info_; }
    const SourceCaps& caps() const { return caps_; }

    bool grab();
    // Writes a release for every key the node holds now (EVIOCGKEY), then SYN_REPORT, into the node
    // itself: the input core passes them to every reader. Call it before grab(). Returns how many,
    // only when every byte was written; -1 (errno set) when the write failed or was short.
    int releaseHeld();
    // Unlinks the /dev/input node. True when it is gone. Asked again when the node is back: a scan sees a
    // new device in sysfs a moment before the kernel makes its node, so padd may open the device through
    // a node of its own first.
    bool hide();

    enum class Read { Ok, Gone, Error };
    // Reads what is queued (the fd is non-blocking) as source events for source.
    Read readEvents(int source, std::vector<SourceEvent>* out);

    // The node's state now (EVIOCGKEY, and EVIOCGABS for each axis it has).
    bool currentState(std::set<uint16_t>* keysDown, std::map<uint16_t, int32_t>* abs);

    // Force feedback on this node: one FF_RUMBLE effect, re-uploaded for each command.
    bool rumble(const VibCommand& c);

    // The External Controllers sub-section's Vibrate (core/PadSlots.h's kVibrateMagnitude for
    // kVibrateLengthMs): an effect of its own, which a game's rumble, and its end when the pad changes
    // player, leave alone. endBuzz erases it, once its time is over.
    bool buzz();
    void endBuzz();
    // Ends the games' effect: stopped and erased (the pad goes to another player).
    void endRumble();
    // Whether the node still answers (EVIOCGVERSION).
    bool connected() const;

 private:
    EvdevSource(int fd, std::string path) : fd_(fd), path_(std::move(path)) {}
    int fd_ = -1;
    std::string path_;
    NodeInfo info_;
    SourceCaps caps_;
    int ffId_ = -1;    // the games' effect
    int buzzId_ = -1;  // Vibrate's
};

// Watches /dev/input for new nodes (inotify); readable when something changed.
class NodeWatch {
 public:
    static std::unique_ptr<NodeWatch> create(const std::string& devInputDir);
    ~NodeWatch();
    int fd() const { return fd_; }
    // Empties the queue; true if a node was created (a rescan is due).
    bool drain();

 private:
    int fd_ = -1;
};

}  // namespace padd
