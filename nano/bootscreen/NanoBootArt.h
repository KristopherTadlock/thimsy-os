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

// The boot screen's picture: the title and the logo centred in the frame, and a status line, drawn for any screen size from the vector logo and the font. Nano draws it on the device
// (NanoBootScreen.cpp) and the host tool nano-bootlogo draws the same picture, without a status,
// for the bootloader's logo partition, so the bootloader's picture turns into Nano's unchanged.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct FT_FaceRec_;   // FreeType's FT_Face

namespace nanoboot {

// The further fonts of a program that reads them in the background (Nano, NanoFontSet.h), lent for a line of text.
// Drawing then waits for no storage; a line with a letter that is not here yet is drawn again later.
struct FontLender {
    enum class Lent {
        No,      // this font does not have the letter
        Here,    // *face draws it; its size is whatever it was last given
        Waits,   // it is being read
        Gap,     // it has been waited for long enough: a space for now
    };
    virtual ~FontLender() = default;
    virtual Lent borrow(const std::string& path, uint32_t cp, FT_FaceRec_** face) = 0;
    virtual Lent missing(const std::string& path, uint32_t cp) = 0;   // FT_Load_Glyph has failed for it
    virtual void drawn(uint32_t cp) = 0;                              // it has drawn the letter
};

struct Art {
    std::string svgPath;    // the logo
    std::string fontPath;   // the text's font
    std::vector<std::string> fallbackFonts;   // for the characters it lacks (the status line's languages)
    int cjkFace = 0;        // the face of the .ttc among them, for the status line's language (NanoCjkFace.h)
    std::shared_ptr<const std::vector<uint8_t>> fontBytes;   // fontPath's file, where it is in memory; may be null
    FontLender* lender = nullptr;                            // the fallbacks come from it
    std::string title = "Thimsy";
    uint8_t background[3] = {0x1a, 0x1a, 0x2e};   // Nano's "Midnight" (Background Colour presets)
};

struct Layout {   // in pixels of a w x h frame
    int w = 0, h = 0;
    float logoScale = 0;                 // SVG units -> pixels
    int logoX = 0, logoY = 0;            // where the SVG's origin lands
    int logoW = 0, logoH = 0;            // the logo's drawn box
    int logoLeft = 0, logoTop = 0;
    float titlePx = 0, statusPx = 0;
    int titleBase = 0, statusBase = 0;   // text baselines
};

// The frame's layout. False when the logo cannot be read.
bool layout(const Art& art, int w, int h, Layout* out);

// The whole frame as RGBA (w x h, opaque): the background, the title and the logo.
bool renderBase(const Art& art, int w, int h, std::vector<uint8_t>* rgba);

// A line of text, centred: its RGBA pixels (white, alpha = coverage) and where they go in the
// frame. Empty when the text is empty or the font cannot be read.
// unfinished: a letter of it is not here yet (Art::lender). The line is empty, or has a space for the letter once
// that has been waited for long enough, and is to be made again when letters come.
struct Line { int x = 0, y = 0, w = 0, h = 0; std::vector<uint8_t> rgba; bool unfinished = false; };
Line renderStatus(const Art& art, int w, int h, const std::string& text);

}  // namespace nanoboot
