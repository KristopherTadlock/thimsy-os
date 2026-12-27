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

// AImageDecoder (android/imagedecoder.h) on libpng, libjpeg, libwebp, giflib and libavif, with HEIF
// through FFmpeg, for the Linux and host builds of Nano (IMPLEMENTATION.md B.2, decision I30, which
// CU-IMG overrides for HEIF and AVIF). Each library is used only if its header was found when this
// file was compiled; a format without one is unsupported, so the shim compiles and works (with
// fewer formats) on a machine that has none of them. The build must link the libraries whose
// headers it found: nano/test/host/compat/compat.mk probes the same headers.
// NANOCOMPAT_NO_PNG, _NO_JPEG, _NO_WEBP, _NO_GIF, _NO_AVIF and _NO_HEIF switch one off.
//
// AVIF (CU-IMG): libavif with dav1d, the AV1 decoder (both BSD-2-Clause); stills and image
// sequences. HEIF and HEIC (CU-IMG; OA-83, OQ-HEIF): FFmpeg's mov demuxer, which gives a HEIF file's
// items as streams and a grid or overlay as a tile-grid stream group, and its HEVC decoder; the
// tiles are stitched here. Only where FFmpeg's libraries are the build's anyway: the Linux image's
// media back end (NANO_MEDIA_FFMPEG, NANO_WITH_MEDIA=ON), or the host's compat tests when they find
// FFmpeg 7.1 or later (NANOCOMPAT_WITH_HEIF_FFMPEG, compat.mk). Swapping HEIF to libheif later is
// local to decodeHeif. Both read their size, alpha and transforms (ispe, clap, irot, imir, auxC)
// from the file's meta box here, without a library, then decode with one thread on the caller's
// thread (Nano's image loader): nothing here runs per frame, and nothing runs while a game does.
//
// BMP is read here, with no library: 1, 4, 8, 16, 24 and 32 bits a pixel, uncompressed.
//
// The files are the user's: a damaged or prepared one is refused, and nothing it declares makes this
// take more than the limits below. No exception leaves the C functions.

#include <android/imagedecoder.h>

#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "imagedecoder_internal.h"

#if defined(__has_include)
#if __has_include(<png.h>) && !defined(NANOCOMPAT_NO_PNG)
#include <png.h>
#if defined(PNG_LIBPNG_VER) && PNG_LIBPNG_VER >= 10600 && defined(PNG_SIMPLIFIED_READ_SUPPORTED)
#define NANOCOMPAT_HAVE_PNG 1
#endif
#endif
#if __has_include(<jpeglib.h>) && !defined(NANOCOMPAT_NO_JPEG)
#include <jpeglib.h>
#define NANOCOMPAT_HAVE_JPEG 1
#endif
#if __has_include(<webp/decode.h>) && !defined(NANOCOMPAT_NO_WEBP)
#include <webp/decode.h>
#define NANOCOMPAT_HAVE_WEBP 1
#if __has_include(<webp/demux.h>)
#include <webp/demux.h>
#define NANOCOMPAT_HAVE_WEBP_DEMUX 1
#endif
#endif
#if __has_include(<gif_lib.h>) && !defined(NANOCOMPAT_NO_GIF)
#include <gif_lib.h>
#if defined(GIFLIB_MAJOR) && (GIFLIB_MAJOR > 5 || (GIFLIB_MAJOR == 5 && GIFLIB_MINOR >= 1))
#define NANOCOMPAT_HAVE_GIF 1
#endif
#endif
// libavif 1.0 or later (the avifImageMirror axis, AVIF_STRICT_DISABLED, repetitionCount).
#if __has_include(<avif/avif.h>) && !defined(NANOCOMPAT_NO_AVIF)
#include <avif/avif.h>
#if defined(AVIF_VERSION_MAJOR) && AVIF_VERSION_MAJOR >= 1
#define NANOCOMPAT_HAVE_AVIF 1
#endif
#endif
// FFmpeg 7.1 (libavformat 61.7) or later: HEIF items and tile grids in the mov demuxer.
#if (defined(NANO_MEDIA_FFMPEG) || defined(NANOCOMPAT_WITH_HEIF_FFMPEG)) && !defined(NANOCOMPAT_NO_HEIF)
#if __has_include(<libavformat/avformat.h>) && __has_include(<libavcodec/avcodec.h>) && \
    __has_include(<libswscale/swscale.h>)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(61, 7, 100)
#define NANOCOMPAT_HAVE_HEIF 1
#endif
#endif
#endif
#endif

// ADATASPACE_SRGB (android/data_space.h): BT709 standard, sRGB transfer, full range.
static constexpr int32_t kDataSpaceSrgb = (1 << 16) | (2 << 22) | (1 << 27);
// The largest image decoded, in pixels (256 MiB of RGBA).
static constexpr int64_t kMaxPixels = int64_t(1) << 26;
// The largest JPEG or HEIF opened: a phone's 108 or 200 megapixel photo. It is sampled down as it is read,
// and what comes out is held to kMaxPixels.
static constexpr int64_t kMaxSampledPixels = int64_t(1) << 28;
// The largest file read by AImageDecoder_createFromFd (NanoImageCap.h's limit).
static constexpr size_t kMaxFileBytes = size_t(128) << 20;

struct AImageDecoderHeaderInfo {
    int32_t width = 0;
    int32_t height = 0;
    const char* mimeType = "";
    int alphaFlags = ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE;
};

struct AImageDecoderFrameInfo {
    int64_t durationNs = 0;
    ARect rect = {0, 0, 0, 0};
    bool hasAlpha = false;
    int32_t disposeOp = ANDROID_IMAGE_DECODER_DISPOSE_OP_NONE;
    int32_t blendOp = ANDROID_IMAGE_DECODER_BLEND_OP_SRC_OVER;
};

