// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Reading a RetroArch preset (.slangp or .glslp): RetroArch's config syntax, the #reference files,
// the $...$ wildcards, the per-pass keys and the textures (docs/linux/slang-global-shaders.md 2,
// 2.1, 3.3). It follows RetroArch 1.22.2's video_shader_parse.c: the passes, their options and the
// texture list come from the root preset (the end of the chain of first #reference lines, the only
// file that may set shaders); parameter values, texture paths and options, and Thimsy's own
// thimsy_target and thimsy_builtin keys come from all referenced files merged in post-order, so a
// file wins over those it references, a later #reference over an earlier one, and the file the user
// picked over all. A #reference after a file's first brings only such values: it may name any file
// (often a .params), and one that is not there is left out with a warning.
#ifndef THIMSY_SHADERC_PRESET_H
#define THIMSY_SHADERC_PRESET_H

#include <map>
#include <string>
#include <vector>

#include "Diag.h"
#include "shade/ShadeBundle.h"
#include "SourceFs.h"

namespace thimsy {
namespace shaderc {

enum class SourceKind { Slang, Glsl };

// The values the wildcards take in v1 (2.1). Content wildcards ($CORE$, $GAME$, $CONTENT-DIR$,
// $CORE-ASPECT-ORIENT$) are left as they are, so RetroArch's fallback to the plain path applies.
struct WildcardEnv {
    int panelWidth = 0;   // --panel; 0 when not given (landscape assumed)
    int panelHeight = 0;
};

// One key of a config file, with where it was set (for messages, and for relative paths).
struct ConfValue {
    std::string value;
    std::string file;  // canonical
    int line = 0;
};

struct PresetPass {
    std::string path;   // canonical .slang or .glsl
    std::string shown;  // relative to the preset's folder, for messages
    std::string alias;  // aliasN, "" when unset
    sb_filter filter = SB_FILTER_UNSPEC;
    sb_wrap wrap = SB_WRAP_BORDER;
    bool mipmap = false;
    int frameCountMod = 0;
    bool srgb = false, fp = false, rgb10 = false;
    bool scaleGiven = false;
    sb_scale_type typeX = SB_SCALE_SOURCE, typeY = SB_SCALE_SOURCE;
    float scaleX = 1.0f, scaleY = 1.0f;
};

struct PresetLut {
    std::string id;
    std::string path;   // canonical image
    std::string shown;
    bool linear = true;  // RetroArch's glcore: an unset <id>_linear is not nearest
    bool mipmap = false;
    sb_wrap wrap = SB_WRAP_BORDER;
};

struct Preset {
    SourceKind kind = SourceKind::Slang;
    std::string path;      // the file the user picked, canonical
    std::string dir;       // its folder: messages' paths are relative to it (4.11)
    std::string rootPath;  // the end of the chain of first #reference lines
    std::vector<PresetPass> passes;
    std::vector<PresetLut> luts;
    // Every key of the files read, later ones over earlier ones (the root first, the picked file last).
    std::map<std::string, ConfValue> merged;
    gs_target_choice keyTarget = GS_TARGET_PRESET;  // thimsy_target, GS_TARGET_PRESET when unset
    std::string keyTargetWhere;                     // "<file>:<line>"
    std::string builtin;                            // thimsy_builtin, "" when unset
    int feedbackPass = -1;                          // feedback_pass: read, recorded, not used (2.1)
};

// Reads the preset at `path` (already canonical and inside the roots). Throws parse_fail.
Preset readPreset(Reader& reader, const std::string& path, const WildcardEnv& env, Diagnostics& diag);

// RetroArch's config syntax, one file: "key = value" lines, a value in quotes or up to the first
// space, '#' comment lines, and the #reference lines. Exposed for the tests.
struct ConfReference {
    std::string path;  // as written
    int line = 0;
};
struct ConfFile {
    std::map<std::string, ConfValue> keys;
    std::vector<ConfReference> references;  // in the file's order
};
ConfFile parseConf(const std::string& text, const std::string& file, const std::string& shown, Diagnostics& diag);

// A path with $...$ wildcards replaced as 2.1 says; the result when it exists (relative to
// fromDir), else the path as written.
std::string applyWildcards(const Reader& reader, const std::string& fromDir, const std::string& path,
                           const std::string& presetPath, const WildcardEnv& env);

// RetroArch's config_get_bool: true and 1, false and 0. Returns false for anything else.
bool parseConfBool(const std::string& v, bool* out);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_PRESET_H
