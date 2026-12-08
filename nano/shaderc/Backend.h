// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// From a pass's text to its GLSL ES variants and its bind lines (docs/linux/slang-global-shaders.md
// 4.5, 4.7, 5.3). A .slang pass goes through glslang (SPIR-V) and SPIRV-Cross (reflection, the
// slang rules, GLSL ES 3.00 with the 3.10 retry, and 1.00 where reflection allows it): BackendSlang.cpp,
// the only file that includes glslang and SPIRV-Cross. A .glsl pass is RetroArch's legacy GLSL: no
// SPIR-V, its uniforms read from the text (Legacy.cpp).
#ifndef THIMSY_SHADERC_BACKEND_H
#define THIMSY_SHADERC_BACKEND_H

#include <set>
#include <string>
#include <vector>

#include "Diag.h"
#include "Preprocess.h"
#include "Semantics.h"
#include "shade/ShadeBundle.h"

namespace thimsy {
namespace shaderc {

struct PassJob {
    int index = 0;
    const PassText* text = nullptr;
    SemanticContext ctx;
    sb_format format = SB_FMT_RGBA8;  // the pass's target, after the preset's flags (4.5.3)
    bool last = false;
};

struct PassBuild {
    unsigned variants = 0;             // SB_VARIANT_ES100 / ES300 / ES310
    std::string es100, es300, es310;   // the bundle's pass<i>.<variant>.glsl, both stages
    std::vector<sb_bind> binds;
    int historyDepth = 0;              // the highest OriginalHistory read
    std::set<int> feedbackRead;        // passes whose PassFeedback this pass reads
    bool fragCoord = false;            // the fragment stage reads gl_FragCoord
    bool es100Possible = false;        // reflection found nothing GLSL ES 1.00 lacks (4.5.1 step 2)
};

// Adds one bind line and keeps the history depth and the feedback set (both builds of a pass).
void addBind(PassBuild* b, int pass, const std::string& name, const Semantic& s);

// glslang and SPIRV-Cross. One per process: the constructor initialises glslang's process state
// and the destructor finalises it.
class SlangBackend {
public:
    SlangBackend();
    ~SlangBackend();
    SlangBackend(const SlangBackend&) = delete;
    SlangBackend& operator=(const SlangBackend&) = delete;

    // Throws compile_fail (glslang, SPIRV-Cross, the slang rules) or parse_fail (limits).
    PassBuild build(const PassJob& job, Diagnostics& diag);
};

// A .glsl pass (Legacy.cpp). Throws parse_fail; never compiles (the driver does, at load).
PassBuild buildLegacy(const PassJob& job, Diagnostics& diag);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_BACKEND_H
