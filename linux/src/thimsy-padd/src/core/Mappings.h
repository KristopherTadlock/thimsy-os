// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The players' devices' mapping for SDL and RetroArch, made from Thimsy Gamepad's own layout, which all of
// them have (docs/linux/controls.md P-1, P-8, P-56, P-57 and 4.2). Pure. padd writes them at start, beside
// its tap:
//
//   /run/thimsy/input/gamecontrollerdb.txt                 SDL_GAMECONTROLLERCONFIG_FILE (Nano's
//                                                          launcher sets it for every game)
//                                                          (one line: SDL looks it up by the identity)
//   /run/thimsy/input/autoconfig/udev/Thimsy Gamepad.cfg   RetroArch's udev joypad autoconfig, and one
//   /run/thimsy/input/autoconfig/udev/Thimsy Player N.cfg  for each player 2 to 16
//
// One file shipped in the image cannot serve every device: a mapping names buttons and axes by
// index, and the index of a button depends on which buttons the pad declares, which device.json
// decides (the ARC has no sticks, an H700 has two). So each is made from the layout padd created.
//
// Both mappings are by position, the kernel's gamepad.rst: BTN_SOUTH is the bottom button (SDL's
// a, the RetroPad's B), BTN_EAST the right (b, A), BTN_WEST the left (x, Y), BTN_NORTH the top (y,
// X). Without the SDL line SDL's automatic mapping takes BTN_X (the same code as BTN_NORTH) as x,
// and the X/Y pair would cross (controls.md 5.1). ABXY Swap is padd's own, so neither mapping
// changes with it.
//
// Indexes, as SDL2's Linux joystick and RetroArch's udev driver count them (guess: SDL2 2.0.16 and
// later, RetroArch 1.22.2; device check C-9): buttons are the pad's keys from BTN_JOYSTICK (0x120)
// up, then those below it, each in code order; axes are its ABS codes in order with the hats left
// out; the first hat is h0 (up 1, right 2, down 4, left 8).
#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "core/Merger.h"
#include "thimsy/padd_protocol.h"

namespace padd {

// The index of each of the pad's keys and non-hat axes, by the rule above. mappings_test holds the
// rule to SDL's and RetroArch's own published mappings of an Xbox 360 pad (xpad).
std::map<uint16_t, int> buttonIndexes(const Layout& l);
std::map<uint16_t, int> axisIndexes(const Layout& l);

// SDL2's GUID for an evdev device with CRC 0, which SDL 2.26 and later match against any name CRC
// (and older SDL never sets): bus, vendor, product and version as little-endian 16-bit words.
std::string sdlGuid(uint16_t bus, uint16_t vendor, uint16_t product, uint16_t version);

// The SDL game controller mapping line for a player's device with this layout, ending in
// "platform:Linux," and a newline; and every player's, one line each (their GUIDs differ in the version,
// PadSpec.h's playerVersion, and an SDL older than 2.0.16 finds a line by the whole GUID).
std::string sdlMapping(const Layout& l, int player = 1);
std::string sdlMappings(const Layout& l);

// RetroArch's autoconfig file for one device with this layout (input_driver "udev"), and its name under
// kInputDir. playerDeviceName: "Thimsy Gamepad" for player 1, "Thimsy Player N" for the others.
std::string retroarchAutoconfig(const Layout& l, const std::string& name = kPadName);
std::string playerDeviceName(int player);
std::string retroarchAutoconfigFile(int player);

// Where they go: thimsy/padd_protocol.h, whose kSdlMappingPath Nano's launcher gives every game.
using thimsy::padd::kInputDir;
using thimsy::padd::kRetroarchAutoconfigFile;
using thimsy::padd::kSdlMappingFile;

}  // namespace padd
