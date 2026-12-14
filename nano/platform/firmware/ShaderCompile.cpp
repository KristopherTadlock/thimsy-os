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

// The firmware's custom-shader parts (platform/seams/ShaderCompile.h): Android as before the seam.
// SurfaceFlinger reads a custom preset in place and compiles it itself, so Nano launches nothing
// (no spawner, no driver), and the preset browser's roots are NanoMenuPS3Menu.cpp's former
// kShaderRoots, verbatim.

#include "platform/seams/ShaderCompile.h"

namespace nanoseam {
namespace shadercompile {

thimsy::shade::ShadeIo* io() { return nullptr; }

thimsy::shade::ShadeConfig config() { return thimsy::shade::ShadeConfig(); }

bool claim() { return false; }

std::string rootPath(Root root) {
    switch (root) {
        case Root::GammaShader: return "/data/media/0/GammaShader";
        case Root::RetroArchShaders: return "/data/data/com.retroarch.aarch64/shaders";
        case Root::RetroArchPresets: return "/data/media/0/RetroArch/config";
    }
    return std::string();
}

}  // namespace shadercompile
}  // namespace nanoseam
