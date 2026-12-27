// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Helpers for thimsy-shaderc's front-end tests: presets and passes in memory (MemoryFs), run
// through the real front end, with the outcome captured.
#ifndef THIMSY_SHADERC_TEST_UTIL_H
#define THIMSY_SHADERC_TEST_UTIL_H

#include <map>
#include <set>
#include <string>
#include <vector>

#include "shaderc/Diag.h"
#include "shaderc/Frontend.h"
#include "shaderc/SourceFs.h"

namespace shadercTest {

using Files = std::map<std::string, std::string>;

// The shader folder every test uses as its one allowed root.
const char* const kRoot = "/sh";

// A small valid .slang pass. `shared` goes before the first #pragma stage, `vertex` and `fragment`
// into those stages.
inline std::string slangPass(const std::string& shared = "", const std::string& vertex = "",
                             const std::string& fragment = "") {
    return "#version 450\n"
           "layout(push_constant) uniform Push { vec4 SourceSize; vec4 OutputSize; } params;\n"
           "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n" +
           shared +
           "#pragma stage vertex\n"
           "layout(location = 0) in vec4 Position;\n"
           "layout(location = 1) in vec2 TexCoord;\n"
           "layout(location = 0) out vec2 vTexCoord;\n" +
           vertex +
           "void main() { gl_Position = global.MVP * Position; vTexCoord = TexCoord; }\n"
           "#pragma stage fragment\n"
           "layout(location = 0) in vec2 vTexCoord;\n"
           "layout(location = 0) out vec4 FragColor;\n"
           "layout(set = 0, binding = 2) uniform sampler2D Source;\n" +
           fragment + "void main() { FragColor = texture(Source, vTexCoord); }\n";
}

// A small legacy .glsl pass.
inline std::string glslPass(const std::string& extra = "") {
    return "#version 130\n" + extra +
           "#if defined(VERTEX)\n"
           "in vec4 VertexCoord;\nin vec4 TexCoord;\nout vec4 TEX0;\nuniform mat4 MVPMatrix;\n"
           "void main() { gl_Position = MVPMatrix * VertexCoord; TEX0 = TexCoord; }\n"
           "#elif defined(FRAGMENT)\n"
           "precision mediump float;\n"
           "in vec4 TEX0;\nout vec4 FragColor;\nuniform sampler2D Texture;\nuniform vec2 InputSize;\n"
           "void main() { FragColor = texture(Texture, TEX0.xy); }\n"
           "#endif\n";
}

struct Run {
    bool ok = false;
    thimsy::shaderc::Fail fail = thimsy::shaderc::Fail::Parse;
    std::string error;
    std::vector<std::string> warnings;
    std::set<std::string> missing;  // Reader::missing()
    thimsy::shaderc::FrontResult front;
};

inline Run runFront(const Files& files, const std::string& preset, const std::string& builtinDir = "") {
    thimsy::shaderc::MemoryFs fs;
    for (const auto& kv : files) fs.add(kv.first, kv.second);
    thimsy::shaderc::Reader reader(fs, {kRoot});
    thimsy::shaderc::Diagnostics diag;
    thimsy::shaderc::FrontOptions opt;
    opt.builtinDir = builtinDir;
    Run r;
    try {
        r.front = thimsy::shaderc::runFrontend(reader, fs.canonical(preset), opt, diag);
        r.ok = true;
    } catch (const thimsy::shaderc::ShadercError& e) {
        r.fail = e.kind();
        r.error = e.what();
    }
    r.warnings = diag.warnings;
    r.missing = reader.missing();
    return r;
}

inline bool anyContains(const std::vector<std::string>& v, const std::string& needle) {
    for (const std::string& s : v)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace shadercTest

#endif  // THIMSY_SHADERC_TEST_UTIL_H
