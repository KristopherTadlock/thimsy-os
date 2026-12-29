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

// The Screenshot tile's writer (parity-09): Android's file name, the folder made, an opaque PNG
// libpng reads back with the same pixels, a same-name file replaced, and two writers of the same
// second each leaving a whole file.

#include "Screenshot.h"

#include <dirent.h>
#include <fcntl.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
namespace shot = nanolinux::screenshot;

namespace {

// A memfd of w x h RGBA8888, pixel (x,y) = {x, y, x+y, alpha}, stride w*4 + pad.
int pictureFd(uint32_t w, uint32_t h, uint32_t stride, uint8_t alpha = 255) {
    const int fd = memfd_create("shot-test", MFD_CLOEXEC);
    EXPECT_GE(fd, 0);
    EXPECT_EQ(ftruncate(fd, static_cast<off_t>(stride) * h), 0);
    void* map = mmap(nullptr, static_cast<size_t>(stride) * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    EXPECT_NE(map, MAP_FAILED);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* px = static_cast<uint8_t*>(map) + static_cast<size_t>(y) * stride + x * 4;
            px[0] = static_cast<uint8_t>(x);
            px[1] = static_cast<uint8_t>(y);
            px[2] = static_cast<uint8_t>(x + y);
            px[3] = alpha;
        }
    munmap(map, static_cast<size_t>(stride) * h);
    return fd;
}

// The PNG as RGBA8888 (an RGB file's pixels with 255 added); *type its colour type.
std::vector<uint8_t> readPng(const std::string& path, uint32_t* w, uint32_t* h, int* type = nullptr) {
    FILE* fp = fopen(path.c_str(), "rb");
    EXPECT_NE(fp, nullptr) << path;
    std::vector<uint8_t> px;
    if (fp == nullptr) return px;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png)) == 0) {
        png_init_io(png, fp);
        png_read_info(png, info);
        *w = png_get_image_width(png, info);
        *h = png_get_image_height(png, info);
        if (type != nullptr) *type = png_get_color_type(png, info);
        if (png_get_color_type(png, info) == PNG_COLOR_TYPE_RGB) png_set_filler(png, 0xff, PNG_FILLER_AFTER);
        png_read_update_info(png, info);
        px.resize(static_cast<size_t>(*w) * *h * 4);
        std::vector<png_bytep> rows(*h);
        for (uint32_t y = 0; y < *h; ++y) rows[y] = px.data() + static_cast<size_t>(y) * *w * 4;
        png_read_image(png, rows.data());
    }
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(fp);
    return px;
}

// The dot-files left in dir: a writer's temporary that was not renamed.
int dotFiles(const std::string& dir) {
    int n = 0;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return -1;
    while (struct dirent* e = readdir(d))
        if (e->d_name[0] == '.' && strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) n++;
    closedir(d);
    return n;
}

}  // namespace

TEST(Screenshot, TheNameIsAndroids) {
    setenv("TZ", "UTC0", 1);
    tzset();
    // 2026-12-20 14:03:44 UTC.
    EXPECT_EQ(shot::fileName(1797775424), "Screenshot_20261220_140344.png");
    setenv("TZ", "PST8PDT", 1);
    tzset();
    EXPECT_EQ(shot::fileName(1797775424), "Screenshot_20261220_060344.png");
}