namespace nanocompat {
namespace img {

namespace {

uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint16_t be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t le24(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16); }
uint32_t le32(const uint8_t* p) { return le24(p) | (uint32_t(p[3]) << 24); }

bool sizeOk(int64_t w, int64_t h) { return w > 0 && h > 0 && w <= 0x7fffffff && h <= 0x7fffffff; }

HeaderResult readPng(const uint8_t* d, size_t n, Header* h) {
    // Signature (8), then IHDR: length (4), "IHDR", width (4), height (4), depth, colour type.
    if (n < 8 + 8 + 13) return HeaderResult::Incomplete;
    if (be32(d + 8) != 13 || memcmp(d + 12, "IHDR", 4) != 0) return HeaderResult::Invalid;
    const int64_t w = be32(d + 16), ht = be32(d + 20);
    if (!sizeOk(w, ht)) return HeaderResult::Invalid;
    const uint8_t colourType = d[25];
    h->width = int(w);
    h->height = int(ht);
    h->hasAlpha = colourType == 4 || colourType == 6;
    // A tRNS chunk before the image data also means alpha.
    size_t pos = 8 + 12 + 13;
    while (!h->hasAlpha && pos + 8 <= n) {
        const uint32_t len = be32(d + pos);
        const uint8_t* type = d + pos + 4;
        if (memcmp(type, "IDAT", 4) == 0 || memcmp(type, "IEND", 4) == 0) break;
        if (memcmp(type, "tRNS", 4) == 0) h->hasAlpha = true;
        if (len > n) break;
        pos += size_t(len) + 12;
    }
    return HeaderResult::Ok;
}

// The orientation in EXIF data (a TIFF header and its first directory), or 0.
int tiffOrientation(const uint8_t* t, size_t tn) {
    if (tn < 8) return 0;
    bool le;
    if (t[0] == 'I' && t[1] == 'I') {
        le = true;
    } else if (t[0] == 'M' && t[1] == 'M') {
        le = false;
    } else {
        return 0;
    }
    auto u16 = [&](size_t off) { return le ? le16(t + off) : be16(t + off); };
    auto u32 = [&](size_t off) { return le ? le32(t + off) : be32(t + off); };
    if (u16(2) != 42) return 0;
    const size_t ifd = u32(4);
    if (ifd + 2 > tn) return 0;
    const size_t count = u16(ifd);
    for (size_t i = 0; i < count; i++) {
        const size_t e = ifd + 2 + i * 12;
        if (e + 12 > tn) return 0;
        if (u16(e) == 0x0112 && u16(e + 2) == 3) {  // Orientation, SHORT
            const int v = u16(e + 8);
            return v >= 1 && v <= 8 ? v : 0;
        }
    }
    return 0;
}

// The EXIF orientation in an APP1 segment's payload, or 0.
int exifOrientation(const uint8_t* p, size_t n) {
    if (n < 6 || memcmp(p, "Exif\0\0", 6) != 0) return 0;
    return tiffOrientation(p + 6, n - 6);
}

HeaderResult readJpeg(const uint8_t* d, size_t n, Header* h) {
    size_t pos = 2;  // after SOI
    int orientation = 1;
    for (;;) {
        while (pos < n && d[pos] != 0xFF) pos++;   // tolerate junk between segments
        while (pos < n && d[pos] == 0xFF) pos++;   // fill bytes
        if (pos >= n) return HeaderResult::Incomplete;
        const uint8_t m = d[pos++];
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;  // no length
        if (m == 0xD9 || m == 0xDA) return HeaderResult::Invalid;           // EOI or SOS before SOF
        if (pos + 2 > n) return HeaderResult::Incomplete;
        const size_t len = be16(d + pos);
        if (len < 2) return HeaderResult::Invalid;
        const uint8_t* payload = d + pos + 2;
        const size_t plen = len - 2;
        const bool sof = m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC;
        if (sof) {
            if (pos + 2 + 5 > n) return HeaderResult::Incomplete;
            if (plen < 5) return HeaderResult::Invalid;
            const int ht = be16(payload + 1), w = be16(payload + 3);
            if (w <= 0 || ht <= 0) return HeaderResult::Invalid;
            h->orientation = orientation;
            const bool swap = orientation >= 5;
            h->width = swap ? ht : w;
            h->height = swap ? w : ht;
            h->hasAlpha = false;
            return HeaderResult::Ok;
        }
        if (m == 0xE1 && pos + len <= n) {
            const int o = exifOrientation(payload, plen);
            if (o != 0) orientation = o;
        }
        pos += len;
    }
}

// What giflib may hold of one GIF: it keeps every frame's pixels (a byte each) and every extension.
// Four times the frames a theme's animation keeps (NanoThemeEngine.cpp).
constexpr int64_t kMaxGifBytes = int64_t(64) << 20;

struct GifScan {
    bool alpha = false;
    std::vector<size_t> ends;  // where each whole frame ends in the data, up to kMaxGifBytes of them
};

// Walks a GIF's blocks for its frames and transparency; stops quietly at damaged or cut data.
GifScan scanGif(const uint8_t* d, size_t n) {
    GifScan out;
    if (n < 13) return out;
    const int w = le16(d + 6), ht = le16(d + 8);
    size_t pos = 13;
    if (d[10] & 0x80) pos += size_t(3) << ((d[10] & 7) + 1);  // global colour table
    int64_t held = 0;
    // Past the sub-blocks at p, or n + 1 when the data ends first.
    auto skipSubBlocks = [&](size_t p, bool kept) -> size_t {
        while (p < n) {
            const size_t len = d[p];
            p += 1 + len;
            if (len == 0) return p;
            if (kept) held += int64_t(len) + 64;  // each is an allocation of giflib's
        }
        return n + 1;
    };
    while (pos < n && held <= kMaxGifBytes) {
        const uint8_t b = d[pos];
        if (b == 0x3B) break;  // trailer
        if (b == 0x21) {       // extension
            if (pos + 2 > n) break;
            const uint8_t label = d[pos + 1];
            if (label == 0xF9 && pos + 4 <= n && d[pos + 2] >= 4 && pos + 7 <= n) {
                if (d[pos + 3] & 1) out.alpha = true;  // graphic control: transparent colour
            }
            pos = skipSubBlocks(pos + 2, true);
        } else if (b == 0x2C) {  // image descriptor
            if (pos + 10 > n) break;
            const int fx = le16(d + pos + 1), fy = le16(d + pos + 3);
            const int fw = le16(d + pos + 5), fh = le16(d + pos + 7);
            held += int64_t(fw) * int64_t(fh) + 1024;  // and the frame's own colours
            if (held > kMaxGifBytes) break;
            if (fx > 0 || fy > 0 || fx + fw < w || fy + fh < ht) out.alpha = true;  // leaves canvas bare
            const uint8_t flags = d[pos + 9];
            pos += 10;
            if (flags & 0x80) pos += size_t(3) << ((flags & 7) + 1);  // local colour table
            pos += 1;                                                 // LZW minimum code size
            if (pos > n) break;
            pos = skipSubBlocks(pos, false);
            if (pos > n) break;  // cut inside this frame
            out.ends.push_back(pos);
        } else {
            break;  // garbage: stop counting
        }
    }
    return out;
}

HeaderResult readGif(const uint8_t* d, size_t n, Header* h) {
    if (n < 13) return HeaderResult::Incomplete;
    const int w = le16(d + 6), ht = le16(d + 8);
    if (w <= 0 || ht <= 0) return HeaderResult::Invalid;
    h->width = w;
    h->height = ht;
    const GifScan scan = scanGif(d, n);
    h->hasAlpha = scan.alpha;
    h->animated = scan.ends.size() > 1;
    return HeaderResult::Ok;
}

// The orientation in an extended WebP's EXIF chunk, which comes after the picture, or 1.
int webpOrientation(const uint8_t* d, size_t n) {
    size_t pos = 12;
    while (pos + 8 <= n) {
        const size_t len = le32(d + pos + 4);
        const uint8_t* p = d + pos + 8;
        if (len > n - pos - 8) break;
        if (memcmp(d + pos, "EXIF", 4) == 0) {
            int o = tiffOrientation(p, len);
            if (o == 0) o = exifOrientation(p, len);  // some writers keep a JPEG's "Exif" before it
            return o == 0 ? 1 : o;
        }
        pos += 8 + len + (len & 1);
    }
    return 1;
}

HeaderResult readWebp(const uint8_t* d, size_t n, Header* h) {
    if (n < 12 + 8) return HeaderResult::Incomplete;
    const uint8_t* chunk = d + 12;
    const uint8_t* p = chunk + 8;
    const size_t avail = n - 20;
    if (memcmp(chunk, "VP8 ", 4) == 0) {
        if (avail < 10) return HeaderResult::Incomplete;
        if (p[3] != 0x9D || p[4] != 0x01 || p[5] != 0x2A) return HeaderResult::Invalid;
        h->width = le16(p + 6) & 0x3FFF;
        h->height = le16(p + 8) & 0x3FFF;
        h->hasAlpha = false;
    } else if (memcmp(chunk, "VP8L", 4) == 0) {
        if (avail < 5) return HeaderResult::Incomplete;
        if (p[0] != 0x2F) return HeaderResult::Invalid;
        const uint32_t bits = le32(p + 1);
        h->width = int(bits & 0x3FFF) + 1;
        h->height = int((bits >> 14) & 0x3FFF) + 1;
        h->hasAlpha = ((bits >> 28) & 1) != 0;
    } else if (memcmp(chunk, "VP8X", 4) == 0) {
        if (avail < 10) return HeaderResult::Incomplete;
        h->hasAlpha = (p[0] & 0x10) != 0;
        h->animated = (p[0] & 0x02) != 0;
        h->width = int(le24(p + 4)) + 1;
        h->height = int(le24(p + 7)) + 1;
        // A photo made from a phone's JPEG keeps its orientation. An animation is shown as stored.
        if ((p[0] & 0x08) != 0 && !h->animated) h->orientation = webpOrientation(d, n);
        if (h->orientation >= 5) std::swap(h->width, h->height);
    } else {
        return HeaderResult::Invalid;
    }
    return h->width > 0 && h->height > 0 ? HeaderResult::Ok : HeaderResult::Invalid;
}

// ---- BMP ----

struct BmpInfo {
    int width = 0;
    int height = 0;
    bool topDown = false;    // else the last row comes first
    unsigned bpp = 0;
    size_t pixelsAt = 0;
    size_t rowBytes = 0;     // with the padding to 4 bytes
    size_t rowUsed = 0;      // without it
    size_t paletteAt = 0;    // blue, green, red (and a spare byte), for 8 bits a pixel and below
    size_t paletteEntry = 0;
    size_t paletteCount = 0;
    uint32_t masks[3] = {0, 0, 0};  // red, green and blue, for 16 and 32 bits a pixel
};

HeaderResult parseBmp(const uint8_t* d, size_t n, BmpInfo* b) {
    // The file header (14): "BM", size, reserved, the pixels' offset. Then a header of its own size.
    if (n < 14 + 12) return HeaderResult::Incomplete;
    b->pixelsAt = le32(d + 10);
    const uint32_t head = le32(d + 14);
    int64_t w, h;
    uint32_t compression = 0, colours = 0;
    if (head == 12) {  // OS/2's first
        w = le16(d + 18);
        h = le16(d + 20);
        b->bpp = le16(d + 24);
    } else {
        if (head < 40 || head > 124) return HeaderResult::Unsupported;
        if (n < 14 + 40) return HeaderResult::Incomplete;
        w = int32_t(le32(d + 18));
        h = int32_t(le32(d + 22));
        b->bpp = le16(d + 28);
        compression = le32(d + 30);
        colours = le32(d + 46);
    }
    b->topDown = h < 0;
    if (h < 0) h = -h;
    if (!sizeOk(w, h)) return HeaderResult::Invalid;
    b->width = int(w);
    b->height = int(h);
    switch (b->bpp) {
        case 1:
        case 4:
        case 8:
            if (compression != 0) return HeaderResult::Unsupported;  // run lengths
            b->paletteAt = 14 + size_t(head);
            b->paletteEntry = head == 12 ? 3 : 4;
            b->paletteCount = size_t(1) << b->bpp;
            if (colours > 0 && colours < b->paletteCount) b->paletteCount = colours;
            break;
        case 24:
            if (compression != 0) return HeaderResult::Unsupported;
            break;
        case 16:
        case 32:
            if (compression == 3 || compression == 6) {  // the masks, at the same place in or after the header
                if (n < 14 + 40 + 12) return HeaderResult::Incomplete;
                for (int i = 0; i < 3; i++) b->masks[i] = le32(d + 14 + 40 + i * 4);
            } else if (compression != 0) {
                return HeaderResult::Unsupported;
            } else if (b->bpp == 16) {
                b->masks[0] = 0x7C00;
                b->masks[1] = 0x03E0;
                b->masks[2] = 0x001F;
            } else {
                b->masks[0] = 0x00FF0000;
                b->masks[1] = 0x0000FF00;
                b->masks[2] = 0x000000FF;
            }
            break;
        default:
            return HeaderResult::Unsupported;
    }
    const uint64_t bits = uint64_t(w) * b->bpp;
    b->rowUsed = size_t((bits + 7) / 8);
    b->rowBytes = size_t((bits + 31) / 32 * 4);
    return HeaderResult::Ok;
}

HeaderResult readBmp(const uint8_t* d, size_t n, Header* h) {
    BmpInfo b;
    const HeaderResult r = parseBmp(d, n, &b);
    if (r != HeaderResult::Ok) return r;
    h->width = b.width;
    h->height = b.height;
    return HeaderResult::Ok;
}

// The bits of v under the mask as 0 to 255.
uint8_t bmpChannel(uint32_t v, uint32_t mask) {
    if (mask == 0) return 0;
    const int shift = __builtin_ctz(mask);
    const uint32_t top = mask >> shift;
    const uint32_t x = (v & mask) >> shift;
    return uint8_t(top == 255 ? x : (uint64_t(x) * 255 + top / 2) / top);
}

// Opaque, as most writers leave the fourth byte at 0. The caller has checked the size against kMaxPixels.
int decodeBmp(const uint8_t* d, size_t n, std::vector<uint8_t>* out, int* w, int* h) {
    BmpInfo b;
    if (parseBmp(d, n, &b) != HeaderResult::Ok) return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    // Every row is in the data (the last one's padding may be missing).
    const uint64_t need = uint64_t(b.rowBytes) * uint64_t(b.height - 1) + b.rowUsed;
    if (b.pixelsAt > n || need > n - b.pixelsAt) return ANDROID_IMAGE_DECODER_INCOMPLETE;
    uint8_t palette[256][3] = {};  // a colour the file does not have is black
    for (size_t i = 0; i < b.paletteCount; i++) {
        const size_t at = b.paletteAt + i * b.paletteEntry;
        if (at + 3 > n) break;
        for (int c = 0; c < 3; c++) palette[i][c] = d[at + size_t(2 - c)];
    }
    out->resize(size_t(b.width) * size_t(b.height) * 4);
    uint8_t* px = out->data();
    for (int y = 0; y < b.height; y++) {
        const uint8_t* row = d + b.pixelsAt + size_t(b.topDown ? y : b.height - 1 - y) * b.rowBytes;
        for (int x = 0; x < b.width; x++, px += 4) {
            if (b.bpp <= 8) {
                const size_t bit = size_t(x) * b.bpp;
                const unsigned index = (row[bit / 8] >> (8 - b.bpp - bit % 8)) & ((1u << b.bpp) - 1);
                memcpy(px, palette[index], 3);
            } else if (b.bpp == 24) {
                const uint8_t* p = row + size_t(x) * 3;
                px[0] = p[2];
                px[1] = p[1];
                px[2] = p[0];
            } else {
                const uint32_t v = b.bpp == 16 ? le16(row + size_t(x) * 2) : le32(row + size_t(x) * 4);
                for (int c = 0; c < 3; c++) px[c] = bmpChannel(v, b.masks[c]);
            }
            px[3] = 255;
        }
    }
    *w = b.width;
    *h = b.height;
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

// ---- HEIF and AVIF: the ISO BMFF boxes (ISO/IEC 14496-12) and the meta box (ISO/IEC 23008-12) ----

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) | (uint32_t(uint8_t(c)) << 8) |
           uint32_t(uint8_t(d));
}

// Caps on what one file may declare, so a hostile file cannot make the parser allocate much.
constexpr size_t kMaxIsoEntries = 65536;
constexpr size_t kMaxIsoRefTargets = size_t(1) << 20;

struct Box {
    uint32_t type = 0;
    const uint8_t* payload = nullptr;
    size_t size = 0;  // the payload's
};

enum class BoxRead { Ok, End, Truncated, Bad };

// The box at *pos in d[0, n); *pos moves past it. A size of 0 runs to the end of the data.
BoxRead nextBox(const uint8_t* d, size_t n, size_t* pos, Box* b) {
    if (*pos >= n) return BoxRead::End;
    if (n - *pos < 8) return BoxRead::Truncated;
    const uint8_t* p = d + *pos;
    uint64_t size = be32(p);
    size_t header = 8;
    b->type = be32(p + 4);
    if (size == 1) {
        if (n - *pos < 16) return BoxRead::Truncated;
        size = (uint64_t(be32(p + 8)) << 32) | be32(p + 12);
        header = 16;
    } else if (size == 0) {
        size = n - *pos;
    }
    if (size < header) return BoxRead::Bad;
    if (size > uint64_t(n - *pos)) return BoxRead::Truncated;
    b->payload = p + header;
    b->size = size_t(size) - header;
    *pos += size_t(size);
    return BoxRead::Ok;
}

// Big-endian fields from a box's payload; reading past its end clears ok and gives zeros.
struct Cursor {
    const uint8_t* p;
    size_t n;
    size_t pos = 0;
    bool ok = true;

    Cursor(const uint8_t* data, size_t size) : p(data), n(size) {}
    bool need(size_t k) {
        if (!ok || n - pos < k) ok = false;
        return ok;
    }
    uint8_t u8() { return need(1) ? p[pos++] : 0; }
    uint16_t u16() {
        if (!need(2)) return 0;
        const uint16_t v = be16(p + pos);
        pos += 2;
        return v;
    }
    uint32_t u24() {
        if (!need(3)) return 0;
        const uint32_t v = (uint32_t(p[pos]) << 16) | (uint32_t(p[pos + 1]) << 8) | p[pos + 2];
        pos += 3;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t v = be32(p + pos);
        pos += 4;
        return v;
    }
    uint32_t id(bool wide) { return wide ? u32() : u16(); }
    void skip(size_t k) {
        if (need(k)) pos += k;
    }
    const uint8_t* here() const { return p + pos; }
    size_t left() const { return ok ? n - pos : 0; }
};

struct IsoItem {
    uint32_t id = 0;
    uint32_t type = 0;  // 0 for an infe of version 0 or 1, which has none
};

struct IsoRef {
    uint32_t type = 0;
    uint32_t from = 0;
    std::vector<uint32_t> to;
};

struct IsoMeta {
    bool hasPrimary = false;
    uint32_t primary = 0;
    std::vector<IsoItem> items;
    std::vector<Box> props;  // ipco's children; an association's index n is props[n - 1]
    std::map<uint32_t, std::vector<uint16_t>> assoc;
    std::vector<IsoRef> refs;

    const IsoItem* item(uint32_t id) const {
        for (const IsoItem& i : items) {
            if (i.id == id) return &i;
        }
        return nullptr;
    }
    // The properties associated with an item, in the order ipma lists them.
    std::vector<const Box*> propsOf(uint32_t id) const {
        std::vector<const Box*> out;
        auto it = assoc.find(id);
        if (it == assoc.end()) return out;
        for (uint16_t index : it->second) {
            if (index >= 1 && index <= props.size()) out.push_back(&props[index - 1u]);
        }
        return out;
    }
    // The first item a reference of the type from `from` points to, or 0.
    uint32_t firstRef(uint32_t type, uint32_t from) const {
        for (const IsoRef& r : refs) {
            if (r.type == type && r.from == from && !r.to.empty()) return r.to[0];
        }
        return 0;
    }
};

bool parseIinf(const Box& b, IsoMeta* m) {
    Cursor c(b.payload, b.size);
    const uint8_t version = c.u8();
    c.skip(3);
    const uint32_t count = version == 0 ? c.u16() : c.u32();
    if (!c.ok || count > kMaxIsoEntries - m->items.size()) return false;  // a file may repeat the box
    size_t pos = c.pos;
    Box e;
    for (uint32_t i = 0; i < count; i++) {
        if (nextBox(b.payload, b.size, &pos, &e) != BoxRead::Ok) return false;
        if (e.type != fourcc('i', 'n', 'f', 'e')) continue;
        Cursor ec(e.payload, e.size);
        const uint8_t v = ec.u8();
        ec.skip(3);
        IsoItem item;
        if (v >= 2) {
            item.id = ec.id(v != 2);
            ec.u16();  // item_protection_index
            item.type = ec.u32();
        } else {
            item.id = ec.u16();
        }
        if (!ec.ok) return false;
        m->items.push_back(item);
    }
    return true;
}

bool parseIref(const Box& b, IsoMeta* m) {
    Cursor c(b.payload, b.size);
    const uint8_t version = c.u8();
    c.skip(3);
    if (!c.ok) return false;
    size_t pos = c.pos, targets = 0;
    Box r;
    for (;;) {
        const BoxRead rr = nextBox(b.payload, b.size, &pos, &r);
        if (rr == BoxRead::End) return true;
        if (rr != BoxRead::Ok || m->refs.size() >= kMaxIsoEntries) return false;
        Cursor rc(r.payload, r.size);
        IsoRef ref;
        ref.type = r.type;
        ref.from = rc.id(version != 0);
        const uint16_t count = rc.u16();
        targets += count;
        if (targets > kMaxIsoRefTargets) return false;
        for (uint16_t k = 0; k < count && rc.ok; k++) ref.to.push_back(rc.id(version != 0));
        if (!rc.ok) return false;
        m->refs.push_back(std::move(ref));
    }
}

bool parseIpma(const Box& b, IsoMeta* m) {
    Cursor c(b.payload, b.size);
    const uint8_t version = c.u8();
    const uint32_t flags = c.u24();
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxIsoEntries) return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t id = c.id(version >= 1);
        const uint8_t n = c.u8();
        std::vector<uint16_t>& list = m->assoc[id];
        // One item's properties fit in one entry (n is a byte): boxes that repeat an item may not add up
        // to more, or reading them once for each reference would take minutes.
        if (list.size() + n > 255 || m->assoc.size() > kMaxIsoEntries) return false;
        for (uint8_t k = 0; k < n; k++) {
            const uint16_t index = (flags & 1) ? uint16_t(c.u16() & 0x7fff) : uint16_t(c.u8() & 0x7f);
            if (index != 0) list.push_back(index);
        }
        if (!c.ok) return false;
    }
    return true;
}

