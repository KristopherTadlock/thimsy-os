// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Everything thimsy-shaderc decides before it compiles: the preset, each pass's text, the
// parameters with the preset's own values, the preset's own target (3.6 orders 2 to 4, through
// gs_target_resolve), each pass's target format and the names its semantics resolve against.
// Pure over the Reader: the tests of 12.1 and 12.6 run it on in-memory files. What it returns is
// also what shaderc writes first, before any compile: .shader_param_meta and .shader_target (4.9).
#ifndef THIMSY_SHADERC_FRONTEND_H
#define THIMSY_SHADERC_FRONTEND_H

#include <string>
#include <vector>

#include "Backend.h"
#include "Diag.h"
#include "Preprocess.h"
#include "Preset.h"
#include "SourceFs.h"

namespace thimsy {
namespace shaderc {

struct FrontOptions {
    WildcardEnv env;
    std::string builtinDir;  // thimsy_builtin is accepted only for presets under it (11.1)
};

struct FrontResult {
    Preset preset;
    std::vector<PassText> passes;
    std::vector<sb_format> formats;     // each pass's target format (4.5.3)
    std::vector<std::string> aliases;   // each pass's alias, "" when none (the preset's, else #pragma name)
    std::vector<ParamDecl> params;      // in order; initial is the preset's own value (5.2, 9.1)
    gs_target_resolved target = {GS_TARGET_SURFACE, GS_ORIGIN_DEFAULT};  // the preset's own target
    gs_type builtin = GS_TYPE_OFF;
};

// Reads and checks the preset at `presetPath` (canonical). Throws parse_fail.
FrontResult runFrontend(Reader& reader, const std::string& presetPath, const FrontOptions& opt, Diagnostics& diag);

// The semantic context of pass i: its index, the aliases, the textures and the parameter ids.
SemanticContext semanticContext(const FrontResult& f, int pass);

// RetroArch's #pragma format names (glslang_util.cpp's glslang_format_from_string) to the bundle's
// formats. False for an unknown name; *unsupported is set for a format GLES cannot render to here.
bool formatFromVulkanName(const std::string& name, sb_format* out, bool* unsupported);

// The .shader_param_meta text (9.1): id|desc|initial|min|max|step per parameter, '|' and line
// breaks in a description turned into spaces.
std::string paramMetaText(const std::vector<ParamDecl>& params);

// A float as short text that reads back to the same value.
std::string floatText(float v);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_FRONTEND_H
