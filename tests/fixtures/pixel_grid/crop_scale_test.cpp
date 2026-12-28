// ThimsySurfaceFilter.h's geometry and filter marking, and ThimsyShaderTarget.h's target of a
// custom preset, on the host (tests/unit/test_thimsy_pixel_grid.py), with the android-base
// stand-in of tests/fixtures/gammapad.
#include <renderengine/ThimsySurfaceFilter.h>

#include <gtest/gtest.h>

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace android::renderengine {
namespace {

TEST(ThimsyCrop, FourThreeScalesTenNinthsBothWays) {
    for (auto [w, h] :
         {std::pair{720.f, 720.f}, std::pair{1920.f, 1080.f}, std::pair{2560.f, 1440.f}}) {
        const auto s = gammaCropScale(GammaCrop::k4x3, w, h);
        ASSERT_TRUE(s.has_value());
        EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
        EXPECT_NEAR(s->sy, 10.f / 9.f, 1e-6);
    }
}

TEST(ThimsyCrop, EightSevenOnThePanel) {
    // 720x720 to 800x960: a 720x540 picture becomes 800x720.
    const auto s = gammaCropScale(GammaCrop::k8x7, 720.f, 720.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
    EXPECT_NEAR(s->sy, 4.f / 3.f, 1e-6);
    EXPECT_NEAR(720.f * s->sx, 800.f, 1e-3);
    EXPECT_NEAR(540.f * s->sy, 720.f, 1e-3);
}

TEST(ThimsyCrop, EightSevenAt1080p) {
    // A 1440x1080 picture becomes 1200x1080, today's 8:7 Cropped at 1080p.
    const auto s = gammaCropScale(GammaCrop::k8x7, 1920.f, 1080.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(1440.f * s->sx, 1200.f, 1e-3);
    EXPECT_NEAR(1080.f * s->sy, 1080.f, 1e-3);
}

TEST(ThimsyCrop, EightSevenOnAPortraitDisplay) {
    // The largest centred 4:3 area of 720x1280 is 720x540; m is 720.
    const auto s = gammaCropScale(GammaCrop::k8x7, 720.f, 1280.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
    EXPECT_NEAR(s->sy, 4.f / 3.f, 1e-6);
}

TEST(ThimsyCrop, NoScaleForAnEmptyDisplay) {
    EXPECT_FALSE(gammaCropScale(GammaCrop::k4x3, 0.f, 720.f).has_value());
    EXPECT_FALSE(gammaCropScale(GammaCrop::k8x7, 720.f, -1.f).has_value());
}

TEST(ThimsyCrop, FilterEqualityIgnoresTheFrameNumber) {
    const ThimsySurfaceFilter a{GammaCrop::k4x3, 12, 100};
    const ThimsySurfaceFilter b{GammaCrop::k4x3, 12, 101};
    const ThimsySurfaceFilter c{GammaCrop::k4x3, 13, 100};
    const ThimsySurfaceFilter d{GammaCrop::k8x7, 12, 100};
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a != c);
    EXPECT_TRUE(a != d);
    std::ostringstream os;
    PrintTo(d, &os);
    EXPECT_EQ(os.str(), "ThimsySurfaceFilter { .crop = 8:7, .layerId = 12, .frameNumber = 100 }");
}

TEST(ThimsyCrop, TheShaderTypeSelectsTheCrop) {
    base::SetProperty("persist.gammaos.shader.enable", "true");
    base::SetProperty("persist.gammaos.shader.type", "8x7-cropped");
    EXPECT_TRUE(gammaSurfaceCrop() == GammaCrop::k8x7);
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Surface);
    base::SetProperty("persist.gammaos.shader.type", "4x3-cropped");
    EXPECT_TRUE(gammaSurfaceCrop() == GammaCrop::k4x3);
    base::SetProperty("persist.gammaos.shader.type", "crt-simple");
    EXPECT_FALSE(gammaSurfaceCrop().has_value());
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Composition);
    base::SetProperty("persist.gammaos.shader.enable", "false");
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Off);
}

// Joey64 takes its Activity window's surface (MainActivity: window.takeSurface), as RetroArch's NativeActivity
// does, so its game is no SurfaceView: it is filtered as a window game by default (joeyfix52-1).
TEST(ThimsyCrop, RetroArchAndJoey64DrawIntoTheirWindow) {
    EXPECT_TRUE(gammaGameInWindow("com.retroarch.aarch64"));
    EXPECT_TRUE(gammaGameInWindow("com.joeysretro.joey64"));
    EXPECT_FALSE(gammaGameInWindow("org.mupen64plusae.v3.fzurita"));
    EXPECT_FALSE(gammaGameInWindow("org.ppsspp.ppsspp"));
}

TEST(ThimsyCrop, ThePropertyBeatsTheWindowDefault) {
    base::SetProperty("persist.gammaos.shader.4x3.window.com.joeysretro.joey64", "0");
    EXPECT_FALSE(gammaGameInWindow("com.joeysretro.joey64"));
    base::SetProperty("persist.gammaos.shader.4x3.window.org.ppsspp.ppsspp", "1");
    EXPECT_TRUE(gammaGameInWindow("org.ppsspp.ppsspp"));
    base::SetProperty("persist.gammaos.shader.4x3.window.com.joeysretro.joey64", "");
    base::SetProperty("persist.gammaos.shader.4x3.window.org.ppsspp.ppsspp", "");
}

TEST(ThimsyCrop, NoneKeepsThePicture) {
    const auto s = gammaCropScale(GammaCrop::kNone, 720.f, 720.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->sx, 1.f);
    EXPECT_EQ(s->sy, 1.f);
}

TEST(ThimsyCrop, CustomFiltersPrintTheirKind) {
    const ThimsySurfaceFilter a{GammaCrop::kNone, 12, 100, GammaSurfaceKind::Custom};
    const ThimsySurfaceFilter b{GammaCrop::kNone, 12, 100, GammaSurfaceKind::Crop};
    EXPECT_TRUE(a != b);
    std::ostringstream os;
    PrintTo(a, &os);
    EXPECT_EQ(os.str(),
              "ThimsySurfaceFilter { .crop = none, .layerId = 12, .frameNumber = 100, .kind = custom }");
}

// --- A custom preset's target (slang-global-shaders.md 3.6) ---------------------------------

thimsytarget::ReadFile files(const std::map<std::string, std::string>& tree) {
    return [tree](const std::string& path, std::string* text) {
        auto it = tree.find(path);
        if (it == tree.end()) return false;
        *text = it->second;
        return true;
    };
}

TEST(ThimsyTarget, SurfaceWhenNothingSaysOtherwise) {
    const auto read = files({{"/p/crt.slangp", "shaders = 1\nshader0 = crt.slang\n"},
                             {"/p/crt.slang", "#version 450\n#pragma stage fragment\n"}});
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/crt.slangp", read) == GammaShaderTarget::Surface);
    EXPECT_TRUE(thimsytarget::resolveTarget("", "", read) == GammaShaderTarget::Surface);
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/missing.slangp", read) ==
                GammaShaderTarget::Surface);
}