bool parseIprp(const Box& b, IsoMeta* m) {
    size_t pos = 0;
    Box child;
    for (;;) {
        const BoxRead r = nextBox(b.payload, b.size, &pos, &child);
        if (r == BoxRead::End) return true;
        if (r != BoxRead::Ok) return false;
        if (child.type == fourcc('i', 'p', 'c', 'o')) {
            size_t ppos = 0;
            Box prop;
            for (;;) {
                const BoxRead pr = nextBox(child.payload, child.size, &ppos, &prop);
                if (pr == BoxRead::End) break;
                if (pr != BoxRead::Ok || m->props.size() >= 0x7fff) return false;
                m->props.push_back(prop);
            }
        } else if (child.type == fourcc('i', 'p', 'm', 'a')) {
            if (!parseIpma(child, m)) return false;
        }
    }
}

bool parseMeta(const Box& b, IsoMeta* m) {
    if (b.size < 4) return false;
    size_t pos = 4;  // version and flags
    Box child;
    for (;;) {
        const BoxRead r = nextBox(b.payload, b.size, &pos, &child);
        if (r == BoxRead::End) return true;
        if (r != BoxRead::Ok) return false;
        switch (child.type) {
            case fourcc('p', 'i', 't', 'm'): {
                Cursor c(child.payload, child.size);
                const uint8_t version = c.u8();
                c.skip(3);
                m->primary = c.id(version != 0);
                if (!c.ok) return false;
                m->hasPrimary = true;
                break;
            }
            case fourcc('i', 'i', 'n', 'f'):
                if (!parseIinf(child, m)) return false;
                break;
            case fourcc('i', 'r', 'e', 'f'):
                if (!parseIref(child, m)) return false;
                break;
            case fourcc('i', 'p', 'r', 'p'):
                if (!parseIprp(child, m)) return false;
                break;
            default:
                break;
        }
    }
}

// The first track's tkhd width and height (16.16 fixed point) in a moov box, or false.
bool trackSize(const Box& moov, int* w, int* h) {
    size_t pos = 0;
    Box trak;
    while (nextBox(moov.payload, moov.size, &pos, &trak) == BoxRead::Ok) {
        if (trak.type != fourcc('t', 'r', 'a', 'k')) continue;
        size_t tpos = 0;
        Box tkhd;
        while (nextBox(trak.payload, trak.size, &tpos, &tkhd) == BoxRead::Ok) {
            if (tkhd.type != fourcc('t', 'k', 'h', 'd')) continue;
            Cursor c(tkhd.payload, tkhd.size);
            const uint8_t version = c.u8();
            c.skip(3);
            c.skip(version == 1 ? 8 + 8 + 4 + 4 + 8 : 4 + 4 + 4 + 4 + 4);  // times, track id, duration
            c.skip(8 + 2 + 2 + 2 + 2 + 36);  // reserved, layer, group, volume, reserved, matrix
            const uint32_t tw = c.u32() >> 16, th = c.u32() >> 16;
            if (c.ok && tw > 0 && th > 0 && tw <= 0x7fffffff && th <= 0x7fffffff) {
                *w = int(tw);
                *h = int(th);
                return true;
            }
        }
    }
    return false;
}

// A clap box's clean aperture in a w x h image, when its numbers are whole pixels inside it (as
// MIAF requires); false otherwise, and the image is shown whole.
bool clapRect(const Box& b, int w, int h, int* x, int* y, int* cw, int* ch) {
    Cursor c(b.payload, b.size);
    const uint32_t wN = c.u32(), wD = c.u32(), hN = c.u32(), hD = c.u32();
    const int32_t hoN = int32_t(c.u32());
    const uint32_t hoD = c.u32();
    const int32_t voN = int32_t(c.u32());
    const uint32_t voD = c.u32();
    if (!c.ok) return false;
    for (uint32_t d : {wD, hD, hoD, voD}) {
        if (d == 0 || d > 0x7fffffff) return false;
    }
    if (wN % wD != 0 || hN % hD != 0) return false;
    const int64_t width = wN / wD, height = hN / hD;
    if (width <= 0 || height <= 0 || width > w || height > h) return false;
    // left = (w - width) / 2 + hoN / hoD, as one fraction over 2 * hoD; the same for top.
    const int64_t lnum = (int64_t(w) - width) * int64_t(hoD) + 2 * int64_t(hoN), lden = 2 * int64_t(hoD);
    const int64_t tnum = (int64_t(h) - height) * int64_t(voD) + 2 * int64_t(voN), tden = 2 * int64_t(voD);
    if (lnum % lden != 0 || tnum % tden != 0) return false;
    const int64_t left = lnum / lden, top = tnum / tden;
    if (left < 0 || top < 0 || left + width > w || top + height > h) return false;
    *x = int(left);
    *y = int(top);
    *cw = int(width);
    *ch = int(height);
    return true;
}

bool isAlphaAux(const Box& auxC) {
    Cursor c(auxC.payload, auxC.size);
    c.skip(4);  // version and flags
    const size_t n = c.left();
    if (n == 0) return false;
    const char* s = reinterpret_cast<const char*>(c.here());
    const size_t len = strnlen(s, n);
    const std::string type(s, len);
    return type == "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha" || type == "urn:mpeg:hevc:2015:auxid:1";
}

// The format an item's pixels are coded in: hvc1 HEIF, av01 AVIF, a grid or overlay by its first
// input (dimg); Unknown for anything else (JPEG items, uncompressed, tone maps).
Format codedFormat(const IsoMeta& m, uint32_t id, int depth = 0) {
    const IsoItem* item = m.item(id);
    if (!item) return Format::Unknown;
    if (item->type == fourcc('h', 'v', 'c', '1')) return Format::Heif;
    if (item->type == fourcc('a', 'v', '0', '1')) return Format::Avif;
    if ((item->type == fourcc('g', 'r', 'i', 'd') || item->type == fourcc('i', 'o', 'v', 'l')) && depth == 0) {
        const uint32_t input = m.firstRef(fourcc('d', 'i', 'm', 'g'), id);
        return input != 0 ? codedFormat(m, input, depth + 1) : Format::Unknown;
    }
    return Format::Unknown;
}

HeaderResult readIsobmff(const uint8_t* d, size_t n, Header* h) {
    bool avis = false, majorAvif = false, haveMeta = false, moov = false;
    int trackW = 0, trackH = 0;
    IsoMeta meta;
    size_t pos = 0;
    Box b;
    for (;;) {
        const BoxRead r = nextBox(d, n, &pos, &b);
        if (r == BoxRead::End) break;
        if (r != BoxRead::Ok) {
            // The meta box says all there is to say about a still. Data cut short after it is the
            // decoder's to report (INCOMPLETE), and what follows the boxes (phones append data of their
            // own to a photo) is no reason to refuse the picture.
            if (haveMeta) break;
            return r == BoxRead::Bad ? HeaderResult::Invalid : HeaderResult::Incomplete;
        }
        if (b.type == fourcc('f', 't', 'y', 'p')) {
            for (size_t p = 0; p + 4 <= b.size; p += 4) {
                if (p == 4) continue;  // minor_version
                if (be32(b.payload + p) == fourcc('a', 'v', 'i', 's')) avis = true;
                if (p == 0 && be32(b.payload) == fourcc('a', 'v', 'i', 'f')) majorAvif = true;
            }
        } else if (b.type == fourcc('m', 'e', 't', 'a') && !haveMeta) {
            if (!parseMeta(b, &meta)) return HeaderResult::Invalid;
            haveMeta = true;
        } else if (b.type == fourcc('m', 'o', 'o', 'v') && !moov) {
            moov = trackSize(b, &trackW, &trackH);
        }
    }
    if (!haveMeta || !meta.hasPrimary) {
        // An AVIF image sequence with no still image: the track's size.
        if (!(avis && moov)) return moov ? HeaderResult::Unsupported : HeaderResult::Invalid;
        h->format = Format::Avif;
        h->width = h->storedWidth = trackW;
        h->height = h->storedHeight = trackH;
        h->animated = true;
        return HeaderResult::Ok;
    }
    const Format f = codedFormat(meta, meta.primary);
    if (f == Format::Unknown) return meta.item(meta.primary) ? HeaderResult::Unsupported : HeaderResult::Invalid;
    int sw = 0, sh = 0, angle = 0, axis = -1;
    bool mirrorFirst = false, sawIrot = false;
    const Box* clap = nullptr;
    for (const Box* p : meta.propsOf(meta.primary)) {
        Cursor c(p->payload, p->size);
        if (p->type == fourcc('i', 's', 'p', 'e')) {
            c.skip(4);
            const uint32_t w = c.u32(), ht = c.u32();
            if (!c.ok || !sizeOk(w, ht)) return HeaderResult::Invalid;
            sw = int(w);
            sh = int(ht);
        } else if (p->type == fourcc('i', 'r', 'o', 't')) {
            angle = c.u8() & 3;
            sawIrot = true;
        } else if (p->type == fourcc('i', 'm', 'i', 'r')) {
            axis = c.u8() & 1;
            mirrorFirst = !sawIrot;
        } else if (p->type == fourcc('c', 'l', 'a', 'p')) {
            clap = p;
        }
    }
    if (sw <= 0 || sh <= 0) return HeaderResult::Invalid;  // ispe is mandatory
    h->format = f;
    h->storedWidth = sw;
    h->storedHeight = sh;
    int cw = sw, ch = sh;
    if (clap && clapRect(*clap, sw, sh, &h->cropX, &h->cropY, &cw, &ch) && (cw != sw || ch != sh)) {
        h->cropWidth = cw;
        h->cropHeight = ch;
    } else {
        h->cropX = h->cropY = 0;
        cw = sw;
        ch = sh;
    }
    h->orientation = heifOrientation(angle, axis, mirrorFirst && axis >= 0 && angle != 0);
    const bool swap = h->orientation >= 5;
    h->width = swap ? ch : cw;
    h->height = swap ? cw : ch;
    // Alpha: an auxiliary item (auxl) of the primary whose auxC names alpha. HEIF is decoded
    // without its alpha plane (decodeHeif), so a HEIF image is opaque.
    if (f == Format::Avif) {
        for (const IsoRef& r : meta.refs) {
            if (r.type != fourcc('a', 'u', 'x', 'l') ||
                std::find(r.to.begin(), r.to.end(), meta.primary) == r.to.end()) {
                continue;
            }
            for (const Box* p : meta.propsOf(r.from)) {
                if (p->type == fourcc('a', 'u', 'x', 'C') && isAlphaAux(*p)) h->hasAlpha = true;
            }
        }
        // The major brand decides between a still image and its track, as libavif's AUTO source
        // (Android's) does: major avif is the still even with avis among the compatible brands.
        h->animated = avis && moov && !majorAvif;
    }
    return HeaderResult::Ok;
}

// Bilinear or area contributions of source samples to each destination sample along one axis.
struct Contribution {
    int first = 0;
    std::vector<float> weights;
};

std::vector<Contribution> contributions(int srcN, int dstN) {
    std::vector<Contribution> out(static_cast<size_t>(dstN));
    const double scale = double(srcN) / double(dstN);
    for (int o = 0; o < dstN; o++) {
        Contribution& c = out[size_t(o)];
        if (dstN < srcN) {
            const double start = o * scale, end = (o + 1) * scale;
            const int first = int(std::floor(start));
            const int last = std::min(srcN - 1, int(std::ceil(end)) - 1);
            c.first = first;
            for (int s = first; s <= last; s++) {
                const double overlap = std::min(end, double(s + 1)) - std::max(start, double(s));
                c.weights.push_back(float(std::max(0.0, overlap) / scale));
            }
        } else {
            double x = (o + 0.5) * scale - 0.5;
            if (x < 0) x = 0;
            int x0 = int(std::floor(x));
            if (x0 > srcN - 1) x0 = srcN - 1;
            const float f = float(x - x0);
            c.first = x0;
            if (x0 + 1 < srcN && f > 0.f) {
                c.weights.push_back(1.f - f);
                c.weights.push_back(f);
            } else {
                c.weights.push_back(1.f);
            }
        }
    }
    return out;
}

uint8_t clampByte(float v) {
    if (v <= 0.f) return 0;
    if (v >= 255.f) return 255;
    return uint8_t(v + 0.5f);
}

}  // namespace

const char* mimeType(Format f) {
    switch (f) {
        case Format::Png:
            return "image/png";
        case Format::Jpeg:
            return "image/jpeg";
        case Format::Gif:
            return "image/gif";
        case Format::Webp:
            return "image/webp";
        case Format::Bmp:
            return "image/bmp";
        case Format::Heif:
            return "image/heif";
        case Format::Avif:
            return "image/avif";
        case Format::Unknown:
            break;
    }
    return "";
}

Format sniff(const uint8_t* d, size_t n) {
    static const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= 8 && memcmp(d, kPng, 8) == 0) return Format::Png;
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return Format::Jpeg;
    if (n >= 6 && (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0)) return Format::Gif;
    if (n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0) return Format::Webp;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return Format::Bmp;
    if (n >= 12 && memcmp(d + 4, "ftyp", 4) == 0) {
        auto isHeif = [](const uint8_t* brand) {
            static const char* const kHeif[] = {"heic", "heix", "hevc", "hevx", "heim", "heis", "mif1", "msf1"};
            for (const char* b : kHeif) {
                if (memcmp(brand, b, 4) == 0) return true;
            }
            return false;
        };
        auto isAvif = [](const uint8_t* brand) {
            return memcmp(brand, "avif", 4) == 0 || memcmp(brand, "avis", 4) == 0;
        };
        if (isAvif(d + 8)) return Format::Avif;
        // mif1 and msf1 are shared by HEIF and AVIF: the compatible brands tell them apart. And they
        // alone may say that the file is a picture: a writer is free to put a brand of its own first.
        bool heif = isHeif(d + 8);
        const size_t boxEnd = std::min<size_t>(n, be32(d));
        for (size_t p = 16; p + 4 <= boxEnd; p += 4) {
            if (isAvif(d + p)) return Format::Avif;
            heif = heif || isHeif(d + p);
        }
        if (heif) return Format::Heif;
    }
    return Format::Unknown;
}

bool libraryAvailable(Format f) {
    switch (f) {
        case Format::Bmp:
            return true;  // read here
#if defined(NANOCOMPAT_HAVE_PNG)
        case Format::Png:
            return true;
#endif
#if defined(NANOCOMPAT_HAVE_JPEG)
        case Format::Jpeg:
            return true;
#endif
#if defined(NANOCOMPAT_HAVE_WEBP)
        case Format::Webp:
            return true;
#endif
#if defined(NANOCOMPAT_HAVE_GIF)
        case Format::Gif:
            return true;
#endif
#if defined(NANOCOMPAT_HAVE_AVIF)
        case Format::Avif:
            return true;
#endif
#if defined(NANOCOMPAT_HAVE_HEIF)
        case Format::Heif:
            return true;
#endif
        default:
            return false;
    }
}

