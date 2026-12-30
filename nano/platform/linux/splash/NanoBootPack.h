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
// The boot screen's picture ready made (Linux): what NanoBootArt draws, drawn once on the build
// machine (nano_bootpack_tool.cpp) for one screen size, with each status line in each language, so
// thimsy-splash and Nano's first frame show it with neither FreeType nor the SVG parser, a few
// milliseconds after they start. Nothing here allocates per pixel or reads outside the pack.
//
// The file, little endian:
//   0   "THBP", u16 version (1), u16 count, u16 width, u16 height, u8 r, g, b (the background), u8 0
//   16  the base picture's box: u16 x, y, w, h, u32 offset (w * h * 3 bytes, RGB); all outside it is
//       the background
//   28  count entries of 44 bytes: char key[16], char lang[16] (both NUL padded), u16 x, y, w, h,
//       u32 offset (w * h bytes, the white text's coverage)
// The language is a translation file's code (NanoLocaleCode.h: "en", "zh-tw", "he").
//
// Not in Android.bp: Android draws the picture itself (NanoBootScreen.cpp, nano-bootlogo).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nanoboot {

// A rectangle of pixels in a frame.
struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
};

// 32-bit pixels, 0xXXRRGGBB in memory order B, G, R, X (DRM_FORMAT_XRGB8888: the framebuffer's and
// Nano's own buffers').
struct Surface {
    void* pixels = nullptr;
    int w = 0, h = 0;    // as the panel scans it
    size_t pitch = 0;    // bytes a row
};

class BootPack {
 public:
    // Takes the file's bytes. False, with the pack empty, when they are not a whole, sound pack.
    bool parse(std::vector<uint8_t> bytes);
    bool load(const std::string& path);   // at most kMaxBytes
    bool ok() const { return !data_.empty(); }

    int width() const { return w_; }
    int height() const { return h_; }

    // Whether the pack has a line of its own for this language (not the English one).
    bool has(const std::string& key, const std::string& lang) const;

    // The picture with the status line `key` (its English when the language has none; no line for an
    // unknown key), centred on the background. `rotation` is the panel's, 0, 90, 180 or 270: the
    // buffer is the picture turned clockwise by it (libthimsy-plane's panel_rotation.txt). Any other
    // value counts as 0. A pack that is not ok() paints the plain background.
    void paint(const Surface& s, int rotation, const std::string& key, const std::string& lang) const;

    // Only the status line, over a picture paint() made with the same surface and turn; the pixels
    // touched, in the buffer's own coordinates.
    Box paintStatus(const Surface& s, int rotation, const std::string& key, const std::string& lang) const;

    // For the start system's screen (StartScreen.h), over what is there already: a status line moved by
    // dx, dy, and a plain rectangle, both in the picture's coordinates and kept inside the surface.
    // Where a line stands; an empty box for one that is not there (the English one for its language).
    Box boxOf(const std::string& key, const std::string& lang) const;
    void overlay(const Surface& s, int rotation, const std::string& key, const std::string& lang, int dx, int dy) const;
    void fill(const Surface& s, int rotation, const Box& area, const uint8_t rgb[3]) const;

    static constexpr size_t kMaxBytes = 16u << 20;
    static constexpr uint32_t kBackground = 0xFF1A1A2Eu;   // NanoBootArt's, for a pack that is not there

 private:
    struct Strip {
        std::string key, lang;
        Box box;
        uint32_t offset = 0;
    };
    const Strip* find(const std::string& key, const std::string& lang) const;
    void compose(const Surface& s, int rotation, const Box& area, const Strip* strip) const;

    std::vector<uint8_t> data_;
    int w_ = 0, h_ = 0;
    uint8_t bg_[3] = {0x1a, 0x1a, 0x2e};
    Box base_;
    uint32_t baseOffset_ = 0;
    std::vector<Strip> strips_;
    Box band_;   // every status line's box together
};

// The writer, for the tool and the tests: the same layout from drawn pictures.
class BootPackWriter {
 public:
    BootPackWriter(int w, int h, const uint8_t background[3]);
    // The whole frame as RGBA (NanoBootArt renderBase); only the part that is not the background is kept.
    void base(const std::vector<uint8_t>& rgba);
    // One line: its coverage, w * h bytes. False when it does not fit the frame or a name is too long.
    bool strip(const std::string& key, const std::string& lang, const Box& box, const std::vector<uint8_t>& coverage);
    std::vector<uint8_t> bytes() const;

 private:
    struct Entry {
        std::string key, lang;
        Box box;
        std::vector<uint8_t> a;
    };
    int w_, h_;
    uint8_t bg_[3];
    Box base_;
    std::vector<uint8_t> baseRgb_;
    std::vector<Entry> strips_;
};

}  // namespace nanoboot