TEST(Screenshot, SavesAPngAndReplacesTheSameName) {
    setenv("TZ", "UTC0", 1);
    tzset();
    ScratchDir dir;
    const std::string folder = dir.path() + "/Pictures/Screenshots";
    const uint32_t w = 8, h = 4, stride = w * 4 + 8;
    int fd = pictureFd(w, h, stride);
    ASSERT_TRUE(shot::save(fd, w, h, stride, folder, 1797775424));
    close(fd);
    const std::string path = folder + "/" + shot::fileName(1797775424);
    uint32_t rw = 0, rh = 0;
    int type = -1;
    const std::vector<uint8_t> px = readPng(path, &rw, &rh, &type);
    EXPECT_EQ(rw, w);
    EXPECT_EQ(rh, h);
    EXPECT_EQ(type, PNG_COLOR_TYPE_RGB);
    ASSERT_EQ(px.size(), static_cast<size_t>(w) * h * 4);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 0], 3);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 1], 2);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 2], 5);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 3], 255);
    // The same second again replaces the file, as screencap -p does; no temporary is left.
    fd = pictureFd(w, h, stride);
    ASSERT_TRUE(shot::save(fd, w, h, stride, folder, 1797775424));
    close(fd);
    struct stat st;
    EXPECT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_EQ(dotFiles(folder), 0);
    EXPECT_FALSE(shot::save(-1, w, h, stride, folder, 1797775424));
}

// A scanout's alpha is not the picture's: a frame whose 4th bytes are 0 still saves opaque, as
// Android's screencap of the composed display is.
TEST(Screenshot, TheFileIsOpaque) {
    setenv("TZ", "UTC0", 1);
    tzset();
    ScratchDir dir;
    const uint32_t w = 4, h = 3, stride = w * 4;
    const int fd = pictureFd(w, h, stride, 0);
    ASSERT_TRUE(shot::save(fd, w, h, stride, dir.path(), 1797775424));
    close(fd);
    uint32_t rw = 0, rh = 0;
    int type = -1;
    const std::vector<uint8_t> px = readPng(dir.path() + "/" + shot::fileName(1797775424), &rw, &rh, &type);
    EXPECT_EQ(type, PNG_COLOR_TYPE_RGB);
    ASSERT_EQ(px.size(), static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) EXPECT_EQ(px[i + 3], 255) << "pixel " << i / 4;
    EXPECT_EQ(px[(1 * w + 2) * 4 + 0], 2);
    EXPECT_EQ(px[(1 * w + 2) * 4 + 1], 1);
    EXPECT_EQ(px[(1 * w + 2) * 4 + 2], 3);
}

// The hook hands the picture over sealed against writing and resizing. A kernel before 6.7 refuses a
// shared map of it (this test fails there if save() asks for one), as the vendor kernels do.
TEST(Screenshot, ASealedPictureIsSaved) {
    setenv("TZ", "UTC0", 1);
    tzset();
    ScratchDir dir;
    const uint32_t w = 4, h = 3, stride = w * 4;
    const int fd = memfd_create("shot-sealed", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    ASSERT_GE(fd, 0);
    const std::vector<uint8_t> grey(static_cast<size_t>(stride) * h, 0x55);
    ASSERT_EQ(write(fd, grey.data(), grey.size()), static_cast<ssize_t>(grey.size()));
    ASSERT_EQ(fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL), 0);
    EXPECT_TRUE(shot::save(fd, w, h, stride, dir.path(), 1797775424));
    close(fd);
    uint32_t rw = 0, rh = 0;
    const std::vector<uint8_t> px = readPng(dir.path() + "/" + shot::fileName(1797775424), &rw, &rh);
    EXPECT_EQ(rw, w);
    EXPECT_EQ(rh, h);
    ASSERT_EQ(px.size(), grey.size());
    EXPECT_EQ(px[0], 0x55);
}