HeaderResult readHeader(const uint8_t* data, size_t size, Header* out) {
    Header h;
    h.format = sniff(data, size);
    HeaderResult r;
    switch (h.format) {
        case Format::Png:
            r = readPng(data, size, &h);
            break;
        case Format::Jpeg:
            r = readJpeg(data, size, &h);
            break;
        case Format::Gif:
            r = readGif(data, size, &h);
            break;
        case Format::Webp:
            r = readWebp(data, size, &h);
            break;
        case Format::Bmp:
            r = readBmp(data, size, &h);
            break;
        case Format::Heif:
        case Format::Avif:
            r = readIsobmff(data, size, &h);
            break;
        default:
            return HeaderResult::Unsupported;
    }
    if (r == HeaderResult::Ok) *out = h;
    return r;
}

void premultiply(uint8_t* px, int w, int h, size_t stride) {
    for (int y = 0; y < h; y++) {
        uint8_t* p = px + size_t(y) * stride;
        for (int x = 0; x < w; x++, p += 4) {
            const unsigned a = p[3];
            if (a == 255) continue;
            p[0] = uint8_t((p[0] * a + 127) / 255);
            p[1] = uint8_t((p[1] * a + 127) / 255);
            p[2] = uint8_t((p[2] * a + 127) / 255);
        }
    }
}

void resample(const uint8_t* src, int sw, int sh, size_t sstride, uint8_t* dst, int dw, int dh, size_t dstride,
              bool hasAlpha, bool unpremulOut) {
    const std::vector<Contribution> cx = contributions(sw, dw);
    const std::vector<Contribution> cy = contributions(sh, dh);
    const size_t floats = size_t(dw) * 4;
    // A source row filtered across, into premultiplied floats, dw pixels.
    const auto filterRow = [&](const uint8_t* row, float* out) {
        for (int x = 0; x < dw; x++, out += 4) {
            const Contribution& c = cx[size_t(x)];
            float r = 0, g = 0, b = 0, a = 0;
            for (size_t k = 0; k < c.weights.size(); k++) {
                const uint8_t* p = row + size_t(c.first + int(k)) * 4;
                const float wt = c.weights[k];
                const float pa = hasAlpha ? p[3] / 255.f : 1.f;
                r += wt * p[0] * pa;
                g += wt * p[1] * pa;
                b += wt * p[2] * pa;
                a += wt * p[3];
            }
            out[0] = r;
            out[1] = g;
            out[2] = b;
            out[3] = a;
        }
    };
    // Only two filtered rows are held (all of a large photo's would be hundreds of megabytes): the rows
    // are asked for in order, and an output row shares at most its last two with the one before.
    std::vector<float> rows[2];
    int held[2] = {-1, -1};
    for (std::vector<float>& r : rows) r.resize(floats);
    std::vector<float> sum(floats);
    for (int y = 0; y < dh; y++) {
        const Contribution& c = cy[size_t(y)];
        std::fill(sum.begin(), sum.end(), 0.f);
        for (size_t k = 0; k < c.weights.size(); k++) {
            const int from = c.first + int(k), slot = from & 1;
            if (held[slot] != from) {
                filterRow(src + size_t(from) * sstride, rows[slot].data());
                held[slot] = from;
            }
            const float* p = rows[slot].data();
            const float wt = c.weights[k];
            for (size_t i = 0; i < floats; i++) sum[i] += wt * p[i];
        }
        // Back to bytes.
        uint8_t* out = dst + size_t(y) * dstride;
        const float* s = sum.data();
        for (int x = 0; x < dw; x++, out += 4, s += 4) {
            const float r = s[0], g = s[1], b = s[2], a = s[3];
            const uint8_t ab = hasAlpha ? clampByte(a) : 255;
            if (hasAlpha && unpremulOut) {
                if (ab == 0) {
                    out[0] = out[1] = out[2] = 0;
                } else {
                    const float k = 255.f / a;  // the unrounded alpha: no drift from rounding twice
                    out[0] = clampByte(r * k);
                    out[1] = clampByte(g * k);
                    out[2] = clampByte(b * k);
                }
            } else {
                // Premultiplied already (or opaque, where the two agree), cut to the alpha.
                out[0] = std::min(clampByte(r), ab);
                out[1] = std::min(clampByte(g), ab);
                out[2] = std::min(clampByte(b), ab);
            }
            out[3] = ab;
        }
    }
}

void applyOrientation(const uint8_t* src, int* w, int* h, int orientation, uint8_t* dst) {
    const int W = *w, H = *h;
    const bool swap = orientation >= 5 && orientation <= 8;
    const int dw = swap ? H : W, dh = swap ? W : H;
    for (int dy = 0; dy < dh; dy++) {
        for (int dx = 0; dx < dw; dx++) {
            int sx, sy;
            switch (orientation) {
                case 2: sx = W - 1 - dx; sy = dy; break;
                case 3: sx = W - 1 - dx; sy = H - 1 - dy; break;
                case 4: sx = dx; sy = H - 1 - dy; break;
                case 5: sx = dy; sy = dx; break;
                case 6: sx = dy; sy = H - 1 - dx; break;
                case 7: sx = W - 1 - dy; sy = H - 1 - dx; break;
                case 8: sx = W - 1 - dy; sy = dx; break;
                default: sx = dx; sy = dy; break;
            }
            memcpy(dst + (size_t(dy) * size_t(dw) + size_t(dx)) * 4, src + (size_t(sy) * size_t(W) + size_t(sx)) * 4, 4);
        }
    }
    *w = dw;
    *h = dh;
}

int decodeShrink(int w, int h, int wantW, int wantH) {
    for (int d = 8; d >= 2; d /= 2) {
        if (w / d >= std::max(1, wantW) && h / d >= std::max(1, wantH)) return d;
    }
    return 1;
}

int heifOrientation(int angle, int mirrorAxis, bool mirrorFirst) {
    // Each transform as a matrix on centred coordinates (x right, y down), stored to displayed:
    // (x, y) -> (a x + b y, c x + d y).
    struct M {
        int a, b, c, d;
    };
    auto after = [](M l, M r) {  // l applied after r
        return M{l.a * r.a + l.b * r.c, l.a * r.b + l.b * r.d, l.c * r.a + l.d * r.c, l.c * r.b + l.d * r.d};
    };
    const M ccw{0, 1, -1, 0};  // a quarter turn anti-clockwise: (x, y) -> (y, -x)
    M rot{1, 0, 0, 1};
    for (int i = 0; i < (angle & 3); i++) rot = after(ccw, rot);
    M mirror{1, 0, 0, 1};
    if (mirrorAxis == 0) mirror = M{1, 0, 0, -1};  // top and bottom exchanged
    if (mirrorAxis == 1) mirror = M{-1, 0, 0, 1};  // left and right exchanged
    const M t = mirrorFirst ? after(rot, mirror) : after(mirror, rot);
    // EXIF orientations 1 to 8 as the same matrices (applyOrientation's cases).
    static const M kExif[9] = {{0, 0, 0, 0},  {1, 0, 0, 1},  {-1, 0, 0, 1}, {-1, 0, 0, -1}, {1, 0, 0, -1},
                               {0, 1, 1, 0},  {0, -1, 1, 0}, {0, -1, -1, 0}, {0, 1, -1, 0}};
    for (int o = 1; o <= 8; o++) {
        const M& e = kExif[o];
        if (e.a == t.a && e.b == t.b && e.c == t.c && e.d == t.d) return o;
    }
    return 1;
}

}  // namespace img
}  // namespace nanocompat

using nanocompat::img::Format;
using nanocompat::img::Header;
using nanocompat::img::HeaderResult;

namespace {

// An animated image: frames composited on a canvas of the header's size, straight alpha.
class Animation {
 public:
    virtual ~Animation() = default;
    virtual int frameCount() const = 0;
    virtual int32_t repeatCount() const = 0;
    // The composited canvas at frame index (frames are rendered in order; going back rewinds).
    // nullptr on a decode error. Valid until the next call.
    virtual const uint8_t* frame(int index) = 0;
    virtual void info(int index, AImageDecoderFrameInfo* out) const = 0;
    // The header as the animation decodes it, where the file's meta box said otherwise (an AVIF
    // sequence's track may differ from its still image).
    virtual void adjustHeader(Header* /*h*/) const {}
};

#if defined(NANOCOMPAT_HAVE_GIF)
struct GifSource {
    const uint8_t* data;
    size_t size;
    size_t pos;
    bool ended;
};

int gifRead(GifFileType* gif, GifByteType* buf, int len) {
    GifSource* s = static_cast<GifSource*>(gif->UserData);
    if (len <= 0) return 0;
    const size_t k = std::min(size_t(len), s->size - s->pos);
    if (k == 0 && !s->ended) {  // the trailer, after the last frame kept
        s->ended = true;
        buf[0] = 0x3B;
        return 1;
    }
    memcpy(buf, s->data + s->pos, k);
    s->pos += k;
    return int(k);
}

class GifAnimation : public Animation {
 public:
    ~GifAnimation() override {
        if (mGif) {
            int err = 0;
            DGifCloseFile(mGif, &err);
        }
    }

    bool open(const uint8_t* data, size_t size, int w, int h) {
        // giflib unpacks every frame at once: it is given the whole frames the scan kept, no more.
        const nanocompat::img::GifScan scan = nanocompat::img::scanGif(data, size);
        if (scan.ends.empty()) return false;
        mSource = GifSource{data, scan.ends.back(), 0, false};
        int err = 0;
        mGif = DGifOpen(&mSource, gifRead, &err);
        if (!mGif) return false;
        if (DGifSlurp(mGif) != GIF_OK) {
            // Keep the frames before the broken one: those whose data was read to its end (some giflib
            // versions count the broken one in ImageCount, some do not).
            mFrames = 0;
            for (const size_t end : scan.ends) {
                if (end < mSource.pos && mFrames < mGif->ImageCount) mFrames++;
            }
        } else {
            mFrames = mGif->ImageCount;
        }
        if (mFrames < 1) return false;
        mW = w;
        mH = h;
        mRepeat = 0;
        for (int i = 0; i < mFrames && mRepeat == 0; i++) {
            const SavedImage& si = mGif->SavedImages[i];
            for (int e = 0; e + 1 < si.ExtensionBlockCount; e++) {
                const ExtensionBlock& b = si.ExtensionBlocks[e];
                const ExtensionBlock& next = si.ExtensionBlocks[e + 1];
                if (b.Function == APPLICATION_EXT_FUNC_CODE && b.ByteCount == 11 &&
                    memcmp(b.Bytes, "NETSCAPE2.0", 11) == 0 && next.ByteCount >= 3 && next.Bytes[0] == 1) {
                    const int loops = next.Bytes[1] | (next.Bytes[2] << 8);
                    mRepeat = loops == 0 ? int32_t(ANDROID_IMAGE_DECODER_INFINITE) : int32_t(loops);
                    break;
                }
            }
        }
        return true;
    }

    int frameCount() const override { return mFrames; }
    int32_t repeatCount() const override { return mFrames > 1 ? mRepeat : 0; }

    const uint8_t* frame(int index) override {
        if (index < 0 || index >= mFrames) return nullptr;
        if (mCanvas.empty()) mCanvas.assign(size_t(mW) * size_t(mH) * 4, 0);  // not for a size check alone
        if (index < mRendered) {
            std::fill(mCanvas.begin(), mCanvas.end(), 0);
            mRendered = -1;
        }
        while (mRendered < index) {
            const int k = mRendered + 1;
            if (k > 0) {
                const GraphicsControlBlock prev = gcb(k - 1);
                if (prev.DisposalMode == DISPOSE_BACKGROUND) {
                    clearRect(k - 1);
                } else if (prev.DisposalMode == DISPOSE_PREVIOUS && !mSaved.empty()) {
                    mCanvas = mSaved;
                }
            }
            if (gcb(k).DisposalMode == DISPOSE_PREVIOUS) mSaved = mCanvas;
            draw(k);
            mRendered = k;
        }
        return mCanvas.data();
    }

    void info(int index, AImageDecoderFrameInfo* out) const override {
        const GraphicsControlBlock g = gcb(index);
        const GifImageDesc& desc = mGif->SavedImages[index].ImageDesc;
        out->durationNs = int64_t(g.DelayTime) * 10 * 1000000;
        out->rect.left = std::max(0, desc.Left);
        out->rect.top = std::max(0, desc.Top);
        out->rect.right = std::min(mW, desc.Left + desc.Width);
        out->rect.bottom = std::min(mH, desc.Top + desc.Height);
        out->hasAlpha = g.TransparentColor != NO_TRANSPARENT_COLOR;
        out->disposeOp = g.DisposalMode == DISPOSE_BACKGROUND ? ANDROID_IMAGE_DECODER_DISPOSE_OP_BACKGROUND
                         : g.DisposalMode == DISPOSE_PREVIOUS ? ANDROID_IMAGE_DECODER_DISPOSE_OP_PREVIOUS
                                                              : ANDROID_IMAGE_DECODER_DISPOSE_OP_NONE;
        out->blendOp = ANDROID_IMAGE_DECODER_BLEND_OP_SRC_OVER;
    }

 private:
    GraphicsControlBlock gcb(int index) const {
        GraphicsControlBlock g;
        g.DisposalMode = DISPOSAL_UNSPECIFIED;
        g.UserInputFlag = false;
        g.DelayTime = 0;
        g.TransparentColor = NO_TRANSPARENT_COLOR;
        DGifSavedExtensionToGCB(mGif, index, &g);
        return g;
    }

    void clearRect(int index) {
        const GifImageDesc& desc = mGif->SavedImages[index].ImageDesc;
        for (int y = std::max(0, desc.Top); y < std::min(mH, desc.Top + desc.Height); y++) {
            for (int x = std::max(0, desc.Left); x < std::min(mW, desc.Left + desc.Width); x++) {
                memset(&mCanvas[(size_t(y) * size_t(mW) + size_t(x)) * 4], 0, 4);
            }
        }
    }