TEST(ThimsyTarget, ThePragmaInAPassOrAnInclude) {
    const auto read = files({
            {"/p/a.slangp", "shaders = \"2\"\nshader0 = \"one.slang\"\nshader1 = \"sub/two.slang\"\n"},
            {"/p/one.slang", "#version 450\n"},
            {"/p/sub/two.slang", "#include \"../common.inc\"\n"},
            {"/p/common.inc", "  #pragma   thimsy_target   composition\n"},
    });
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/a.slangp", read) ==
                GammaShaderTarget::Composition);
}

TEST(ThimsyTarget, TheKeyBeatsThePragmaAndTheMenuBeatsBoth) {
    const auto read = files({
            {"/p/a.slangp", "thimsy_target = \"surface\"\nshaders = 1\nshader0 = one.slang\n"},
            {"/p/one.slang", "#pragma thimsy_target composition\n"},
    });
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/a.slangp", read) == GammaShaderTarget::Surface);
    EXPECT_TRUE(thimsytarget::resolveTarget("composition", "/p/a.slangp", read) ==
                GammaShaderTarget::Composition);
    // Anything else in the menu's property is no choice.
    EXPECT_TRUE(thimsytarget::resolveTarget("bogus", "/p/a.slangp", read) ==
                GammaShaderTarget::Surface);
}

