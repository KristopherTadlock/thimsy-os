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
// thimsy-splash's decisions (splash/SplashCore.h), over files and a clock of the test's.
#include "splash/SplashCore.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "compat_test_util.h"

using namespace nanosplash;

namespace {

constexpr uint32_t kBgPx = 0xFF1A1A2Eu, kWhite = 0xFFFFFFFFu;

// A 16 x 2 picture whose line's only pixel says which text shows: x per key and language, y 1.
int xOf(const std::string& key, const std::string& lang) {
    const std::vector<std::string> keys = {"starting", "storage-check", "services", "failed"};
    for (size_t i = 0; i < keys.size(); i++)
        if (keys[i] == key) return (int)i * 2 + (lang == "zh-tw" ? 1 : 0);
    return -1;
}

class SplashTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        StoreTest::SetUp();
        const uint8_t bg[3] = {0x1a, 0x1a, 0x2e};
        nanoboot::BootPackWriter w(16, 2, bg);
        for (const char* key : {"starting", "storage-check", "services", "failed"})
            for (const char* lang : {"en", "zh-tw"}) {
                if (std::string(key) == "storage-check" && std::string(lang) != "en") continue;
                ASSERT_TRUE(w.strip(key, lang, nanoboot::Box{xOf(key, lang), 1, 1, 1}, {255}));
            }
        ASSERT_TRUE(pack.parse(w.bytes()));
        paths.status = dir_ / "status";
        paths.lang = dir_ / "lang";
        paths.menuShown = dir_ / "menu_shown";
        paths.persist = dir_ / "settings.props";   // not StoreTest's own store
        nanoboot::Surface s;
        s.pixels = px.data();
        s.w = 16;
        s.h = 2;
        s.pitch = 64;
        Splash::Out out;
        out.show = [this](int y, int rows) {
            shows.push_back({y, rows});
            shown = px;
        };
        out.backlight = [this](int level) { levels.push_back(level); };
        splash.reset(new Splash(paths, &pack, s, 0, out));
    }
    void put(const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "w");
        ASSERT_TRUE(f != nullptr) << path;
        fputs(text.c_str(), f);
        fclose(f);
    }
    // The text on the panel: "key/lang", "" for none, "black" for a cleared panel.
    std::string text() const {
        if (shown.empty()) return "";
        if (shown[0] == 0) return "black";
        for (const char* key : {"starting", "storage-check", "services", "failed"})
            for (const char* lang : {"en", "zh-tw"})
                if (shown[16 + (size_t)xOf(key, lang)] == kWhite) return std::string(key) + "/" + lang;
        return "none";
    }
    std::vector<uint32_t> px = std::vector<uint32_t>(32, 0), shown;
    std::vector<std::pair<int, int>> shows;
    std::vector<int> levels;
    nanoboot::BootPack pack;
    Paths paths;
    std::unique_ptr<Splash> splash;
};

}  // namespace

TEST(SplashRules, TheBrightnessNanoWillSet) {
    EXPECT_EQ(brightnessFrom(""), 128);
    EXPECT_EQ(brightnessFrom("persist.sys.locale=de-DE\npersist.gammaos.nano.brightness=200\n"), 200);
    EXPECT_EQ(brightnessFrom("persist.gammaos.nano.brightness=3"), 3);     // dim on purpose: as it is
    EXPECT_EQ(brightnessFrom("persist.gammaos.nano.brightness=255\n"), 255);
    for (const char* bad : {"0", "256", "", "-5", "12x", "99999999999"})
        EXPECT_EQ(brightnessFrom(std::string("persist.gammaos.nano.brightness=") + bad + "\n"), 128) << bad;
    EXPECT_EQ(brightnessFrom("persist.gammaos.nano.brightness_step=9\n"), 128);
    EXPECT_EQ(brightnessFrom("persist.gammaos.nano.brightness=10\npersist.gammaos.nano.brightness=20\n"), 20);
}

TEST(SplashRules, ThePanelFromDeviceJson) {
    EXPECT_FALSE(panelFrom("").named);
    EXPECT_FALSE(panelFrom("{\"id\":\"x\"}").named);
    EXPECT_FALSE(panelFrom("{\"panel\":3}").named);
    EXPECT_TRUE(panelFrom("{\"panel\":{\"width\":480,\"height\":640,\"rotation\":90}}").named);
    EXPECT_EQ(panelFrom("{\"panel\":{\"rotation\":90}}").rotation, 90);
    EXPECT_EQ(panelFrom("{\"panel\":{\"rotation\":45}}").rotation, 0);
    EXPECT_EQ(panelFrom("{\"panel\":{}}").rotation, 0);
}

TEST(SplashRules, ThePixels) {
    EXPECT_TRUE(pixelsFit(32, 16, 8, 0));
    EXPECT_FALSE(pixelsFit(16, 11, 5, 0));
    EXPECT_FALSE(pixelsFit(32, 0, 8, 16));
}