    void draw(int index) {
        const SavedImage& si = mGif->SavedImages[index];
        const GifImageDesc& desc = si.ImageDesc;
        const ColorMapObject* cmap = desc.ColorMap ? desc.ColorMap : mGif->SColorMap;
        if (!cmap || !si.RasterBits) return;
        const int trans = gcb(index).TransparentColor;
        for (int y = 0; y < desc.Height; y++) {
            const int cy = desc.Top + y;
            if (cy < 0 || cy >= mH) continue;
            const GifByteType* row = si.RasterBits + size_t(y) * size_t(desc.Width);
            for (int x = 0; x < desc.Width; x++) {
                const int cx = desc.Left + x;
                if (cx < 0 || cx >= mW) continue;
                const int idx = row[x];
                if (idx == trans || idx >= cmap->ColorCount) continue;
                const GifColorType& c = cmap->Colors[idx];
                uint8_t* p = &mCanvas[(size_t(cy) * size_t(mW) + size_t(cx)) * 4];
                p[0] = c.Red;
                p[1] = c.Green;
                p[2] = c.Blue;
                p[3] = 255;
            }
        }
    }

    GifSource mSource{nullptr, 0, 0, false};
    GifFileType* mGif = nullptr;
    int mFrames = 0;
    int32_t mRepeat = 0;
    int mW = 0, mH = 0;
    std::vector<uint8_t> mCanvas;
    std::vector<uint8_t> mSaved;
    int mRendered = -1;
};
#endif  // NANOCOMPAT_HAVE_GIF

#if defined(NANOCOMPAT_HAVE_WEBP_DEMUX)
class WebpAnimation : public Animation {
 public:
    ~WebpAnimation() override {
        if (mDec) WebPAnimDecoderDelete(mDec);
    }

    bool open(const uint8_t* data, size_t size, int w, int h) {
        WebPAnimDecoderOptions opts;
        if (!WebPAnimDecoderOptionsInit(&opts)) return false;
        opts.color_mode = MODE_RGBA;
        opts.use_threads = 0;
        WebPData wd;
        wd.bytes = data;
        wd.size = size;
        mDec = WebPAnimDecoderNew(&wd, &opts);
        if (!mDec) return false;
        if (!WebPAnimDecoderGetInfo(mDec, &mInfo)) return false;
        // The canvas is copied out at the header's size.
        return mInfo.frame_count > 0 && int64_t(mInfo.canvas_width) == w && int64_t(mInfo.canvas_height) == h;
    }

    int frameCount() const override { return int(mInfo.frame_count); }
    int32_t repeatCount() const override {
        if (mInfo.frame_count <= 1) return 0;
        return mInfo.loop_count == 0 ? int32_t(ANDROID_IMAGE_DECODER_INFINITE) : int32_t(mInfo.loop_count) - 1;
    }

    const uint8_t* frame(int index) override {
        if (index < 0 || index >= frameCount()) return nullptr;
        if (index < mRendered) {
            WebPAnimDecoderReset(mDec);
            mRendered = -1;
            mCurrent = nullptr;
        }
        while (mRendered < index) {
            uint8_t* buf = nullptr;
            int timestamp = 0;
            if (!WebPAnimDecoderGetNext(mDec, &buf, &timestamp)) return nullptr;
            mCurrent = buf;
            mRendered++;
        }
        return mCurrent;
    }

    void info(int index, AImageDecoderFrameInfo* out) const override {
        const WebPDemuxer* demux = WebPAnimDecoderGetDemuxer(mDec);
        WebPIterator it;
        if (!demux || !WebPDemuxGetFrame(demux, index + 1, &it)) return;
        out->durationNs = int64_t(it.duration) * 1000000;
        out->rect.left = it.x_offset;
        out->rect.top = it.y_offset;
        out->rect.right = it.x_offset + it.width;
        out->rect.bottom = it.y_offset + it.height;
        out->hasAlpha = it.has_alpha != 0;
        out->disposeOp = it.dispose_method == WEBP_MUX_DISPOSE_BACKGROUND ? ANDROID_IMAGE_DECODER_DISPOSE_OP_BACKGROUND
                                                                          : ANDROID_IMAGE_DECODER_DISPOSE_OP_NONE;
        out->blendOp = it.blend_method == WEBP_MUX_NO_BLEND ? ANDROID_IMAGE_DECODER_BLEND_OP_SRC
                                                            : ANDROID_IMAGE_DECODER_BLEND_OP_SRC_OVER;
        WebPDemuxReleaseIterator(&it);
    }

 private:
    WebPAnimDecoder* mDec = nullptr;
    WebPAnimInfo mInfo{};
    const uint8_t* mCurrent = nullptr;
    int mRendered = -1;
};
#endif  // NANOCOMPAT_HAVE_WEBP_DEMUX

#if defined(NANOCOMPAT_HAVE_AVIF) || defined(NANOCOMPAT_HAVE_HEIF) || defined(NANOCOMPAT_HAVE_WEBP)
// HEIF and AVIF stills come out of their decoders as stored: the clean aperture (when the decoder
// did not apply it already: then the picture is still the stored size) and the orientation the
// header read from the meta box are applied here, in MIAF's order. A WebP has only an orientation.
void cropAndOrient(const Header& hd, std::vector<uint8_t>* px, int* w, int* h) {
    if (hd.cropWidth > 0 && *w == hd.storedWidth && *h == hd.storedHeight) {
        std::vector<uint8_t> cut(size_t(hd.cropWidth) * size_t(hd.cropHeight) * 4);
        for (int y = 0; y < hd.cropHeight; y++) {
            memcpy(&cut[size_t(y) * size_t(hd.cropWidth) * 4],
                   px->data() + (size_t(hd.cropY + y) * size_t(*w) + size_t(hd.cropX)) * 4, size_t(hd.cropWidth) * 4);
        }
        px->swap(cut);
        *w = hd.cropWidth;
        *h = hd.cropHeight;
    }
    if (hd.orientation != 1) {
        std::vector<uint8_t> turned(px->size());
        nanocompat::img::applyOrientation(px->data(), w, h, hd.orientation, turned.data());
        px->swap(turned);
    }
}
#endif

#if defined(NANOCOMPAT_HAVE_AVIF)
struct AvifDecoderDelete {
    void operator()(avifDecoder* d) const { avifDecoderDestroy(d); }
};
using AvifDecoderPtr = std::unique_ptr<avifDecoder, AvifDecoderDelete>;

int avifError(avifResult r) {
    switch (r) {
        case AVIF_RESULT_OK:
            return ANDROID_IMAGE_DECODER_SUCCESS;
        case AVIF_RESULT_TRUNCATED_DATA:
            return ANDROID_IMAGE_DECODER_INCOMPLETE;
        case AVIF_RESULT_NO_CODEC_AVAILABLE:
        case AVIF_RESULT_OUT_OF_MEMORY:
            return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        case AVIF_RESULT_DECODE_COLOR_FAILED:
        case AVIF_RESULT_DECODE_ALPHA_FAILED:
            return ANDROID_IMAGE_DECODER_ERROR;
        default:
            return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    }
}

// A parsed libavif decoder over data, set up as Nano decodes: one thread (the caller's), no Exif
// or XMP, no strict checks (the leniency of the decoders Android and browsers use), and the pixel
// cap. nullptr on failure, with *rc the result.
AvifDecoderPtr openAvif(const uint8_t* data, size_t size, avifDecoderSource source, int* rc) {
    AvifDecoderPtr dec(avifDecoderCreate());
    if (!dec) {
        *rc = ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        return nullptr;
    }
    dec->maxThreads = 1;
    dec->ignoreExif = AVIF_TRUE;
    dec->ignoreXMP = AVIF_TRUE;
    dec->strictFlags = AVIF_STRICT_DISABLED;
    dec->imageSizeLimit = uint32_t(kMaxPixels);
    dec->requestedSource = source;
    avifResult r = avifDecoderSetIOMemory(dec.get(), data, size);
    if (r == AVIF_RESULT_OK) r = avifDecoderParse(dec.get());
    *rc = avifError(r);
    if (r != AVIF_RESULT_OK) return nullptr;
    return dec;
}

// A decoded avifImage to tight straight-alpha RGBA8 (opaque when it has no alpha plane).
int avifToRgba(const avifImage* img, std::vector<uint8_t>* out, int* w, int* h) {
    if (img == nullptr || img->width == 0 || img->height == 0) return ANDROID_IMAGE_DECODER_ERROR;
    if (int64_t(img->width) * int64_t(img->height) > kMaxPixels) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
    out->resize(size_t(img->width) * size_t(img->height) * 4);
    avifRGBImage rgb;
    memset(&rgb, 0, sizeof rgb);
    avifRGBImageSetDefaults(&rgb, img);
    rgb.format = AVIF_RGB_FORMAT_RGBA;
    rgb.depth = 8;
    rgb.ignoreAlpha = AVIF_FALSE;
    rgb.alphaPremultiplied = AVIF_FALSE;
    rgb.maxThreads = 1;
    rgb.pixels = out->data();
    rgb.rowBytes = img->width * 4;
    const avifResult r = avifImageYUVToRGB(img, &rgb);
    if (r != AVIF_RESULT_OK) return r == AVIF_RESULT_OUT_OF_MEMORY ? ANDROID_IMAGE_DECODER_INTERNAL_ERROR
                                                                   : ANDROID_IMAGE_DECODER_ERROR;
    *w = int(img->width);
    *h = int(img->height);
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

int decodeAvif(const uint8_t* data, size_t size, const Header& hd, std::vector<uint8_t>* out, int* w, int* h) {
    int rc = ANDROID_IMAGE_DECODER_SUCCESS;
    AvifDecoderPtr dec = openAvif(data, size, AVIF_DECODER_SOURCE_PRIMARY_ITEM, &rc);
    if (!dec) return rc;
    const avifResult r = avifDecoderNextImage(dec.get());
    if (r != AVIF_RESULT_OK) return avifError(r);
    rc = avifToRgba(dec->image, out, w, h);
    if (rc == ANDROID_IMAGE_DECODER_SUCCESS) cropAndOrient(hd, out, w, h);
    return rc;
}

// An AVIF image sequence (avis): every frame is a whole picture of the track's size, so frames
// replace the canvas (blend SRC) and nothing is disposed. Not oriented: the track's transforms are
// not the still image's.
class AvifAnimation : public Animation {
 public:
    bool open(const uint8_t* data, size_t size) {
        int rc = ANDROID_IMAGE_DECODER_SUCCESS;
        // The track, by name: the header marks a file animated only when it has one (and AUTO's
        // choice differs between libavif versions).
        mDec = openAvif(data, size, AVIF_DECODER_SOURCE_TRACKS, &rc);
        if (!mDec || mDec->imageCount < 1 || mDec->image == nullptr) return false;
        mW = int(mDec->image->width);
        mH = int(mDec->image->height);
        return nanocompat::img::sizeOk(mW, mH) && int64_t(mW) * int64_t(mH) <= kMaxPixels;
    }

    int frameCount() const override { return mDec->imageCount; }
    int32_t repeatCount() const override {
        if (mDec->imageCount <= 1) return 0;
        // libavif's count is Android's (plays count + 1 times); unknown loops forever, as browsers do.
        return mDec->repetitionCount >= 0 ? int32_t(mDec->repetitionCount) : int32_t(ANDROID_IMAGE_DECODER_INFINITE);
    }

    const uint8_t* frame(int index) override {
        if (index < 0 || index >= frameCount()) return nullptr;
        if (index != mRendered) {
            mRendered = -1;
            if (avifDecoderNthImage(mDec.get(), uint32_t(index)) != AVIF_RESULT_OK) return nullptr;
            int w = 0, h = 0;
            if (avifToRgba(mDec->image, &mCanvas, &w, &h) != ANDROID_IMAGE_DECODER_SUCCESS || w != mW || h != mH) {
                return nullptr;
            }
            mRendered = index;
        }
        return mCanvas.data();
    }

    void info(int index, AImageDecoderFrameInfo* out) const override {
        avifImageTiming timing;
        memset(&timing, 0, sizeof timing);
        if (avifDecoderNthImageTiming(mDec.get(), uint32_t(index), &timing) == AVIF_RESULT_OK && timing.duration > 0) {
            out->durationNs = int64_t(std::llround(timing.duration * 1e9));
        }
        out->rect = ARect{0, 0, mW, mH};
        out->hasAlpha = mDec->alphaPresent != AVIF_FALSE;
        out->disposeOp = ANDROID_IMAGE_DECODER_DISPOSE_OP_NONE;
        out->blendOp = ANDROID_IMAGE_DECODER_BLEND_OP_SRC;
    }

    void adjustHeader(Header* h) const override {
        h->width = h->storedWidth = mW;
        h->height = h->storedHeight = mH;
        h->orientation = 1;
        h->cropX = h->cropY = h->cropWidth = h->cropHeight = 0;
        h->hasAlpha = mDec->alphaPresent != AVIF_FALSE;
    }

 private:
    AvifDecoderPtr mDec;
    int mW = 0, mH = 0;
    std::vector<uint8_t> mCanvas;
    int mRendered = -1;
};
#endif  // NANOCOMPAT_HAVE_AVIF

#if defined(NANOCOMPAT_HAVE_HEIF)
constexpr int kHeifIoBuffer = 64 * 1024;

struct MemSource {
    const uint8_t* data;
    size_t size;
    size_t pos;
};

int memRead(void* opaque, uint8_t* buf, int len) {
    MemSource* s = static_cast<MemSource*>(opaque);
    if (len <= 0) return 0;
    if (s->pos >= s->size) return AVERROR_EOF;
    const size_t k = std::min(size_t(len), s->size - s->pos);
    memcpy(buf, s->data + s->pos, k);
    s->pos += k;
    return int(k);
}

int64_t memSeek(void* opaque, int64_t offset, int whence) {
    MemSource* s = static_cast<MemSource*>(opaque);
    if (whence & AVSEEK_SIZE) return int64_t(s->size);
    whence &= ~AVSEEK_FORCE;
    int64_t to;
    if (whence == SEEK_SET) {
        to = offset;
    } else if (whence == SEEK_CUR) {
        to = int64_t(s->pos) + offset;
    } else if (whence == SEEK_END) {
        to = int64_t(s->size) + offset;
    } else {
        return AVERROR(EINVAL);
    }
    if (to < 0 || to > int64_t(s->size)) return AVERROR(EINVAL);
    s->pos = size_t(to);
    return to;
}

// A HEIF file opened by libavformat's mov demuxer over the decoder's bytes (no file, no protocol).
class HeifInput {
 public:
    HeifInput() = default;
    HeifInput(const HeifInput&) = delete;
    HeifInput& operator=(const HeifInput&) = delete;
    ~HeifInput() {
        avformat_close_input(&fmt);  // the AVIOContext is ours (custom I/O)
        if (io) {
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
    }

    int open(const uint8_t* data, size_t size) {
        src = MemSource{data, size, 0};
        uint8_t* buf = static_cast<uint8_t*>(av_malloc(kHeifIoBuffer));
        if (!buf) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        io = avio_alloc_context(buf, kHeifIoBuffer, 0, &src, memRead, nullptr, memSeek);
        if (!io) {
            av_free(buf);
            return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        }
        fmt = avformat_alloc_context();
        if (!fmt) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        fmt->pb = io;
        // avformat_open_input frees fmt (and sets it to nullptr) when it fails.
        if (avformat_open_input(&fmt, "", av_find_input_format("mov"), nullptr) < 0) {
            return ANDROID_IMAGE_DECODER_INVALID_INPUT;
        }
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }

    AVFormatContext* fmt = nullptr;
    AVIOContext* io = nullptr;
    MemSource src{nullptr, 0, 0};
};

// The primary image as the demuxer gives it: a tile-grid stream group (a grid or an overlay) or
// one stream (a single coded item). The primary item is marked default; tiles are dependent.
struct HeifPrimary {
    const AVStreamGroup* grid = nullptr;
    const AVStream* single = nullptr;
};

HeifPrimary heifPrimary(const AVFormatContext* fmt) {
    HeifPrimary p;
    for (unsigned i = 0; i < fmt->nb_stream_groups; i++) {
        const AVStreamGroup* g = fmt->stream_groups[i];
        if (g->type == AV_STREAM_GROUP_PARAMS_TILE_GRID && (g->disposition & AV_DISPOSITION_DEFAULT)) {
            p.grid = g;
            return p;
        }
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream* st = fmt->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && (st->disposition & AV_DISPOSITION_DEFAULT)) {
            p.single = st;
            return p;
        }
    }
    for (unsigned i = 0; i < fmt->nb_stream_groups; i++) {
        if (fmt->stream_groups[i]->type == AV_STREAM_GROUP_PARAMS_TILE_GRID) {
            p.grid = fmt->stream_groups[i];
            return p;
        }
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream* st = fmt->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_DEPENDENT)) {
            p.single = st;
            return p;
        }
    }
    return p;
}

