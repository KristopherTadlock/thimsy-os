// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// One preset to one bundle (docs/linux/slang-global-shaders.md 4): the front end, the user-facing
// files written first (.shader_param_meta and .shader_target, 4.9), the cache key, each pass's
// variants and binds, the LUTs, the format-2 manifest written with ShadeBundle.h's writer and read
// back with its parser, the atomic publish, the index and the eviction. Every failure ends in an
// outcome with parse_fail or compile_fail and its messages; nothing is thrown out of it.
#ifndef THIMSY_SHADERC_COMPILER_H
#define THIMSY_SHADERC_COMPILER_H

#include <cstddef>
#include <string>
#include <vector>

#include "Backend.h"
#include "Preset.h"
#include "SourceFs.h"

namespace thimsy {
namespace shaderc {

struct CompileOptions {
    std::string preset;                // the preset's path as configured (persist.gammaos.shader.custom.preset)
    std::string cache;                 // the cache folder
    std::string meta;                  // GammaShader/.shader_param_meta; .shader_target goes beside it; "" for none
    std::vector<std::string> roots;    // the allowed roots (4.3); the preset's folder is added
    std::string builtinDir;            // where thimsy_builtin is accepted (11.1)
    WildcardEnv env;
    bool sksl = false;                 // 4.8: not built until a device needs it (SA2)
    bool spirv = false;
    bool dryRun = false;               // compile everything, write nothing (the corpus test, 12.2)
    size_t maxBundleBytes = SB_MAX_BUNDLE_BYTES;  // 4.10's output limit
};

struct CompileOutcome {
    gs_status status = GS_STATUS_COMPILE_FAIL;  // GS_STATUS_OK, _PARSE_FAIL or _COMPILE_FAIL
    std::vector<std::string> messages;          // "<file>:<line>: why"; warnings start "warning: "
    std::string key;                            // the cache key, when it got that far
    gs_target_resolved target = {GS_TARGET_SURFACE, GS_ORIGIN_DEFAULT};
    int passCount = 0;
    bool everyPassEs100 = false;                // the coverage figure of 4.7 (12.2)
    bool reused = false;                        // the key was already published: only deps were rewritten
};

CompileOutcome compilePreset(const SourceFs& fs, SlangBackend& slang, const CompileOptions& o);

// The status file (4.11): the first line ok, parse_fail or compile_fail, then up to 4 KB of the
// messages, cut at a line.
std::string statusFileText(const CompileOutcome& out);

// The compiler line of the manifest, also the flags part of the cache key.
std::string compilerLine();

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_COMPILER_H
