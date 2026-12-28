// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Compiler.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <utility>

#include "Cache.h"
#include "Frontend.h"
#include "Image.h"
#include "Version.h"

namespace thimsy {
namespace shaderc {

namespace {

const size_t kStatusMessageBytes = 4096;

void splitLines(const std::string& text, std::vector<std::string>* out) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string l = text.substr(pos, end - pos);
        pos = end + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty()) out->push_back(l);
    }
}

void copyName(char* dst, size_t cap, const std::string& s, const std::string& what) {
    if (s.size() >= cap) compileFail(what + " is too long: " + s);
    memcpy(dst, s.c_str(), s.size() + 1);
}

// .shader_param_meta, then .shader_target beside it, before anything is compiled (4.9), so the
// Parameters rows and Preset's Choice show while a long compile runs.
void writeUserFiles(const std::string& meta, const FrontResult& f) {
    makeDirs(dirName(meta));
    writeFileAtomic(meta, paramMetaText(f.params));
    char line[64];
    gs_shader_target_format(f.target, line, sizeof(line));
    writeFileAtomic(joinPath(dirName(meta), GS_TARGET_FILE), line);
}

}  // namespace

std::string compilerLine() {
    return std::string("thimsy-shaderc ") + THIMSY_SHADERC_VERSION + " glslang=" + THIMSY_GLSLANG_VERSION +
           " spirv-cross=" + THIMSY_SPIRV_CROSS_VERSION;
}