// The one packet (the item's coded data) of each wanted stream.
class HeifPackets {
 public:
    explicit HeifPackets(size_t streams) : mPackets(streams, nullptr) {}
    HeifPackets(const HeifPackets&) = delete;
    HeifPackets& operator=(const HeifPackets&) = delete;
    ~HeifPackets() {
        for (AVPacket*& p : mPackets) av_packet_free(&p);
        av_packet_free(&mRead);
    }

    int read(AVFormatContext* fmt, const std::vector<char>& want) {
        const size_t needed = size_t(std::count(want.begin(), want.end(), 1));
        mRead = av_packet_alloc();
        if (!mRead) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        size_t got = 0;
        while (got < needed) {
            if (av_read_frame(fmt, mRead) < 0) return ANDROID_IMAGE_DECODER_INCOMPLETE;
            // A short read at the end of the data (a cut file) is marked corrupt by libavformat.
            if (mRead->flags & AV_PKT_FLAG_CORRUPT) return ANDROID_IMAGE_DECODER_INCOMPLETE;
            const int s = mRead->stream_index;
            if (s >= 0 && size_t(s) < want.size() && want[size_t(s)] && mPackets[size_t(s)] == nullptr) {
                mPackets[size_t(s)] = av_packet_alloc();
                if (!mPackets[size_t(s)]) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
                av_packet_move_ref(mPackets[size_t(s)], mRead);
                got++;
            } else {
                av_packet_unref(mRead);
            }
        }
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }

    const AVPacket* at(int stream) const { return mPackets[size_t(stream)]; }

 private:
    std::vector<AVPacket*> mPackets;
    AVPacket* mRead = nullptr;
};

// Decodes HEIF items (HEVC pictures, one per packet) to RGBA, one at a time on the caller's
// thread. The decoder is kept from one tile to the next while the tiles share their parameters
// (a grid's usually do), and flushed between them.
class HeifItemDecoder {
 public:
    HeifItemDecoder() = default;
    HeifItemDecoder(const HeifItemDecoder&) = delete;
    HeifItemDecoder& operator=(const HeifItemDecoder&) = delete;
    ~HeifItemDecoder() {
        avcodec_free_context(&mCtx);
        av_frame_free(&mFrame);
        sws_freeContext(mSws);
    }

    // The item's picture as tight RGBA8 in *out, its sides divided by shrink (1, 2, 4 or 8).
    int decode(const AVCodecParameters* par, const AVPacket* pkt, int shrink, std::vector<uint8_t>* out, int* w,
               int* h) {
        if (!par || !pkt) return ANDROID_IMAGE_DECODER_INCOMPLETE;
        if (!mFrame && !(mFrame = av_frame_alloc())) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        if (mCtx && sameStream(par)) {
            avcodec_flush_buffers(mCtx);
        } else {
            avcodec_free_context(&mCtx);
            mPar = nullptr;
            const AVCodec* codec = avcodec_find_decoder(par->codec_id);
            if (!codec) return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
            mCtx = avcodec_alloc_context3(codec);
            if (!mCtx) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
            if (avcodec_parameters_to_context(mCtx, par) < 0) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
            mCtx->thread_count = 1;  // the caller's thread only
            mCtx->max_pixels = kMaxPixels;
            if (avcodec_open2(mCtx, codec, nullptr) < 0) {
                avcodec_free_context(&mCtx);
                return ANDROID_IMAGE_DECODER_ERROR;
            }
            mPar = par;
        }
        if (avcodec_send_packet(mCtx, pkt) < 0) return ANDROID_IMAGE_DECODER_ERROR;
        const int drained = avcodec_send_packet(mCtx, nullptr);  // drain: the item is one picture
        (void)drained;
        av_frame_unref(mFrame);
        if (avcodec_receive_frame(mCtx, mFrame) < 0) return ANDROID_IMAGE_DECODER_ERROR;
        return toRgba(shrink, out, w, h);
    }

 private:
    bool sameStream(const AVCodecParameters* par) const {
        if (!mPar) return false;
        if (par == mPar) return true;
        return par->codec_id == mPar->codec_id && par->width == mPar->width && par->height == mPar->height &&
               par->extradata_size == mPar->extradata_size &&
               (par->extradata_size == 0 || memcmp(par->extradata, mPar->extradata, size_t(par->extradata_size)) == 0);
    }

    int toRgba(int shrink, std::vector<uint8_t>* out, int* w, int* h) {
        const int fw = mFrame->width, fh = mFrame->height;
        if (!nanocompat::img::sizeOk(fw, fh) || int64_t(fw) * int64_t(fh) > kMaxPixels) {
            return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        }
        const int dw = std::max(1, fw / shrink), dh = std::max(1, fh / shrink);
        // HEIF's unspecified matrix is BT.601 (as for JPEG); the output is full-range sRGB-coded RGB.
        const int space = mFrame->colorspace == AVCOL_SPC_BT709        ? SWS_CS_ITU709
                          : mFrame->colorspace == AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020
                                                                        : SWS_CS_ITU601;
        const int range = mFrame->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
        if (!mSws || fw != mSwsW || fh != mSwsH || mFrame->format != mSwsFormat || space != mSwsSpace ||
            range != mSwsRange || shrink != mSwsShrink) {
            sws_freeContext(mSws);
            // Shrunk, a pixel's brightness is the mean of a square of its own, so neighbouring tiles still
            // meet without a seam.
            const int scaler = shrink > 1 ? int(SWS_AREA) : int(SWS_BICUBIC);
            mSws = sws_getContext(fw, fh, static_cast<AVPixelFormat>(mFrame->format), dw, dh, AV_PIX_FMT_RGBA,
                                  scaler | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, nullptr, nullptr, nullptr);
            if (!mSws) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
            sws_setColorspaceDetails(mSws, sws_getCoefficients(space), range, sws_getCoefficients(SWS_CS_DEFAULT), 1,
                                     0, 1 << 16, 1 << 16);
            mSwsW = fw;
            mSwsH = fh;
            mSwsFormat = mFrame->format;
            mSwsSpace = space;
            mSwsRange = range;
            mSwsShrink = shrink;
        }
        out->resize(size_t(dw) * size_t(dh) * 4);
        uint8_t* dst[4] = {out->data(), nullptr, nullptr, nullptr};
        const int dstStride[4] = {dw * 4, 0, 0, 0};
        if (sws_scale(mSws, mFrame->data, mFrame->linesize, 0, fh, dst, dstStride) != dh) {
            return ANDROID_IMAGE_DECODER_ERROR;
        }
        *w = dw;
        *h = dh;
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }

    AVCodecContext* mCtx = nullptr;
    const AVCodecParameters* mPar = nullptr;
    AVFrame* mFrame = nullptr;
    struct SwsContext* mSws = nullptr;
    int mSwsW = 0, mSwsH = 0, mSwsFormat = -1, mSwsSpace = -1, mSwsRange = -1, mSwsShrink = 0;
};

// Copies tile (tw x th RGBA) onto the canvas at (x, y), clipped to it.
void blitTile(const std::vector<uint8_t>& tile, int tw, int th, std::vector<uint8_t>* canvas, int cw, int ch, int x,
              int y) {
    const int64_t x0 = std::max<int64_t>(0, x), y0 = std::max<int64_t>(0, y);
    const int64_t x1 = std::min<int64_t>(cw, int64_t(x) + tw), y1 = std::min<int64_t>(ch, int64_t(y) + th);
    if (x1 <= x0 || y1 <= y0) return;
    for (int64_t row = y0; row < y1; row++) {
        memcpy(canvas->data() + (size_t(row) * size_t(cw) + size_t(x0)) * 4,
               tile.data() + (size_t(row - y) * size_t(tw) + size_t(x0 - x)) * 4, size_t(x1 - x0) * 4);
    }
}

// A HEIF or HEIC still, stored orientation, at its stored size (the grid's output size, its ispe),
// opaque (the alpha item is not decoded, as Android's HEIF decoder gives opaque images). OA-83 and
// OQ-HEIF chose FFmpeg; libheif with libde265 would replace this function only.
// The sides are divided by 2, 4 or 8 while the result stays at least wantW x wantH (in stored
// orientation), tile by tile: a phone's 48 megapixel photo is 200 MB whole, and as much again to turn it.
int decodeHeif(const uint8_t* data, size_t size, const Header& hd, int wantW, int wantH, std::vector<uint8_t>* out,
               int* w, int* h) {
    HeifInput in;
    int rc = in.open(data, size);
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    AVFormatContext* fmt = in.fmt;
    const HeifPrimary primary = heifPrimary(fmt);
    if (!primary.grid && !primary.single) return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    std::vector<char> want(fmt->nb_streams, 0);
    if (primary.grid) {
        for (unsigned i = 0; i < primary.grid->nb_streams; i++) want[size_t(primary.grid->streams[i]->index)] = 1;
    } else {
        want[size_t(primary.single->index)] = 1;
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        fmt->streams[i]->discard = want[i] ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    HeifPackets packets(fmt->nb_streams);
    rc = packets.read(fmt, want);
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    HeifItemDecoder decoder;
    // A clean aperture is cut out in whole pixels of the full picture.
    int shrink = hd.cropWidth > 0 ? 1 : nanocompat::img::decodeShrink(hd.storedWidth, hd.storedHeight, wantW, wantH);
    if (primary.single) {
        rc = decoder.decode(primary.single->codecpar, packets.at(primary.single->index), shrink, out, w, h);
    } else {
        const AVStreamGroupTileGrid* grid = primary.grid->params.tile_grid;
        if (!grid || grid->nb_tiles == 0 || !nanocompat::img::sizeOk(grid->coded_width, grid->coded_height) ||
            int64_t(grid->coded_width) * int64_t(grid->coded_height) > kMaxSampledPixels) {
            return ANDROID_IMAGE_DECODER_INVALID_INPUT;
        }
        // Every tile must begin on a whole pixel of the shrunk picture.
        for (unsigned i = 0; i < grid->nb_tiles; i++) {
            while (grid->offsets[i].horizontal % shrink != 0 || grid->offsets[i].vertical % shrink != 0) shrink /= 2;
        }
        const int cw = std::max(1, grid->coded_width / shrink), ch = std::max(1, grid->coded_height / shrink);
        if (int64_t(cw) * int64_t(ch) > kMaxPixels) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        std::vector<uint8_t> canvas(size_t(cw) * size_t(ch) * 4);
        for (size_t i = 0; i < canvas.size(); i += 4) memcpy(&canvas[i], grid->background, 4);
        std::vector<uint8_t> tile;
        int64_t decoded = 0;
        for (unsigned i = 0; i < grid->nb_tiles; i++) {
            const unsigned idx = grid->offsets[i].idx;
            if (idx >= primary.grid->nb_streams) return ANDROID_IMAGE_DECODER_INVALID_INPUT;
            const AVStream* st = primary.grid->streams[idx];
            int tw = 0, th = 0;
            rc = decoder.decode(st->codecpar, packets.at(st->index), shrink, &tile, &tw, &th);
            if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
            // The tiles make one picture: a prepared file may lay whole pictures on each other for hours.
            decoded += int64_t(tw) * int64_t(th) * shrink * shrink;
            if (decoded > 4 * kMaxPixels) return ANDROID_IMAGE_DECODER_INVALID_INPUT;
            blitTile(tile, tw, th, &canvas, cw, ch, grid->offsets[i].horizontal / shrink,
                     grid->offsets[i].vertical / shrink);
        }
        // The reconstructed image is cut on the right and bottom to the grid's output size.
        const int ow = hd.storedWidth > 0 ? std::min(cw, std::max(1, hd.storedWidth / shrink)) : cw;
        const int oh = hd.storedHeight > 0 ? std::min(ch, std::max(1, hd.storedHeight / shrink)) : ch;
        if (ow == cw && oh == ch) {
            out->swap(canvas);
        } else {
            out->resize(size_t(ow) * size_t(oh) * 4);
            for (int y = 0; y < oh; y++) {
                memcpy(out->data() + size_t(y) * size_t(ow) * 4, canvas.data() + size_t(y) * size_t(cw) * 4,
                       size_t(ow) * 4);
            }
        }
        *w = ow;
        *h = oh;
        rc = ANDROID_IMAGE_DECODER_SUCCESS;
    }
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    for (size_t i = 3; i < out->size(); i += 4) (*out)[i] = 255;
    cropAndOrient(hd, out, w, h);
    return ANDROID_IMAGE_DECODER_SUCCESS;
}
#endif  // NANOCOMPAT_HAVE_HEIF

#if defined(NANOCOMPAT_HAVE_PNG) || defined(NANOCOMPAT_HAVE_JPEG)
// Makes room without throwing: the library's state must still be freed when there is none.
bool makeRoom(std::vector<uint8_t>* out, size_t n) {
    try {
        out->resize(n);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}
#endif

#if defined(NANOCOMPAT_HAVE_PNG)
int decodePng(const uint8_t* data, size_t size, std::vector<uint8_t>* out, int* w, int* h) {
    png_image image;
    memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, data, size)) return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    image.format = PNG_FORMAT_RGBA;
    // Else libpng takes 16 bits a channel with no gamma in the file for linear light, and the picture
    // comes out far too bright. Android takes it for sRGB, as every 8-bit one.
    image.flags |= PNG_IMAGE_FLAG_16BIT_sRGB;
    if (int64_t(image.width) * int64_t(image.height) > kMaxPixels || !makeRoom(out, PNG_IMAGE_SIZE(image))) {
        png_image_free(&image);
        return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
    }
    if (!png_image_finish_read(&image, nullptr, out->data(), 0, nullptr)) {
        png_image_free(&image);
        return ANDROID_IMAGE_DECODER_INCOMPLETE;
    }
    *w = int(image.width);
    *h = int(image.height);
    return ANDROID_IMAGE_DECODER_SUCCESS;
}
#endif

