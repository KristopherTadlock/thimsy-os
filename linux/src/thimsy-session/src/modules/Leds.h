// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Leds module (RGB-LED; FEATURE-GAPS S-30a; DECISIONS.md CU-RGB-LED; linux/docs/session.md,
// "LEDs"): the RGB stick LEDs, the work Android's GammaRGB daemon (gammargb, started by the vendor's
// init.gammargb.rc) does in Nano mode. It reads the rgb.* settings Nano's RGB rows write
// (core/LedEffects.h has the keys and what each LED shows) and drives the LEDs device.json's leds
// block names (linux/schema/device.d/leds.schema.json):
//
//   multicolor  the kernel's multicolor LED class: one /sys/class/leds/<name> per LED, its
//               multi_intensity in multi_index's order and its brightness;
//   rgb-nodes   three single-colour LED class nodes per LED (red, green, blue), each a brightness;
//   serial      an LED controller on a UART (the H700 devices' stick-LED MCU): one frame per change,
//               laid out by the block (header, each LED's bytes in color_order, a checksum, trailer);
//   pending     a device the importer knows has stick LEDs (ROCKNIX's quirk) whose control facts
//               wait for Phase 0 (TODO.md, RGB-LED): the module does not start.
// A "power" LED class node, when the block names one, is turned on while any LED is lit and off
// when all are dark (the H700 devices' MCU supply, a GPIO LED in their device trees).
//
// Nothing runs per frame: the module writes the LEDs when a key it watches changes, and sets a timer
// (core/LedEffects.h kTickMs, or fadeStepMs for a fade) only while an effect runs, a colour fades or
// the Start+Select flash plays. In Follow Screen with Fade on, each sample fades over one sample
// period, so the timer runs while the samples keep changing (CU-RGB-LED-6). A device without an RGB
// block leaves the module out (start returns false).
//
// The LEDs go dark while sys.thimsy.power.state is "sleeping" (the screen off: a sleep or a doze),
// and in a sleep step before the suspend (the key's change would come too late); a step after the
// wake lights them again, but not after a wake kept dark (Services::keepScreenOff): the screen is
// still off and the device sleeps again. They go dark when the session stops.
//
// Effects 1-5 are offered on every device with LEDs (Chase and Rainbow Wave need two LEDs or more):
// at start the module writes persist.gammaos.rgb.effect<N>.supported, which Nano's Effect chooser
// reads, when the stored value differs.
//
// Verb: "leds:flash" plays the flash now (whatever Start+Select LED says), "leds:refresh" reads the
// settings again and writes the LEDs. Both answer "ok"; anything else is an error.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/LedEffects.h"
#include "core/Module.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {

// device.json's leds block, as the module drives it.
struct LedDevice {
    enum class Backend { None, Pending, Multicolor, RgbNodes, Serial };
    struct RgbNode {
        std::string red;
        std::string green;
        std::string blue;
    };
    struct Serial {
        std::string device;               // /dev/ttyS5
        int baud = 0;
        std::vector<uint8_t> header;
        std::vector<uint8_t> trailer;
        std::string checksum = "none";    // none, sum8 (the bytes' sum, low 8 bits) or xor8
        int checksumFrom = 0;             // the first byte the checksum covers (0: the header's first)
    };

    Backend backend = Backend::None;
    std::string power;                    // an LED class directory, or ""
    std::string colorOrder = "rgb";       // serial: each LED's bytes; multicolor: without multi_index
    leds::Layout layout;
    std::vector<std::string> nodes;       // multicolor: one LED class directory per LED, frame order
    std::vector<RgbNode> rgbNodes;        // rgb-nodes: one per LED, frame order
    Serial serial;
};

// Reads device.json's "leds" value. False, with *why, when there is nothing the module can drive: no
// block, the importer's list of plain LED class nodes, a pending block, or a malformed one.
bool parseLedDevice(const json::Value& leds, LedDevice* out, std::string* why);

// The serial frame for one frame of colours (one per LED, frame order).
std::vector<uint8_t> encodeSerialFrame(const LedDevice::Serial& serial, const std::string& colorOrder,
                                       const leds::Frame& frame);

// A multicolor LED's multi_index ("red green blue"): for each of its intensities, 0 for red, 1 for
// green, 2 for blue, -1 for a colour the LEDs' RGB does not drive (left at 0).
std::vector<int> parseMultiIndex(const std::string& text);
// color_order ("rgb", "grb", ...) as channel numbers, or empty when it is not a permutation of rgb.
std::vector<int> channelOrder(const std::string& colorOrder);

std::unique_ptr<Module> makeLedsModule();

}  // namespace session
}  // namespace thimsy
