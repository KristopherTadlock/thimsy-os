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

// The boot screen's status line (bootscreen/NanoBootArt.h) with fonts that Nano lends: it reads no storage for a
// letter, is left out while one is on its way, and is the very line it is with the files once they are here.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "bootscreen/NanoBootArt.h"
#include "nano_test_font.h"
#include "nano_test_svgimpl.h"   // for NanoBootArt.cpp

namespace tf = nanotestfont;
using nanoboot::FontLender;

namespace {

const char kStatus[] = "Boot \xE4\xB8\x80\xE4\xB8\x82 up";   // 一 丂

// Nano's fonts, of which one has the letters.
struct Lender : FontLender {
    explicit Lender(const tf::Bytes& file) : bytes(file) {
        FT_Init_FreeType(&lib);
        FT_New_Memory_Face(lib, bytes.data(), (FT_Long)bytes.size(), 0, &face);
    }
    ~Lender() override {
        FT_Done_Face(face);
        FT_Done_FreeType(lib);
    }
    Lent borrow(const std::string& path, uint32_t cp, FT_FaceRec_** out) override {
        if (path != "/nowhere/cjk.ttc") return Lent::No;
        asked.insert(cp);
        *out = face;
        return FT_Get_Char_Index(face, cp) ? now : Lent::No;
    }
    Lent missing(const std::string&, uint32_t) override { return Lent::No; }
    void drawn(uint32_t cp) override { done.insert(cp); }

    const tf::Bytes bytes;
    FT_Library lib = nullptr;
    FT_Face face = nullptr;
    Lent now = Lent::Here;
    std::set<uint32_t> asked, done;
};

struct Boot {
    Boot() {
        char name[] = "/tmp/nanoboot-XXXXXX";
        dir = mkdtemp(name);
        std::ofstream(dir + "/logo.svg") << "<svg width=\"10\" height=\"10\" viewBox=\"0 0 10 10\">"
                                            "<rect x=\"2\" y=\"2\" width=\"6\" height=\"6\" fill=\"#fff\"/></svg>";
        write("/latin.ttf", latin);
        write("/cjk.ttf", cjk);
        art.svgPath = dir + "/logo.svg";
        art.fontPath = dir + "/latin.ttf";
    }
    ~Boot() {
        for (const char* f : {"/logo.svg", "/latin.ttf", "/cjk.ttf"}) unlink((dir + f).c_str());
        rmdir(dir.c_str());
    }
    void write(const std::string& name, const tf::Bytes& b) {
        std::ofstream(dir + name, std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size());
    }
    nanoboot::Line line(const nanoboot::Art& a) const { return nanoboot::renderStatus(a, 640, 480, kStatus); }
    // As the host tools draw it: from the files.
    nanoboot::Line fromFiles() const {
        nanoboot::Art a = art;
        a.fallbackFonts = {dir + "/cjk.ttf"};
        return line(a);
    }
    nanoboot::Art lent(Lender* l) const {
        nanoboot::Art a = art;
        a.fallbackFonts = {"/nowhere/other.ttf", "/nowhere/cjk.ttc"};
        a.lender = l;
        return a;
    }

    std::string dir;
    const tf::Bytes latin = tf::makeFont({}), cjk = tf::makeFont({{{{0x4E00, 0x4E10, 3}}}, 50, false, 0});
    nanoboot::Art art;
};

}  // namespace

TEST(NanoBootArt, LentLettersMakeTheLineTheFilesMake) {
    Boot b;
    const nanoboot::Line files = b.fromFiles();
    ASSERT_FALSE(files.rgba.empty());
    Lender l(b.cjk);
    const nanoboot::Line lent = b.line(b.lent(&l));
    EXPECT_FALSE(lent.unfinished);
    EXPECT_TRUE(lent.rgba == files.rgba);
    EXPECT_EQ(lent.x, files.x);
    EXPECT_EQ(lent.y, files.y);
    EXPECT_EQ(l.asked, (std::set<uint32_t>{0x4E00, 0x4E02}));
    EXPECT_EQ(l.done, l.asked);
}

TEST(NanoBootArt, ALineWaitsForItsLettersAndIsLeftOutWhole) {
    Boot b;
    Lender l(b.cjk);
    l.now = FontLender::Lent::Waits;
    nanoboot::Line line = b.line(b.lent(&l));
    EXPECT_TRUE(line.unfinished);
    EXPECT_TRUE(line.rgba.empty());
    EXPECT_TRUE(l.done.empty());
    l.now = FontLender::Lent::Here;
    line = b.line(b.lent(&l));
    EXPECT_FALSE(line.unfinished);
    EXPECT_TRUE(line.rgba == b.fromFiles().rgba);
}

TEST(NanoBootArt, ALineThatWaitedLongEnoughHasGapsAndIsMadeAgain) {
    Boot b;
    Lender l(b.cjk);
    l.now = FontLender::Lent::Gap;
    const nanoboot::Line line = b.line(b.lent(&l));
    EXPECT_TRUE(line.unfinished);
    EXPECT_FALSE(line.rgba.empty());
    EXPECT_FALSE(line.rgba == b.fromFiles().rgba);
}

TEST(NanoBootArt, TheLatinFontFromMemory) {
    Boot b;
    std::vector<uint8_t> file, memory;
    ASSERT_TRUE(nanoboot::renderBase(b.art, 640, 480, &file));
    nanoboot::Art a = b.art;
    a.fontPath = "/nowhere/latin.ttf";
    a.fontBytes = std::make_shared<std::vector<uint8_t>>(b.latin);
    ASSERT_TRUE(nanoboot::renderBase(a, 640, 480, &memory));
    EXPECT_TRUE(file == memory);
    const nanoboot::Line line = nanoboot::renderStatus(a, 640, 480, "Starting up");
    EXPECT_FALSE(line.unfinished);
    EXPECT_TRUE(line.rgba == nanoboot::renderStatus(b.art, 640, 480, "Starting up").rgba);
    EXPECT_FALSE(line.rgba.empty());
}