// Two writers of the same second (two quick taps) each write their own temporary file: the PNG
// that stays is whole, one of the two pictures, and no temporary is left.
TEST(Screenshot, TwoWritersOfTheSameSecondLeaveAWholeFile) {
    setenv("TZ", "UTC0", 1);
    tzset();
    ScratchDir dir;
    const uint32_t w = 256, h = 192, stride = w * 4;
    const int a = pictureFd(w, h, stride);
    const int b = pictureFd(w, h, stride);
    bool okA = false, okB = false;
    for (int round = 0; round < 8; ++round) {
        std::thread ta([&] { okA = shot::save(a, w, h, stride, dir.path(), 1797775424); });
        std::thread tb([&] { okB = shot::save(b, w, h, stride, dir.path(), 1797775424); });
        ta.join();
        tb.join();
        EXPECT_TRUE(okA) << "round " << round;
        EXPECT_TRUE(okB) << "round " << round;
        uint32_t rw = 0, rh = 0;
        const std::vector<uint8_t> px = readPng(dir.path() + "/" + shot::fileName(1797775424), &rw, &rh);
        ASSERT_EQ(rw, w);
        ASSERT_EQ(rh, h);
        ASSERT_EQ(px.size(), static_cast<size_t>(w) * h * 4);
        int bad = 0;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t* p = &px[(static_cast<size_t>(y) * w + x) * 4];
                if (p[0] != static_cast<uint8_t>(x) || p[1] != static_cast<uint8_t>(y) ||
                    p[2] != static_cast<uint8_t>(x + y) || p[3] != 255)
                    bad++;
            }
        EXPECT_EQ(bad, 0) << "round " << round;
        EXPECT_EQ(dotFiles(dir.path()), 0) << "round " << round;
    }
    close(a);
    close(b);
}

// PR 160 K2: a picture smaller than its own size says is refused, not read past its end.
TEST(Screenshot, AShortPictureIsRefused) {
    ScratchDir dir;
    const uint32_t w = 64, h = 64, stride = w * 4;
    const int fd = pictureFd(w, h, stride);
    ASSERT_EQ(ftruncate(fd, 4096), 0);
    EXPECT_FALSE(shot::save(fd, w, h, stride, dir.path(), 1797775424));
    EXPECT_EQ(dotFiles(dir.path()), 0);
    close(fd);
}

TEST(Screenshot, GoesOnTheCardAndElseInInternalStorage) {
    ScratchDir dir;
    const std::string card = dir / "card", own = dir / "own", name = "/" + shot::fileName(1000);
    ASSERT_EQ(0, mkdir(card.c_str(), 0755));
    EXPECT_EQ(shot::cardDir(""), "");
    EXPECT_EQ(shot::cardDir(card), card + "/Pictures/Screenshots");
    const int fd = pictureFd(4, 4, 16);
    EXPECT_TRUE(shot::saveInFirst(fd, 4, 4, 16, {shot::cardDir(card), own}, 1000));
    EXPECT_EQ(access((card + "/Pictures/Screenshots" + name).c_str(), F_OK), 0);
    EXPECT_NE(access(own.c_str(), F_OK), 0);
    // No card: "" is passed over. One that takes nothing (its name is a file here): the next folder.
    EXPECT_TRUE(shot::saveInFirst(fd, 4, 4, 16, {"", own}, 1000));
    EXPECT_EQ(access((own + name).c_str(), F_OK), 0);
    const std::string file = dir / "file", other = dir / "other";
    fclose(fopen(file.c_str(), "w"));
    EXPECT_TRUE(shot::saveInFirst(fd, 4, 4, 16, {file, other}, 1000));
    EXPECT_EQ(access((other + name).c_str(), F_OK), 0);
    EXPECT_FALSE(shot::saveInFirst(fd, 4, 4, 16, {"", file}, 1000));
    close(fd);
}

// The writer is root, and a game can make links on an ext4 card.
TEST(Screenshot, ALinkOnTheCardIsNotFollowed) {
    ScratchDir dir;
    const std::string card = dir / "card";
    ASSERT_EQ(0, mkdir(card.c_str(), 0755));
    ASSERT_EQ(0, symlink("/etc", (card + "/Pictures").c_str()));
    EXPECT_EQ(shot::cardDir(card), "");
    ASSERT_EQ(0, unlink((card + "/Pictures").c_str()));
    ASSERT_EQ(0, mkdir((card + "/Pictures").c_str(), 0755));
    ASSERT_EQ(0, symlink("/etc", (card + "/Pictures/Screenshots").c_str()));
    EXPECT_EQ(shot::cardDir(card), "");
}
