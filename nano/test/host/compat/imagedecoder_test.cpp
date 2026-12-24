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

// android/imagedecoder.h: the library-independent parts always (format sniffing, header readers,
// resampling, EXIF orientation, argument checks, unsupported formats), and real decoding of small
// PNG and GIF fixtures when this build found libpng and giflib (skipped otherwise). The JPEG and WebP
// pictures are made here with the same libraries' encoders.

#include <android/bitmap.h>
#include <android/imagedecoder.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#if __has_include(<jpeglib.h>)
#include <jpeglib.h>
#endif
#if __has_include(<webp/encode.h>)
#include <webp/encode.h>
#endif

#include "compat_test_util.h"
#include "imagedecoder_internal.h"

using nanocompat::img::Format;
using nanocompat::img::Header;
using nanocompat::img::HeaderResult;

namespace {

// 2x2 RGBA PNG: (255,0,0,255) (0,255,0,128) / (0,0,255,0) (255,255,255,255).
const uint8_t kPng2x2[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d,
    0x24, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
    0x1f, 0x08, 0x1b, 0x18, 0xc0, 0x34, 0x10, 0x00, 0x00, 0x3f, 0xd7, 0x08, 0x79, 0x8f, 0x13, 0x8a,
    0x8a, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

// 2x2 GIF, two frames, looping forever: frame 1 red, green / blue, black for 100 ms; frame 2 paints
// (1,1) green for 200 ms (transparent index 3, 1x1 at 1,1).
const uint8_t kGif2Frames[] = {
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x02, 0x00, 0x02, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00,
    0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45, 0x54, 0x53,
    0x43, 0x41, 0x50, 0x45, 0x32, 0x2e, 0x30, 0x03, 0x01, 0x00, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x00,
    0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x00, 0x02, 0x04,
    0x04, 0x43, 0x71, 0x05, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x14, 0x00, 0x03, 0x00, 0x2c, 0x01, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x4c, 0x01, 0x00, 0x3b,
};

std::vector<uint8_t> bytes(std::initializer_list<int> list) {
    std::vector<uint8_t> v;
    for (int b : list) v.push_back(uint8_t(b));
    return v;
}

void append(std::vector<uint8_t>* v, const char* s) { v->insert(v->end(), s, s + strlen(s)); }

// A PNG signature and IHDR (and optionally a tRNS chunk); CRCs are not checked by the reader.
std::vector<uint8_t> pngHeader(int w, int h, int colourType, bool trns) {
    std::vector<uint8_t> v = bytes({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13});
    append(&v, "IHDR");
    for (int x : {w, h}) {
        v.push_back(uint8_t(x >> 24));
        v.push_back(uint8_t(x >> 16));
        v.push_back(uint8_t(x >> 8));
        v.push_back(uint8_t(x));
    }
    for (int b : {8, colourType, 0, 0, 0, 0, 0, 0, 0}) v.push_back(uint8_t(b));  // + CRC
    if (trns) {
        for (int b : {0, 0, 0, 6}) v.push_back(uint8_t(b));
        append(&v, "tRNS");
        for (int i = 0; i < 6 + 4; i++) v.push_back(0);
    }
    for (int b : {0, 0, 0, 0}) v.push_back(uint8_t(b));
    append(&v, "IDAT");
    return v;
}

// EXIF data of one entry: a TIFF header (42, the directory at 8), one entry (0x0112, SHORT, 1, the
// orientation), and no next directory.
std::vector<uint8_t> tiffWithOrientation(int orientation, bool little) {
    if (little) {
        return bytes({'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, orientation, 0, 0, 0,
                      0, 0, 0, 0});
    }
    return bytes({'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, orientation, 0, 0,
                  0, 0, 0, 0});
}

// SOI, an APP1 EXIF block with the orientation, then SOF0 of w x h.
std::vector<uint8_t> jpegHeader(int w, int h, int orientation, bool little = false) {
    std::vector<uint8_t> v = bytes({0xFF, 0xD8});
    if (orientation > 0) {
        std::vector<uint8_t> exif = bytes({'E', 'x', 'i', 'f', 0, 0});
        const std::vector<uint8_t> tiff = tiffWithOrientation(orientation, little);
        exif.insert(exif.end(), tiff.begin(), tiff.end());
        const size_t len = exif.size() + 2;
        for (int b : {0xFF, 0xE1, int(len >> 8), int(len & 0xFF)}) v.push_back(uint8_t(b));
        v.insert(v.end(), exif.begin(), exif.end());
    }
    for (int b : {0xFF, 0xC0, 0, 11, 8, h >> 8, h & 0xFF, w >> 8, w & 0xFF, 1, 1, 0x11, 0}) v.push_back(uint8_t(b));
    return v;
}

std::vector<uint8_t> webpHeader(const char* fourcc, std::vector<uint8_t> payload) {
    std::vector<uint8_t> v;
    append(&v, "RIFF");
    for (int b : {0, 0, 0, 0}) v.push_back(uint8_t(b));
    append(&v, "WEBP");
    append(&v, fourcc);
    for (int b : {int(payload.size()), 0, 0, 0}) v.push_back(uint8_t(b));
    v.insert(v.end(), payload.begin(), payload.end());
    return v;
}

HeaderResult header(const std::vector<uint8_t>& v, Header* h) {
    return nanocompat::img::readHeader(v.data(), v.size(), h);
}

}  // namespace

TEST(ImageSniff, Formats) {
    EXPECT_TRUE(nanocompat::img::sniff(kPng2x2, sizeof kPng2x2) == Format::Png);
    EXPECT_TRUE(nanocompat::img::sniff(kGif2Frames, sizeof kGif2Frames) == Format::Gif);
    const auto jpeg = jpegHeader(4, 4, 0);
    EXPECT_TRUE(nanocompat::img::sniff(jpeg.data(), jpeg.size()) == Format::Jpeg);
    const auto webp = webpHeader("VP8L", bytes({0x2F, 0, 0, 0, 0}));
    EXPECT_TRUE(nanocompat::img::sniff(webp.data(), webp.size()) == Format::Webp);
    const auto bmp = bytes({'B', 'M', 0, 0});
    EXPECT_TRUE(nanocompat::img::sniff(bmp.data(), bmp.size()) == Format::Bmp);
    std::vector<uint8_t> heic = bytes({0, 0, 0, 24});
    append(&heic, "ftypheic");
    heic.resize(24, 0);
    EXPECT_TRUE(nanocompat::img::sniff(heic.data(), heic.size()) == Format::Heif);
    std::vector<uint8_t> avif = bytes({0, 0, 0, 24});
    append(&avif, "ftypmif1");
    for (int b : {0, 0, 0, 0}) avif.push_back(uint8_t(b));
    append(&avif, "avif");
    avif.resize(24, 0);
    EXPECT_TRUE(nanocompat::img::sniff(avif.data(), avif.size()) == Format::Avif);
    const auto junk = bytes({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    EXPECT_TRUE(nanocompat::img::sniff(junk.data(), junk.size()) == Format::Unknown);
    EXPECT_STREQ(nanocompat::img::mimeType(Format::Webp), "image/webp");
}

TEST(ImageHeader, Png) {
    Header h;
    ASSERT_TRUE(nanocompat::img::readHeader(kPng2x2, sizeof kPng2x2, &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 2);
    EXPECT_EQ(h.height, 2);
    EXPECT_TRUE(h.hasAlpha);
    EXPECT_FALSE(h.animated);
    ASSERT_TRUE(header(pngHeader(640, 480, 2, false), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 640);
    EXPECT_FALSE(h.hasAlpha);  // RGB
    ASSERT_TRUE(header(pngHeader(640, 480, 2, true), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.hasAlpha);  // RGB with tRNS
    ASSERT_TRUE(header(pngHeader(16, 16, 4, false), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.hasAlpha);  // grey + alpha
    EXPECT_TRUE(nanocompat::img::readHeader(kPng2x2, 20, &h) == HeaderResult::Incomplete);
    EXPECT_TRUE(header(pngHeader(0, 5, 6, false), &h) == HeaderResult::Invalid);
}

TEST(ImageHeader, JpegWithOrientation) {
    Header h;
    ASSERT_TRUE(header(jpegHeader(300, 200, 0), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 300);
    EXPECT_EQ(h.height, 200);
    EXPECT_EQ(h.orientation, 1);
    EXPECT_FALSE(h.hasAlpha);
    ASSERT_TRUE(header(jpegHeader(300, 200, 3), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 300);
    EXPECT_EQ(h.orientation, 3);
    ASSERT_TRUE(header(jpegHeader(300, 200, 6), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 200);  // shown rotated: the sides swap, as AImageDecoder reports them
    EXPECT_EQ(h.height, 300);
    EXPECT_EQ(h.orientation, 6);
    auto cut = jpegHeader(300, 200, 6);
    cut.resize(cut.size() - 8);
    EXPECT_TRUE(header(cut, &h) == HeaderResult::Incomplete);
}

TEST(ImageHeader, Gif) {
    Header h;
    ASSERT_TRUE(nanocompat::img::readHeader(kGif2Frames, sizeof kGif2Frames, &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 2);
    EXPECT_EQ(h.height, 2);
    EXPECT_TRUE(h.animated);
    EXPECT_TRUE(h.hasAlpha);  // a transparent index, and a frame that leaves the canvas bare
    EXPECT_TRUE(nanocompat::img::readHeader(kGif2Frames, 10, &h) == HeaderResult::Incomplete);
}

TEST(ImageHeader, Webp) {
    Header h;
    // Lossy: frame tag, start code, 14-bit sizes.
    ASSERT_TRUE(header(webpHeader("VP8 ", bytes({0, 0, 0, 0x9D, 0x01, 0x2A, 0x40, 0x01, 0xF0, 0x00})), &h) ==
                HeaderResult::Ok);
    EXPECT_EQ(h.width, 320);
    EXPECT_EQ(h.height, 240);
    EXPECT_FALSE(h.hasAlpha);
    // Lossless: 0x2F, then 14 bits width - 1, 14 bits height - 1, the alpha bit.
    const uint32_t bits = (100 - 1) | ((50 - 1) << 14) | (1u << 28);
    ASSERT_TRUE(header(webpHeader("VP8L", bytes({0x2F, int(bits & 0xFF), int((bits >> 8) & 0xFF),
                                                 int((bits >> 16) & 0xFF), int(bits >> 24)})),
                       &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 100);
    EXPECT_EQ(h.height, 50);
    EXPECT_TRUE(h.hasAlpha);
    // Extended: flags (alpha, animation), 24-bit canvas sizes minus one.
    ASSERT_TRUE(header(webpHeader("VP8X", bytes({0x12, 0, 0, 0, 0x1F, 0x03, 0, 0x0F, 0, 0})), &h) ==
                HeaderResult::Ok);
    EXPECT_EQ(h.width, 800);
    EXPECT_EQ(h.height, 16);
    EXPECT_TRUE(h.hasAlpha);
    EXPECT_TRUE(h.animated);
    EXPECT_TRUE(header(webpHeader("VP8Z", bytes({0, 0, 0, 0, 0, 0, 0, 0, 0, 0})), &h) == HeaderResult::Invalid);
}

TEST(ImageResample, ShrinksByAveraging) {
    // 4x2 opaque: left half black, right half white -> 2x1: black, white.
    std::vector<uint8_t> src(4 * 2 * 4, 0);
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t* p = &src[(y * 4 + x) * 4];
            const uint8_t v = x >= 2 ? 255 : 0;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    }
    uint8_t dst[2 * 4];
    nanocompat::img::resample(src.data(), 4, 2, 16, dst, 2, 1, 8, false, true);
    EXPECT_EQ(dst[0], 0);
    EXPECT_EQ(dst[3], 255);
    EXPECT_EQ(dst[4], 255);
    // 4x1 -> 1x1 averages all four.
    uint8_t row[16] = {0, 0, 0, 255, 100, 100, 100, 255, 200, 200, 200, 255, 100, 100, 100, 255};
    uint8_t one[4];
    nanocompat::img::resample(row, 4, 1, 16, one, 1, 1, 4, false, true);
    EXPECT_EQ(one[0], 100);
    EXPECT_EQ(one[3], 255);
}

TEST(ImageResample, FiltersAlphaPremultiplied) {
    // A transparent red pixel next to an opaque blue one: the average is half-transparent blue,
    // not purple (the transparent pixel's colour must not bleed in).
    uint8_t src[8] = {255, 0, 0, 0, 0, 0, 255, 255};
    uint8_t straight[4], premul[4];
    nanocompat::img::resample(src, 2, 1, 8, straight, 1, 1, 4, true, true);
    EXPECT_EQ(straight[0], 0);
    EXPECT_EQ(straight[2], 255);
    EXPECT_NEAR(straight[3], 128, 1);
    nanocompat::img::resample(src, 2, 1, 8, premul, 1, 1, 4, true, false);
    EXPECT_EQ(premul[0], 0);
    EXPECT_NEAR(premul[2], 128, 1);
    EXPECT_NEAR(premul[3], 128, 1);
}

TEST(ImageResample, GrowsAndKeepsCorners) {
    uint8_t src[2 * 2 * 4] = {10, 10, 10, 255, 20, 20, 20, 255, 30, 30, 30, 255, 40, 40, 40, 255};
    std::vector<uint8_t> dst(5 * 5 * 4);
    nanocompat::img::resample(src, 2, 2, 8, dst.data(), 5, 5, 20, false, true);
    EXPECT_EQ(dst[0], 10);
    EXPECT_EQ(dst[(4) * 4], 20);
    EXPECT_EQ(dst[(4 * 5) * 4], 30);
    EXPECT_EQ(dst[(4 * 5 + 4) * 4], 40);
    const int mid = dst[(2 * 5 + 2) * 4];
    EXPECT_GT(mid, 10);
    EXPECT_LT(mid, 40);
}

TEST(ImageOrientation, AllEight) {
    // 3x2 stored image; pixel value = its index.
    uint8_t src[3 * 2 * 4];
    for (int i = 0; i < 6; i++) {
        src[i * 4] = uint8_t(i);
        src[i * 4 + 1] = src[i * 4 + 2] = 0;
        src[i * 4 + 3] = 255;
    }
    // The displayed image's pixels in row order, for each orientation.
    const int expect[9][6] = {
        {}, {0, 1, 2, 3, 4, 5}, {2, 1, 0, 5, 4, 3}, {5, 4, 3, 2, 1, 0}, {3, 4, 5, 0, 1, 2},
        {0, 3, 1, 4, 2, 5},     {3, 0, 4, 1, 5, 2}, {5, 2, 4, 1, 3, 0}, {2, 5, 1, 4, 0, 3},
    };
    for (int o = 1; o <= 8; o++) {
        SCOPED_TRACE(o);
        int w = 3, h = 2;
        uint8_t dst[3 * 2 * 4];
        nanocompat::img::applyOrientation(src, &w, &h, o, dst);
        EXPECT_EQ(w, o >= 5 ? 2 : 3);
        EXPECT_EQ(h, o >= 5 ? 3 : 2);
        for (int i = 0; i < 6; i++) EXPECT_EQ(int(dst[i * 4]), expect[o][i]);
    }
}

TEST(ImageDecoder, ArgumentChecks) {
    AImageDecoder* dec = reinterpret_cast<AImageDecoder*>(1);
    EXPECT_EQ(AImageDecoder_createFromBuffer(nullptr, 10, &dec), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_TRUE(dec == nullptr);
    EXPECT_EQ(AImageDecoder_createFromBuffer(kPng2x2, 0, &dec), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_EQ(AImageDecoder_createFromBuffer(kPng2x2, sizeof kPng2x2, nullptr), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_EQ(AImageDecoder_createFromFd(-1, &dec), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_TRUE(AImageDecoder_getHeaderInfo(nullptr) == nullptr);
    EXPECT_EQ(AImageDecoder_setTargetSize(nullptr, 1, 1), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_EQ(AImageDecoder_decodeImage(nullptr, nullptr, 0, 0), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_EQ(AImageDecoder_advanceFrame(nullptr), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    AImageDecoder_delete(nullptr);
    EXPECT_STREQ(AImageDecoder_resultToString(ANDROID_IMAGE_DECODER_FINISHED), "ANDROID_IMAGE_DECODER_FINISHED");
    EXPECT_TRUE(AImageDecoder_resultToString(12345) == nullptr);
    AImageDecoderFrameInfo* fi = AImageDecoderFrameInfo_create();
    ASSERT_TRUE(fi != nullptr);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), 0);
    AImageDecoderFrameInfo_delete(fi);
}

TEST(ImageDecoder, UnsupportedFormatsAndMissingLibraries) {
    AImageDecoder* dec = nullptr;
    std::vector<uint8_t> heic = bytes({0, 0, 0, 24});
    append(&heic, "ftypheic");
    heic.resize(64, 0);
    // HEIF and AVIF are read when this build has either library (CU-IMG; imagedecoder_isobmff_test):
    // then a file with no meta box is invalid, not unsupported.
    const bool isobmff = nanocompat::img::libraryAvailable(Format::Heif) ||
                         nanocompat::img::libraryAvailable(Format::Avif);
    EXPECT_EQ(AImageDecoder_createFromBuffer(heic.data(), heic.size(), &dec),
              isobmff ? ANDROID_IMAGE_DECODER_INVALID_INPUT : ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
    const auto junk = bytes({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    EXPECT_EQ(AImageDecoder_createFromBuffer(junk.data(), junk.size(), &dec), ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
    const auto bmp = bytes({'B', 'M', 0, 0, 0, 0, 0, 0});   // BMP needs no library; this one is cut off
    EXPECT_EQ(AImageDecoder_createFromBuffer(bmp.data(), bmp.size(), &dec), ANDROID_IMAGE_DECODER_INCOMPLETE);
    // A format whose library this build lacks is unsupported too, and the caller falls back.
    for (Format f : {Format::Png, Format::Jpeg, Format::Gif, Format::Webp}) {
        if (nanocompat::img::libraryAvailable(f)) continue;
        std::vector<uint8_t> data;
        if (f == Format::Png) data.assign(kPng2x2, kPng2x2 + sizeof kPng2x2);
        if (f == Format::Gif) data.assign(kGif2Frames, kGif2Frames + sizeof kGif2Frames);
        if (f == Format::Jpeg) data = jpegHeader(8, 8, 0);
        if (f == Format::Webp) data = webpHeader("VP8L", bytes({0x2F, 0, 0, 0, 0}));
        SCOPED_TRACE(nanocompat::img::mimeType(f));
        EXPECT_EQ(AImageDecoder_createFromBuffer(data.data(), data.size(), &dec),
                  ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
        EXPECT_TRUE(dec == nullptr);
    }
}

TEST(ImageDecoder, EmptyFdIsIncomplete) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "empty.png";
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    AImageDecoder* dec = nullptr;
    EXPECT_EQ(AImageDecoder_createFromFd(fd, &dec), ANDROID_IMAGE_DECODER_INCOMPLETE);
    close(fd);
}

// ---- real decoding (needs the libraries) ----

TEST(ImageDecoderPng, DecodesStraightAndPremultiplied) {
    if (!nanocompat::img::libraryAvailable(Format::Png)) GTEST_SKIP();
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(kPng2x2, sizeof kPng2x2, &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    EXPECT_EQ(AImageDecoderHeaderInfo_getWidth(hi), 2);
    EXPECT_EQ(AImageDecoderHeaderInfo_getHeight(hi), 2);
    EXPECT_STREQ(AImageDecoderHeaderInfo_getMimeType(hi), "image/png");
    EXPECT_EQ(AImageDecoderHeaderInfo_getAlphaFlags(hi), ANDROID_BITMAP_FLAGS_ALPHA_PREMUL);
    EXPECT_FALSE(AImageDecoder_isAnimated(dec));
    EXPECT_EQ(AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGB_565),
              ANDROID_IMAGE_DECODER_INVALID_CONVERSION);
    EXPECT_EQ(AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoder_getMinimumStride(dec), 8u);

    // Default: premultiplied.
    uint8_t px[16];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t premul[16] = {255, 0, 0, 255, 0, 128, 0, 128, 0, 0, 0, 0, 255, 255, 255, 255};
    EXPECT_EQ(memcmp(px, premul, 16), 0);

    // Straight, into a wider stride.
    ASSERT_EQ(AImageDecoder_setUnpremultipliedRequired(dec, true), ANDROID_IMAGE_DECODER_SUCCESS);
    uint8_t wide[2 * 12];
    memset(wide, 0xEE, sizeof wide);
    EXPECT_EQ(AImageDecoder_decodeImage(dec, wide, 12, 11), ANDROID_IMAGE_DECODER_BAD_PARAMETER);  // too small
    EXPECT_EQ(AImageDecoder_decodeImage(dec, wide, 4, sizeof wide), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    ASSERT_EQ(AImageDecoder_decodeImage(dec, wide, 12, sizeof wide), ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t row0[8] = {255, 0, 0, 255, 0, 255, 0, 128};
    const uint8_t row1[8] = {0, 0, 255, 0, 255, 255, 255, 255};
    EXPECT_EQ(memcmp(wide, row0, 8), 0);
    EXPECT_EQ(wide[8], 0xEE);  // the stride's padding is left alone
    EXPECT_EQ(memcmp(wide + 12, row1, 8), 0);

    // Crop to the bottom-right pixel.
    ASSERT_EQ(AImageDecoder_setCrop(dec, ARect{1, 1, 2, 2}), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoder_getMinimumStride(dec), 4u);
    uint8_t one[4];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, one, 4, 4), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(memcmp(one, row1 + 4, 4), 0);
    EXPECT_EQ(AImageDecoder_setCrop(dec, ARect{1, 1, 3, 2}), ANDROID_IMAGE_DECODER_BAD_PARAMETER);
    EXPECT_EQ(AImageDecoder_setCrop(dec, ARect{0, 0, 0, 0}), ANDROID_IMAGE_DECODER_SUCCESS);

    // Scaled to 1x1: the premultiplied average, made straight again.
    ASSERT_EQ(AImageDecoder_setTargetSize(dec, 1, 1), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(AImageDecoder_decodeImage(dec, one, 4, 4), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_NEAR(one[3], (255 + 128 + 0 + 255) / 4, 1);
    EXPECT_EQ(AImageDecoder_setTargetSize(dec, 0, 1), ANDROID_IMAGE_DECODER_INVALID_SCALE);
    int32_t sw = 0, sh = 0;
    EXPECT_EQ(AImageDecoder_computeSampledSize(dec, 2, &sw, &sh), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(sw, 1);
    EXPECT_EQ(sh, 1);
    EXPECT_EQ(AImageDecoder_computeSampledSize(dec, 0, &sw, &sh), ANDROID_IMAGE_DECODER_INVALID_SCALE);
    EXPECT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_BAD_PARAMETER);  // not animated
    AImageDecoder_delete(dec);
}

TEST(ImageDecoderPng, FromFd) {
    if (!nanocompat::img::libraryAvailable(Format::Png)) GTEST_SKIP();
    compat_test::ScratchDir dir;
    const std::string path = dir / "a.png";
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(write(fd, kPng2x2, sizeof kPng2x2), ssize_t(sizeof kPng2x2));
    ASSERT_EQ(lseek(fd, 0, SEEK_SET), 0);
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromFd(fd, &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    close(fd);  // the decoder does not need it any more
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    uint8_t px[16];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(px[5], 255);
    EXPECT_EQ(px[7], 128);
    AImageDecoder_delete(dec);
}

TEST(ImageDecoderGif, AnimatesAndComposites) {
    if (!nanocompat::img::libraryAvailable(Format::Gif)) GTEST_SKIP();
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(kGif2Frames, sizeof kGif2Frames, &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(AImageDecoder_isAnimated(dec));
    EXPECT_EQ(AImageDecoder_getRepeatCount(dec), ANDROID_IMAGE_DECODER_INFINITE);
    EXPECT_EQ(AImageDecoder_setTargetSize(dec, 1, 1), ANDROID_IMAGE_DECODER_INVALID_SCALE);  // as Nano saw
    EXPECT_EQ(AImageDecoder_setTargetSize(dec, 2, 2), ANDROID_IMAGE_DECODER_SUCCESS);
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    AImageDecoderFrameInfo* fi = AImageDecoderFrameInfo_create();
    uint8_t px[16];

    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t f0[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 0, 0, 0, 255};
    EXPECT_EQ(memcmp(px, f0, 16), 0);
    ASSERT_EQ(AImageDecoder_getFrameInfo(dec, fi), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), 100000000);

    ASSERT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t f1[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255};
    EXPECT_EQ(memcmp(px, f1, 16), 0);  // frame 2 painted over frame 1
    ASSERT_EQ(AImageDecoder_getFrameInfo(dec, fi), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), 200000000);
    const ARect r = AImageDecoderFrameInfo_getFrameRect(fi);
    EXPECT_EQ(r.left, 1);
    EXPECT_EQ(r.right, 2);
    EXPECT_TRUE(AImageDecoderFrameInfo_hasAlphaWithinBounds(fi));

    EXPECT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_FINISHED);
    EXPECT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_FINISHED);
    ASSERT_EQ(AImageDecoder_rewind(dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(memcmp(px, f0, 16), 0);
    AImageDecoderFrameInfo_delete(fi);
    AImageDecoder_delete(dec);
}

#if __has_include(<jpeglib.h>)
namespace {

// A 32x16 JPEG, its left half red and its right half blue (whole 16x16 blocks, so the colours stay
// flat), with an EXIF orientation when it is not 0. The encoder exits the program on an error.
std::vector<uint8_t> redBlueJpeg(int orientation) {
    jpeg_compress_struct c;
    jpeg_error_mgr err;
    c.err = jpeg_std_error(&err);
    jpeg_create_compress(&c);
    unsigned char* out = nullptr;
    unsigned long size = 0;
    jpeg_mem_dest(&c, &out, &size);
    c.image_width = 32;
    c.image_height = 16;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 100, TRUE);
    jpeg_start_compress(&c, TRUE);
    if (orientation > 0) {
        const uint8_t exif[] = {'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1,
                                0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, uint8_t(orientation), 0, 0, 0, 0, 0, 0};
        jpeg_write_marker(&c, JPEG_APP0 + 1, exif, sizeof exif);
    }
    uint8_t row[32 * 3] = {};
    for (int x = 0; x < 32; x++) row[x * 3 + (x < 16 ? 0 : 2)] = 255;
    JSAMPROW rows[1] = {row};
    while (c.next_scanline < c.image_height) jpeg_write_scanlines(&c, rows, 1);
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    std::vector<uint8_t> v(out, out + size);
    free(out);
    return v;
}

}  // namespace

TEST(ImageDecoderJpeg, DecodesAndTurns) {
    if (!nanocompat::img::libraryAvailable(Format::Jpeg)) GTEST_SKIP();
    for (const int orientation : {0, 6}) {   // 6: shown turned a quarter clockwise, so red is on top
        const std::vector<uint8_t> jpeg = redBlueJpeg(orientation);
        AImageDecoder* dec = nullptr;
        ASSERT_EQ(AImageDecoder_createFromBuffer(jpeg.data(), jpeg.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        const int w = orientation == 6 ? 16 : 32, h = 48 - w;
        const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
        EXPECT_EQ(AImageDecoderHeaderInfo_getWidth(info), w);
        EXPECT_EQ(AImageDecoderHeaderInfo_getHeight(info), h);
        std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
        ASSERT_EQ(AImageDecoder_decodeImage(dec, px.data(), size_t(w) * 4, px.size()), ANDROID_IMAGE_DECODER_SUCCESS);
        const uint8_t* first = px.data();                  // the top left corner
        const uint8_t* last = px.data() + px.size() - 4;   // the bottom right one
        EXPECT_NEAR(int(first[0]), 255, 8);
        EXPECT_NEAR(int(first[1]), 0, 8);
        EXPECT_NEAR(int(first[2]), 0, 8);
        EXPECT_EQ(int(first[3]), 255);
        EXPECT_NEAR(int(last[0]), 0, 8);
        EXPECT_NEAR(int(last[1]), 0, 8);
        EXPECT_NEAR(int(last[2]), 255, 8);
        AImageDecoder_delete(dec);
    }
}
#endif

#if __has_include(<webp/encode.h>)
TEST(ImageDecoderWebp, LosslessStill) {
    if (!nanocompat::img::libraryAvailable(Format::Webp)) GTEST_SKIP();
    // The PNG's four pixels, the clear one black (a lossless WebP may drop a clear pixel's colour).
    const uint8_t rgba[16] = {255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 0, 0, 255, 255, 255, 255};
    uint8_t* out = nullptr;
    const size_t size = WebPEncodeLosslessRGBA(rgba, 2, 2, 8, &out);
    ASSERT_GT(size, size_t(0));
    const std::vector<uint8_t> webp(out, out + size);
    WebPFree(out);
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(webp.data(), webp.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_FALSE(AImageDecoder_isAnimated(dec));
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    uint8_t px[16];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(memcmp(px, rgba, 16), 0);
    AImageDecoder_delete(dec);
}
#endif

// ---- damaged and prepared files, and BMP ----

namespace {

void appendLe(std::vector<uint8_t>* v, uint32_t x, int count) {
    for (int i = 0; i < count; i++) v->push_back(uint8_t(x >> (8 * i)));
}

// A BMP: the file header, a 40-byte picture header, `extra` (masks or a palette), then the pixels.
std::vector<uint8_t> bmpFile(int w, int h, int bpp, int compression, const std::vector<uint8_t>& extra,
                             const std::vector<uint8_t>& pixels) {
    std::vector<uint8_t> v = bytes({'B', 'M'});
    appendLe(&v, uint32_t(54 + extra.size() + pixels.size()), 4);
    appendLe(&v, 0, 4);
    appendLe(&v, uint32_t(54 + extra.size()), 4);
    appendLe(&v, 40, 4);
    appendLe(&v, uint32_t(w), 4);
    appendLe(&v, uint32_t(h), 4);
    appendLe(&v, 1, 2);
    appendLe(&v, uint32_t(bpp), 2);
    appendLe(&v, uint32_t(compression), 4);
    for (int i = 0; i < 5; i++) appendLe(&v, 0, 4);
    v.insert(v.end(), extra.begin(), extra.end());
    v.insert(v.end(), pixels.begin(), pixels.end());
    return v;
}

// The picture as straight RGBA, or empty; *rc is the first result that was not success.
std::vector<uint8_t> decoded(const std::vector<uint8_t>& file, int* rc) {
    AImageDecoder* dec = nullptr;
    *rc = AImageDecoder_createFromBuffer(file.data(), file.size(), &dec);
    if (*rc != ANDROID_IMAGE_DECODER_SUCCESS) return {};
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
    const size_t stride = AImageDecoder_getMinimumStride(dec);
    std::vector<uint8_t> px(stride * size_t(AImageDecoderHeaderInfo_getHeight(info)));
    *rc = AImageDecoder_decodeImage(dec, px.data(), stride, px.size());
    AImageDecoder_delete(dec);
    return *rc == ANDROID_IMAGE_DECODER_SUCCESS ? px : std::vector<uint8_t>();
}

// A GIF of w x h with no colours of its own, then `frames` whole frames of the canvas's size whose
// pixel data is one empty-ended block: enough for the header, not for a decode.
std::vector<uint8_t> gifOfFrames(int w, int h, int frames) {
    std::vector<uint8_t> v;
    append(&v, "GIF89a");
    appendLe(&v, uint32_t(w), 2);
    appendLe(&v, uint32_t(h), 2);
    for (int b : {0, 0, 0}) v.push_back(uint8_t(b));
    for (int i = 0; i < frames; i++) {
        v.push_back(0x2C);
        appendLe(&v, 0, 4);
        appendLe(&v, uint32_t(w), 2);
        appendLe(&v, uint32_t(h), 2);
        for (int b : {0, 2, 1, 0x2C, 0}) v.push_back(uint8_t(b));  // flags, code size, a block, the end
    }
    v.push_back(0x3B);
    return v;
}

}  // namespace

// Photos on the card may be BMP: Android shows them, so Linux does.
TEST(ImageDecoderBmp, TwentyFourBitsBothWaysUp) {
    // 2x2, rows padded to 8 bytes, blue first: the bottom row (blue, white), then the top (red, green).
    const auto bottomUp = bytes({255, 0, 0, 255, 255, 255, 0, 0, 0, 0, 255, 0, 255, 0, 0, 0});
    const uint8_t want[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    int rc = 0;
    std::vector<uint8_t> px = decoded(bmpFile(2, 2, 24, 0, {}, bottomUp), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(px.size(), sizeof want);
    EXPECT_EQ(memcmp(px.data(), want, sizeof want), 0);
    // A negative height: the top row first.
    const auto topDown = bytes({0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0});
    px = decoded(bmpFile(2, -2, 24, 0, {}, topDown), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(px.size(), sizeof want);
    EXPECT_EQ(memcmp(px.data(), want, sizeof want), 0);
}

TEST(ImageDecoderBmp, PaletteMasksAndThirtyTwoBits) {
    int rc = 0;
    // 4 bits: colours 0 and 1 are red and blue, the rest black; the pixels are 0, 1 and 3.
    std::vector<uint8_t> palette = bytes({0, 0, 255, 0, 255, 0, 0, 0});
    palette.resize(64, 0);
    std::vector<uint8_t> px = decoded(bmpFile(3, 1, 4, 0, palette, bytes({0x01, 0x30, 0, 0})), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t indexed[12] = {255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 0, 255};
    ASSERT_EQ(px.size(), sizeof indexed);
    EXPECT_EQ(memcmp(px.data(), indexed, sizeof indexed), 0);
    // 16 bits with 5-6-5 masks: red, then green.
    const auto masks = bytes({0, 0xF8, 0, 0, 0xE0, 0x07, 0, 0, 0x1F, 0, 0, 0});
    px = decoded(bmpFile(2, 1, 16, 3, masks, bytes({0x00, 0xF8, 0xE0, 0x07})), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    const uint8_t masked[8] = {255, 0, 0, 255, 0, 255, 0, 255};
    ASSERT_EQ(px.size(), sizeof masked);
    EXPECT_EQ(memcmp(px.data(), masked, sizeof masked), 0);
    // 32 bits: the spare byte is 0 in most files, and is not a clear picture.
    px = decoded(bmpFile(1, 1, 32, 0, {}, bytes({10, 20, 30, 0})), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(px.size(), size_t(4));
    EXPECT_EQ(int(px[0]), 30);
    EXPECT_EQ(int(px[1]), 20);
    EXPECT_EQ(int(px[2]), 10);
    EXPECT_EQ(int(px[3]), 255);
}

TEST(ImageDecoderBmp, DamagedFilesAreRefused) {
    int rc = 0;
    // A few bytes that say 2000x2000.
    decoded(bmpFile(2000, 2000, 24, 0, {}, bytes({1, 2, 3, 4})), &rc);
    EXPECT_EQ(rc, ANDROID_IMAGE_DECODER_INCOMPLETE);
    decoded(bmpFile(2, int(0x80000000u), 24, 0, {}, bytes({1, 2, 3, 4})), &rc);
    EXPECT_EQ(rc, ANDROID_IMAGE_DECODER_INVALID_INPUT);
    decoded(bmpFile(0, 2, 24, 0, {}, bytes({1, 2, 3, 4})), &rc);
    EXPECT_EQ(rc, ANDROID_IMAGE_DECODER_INVALID_INPUT);
    decoded(bmpFile(2, 2, 8, 1, {}, bytes({1, 2, 3, 4})), &rc);   // run lengths
    EXPECT_EQ(rc, ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
    // Every length of a whole file cut short is refused, not read past its end.
    const std::vector<uint8_t> whole = bmpFile(2, 2, 24, 0, {}, std::vector<uint8_t>(16, 9));
    for (size_t n = 1; n + 2 < whole.size(); n++) {   // the last row's 2 bytes of padding may be missing
        decoded(std::vector<uint8_t>(whole.begin(), whole.begin() + long(n)), &rc);
        EXPECT_NE(rc, ANDROID_IMAGE_DECODER_SUCCESS) << n;
    }
}

// A cut GIF counts its whole frames only: a cut second frame makes a still picture, not a broken one.
TEST(ImageHeader, GifCountsWholeFrames) {
    Header h;
    std::vector<uint8_t> v = gifOfFrames(2, 2, 2);
    ASSERT_TRUE(header(v, &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.animated);
    v.pop_back();   // no trailer: both frames are still whole
    ASSERT_TRUE(header(v, &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.animated);
    v.pop_back();   // the second frame has no end
    ASSERT_TRUE(header(v, &h) == HeaderResult::Ok);
    EXPECT_FALSE(h.animated);
}

// giflib unpacks every frame at once, a byte a pixel: 4096x4096 fits three times in the limit.
TEST(ImageHeader, GifFramesStopAtTheMemoryLimit) {
    Header h;
    ASSERT_TRUE(header(gifOfFrames(4096, 4096, 2000), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.animated);   // the first frames play
    ASSERT_TRUE(header(gifOfFrames(8000, 8000, 2000), &h) == HeaderResult::Ok);
    EXPECT_FALSE(h.animated);  // one frame fits
}

TEST(ImageDecoderGif, CutFilesKeepTheirWholeFrames) {
    if (!nanocompat::img::libraryAvailable(Format::Gif)) GTEST_SKIP();
    const std::vector<uint8_t> whole(kGif2Frames, kGif2Frames + sizeof kGif2Frames);
    const uint8_t f0[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 0, 0, 0, 255};
    int rc = 0;
    for (const size_t cut : {size_t(1), size_t(2), size_t(20)}) {   // the trailer; the last frame's end; more
        SCOPED_TRACE(cut);
        const std::vector<uint8_t> v(whole.begin(), whole.end() - long(cut));
        const std::vector<uint8_t> px = decoded(v, &rc);
        ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
        ASSERT_EQ(px.size(), sizeof f0);
        EXPECT_EQ(memcmp(px.data(), f0, sizeof f0), 0);
        AImageDecoder* dec = nullptr;
        ASSERT_EQ(AImageDecoder_createFromBuffer(v.data(), v.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        EXPECT_EQ(AImageDecoder_isAnimated(dec), cut == 1);
        AImageDecoder_delete(dec);
    }
}

// Rows are filtered two at a time: a tall picture shrunk and grown gives the same as each row alone.
TEST(ImageResample, RowsKeepTheirOrder) {
    std::vector<uint8_t> src(7 * 4, 255);
    for (int y = 0; y < 7; y++) src[size_t(y) * 4] = uint8_t(y * 30);
    std::vector<uint8_t> dst(3 * 4);
    nanocompat::img::resample(src.data(), 1, 7, 4, dst.data(), 1, 3, 4, false, true);
    // 7 rows to 3: each is the average of 2 1/3 rows, the first (0 + 30 + 60 / 3) / (7 / 3).
    EXPECT_NEAR(int(dst[0]), 21, 1);
    EXPECT_NEAR(int(dst[4]), 90, 1);
    EXPECT_NEAR(int(dst[8]), 159, 1);
    std::vector<uint8_t> tall(21 * 4);
    nanocompat::img::resample(src.data(), 1, 7, 4, tall.data(), 1, 21, 4, false, true);
    for (int y = 0; y < 7; y++) EXPECT_NEAR(int(tall[size_t(y * 3 + 1) * 4]), y * 30, 1);   // each row's middle
    for (int y = 1; y < 21; y++) EXPECT_GE(int(tall[size_t(y) * 4]), int(tall[size_t(y - 1) * 4])) << y;
}

// A pipe may never end, and a file that is no picture is not read whole.
TEST(ImageDecoder, OnlyPlainFilesThatLookLikePictures) {
    AImageDecoder* dec = nullptr;
    int fds[2];
    ASSERT_EQ(pipe(fds), 0);
    EXPECT_EQ(AImageDecoder_createFromFd(fds[0], &dec), ANDROID_IMAGE_DECODER_SEEK_ERROR);
    close(fds[0]);
    close(fds[1]);
    compat_test::ScratchDir dir;
    const std::string path = dir / "movie.png";
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(ftruncate(fd, 32 << 20), 0);
    EXPECT_EQ(AImageDecoder_createFromFd(fd, &dec), ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
    EXPECT_LE(lseek(fd, 0, SEEK_CUR), off_t(1 << 20));
    ASSERT_EQ(lseek(fd, 0, SEEK_SET), 0);
    ASSERT_EQ(ftruncate(fd, off_t(200) << 20), 0);   // over the largest file read
    EXPECT_EQ(AImageDecoder_createFromFd(fd, &dec), ANDROID_IMAGE_DECODER_INTERNAL_ERROR);
    EXPECT_TRUE(dec == nullptr);
    close(fd);
}

// A phone's 108 megapixel JPEG opens (it is sampled down as it is read); a PNG of that size does not.
TEST(ImageDecoder, LargePhotosOpen) {
    AImageDecoder* dec = nullptr;
    if (nanocompat::img::libraryAvailable(Format::Jpeg)) {
        const auto jpeg = jpegHeader(12000, 9000, 0);
        ASSERT_EQ(AImageDecoder_createFromBuffer(jpeg.data(), jpeg.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        EXPECT_EQ(AImageDecoderHeaderInfo_getWidth(AImageDecoder_getHeaderInfo(dec)), 12000);
        AImageDecoder_delete(dec);
        const auto huge = jpegHeader(65000, 65000, 0);
        EXPECT_EQ(AImageDecoder_createFromBuffer(huge.data(), huge.size(), &dec), ANDROID_IMAGE_DECODER_INVALID_INPUT);
    }
    if (nanocompat::img::libraryAvailable(Format::Png)) {
        const auto png = pngHeader(12000, 9000, 2, false);
        EXPECT_EQ(AImageDecoder_createFromBuffer(png.data(), png.size(), &dec), ANDROID_IMAGE_DECODER_INVALID_INPUT);
    }
}

#if __has_include(<jpeglib.h>)
// A large JPEG is decoded at a half, a quarter or an eighth, and its colours stay in place.
TEST(ImageDecoderJpeg, SampledDown) {
    if (!nanocompat::img::libraryAvailable(Format::Jpeg)) GTEST_SKIP();
    std::vector<uint8_t> jpeg = redBlueJpeg(0);
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(jpeg.data(), jpeg.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(AImageDecoder_setTargetSize(dec, 4, 2), ANDROID_IMAGE_DECODER_SUCCESS);
    uint8_t px[4 * 2 * 4];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 16, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_NEAR(int(px[0]), 255, 8);
    EXPECT_NEAR(int(px[2]), 0, 8);
    EXPECT_NEAR(int(px[12]), 0, 8);
    EXPECT_NEAR(int(px[14]), 255, 8);
    AImageDecoder_delete(dec);
    // Cut before the picture data: refused, with nothing left behind (the leak check would tell).
    jpeg.resize(jpeg.size() / 2);
    int rc = 0;
    decoded(jpeg, &rc);
    EXPECT_NE(rc, ANDROID_IMAGE_DECODER_SUCCESS);
}
#endif

// ---- pictures as cameras and picture programs write them ----

namespace {

// 2x1, 16 bits a channel, with no gamma in the file: (128,64,32) and white.
const uint8_t kPngRgb16[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x02, 0x00, 0x00, 0x00, 0x2b, 0xd0, 0x34,
    0x9e, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x68, 0x68, 0x70, 0x70,
    0x50, 0x50, 0xf8, 0x0f, 0x06, 0x00, 0x27, 0x18, 0x07, 0xbb, 0x77, 0x4c, 0xf9, 0x94, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
// 2x1 grey with alpha, the same way: 128 opaque, and 64 half clear.
const uint8_t kPngGreyAlpha16[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x04, 0x00, 0x00, 0x00, 0x0e, 0xbb, 0x6b,
    0x42, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x68, 0x68, 0xf8, 0xff,
    0xdf, 0xc1, 0xa1, 0xa1, 0x01, 0x00, 0x15, 0xbe, 0x04, 0x7f, 0x4f, 0x75, 0x11, 0xd6, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

#if __has_include(<webp/encode.h>)
void appendChunk(std::vector<uint8_t>* v, const char* fourcc, const std::vector<uint8_t>& payload) {
    append(v, fourcc);
    appendLe(v, uint32_t(payload.size()), 4);
    v->insert(v->end(), payload.begin(), payload.end());
    if (payload.size() % 2 != 0) v->push_back(0);
}

// An extended WebP of w x h: the flags, then the chunks.
std::vector<uint8_t> webpExtended(int flags, int w, int h, const std::vector<uint8_t>& chunks) {
    std::vector<uint8_t> x = bytes({flags, 0, 0, 0});
    appendLe(&x, uint32_t(w - 1), 3);
    appendLe(&x, uint32_t(h - 1), 3);
    std::vector<uint8_t> body;
    append(&body, "WEBP");
    appendChunk(&body, "VP8X", x);
    body.insert(body.end(), chunks.begin(), chunks.end());
    std::vector<uint8_t> v;
    append(&v, "RIFF");
    appendLe(&v, uint32_t(body.size()), 4);
    v.insert(v.end(), body.begin(), body.end());
    return v;
}

// The lossless picture chunk of w x h, its left half one colour and its right half another.
std::vector<uint8_t> webpHalves(int w, int h, const uint8_t (&left)[4], const uint8_t (&right)[4]) {
    std::vector<uint8_t> rgba;
    for (int i = 0; i < w * h; i++) {
        const uint8_t* c = i % w < w / 2 ? left : right;
        rgba.insert(rgba.end(), c, c + 4);
    }
    uint8_t* out = nullptr;
    const size_t size = WebPEncodeLosslessRGBA(rgba.data(), w, h, w * 4, &out);
    std::vector<uint8_t> v;
    if (size > 12) v.assign(out + 12, out + size);  // without the file's own header
    WebPFree(out);
    return v;
}

const uint8_t kRed[4] = {255, 0, 0, 255};
const uint8_t kBlue[4] = {0, 0, 255, 255};
#endif

}  // namespace

// 16-bit PNGs mostly say nothing about their gamma: they are sRGB like the others, not linear light,
// which would come out far too bright.
TEST(ImageDecoderPng, SixteenBitsKeepTheirBrightness) {
    if (!nanocompat::img::libraryAvailable(Format::Png)) GTEST_SKIP();
    int rc = 0;
    const std::vector<uint8_t> rgb =
        decoded(std::vector<uint8_t>(kPngRgb16, kPngRgb16 + sizeof kPngRgb16), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(rgb == bytes({128, 64, 32, 255, 255, 255, 255, 255}));
    const std::vector<uint8_t> grey =
        decoded(std::vector<uint8_t>(kPngGreyAlpha16, kPngGreyAlpha16 + sizeof kPngGreyAlpha16), &rc);
    ASSERT_EQ(rc, ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(grey == bytes({128, 128, 128, 255, 64, 64, 64, 128}));
}

// Phones write their EXIF data in either byte order, and photos held upright are orientation 6 or 8.
TEST(ImageHeader, JpegOrientationInBothByteOrders) {
    for (const bool little : {false, true}) {
        for (int o = 1; o <= 8; o++) {
            SCOPED_TRACE(o + (little ? 100 : 0));
            Header h;
            ASSERT_TRUE(header(jpegHeader(300, 200, o, little), &h) == HeaderResult::Ok);
            EXPECT_EQ(h.orientation, o);
            EXPECT_EQ(h.width, o >= 5 ? 200 : 300);
            EXPECT_EQ(h.height, o >= 5 ? 300 : 200);
        }
    }
}

#if __has_include(<webp/encode.h>)
// A phone's photo made into a WebP keeps its orientation in an EXIF chunk after the picture.
TEST(ImageDecoderWebp, TurnsByItsExif) {
    if (!nanocompat::img::libraryAvailable(Format::Webp)) GTEST_SKIP();
    const std::vector<uint8_t> picture = webpHalves(32, 16, kRed, kBlue);
    ASSERT_FALSE(picture.empty());
    for (const bool jpegsPrefix : {false, true}) {   // some writers keep it
        SCOPED_TRACE(jpegsPrefix);
        std::vector<uint8_t> exif;
        if (jpegsPrefix) exif = bytes({'E', 'x', 'i', 'f', 0, 0});
        const std::vector<uint8_t> tiff = tiffWithOrientation(6, true);
        exif.insert(exif.end(), tiff.begin(), tiff.end());
        std::vector<uint8_t> chunks = picture;
        appendChunk(&chunks, "EXIF", exif);
        const std::vector<uint8_t> file = webpExtended(0x08, 32, 16, chunks);
        AImageDecoder* dec = nullptr;
        ASSERT_EQ(AImageDecoder_createFromBuffer(file.data(), file.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        EXPECT_EQ(AImageDecoderHeaderInfo_getWidth(AImageDecoder_getHeaderInfo(dec)), 16);
        EXPECT_EQ(AImageDecoderHeaderInfo_getHeight(AImageDecoder_getHeaderInfo(dec)), 32);
        for (const int shrink : {1, 4}) {   // as it is, and as a thumbnail
            const int w = 16 / shrink, h = 32 / shrink;
            ASSERT_EQ(AImageDecoder_setTargetSize(dec, w, h), ANDROID_IMAGE_DECODER_SUCCESS);
            std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
            ASSERT_EQ(AImageDecoder_decodeImage(dec, px.data(), size_t(w) * 4, px.size()),
                      ANDROID_IMAGE_DECODER_SUCCESS);
            const uint8_t* topRight = px.data() + (w - 1) * 4;   // red above, blue below
            const uint8_t* bottomLeft = px.data() + (h - 1) * w * 4;
            EXPECT_NEAR(int(topRight[0]), 255, 2);
            EXPECT_NEAR(int(topRight[2]), 0, 2);
            EXPECT_NEAR(int(bottomLeft[0]), 0, 2);
            EXPECT_NEAR(int(bottomLeft[2]), 255, 2);
        }
        AImageDecoder_delete(dec);
    }
}

#if __has_include(<webp/demux.h>)
TEST(ImageDecoderWebp, Animates) {
    if (!nanocompat::img::libraryAvailable(Format::Webp)) GTEST_SKIP();
    std::vector<uint8_t> chunks;
    appendChunk(&chunks, "ANIM", bytes({0, 0, 0, 0, 0, 0}));   // background, endless
    for (const int ms : {100, 250}) {   // red, then blue
        const uint8_t (&colour)[4] = ms == 100 ? kRed : kBlue;
        const std::vector<uint8_t> picture = webpHalves(2, 2, colour, colour);
        ASSERT_FALSE(picture.empty());
        std::vector<uint8_t> frame = bytes({0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0});   // at 0,0; 2x2
        appendLe(&frame, uint32_t(ms), 3);
        frame.push_back(0);
        frame.insert(frame.end(), picture.begin(), picture.end());
        appendChunk(&chunks, "ANMF", frame);
    }
    const std::vector<uint8_t> file = webpExtended(0x02, 2, 2, chunks);
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(file.data(), file.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(AImageDecoder_isAnimated(dec));
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    AImageDecoderFrameInfo* fi = AImageDecoderFrameInfo_create();
    uint8_t px[16];
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(memcmp(px + 12, kRed, 4), 0);
    ASSERT_EQ(AImageDecoder_getFrameInfo(dec, fi), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), 100000000);
    ASSERT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(memcmp(px + 12, kBlue, 4), 0);
    ASSERT_EQ(AImageDecoder_getFrameInfo(dec, fi), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), 250000000);
    EXPECT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_FINISHED);
    AImageDecoderFrameInfo_delete(fi);
    AImageDecoder_delete(dec);
}
#endif
#endif

// A frame may ask to be taken away before the next one: moving parts would leave a trail otherwise.
TEST(ImageDecoderGif, FramesAreTakenAway) {
    if (!nanocompat::img::libraryAvailable(Format::Gif)) GTEST_SKIP();
    std::vector<uint8_t> gif(kGif2Frames, kGif2Frames + sizeof kGif2Frames);
    ASSERT_EQ(int(gif[45]), 0xF9);   // the first frame's graphic control; its disposal is in byte 47
    for (const int disposal : {2, 3}) {   // clear its place; put back what was there (nothing)
        SCOPED_TRACE(disposal);
        gif[47] = uint8_t(disposal << 2);
        AImageDecoder* dec = nullptr;
        ASSERT_EQ(AImageDecoder_createFromBuffer(gif.data(), gif.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        AImageDecoder_setUnpremultipliedRequired(dec, true);
        ASSERT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_SUCCESS);
        uint8_t px[16];
        ASSERT_EQ(AImageDecoder_decodeImage(dec, px, 8, sizeof px), ANDROID_IMAGE_DECODER_SUCCESS);
        const uint8_t want[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 255};
        EXPECT_EQ(memcmp(px, want, sizeof want), 0);
        AImageDecoder_delete(dec);
    }
}
