// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// What each uniform and sampler of a pass means: slang's semantics and RetroArch's legacy .glsl
// names, mapped to the bind kinds of the bundle (docs/linux/slang-global-shaders.md 4.5.2, 5.3), and
// the type each semantic must have (RetroArch's validate_type_for_semantic, slang_reflection.cpp).
// Pure: the backend hands it names and types it reflected, and the tests hand it names directly.
#ifndef THIMSY_SHADERC_SEMANTICS_H
#define THIMSY_SHADERC_SEMANTICS_H

#include <map>
#include <set>
#include <string>
#include <vector>

#include "shade/ShadeBundle.h"

namespace thimsy {
namespace shaderc {

// A reflected type, without SPIRV-Cross's types.
struct UniType {
    enum Base { Float, Int, UInt, Bool, Other } base = Other;
    unsigned vecsize = 1;  // components per column
    unsigned columns = 1;  // 4 for a mat4
    bool array = false;
};

struct SemanticContext {
    int pass = 0;                        // the pass being compiled
    int passCount = 1;
    std::map<std::string, int> aliases;  // alias -> pass index
    std::vector<std::string> luts;       // the preset's texture ids, in order (User# counts them)
    std::set<std::string> params;        // every #pragma parameter id of the preset
};

struct Semantic {
    sb_bind_kind kind = SB_BIND_UNSET;
    int index = -1;
    std::string ref;
    bool vec2 = false;
};

// The deepest OriginalHistory a bundle may read (4.6).
const int kMaxHistory = SB_MAX_HISTORY;

// A slang name: a UBO or push-constant member (sampler false) or a sampler2D (sampler true).
// False when it maps to nothing (the caller's compile_fail, "unknown uniform"). Throws compile_fail
// for a read of a later pass's output (PassOutput# or an alias at or after this pass) and for
// PassFeedback# of a pass that does not exist; parse_fail for OriginalHistory deeper than 32.
bool classifySlang(const std::string& name, bool sampler, const SemanticContext& ctx, Semantic* out);

// "" when a member's type suits its semantic, else why not.
std::string checkSemanticType(const Semantic& s, const UniType& t);

// A legacy .glsl uniform name. False when RetroArch's GLSL path does not know it: the runner then
// leaves it unset (4.6).
bool classifyLegacy(const std::string& name, const SemanticContext& ctx, Semantic* out);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_SEMANTICS_H
