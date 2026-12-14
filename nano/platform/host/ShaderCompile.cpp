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

// The host's custom-shader parts (platform/seams/ShaderCompile.h; CU-W40-D6-3): Linux's files, keys
// and places (platform/linux/ShaderCompileFiles.h) in the headless jail, with no compiler. A cached
// bundle a scenario puts in /storage/.cache/thimsy/shaders is found and published as on a device; a
// preset with none ends at once as "could not start the shader compiler" (compile_fail). One
// headless Nano runs at a time, so claim() is always true. Linux's roots; RetroArch's config folder
// is the one Linux's launcher names.

#include "platform/seams/ShaderCompile.h"

#include "platform/linux/ShaderCompileFiles.h"

namespace nanoseam {
namespace shadercompile {

namespace {
constexpr const char kBuiltinDir[] = "/usr/share/thimsy/shaders/builtin";
}  // namespace

thimsy::shade::ShadeIo* io() {
    static nanolinux::shadercompile::FileShadeIo files;
    return &files;
}

thimsy::shade::ShadeConfig config() {
    namespace ls = thimsy::shade::linuxsession;
    thimsy::shade::ShadeConfig c;
    c.binary = ls::kBinary;
    c.cacheDir = ls::kCacheDir;
    c.userDir = ls::kUserDir;
    c.statusPath = ls::kStatusFile;
    struct stat st;
    if (stat(kBuiltinDir, &st) == 0 && S_ISDIR(st.st_mode)) c.builtinDir = kBuiltinDir;
    c.ramBytes = 2048ULL << 20;
    return c;
}

bool claim() { return true; }

std::string rootPath(Root root) {
    switch (root) {
        case Root::GammaShader: return "/data/media/0/GammaShader";
        case Root::RetroArchShaders: return "/usr/share/retroarch/shaders";
        case Root::RetroArchPresets: return "/storage/.config/retroarch/config";
    }
    return std::string();
}

}  // namespace shadercompile
}  // namespace nanoseam
