// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The text pass over one pass's source (docs/linux/slang-global-shaders.md 3, 4.3, 4.4): includes
// put in place with numeric #line directives, every pragma handled, the stages split. It is what
// RetroArch's glslang_util does, plus #pragma thimsy_target. Pure over the Reader, so test 12.1
// feeds it in-memory files.
#ifndef THIMSY_SHADERC_PREPROCESS_H
#define THIMSY_SHADERC_PREPROCESS_H

#include <string>
#include <vector>

#include "Diag.h"
#include "Preset.h"
#include "SourceFs.h"

namespace thimsy {
namespace shaderc {

// A #pragma thimsy_target line (3.1).
struct TargetDecl {
    gs_target_choice value = GS_TARGET_PRESET;
    std::string file;  // shown (relative to the preset's folder)
    int line = 0;
};

// A #pragma parameter line (4.4).
struct ParamDecl {
    std::string id;
    std::string desc;
    float initial = 0.0f, min = 0.0f, max = 0.0f, step = 0.0f;
    std::string file;  // shown
    int line = 0;
};

// One line of the expanded text.
struct SourceLine {
    std::string text;
    int fileId = 0;
    int line = 0;
    bool directive = false;  // a #line this pass wrote; kept in every stage
    enum Stage { Shared, Vertex, Fragment } stage = Shared;
};

struct PassText {
    SourceKind kind = SourceKind::Slang;
    std::vector<std::string> files;  // file id -> canonical path; 0 is the pass's own file
    std::vector<std::string> shown;  // file id -> the path messages use
    std::vector<SourceLine> lines;   // pragmas already blanked
    std::string name;                // #pragma name, "" when none
    std::string format;              // #pragma format as written, "" when none
    bool hasVertex = false;          // .slang: a #pragma stage vertex was read
    bool hasFragment = false;        // .slang: a #pragma stage fragment was read
    std::vector<TargetDecl> targets;
    std::vector<ParamDecl> params;
    int glslVersion = 0;             // .glsl: the #version it asks for, 0 when none
    std::string glslProfile;         // .glsl: "es", "core" or "" after the number
};

// Runs the text pass on the canonical pass file `path`. Throws parse_fail.
PassText preprocess(Reader& reader, const std::string& path, const std::string& presetDir, SourceKind kind);

// A .slang pass's text for one stage, ready for glslang: #version first, then the extension and
// the defines RetroArch 1.22.2 adds, then the lines of that stage (other stages' lines blank, so
// the #line numbering holds). Throws parse_fail when the source has no such stage.
std::string slangStageText(const PassText& t, SourceLine::Stage stage);

// The checks of 3.1 on one line. Returns 0 when the line is not #pragma thimsy_target, 1 when it is
// and *value is set, -1 when it is but does not match the grammar.
int matchTargetPragma(const std::string& line, gs_target_choice* value);

// Turns glslang's "ERROR: <id>:<line>: msg" into "<file>:<line>: msg" with the pass's file names.
std::string mapCompilerLog(const PassText& t, const std::string& log);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_PREPROCESS_H
