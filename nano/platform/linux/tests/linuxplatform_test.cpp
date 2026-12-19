/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The Linux platform's createPlatform() (LinuxPlatform.cpp), installed the way main_linux.cpp
// installs it, with NanoPlatform.cpp's install() and get(). The display's KMS binding
// (display/DisplayKms.cpp) needs NanoMenuDrm.cpp, so this program defines createKms() itself.

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "AudioPull.h"
#include "Launcher.h"
#include "NanoPlatform.h"
#include "display/Display.h"

namespace {

class NoKms : public nanolinux::display::Kms {
 public:
    void earlySplash(int) override {}
    void finishGpu() override {}
    bool active() const override { return false; }
    void setRotationDeg(int) override {}
    void setHomeTurnDeg(int) override {}
    void readPanelFlips(bool) override {}
    std::string panelOrientation() override { return ""; }
    void waitForFlips() override {}
    int disableOverlayPlanes() override { return 0; }
    void rememberInstallMatrix() override {}
    void rebuildMatrix() override {}
    void stop() override {}
    bool takeBack(int) override { return false; }
    void useOutput(const std::string&) override {}
    bool onOutput() const override { return false; }
    int fd() const override { return -1; }  // DISPLAY-2's colour, refresh lock and frame hook
    std::vector<LitCrtc> litCrtcs() const override { return {}; }
    void lockRefresh(uint32_t) override {}
    void setFrameHook(void (*)()) override {}
};

}  // namespace

std::unique_ptr<nanolinux::display::Kms> nanolinux::display::createKms() {
    return std::unique_ptr<Kms>(new NoKms);
}

// AudioAlsa.cpp needs alsa-lib's headers, which this build has not: its makeAudio() is stood in
// for by a PullAudio whose sink never opens (G7-audio).
std::unique_ptr<nanoplat::Audio> nanolinux::makeAudio() {
    return std::unique_ptr<nanoplat::Audio>(new PullAudio([](const nanoplat::AudioFormat&, int* error) {
        *error = -19;
        return std::unique_ptr<PcmSink>();
    }));
}