TEST(ThimsyTarget, ReferencesAndSharedStorage) {
    // The outer file's key wins over the pragma; passes come from the referenced preset; /sdcard
    // paths are read under /data/media/0.
    const auto read = files({
            {"/data/media/0/s/outer.slangp", "#reference \"inner/base.slangp\"\n"},
            {"/data/media/0/s/inner/base.slangp",
             "thimsy_target = composition\nshaders = 1\nshader0 = p.slang\n"},
            {"/data/media/0/s/inner/p.slang", "#pragma thimsy_target surface\n"},
    });
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/sdcard/s/outer.slangp", read) ==
                GammaShaderTarget::Composition);
}

TEST(ThimsyTarget, ACycleOfReferencesEnds) {
    const auto read = files({{"/p/a.slangp", "#reference \"b.slangp\"\n"},
                             {"/p/b.slangp", "#reference \"a.slangp\"\n"}});
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/a.slangp", read) == GammaShaderTarget::Surface);
}

TEST(ThimsyTarget, EachFileIsReadOnce) {
    // A preset referencing itself four times (or a pass including one file many times) read
    // fan-out-to-the-depth files, on SurfaceFlinger's thread; now each file once.
    int reads = 0;
    const auto tree = files({{"/p/a.slangp", "#reference \"a.slangp\"\n#reference \"a.slangp\"\n"
                                             "#reference \"a.slangp\"\n#reference \"a.slangp\"\n"},
                             {"/p/x.slang", "#include \"c.inc\"\n#include \"c.inc\"\n#include \"c.inc\"\n"},
                             {"/p/c.inc", "#include \"c.inc\"\n#include \"c.inc\"\n"},
                             {"/p/b.slangp", "shaders = 2\nshader0 = x.slang\nshader1 = x.slang\n"}});
    const thimsytarget::ReadFile counted = [&](const std::string& path, std::string* text) {
        reads++;
        return tree(path, text);
    };
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/a.slangp", counted) == GammaShaderTarget::Surface);
    EXPECT_EQ(reads, 1);
    reads = 0;
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/b.slangp", counted) == GammaShaderTarget::Surface);
    EXPECT_EQ(reads, 3);   // the preset, x.slang, c.inc
}

TEST(ThimsyTarget, AHugePassCountIsABrokenFileNotAnAllocation) {
    const auto read = files({{"/p/a.slangp", "shaders = 2000000000\nshader0 = one.slang\n"},
                             {"/p/one.slang", "#pragma thimsy_target composition\n"}});
    EXPECT_TRUE(thimsytarget::resolveTarget("", "/p/a.slangp", read) == GammaShaderTarget::Composition);
}

TEST(ThimsyTarget, ACustomPresetOnTheGameIsASurfaceShader) {
    base::SetProperty("persist.gammaos.shader.enable", "true");
    base::SetProperty("persist.gammaos.shader.type", "custom-vk");
    base::SetProperty("persist.gammaos.shader.custom.preset", "");
    base::SetProperty("persist.gammaos.shader.custom.target", "surface");
    base::SetProperty("persist.gammaos.shader.custom.crop", "8x7");
    auto shader = gammaSurfaceShader();
    ASSERT_TRUE(shader.has_value());
    EXPECT_TRUE(shader->kind == GammaSurfaceKind::Custom);
    EXPECT_TRUE(shader->crop == GammaCrop::k8x7);
    EXPECT_FALSE(gammaSurfaceCrop().has_value());
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Surface);
    EXPECT_EQ(base::GetProperty("sys.gammaos.shader.custom.target_now", ""), "surface");
    base::SetProperty("persist.gammaos.shader.custom.target", "composition");
    EXPECT_FALSE(gammaSurfaceShader().has_value());
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Composition);
    EXPECT_EQ(base::GetProperty("sys.gammaos.shader.custom.target_now", ""), "composition");
    base::SetProperty("persist.gammaos.shader.custom.target", "");
    base::SetProperty("persist.gammaos.shader.custom.crop", "");
    shader = gammaSurfaceShader();
    ASSERT_TRUE(shader.has_value());  // no preset says otherwise: surface
    EXPECT_TRUE(shader->crop == GammaCrop::kNone);
    base::SetProperty("persist.gammaos.shader.enable", "false");
}

// --- A preset whose path is too long for the property (gs_preset_value_is_file) -----------------

