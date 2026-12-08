// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Frontend.h"

#include <cstdlib>
#include <map>
#include <set>

namespace thimsy {
namespace shaderc {

namespace {

const char* targetWord(gs_target_choice t) { return gs_target_name(t); }

bool sameParam(const ParamDecl& a, const ParamDecl& b) {
    return a.desc == b.desc && a.initial == b.initial && a.min == b.min && a.max == b.max && a.step == b.step;
}

bool underDir(const std::string& path, const std::string& dir) {
    if (dir.empty()) return false;
    if (dir == "/") return true;
    return path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/';
}

}  // namespace

std::string floatText(float v) {
    char buf[32];
    sb_float_text(v, buf, sizeof(buf));
    return buf;
}

bool formatFromVulkanName(const std::string& name, sb_format* out, bool* unsupported) {
    struct Row {
        const char* vk;
        sb_format fmt;
    };
    static const Row kRows[] = {
        {"R8_UNORM", SB_FMT_R8},
        {"R8_UINT", SB_FMT_R8UI},
        {"R8_SINT", SB_FMT_R8I},
        {"R8G8_UNORM", SB_FMT_RG8},
        {"R8G8_UINT", SB_FMT_RG8UI},
        {"R8G8_SINT", SB_FMT_RG8I},
        {"R8G8B8A8_UNORM", SB_FMT_RGBA8},
        {"R8G8B8A8_UINT", SB_FMT_RGBA8UI},
        {"R8G8B8A8_SINT", SB_FMT_RGBA8I},
        {"R8G8B8A8_SRGB", SB_FMT_SRGB8},
        {"A2B10G10R10_UNORM_PACK32", SB_FMT_RGB10A2},
        {"R16_UINT", SB_FMT_R16UI},
        {"R16_SINT", SB_FMT_R16I},
        {"R16_SFLOAT", SB_FMT_R16F},
        {"R16G16_UINT", SB_FMT_RG16UI},
        {"R16G16_SINT", SB_FMT_RG16I},
        {"R16G16_SFLOAT", SB_FMT_RG16F},
        {"R16G16B16A16_UINT", SB_FMT_RGBA16UI},
        {"R16G16B16A16_SINT", SB_FMT_RGBA16I},
        {"R16G16B16A16_SFLOAT", SB_FMT_RGBA16F},
        {"R32_UINT", SB_FMT_R32UI},
        {"R32_SINT", SB_FMT_R32I},
        {"R32_SFLOAT", SB_FMT_R32F},
        {"R32G32_UINT", SB_FMT_RG32UI},
        {"R32G32_SINT", SB_FMT_RG32I},
        {"R32G32_SFLOAT", SB_FMT_RG32F},
        {"R32G32B32A32_UINT", SB_FMT_RGBA32UI},
        {"R32G32B32A32_SINT", SB_FMT_RGBA32I},
        {"R32G32B32A32_SFLOAT", SB_FMT_RGBA32F},
    };
    *unsupported = false;
    for (const Row& r : kRows) {
        if (name == r.vk) {
            *out = r.fmt;
            return true;
        }
    }
    // RetroArch knows it; GLES has no renderable RGB10_A2UI target in this design's list (4.5.3).
    if (name == "A2B10G10R10_UINT_PACK32") {
        *unsupported = true;
        return true;
    }
    return false;
}

std::string paramMetaText(const std::vector<ParamDecl>& params) {
    std::string out;
    for (const ParamDecl& p : params) {
        std::string desc = p.desc;
        for (char& c : desc)
            if (c == '|' || c == '\n' || c == '\r') c = ' ';
        out += p.id + "|" + desc + "|" + floatText(p.initial) + "|" + floatText(p.min) + "|" + floatText(p.max) + "|" +
               floatText(p.step) + "\n";
    }
    return out;
}

SemanticContext semanticContext(const FrontResult& f, int pass) {
    SemanticContext ctx;
    ctx.pass = pass;
    ctx.passCount = static_cast<int>(f.passes.size());
    for (size_t i = 0; i < f.aliases.size(); i++)
        if (!f.aliases[i].empty()) ctx.aliases[f.aliases[i]] = static_cast<int>(i);
    for (const PresetLut& l : f.preset.luts) ctx.luts.push_back(l.id);
    for (const ParamDecl& p : f.params) ctx.params.insert(p.id);
    return ctx;
}

FrontResult runFrontend(Reader& reader, const std::string& presetPath, const FrontOptions& opt, Diagnostics& diag) {
    FrontResult f;
    reader.allowDir(dirName(presetPath));  // the preset's own folder is always allowed (4.3)
    f.preset = readPreset(reader, presetPath, opt.env, diag);
    const Preset& p = f.preset;

    for (const PresetPass& pp : p.passes) f.passes.push_back(preprocess(reader, pp.path, p.dir, p.kind));

    // Aliases: the preset's aliasN wins over the pass's #pragma name (4.4).
    std::set<std::string> aliases;
    for (size_t i = 0; i < p.passes.size(); i++) {
        const std::string a = p.passes[i].alias.empty() ? f.passes[i].name : p.passes[i].alias;
        if (!a.empty() && !aliases.insert(a).second) parseFail("alias " + a + " names two passes");
        f.aliases.push_back(a);
    }

    // Target formats: the preset's flags where they apply, else #pragma format (4.5.3). Float before
    // sRGB, as RetroArch's GL core orders them *(unverified for a pass that sets both)*.
    for (size_t i = 0; i < p.passes.size(); i++) {
        const PresetPass& pp = p.passes[i];
        sb_format fmt = SB_FMT_RGBA8;
        if (pp.fp) fmt = SB_FMT_RGBA16F;
        else if (pp.srgb) fmt = SB_FMT_SRGB8;
        else if (pp.rgb10) fmt = SB_FMT_RGB10A2;
        else if (!f.passes[i].format.empty()) {
            bool unsupported = false;
            if (!formatFromVulkanName(f.passes[i].format, &fmt, &unsupported))
                parseFail(f.passes[i].shown[0] + ": #pragma format: unknown format " + f.passes[i].format);
            if (unsupported) compileFail(f.passes[i].shown[0] + ": #pragma format " + f.passes[i].format + " is not supported");
        }
        f.formats.push_back(fmt);
    }

    // Parameters: the first pass that declares one owns it; a repeat must be identical (4.4). The
    // preset's value, when it sets one, is the preset's own value (5.2).
    std::map<std::string, size_t> byId;
    for (const PassText& t : f.passes) {
        for (const ParamDecl& d : t.params) {
            auto it = byId.find(d.id);
            if (it != byId.end()) {
                const ParamDecl& first = f.params[it->second];
                if (!sameParam(first, d))
                    parseFail(d.file + ":" + std::to_string(d.line) + ": parameter " + d.id + " is declared differently at " +
                              first.file + ":" + std::to_string(first.line));
                continue;
            }
            if (d.min > d.max)
                parseFail(d.file + ":" + std::to_string(d.line) + ": parameter " + d.id + ": the minimum is above the maximum");
            if (static_cast<int>(f.params.size()) >= SB_MAX_PARAMS) parseFail(d.file + ": more than 1024 parameters");
            byId[d.id] = f.params.size();
            f.params.push_back(d);
        }
    }
    for (ParamDecl& d : f.params) {
        if (d.step < 0.0f) {
            diag.warn(d.file + ":" + std::to_string(d.line) + ": parameter " + d.id + ": a negative step, 0 used");
            d.step = 0.0f;
        }
        auto it = p.merged.find(d.id);
        if (it != p.merged.end()) {
            char* end = nullptr;
            const float v = strtof(it->second.value.c_str(), &end);
            if (end == it->second.value.c_str() || *end != '\0' || !gs_finite(v))
                diag.warn(relativeTo(it->second.file, p.dir) + ":" + std::to_string(it->second.line) + ": " + d.id +
                          " is not a number, ignored");
            else
                d.initial = v;
        }
        if (d.initial < d.min || d.initial > d.max) {
            diag.warn(d.file + ":" + std::to_string(d.line) + ": parameter " + d.id + ": its value " + floatText(d.initial) +
                      " is outside its range, clamped");
            d.initial = gs_clampf(d.initial, d.min, d.max);
        }
    }

    // The preset's own target, orders 2 to 4 of 3.6 (3.2 rule 6: one value across the sources).
    const TargetDecl* first = nullptr;
    for (const PassText& t : f.passes) {
        for (const TargetDecl& d : t.targets) {
            if (first == nullptr) {
                first = &d;
                continue;
            }
            if (d.value != first->value)
                parseFail("thimsy_target: " + first->file + ":" + std::to_string(first->line) + " says " + targetWord(first->value) +
                          ", " + d.file + ":" + std::to_string(d.line) + " says " + targetWord(d.value));
        }
    }
    const gs_target_choice pragma = first ? first->value : GS_TARGET_PRESET;
    if (p.keyTarget != GS_TARGET_PRESET && pragma != GS_TARGET_PRESET && p.keyTarget != pragma)
        diag.warn("thimsy_target: the preset key (" + p.keyTargetWhere + ") says " + targetWord(p.keyTarget) + ", the source (" +
                  first->file + ":" + std::to_string(first->line) + ") says " + targetWord(pragma) + "; the key wins");
    f.target = gs_target_resolve(GS_TARGET_PRESET, p.keyTarget, pragma);

    // thimsy_builtin: only the image's built-in presets may claim a built-in's parameters (11.1).
    if (!p.builtin.empty()) {
        const std::string dir = opt.builtinDir.empty() ? std::string() : reader.fs().canonical(opt.builtinDir);
        if (!underDir(presetPath, dir)) parseFail(baseName(presetPath) + ": thimsy_builtin is only for the image's built-in presets");
        const gs_type t = gs_type_parse(p.builtin.c_str());
        if (t == GS_TYPE_UNKNOWN || gs_type_is_custom(t) || p.builtin != gs_type_name(t))
            parseFail(baseName(presetPath) + ": thimsy_builtin: not a built-in type: " + p.builtin);
        f.builtin = t;
    }
    return f;
}

}  // namespace shaderc
}  // namespace thimsy
