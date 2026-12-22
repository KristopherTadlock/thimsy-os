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

// The volume and brightness bar over a game (parity-08): who stepped the level, for the parked
// overlay's bar (NanoMenuRender.cpp's hudParkedTick).
//
//   firmware  PhoneWindowManager draws its own NanoVolume window over apps (and the brightness
//             window for the chord), so there is never a step for Nano: present() is false and
//             take() always false. Where Nano is in front it steps and draws its own slider, as
//             before.
//   linux     thimsy-session steps the volume and the brightness over a game and writes
//             sys.thimsy.hud.volume (0-100) and sys.thimsy.hud.brightness (1-255, Nano's scale)
//             at each step, then the kind's step count (sys.thimsy.hud.*.n), which moves even
//             when a step at a limit rewrites the same level (linux/docs/session.md). take()
//             reports each step once (platform/linux/HudKeys.h holds the rule).
//   host      As Linux, from the same keys, which the headless scenarios write.
//
// Render thread only; nothing blocks (four key reads at most).
#pragma once

namespace nanoseam {
namespace hud {

// Linux's and the host's keys (thimsy-session's, linux/docs/session.md).
constexpr const char* kVolumeKey = "sys.thimsy.hud.volume";          // 0-100
constexpr const char* kBrightnessKey = "sys.thimsy.hud.brightness";  // 1-255, Nano's scale
// Each kind's step count, written just after its level at every step.
constexpr const char* kVolumeStepKey = "sys.thimsy.hud.volume.n";
constexpr const char* kBrightnessStepKey = "sys.thimsy.hud.brightness.n";

struct Step {
    enum class Kind { Volume, Brightness };
    Kind kind = Kind::Volume;
    int value = 0;   // volume 0-100, brightness 1-255
};

// This platform steps the level outside Nano and wants Nano's bar over a game (Linux and the
// host; never the firmware). The parked loop waits on the global serial only where this is true.
bool present();

// One step since the last call: volume before brightness when both stepped, the other on the
// next call. The first call only records the keys' values, so a level left by an earlier game
// shows no bar. false when nothing stepped.
bool take(Step* out);

}  // namespace hud
}  // namespace nanoseam
