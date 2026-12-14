/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Follow Screen's platform parts (W40-D12, RGB-FOLLOW; docs/linux/DECISIONS.md CU-W40-D12). The
// sampler itself (the gate, the keys, the pipeline, Sampling FPS and the ramp) is shared code:
// NanoRgbFollow.h, called by NanoMenuRgbFollow.cpp at the home.
//
//   firmware  As nano-144: the colour goes to persist.gammaos.primary.rgb_hex, which the GammaRGB
//             daemon reads, and the sampler ramps it, as SurfaceFlinger's sampler does. The gate's
//             keys unset read as off (the vendor's build.prop sets them); the screen is on when
//             sys.screen.state is "on"; its level is the framework's debug.tracing.screen_brightness
//             (0..1).
//   linux     The colour goes to the run key sys.thimsy.leds.follow, which thimsy-session's Leds
//             module reads and ramps itself (CU-RGB-LED-9: a persist key is a durable file write, too
//             dear at the sample rate), so the sampler sends each sample once. Unset, the gate's keys
//             read as Nano's rows and the Leds module read them: the LEDs on, Follow Screen (the
//             owner's answer 3, OQ-RGBFOLLOW: on by default). Only on a device with RGB LEDs
//             (ro.thimsy.device.leds, Cap::Leds's rule): without them the gate is closed whatever
//             the keys say, and nothing is sampled. The screen is off while
//             sys.thimsy.power.state is "sleeping"; its level is persist.gammaos.nano.brightness / 255
//             (unset: 128).
//   host      As Linux, into a key the scenarios read back.
//
// Called on the render thread once per home frame; none of these blocks (key reads and one key
// write).
#pragma once

#include <string>

#include "NanoRgbFollow.h"

namespace nanoseam {
namespace rgbfollow {

// Linux's and the host's keys (thimsy-session's, linux/docs/session.md).
constexpr const char* kFollowKey = "sys.thimsy.leds.follow";        // the colour the Leds module shows
constexpr const char* kPowerStateKey = "sys.thimsy.power.state";    // "sleeping" while the screen is off
constexpr const char* kScreenLevelKey = "persist.gammaos.nano.brightness";  // Nano's level, 1-255

// What the gate's keys (persist.gammaos.rgb.enable and .effect) mean when unset.
nanorgbfollow::GateDefaults gateDefaults();

// The screen is on (lit and not asleep).
bool screenOn();

// The panel's level, 0..1, for Scale with Brightness; below 0 when it is not known.
float screenLevel();

// The sampler ramps between two samples (true), or its reader does (false).
bool rampHere();

// Sends the colour, "#RRGGBB". Only called when it changes.
void publish(const std::string& hex);

}  // namespace rgbfollow
}  // namespace nanoseam
