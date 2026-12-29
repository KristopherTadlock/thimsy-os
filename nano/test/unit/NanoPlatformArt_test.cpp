/*
 * Copyright (C) 2026 GammaOS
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

// NanoPlatformArt.h: which picture a PortMaster port shows, from folders laid out as the ports' are.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "NanoAtomicFile.h"
#include "NanoPlatformArt.h"
#include "nano_test_util.h"

using android::platformart::Art;
using android::platformart::Finder;

namespace {

class PlatformArt : public ::testing::Test {
protected:
    void SetUp() override {
        root = nanotest::makeTempDir("platformart");
        ports = root + "/ports";
        folder("");
    }
    void folder(const std::string& name) { ASSERT_EQ(0, mkdir((ports + "/" + name).c_str(), 0755)) << name; }
    void file(const std::string& name, const std::string& text = "picture") {
        ASSERT_TRUE(android::atomicfile::writeFile(ports + "/" + name, text)) << name;
    }
    Art find(const std::string& script, const std::string& image) {
        return Finder(ports + "/gamelist.xml").find(ports + "/" + script, image);
    }
    std::string root, ports;
};

}  // namespace

TEST_F(PlatformArt, TheCoverThenTheListsPictureThenTheScreenshot) {
    folder("celeste");
    file("celeste/screenshot.jpg");
    EXPECT_EQ(ports + "/celeste/screenshot.jpg", find("Celeste.sh", "").cover);
    file("celeste/title.png");
    EXPECT_EQ(ports + "/celeste/title.png", find("Celeste.sh", "./celeste/title.png").cover);
    file("celeste/cover.png");
    // PortMaster's lists name the screenshot; the cover beside it is the box art all the same.
    const Art art = find("Celeste.sh", "./celeste/screenshot.jpg");
    EXPECT_EQ(ports + "/celeste/cover.png", art.cover);
    EXPECT_EQ(ports + "/celeste/screenshot.jpg", art.screenshot);
}

TEST_F(PlatformArt, AListThatNamesAMissingPictureOrNoneFallsBackToThePortsFolder) {
    folder("stardewvalley");
    file("stardewvalley/screenshot.png");
    const std::string shot = ports + "/stardewvalley/screenshot.png";
    EXPECT_EQ(shot, find("Stardew Valley.sh", "./stardewvalley/gone.png").cover);
    EXPECT_EQ(shot, find("Stardew Valley.sh", "./elsewhere/gone.png").cover);
    EXPECT_EQ(shot, find("Stardew Valley.sh", "").cover);
    // A folder with another name than the script's, found by the picture the list names in it.
    EXPECT_EQ(shot, find("SV.sh", "./stardewvalley/gone.png").cover);
    EXPECT_EQ("", find("SV.sh", "").cover);
    EXPECT_EQ("", find("!!!.sh", "").cover);   // nothing to match by
}

TEST_F(PlatformArt, AnEmptyFileOrAFolderIsNoPicture) {
    folder("celeste");
    folder("celeste/cover.png");
    file("celeste/cover.jpg", "");
    file("celeste/screenshot.png");
    EXPECT_EQ(ports + "/celeste/screenshot.png", find("Celeste.sh", "./celeste/cover.jpg").cover);
}

TEST_F(PlatformArt, NothingOutsideThePortsFolder) {
    ASSERT_TRUE(android::atomicfile::writeFile(root + "/cover.png", "private"));
    folder("celeste");
    for (const std::string& image : {std::string("../cover.png"), std::string("./celeste/../../cover.png"),
                                     root + "/cover.png", ports + "/../cover.png", std::string("/"), std::string("..")})
        EXPECT_EQ("", find("Celeste.sh", image).cover) << image;
    // A link in the port's folder that leads out, and a port's folder that is one.
    ASSERT_EQ(0, symlink((root + "/cover.png").c_str(), (ports + "/celeste/cover.png").c_str()));
    ASSERT_EQ(0, symlink(root.c_str(), (ports + "/linked").c_str()));
    EXPECT_EQ("", find("Celeste.sh", "").cover);
    EXPECT_EQ("", find("Celeste.sh", "./celeste/cover.png").cover);
    EXPECT_EQ("", find("Linked.sh", "").cover);
    // A game of another folder is not this list's.
    EXPECT_EQ("", Finder(ports + "/gamelist.xml").find(root + "/Celeste.sh", "").cover);
}

TEST_F(PlatformArt, TheFolderMayBeReachedByALink) {   // /roms/ports is a link to /storage/ports
    folder("celeste");
    file("celeste/cover.png");
    const std::string link = root + "/link";
    ASSERT_EQ(0, symlink(ports.c_str(), link.c_str()));
    Finder finder(link + "/gamelist.xml");
    for (const std::string& image : {std::string("./celeste/cover.png"), ports + "/celeste/cover.png",
                                     link + "/celeste/cover.png"})
        EXPECT_EQ(link + "/celeste/cover.png", finder.find(link + "/Celeste.sh", image).cover) << image;
}

TEST_F(PlatformArt, AnUpdatedPictureIsNotTheOldOne) {
    folder("celeste");
    file("celeste/cover.png");
    const Art before = find("Celeste.sh", "");
    EXPECT_TRUE(before == find("Celeste.sh", ""));
    file("celeste/cover.png", "another picture");   // a port's update, under the same name
    EXPECT_FALSE(before == find("Celeste.sh", ""));
    file("celeste/screenshot.png");
    EXPECT_EQ(before.cover, find("Celeste.sh", "").cover);
    EXPECT_FALSE(before.screenshot == find("Celeste.sh", "").screenshot);
}
