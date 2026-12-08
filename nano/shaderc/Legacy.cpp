// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// A .glsl pass, RetroArch's legacy GLSL (docs/linux/slang-global-shaders.md 2, 4.5.2, 4.6, 4.7): no
// SPIR-V. Both stages stay in one file behind VERTEX and FRAGMENT, as the source has them; the
// version is the one the source asks for (100, or 300 es for 130 and up, as RetroArch's GLES path
// maps them); the uniforms are read from the declarations and mapped to the same bind kinds as
// slang, with an unknown one left unset (as RetroArch's legacy path leaves it). Also addBind, which
// both builds of a pass use.
#include "Backend.h"

#include <cstdio>
#include <cstring>
#include <set>

namespace thimsy {
namespace shaderc {

void addBind(PassBuild* b, int pass, const std::string& name, const Semantic& s) {
    sb_bind bind;
    memset(&bind, 0, sizeof(bind));
    bind.pass = pass;
    snprintf(bind.name, sizeof(bind.name), "%s", name.c_str());
    bind.kind = s.kind;
    bind.index = s.index;
    snprintf(bind.ref, sizeof(bind.ref), "%s", s.ref.c_str());
    bind.vec2 = s.vec2 ? 1 : 0;
    for (const sb_bind& o : b->binds)
        if (o.pass == bind.pass && strcmp(o.name, bind.name) == 0) return;  // one line per name
    b->binds.push_back(bind);
    if ((s.kind == SB_BIND_HISTORY || s.kind == SB_BIND_HISTORY_SIZE) && s.index > b->historyDepth) b->historyDepth = s.index;
    if (s.kind == SB_BIND_PASS_FEEDBACK || s.kind == SB_BIND_PASS_FEEDBACK_SIZE) b->feedbackRead.insert(s.index);
}

namespace {

bool isWordChar(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

// The code with comments removed and preprocessor lines dropped, so declarations can be read as
// tokens. Conditionals are not evaluated: both sides of #ifdef PARAMETER_UNIFORM are read, as the
// uniform side is the one compiled.
std::string codeOnly(const PassText& t) {
    std::string out;
    bool block = false;
    for (const SourceLine& l : t.lines) {
        const std::string& s = l.text;
        size_t i = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
        if (!block && i < s.size() && s[i] == '#') {
            out += "\n";
            continue;
        }
        for (size_t k = 0; k < s.size(); k++) {
            if (block) {
                if (s[k] == '*' && k + 1 < s.size() && s[k + 1] == '/') {
                    block = false;
                    k++;
                }
                continue;
            }
            if (s[k] == '/' && k + 1 < s.size() && s[k + 1] == '/') break;
            if (s[k] == '/' && k + 1 < s.size() && s[k + 1] == '*') {
                block = true;
                k++;
                continue;
            }
            out += s[k];
        }
        out += "\n";
    }
    return out;
}

std::vector<std::string> tokens(const std::string& code) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < code.size()) {
        const char c = code[i];
        if (isWordChar(c)) {
            const size_t b = i;
            while (i < code.size() && isWordChar(code[i])) i++;
            out.push_back(code.substr(b, i - b));
        } else if (c == ';' || c == ',' || c == '[' || c == ']' || c == '{' || c == '}' || c == '(' || c == ')' || c == '=') {
            out.push_back(std::string(1, c));
            i++;
        } else {
            i++;
        }
    }
    return out;
}

// The names of every "uniform ... name [, name] ;" declaration: the last word before each ',' or
// ';' (array sizes skipped). Precision words and macros such as COMPAT_PRECISION before the type
// do not matter.
std::vector<std::string> uniformNames(const std::vector<std::string>& tok) {
    std::vector<std::string> names;
    std::set<std::string> seen;
    for (size_t i = 0; i < tok.size(); i++) {
        if (tok[i] != "uniform") continue;
        std::string last;
        int depth = 0;
        for (size_t k = i + 1; k < tok.size(); k++) {
            const std::string& w = tok[k];
            if (w == "[") depth++;
            else if (w == "]") depth--;
            else if (w == "{" || w == "(" || w == "=") break;  // a block or an initialiser: not RetroArch's form
            else if (depth == 0 && (w == "," || w == ";")) {
                if (!last.empty() && seen.insert(last).second) names.push_back(last);
                last.clear();
                if (w == ";") break;
            } else if (depth == 0 && isWordChar(w[0])) {
                last = w;
            }
        }
    }
    return names;
}

bool declaresPrecision(const std::vector<std::string>& tok) {
    for (const std::string& w : tok)
        if (w == "precision") return true;
    return false;
}

}  // namespace

PassBuild buildLegacy(const PassJob& job, Diagnostics& diag) {
    const PassText& t = *job.text;
    const std::string label = "pass " + std::to_string(job.index) + " (" + (t.shown.empty() ? std::string() : t.shown[0]) + ")";
    PassBuild out;
    const std::vector<std::string> tok = tokens(codeOnly(t));

    for (const std::string& name : uniformNames(tok)) {
        Semantic s;
        if (!classifyLegacy(name, job.ctx, &s)) {
            diag.warn(label + ": uniform " + name + " is not one RetroArch's GLSL sets; left unset");
            s = Semantic();
            s.kind = SB_BIND_UNSET;
        }
        addBind(&out, job.index, name, s);
    }

    // The file: RetroArch's PARAMETER_UNIFORM define (parameters as uniforms), the vertex position
    // under the name the runner binds (RetroArch calls it VertexCoord), a default precision when the
    // source declares none, then the source with its own line numbers.
    std::string text = "#define PARAMETER_UNIFORM\n#define VertexCoord Position\n";
    if (!declaresPrecision(tok))
        text += "#ifdef GL_ES\n#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n"
                "#endif\n#endif\n";
    text += "#line 1 0\n";
    for (const SourceLine& l : t.lines) {
        text += l.text;
        text += "\n";
    }
    const bool es300 = t.glslVersion >= 130;
    if (es300) {
        out.es300 = text;
        out.variants = SB_VARIANT_ES300;
    } else {
        out.es100 = text;
        out.variants = SB_VARIANT_ES100;
        out.es100Possible = true;
    }
    for (const std::string& w : tok)
        if (w == "gl_FragCoord") out.fragCoord = true;
    return out;
}

}  // namespace shaderc
}  // namespace thimsy
