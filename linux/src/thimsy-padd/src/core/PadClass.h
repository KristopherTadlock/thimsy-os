// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Which input nodes padd takes as external pads, and the face-button source tag of each padd
// device (docs/linux/controls.md 4.1 and 5.4). Pure: what sysfs says comes in, a decision goes out.
//
// The rule is base gammapad's (controller_layout_plan.md 1.3), so the same pads are taken on
// Android and Linux. A node that no device.json source names is taken when it is real hardware
// (not a uinput device under /devices/virtual/input, not BUS_VIRTUAL, and not one of padd's by its phys:
// padd's own devices, Thimsy Keys and every uinput device a port makes, gptokeyb's among them,
// are never taken; a Bluetooth LE pad, which BlueZ makes through uhid under
// /devices/virtual/misc/uhid with its real bus, is real hardware), is not a motion sensor or a
// pointer (INPUT_PROP_ACCELEROMETER, INPUT_PROP_POINTER, INPUT_PROP_BUTTONPAD), and is a gamepad:
// EV_KEY with BTN_GAMEPAD (BTN_SOUTH) and EV_ABS with ABS_X and ABS_Y or ABS_HAT0X and ABS_HAT0Y.
// Or its name is in persist.gammaos.gamepad.devices (Devices to Capture), as on Android; the
// virtual, sensor and pointer rules still hold for those. The cases are a shared table,
// nano/test/fixtures/padclass/nodes.json, which padclass_test runs and gammapad's host test can run
// once its grab decision is pure.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "NanoPadStandard.h"
#include "core/PadSpec.h"
#include "thimsy/padd_protocol.h"

namespace padd {

// One node as sysfs shows it under /sys/class/input/eventN/device.
struct NodeClassInput {
    std::string name;            // name
    std::string phys;            // phys (a padd device's starts with kPhysPrefix)
    int bus = 0;                 // id/bustype
    bool isVirtual = false;      // a uinput device: isUinputPath(the node's real sysfs path)
    std::set<uint16_t> ev;       // capabilities/ev (EV_*)
    std::set<uint16_t> keys;     // capabilities/key
    std::set<uint16_t> abs;      // capabilities/abs
    std::set<uint16_t> props;    // properties (INPUT_PROP_*)
};

enum class NodeClass { External, Ignore };
// Why a node is left alone (nodes.json's "reason").
enum class IgnoreReason { None, Virtual, OwnDevice, Sensor, Pointer, NoGamepadButton, NoStickOrHat };

struct Classified {
    NodeClass cls = NodeClass::Ignore;
    IgnoreReason reason = IgnoreReason::None;
    std::string why;  // for Ignore: the reason in words, logged once
};

// Whether a node's real sysfs path (realpath of /sys/class/input/eventN) is a uinput device's:
// it runs through /devices/virtual/input/. uhid's devices (Bluetooth LE pads through BlueZ's
// HID-over-GATT) sit under /devices/virtual/misc/uhid/ and are real pads, so they are not.
bool isUinputPath(std::string_view realPath);

// The decision for a node that matched no device.json source. devicesToCapture: the names in
// persist.gammaos.gamepad.devices (parseDeviceList).
Classified classifyNode(const NodeClassInput& n, const std::vector<std::string>& devicesToCapture);

// A sysfs capability bitmap as the kernel prints it (input_print_bitmap): words of bitsPerWord
// bits in hex, the most significant first, separated by blanks ("120013" or "7fff 0 0 0 1").
// Bits the text cannot hold (over 0xffff) are dropped; bad text gives an empty set.
std::set<uint16_t> parseSysfsBitmap(std::string_view text, unsigned bitsPerWord = sizeof(unsigned long) * 8);

// persist.gammaos.gamepad.devices: names separated by ';' (Nano's Devices to Capture row joins
// them so), blanks around each trimmed, empty ones dropped.
std::vector<std::string> parseDeviceList(std::string_view text);

// The face-button source tag (EV_MSC MSC_SERIAL before each face button, gammapad's
// VirtualGamepad::writeEvent values): 1 when the pad's print is Nintendo's (A right, B bottom),
// 2 otherwise. Nano's NanoAbxy reads a padd device's face buttons by their print with it. The rule is
// gammapad's, so a pad behaves the same in Nano's menus on both builds (OA-72).
constexpr int kTagNintendo = 1;
constexpr int kTagXbox = 2;
// The built-in pad: its device.json face_layout ("nintendo" and "saturn" are Nintendo prints;
// "xbox", or none given, Xbox).
int faceTagFor(const PadSpec& spec);
// An external pad: 2, as gammapad tags every pad but its built-in one (kSourceXbox), a Switch Pro
// too. Whether a Nintendo-print pad (vendor 0x057e) should be 1 is controls.md's question Q5 (check
// C-5); if so, the tag comes from Nano's pad model (standardPadSpec's print for the vendor), and
// gammapad changes with it, so both builds take it from one table.
int faceTagForExternal(const NodeInfo& node);
// Whether the built-in pad gives a launch its A, B, X and Y as an Xbox pad's of those names (Merger::setPrinted;
// CU-ARCD-LABELS-1): on the RG ARC (face_layout "saturn"), under a program of any known kind
// (sys.thimsy.game.kind) but RetroArch, whose RetroPad already has them by the ARC's print, and in Mouse Mode
// over any program. Every other pad gives them by position.
bool facesByPrint(const PadSpec& spec, const std::string& kind, bool mouseMode);
// A program (its definition's id) that reads Thimsy Gamepad's top button as X and its left one as Y: Joey64, which
// takes /dev/input's codes by Android's Generic.kl (BTN_NORTH, 307, is BUTTON_X). The ARC's X and Y are by their
// print there as they come, so only A and B are exchanged. To go when Joey64 has a layout for 5448:0001.
bool xyCrossed(const std::string& definition);

// Which codes a pad sends for its positions (OA-76 Q10): nano/NanoPadStandard.h's padCodesFor on what
// its node reports (bus, ids, driver, phys). xpad, the Xbox Bluetooth pads and most pads hid-generic
// drives are XInput (the left button 307, the top 308), 045e:02e0 XboxBtLegacy, the hid-generic pads of
// kDirectInputPads DirectInput, one NintendoPrint (hidGenericCodes), others gamepad.rst's Standard. A pad's
// routes to its player's device follow it (core/Merger.h's mergedRoutes), so every padd device's codes are
// gamepad.rst's, whatever the pad.
using PadCodes = android::bmap::PadCodes;
PadCodes padCodesOf(const NodeInfo& node);

// Whether a node may be taken for one of device.json's sources, by its name. A driver may give its
// input device no parent, so a virtual one can be a source; but only before the pad stands. A port
// may make a device with a source's name later (OA-45), and its presses would come out of the
// built-in pad, which presses Nano's menu (ROOT-ORDERS-5).
inline bool mayBeSource(const NodeClassInput& n, bool padStands) { return !(n.isVirtual && padStands); }

// A player's device's phys (UI_SET_PHYS): "thimsy-padd/p<player>", the same whatever pad is behind it.
std::string playerPhys(int player);
using thimsy::padd::kPhysPrefix;  // thimsy/padd_protocol.h, which Nano on Linux compiles too

}  // namespace padd