namespace {

TEST(LinuxPlatform, CreatesAndInstalls) {
    char arg0[] = "thimsy-nano";
    char* argv[] = {arg0, nullptr};
    nanoplat::PlatformArgs args;
    args.argc = 1;
    args.argv = argv;
    std::unique_ptr<nanoplat::Platform> platform = nanoplat::createPlatform(args);
    ASSERT_TRUE(platform != nullptr);
    EXPECT_TRUE(platform->volumes != nullptr);   // G7-volumes
    nanoplat::Platform* raw = platform.get();
    nanoplat::install(std::move(platform));
    EXPECT_TRUE(&nanoplat::get() == raw);
}

TEST(LinuxPlatform, WiresTheAudio) {
    std::unique_ptr<nanoplat::Platform> platform = nanoplat::createPlatform(nanoplat::PlatformArgs());
    ASSERT_TRUE(platform != nullptr);
    ASSERT_TRUE(platform->audio != nullptr);
    nanoplat::AudioFormat format;
    format.name = "Test";
    format.rate = 48000;
    format.channels = 2;
    EXPECT_TRUE(platform->audio->open(format, nullptr, nullptr) == nullptr);  // the stand-in's sink fails
}

TEST(LinuxPlatform, EachCallMakesItsOwn) {
    nanoplat::PlatformArgs args;
    std::unique_ptr<nanoplat::Platform> a = nanoplat::createPlatform(args);
    std::unique_ptr<nanoplat::Platform> b = nanoplat::createPlatform(args);
    ASSERT_TRUE(a != nullptr);
    ASSERT_TRUE(b != nullptr);
    EXPECT_TRUE(a.get() != b.get());
}

TEST(LinuxPlatform, HasEveryService) {
    nanoplat::PlatformArgs args;
    std::unique_ptr<nanoplat::Platform> p = nanoplat::createPlatform(args);
    ASSERT_TRUE(p != nullptr);
    EXPECT_TRUE(p->display != nullptr);
    // With no display found, the hand-off has nothing to release.
    EXPECT_EQ(p->display->startScanout(-1, false, nullptr), -1);
    EXPECT_FALSE(p->display->releaseForChild());
    // The launcher (G7-launch-b): Nano exits after a launch, as the firmware's; nothing is
    // running until a launch.
    ASSERT_TRUE(p->launcher != nullptr);
    EXPECT_TRUE(p->launcher->nanoExitsOnLaunch());
    EXPECT_TRUE(dynamic_cast<nanolinux::launcher::LinuxLauncher*>(p->launcher.get()) != nullptr);
    EXPECT_FALSE(p->launcher->childRunning());
    EXPECT_FALSE(p->launcher->pollChild().has_value());
    // G7-power: the power and the system actions (no lights HAL on Linux).
    ASSERT_TRUE(p->power != nullptr);
    EXPECT_FALSE(p->power->setBrightnessViaHal(10));
    EXPECT_TRUE(p->actions != nullptr);
    EXPECT_TRUE(p->input != nullptr);  // G7-input
    EXPECT_TRUE(p->pause != nullptr);  // W28-android-pause
    EXPECT_TRUE(p->pads != nullptr);  // W31-external-controllers
    ASSERT_TRUE(p->net != nullptr);  // G7-net
    p->net->autoEnableWifi();         // D30net remembers the radio: nothing to do
    ASSERT_TRUE(p->boot != nullptr);  // W6-boot: Nano always owns the boot screen
    EXPECT_TRUE(p->boot->nanoOwnsBootScreen());
    // W6-caps: only what Linux implements; the settings table fails closed.
    ASSERT_TRUE(p->caps != nullptr);
    EXPECT_FALSE(p->has(nanoplat::Cap::FactoryReset));
    EXPECT_FALSE(p->has(nanoplat::Cap::RebootAndroid));
    ASSERT_TRUE(p->settings != nullptr);
    EXPECT_TRUE(p->settings->supports(nanoplat::SettingSource::kProp, "persist.gammaos.nano.kiosk"));
    EXPECT_FALSE(p->settings->supports(nanoplat::SettingSource::kGlobal, "airplane_mode_on"));
    // The Wi-Fi switch through the platform's own actions (the Quick Menu's Wi-Fi row).
    EXPECT_TRUE(p->settings->supports(nanoplat::SettingSource::kGlobal, "wifi_on"));
    EXPECT_FALSE(p->settings->supports(nanoplat::SettingSource::kProp, "persist.gammaos.nano.unknown_row"));
    // W8-EMU: an emulator no definition names is never installed here (CU-EMU-DEFS-3: the answer
    // comes from the definitions; emulators_test covers the rest with a scratch root).
    ASSERT_TRUE(p->emulators != nullptr);
    EXPECT_FALSE(p->emulators->appInstalled("org.dolphinemu.dolphinemu"));
}

TEST(LinuxPlatform, HasIsFalseWithoutCapabilities) {
    nanoplat::Platform bare;   // no caps set
    EXPECT_FALSE(bare.has(nanoplat::Cap::Mtp));
}

// W26-shaders: the Global Shaders rows are offered once the image ships the plane hook and the
// built-in bundles (docs/linux/global-shaders.md 7); the shader status covers every custom type.
TEST(LinuxPlatform, GlobalShadersFollowWhatTheImageShips) {
    char dir[] = "/tmp/linuxplatform_test.XXXXXX";
    ASSERT_TRUE(mkdtemp(dir) != nullptr);
    const std::string base = dir;
    const std::string lib = base + "/libthimsy-plane.so";
    const std::string builtin = base + "/builtin";
    setenv("THIMSY_PLANE_LIB", lib.c_str(), 1);
    setenv("THIMSY_SHADERS_DIR", builtin.c_str(), 1);
    {
        std::unique_ptr<nanoplat::Platform> p = nanoplat::createPlatform(nanoplat::PlatformArgs());
        ASSERT_TRUE(p != nullptr);
        EXPECT_FALSE(p->has(nanoplat::Cap::GlobalShaders));  // neither is there
        EXPECT_TRUE(p->has(nanoplat::Cap::ShaderStatusEveryCustomType));
    }
    FILE* f = fopen(lib.c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    {
        std::unique_ptr<nanoplat::Platform> p = nanoplat::createPlatform(nanoplat::PlatformArgs());
        EXPECT_FALSE(p->has(nanoplat::Cap::GlobalShaders));  // the hook without the bundles
    }
    ASSERT_EQ(mkdir(builtin.c_str(), 0700), 0);
    ASSERT_EQ(mkdir((builtin + "/crt-simple").c_str(), 0700), 0);
    f = fopen((builtin + "/crt-simple/manifest").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    {
        std::unique_ptr<nanoplat::Platform> p = nanoplat::createPlatform(nanoplat::PlatformArgs());
        EXPECT_TRUE(p->has(nanoplat::Cap::GlobalShaders));
        EXPECT_FALSE(p->has(nanoplat::Cap::CustomShaders));  // no thimsy-shaderc marker (CU-W40-D6-3)
    }
    unlink((builtin + "/crt-simple/manifest").c_str());
    rmdir((builtin + "/crt-simple").c_str());
    rmdir(builtin.c_str());
    unlink(lib.c_str());
    rmdir(dir);
    unsetenv("THIMSY_PLANE_LIB");
    unsetenv("THIMSY_SHADERS_DIR");
}

}  // namespace
