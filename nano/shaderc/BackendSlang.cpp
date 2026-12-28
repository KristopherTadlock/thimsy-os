// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// A .slang pass through glslang and SPIRV-Cross (docs/linux/slang-global-shaders.md 4.5, 4.7). Both
// libraries are built with exceptions and RTTI on and without SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS
// (4.1, linux/package/glslang and spirv-cross), so every refusal is a CompilerError this file
// catches and turns into compile_fail; a bad preset never aborts the tool.
#include "Backend.h"

#include <cstring>
#include <exception>
#include <set>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <spirv_cross/spirv_glsl.hpp>

namespace thimsy {
namespace shaderc {

namespace {

using Words = std::vector<uint32_t>;

const uint32_t kMaxPushBytes = 128;  // slang's push-constant limit

std::string passLabel(const PassJob& job) {
    return "pass " + std::to_string(job.index) + " (" + (job.text->shown.empty() ? std::string() : job.text->shown[0]) + ")";
}

// One stage to SPIR-V, with Vulkan rules, as RetroArch's slang path compiles it (glslang.cpp).
Words compileStage(const PassJob& job, EShLanguage lang, const std::string& text) {
    glslang::TShader shader(lang);
    const char* str = text.c_str();
    const int len = static_cast<int>(text.size());
    shader.setStringsWithLengths(&str, &len, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    const EShMessages msgs = static_cast<EShMessages>(EShMsgDefault | EShMsgVulkanRules | EShMsgSpvRules);
    if (!shader.parse(GetDefaultResources(), 100, false, msgs)) {
        const std::string log = mapCompilerLog(*job.text, shader.getInfoLog());
        compileFail(log.empty() ? passLabel(job) + ": glslang refused the " + (lang == EShLangVertex ? "vertex" : "fragment") + " stage" : log);
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(msgs)) {
        const std::string log = mapCompilerLog(*job.text, program.getInfoLog());
        compileFail(log.empty() ? passLabel(job) + ": glslang could not link the stage" : log);
    }
    std::vector<unsigned int> spirv;
    glslang::SpvOptions options;
    options.generateDebugInfo = false;
    options.disableOptimizer = true;
    options.validate = false;
    glslang::GlslangToSpv(*program.getIntermediate(lang), spirv, &options);
    return Words(spirv.begin(), spirv.end());
}

// What one SPIR-V module uses that GLSL ES 1.00 lacks, and gl_FragCoord (4.5.1 steps 2 and 6).
struct SpvScan {
    bool uintType = false;
    bool es3Ops = false;
    bool fragCoord = false;
};

SpvScan scanSpirv(const Words& w) {
    SpvScan s;
    size_t i = 5;  // after the header
    while (i < w.size()) {
        const uint32_t count = w[i] >> 16;
        const uint32_t op = w[i] & 0xffffu;
        if (count == 0 || i + count > w.size()) break;
        switch (op) {
            case spv::OpTypeInt:
                if (count >= 4 && w[i + 3] == 0) s.uintType = true;  // a declared uint counts, used or not
                break;
            case spv::OpImageFetch:
            case spv::OpImageQuerySize:
            case spv::OpImageQuerySizeLod:
            case spv::OpShiftRightLogical:
            case spv::OpShiftRightArithmetic:
            case spv::OpShiftLeftLogical:
            case spv::OpBitwiseOr:
            case spv::OpBitwiseXor:
            case spv::OpBitwiseAnd:
            case spv::OpNot:
            case spv::OpBitFieldInsert:
            case spv::OpBitFieldSExtract:
            case spv::OpBitFieldUExtract:
            case spv::OpBitReverse:
            case spv::OpBitCount:
                s.es3Ops = true;
                break;
            case spv::OpDecorate:
                if (count >= 4 && w[i + 2] == static_cast<uint32_t>(spv::DecorationBuiltIn) &&
                    w[i + 3] == static_cast<uint32_t>(spv::BuiltInFragCoord))
                    s.fragCoord = true;
                break;
            default:
                break;
        }
        i += count;
    }
    return s;
}

UniType uniType(const spirv_cross::SPIRType& t) {
    UniType u;
    switch (t.basetype) {
        case spirv_cross::SPIRType::Float: u.base = UniType::Float; break;
        case spirv_cross::SPIRType::Int: u.base = UniType::Int; break;
        case spirv_cross::SPIRType::UInt: u.base = UniType::UInt; break;
        case spirv_cross::SPIRType::Boolean: u.base = UniType::Bool; break;
        default: u.base = UniType::Other; break;
    }
    u.vecsize = t.vecsize;
    u.columns = t.columns;
    u.array = !t.array.empty();
    return u;
}

// slang's resource rules (4.5.1 step 2) and the bind lines of one stage.
void reflectStage(const PassJob& job, const Words& words, bool vertex, PassBuild* out, bool* intOutput) {
    const std::string label = passLabel(job);
    spirv_cross::CompilerGLSL c(words);
    const spirv_cross::ShaderResources r = c.get_shader_resources();
    if (!r.storage_buffers.empty() || !r.storage_images.empty() || !r.atomic_counters.empty() || !r.separate_images.empty() ||
        !r.separate_samplers.empty() || !r.subpass_inputs.empty() || !r.acceleration_structures.empty())
        compileFail(label + ": uses storage buffers, images, atomics or separate samplers, which slang does not allow");
    if (r.uniform_buffers.size() > 1) compileFail(label + ": more than one uniform buffer");
    if (r.push_constant_buffers.size() > 1) compileFail(label + ": more than one push-constant block");
    if (vertex && !r.sampled_images.empty()) compileFail(label + ": a sampler2D in the vertex stage");
    for (const spirv_cross::Resource& res : r.uniform_buffers)
        if (c.get_decoration(res.id, spv::DecorationDescriptorSet) != 0) compileFail(label + ": " + res.name + " is not in set 0");
    for (const spirv_cross::Resource& res : r.sampled_images)
        if (c.get_decoration(res.id, spv::DecorationDescriptorSet) != 0) compileFail(label + ": " + res.name + " is not in set 0");
    for (const spirv_cross::Resource& res : r.push_constant_buffers)
        if (c.get_declared_struct_size(c.get_type(res.base_type_id)) > kMaxPushBytes)
            compileFail(label + ": the push-constant block is over 128 bytes");

    // Only the members the stage reads, as RetroArch does (add_active_buffer_ranges,
    // slang_reflection.cpp): each pass of a big preset declares all of its parameters, and dozens of
    // those passes would go over SB_MAX_BINDS. The runner leaves a member with no line alone.
    auto members = [&](const spirv_cross::Resource& res, const std::string& prefix) {
        const spirv_cross::SPIRType& type = c.get_type(res.base_type_id);
        std::set<uint32_t> used;  // in the block's order, whatever order the code reads them in
        for (const spirv_cross::BufferRange& range : c.get_active_buffer_ranges(res.id)) used.insert(range.index);
        for (const uint32_t i : used) {
            const std::string& m = c.get_member_name(type.self, i);
            Semantic s;
            if (!classifySlang(m, false, job.ctx, &s)) compileFail(label + ": unknown uniform " + m);
            const std::string why = checkSemanticType(s, uniType(c.get_type(type.member_types[i])));
            if (!why.empty()) compileFail(label + ": " + m + " " + why);
            addBind(out, job.index, prefix + "." + m, s);
        }
    };
    for (const spirv_cross::Resource& res : r.uniform_buffers) members(res, vertex ? "TUV" : "TUF");
    for (const spirv_cross::Resource& res : r.push_constant_buffers) members(res, vertex ? "TPV" : "TPF");

    for (const spirv_cross::Resource& res : r.sampled_images) {
        const spirv_cross::SPIRType& t = c.get_type(res.type_id);
        if (!t.array.empty()) compileFail(label + ": " + res.name + " is an array of samplers");
        if (c.get_type(res.base_type_id).image.dim != spv::Dim2D) compileFail(label + ": " + res.name + " is not a sampler2D");
        Semantic s;
        if (!classifySlang(res.name, true, job.ctx, &s)) compileFail(label + ": unknown texture " + res.name);
        addBind(out, job.index, res.name, s);
    }
    if (vertex) {
        for (const spirv_cross::Resource& res : r.stage_inputs) {
            const uint32_t loc = c.get_decoration(res.id, spv::DecorationLocation);
            if (loc > 1) compileFail(label + ": a vertex input at location " + std::to_string(loc) + " (slang has Position at 0 and TexCoord at 1)");
        }
    } else {
        for (const spirv_cross::Resource& res : r.stage_outputs) {
            const UniType u = uniType(c.get_type(res.type_id));
            if (u.base == UniType::Int || u.base == UniType::UInt) *intOutput = true;
        }
    }
}

// GLSL ES for one stage at one version, with Thimsy's names (4.5.1 steps 3 and 4).
std::string emitStage(const PassJob& job, const Words& words, bool vertex, uint32_t version) {
    spirv_cross::CompilerGLSL c(words);
    const spirv_cross::ShaderResources r = c.get_shader_resources();
    for (const spirv_cross::Resource& res : r.uniform_buffers) {
        c.set_name(res.id, vertex ? "TUV" : "TUF");
        c.set_name(res.base_type_id, vertex ? "TUVBlock" : "TUFBlock");
    }
    for (const spirv_cross::Resource& res : r.push_constant_buffers) {
        c.set_name(res.id, vertex ? "TPV" : "TPF");
        c.set_name(res.base_type_id, vertex ? "TPVBlock" : "TPFBlock");
    }
    if (vertex) {
        for (const spirv_cross::Resource& res : r.stage_inputs)
            c.set_name(res.id, c.get_decoration(res.id, spv::DecorationLocation) == 0 ? "Position" : "TexCoord");
        for (const spirv_cross::Resource& res : r.stage_outputs)
            c.set_name(res.id, "TV" + std::to_string(c.get_decoration(res.id, spv::DecorationLocation)));
    } else {
        for (const spirv_cross::Resource& res : r.stage_inputs)
            c.set_name(res.id, "TV" + std::to_string(c.get_decoration(res.id, spv::DecorationLocation)));
    }
    spirv_cross::CompilerGLSL::Options o = c.get_common_options();
    o.es = true;
    o.version = version;
    o.vulkan_semantics = false;
    o.enable_420pack_extension = false;
    o.emit_uniform_buffer_as_plain_uniforms = true;  // Thimsy's choice, not RetroArch's (4.5.1 step 3)
    o.emit_push_constant_as_uniform_buffer = false;
    o.fragment.default_float_precision = spirv_cross::CompilerGLSL::Options::Highp;
    o.fragment.default_int_precision = spirv_cross::CompilerGLSL::Options::Highp;
    c.set_common_options(o);
    (void)job;
    return c.compile();
}

std::string stripVersion(const std::string& s) {
    if (s.compare(0, 8, "#version") != 0) return s;
    const size_t nl = s.find('\n');
    return nl == std::string::npos ? std::string() : s.substr(nl + 1);
}

// Both stages in one file, behind VERTEX and FRAGMENT; the runner writes #version, the stage
// define and #line 1 before it (the bare preamble, 4.5.1 step 5).
std::string mergeStages(const std::string& v, const std::string& f) {
    std::string out = "#if defined(VERTEX)\n" + stripVersion(v);
    if (!out.empty() && out[out.size() - 1] != '\n') out += "\n";
    out += "#elif defined(FRAGMENT)\n" + stripVersion(f);
    if (out[out.size() - 1] != '\n') out += "\n";
    out += "#endif\n";
    return out;
}

bool mentionsEs310(const char* what) { return std::strstr(what, "ESSL 310") != nullptr || std::strstr(what, "ESSL 3.1") != nullptr; }

}  // namespace

SlangBackend::SlangBackend() { glslang::InitializeProcess(); }
SlangBackend::~SlangBackend() { glslang::FinalizeProcess(); }

PassBuild SlangBackend::build(const PassJob& job, Diagnostics& diag) {
    const std::string label = passLabel(job);
    PassBuild out;
    const Words vw = compileStage(job, EShLangVertex, slangStageText(*job.text, SourceLine::Vertex));
    const Words fw = compileStage(job, EShLangFragment, slangStageText(*job.text, SourceLine::Fragment));
    bool intOutput = false;
    try {
        reflectStage(job, vw, true, &out, &intOutput);
        reflectStage(job, fw, false, &out, &intOutput);
    } catch (const spirv_cross::CompilerError& e) {
        compileFail(label + ": " + e.what());
    }
    const bool intTarget = sb_format_rows()[job.format].is_int != 0;
    if (intTarget != intOutput)
        diag.warn(label + ": its output is " + (intOutput ? "an integer" : "not an integer") + " but its target format " +
                  sb_format_name(job.format) + (intTarget ? " is" : " is not"));
    const SpvScan vs = scanSpirv(vw), fs = scanSpirv(fw);
    out.fragCoord = fs.fragCoord;
    out.es100Possible = !vs.uintType && !fs.uintType && !vs.es3Ops && !fs.es3Ops && !intOutput && !intTarget;

    // GLSL ES 3.00 always; 3.10 when SPIRV-Cross says the pass needs it (4.7).
    try {
        out.es300 = mergeStages(emitStage(job, vw, true, 300), emitStage(job, fw, false, 300));
        out.variants |= SB_VARIANT_ES300;
    } catch (const spirv_cross::CompilerError& e) {
        if (!mentionsEs310(e.what())) compileFail(label + ": " + e.what());
        try {
            out.es310 = mergeStages(emitStage(job, vw, true, 310), emitStage(job, fw, false, 310));
            out.variants |= SB_VARIANT_ES310;
        } catch (const spirv_cross::CompilerError& e2) {
            compileFail(label + ": " + e2.what());
        }
    }
    // GLSL ES 1.00 only where reflection allows it; a refusal just leaves the pass without one.
    if (out.es100Possible) {
        try {
            out.es100 = mergeStages(emitStage(job, vw, true, 100), emitStage(job, fw, false, 100));
            out.variants |= SB_VARIANT_ES100;
        } catch (const spirv_cross::CompilerError&) {
            out.es100.clear();
        }
    }
    return out;
}

}  // namespace shaderc
}  // namespace thimsy