CompileOutcome compilePreset(const SourceFs& fs, SlangBackend& slang, const CompileOptions& o) {
    CompileOutcome out;
    Diagnostics diag;
    try {
        const std::string preset = fs.canonical(o.preset);
        if (preset.empty()) parseFail(o.preset + ": cannot find the preset");
        Reader reader(fs, o.roots);
        FrontOptions fo;
        fo.env = o.env;
        fo.builtinDir = o.builtinDir;
        const FrontResult f = runFrontend(reader, preset, fo, diag);
        out.target = f.target;
        out.passCount = static_cast<int>(f.passes.size());
        if (!o.dryRun && !o.meta.empty()) writeUserFiles(o.meta, f);
        if (o.sksl || o.spirv) compileFail("--sksl and --spirv are not built yet (slang-global-shaders.md 4.8, phase SA2)");

        // The LUTs are read now, so the key covers their bytes.
        for (const PresetLut& l : f.preset.luts) reader.read(l.path, l.shown);
        const std::string compiler = compilerLine();
        out.key = cacheKey(reader.files(), compiler);
        if (!o.dryRun && cacheHas(o.cache, out.key)) {
            // A rerun whose hash matches only rewrites deps (4.9).
            cacheRewriteDeps(o.cache, out.key, depsText(reader.files(), reader.missing()));
            cacheStamp(o.cache, out.key);
            cacheWriteIndex(o.cache, preset, out.key);
            cacheEvict(o.cache, out.key);
            out.reused = true;
            out.status = GS_STATUS_OK;
        } else {
            const int n = static_cast<int>(f.passes.size());
            std::vector<PassBuild> builds;
            for (int i = 0; i < n; i++) {
                PassJob job;
                job.index = i;
                job.text = &f.passes[static_cast<size_t>(i)];
                job.ctx = semanticContext(f, i);
                job.format = f.formats[static_cast<size_t>(i)];
                job.last = i == n - 1;
                builds.push_back(f.preset.kind == SourceKind::Slang ? slang.build(job, diag) : buildLegacy(job, diag));
            }

            std::vector<DecodedImage> images;
            for (const PresetLut& l : f.preset.luts) {
                DecodedImage img;
                std::string why;
                if (!decodeRgba8(reader.read(l.path, l.shown).data, &img, &why)) parseFail(l.shown + ": " + why);
                images.push_back(std::move(img));
            }

            // The format-2 manifest (5.2).
            size_t bindCount = 0;
            for (const PassBuild& b : builds) bindCount += b.binds.size();
            if (bindCount > SB_MAX_BINDS)
                compileFail("the preset is too big: its passes use " + std::to_string(bindCount) + " shader inputs, at most " +
                            std::to_string(SB_MAX_BINDS) + " can be set");
            std::vector<sb_param> params(std::max<size_t>(1, f.params.size()));
            std::vector<sb_bind> binds(std::max<size_t>(1, bindCount));
            std::unique_ptr<sb_manifest> m(new sb_manifest);
            sb_manifest_init(m.get(), params.data(), static_cast<int>(params.size()), binds.data(), static_cast<int>(binds.size()));
            m->format = 2;
            m->target = f.target.target;
            m->target_from = f.target.origin;
            int needs = 100;
            for (const PassBuild& b : builds) needs = std::max(needs, sb_pass_min_version(b.variants));
            m->needs = static_cast<sb_needs>(needs);
            m->geometry_quad01 = 1;
            m->preamble_bare = 1;
            m->builtin = f.builtin;
            copyName(m->source, sizeof(m->source), preset, "the preset's path");
            copyName(m->compiler, sizeof(m->compiler), compiler, "the compiler line");
            for (int i = 0; i < n; i++) {
                const PresetPass& pp = f.preset.passes[static_cast<size_t>(i)];
                sb_pass& p = m->passes[i];
                snprintf(p.file, sizeof(p.file), "pass%d", i);
                p.scale_given = 1;
                if (pp.scaleGiven) {
                    p.sx.type = pp.typeX;
                    p.sx.factor = pp.scaleX;
                    p.sy.type = pp.typeY;
                    p.sy.factor = pp.scaleY;
                } else {
                    // No scale keys: source:1, and viewport:1 for the last pass (4.5.3).
                    p.sx.type = p.sy.type = i == n - 1 ? SB_SCALE_VIEWPORT : SB_SCALE_SOURCE;
                    p.sx.factor = p.sy.factor = 1.0f;
                }
                p.filter = pp.filter;
                p.wrap = pp.wrap;
                p.mipmap = pp.mipmap ? 1 : 0;
                p.format = f.formats[static_cast<size_t>(i)];
                copyName(p.alias, sizeof(p.alias), f.aliases[static_cast<size_t>(i)], "an alias");
                p.frame_count_mod = pp.frameCountMod;
                p.variants = builds[static_cast<size_t>(i)].variants;
            }
            m->pass_count = n;
            for (size_t i = 0; i < f.params.size(); i++) {
                const ParamDecl& d = f.params[i];
                sb_param& p = params[i];
                copyName(p.uniform, sizeof(p.uniform), d.id, "a parameter id");
                copyName(p.key, sizeof(p.key), "file:" + d.id, "a parameter id");
                p.def = d.initial;
                p.min = d.min;
                p.max = d.max;
                p.step = d.step;
            }
            m->param_count = static_cast<int>(f.params.size());
            std::vector<std::pair<std::string, std::string>> files;
            for (size_t i = 0; i < f.preset.luts.size(); i++) {
                const PresetLut& l = f.preset.luts[i];
                sb_lut& out_l = m->luts[i];
                copyName(out_l.name, sizeof(out_l.name), l.id, "a texture id");
                copyName(out_l.file, sizeof(out_l.file), "lut-" + l.id + ".rgba", "a texture id");
                out_l.width = images[i].width;
                out_l.height = images[i].height;
                out_l.filter_linear = l.linear ? 1 : 0;
                out_l.wrap = l.wrap;
                out_l.mipmap = l.mipmap ? 1 : 0;
                files.push_back(std::make_pair(std::string(out_l.file), std::move(images[i].rgba)));   // up to 64 MB: no second copy
            }
            m->lut_count = static_cast<int>(f.preset.luts.size());
            for (const PassBuild& b : builds) {
                m->history = std::max(m->history, b.historyDepth);
                for (int idx : b.feedbackRead)
                    if (idx >= 0 && idx < n) m->feedback[idx] = 1;
                for (const sb_bind& bind : b.binds) binds[static_cast<size_t>(m->bind_count++)] = bind;
            }
            m->fragcoord_last = builds.back().fragCoord ? 1 : 0;

            std::vector<char> text(sb_manifest_write(m.get(), nullptr, 0) + 1);
            sb_manifest_write(m.get(), text.data(), text.size());
            const std::string manifest(text.data(), text.size() - 1);
            {
                // The writer's text must read back (ShadeBundle.h is both sides of the contract).
                std::vector<sb_param> p2(params.size());
                std::vector<sb_bind> b2(binds.size());
                std::unique_ptr<sb_manifest> check(new sb_manifest);
                sb_manifest_init(check.get(), p2.data(), static_cast<int>(p2.size()), b2.data(), static_cast<int>(b2.size()));
                char err[256];
                if (sb_manifest_parse(manifest.data(), manifest.size(), check.get(), err, sizeof(err)) != SB_PARSE_OK)
                    compileFail(std::string("internal: the bundle's manifest does not read back: ") + err);
            }

            out.everyPassEs100 = true;
            for (const PassBuild& b : builds)
                if (!(b.variants & SB_VARIANT_ES100)) out.everyPassEs100 = false;

            files.push_back(std::make_pair(std::string("manifest"), manifest));
            files.push_back(std::make_pair(std::string("deps"), depsText(reader.files(), reader.missing())));
            files.push_back(std::make_pair(std::string("param_meta"), paramMetaText(f.params)));
            files.push_back(std::make_pair(std::string("atime"), std::to_string(static_cast<long long>(time(nullptr))) + "\n"));
            for (int i = 0; i < n; i++) {
                const PassBuild& b = builds[static_cast<size_t>(i)];
                const struct {
                    unsigned bit;
                    const std::string* code;
                } kinds[] = {{SB_VARIANT_ES100, &b.es100}, {SB_VARIANT_ES300, &b.es300}, {SB_VARIANT_ES310, &b.es310}};
                for (const auto& k : kinds) {
                    if (!(b.variants & k.bit)) continue;
                    char name[SB_FILE_MAX];
                    sb_variant_file(m->passes[i].file, k.bit, 0, name, sizeof(name));
                    files.push_back(std::make_pair(std::string(name), *k.code));
                }
            }
            size_t total = 0;
            for (const auto& fl : files) {
                total += fl.second.size();
                if ((fl.first == "manifest" || extLower(fl.first) == "glsl") && fl.second.size() > SB_MAX_SOURCE_BYTES)
                    compileFail("the preset is too big: its " + fl.first + " is over " + std::to_string(SB_MAX_SOURCE_BYTES >> 20) + " MB");
            }
            if (total > o.maxBundleBytes) compileFail("the bundle is over " + std::to_string(o.maxBundleBytes >> 20) + " MB");

            if (!o.dryRun) {
                cachePublish(o.cache, out.key, files);
                cacheWriteIndex(o.cache, preset, out.key);
                cacheEvict(o.cache, out.key);
            }
            out.status = GS_STATUS_OK;
        }
    } catch (const ShadercError& e) {
        out.status = e.kind() == Fail::Parse ? GS_STATUS_PARSE_FAIL : GS_STATUS_COMPILE_FAIL;
        splitLines(e.what(), &out.messages);
        if (out.messages.empty()) out.messages.push_back(e.kind() == Fail::Parse ? "invalid preset" : "compile failed");
    } catch (const std::bad_alloc&) {
        out.status = GS_STATUS_COMPILE_FAIL;
        out.messages.push_back("out of memory");
    } catch (const std::exception& e) {
        out.status = GS_STATUS_COMPILE_FAIL;
        splitLines(e.what(), &out.messages);
    }
    for (const std::string& w : diag.warnings) out.messages.push_back("warning: " + w);
    return out;
}

std::string statusFileText(const CompileOutcome& out) {
    char first[32];
    gs_status_format(out.status, 0, 0, first, sizeof(first));
    std::string text = std::string(first) + "\n";
    size_t used = 0;
    for (const std::string& m : out.messages) {
        if (used + m.size() + 1 > kStatusMessageBytes) break;
        text += m + "\n";
        used += m.size() + 1;
    }
    return text;
}

}  // namespace shaderc
}  // namespace thimsy
