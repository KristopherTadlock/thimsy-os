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

// The platform parts of custom global shaders (SHADER-CUSTOM; docs/linux/DECISIONS.md CU-W40-D6-3):
// the spawner the shared launch policy (nano/shade/ShadeCompile.h) runs thimsy-shaderc through, where
// this build keeps its cache and files, and the folders the preset browser starts from. When to
// compile, the cache lookup, the published keys and what Nano shows are shared code:
// ShadeCompile.h's ShadeDriver, run by NanoShadeCompile.cpp, and NanoMenuPS3Menu.cpp's rows.
//
//   firmware  As before the seam: Nano launches no compile. SurfaceFlinger reads the preset itself
//             (it holds DAC_READ_SEARCH) until the init service of slang design phase SA1, so io() is
//             null and no driver runs. The browser's roots are the three it always had: GammaShader,
//             RetroArch's app-private shaders folder (the canonical /data/data path, so
//             SurfaceFlinger never chases /data/user/0) and RetroArch's internal-storage config.
//   linux     thimsy-session's ShaderCompile module runs shaderc (CU-W40-D6-2): Nano writes the job
//             file and asks `shaderc`, then reads the end from sys.thimsy.shaderc.result, matched by
//             the job's id. One Nano process drives compiles at a time (the home, or `nano --overlay`
//             while a game runs; both can be up for a moment): claim() holds a lock in the session's
//             run folder until the process exits. The roots: GammaShader, RetroArch's own shader
//             folder /usr/share/retroarch/shaders (CU-RA-PATCH-5) and RetroArch's config folder (the
//             launcher's, /storage/.config/retroarch/config).
//   host      Linux's files and keys in the headless jail, with no compiler: a cached bundle a
//             scenario puts in place is reused and published; a preset with none ends "could not
//             start the shader compiler". Linux's roots.
//
// io() and config() are called from the driver's thread (NanoShadeCompile.cpp), rootPath() from the
// render thread. None blocks beyond a stat, a small file and a property.
#pragma once

#include <string>

#include "shade/ShadeCompile.h"

namespace nanoseam {
namespace shadercompile {

// The spawner and the files, or nullptr where Nano launches no compile (firmware). One per process;
// the driver's thread is its only user.
thimsy::shade::ShadeIo* io();

// Where things are on this build: the binary, the cache, GammaShader, the status file, the built-in
// bundles, the RAM. The shared code adds the roots (the browser's, canonical) before the first tick.
thimsy::shade::ShadeConfig config();

// Whether this process may drive compiles now: one Nano process at a time does. Once true it stays
// true until the process exits; until then each call tries again.
bool claim();

// The preset browser's roots, in the order the roots list shows them.
enum class Root {
    GammaShader,        // "Global Shaders"
    RetroArchShaders,   // "RetroArch Shaders": the browser opens here, at the type's subfolder
    RetroArchPresets,   // "RetroArch Presets": RetroArch's config folder (a moved RetroArch Folder's wins)
};

// The root's folder on this build ("" when it has none).
std::string rootPath(Root root);

}  // namespace shadercompile
}  // namespace nanoseam
