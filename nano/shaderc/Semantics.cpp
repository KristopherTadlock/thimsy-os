// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Semantics.h"

#include <cstdlib>

#include "Diag.h"

namespace thimsy {
namespace shaderc {

namespace {

struct Exact {
    const char* name;
    sb_bind_kind kind;
};

// slang's uniform semantics with no index (RetroArch 1.22.2, slang_reflection.cpp).
const Exact kSlangValues[] = {
    {"MVP", SB_BIND_MVP},
    {"OutputSize", SB_BIND_OUTPUT_SIZE},
    {"FinalViewportSize", SB_BIND_FINAL_VIEWPORT_SIZE},
    {"FrameCount", SB_BIND_FRAME_COUNT},
    {"FrameDirection", SB_BIND_FRAME_DIRECTION},
    {"Rotation", SB_BIND_ROTATION},
    {"OriginalAspect", SB_BIND_ORIGINAL_ASPECT},
    {"OriginalAspectRotated", SB_BIND_ORIGINAL_ASPECT_ROTATED},
    {"OriginalFPS", SB_BIND_ORIGINAL_FPS},
    {"FrameTimeDelta", SB_BIND_FRAME_TIME_DELTA},
    {"TotalSubFrames", SB_BIND_SUBFRAMES},
    {"CurrentSubFrame", SB_BIND_SUBFRAMES},
    {"OriginalSize", SB_BIND_ORIGINAL_SIZE},
    {"SourceSize", SB_BIND_SOURCE_SIZE},
};

// Semantics of RetroArch's unreleased master (HDR, sensors), bound to 0 so presets written for it
// still compile (4.6). *(Unverified list: which of these the pinned slang-shaders use; the corpus
// compile, 12.2, names any other unknown uniform.)*
const char* const kZeroNames[] = {
    "HDRMode",   "PaperWhiteNits",  "MaxNits",    "ExpandGamut", "InverseTonemap", "HDR10",
    "BrightnessNits", "SwapCount", "Gyroscope", "Accelerometer", "AccelerometerRest",
};

// prefix + digits, exactly. Returns the number or -1.
int indexed(const std::string& name, const char* prefix) {
    const std::string p(prefix);
    if (name.size() <= p.size() || name.compare(0, p.size(), p) != 0) return -1;
    const std::string digits = name.substr(p.size());
    for (char c : digits)
        if (c < '0' || c > '9') return -1;
    if (digits.size() > 4) return -1;
    return atoi(digits.c_str());
}

// prefix + digits + suffix, exactly. Returns the number or -1.
int indexedWith(const std::string& name, const char* prefix, const char* suffix) {
    const std::string p(prefix), s(suffix);
    if (name.size() <= p.size() + s.size()) return -1;
    if (name.compare(0, p.size(), p) != 0 || name.compare(name.size() - s.size(), s.size(), s) != 0) return -1;
    const std::string digits = name.substr(p.size(), name.size() - p.size() - s.size());
    for (char c : digits)
        if (c < '0' || c > '9') return -1;
    if (digits.empty() || digits.size() > 4) return -1;
    return atoi(digits.c_str());
}

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string passName(const SemanticContext& ctx) { return "pass " + std::to_string(ctx.pass); }

void setIndexed(Semantic* out, sb_bind_kind kind, int index) {
    out->kind = kind;
    out->index = index;
}

// A read of pass `index`'s output this frame must be causal (4.5.2).
void requireCausal(const SemanticContext& ctx, int index, const std::string& name) {
    if (index >= ctx.pass)
        compileFail(passName(ctx) + ": " + name + " reads the output of pass " + std::to_string(index) +
                    ", which runs later");
}

void requirePass(const SemanticContext& ctx, int index, const std::string& name) {
    if (index >= ctx.passCount) compileFail(passName(ctx) + ": " + name + " names a pass that does not exist");
}

void requireHistory(int index, const std::string& name) {
    if (index > kMaxHistory) parseFail(name + ": OriginalHistory deeper than 32");
}

}  // namespace

bool classifySlang(const std::string& name, bool sampler, const SemanticContext& ctx, Semantic* out) {
    *out = Semantic();
    if (sampler) {
        if (name == "Original") return out->kind = SB_BIND_ORIGINAL, true;
        if (name == "Source") return out->kind = SB_BIND_SOURCE, true;
        int i;
        if ((i = indexed(name, "OriginalHistory")) >= 0) {
            requireHistory(i, name);
            if (i == 0) return out->kind = SB_BIND_ORIGINAL, true;  // OriginalHistory0 is Original
            setIndexed(out, SB_BIND_HISTORY, i);
            return true;
        }
        if ((i = indexed(name, "PassOutput")) >= 0) {
            requireCausal(ctx, i, name);
            setIndexed(out, SB_BIND_PASS_OUTPUT, i);
            return true;
        }
        if ((i = indexed(name, "PassFeedback")) >= 0) {
            requirePass(ctx, i, name);
            setIndexed(out, SB_BIND_PASS_FEEDBACK, i);
            return true;
        }
        if ((i = indexed(name, "User")) >= 0) {
            if (i >= static_cast<int>(ctx.luts.size())) return false;
            out->kind = SB_BIND_LUT;
            out->ref = ctx.luts[static_cast<size_t>(i)];
            return true;
        }
        auto a = ctx.aliases.find(name);
        if (a != ctx.aliases.end()) {
            requireCausal(ctx, a->second, name);
            setIndexed(out, SB_BIND_PASS_OUTPUT, a->second);
            return true;
        }
        if (endsWith(name, "Feedback")) {
            auto f = ctx.aliases.find(name.substr(0, name.size() - 8));
            if (f != ctx.aliases.end()) {
                setIndexed(out, SB_BIND_PASS_FEEDBACK, f->second);
                return true;
            }
        }
        for (const std::string& l : ctx.luts)
            if (l == name) return out->kind = SB_BIND_LUT, out->ref = l, true;
        return false;
    }

    for (const Exact& e : kSlangValues)
        if (name == e.name) return out->kind = e.kind, true;
    int i;
    if ((i = indexed(name, "OriginalHistorySize")) >= 0) {
        requireHistory(i, name);
        if (i == 0) return out->kind = SB_BIND_ORIGINAL_SIZE, true;
        setIndexed(out, SB_BIND_HISTORY_SIZE, i);
        return true;
    }
    if ((i = indexed(name, "PassOutputSize")) >= 0) {
        requireCausal(ctx, i, name);
        setIndexed(out, SB_BIND_PASS_OUTPUT_SIZE, i);
        return true;
    }
    if ((i = indexed(name, "PassFeedbackSize")) >= 0) {
        requirePass(ctx, i, name);
        setIndexed(out, SB_BIND_PASS_FEEDBACK_SIZE, i);
        return true;
    }
    if ((i = indexed(name, "UserSize")) >= 0) {
        if (i >= static_cast<int>(ctx.luts.size())) return false;
        out->kind = SB_BIND_LUT_SIZE;
        out->ref = ctx.luts[static_cast<size_t>(i)];
        return true;
    }
    if (endsWith(name, "FeedbackSize")) {
        auto f = ctx.aliases.find(name.substr(0, name.size() - 12));
        if (f != ctx.aliases.end()) {
            setIndexed(out, SB_BIND_PASS_FEEDBACK_SIZE, f->second);
            return true;
        }
    }
    if (endsWith(name, "Size")) {
        const std::string base = name.substr(0, name.size() - 4);
        auto a = ctx.aliases.find(base);
        if (a != ctx.aliases.end()) {
            requireCausal(ctx, a->second, name);
            setIndexed(out, SB_BIND_PASS_OUTPUT_SIZE, a->second);
            return true;
        }
        for (const std::string& l : ctx.luts)
            if (l == base) return out->kind = SB_BIND_LUT_SIZE, out->ref = l, true;
    }
    if (ctx.params.count(name)) {
        out->kind = SB_BIND_PARAM;
        out->ref = name;
        return true;
    }
    for (const char* z : kZeroNames)
        if (name == z) return out->kind = SB_BIND_ZERO, true;
    return false;
}

std::string checkSemanticType(const Semantic& s, const UniType& t) {
    if (t.array) return "is an array";
    const bool scalar = t.vecsize == 1 && t.columns == 1;
    switch (s.kind) {
        case SB_BIND_MVP:
            return t.base == UniType::Float && t.vecsize == 4 && t.columns == 4 ? "" : "must be a mat4";
        case SB_BIND_OUTPUT_SIZE:
        case SB_BIND_FINAL_VIEWPORT_SIZE:
        case SB_BIND_ORIGINAL_SIZE:
        case SB_BIND_SOURCE_SIZE:
        case SB_BIND_HISTORY_SIZE:
        case SB_BIND_PASS_OUTPUT_SIZE:
        case SB_BIND_PASS_FEEDBACK_SIZE:
        case SB_BIND_LUT_SIZE:
            return t.base == UniType::Float && t.vecsize == 4 && t.columns == 1 ? "" : "must be a vec4";
        case SB_BIND_FRAME_COUNT:
        case SB_BIND_ROTATION:
        case SB_BIND_FRAME_TIME_DELTA:
        case SB_BIND_SUBFRAMES:
            return t.base == UniType::UInt && scalar ? "" : "must be a uint";
        case SB_BIND_FRAME_DIRECTION:
            return t.base == UniType::Int && scalar ? "" : "must be an int";
        case SB_BIND_ORIGINAL_ASPECT:
        case SB_BIND_ORIGINAL_ASPECT_ROTATED:
        case SB_BIND_ORIGINAL_FPS:
        case SB_BIND_PARAM:
            return t.base == UniType::Float && scalar ? "" : "must be a float";
        case SB_BIND_ZERO:
            return t.base != UniType::Other && t.columns == 1 ? "" : "must be a scalar or a vector";
        default:
            return "";
    }
}

bool classifyLegacy(const std::string& name, const SemanticContext& ctx, Semantic* out) {
    *out = Semantic();
    struct Legacy {
        const char* name;
        sb_bind_kind kind;
        int index;
        bool vec2;
    };
    // RetroArch's legacy GLSL names (gfx/drivers_shader/shader_glsl.c, gl_glsl_find_uniforms).
    static const Legacy kExact[] = {
        {"MVPMatrix", SB_BIND_MVP, -1, false},
        {"FrameCount", SB_BIND_FRAME_COUNT, -1, false},
        {"FrameDirection", SB_BIND_FRAME_DIRECTION, -1, false},
        {"OutputSize", SB_BIND_OUTPUT_SIZE, -1, true},
        {"InputSize", SB_BIND_SOURCE_SIZE, -1, true},
        {"TextureSize", SB_BIND_SOURCE_SIZE, -1, true},  // no padded textures: the same as InputSize
        {"Texture", SB_BIND_SOURCE, -1, false},
        {"OrigTexture", SB_BIND_ORIGINAL, -1, false},
        {"OrigInputSize", SB_BIND_ORIGINAL_SIZE, -1, true},
        {"OrigTextureSize", SB_BIND_ORIGINAL_SIZE, -1, true},
        {"PrevTexture", SB_BIND_HISTORY, 1, false},
        {"PrevInputSize", SB_BIND_HISTORY_SIZE, 1, true},
        {"PrevTextureSize", SB_BIND_HISTORY_SIZE, 1, true},
    };
    for (const Legacy& e : kExact) {
        if (name != e.name) continue;
        out->kind = e.kind;
        out->index = e.index;
        out->vec2 = e.vec2;
        return true;
    }
    static const char* const kSuffix[] = {"Texture", "InputSize", "TextureSize"};
    for (int s = 0; s < 3; s++) {
        const bool tex = s == 0;
        int n;
        // PassPrev<N>: N passes back from this one; one before the first pass is the original
        // (RetroArch's prev_pass). *(Unverified against shader_glsl.c's exact count.)*
        if ((n = indexedWith(name, "PassPrev", kSuffix[s])) >= 1) {
            const int idx = ctx.pass - n;
            if (idx < -1) return false;
            if (idx == -1) out->kind = tex ? SB_BIND_ORIGINAL : SB_BIND_ORIGINAL_SIZE;
            else setIndexed(out, tex ? SB_BIND_PASS_OUTPUT : SB_BIND_PASS_OUTPUT_SIZE, idx);
            out->vec2 = !tex;
            return true;
        }
        // Pass<N>: the output of the N-th pass, counted from 1.
        if ((n = indexedWith(name, "Pass", kSuffix[s])) >= 1) {
            if (n - 1 >= ctx.pass) return false;
            setIndexed(out, tex ? SB_BIND_PASS_OUTPUT : SB_BIND_PASS_OUTPUT_SIZE, n - 1);
            out->vec2 = !tex;
            return true;
        }
        // Prev<N>, N from 1 to 6: N + 1 frames back.
        if ((n = indexedWith(name, "Prev", kSuffix[s])) >= 1 && n <= 6) {
            setIndexed(out, tex ? SB_BIND_HISTORY : SB_BIND_HISTORY_SIZE, n + 1);
            out->vec2 = !tex;
            return true;
        }
    }
    for (const std::string& l : ctx.luts)
        if (l == name) return out->kind = SB_BIND_LUT, out->ref = l, true;
    if (ctx.params.count(name)) {
        out->kind = SB_BIND_PARAM;
        out->ref = name;
        return true;
    }
    return false;
}

}  // namespace shaderc
}  // namespace thimsy