TEST_F(SplashTest, TheSavedBrightnessComesBeforeThePicture) {
    put(paths.status, "starting\n");
    EXPECT_TRUE(splash->tick(1000));
    EXPECT_TRUE(splash->tick(1100));
    EXPECT_TRUE(shows.empty());            // the data partition is not mounted yet
    put(paths.persist, "persist.gammaos.nano.brightness=40\n");
    EXPECT_TRUE(splash->tick(1150));
    EXPECT_EQ(levels, std::vector<int>{40});
    EXPECT_EQ(text(), "starting/en");
    EXPECT_EQ(shows, (std::vector<std::pair<int, int>>{{0, 2}}));
}

TEST_F(SplashTest, ThePictureDoesNotWaitLongForTheBrightness) {
    EXPECT_TRUE(splash->tick(1000));
    EXPECT_TRUE(splash->tick(1299));
    EXPECT_TRUE(shows.empty());
    EXPECT_TRUE(splash->tick(1300));        // a slow card: at the kernel's level
    EXPECT_EQ(text(), "starting/en");
    EXPECT_TRUE(levels.empty());
    put(paths.persist, "persist.gammaos.nano.brightness=40\n");
    EXPECT_TRUE(splash->tick(5000));        // and at the saved one as soon as it can be read
    EXPECT_EQ(levels, std::vector<int>{40});
}

TEST_F(SplashTest, NoSettingsMeansNanosDefaultBrightness) {
    put(paths.lang, "\n");   // the first start: S00base is through with the settings, and there are none
    EXPECT_TRUE(splash->tick(1000));
    EXPECT_EQ(levels, std::vector<int>{128});
    EXPECT_EQ(text(), "starting/en");
}

TEST_F(SplashTest, AFactoryResetTakesTheBrightnessWithIt) {
    put(paths.persist, "persist.gammaos.nano.brightness=40\n");
    EXPECT_TRUE(splash->tick(1000));
    unlink(paths.persist.c_str());
    put(paths.lang, "\n");
    EXPECT_TRUE(splash->tick(1050));
    EXPECT_TRUE(splash->tick(1100));
    EXPECT_EQ(levels, (std::vector<int>{40, 128}));
}

TEST_F(SplashTest, TheStatusAndTheLanguageFollowTheScripts) {
    put(paths.persist, "");
    put(paths.status, "storage-check\n");
    EXPECT_TRUE(splash->tick(1000));
    EXPECT_EQ(text(), "storage-check/en");
    put(paths.status, "");                   // the shell cuts the file before it writes: no change
    EXPECT_TRUE(splash->tick(1050));
    EXPECT_EQ(shows.size(), 1u);
    put(paths.status, "services\n");
    EXPECT_TRUE(splash->tick(1100));
    EXPECT_EQ(text(), "services/en");
    EXPECT_EQ(shows.back(), (std::pair<int, int>{1, 1}));   // only the line's rows
    put(paths.lang, "zh-Hant-TW\n");
    EXPECT_TRUE(splash->tick(1150));
    EXPECT_EQ(text(), "services/zh-tw");
    EXPECT_TRUE(splash->tick(1200));
    EXPECT_EQ(shows.size(), 3u);             // nothing changed: nothing written
}

TEST_F(SplashTest, TheMenusFirstFrameEndsItInBlack) {
    put(paths.persist, "");
    put(paths.status, "services\n");
    EXPECT_TRUE(splash->tick(1000));
    put(paths.menuShown, "0");
    EXPECT_TRUE(splash->tick(1050));
    EXPECT_EQ(text(), "services/en");
    put(paths.menuShown, "1");
    EXPECT_FALSE(splash->tick(1100));
    EXPECT_EQ(text(), "black");
}

TEST_F(SplashTest, AMinuteWithoutTheMenuSaysSoAndALateMenuStillEndsIt) {
    put(paths.persist, "");
    put(paths.status, "storage-check\n");
    EXPECT_TRUE(splash->tick(0));
    EXPECT_TRUE(splash->tick(300000));       // a long check is not a failure
    EXPECT_EQ(text(), "storage-check/en");
    put(paths.status, "services\n");
    EXPECT_TRUE(splash->tick(300050));
    EXPECT_TRUE(splash->tick(360049));
    EXPECT_EQ(text(), "services/en");
    EXPECT_TRUE(splash->tick(360050));
    EXPECT_EQ(text(), "failed/en");
    EXPECT_TRUE(splash->tick(900000));       // it stays
    EXPECT_EQ(text(), "failed/en");
    put(paths.menuShown, "1");
    EXPECT_FALSE(splash->tick(900250));
    EXPECT_EQ(text(), "black");
}

TEST_F(SplashTest, NothingPlantedInTheConfigFolderHoldsIt) {
    ASSERT_EQ(mkfifo(paths.persist.c_str(), 0600), 0);
    put(paths.lang, "de-DE\n");
    EXPECT_TRUE(splash->tick(1000));         // returns: the FIFO is not waited for
    EXPECT_EQ(levels, std::vector<int>{128});
    unlink(paths.persist.c_str());
    put(dir_ / "other", "persist.gammaos.nano.brightness=9\n");
    ASSERT_EQ(symlink((dir_ / "other").c_str(), paths.persist.c_str()), 0);
    bool there = true;
    EXPECT_EQ(readSmall(paths.persist, 4096, &there), "");
    EXPECT_FALSE(there);
    put(dir_ / "big", std::string(5000, 'x'));
    EXPECT_EQ(readSmall(dir_ / "big", 4096), "");
}
