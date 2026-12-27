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

// Which chip maker's display rules hold here, from Android's ro.board.platform and ro.hardware (init has
// both before it starts a service, long before the saved settings load). One place for the names, as
// main.cpp (the early DRM master), NanoMenu.cpp (the home through SurfaceFlinger) and NanoVideo.cpp (the
// decoder's output path) must agree. On Linux both properties are empty, so every answer is no.

#pragma once

#include <string.h>

#include <initializer_list>

namespace android {
namespace nanosoc {

// Unisoc (Spreadtrum): its HWComposer never asks for DRM master, so Nano must not take it, and its video
// buffers cannot be shown as external textures.
inline bool isUnisoc(const char* platform) {
    for (const char* name : {"ums", "sc98", "sc99", "sharkl"})
        if (strstr(platform, name) != nullptr) return true;
    return false;
}

// Qualcomm: taking DRM master before Nano knows it owns the screen upsets the backlight. The platform is
// a code name that is new with each chip, so the hardware name decides (Qualcomm's boot loaders pass
// "qcom" for all of them); the known code names stay for a device whose maker changed that.
inline bool isQualcomm(const char* platform, const char* hardware) {
    if (strcmp(hardware, "qcom") == 0) return true;
    if (strncmp(platform, "sm", 2) == 0) return true;
    for (const char* name : {"bengal", "msm", "sdm", "lahaina", "taro", "kalama", "kona", "parrot"})
        if (strstr(platform, name) != nullptr) return true;
    return false;
}

}  // namespace nanosoc
}  // namespace android
