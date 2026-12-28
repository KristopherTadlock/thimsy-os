// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc end to end on the host, with the real glslang and SPIRV-Cross: presets written to
// a temporary folder, compiled into a temporary cache (docs/linux/slang-global-shaders.md 4.9, 4.11,
// 5). It checks what the runners and Nano rely on: the files written first, the manifest that reads
// back, the bind table, the variants and the 3.10 retry, the LUT bytes, the index, deps and reuse,
// the eviction, and messages that name the user's files. Built only where glslang and SPIRV-Cross
// are (make check-tool, or THIMSY_SHADERC_BUILD_TESTS with the tool in CMake).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "shaderc/Cache.h"
#include "shaderc/Compiler.h"
#include "shaderc_test_util.h"

using namespace thimsy::shaderc;
using shadercTest::slangPass;

namespace {

SlangBackend& backend() {
    static SlangBackend b;
    return b;
}

std::string readFile(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    if (f == nullptr) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

bool exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

class ShadercTool : public ::testing::Test {
protected:
    void SetUp() override {
        std::string tmpl = testing::TempDir();
        if (tmpl.empty() || tmpl.back() != '/') tmpl += "/";
        tmpl += "shaderc-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(nullptr, mkdtemp(buf.data()));
        mDir = buf.data();
        mShaders = mDir + "/shaders";
        mCache = mDir + "/cache";
        mMeta = mDir + "/GammaShader/" GS_PARAM_META_FILE;
    }
    void TearDown() override {
        const std::string cmd = "rm -rf '" + mDir + "'";
        if (system(cmd.c_str()) != 0) fprintf(stderr, "could not remove %s\n", mDir.c_str());
    }

    void put(const std::string& rel, const std::string& data) {
        const std::string path = mShaders + "/" + rel;
        makeDirs(dirName(path));
        FILE* f = fopen(path.c_str(), "wb");
        ASSERT_NE(nullptr, f) << path;
        fwrite(data.data(), 1, data.size(), f);
        fclose(f);
    }

    CompileOutcome compile(const std::string& rel, bool dryRun = false) {
        CompileOptions o;
        o.preset = mShaders + "/" + rel;
        o.cache = mCache;
        o.meta = mMeta;
        o.roots = {mShaders};
        o.dryRun = dryRun;
        return compilePreset(fs, backend(), o);
    }

    // Parses a published bundle's manifest.
    struct Parsed {
        std::vector<sb_param> params = std::vector<sb_param>(64);
        std::vector<sb_bind> binds = std::vector<sb_bind>(512);
        std::unique_ptr<sb_manifest> m = std::unique_ptr<sb_manifest>(new sb_manifest);
        int result = SB_PARSE_FAIL;
    };
    void parseBundle(const std::string& key, Parsed* p) {
        sb_manifest_init(p->m.get(), p->params.data(), 64, p->binds.data(), 512);
        const std::string text = readFile(mCache + "/" + key + "/manifest");
        char err[256];
        p->result = sb_manifest_parse(text.data(), text.size(), p->m.get(), err, sizeof(err));
        EXPECT_EQ(SB_PARSE_OK, p->result) << err << "\n" << text;
    }

    static bool hasBind(const sb_manifest* m, int pass, const char* name, sb_bind_kind kind, int index = -1) {
        for (int i = 0; i < m->bind_count; i++) {
            const sb_bind& b = m->binds[i];
            if (b.pass == pass && strcmp(b.name, name) == 0) return b.kind == kind && (index < 0 || b.index == index);
        }
        return false;
    }

    int bundleCount() {
        int n = 0;
        DIR* d = opendir(mCache.c_str());
        if (d == nullptr) return 0;
        while (struct dirent* e = readdir(d))
            if (strlen(e->d_name) == SB_KEY_HEX) n++;
        closedir(d);
        return n;
    }

    // A 2x2 uncompressed 32-bit TGA, top row first: red, green / blue, white.
    static std::string tga2x2() {
        const unsigned char head[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28};
        const unsigned char px[16] = {0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255, 255, 255, 255, 255};  // BGRA
        return std::string(reinterpret_cast<const char*>(head), 18) + std::string(reinterpret_cast<const char*>(px), 16);
    }

    DiskFs fs{64u << 20};
    std::string mDir, mShaders, mCache, mMeta;
};

const char* const kSecondPass =
    "#version 450\n"
    "layout(push_constant) uniform Push { vec4 SourceSize; uint FrameCount; } params;\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; vec4 OriginalHistorySize1; } global;\n"
    "#pragma stage vertex\n"
    "layout(location = 0) in vec4 Position;\nlayout(location = 1) in vec2 TexCoord;\n"
    "layout(location = 0) out vec2 vTexCoord;\n"
    "void main() { gl_Position = global.MVP * Position; vTexCoord = TexCoord; }\n"
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\nlayout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D First;\n"
    "layout(set = 0, binding = 3) uniform sampler2D mask;\n"
    "layout(set = 0, binding = 4) uniform sampler2D OriginalHistory1;\n"
    "void main() {\n"
    "  vec4 c = texture(First, vTexCoord) * texture(mask, vTexCoord) + texture(OriginalHistory1, vTexCoord);\n"
    "  FragColor = c * float(params.FrameCount % 2u) + gl_FragCoord.xxxx * global.OriginalHistorySize1.x;\n"
    "}\n";

}  // namespace

TEST_F(ShadercTool, CompilesAPresetIntoABundle) {
    put("crt/p.slangp",
        "shaders = 2\nshader0 = a.slang\nshader1 = b.slang\nalias0 = First\n"
        "textures = mask\nmask = mask.tga\nmask_linear = false\nK = 0.25\n");
    // K joins the pass's one push-constant block (slang allows one).
    std::string first = slangPass("#pragma parameter K \"Knob\" 0.5 0.0 1.0 0.1\n");
    first.replace(first.find("vec4 OutputSize; }"), 18, "vec4 OutputSize; float K; }");
    const std::string plain = "void main() { FragColor = texture(Source, vTexCoord); }";
    first.replace(first.find(plain), plain.size(),
                  "void main() { FragColor = texture(Source, vTexCoord) * params.K * params.SourceSize.x; }");
    put("crt/a.slang", first);
    put("crt/b.slang", kSecondPass);
    put("crt/mask.tga", tga2x2());
    const CompileOutcome out = compile("crt/p.slangp");
    ASSERT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    EXPECT_FALSE(out.reused);
    ASSERT_EQ(static_cast<size_t>(SB_KEY_HEX), out.key.size());

    // The user-facing files (4.9, 9.1).
    EXPECT_EQ("K|Knob|0.25|0|1|0.1\n", readFile(mMeta));
    EXPECT_EQ("surface default\n", readFile(mDir + "/GammaShader/" GS_TARGET_FILE));

    Parsed p;
    parseBundle(out.key, &p);
    ASSERT_EQ(SB_PARSE_OK, p.result);
    const sb_manifest* m = p.m.get();
    EXPECT_EQ(2, m->format);
    EXPECT_EQ(GS_TARGET_SURFACE, m->target);
    EXPECT_EQ(GS_ORIGIN_DEFAULT, m->target_from);
    EXPECT_EQ(2, m->pass_count);
    EXPECT_EQ(SB_NEEDS_ES300, m->needs);  // pass 1 declares a uint, so no ES 1.00 there
    EXPECT_STREQ("First", m->passes[0].alias);
    EXPECT_EQ(SB_SCALE_SOURCE, m->passes[0].sx.type);
    EXPECT_EQ(SB_SCALE_VIEWPORT, m->passes[1].sx.type);
    EXPECT_EQ(1, m->history);
    EXPECT_EQ(1, m->fragcoord_last);
    EXPECT_TRUE(hasBind(m, 0, "TUV.MVP", SB_BIND_MVP));
    EXPECT_TRUE(hasBind(m, 0, "TPF.SourceSize", SB_BIND_SOURCE_SIZE));
    EXPECT_TRUE(hasBind(m, 0, "TPF.K", SB_BIND_PARAM));
    EXPECT_TRUE(hasBind(m, 0, "Source", SB_BIND_SOURCE));
    EXPECT_TRUE(hasBind(m, 1, "First", SB_BIND_PASS_OUTPUT, 0));
    EXPECT_TRUE(hasBind(m, 1, "mask", SB_BIND_LUT));
    EXPECT_TRUE(hasBind(m, 1, "OriginalHistory1", SB_BIND_HISTORY, 1));
    EXPECT_TRUE(hasBind(m, 1, "TPF.FrameCount", SB_BIND_FRAME_COUNT));
    EXPECT_TRUE(hasBind(m, 1, "TUF.OriginalHistorySize1", SB_BIND_HISTORY_SIZE, 1));
    ASSERT_EQ(1, m->param_count);
    EXPECT_FLOAT_EQ(0.25f, m->params[0].def);

    // The pass files: both stages, Thimsy's names, no #version (the bare preamble).
    const std::string pass0 = readFile(mCache + "/" + out.key + "/pass0.es300.glsl");
    EXPECT_EQ(0u, pass0.find("#if defined(VERTEX)\n"));
    EXPECT_EQ(std::string::npos, pass0.find("#version"));
    EXPECT_NE(std::string::npos, pass0.find("TUV.MVP"));
    EXPECT_NE(std::string::npos, pass0.find("Position"));
    EXPECT_NE(std::string::npos, pass0.find("TV0"));
    EXPECT_FALSE(m->passes[1].variants & SB_VARIANT_ES100);

    // The LUT, raw RGBA8, top row first.
    const std::string lut = readFile(mCache + "/" + out.key + "/lut-mask.rgba");
    ASSERT_EQ(16u, lut.size());
    EXPECT_EQ(std::string("\xff\x00\x00\xff", 4), lut.substr(0, 4));
    EXPECT_EQ(0, m->luts[0].filter_linear);

    // The index and the deps file (4.9).
    char name[SB_KEY_HEX + 1];
    sb_path_name(fs.canonical(mShaders + "/crt/p.slangp").c_str(), name);
    EXPECT_EQ(out.key + "\n", readFile(mCache + "/index/" + name));
    const std::string deps = readFile(mCache + "/" + out.key + "/deps");
    size_t pos = 0;
    int bad = 0, n = 0;
    sb_dep d;
    while (sb_dep_next(deps.data(), deps.size(), &pos, &d, &bad)) n++;
    EXPECT_EQ(0, bad);
    EXPECT_EQ(4, n);  // the preset, two passes, the LUT

    // The same inputs again: the same key, reused; a changed source: a new key.
    const CompileOutcome again = compile("crt/p.slangp");
    EXPECT_EQ(GS_STATUS_OK, again.status);
    EXPECT_TRUE(again.reused);
    EXPECT_EQ(out.key, again.key);
    put("crt/b.slang", std::string(kSecondPass) + "// edited\n");
    const CompileOutcome edited = compile("crt/p.slangp");
    EXPECT_EQ(GS_STATUS_OK, edited.status);
    EXPECT_NE(out.key, edited.key);
}

TEST_F(ShadercTool, AReferencedFileThatComesLaterIsCompiledIn) {
    put("base.slangp", "shaders = 1\nshader0 = a.slang\n");
    put("a.slang", slangPass());
    put("my.slangp", "#reference \"base.slangp\"\n#reference \"my.params\"\n");
    const CompileOutcome out = compile("my.slangp");
    ASSERT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    const std::string line = "0 0 0 " + fs.canonical(mShaders) + "/my.params\n";
    const std::string deps = mCache + "/" + out.key + "/deps";
    EXPECT_NE(std::string::npos, readFile(deps).find(line));
    // A rerun that finds the bundle there writes the line again.
    EXPECT_TRUE(compile("my.slangp").reused);
    EXPECT_NE(std::string::npos, readFile(deps).find(line));
    put("my.params", "K = 1\n");
    const CompileOutcome with = compile("my.slangp");
    ASSERT_EQ(GS_STATUS_OK, with.status) << statusFileText(with);
    EXPECT_NE(out.key, with.key);
    EXPECT_EQ(std::string::npos, readFile(mCache + "/" + with.key + "/deps").find("0 0 0 "));
}

TEST_F(ShadercTool, Es310RetryForTextureGather) {
    // SPIRV-Cross refuses textureGather at ES 3.00 ("textureGather requires ESSL 310."), and the
    // pass is retried at 3.10 (4.7).
    put("g.slangp", "shaders = 1\nshader0 = g.slang\n");
    std::string pass = slangPass();
    const std::string from = "void main() { FragColor = texture(Source, vTexCoord); }";
    pass.replace(pass.find(from), from.size(), "void main() { FragColor = textureGather(Source, vTexCoord, 0); }");
    put("g.slang", pass);
    const CompileOutcome out = compile("g.slangp");
    ASSERT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    Parsed p;
    parseBundle(out.key, &p);
    EXPECT_EQ(SB_VARIANT_ES310, p.m->passes[0].variants & SB_VARIANT_GLSL);
    EXPECT_EQ(SB_NEEDS_ES310, p.m->needs);
}

TEST_F(ShadercTool, FailuresNameTheUsersFiles) {
    put("bad.slangp", "shaders = 1\nshader0 = bad.slang\n");
    put("inc/oops.h", "// line 1\nfloat oops = undefined_name;\n");
    put("bad.slang", slangPass("#include \"inc/oops.h\"\n"));
    const CompileOutcome out = compile("bad.slangp");
    EXPECT_EQ(GS_STATUS_COMPILE_FAIL, out.status);
    ASSERT_FALSE(out.messages.empty());
    EXPECT_EQ(0u, out.messages[0].find("inc/oops.h:2:")) << statusFileText(out);
    EXPECT_EQ(0u, statusFileText(out).find("compile_fail\n"));

    put("unknown.slangp", "shaders = 1\nshader0 = unknown.slang\n");
    std::string mystery = slangPass();
    mystery.replace(mystery.find("vec4 OutputSize; }"), 18, "vec4 OutputSize; float Mystery; }");
    const std::string plain = "void main() { FragColor = texture(Source, vTexCoord); }";
    mystery.replace(mystery.find(plain), plain.size(),
                    "void main() { FragColor = texture(Source, vTexCoord) * params.Mystery; }");
    put("unknown.slang", mystery);
    const CompileOutcome unk = compile("unknown.slangp");
    EXPECT_EQ(GS_STATUS_COMPILE_FAIL, unk.status);
    EXPECT_TRUE(shadercTest::anyContains(unk.messages, "unknown uniform Mystery")) << statusFileText(unk);

    put("parse.slangp", "shaders = 1\n");
    const CompileOutcome pf = compile("parse.slangp");
    EXPECT_EQ(GS_STATUS_PARSE_FAIL, pf.status);
    EXPECT_FALSE(exists(mCache + "/index"));
}

TEST_F(ShadercTool, APresetTheRunnerWouldRefuseIsRefusedHere) {
    // One input more than a bundle's bind lines may name, across two legacy passes: the uniforms
    // RetroArch does not know are bound too, as unset.
    const auto pass = [](int count) {
        std::string s = "#version 110\n";
        for (int i = 0; i < count; i++) s += "uniform float Foo" + std::to_string(i) + ";\n";
        return s + "void main() {}\n";
    };
    put("big.glslp", "shaders = 2\nshader0 = a.glsl\nshader1 = b.glsl\n");
    put("a.glsl", pass(SB_MAX_BINDS / 2));
    put("b.glsl", pass(SB_MAX_BINDS / 2));
    CompileOutcome out = compile("big.glslp");
    EXPECT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    put("b.glsl", pass(SB_MAX_BINDS / 2 + 1));
    out = compile("big.glslp");
    EXPECT_EQ(GS_STATUS_COMPILE_FAIL, out.status);
    ASSERT_FALSE(out.messages.empty());
    EXPECT_EQ("the preset is too big: its passes use 2049 shader inputs, at most 2048 can be set", out.messages[0]);
}

TEST_F(ShadercTool, OnlyTheMembersAStageReadsAreBound) {
    // Twenty passes that each declare the preset's 200 parameters and read one, as the big bezel
    // presets do: 8000 lines if every member were named, far over SB_MAX_BINDS.
    const int passes = 20, count = 200;
    std::string pragmas, block;
    for (int i = 0; i < count; i++) {
        const std::string id = "P" + std::to_string(i);
        pragmas += "#pragma parameter " + id + " \"" + id + "\" 1.0 0.0 2.0 0.1\n";
        block += " float " + id + ";";
    }
    std::string preset = "shaders = " + std::to_string(passes) + "\n";
    for (int i = 0; i < passes; i++) {
        const std::string n = std::to_string(i);
        preset += "shader" + n + " = p" + n + ".slang\n";
        std::string pass = slangPass(pragmas);
        const std::string ubo = "uniform UBO { mat4 MVP; }";
        // An unread member that maps to nothing (Leftover) does not refuse the pass: RetroArch looks
        // only at the members that are read.
        pass.replace(pass.find(ubo), ubo.size(), "uniform UBO { mat4 MVP;" + block + " float Leftover; }");
        const std::string plain = "void main() { FragColor = texture(Source, vTexCoord); }";
        pass.replace(pass.find(plain), plain.size(),
                     "float level() { return global.P" + n + "; }\n"
                     "void main() { FragColor = texture(Source, vTexCoord) * level(); }");
        put("p" + n + ".slang", pass);
    }
    put("many.slangp", preset);
    const CompileOutcome out = compile("many.slangp");
    ASSERT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    std::vector<sb_param> params(SB_MAX_PARAMS);
    std::vector<sb_bind> binds(SB_MAX_BINDS);
    std::unique_ptr<sb_manifest> m(new sb_manifest);
    sb_manifest_init(m.get(), params.data(), SB_MAX_PARAMS, binds.data(), SB_MAX_BINDS);
    const std::string text = readFile(mCache + "/" + out.key + "/manifest");
    char err[256];
    ASSERT_EQ(SB_PARSE_OK, sb_manifest_parse(text.data(), text.size(), m.get(), err, sizeof(err))) << err;
    EXPECT_EQ(passes * 3, m->bind_count);  // MVP, the one parameter, Source
    EXPECT_TRUE(hasBind(m.get(), 7, "TUV.MVP", SB_BIND_MVP));
    EXPECT_TRUE(hasBind(m.get(), 7, "TUF.P7", SB_BIND_PARAM));
    EXPECT_TRUE(hasBind(m.get(), 7, "Source", SB_BIND_SOURCE));
    // The player still gets every parameter.
    EXPECT_EQ(count, m->param_count);
    EXPECT_NE(std::string::npos, readFile(mMeta).find("P199|P199|1|0|2|0.1\n"));
}

TEST_F(ShadercTool, LegacyGlslPreset) {
    put("l.glslp", "shaders = 1\nshader0 = l.glsl\n");
    put("l.glsl",
        "#version 110\n#pragma parameter BRIGHT \"Brightness\" 1.0 0.5 2.0 0.1\n"
        "#if defined(VERTEX)\nattribute vec4 VertexCoord;\nattribute vec4 TexCoord;\nvarying vec4 TEX0;\n"
        "uniform mat4 MVPMatrix;\nvoid main() { gl_Position = MVPMatrix * VertexCoord; TEX0 = TexCoord; }\n"
        "#elif defined(FRAGMENT)\nvarying vec4 TEX0;\nuniform sampler2D Texture;\nuniform vec2 InputSize, OutputSize;\n"
        "uniform float Foo;\n#ifdef PARAMETER_UNIFORM\nuniform float BRIGHT;\n#else\n#define BRIGHT 1.0\n#endif\n"
        "void main() { gl_FragColor = texture2D(Texture, TEX0.xy) * BRIGHT + Foo; }\n#endif\n");
    const CompileOutcome out = compile("l.glslp");
    ASSERT_EQ(GS_STATUS_OK, out.status) << statusFileText(out);
    EXPECT_TRUE(shadercTest::anyContains(out.messages, "uniform Foo is not one RetroArch's GLSL sets"));
    Parsed p;
    parseBundle(out.key, &p);
    EXPECT_EQ(SB_NEEDS_ES100, p.m->needs);
    EXPECT_EQ(SB_VARIANT_ES100, p.m->passes[0].variants);
    EXPECT_TRUE(hasBind(p.m.get(), 0, "MVPMatrix", SB_BIND_MVP));
    EXPECT_TRUE(hasBind(p.m.get(), 0, "Texture", SB_BIND_SOURCE));
    EXPECT_TRUE(hasBind(p.m.get(), 0, "InputSize", SB_BIND_SOURCE_SIZE));
    EXPECT_TRUE(hasBind(p.m.get(), 0, "OutputSize", SB_BIND_OUTPUT_SIZE));
    EXPECT_TRUE(hasBind(p.m.get(), 0, "BRIGHT", SB_BIND_PARAM));
    EXPECT_TRUE(hasBind(p.m.get(), 0, "Foo", SB_BIND_UNSET));
    const std::string text = readFile(mCache + "/" + out.key + "/pass0.es100.glsl");
    EXPECT_EQ(0u, text.find("#define PARAMETER_UNIFORM\n#define VertexCoord Position\n"));
    EXPECT_EQ(std::string::npos, text.find("#version"));
    EXPECT_NE(std::string::npos, text.find("precision mediump float;"));  // added: the source has none
}

TEST_F(ShadercTool, KeepsEightBundles) {
    for (int i = 0; i < 10; i++) {
        const std::string n = "p" + std::to_string(i);
        put(n + ".slangp", "shaders = 1\nshader0 = " + n + ".slang\n");
        put(n + ".slang", slangPass("// " + n + "\n"));
        ASSERT_EQ(GS_STATUS_OK, compile(n + ".slangp").status);
    }
    EXPECT_EQ(kCacheKeep, bundleCount());
}

TEST_F(ShadercTool, DryRunWritesNothing) {
    put("d.slangp", "shaders = 1\nshader0 = d.slang\n");
    put("d.slang", slangPass());
    const CompileOutcome out = compile("d.slangp", true);
    EXPECT_EQ(GS_STATUS_OK, out.status);
    EXPECT_TRUE(out.everyPassEs100);  // no uint, no ES 3 operations: the coverage figure counts it
    EXPECT_FALSE(exists(mCache));
    EXPECT_FALSE(exists(mMeta));
}