#if defined(NANOCOMPAT_HAVE_JPEG)
struct JpegError {
    jpeg_error_mgr pub;
    jmp_buf jump;
};

void jpegErrorExit(j_common_ptr cinfo) {
    longjmp(reinterpret_cast<JpegError*>(cinfo->err)->jump, 1);
}

void jpegQuiet(j_common_ptr) {}

// A progressive JPEG has around ten scans. Each goes over the whole picture, however few bytes it has
// in the file, so a prepared file could keep the decoder busy for hours.
constexpr int kMaxJpegScans = 100;

void jpegProgress(j_common_ptr cinfo) {
    if (cinfo->is_decompressor && reinterpret_cast<j_decompress_ptr>(cinfo)->input_scan_number > kMaxJpegScans) {
        cinfo->err->error_exit(cinfo);
    }
}

// What libjpeg may hold itself: all of a progressive picture's coefficients.
constexpr long kMaxJpegMemory = 256L << 20;

// Decodes to tight RGBA in stored orientation, sampled down by 1/2, 1/4 or 1/8 while the result
// stays at least wantW x wantH (in stored orientation). Only plain locals here: setjmp.
int decodeJpegStored(const uint8_t* data, size_t size, int wantW, int wantH, std::vector<uint8_t>* out, int* w,
                     int* h) {
    jpeg_decompress_struct cinfo;
    memset(&cinfo, 0, sizeof cinfo);
    jpeg_progress_mgr progress;
    memset(&progress, 0, sizeof progress);
    progress.progress_monitor = jpegProgress;
    JpegError jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegErrorExit;
    jerr.pub.output_message = jpegQuiet;
    // Before the first libjpeg call: creating the decoder may fail too.
    if (setjmp(jerr.jump)) {
        jpeg_destroy_decompress(&cinfo);
        return ANDROID_IMAGE_DECODER_INCOMPLETE;
    }
    jpeg_create_decompress(&cinfo);
    cinfo.mem->max_memory_to_use = kMaxJpegMemory;
    cinfo.progress = &progress;
    jpeg_mem_src(&cinfo, const_cast<unsigned char*>(data), static_cast<unsigned long>(size));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    }
    const bool cmyk = cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK;
    cinfo.out_color_space = cmyk ? JCS_CMYK : JCS_RGB;
    unsigned denom = 1;
    for (unsigned d = 8; d >= 2; d /= 2) {
        const unsigned sw = (cinfo.image_width + d - 1) / d, sh = (cinfo.image_height + d - 1) / d;
        if (int(sw) >= wantW && int(sh) >= wantH) {
            denom = d;
            break;
        }
    }
    cinfo.scale_num = 1;
    cinfo.scale_denom = denom;
    // The size first: starting a progressive picture reads all of it.
    jpeg_calc_output_dimensions(&cinfo);
    if (int64_t(cinfo.output_width) * int64_t(cinfo.output_height) > kMaxPixels) {
        jpeg_destroy_decompress(&cinfo);
        return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
    }
    jpeg_start_decompress(&cinfo);
    const unsigned ow = cinfo.output_width, oh = cinfo.output_height;
    const int comps = cinfo.output_components;
    if ((comps != 3 && comps != 4) || !makeRoom(out, size_t(ow) * size_t(oh) * 4)) {
        jpeg_destroy_decompress(&cinfo);
        return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
    }
    JSAMPARRAY row = (*cinfo.mem->alloc_sarray)(reinterpret_cast<j_common_ptr>(&cinfo), JPOOL_IMAGE,
                                                ow * unsigned(comps), 1);
    while (cinfo.output_scanline < oh) {
        const unsigned y = cinfo.output_scanline;
        if (jpeg_read_scanlines(&cinfo, row, 1) != 1) break;
        uint8_t* dst = out->data() + size_t(y) * size_t(ow) * 4;
        const uint8_t* src = row[0];
        for (unsigned x = 0; x < ow; x++, dst += 4, src += comps) {
            if (comps == 4) {
                // Adobe CMYK is stored inverted: R = C * K / 255 and so on.
                const unsigned k = src[3];
                dst[0] = uint8_t((src[0] * k + 127) / 255);
                dst[1] = uint8_t((src[1] * k + 127) / 255);
                dst[2] = uint8_t((src[2] * k + 127) / 255);
            } else {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
            }
            dst[3] = 255;
        }
    }
    const bool complete = cinfo.output_scanline >= oh;
    if (complete) jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    if (!complete) return ANDROID_IMAGE_DECODER_INCOMPLETE;
    *w = int(ow);
    *h = int(oh);
    return ANDROID_IMAGE_DECODER_SUCCESS;
}
#endif

}  // namespace

struct AImageDecoder {
    std::vector<uint8_t> owned;  // the data, for createFromFd
    const uint8_t* data = nullptr;
    size_t size = 0;
    Header header;
    AImageDecoderHeaderInfo info;
    int32_t targetW = 0, targetH = 0;
    bool hasCrop = false;
    ARect crop = {0, 0, 0, 0};
    bool unpremul = false;
    std::unique_ptr<Animation> anim;  // animated images only
    int frameIndex = 0;
    bool finished = false;

    int outW() const { return hasCrop ? crop.right - crop.left : targetW; }
    int outH() const { return hasCrop ? crop.bottom - crop.top : targetH; }
};

namespace {

// Decodes a still image to tight straight-alpha RGBA, at its full size or a size the library could
// reach cheaply on the way to the target (JPEG and HEIF sampling, WebP scaling). *w and *h are what it made.
int decodeStill(const AImageDecoder* d, std::vector<uint8_t>* out, int* w, int* h) {
    switch (d->header.format) {
        case Format::Bmp:
            return nanocompat::img::decodeBmp(d->data, d->size, out, w, h);
#if defined(NANOCOMPAT_HAVE_PNG)
        case Format::Png:
            return decodePng(d->data, d->size, out, w, h);
#endif
#if defined(NANOCOMPAT_HAVE_JPEG)
        case Format::Jpeg: {
            const int o = d->header.orientation;
            const bool swap = o >= 5;
            int sw = 0, sh = 0;
            const int rc = decodeJpegStored(d->data, d->size, swap ? d->targetH : d->targetW,
                                            swap ? d->targetW : d->targetH, out, &sw, &sh);
            if (rc != ANDROID_IMAGE_DECODER_SUCCESS || o == 1) {
                *w = sw;
                *h = sh;
                return rc;
            }
            std::vector<uint8_t> turned(out->size());
            nanocompat::img::applyOrientation(out->data(), &sw, &sh, o, turned.data());
            out->swap(turned);
            *w = sw;
            *h = sh;
            return rc;
        }
#endif
#if defined(NANOCOMPAT_HAVE_WEBP)
        case Format::Webp: {
            WebPDecoderConfig config;
            if (!WebPInitDecoderConfig(&config)) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
            if (WebPGetFeatures(d->data, d->size, &config.input) != VP8_STATUS_OK) {
                return ANDROID_IMAGE_DECODER_INVALID_INPUT;
            }
            // The target is the picture as shown; libwebp makes it as stored.
            const bool swap = d->header.orientation >= 5;
            const int wantW = swap ? d->targetH : d->targetW, wantH = swap ? d->targetW : d->targetH;
            int ow = config.input.width, oh = config.input.height;
            if (wantW != ow || wantH != oh) {
                config.options.use_scaling = 1;
                config.options.scaled_width = wantW;
                config.options.scaled_height = wantH;
                ow = wantW;
                oh = wantH;
            }
            if (int64_t(ow) * int64_t(oh) > kMaxPixels) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
            out->resize(size_t(ow) * size_t(oh) * 4);
            config.output.colorspace = MODE_RGBA;
            config.output.is_external_memory = 1;
            config.output.u.RGBA.rgba = out->data();
            config.output.u.RGBA.stride = ow * 4;
            config.output.u.RGBA.size = out->size();
            const VP8StatusCode st = WebPDecode(d->data, d->size, &config);
            WebPFreeDecBuffer(&config.output);
            if (st != VP8_STATUS_OK) {
                return st == VP8_STATUS_NOT_ENOUGH_DATA ? ANDROID_IMAGE_DECODER_INCOMPLETE
                                                        : ANDROID_IMAGE_DECODER_ERROR;
            }
            *w = ow;
            *h = oh;
            cropAndOrient(d->header, out, w, h);
            return ANDROID_IMAGE_DECODER_SUCCESS;
        }
#endif
#if defined(NANOCOMPAT_HAVE_GIF)
        case Format::Gif: {
            GifAnimation g;
            if (!g.open(d->data, d->size, d->header.width, d->header.height)) {
                return ANDROID_IMAGE_DECODER_INVALID_INPUT;
            }
            const uint8_t* canvas = g.frame(0);
            if (!canvas) return ANDROID_IMAGE_DECODER_ERROR;
            out->assign(canvas, canvas + size_t(d->header.width) * size_t(d->header.height) * 4);
            *w = d->header.width;
            *h = d->header.height;
            return ANDROID_IMAGE_DECODER_SUCCESS;
        }
#endif
#if defined(NANOCOMPAT_HAVE_AVIF)
        case Format::Avif:
            return decodeAvif(d->data, d->size, d->header, out, w, h);
#endif
#if defined(NANOCOMPAT_HAVE_HEIF)
        case Format::Heif: {
            const bool swap = d->header.orientation >= 5;
            return decodeHeif(d->data, d->size, d->header, swap ? d->targetH : d->targetW,
                              swap ? d->targetW : d->targetH, out, w, h);
        }
#endif
        default:
            return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
    }
}

std::unique_ptr<Animation> openAnimation(const AImageDecoder* d) {
    switch (d->header.format) {
#if defined(NANOCOMPAT_HAVE_GIF)
        case Format::Gif: {
            auto g = std::make_unique<GifAnimation>();
            if (!g->open(d->data, d->size, d->header.width, d->header.height)) return nullptr;
            return g;
        }
#endif
#if defined(NANOCOMPAT_HAVE_WEBP_DEMUX)
        case Format::Webp: {
            auto a = std::make_unique<WebpAnimation>();
            if (!a->open(d->data, d->size, d->header.width, d->header.height)) return nullptr;
            return a;
        }
#endif
#if defined(NANOCOMPAT_HAVE_AVIF)
        case Format::Avif: {
            auto a = std::make_unique<AvifAnimation>();
            if (!a->open(d->data, d->size)) return nullptr;
            return a;
        }
#endif
        default:
            return nullptr;
    }
}

// Copies the cropped region of tight RGBA src (sw wide) into the caller's buffer, premultiplying
// when asked.
void copyOut(const AImageDecoder* d, const uint8_t* src, int sw, uint8_t* dst, size_t stride, bool premul) {
    const int x0 = d->hasCrop ? d->crop.left : 0;
    const int y0 = d->hasCrop ? d->crop.top : 0;
    const int w = d->outW(), h = d->outH();
    for (int y = 0; y < h; y++) {
        uint8_t* row = dst + size_t(y) * stride;
        memcpy(row, src + ((size_t(y0 + y) * size_t(sw)) + size_t(x0)) * 4, size_t(w) * 4);
        if (premul) nanocompat::img::premultiply(row, w, 1, stride);
    }
}

}  // namespace

extern "C" const char* AImageDecoder_resultToString(int result) {
    switch (result) {
        case ANDROID_IMAGE_DECODER_SUCCESS: return "ANDROID_IMAGE_DECODER_SUCCESS";
        case ANDROID_IMAGE_DECODER_INCOMPLETE: return "ANDROID_IMAGE_DECODER_INCOMPLETE";
        case ANDROID_IMAGE_DECODER_ERROR: return "ANDROID_IMAGE_DECODER_ERROR";
        case ANDROID_IMAGE_DECODER_INVALID_CONVERSION: return "ANDROID_IMAGE_DECODER_INVALID_CONVERSION";
        case ANDROID_IMAGE_DECODER_INVALID_SCALE: return "ANDROID_IMAGE_DECODER_INVALID_SCALE";
        case ANDROID_IMAGE_DECODER_BAD_PARAMETER: return "ANDROID_IMAGE_DECODER_BAD_PARAMETER";
        case ANDROID_IMAGE_DECODER_INVALID_INPUT: return "ANDROID_IMAGE_DECODER_INVALID_INPUT";
        case ANDROID_IMAGE_DECODER_SEEK_ERROR: return "ANDROID_IMAGE_DECODER_SEEK_ERROR";
        case ANDROID_IMAGE_DECODER_INTERNAL_ERROR: return "ANDROID_IMAGE_DECODER_INTERNAL_ERROR";
        case ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT: return "ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT";
        case ANDROID_IMAGE_DECODER_FINISHED: return "ANDROID_IMAGE_DECODER_FINISHED";
        case ANDROID_IMAGE_DECODER_INVALID_STATE: return "ANDROID_IMAGE_DECODER_INVALID_STATE";
        default: return nullptr;
    }
}