// A folder with a .params in it, gone with the test.
struct ParamsDir {
    std::string root;
    ParamsDir() {
        char t[] = "/tmp/thimsy-preset-path-XXXXXX";
        const char* made = mkdtemp(t);
        root = made ? made : "";
        mkdir((root + "/.params").c_str(), 0700);
    }
    ~ParamsDir() {
        for (char c = 'a'; c <= 'f'; c++) unlink(file(c).c_str());
        unlink((root + "/long.slangp").c_str());
        rmdir((root + "/.params").c_str());
        rmdir(root.c_str());
    }
    std::string file(char c) const { return root + "/.params/" + std::string(32, c) + ".path"; }
    void put(const std::string& path, const std::string& text) const {
        std::ofstream(path, std::ios::binary) << text;
    }
};

TEST(ThimsyPresetPath, AnyOtherValueIsThePathItself) {
    const ParamsDir dir;
    const std::string hex(32, 'a'), params = dir.root + "/.params/";
    // Files are there under these names, and still not followed.
    for (const std::string& v :
         {params + hex + ".slangp", params + std::string(32, 'A') + ".path", params + hex + "a.path"}) {
        dir.put(v, "/followed.slangp\n");
        EXPECT_EQ(thimsytarget::presetPathOf(v), v);
        unlink(v.c_str());
    }
    for (const std::string& v : {std::string(), std::string("/data/media/0/GammaShader/crt.slangp"),
                                 "/GammaShader/" + hex + ".path", ".params/" + hex + ".path"}) {
        EXPECT_EQ(thimsytarget::presetPathOf(v), v);
    }
}

TEST(ThimsyPresetPath, ALongPathIsTheLineOfItsFile) {
    const ParamsDir dir;
    const std::string preset = "/data/media/0/GammaShader/" + std::string(200, 'x') + ".slangp";
    dir.put(dir.file('a'), preset + "\n");
    EXPECT_EQ(thimsytarget::presetPathOf(dir.file('a')), preset);
    // Read once: the frames after it don't open it again.
    unlink(dir.file('a').c_str());
    EXPECT_EQ(thimsytarget::presetPathOf(dir.file('a')), preset);
    // Another preset is picked.
    dir.put(dir.file('b'), "/b.glslp\n");
    EXPECT_EQ(thimsytarget::presetPathOf(dir.file('b')), "/b.glslp");
}

TEST(ThimsyPresetPath, AFileThatIsNotOneLineIsTheValueItselfUntilItIs) {
    // Never "": the Vulkan chain then looks for a preset of its own.
    const ParamsDir dir;
    const std::string value = dir.file('c');
    EXPECT_EQ(thimsytarget::presetPathOf(value), value);  // not there: storage still locked
    for (const std::string& text : {std::string(), std::string("\n"), std::string("/c.slangp"),
                                    std::string("c.slangp\n"), std::string("/c.slangp\n/d.slangp\n")}) {
        dir.put(value, text);
        EXPECT_EQ(thimsytarget::presetPathOf(value), value) << text;
    }
    dir.put(value, "/c.slangp\n");
    EXPECT_EQ(thimsytarget::presetPathOf(value), "/c.slangp");
}

TEST(ThimsyPresetPath, TheTargetIsReadFromThePresetTheFileNames) {
    const ParamsDir dir;
    dir.put(dir.root + "/long.slangp", "thimsy_target = composition\n");
    dir.put(dir.file('d'), dir.root + "/long.slangp\n");
    base::SetProperty("persist.gammaos.shader.custom.target", "");
    base::SetProperty("persist.gammaos.shader.custom.preset", dir.file('d'));
    EXPECT_TRUE(gammaCustomTarget() == GammaShaderTarget::Composition);
    base::SetProperty("persist.gammaos.shader.custom.preset", "");
    EXPECT_TRUE(gammaCustomTarget() == GammaShaderTarget::Surface);
}

TEST(ThimsyPresetPath, NanoIsToldWhichEnginesFollowTheFile) {
    base::SetProperty("persist.gammaos.shader.enable", "true");
    base::SetProperty("persist.gammaos.shader.custom.preset", "");
    for (const auto& [type, said] :
         {std::pair{"custom-gl", "1"}, std::pair{"custom", "0"}, std::pair{"custom-vk", "1"}}) {
        base::SetProperty("persist.gammaos.shader.type", type);
        gammaSurfaceShader();
        EXPECT_EQ(base::GetProperty("sys.gammaos.shader.preset_files", ""), said) << type;
    }
    base::SetProperty("persist.gammaos.shader.enable", "false");
    base::SetProperty("persist.gammaos.shader.type", "");
}

}  // namespace
}  // namespace android::renderengine