extern "C" int AImageDecoder_createFromBuffer(const void* buffer, size_t length, AImageDecoder** outDecoder) try {
    if (outDecoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    *outDecoder = nullptr;
    if (buffer == nullptr || length == 0) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    const uint8_t* data = static_cast<const uint8_t*>(buffer);
    const Format f = nanocompat::img::sniff(data, length);
    // HEIF and AVIF share their container: the meta box, not the brands, says which one it is.
    const bool isobmff = f == Format::Heif || f == Format::Avif;
    if (f == Format::Unknown || (isobmff ? !nanocompat::img::libraryAvailable(Format::Heif) &&
                                               !nanocompat::img::libraryAvailable(Format::Avif)
                                         : !nanocompat::img::libraryAvailable(f))) {
        return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
    }
    Header h;
    switch (nanocompat::img::readHeader(data, length, &h)) {
        case HeaderResult::Ok:
            break;
        case HeaderResult::Incomplete:
            return ANDROID_IMAGE_DECODER_INCOMPLETE;
        case HeaderResult::Invalid:
            return ANDROID_IMAGE_DECODER_INVALID_INPUT;
        case HeaderResult::Unsupported:
            return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
    }
    if (!nanocompat::img::libraryAvailable(h.format)) return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
    const bool sampled = h.format == Format::Jpeg || h.format == Format::Heif;
    const int64_t most = sampled ? kMaxSampledPixels : kMaxPixels;
    if (int64_t(h.width) * int64_t(h.height) > most || int64_t(h.storedWidth) * int64_t(h.storedHeight) > most) {
        return ANDROID_IMAGE_DECODER_INVALID_INPUT;
    }
    std::unique_ptr<AImageDecoder> d(new AImageDecoder());
    d->data = data;
    d->size = length;
    d->header = h;
    if (h.animated) {
        d->anim = openAnimation(d.get());
        if (!d->anim) {
            // No animation support for it here (WebP without libwebpdemux): the caller falls back.
            if (h.format == Format::Webp) {
                return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
            }
            return ANDROID_IMAGE_DECODER_INVALID_INPUT;
        }
        d->anim->adjustHeader(&d->header);
        // A one-frame animation still decodes through the animation path, but is not animated.
        d->header.animated = d->anim->frameCount() > 1;
    }
    d->info.width = d->header.width;
    d->info.height = d->header.height;
    d->info.mimeType = nanocompat::img::mimeType(d->header.format);
    d->info.alphaFlags = d->header.hasAlpha ? ANDROID_BITMAP_FLAGS_ALPHA_PREMUL : ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE;
    d->targetW = d->header.width;
    d->targetH = d->header.height;
    *outDecoder = d.release();
    return ANDROID_IMAGE_DECODER_SUCCESS;
} catch (const std::exception&) {  // no memory
    return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
}

extern "C" int AImageDecoder_createFromFd(int fd, AImageDecoder** outDecoder) try {
    if (outDecoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    *outDecoder = nullptr;
    if (fd < 0) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    // A plain file only (Android's needs one it can seek in): a pipe or a device may never end.
    struct stat st;
    if (fstat(fd, &st) != 0) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    const off_t here = S_ISREG(st.st_mode) ? lseek(fd, 0, SEEK_CUR) : off_t(-1);
    if (here < 0) return ANDROID_IMAGE_DECODER_SEEK_ERROR;
    const uint64_t left = st.st_size > here ? uint64_t(st.st_size - here) : 0;
    if (left > kMaxFileBytes) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
    std::vector<uint8_t> bytes;
    uint8_t buf[65536];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            return ANDROID_IMAGE_DECODER_SEEK_ERROR;
        }
        if (n == 0) break;
        if (bytes.size() + size_t(n) > kMaxFileBytes) return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
        if (bytes.empty()) {
            // No picture, whatever its name says: the rest is not read.
            if (n >= 16 && nanocompat::img::sniff(buf, size_t(n)) == Format::Unknown) {
                return ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT;
            }
            bytes.reserve(size_t(left));
        }
        bytes.insert(bytes.end(), buf, buf + n);
    }
    if (bytes.empty()) return ANDROID_IMAGE_DECODER_INCOMPLETE;
    // The decoder keeps the bytes: move them in once it exists, so its pointers stay valid.
    AImageDecoder* d = nullptr;
    const int rc = AImageDecoder_createFromBuffer(bytes.data(), bytes.size(), &d);
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    d->owned.swap(bytes);  // the vector's heap buffer moves with it; d->data stays valid
    *outDecoder = d;
    return rc;
} catch (const std::exception&) {  // no memory
    return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
}

extern "C" void AImageDecoder_delete(AImageDecoder* decoder) { delete decoder; }

extern "C" int AImageDecoder_setAndroidBitmapFormat(AImageDecoder* decoder, int32_t format) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    return format == ANDROID_BITMAP_FORMAT_RGBA_8888 ? ANDROID_IMAGE_DECODER_SUCCESS
                                                     : ANDROID_IMAGE_DECODER_INVALID_CONVERSION;
}

extern "C" int AImageDecoder_setUnpremultipliedRequired(AImageDecoder* decoder, bool unpremultipliedRequired) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    decoder->unpremul = unpremultipliedRequired;
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" int AImageDecoder_setDataSpace(AImageDecoder* decoder, int32_t dataspace) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    return dataspace == 0 || dataspace == kDataSpaceSrgb ? ANDROID_IMAGE_DECODER_SUCCESS
                                                         : ANDROID_IMAGE_DECODER_INVALID_CONVERSION;
}

extern "C" int AImageDecoder_setTargetSize(AImageDecoder* decoder, int32_t width, int32_t height) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (width <= 0 || height <= 0) return ANDROID_IMAGE_DECODER_INVALID_SCALE;
    if (int64_t(width) * int64_t(height) > kMaxPixels) return ANDROID_IMAGE_DECODER_INVALID_SCALE;
    if (decoder->anim && (width != decoder->header.width || height != decoder->header.height)) {
        return ANDROID_IMAGE_DECODER_INVALID_SCALE;
    }
    if (decoder->hasCrop && (decoder->crop.right > width || decoder->crop.bottom > height)) {
        return ANDROID_IMAGE_DECODER_INVALID_SCALE;
    }
    decoder->targetW = width;
    decoder->targetH = height;
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" int AImageDecoder_computeSampledSize(const AImageDecoder* decoder, int sampleSize, int32_t* width,
                                                int32_t* height) {
    if (decoder == nullptr || width == nullptr || height == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (sampleSize < 1) return ANDROID_IMAGE_DECODER_INVALID_SCALE;
    *width = std::max(1, decoder->header.width / sampleSize);
    *height = std::max(1, decoder->header.height / sampleSize);
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" int AImageDecoder_setCrop(AImageDecoder* decoder, ARect crop) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (crop.left == 0 && crop.top == 0 && crop.right == 0 && crop.bottom == 0) {
        decoder->hasCrop = false;
        decoder->crop = crop;
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }
    if (crop.left < 0 || crop.top < 0 || crop.right <= crop.left || crop.bottom <= crop.top ||
        crop.right > decoder->targetW || crop.bottom > decoder->targetH) {
        return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    }
    decoder->hasCrop = true;
    decoder->crop = crop;
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" const AImageDecoderHeaderInfo* AImageDecoder_getHeaderInfo(const AImageDecoder* decoder) {
    return decoder ? &decoder->info : nullptr;
}

extern "C" int32_t AImageDecoderHeaderInfo_getWidth(const AImageDecoderHeaderInfo* info) {
    return info ? info->width : 0;
}

extern "C" int32_t AImageDecoderHeaderInfo_getHeight(const AImageDecoderHeaderInfo* info) {
    return info ? info->height : 0;
}

extern "C" const char* AImageDecoderHeaderInfo_getMimeType(const AImageDecoderHeaderInfo* info) {
    return info ? info->mimeType : nullptr;
}

extern "C" int32_t AImageDecoderHeaderInfo_getAndroidBitmapFormat(const AImageDecoderHeaderInfo* info) {
    return info ? ANDROID_BITMAP_FORMAT_RGBA_8888 : ANDROID_BITMAP_FORMAT_NONE;
}

extern "C" int AImageDecoderHeaderInfo_getAlphaFlags(const AImageDecoderHeaderInfo* info) {
    return info ? info->alphaFlags : int(ANDROID_IMAGE_DECODER_BAD_PARAMETER);
}

extern "C" int32_t AImageDecoderHeaderInfo_getDataSpace(const AImageDecoderHeaderInfo* info) {
    return info ? kDataSpaceSrgb : 0;
}

extern "C" size_t AImageDecoder_getMinimumStride(AImageDecoder* decoder) {
    return decoder ? size_t(decoder->outW()) * 4 : 0;
}

extern "C" int AImageDecoder_decodeImage(AImageDecoder* decoder, void* pixels, size_t stride, size_t size) try {
    if (decoder == nullptr || pixels == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    const size_t minStride = size_t(decoder->outW()) * 4;
    const int outH = decoder->outH();
    if (stride < minStride || stride % 4 != 0) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (size < stride * size_t(outH - 1) + minStride) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    uint8_t* dst = static_cast<uint8_t*>(pixels);
    const bool premulOut = decoder->header.hasAlpha && !decoder->unpremul;

    if (decoder->anim) {
        if (decoder->finished) return ANDROID_IMAGE_DECODER_FINISHED;
        const uint8_t* canvas = decoder->anim->frame(decoder->frameIndex);
        if (canvas == nullptr) return ANDROID_IMAGE_DECODER_ERROR;
        copyOut(decoder, canvas, decoder->header.width, dst, stride, premulOut);
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }

    std::vector<uint8_t> px;
    int w = 0, h = 0;
    const int rc = decodeStill(decoder, &px, &w, &h);
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    if (w == decoder->targetW && h == decoder->targetH) {
        copyOut(decoder, px.data(), w, dst, stride, premulOut);
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }
    if (!decoder->hasCrop) {
        nanocompat::img::resample(px.data(), w, h, size_t(w) * 4, dst, decoder->targetW, decoder->targetH, stride,
                                  decoder->header.hasAlpha, decoder->unpremul);
        return ANDROID_IMAGE_DECODER_SUCCESS;
    }
    std::vector<uint8_t> scaled(size_t(decoder->targetW) * size_t(decoder->targetH) * 4);
    nanocompat::img::resample(px.data(), w, h, size_t(w) * 4, scaled.data(), decoder->targetW, decoder->targetH,
                              size_t(decoder->targetW) * 4, decoder->header.hasAlpha, decoder->unpremul);
    copyOut(decoder, scaled.data(), decoder->targetW, dst, stride, false);
    return ANDROID_IMAGE_DECODER_SUCCESS;
} catch (const std::exception&) {  // no memory
    return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
}

extern "C" bool AImageDecoder_isAnimated(AImageDecoder* decoder) {
    return decoder != nullptr && decoder->header.animated;
}

extern "C" int32_t AImageDecoder_getRepeatCount(AImageDecoder* decoder) {
    if (decoder == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    return decoder->anim ? decoder->anim->repeatCount() : 0;
}

extern "C" int AImageDecoder_advanceFrame(AImageDecoder* decoder) try {
    if (decoder == nullptr || !decoder->anim) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (decoder->finished) return ANDROID_IMAGE_DECODER_FINISHED;
    // Render the current frame first if it was skipped: later frames are composited on it.
    if (decoder->anim->frame(decoder->frameIndex) == nullptr) return ANDROID_IMAGE_DECODER_ERROR;
    if (decoder->frameIndex + 1 >= decoder->anim->frameCount()) {
        decoder->finished = true;
        return ANDROID_IMAGE_DECODER_FINISHED;
    }
    decoder->frameIndex++;
    return ANDROID_IMAGE_DECODER_SUCCESS;
} catch (const std::exception&) {  // no memory
    return ANDROID_IMAGE_DECODER_INTERNAL_ERROR;
}

extern "C" int AImageDecoder_rewind(AImageDecoder* decoder) {
    if (decoder == nullptr || !decoder->anim) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    decoder->frameIndex = 0;
    decoder->finished = false;
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" AImageDecoderFrameInfo* AImageDecoderFrameInfo_create(void) {
    return new (std::nothrow) AImageDecoderFrameInfo();
}

extern "C" void AImageDecoderFrameInfo_delete(AImageDecoderFrameInfo* info) { delete info; }

extern "C" int AImageDecoder_getFrameInfo(AImageDecoder* decoder, AImageDecoderFrameInfo* info) {
    if (decoder == nullptr || info == nullptr) return ANDROID_IMAGE_DECODER_BAD_PARAMETER;
    if (decoder->finished) return ANDROID_IMAGE_DECODER_FINISHED;
    *info = AImageDecoderFrameInfo();
    if (decoder->anim) {
        decoder->anim->info(decoder->frameIndex, info);
    } else {
        info->rect = {0, 0, decoder->header.width, decoder->header.height};
        info->hasAlpha = decoder->header.hasAlpha;
    }
    return ANDROID_IMAGE_DECODER_SUCCESS;
}

extern "C" int64_t AImageDecoderFrameInfo_getDuration(const AImageDecoderFrameInfo* info) {
    return info ? info->durationNs : int64_t(ANDROID_IMAGE_DECODER_BAD_PARAMETER);
}

extern "C" ARect AImageDecoderFrameInfo_getFrameRect(const AImageDecoderFrameInfo* info) {
    if (!info) return ARect{0, 0, 0, 0};
    return info->rect;
}

extern "C" bool AImageDecoderFrameInfo_hasAlphaWithinBounds(const AImageDecoderFrameInfo* info) {
    return info ? info->hasAlpha : false;
}

extern "C" int32_t AImageDecoderFrameInfo_getDisposeOp(const AImageDecoderFrameInfo* info) {
    return info ? info->disposeOp : int32_t(ANDROID_IMAGE_DECODER_BAD_PARAMETER);
}

extern "C" int32_t AImageDecoderFrameInfo_getBlendOp(const AImageDecoderFrameInfo* info) {
    return info ? info->blendOp : int32_t(ANDROID_IMAGE_DECODER_BAD_PARAMETER);
}

extern "C" void AImageDecoder_setInternallyHandleDisposePrevious(AImageDecoder* /*decoder*/, bool /*handle*/) {}
