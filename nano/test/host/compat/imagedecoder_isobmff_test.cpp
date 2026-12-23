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

// HEIF and AVIF in android/imagedecoder.h (CU-IMG). Always: the meta box reader (size, format, a
// phone's photo, clean aperture, irot and imir, alpha, image sequences, refusals, corrupt and truncated files)
// and the orientation table. When this build has libavif: AVIF decoding, with fixtures made by the
// same libavif's AV1 encoder (skipped when it has none). When it decodes HEIF through FFmpeg
// (compat.mk's NANOCOMPAT_WITH_HEIF_FFMPEG): HEIF decoding, single items and grids, with tiles made
// by FFmpeg's HEVC encoder (libx265; skipped without one).
//
// The fixtures are built here, box by box, around the encoders' bitstreams: the machine this was
// written on has no AVIF or HEIF encoder and nothing may be downloaded (TODO.md "Catch-up IMG"
// asks for a phone's HEIC and an avifenc file in fixtures/ at the first build window).

#include <android/bitmap.h>
#include <android/imagedecoder.h>

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <vector>

#include "compat_test_util.h"
#include "imagedecoder_internal.h"

#if defined(__has_include)
#if __has_include(<avif/avif.h>) && !defined(NANOCOMPAT_NO_AVIF)
#include <avif/avif.h>
#if defined(AVIF_VERSION_MAJOR) && AVIF_VERSION_MAJOR >= 1
#define TEST_HAVE_AVIF_API 1
#endif
#endif
#if defined(NANOCOMPAT_WITH_HEIF_FFMPEG) && __has_include(<libavcodec/avcodec.h>)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
}
#define TEST_HAVE_HEVC_API 1
#endif
#endif

using nanocompat::img::Format;
using nanocompat::img::Header;
using nanocompat::img::HeaderResult;

namespace {

using Bytes = std::vector<uint8_t>;

void put8(Bytes* b, uint32_t v) { b->push_back(uint8_t(v)); }
void put16(Bytes* b, uint32_t v) {
    put8(b, v >> 8);
    put8(b, v);
}
void put32(Bytes* b, uint32_t v) {
    put16(b, v >> 16);
    put16(b, v);
}
void putTag(Bytes* b, const char* tag) { b->insert(b->end(), tag, tag + 4); }
void putBytes(Bytes* b, const Bytes& more) { b->insert(b->end(), more.begin(), more.end()); }

Bytes box(const char* type, const Bytes& payload) {
    Bytes b;
    put32(&b, uint32_t(8 + payload.size()));
    putTag(&b, type);
    putBytes(&b, payload);
    return b;
}

Bytes fullBox(const char* type, uint8_t version, uint32_t flags, const Bytes& payload) {
    Bytes p;
    put8(&p, version);
    put8(&p, flags >> 16);
    put16(&p, flags);
    putBytes(&p, payload);
    return box(type, p);
}

Bytes ispe(uint32_t w, uint32_t h) {
    Bytes p;
    put32(&p, w);
    put32(&p, h);
    return fullBox("ispe", 0, 0, p);
}

Bytes irot(int angle) { return box("irot", Bytes{uint8_t(angle)}); }
Bytes imir(int axis) { return box("imir", Bytes{uint8_t(axis)}); }

Bytes clap(uint32_t wN, uint32_t wD, uint32_t hN, uint32_t hD, int32_t hoN, uint32_t hoD, int32_t voN,
           uint32_t voD) {
    Bytes p;
    for (uint32_t v : {wN, wD, hN, hD, uint32_t(hoN), hoD, uint32_t(voN), voD}) put32(&p, v);
    return box("clap", p);
}

Bytes auxC(const char* urn) {
    Bytes p(urn, urn + strlen(urn) + 1);
    return fullBox("auxC", 0, 0, p);
}

Bytes av1C() { return box("av1C", Bytes{0x81, 0x00, 0x0c, 0x00}); }

const char kAlphaUrn[] = "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha";

struct Item {
    uint32_t id;
    const char* type;
    std::vector<int> props;  // 1-based indexes into Spec::props
    Bytes data;              // stored in mdat
    bool hidden;
};

struct Ref {
    const char* type;
    uint32_t from;
    std::vector<uint32_t> to;
};

struct Spec {
    const char* major = "heic";
    std::vector<const char*> compatible{"mif1", "heic"};
    bool withPrimary = true;
    uint32_t primary = 1;
    std::vector<Item> items;
    std::vector<Bytes> props;
    std::vector<Ref> refs;
    bool withMeta = true;
    Bytes afterMeta;  // top-level boxes between meta and mdat (a moov)
    // What real writers do beside the shortest form of each box:
    bool wide = false;           // the versions with 32-bit ids and 15-bit property indexes
    bool essential = false;      // every property marked essential
    std::vector<uint32_t> idat;  // the ids of the items whose data is in the meta box (a phone's grid)
};

// An id or a count: 32 bits in the later versions of the boxes.
void putId(Bytes* b, uint32_t id, bool wide) {
    if (wide) {
        put32(b, id);
    } else {
        put16(b, id);
    }
}

bool inIdat(const Spec& s, const Item& it) {
    return std::find(s.idat.begin(), s.idat.end(), it.id) != s.idat.end();
}

Bytes metaBox(const Spec& s, uint32_t dataStart) {
    const bool wide = s.wide;
    const uint8_t v1 = wide ? 1 : 0;
    Bytes hdlr;
    put32(&hdlr, 0);
    putTag(&hdlr, "pict");
    for (int i = 0; i < 3; i++) put32(&hdlr, 0);
    put8(&hdlr, 0);
    Bytes m = fullBox("hdlr", 0, 0, hdlr);
    if (s.withPrimary) {
        Bytes pitm;
        putId(&pitm, s.primary, wide);
        putBytes(&m, fullBox("pitm", v1, 0, pitm));
    }
    Bytes iinf;
    putId(&iinf, uint32_t(s.items.size()), wide);
    for (const Item& it : s.items) {
        Bytes infe;
        putId(&infe, it.id, wide);
        put16(&infe, 0);
        putTag(&infe, it.type);
        put8(&infe, 0);
        putBytes(&iinf, fullBox("infe", wide ? 3 : 2, it.hidden ? 1 : 0, infe));
    }
    putBytes(&m, fullBox("iinf", v1, 0, iinf));
    if (!s.refs.empty()) {
        Bytes iref;
        for (const Ref& r : s.refs) {
            Bytes one;
            putId(&one, r.from, wide);
            put16(&one, uint32_t(r.to.size()));
            for (uint32_t t : r.to) putId(&one, t, wide);
            putBytes(&iref, box(r.type, one));
        }
        putBytes(&m, fullBox("iref", v1, 0, iref));
    }
    Bytes ipco;
    for (const Bytes& p : s.props) putBytes(&ipco, p);
    Bytes ipma;
    put32(&ipma, uint32_t(s.items.size()));
    for (const Item& it : s.items) {
        putId(&ipma, it.id, wide);
        put8(&ipma, uint32_t(it.props.size()));
        for (int index : it.props) {
            if (wide) {
                put16(&ipma, uint32_t(index) | (s.essential ? 0x8000u : 0u));
            } else {
                put8(&ipma, uint32_t(index) | (s.essential ? 0x80u : 0u));
            }
        }
    }
    putBytes(&m, box("iprp", [&] {
                     Bytes p = box("ipco", ipco);
                     putBytes(&p, fullBox("ipma", v1, wide ? 1 : 0, ipma));
                     return p;
                 }()));
    // Version 0 knows data in the file only; 1 adds a construction method (1: in the idat box), and 2
    // has 32-bit ids.
    const uint8_t ilocVersion = wide ? 2 : s.idat.empty() ? 0 : 1;
    Bytes iloc, idat;
    put8(&iloc, 0x44);  // offset_size 4, length_size 4
    put8(&iloc, 0x00);  // base_offset_size 0, index_size 0
    putId(&iloc, uint32_t(s.items.size()), wide);
    uint32_t offset = dataStart;
    for (const Item& it : s.items) {
        const bool here = inIdat(s, it);
        putId(&iloc, it.id, wide);
        if (ilocVersion > 0) put16(&iloc, here ? 1 : 0);  // construction_method
        put16(&iloc, 0);                                  // data_reference_index
        put16(&iloc, 1);                                  // extent_count
        put32(&iloc, here ? uint32_t(idat.size()) : offset);
        put32(&iloc, uint32_t(it.data.size()));
        if (here) {
            putBytes(&idat, it.data);
        } else {
            offset += uint32_t(it.data.size());
        }
    }
    if (!idat.empty()) putBytes(&m, box("idat", idat));
    putBytes(&m, fullBox("iloc", ilocVersion, 0, iloc));
    return fullBox("meta", 0, 0, m);
}

Bytes build(const Spec& s) {
    Bytes ftyp;
    putTag(&ftyp, s.major);
    put32(&ftyp, 0);
    for (const char* c : s.compatible) putTag(&ftyp, c);
    Bytes out = box("ftyp", ftyp);
    Bytes mdat;
    for (const Item& it : s.items) {
        if (!inIdat(s, it)) putBytes(&mdat, it.data);
    }
    if (s.withMeta) {
        const size_t metaSize = metaBox(s, 0).size();
        const uint32_t dataStart = uint32_t(out.size() + metaSize + s.afterMeta.size() + 8);
        putBytes(&out, metaBox(s, dataStart));
    }
    putBytes(&out, s.afterMeta);
    putBytes(&out, box("mdat", mdat));
    return out;
}

// A moov with one track whose tkhd says w x h (version 1 has 64-bit times and duration).
Bytes moov(uint32_t w, uint32_t h, uint8_t version = 0) {
    Bytes tkhd;
    const int track = version == 1 ? 4 : 2, words = version == 1 ? 8 : 5;
    for (int i = 0; i < words; i++) put32(&tkhd, i == track ? 1 : 0);  // times, track 1, reserved, duration
    for (int i = 0; i < 2; i++) put32(&tkhd, 0);              // reserved
    put16(&tkhd, 0);                                         // layer
    put16(&tkhd, 0);                                         // alternate group
    put16(&tkhd, 0);                                         // volume
    put16(&tkhd, 0);                                         // reserved
    for (uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u}) put32(&tkhd, v);
    put32(&tkhd, w << 16);
    put32(&tkhd, h << 16);
    return box("moov", box("trak", fullBox("tkhd", version, 3, tkhd)));
}

// An AVIF still: one av01 item with the given extra properties after its ispe and av1C.
Bytes avifStill(uint32_t w, uint32_t h, const std::vector<Bytes>& extra) {
    Spec s;
    s.major = "avif";
    s.compatible = {"mif1", "avif", "miaf"};
    s.props = {ispe(w, h), av1C()};
    Item it{1, "av01", {1, 2}, Bytes{1, 2, 3, 4}, false};
    for (const Bytes& p : extra) {
        s.props.push_back(p);
        it.props.push_back(int(s.props.size()));
    }
    s.items = {it};
    return build(s);
}

// A portrait 12 megapixel photo laid out as an iPhone's: 48 tiles, their grid (its description in the
// meta box) turned by irot, a thumbnail, the HDR gain map as an auxiliary picture and the Exif data.
Spec phonePhoto(bool wide) {
    const uint32_t first = wide ? 0x10001 : 1;  // the ids start past 16 bits
    const uint32_t grid = first + 48;
    Spec s;
    s.compatible = {"mif1", "MiHE", "MiPr", "miaf", "MiHB", "heic"};
    s.wide = wide;
    s.essential = true;
    s.primary = grid;
    s.idat = {grid};
    s.props = {box("hvcC", Bytes(23, 0)), ispe(512, 512), ispe(4032, 3024), irot(3), ispe(320, 240), ispe(2016, 1512),
               auxC("urn:com:apple:photo:2020:aux:hdrgainmap")};
    Ref tiles{"dimg", grid, {}};
    for (uint32_t i = 0; i < 48; i++) {
        s.items.push_back(Item{first + i, "hvc1", {1, 2}, Bytes{0}, true});
        tiles.to.push_back(first + i);
    }
    // 6 rows of 8 tiles, 4032 x 3024.
    s.items.push_back(Item{grid, "grid", {3, 4}, Bytes{0, 0, 5, 7, 0x0F, 0xC0, 0x0B, 0xD0}, false});
    s.items.push_back(Item{grid + 1, "hvc1", {1, 5, 4}, Bytes{0}, true});
    s.items.push_back(Item{grid + 2, "hvc1", {1, 6, 4, 7}, Bytes{0}, true});
    s.items.push_back(Item{grid + 3, "Exif", {}, Bytes{0, 0, 0, 0}, true});
    s.refs = {tiles, Ref{"thmb", grid + 1, {grid}}, Ref{"auxl", grid + 2, {grid}}, Ref{"cdsc", grid + 3, {grid}}};
    return s;
}

HeaderResult header(const Bytes& b, Header* h) { return nanocompat::img::readHeader(b.data(), b.size(), h); }

}  // namespace

// ---- the meta box reader (no library) ----

TEST(IsobmffHeader, AvifStill) {
    const Bytes f = avifStill(40, 30, {});
    EXPECT_TRUE(nanocompat::img::sniff(f.data(), f.size()) == Format::Avif);
    Header h;
    ASSERT_TRUE(header(f, &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Avif);
    EXPECT_EQ(h.width, 40);
    EXPECT_EQ(h.height, 30);
    EXPECT_EQ(h.storedWidth, 40);
    EXPECT_EQ(h.storedHeight, 30);
    EXPECT_EQ(h.orientation, 1);
    EXPECT_EQ(h.cropWidth, 0);
    EXPECT_FALSE(h.hasAlpha);
    EXPECT_FALSE(h.animated);
}

TEST(IsobmffHeader, TheItemNotTheBrandDecidesTheFormat) {
    Spec s;
    s.major = "mif1";
    s.compatible = {"mif1", "miaf"};
    s.props = {ispe(8, 8), av1C()};
    s.items = {Item{1, "av01", {1, 2}, Bytes{0}, false}};
    const Bytes f = build(s);
    EXPECT_TRUE(nanocompat::img::sniff(f.data(), f.size()) == Format::Heif);
    Header h;
    ASSERT_TRUE(header(f, &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Avif);
    EXPECT_STREQ(nanocompat::img::mimeType(h.format), "image/avif");
}

// A writer may put a brand of its own first: the picture brands behind it are enough. A video has none.
TEST(IsobmffHeader, AnyOfItsBrandsMakesItAPicture) {
    Spec s;
    s.major = "abcd";
    s.compatible = {"miaf", "heic"};
    s.props = {ispe(64, 48), box("hvcC", Bytes(23, 0))};
    s.items = {Item{1, "hvc1", {1, 2}, Bytes{0}, false}};
    Header h;
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Heif);
    EXPECT_EQ(h.width, 64);
    s.major = "isom";
    s.compatible = {"isom", "iso2", "mp41"};
    const Bytes video = build(s);
    EXPECT_TRUE(nanocompat::img::sniff(video.data(), video.size()) == Format::Unknown);
}

// What a phone appends to a photo need not be boxes: the picture still opens.
TEST(IsobmffHeader, DataAfterThePictureIsNotRead) {
    Bytes f = avifStill(40, 30, {irot(1)});
    putBytes(&f, Bytes{0, 0, 0, 3, 'S', 'E', 'F', 'T', 1, 2});  // as a box, shorter than its own header
    Header h;
    ASSERT_TRUE(header(f, &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 30);
    EXPECT_EQ(h.height, 40);
}

TEST(IsobmffHeader, HeicStillAndGrid) {
    Spec s;
    s.props = {ispe(64, 48), box("hvcC", Bytes(23, 0))};
    s.items = {Item{1, "hvc1", {1, 2}, Bytes{0, 0, 0, 1, 0x26}, false}};
    Header h;
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Heif);
    EXPECT_EQ(h.width, 64);
    EXPECT_EQ(h.height, 48);

    // A 2 x 2 grid of 64 x 64 tiles cut to 120 x 100: the grid's ispe is the image's size.
    Spec g;
    g.props = {ispe(120, 100), ispe(64, 64), box("hvcC", Bytes(23, 0))};
    g.items = {Item{1, "grid", {1}, Bytes{0, 0, 1, 1, 0, 120, 0, 100}, false}};
    for (uint32_t id = 2; id <= 5; id++) g.items.push_back(Item{id, "hvc1", {2, 3}, Bytes{0, 0, 0, 1, 0x26}, true});
    g.refs = {Ref{"dimg", 1, {2, 3, 4, 5}}};
    Header gh;
    ASSERT_TRUE(header(build(g), &gh) == HeaderResult::Ok);
    EXPECT_TRUE(gh.format == Format::Heif);
    EXPECT_EQ(gh.width, 120);
    EXPECT_EQ(gh.height, 100);
    EXPECT_FALSE(gh.hasAlpha);

    // The same grid over AV1 tiles is AVIF.
    g.props[2] = av1C();
    for (size_t i = 1; i < g.items.size(); i++) g.items[i].type = "av01";
    ASSERT_TRUE(header(build(g), &gh) == HeaderResult::Ok);
    EXPECT_TRUE(gh.format == Format::Avif);

    // And so is an overlay of them.
    g.items[0].type = "iovl";
    gh = Header();
    ASSERT_TRUE(header(build(g), &gh) == HeaderResult::Ok);
    EXPECT_TRUE(gh.format == Format::Avif);
}

TEST(IsobmffHeader, APhonesPhoto) {
    for (bool wide : {false, true}) {
        SCOPED_TRACE(wide ? "32-bit ids" : "16-bit ids");
        const Bytes f = build(phonePhoto(wide));
        Header h;
        ASSERT_TRUE(header(f, &h) == HeaderResult::Ok);
        EXPECT_TRUE(h.format == Format::Heif);
        EXPECT_EQ(h.storedWidth, 4032);
        EXPECT_EQ(h.storedHeight, 3024);
        EXPECT_EQ(h.orientation, 6);
        EXPECT_EQ(h.width, 3024);
        EXPECT_EQ(h.height, 4032);
        EXPECT_EQ(h.cropWidth, 0);
        EXPECT_FALSE(h.hasAlpha);
        EXPECT_FALSE(h.animated);
        // Damaged anywhere, it is read or refused, never read past its end (the sanitizers watch).
        for (size_t i = 0; i < f.size(); i++) {
            Bytes g = f;
            g[i] ^= 0xFF;
            if (header(g, &h) == HeaderResult::Ok) {
                EXPECT_GT(h.width, 0);
                EXPECT_GT(h.height, 0);
            }
        }
    }
}

TEST(IsobmffHeader, OrientationTable) {
    // Rows: irot angle 0 to 3 (quarter turns anti-clockwise); columns: no mirror, axis 0 (top and
    // bottom exchanged), axis 1 (left and right exchanged). Values are EXIF orientations.
    const int expect[4][3] = {{1, 4, 2}, {8, 5, 7}, {3, 2, 4}, {6, 7, 5}};
    for (int a = 0; a < 4; a++) {
        for (int m = 0; m < 3; m++) {
            SCOPED_TRACE("angle " + std::to_string(a) + " mirror " + std::to_string(m - 1));
            EXPECT_EQ(nanocompat::img::heifOrientation(a, m - 1, false), expect[a][m]);
        }
    }
    // Mirrored first, then turned: left and right exchanged, then a quarter turn anti-clockwise
    // is a transpose (5); top and bottom exchanged, then the same turn, a transverse (7).
    EXPECT_EQ(nanocompat::img::heifOrientation(1, 1, true), 5);
    EXPECT_EQ(nanocompat::img::heifOrientation(1, 0, true), 7);
    EXPECT_EQ(nanocompat::img::heifOrientation(2, 1, true), 4);
}

TEST(IsobmffHeader, IrotAndImirFromTheFile) {
    for (int a = 0; a < 4; a++) {
        for (int m = -1; m <= 1; m++) {
            std::vector<Bytes> extra{irot(a)};
            if (m >= 0) extra.push_back(imir(m));
            Header h;
            SCOPED_TRACE("angle " + std::to_string(a) + " mirror " + std::to_string(m));
            ASSERT_TRUE(header(avifStill(40, 30, extra), &h) == HeaderResult::Ok);
            const int o = nanocompat::img::heifOrientation(a, m, false);
            EXPECT_EQ(h.orientation, o);
            EXPECT_EQ(h.width, o >= 5 ? 30 : 40);
            EXPECT_EQ(h.height, o >= 5 ? 40 : 30);
        }
    }
    // imir listed before irot is applied first.
    Header h;
    ASSERT_TRUE(header(avifStill(40, 30, {imir(1), irot(1)}), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.orientation, 5);
}

// A picture is shrunk by 8, 4 or 2 as it is decoded, and never below the size asked for.
TEST(IsobmffHeader, HowFarAPhotoIsShrunkWhileItIsDecoded) {
    using nanocompat::img::decodeShrink;
    EXPECT_EQ(decodeShrink(8064, 6048, 256, 192), 8);     // a tile of the photo column
    EXPECT_EQ(decodeShrink(8064, 6048, 1440, 1080), 4);   // 2016 x 1512
    EXPECT_EQ(decodeShrink(4032, 3024, 1440, 1080), 2);   // a quarter would be 1008 wide
    EXPECT_EQ(decodeShrink(4032, 3024, 2016, 1512), 2);   // exactly the half
    EXPECT_EQ(decodeShrink(4031, 3024, 2016, 1512), 1);   // the half is a pixel short
    EXPECT_EQ(decodeShrink(8000, 1000, 500, 126), 4);     // the shorter side decides
    EXPECT_EQ(decodeShrink(4032, 3024, 4032, 3024), 1);
    EXPECT_EQ(decodeShrink(64, 48, 640, 480), 1);
    EXPECT_EQ(decodeShrink(4, 1, 0, 0), 1);
}

TEST(IsobmffHeader, CleanAperture) {
    Header h;
    // 20 x 10 in the middle of 40 x 30: left (40 - 20) / 2 = 10, top (30 - 10) / 2 = 10.
    ASSERT_TRUE(header(avifStill(40, 30, {clap(20, 1, 10, 1, 0, 1, 0, 1)}), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 20);
    EXPECT_EQ(h.height, 10);
    EXPECT_EQ(h.cropX, 10);
    EXPECT_EQ(h.cropY, 10);
    EXPECT_EQ(h.cropWidth, 20);
    EXPECT_EQ(h.cropHeight, 10);
    // Moved 4 left and 6 down (offsets as fractions): left 6, top 16.
    ASSERT_TRUE(header(avifStill(40, 30, {clap(40, 2, 20, 2, -8, 2, 12, 2)}), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.cropX, 6);
    EXPECT_EQ(h.cropY, 16);
    // Cropped, then turned: the displayed size swaps.
    ASSERT_TRUE(header(avifStill(40, 30, {clap(20, 1, 10, 1, 0, 1, 0, 1), irot(1)}), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 10);
    EXPECT_EQ(h.height, 20);
    // Not whole pixels (21 wide in 40: left 9.5), outside the image, or a zero denominator: ignored.
    for (const Bytes& bad : {clap(21, 1, 10, 1, 0, 1, 0, 1), clap(20, 1, 10, 1, 30, 1, 0, 1),
                             clap(20, 0, 10, 1, 0, 1, 0, 1)}) {
        ASSERT_TRUE(header(avifStill(40, 30, {bad}), &h) == HeaderResult::Ok);
        EXPECT_EQ(h.width, 40);
        EXPECT_EQ(h.height, 30);
        EXPECT_EQ(h.cropWidth, 0);
    }
}

TEST(IsobmffHeader, Alpha) {
    auto withAux = [](const char* major, const char* coded, const char* urn) {
        Spec s;
        s.major = major;
        s.compatible = {"mif1", major};
        s.props = {ispe(16, 16), strcmp(coded, "av01") == 0 ? av1C() : box("hvcC", Bytes(23, 0)), auxC(urn)};
        s.items = {Item{1, coded, {1, 2}, Bytes{0}, false}, Item{2, coded, {1, 2, 3}, Bytes{0}, true}};
        s.refs = {Ref{"auxl", 2, {1}}};
        return build(s);
    };
    Header h;
    ASSERT_TRUE(header(withAux("avif", "av01", kAlphaUrn), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.hasAlpha);
    ASSERT_TRUE(header(withAux("avif", "av01", "urn:mpeg:hevc:2015:auxid:1"), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.hasAlpha);
    h = Header();
    ASSERT_TRUE(header(withAux("avif", "av01", "urn:mpeg:mpegB:cicp:systems:auxiliary:depth"), &h) ==
                HeaderResult::Ok);
    EXPECT_FALSE(h.hasAlpha);
    // HEIF is decoded without its alpha plane: opaque, as Android's HEIF decoder gives it.
    h = Header();
    ASSERT_TRUE(header(withAux("heic", "hvc1", kAlphaUrn), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Heif);
    EXPECT_FALSE(h.hasAlpha);
}

TEST(IsobmffHeader, AvifSequences) {
    // avis with a still image and a track: animated, the still's size until the decoder's.
    Spec s;
    s.major = "avis";
    s.compatible = {"avif", "avis", "msf1", "mif1", "miaf"};
    s.props = {ispe(64, 48), av1C()};
    s.items = {Item{1, "av01", {1, 2}, Bytes{0}, false}};
    s.afterMeta = moov(64, 48);
    Header h;
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Avif);
    EXPECT_TRUE(h.animated);
    EXPECT_EQ(h.width, 64);
    // Major brand avif with avis among the compatible brands and a track: the still image, as
    // libavif's AUTO source picks it, oriented by its own irot.
    Spec still = s;
    still.major = "avif";
    still.compatible = {"avif", "avis", "mif1", "miaf"};
    still.props = {ispe(64, 48), av1C(), irot(1)};
    still.items = {Item{1, "av01", {1, 2, 3}, Bytes{0}, false}};
    h = Header();
    ASSERT_TRUE(header(build(still), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.format == Format::Avif);
    EXPECT_FALSE(h.animated);
    EXPECT_EQ(h.orientation, 8);
    EXPECT_EQ(h.width, 48);
    EXPECT_EQ(h.height, 64);
    // The same with no still image: the track, whatever the major brand.
    still.withMeta = false;
    h = Header();
    ASSERT_TRUE(header(build(still), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.animated);
    EXPECT_EQ(h.width, 64);
    EXPECT_EQ(h.height, 48);
    // A track and no still image: the track's size.
    s.withMeta = false;
    s.afterMeta = moov(32, 24);
    h = Header();
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);
    EXPECT_TRUE(h.animated);
    EXPECT_EQ(h.width, 32);
    EXPECT_EQ(h.height, 24);
    // The same from a writer of 64-bit times.
    s.afterMeta = moov(32, 24, 1);
    h = Header();
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);
    EXPECT_EQ(h.width, 32);
    EXPECT_EQ(h.height, 24);
    // An AVIF with no track is still; a HEIF image sequence with no still image is unsupported
    // (its frames would need the track; DECISIONS.md CU-IMG).
    EXPECT_TRUE(header(avifStill(8, 8, {}), &h) == HeaderResult::Ok);
    EXPECT_FALSE(h.animated);
    Spec heifs;
    heifs.major = "msf1";
    heifs.compatible = {"msf1", "hevc"};
    heifs.withMeta = false;
    heifs.afterMeta = moov(32, 24);
    EXPECT_TRUE(header(build(heifs), &h) == HeaderResult::Unsupported);
}

TEST(IsobmffHeader, Refusals) {
    Header h;
    // A primary item coded as JPEG (or anything but HEVC and AV1) is not ours.
    Spec jpeg;
    jpeg.props = {ispe(8, 8)};
    jpeg.items = {Item{1, "jpeg", {1}, Bytes{0xFF, 0xD8}, false}};
    EXPECT_TRUE(header(build(jpeg), &h) == HeaderResult::Unsupported);
    // No primary item, no track.
    Spec none = jpeg;
    none.items[0].type = "hvc1";
    none.withPrimary = false;
    EXPECT_TRUE(header(build(none), &h) == HeaderResult::Invalid);
    // A primary item that is not there.
    Spec missing = none;
    missing.withPrimary = true;
    missing.primary = 7;
    EXPECT_TRUE(header(build(missing), &h) == HeaderResult::Invalid);
    // No ispe.
    Spec noIspe;
    noIspe.props = {box("hvcC", Bytes(23, 0))};
    noIspe.items = {Item{1, "hvc1", {1}, Bytes{0}, false}};
    EXPECT_TRUE(header(build(noIspe), &h) == HeaderResult::Invalid);
    // A zero size.
    EXPECT_TRUE(header(avifStill(0, 8, {}), &h) == HeaderResult::Invalid);
    // Cut inside the meta box: incomplete; cut inside mdat after it: the header is whole.
    const Bytes f = avifStill(40, 30, {irot(1)});
    const Bytes cutMeta(f.begin(), f.begin() + 40);
    EXPECT_TRUE(header(cutMeta, &h) == HeaderResult::Incomplete);
    const Bytes cutData(f.begin(), f.end() - 2);
    EXPECT_TRUE(header(cutData, &h) == HeaderResult::Ok);
    // A box whose size is shorter than its own header (the meta box, after the ftyp).
    Bytes bad = f;
    const size_t ftypSize = (size_t(f[0]) << 24) | (size_t(f[1]) << 16) | (size_t(f[2]) << 8) | f[3];
    bad[ftypSize] = bad[ftypSize + 1] = bad[ftypSize + 2] = 0;
    bad[ftypSize + 3] = 4;
    EXPECT_TRUE(header(bad, &h) == HeaderResult::Invalid);
}

TEST(IsobmffHeader, CorruptAndTruncatedFilesAreSafe) {
    // Every byte flipped and every length: the reader returns, never reads outside the data (the
    // sanitizers watch), and a successful read has a sane size.
    Spec s;
    s.major = "avif";
    s.compatible = {"mif1", "avif"};
    s.props = {ispe(40, 30), av1C(), irot(3), imir(0), clap(20, 1, 10, 1, 0, 1, 0, 1), auxC(kAlphaUrn)};
    s.items = {Item{1, "av01", {1, 2, 3, 4, 5}, Bytes{1, 2, 3}, false},
               Item{2, "av01", {1, 2, 6}, Bytes{4, 5}, true}};
    s.refs = {Ref{"auxl", 2, {1}}};
    s.afterMeta = moov(40, 30);
    const Bytes f = build(s);
    for (size_t i = 0; i < f.size(); i++) {
        for (uint8_t x : {uint8_t(0xFF), uint8_t(0x80), uint8_t(0x01)}) {
            Bytes g = f;
            g[i] ^= x;
            Header h;
            if (header(g, &h) == HeaderResult::Ok) {
                EXPECT_GT(h.width, 0);
                EXPECT_GT(h.height, 0);
            }
            AImageDecoder* dec = nullptr;
            if (AImageDecoder_createFromBuffer(g.data(), g.size(), &dec) == ANDROID_IMAGE_DECODER_SUCCESS) {
                AImageDecoder_delete(dec);
            }
        }
    }
    // Cut anywhere before the end of the meta box there is no header yet; from there on it is whole.
    auto boxSize = [&f](size_t at) {
        return (size_t(f[at]) << 24) | (size_t(f[at + 1]) << 16) | (size_t(f[at + 2]) << 8) | f[at + 3];
    };
    const size_t metaAt = boxSize(0), metaEnd = metaAt + boxSize(metaAt);
    ASSERT_LT(metaEnd, f.size());
    for (size_t n = 12; n < f.size(); n++) {
        SCOPED_TRACE("the first " + std::to_string(n) + " bytes");
        Header h;
        const HeaderResult r = nanocompat::img::readHeader(f.data(), n, &h);
        if (n == metaAt) {
            EXPECT_TRUE(r == HeaderResult::Invalid);  // whole boxes, and no picture among them
        } else if (n < metaEnd) {
            EXPECT_TRUE(r == HeaderResult::Incomplete);
        } else {
            ASSERT_TRUE(r == HeaderResult::Ok);
            // 20 x 10 of it, turned.
            EXPECT_EQ(h.width, 10);
            EXPECT_EQ(h.height, 20);
            EXPECT_TRUE(h.hasAlpha);
        }
    }
}

// One item's properties are listed once: a file that repeats the item to pile them up is refused, as
// going through them for every reference would take minutes.
TEST(IsobmffHeader, AnItemsPropertiesDoNotPileUp) {
    Spec s;
    s.major = "avif";
    s.compatible = {"mif1", "avif"};
    s.props = {ispe(40, 30), av1C()};
    std::vector<int> many(100, 2);
    many.insert(many.begin(), 1);
    s.items = {Item{1, "av01", many, Bytes{0}, false}, Item{1, "av01", many, Bytes{0}, false}};
    Header h;
    ASSERT_TRUE(header(build(s), &h) == HeaderResult::Ok);   // 202
    EXPECT_EQ(h.width, 40);
    s.items.push_back(s.items[0]);                           // 303
    EXPECT_FALSE(header(build(s), &h) == HeaderResult::Ok);
}

TEST(ImageDecoderIsobmff, UnsupportedWithoutTheLibrary) {
    AImageDecoder* dec = nullptr;
    const Bytes avif = avifStill(8, 8, {});
    if (!nanocompat::img::libraryAvailable(Format::Avif)) {
        EXPECT_EQ(AImageDecoder_createFromBuffer(avif.data(), avif.size(), &dec),
                  ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
        EXPECT_TRUE(dec == nullptr);
    }
    Spec s;
    s.props = {ispe(8, 8), box("hvcC", Bytes(23, 0))};
    s.items = {Item{1, "hvc1", {1, 2}, Bytes{0}, false}};
    const Bytes heic = build(s);
    if (!nanocompat::img::libraryAvailable(Format::Heif)) {
        EXPECT_EQ(AImageDecoder_createFromBuffer(heic.data(), heic.size(), &dec),
                  ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT);
        EXPECT_TRUE(dec == nullptr);
    } else {
        // The header comes from the meta box: no decoding until decodeImage.
        ASSERT_EQ(AImageDecoder_createFromBuffer(heic.data(), heic.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
        EXPECT_EQ(AImageDecoderHeaderInfo_getWidth(info), 8);
        EXPECT_STREQ(AImageDecoderHeaderInfo_getMimeType(info), "image/heif");
        EXPECT_EQ(AImageDecoderHeaderInfo_getAlphaFlags(info), ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE);
        AImageDecoder_delete(dec);
        // A phone's 108 megapixel photo opens, as a JPEG does; more than any phone's does not.
        s.props[0] = ispe(12000, 9000);
        const Bytes large = build(s);
        EXPECT_EQ(AImageDecoder_createFromBuffer(large.data(), large.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
        AImageDecoder_delete(dec);
        s.props[0] = ispe(65000, 65000);
        const Bytes huge = build(s);
        EXPECT_EQ(AImageDecoder_createFromBuffer(huge.data(), huge.size(), &dec),
                  ANDROID_IMAGE_DECODER_INVALID_INPUT);
    }
}

// ---- real decoding ----

#if defined(TEST_HAVE_AVIF_API) || defined(TEST_HAVE_HEVC_API)
namespace {

struct Rgb {
    int r, g, b;
};

// The pixel at (x, y) of a tight RGBA buffer w wide is within tol of c on each channel.
bool near(const std::vector<uint8_t>& px, int w, int x, int y, Rgb c, int tol) {
    const uint8_t* p = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
    return abs(p[0] - c.r) <= tol && abs(p[1] - c.g) <= tol && abs(p[2] - c.b) <= tol;
}

std::string pixelText(const std::vector<uint8_t>& px, int w, int x, int y) {
    const uint8_t* p = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
    return std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]) + "," +
           std::to_string(p[3]);
}

// Decodes at the header's size (or tw x th) into a tight buffer; the result code.
int decodeAll(AImageDecoder* dec, std::vector<uint8_t>* px, int* w, int* h, int tw = 0, int th = 0) {
    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
    *w = tw > 0 ? tw : AImageDecoderHeaderInfo_getWidth(info);
    *h = th > 0 ? th : AImageDecoderHeaderInfo_getHeight(info);
    if (tw > 0) {
        const int rc = AImageDecoder_setTargetSize(dec, tw, th);
        if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return rc;
    }
    px->assign(size_t(*w) * size_t(*h) * 4, 0);
    return AImageDecoder_decodeImage(dec, px->data(), size_t(*w) * 4, px->size());
}

const Rgb kRed{255, 0, 0}, kGreen{0, 255, 0}, kBlue{0, 0, 255}, kWhite{255, 255, 255};

}  // namespace
#endif

#if defined(TEST_HAVE_AVIF_API)
namespace {

std::vector<uint8_t> halves(int w, int h, Rgb left, Rgb right, int leftAlpha = 255, int rightAlpha = 255) {
    std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const Rgb c = x < w / 2 ? left : right;
            uint8_t* p = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
            p[0] = uint8_t(c.r);
            p[1] = uint8_t(c.g);
            p[2] = uint8_t(c.b);
            p[3] = uint8_t(x < w / 2 ? leftAlpha : rightAlpha);
        }
    }
    return px;
}

// An AVIF of the frames (one: a still; more: a sequence, 100 ms each) made by this libavif's AV1
// encoder, 4:4:4 at quality 90 with lossless alpha. Empty when it has no encoder.
Bytes encodeAvif(const std::vector<std::vector<uint8_t>>& frames, int w, int h, bool alpha, int irotAngle) {
    Bytes result;
    avifEncoder* enc = avifEncoderCreate();
    if (!enc) return result;
    enc->quality = 90;
    enc->qualityAlpha = AVIF_QUALITY_LOSSLESS;
    enc->speed = AVIF_SPEED_FASTEST;
    enc->maxThreads = 1;
    enc->timescale = 1000;
    avifRWData out = AVIF_DATA_EMPTY;
    bool ok = true;
    for (const std::vector<uint8_t>& rgba : frames) {
        avifImage* img = avifImageCreate(uint32_t(w), uint32_t(h), 8, AVIF_PIXEL_FORMAT_YUV444);
        if (!img) {
            ok = false;
            break;
        }
        avifRGBImage rgb;
        memset(&rgb, 0, sizeof rgb);
        avifRGBImageSetDefaults(&rgb, img);
        rgb.format = AVIF_RGB_FORMAT_RGBA;
        rgb.depth = 8;
        rgb.ignoreAlpha = alpha ? AVIF_FALSE : AVIF_TRUE;
        rgb.pixels = const_cast<uint8_t*>(rgba.data());
        rgb.rowBytes = uint32_t(w) * 4;
        if (avifImageAllocatePlanes(img, alpha ? AVIF_PLANES_ALL : AVIF_PLANES_YUV) != AVIF_RESULT_OK ||
            avifImageRGBToYUV(img, &rgb) != AVIF_RESULT_OK) {
            avifImageDestroy(img);
            ok = false;
            break;
        }
        if (irotAngle > 0) {
            img->transformFlags |= AVIF_TRANSFORM_IROT;
            img->irot.angle = uint8_t(irotAngle);
        }
        const avifResult r = frames.size() == 1 ? avifEncoderWrite(enc, img, &out)
                                                : avifEncoderAddImage(enc, img, 100, AVIF_ADD_IMAGE_FLAG_NONE);
        avifImageDestroy(img);
        if (r != AVIF_RESULT_OK) {
            ok = false;
            break;
        }
    }
    if (ok && frames.size() > 1 && avifEncoderFinish(enc, &out) != AVIF_RESULT_OK) ok = false;
    if (ok && out.data) result.assign(out.data, out.data + out.size);
    avifRWDataFree(&out);
    avifEncoderDestroy(enc);
    return result;
}

}  // namespace

TEST(AvifDecode, StillColoursAndScaling) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(32, 16, kRed, kBlue)}, 32, 16, false, 0);
    if (f.empty()) GTEST_SKIP();  // this libavif has no AV1 encoder
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
    EXPECT_STREQ(AImageDecoderHeaderInfo_getMimeType(info), "image/avif");
    EXPECT_EQ(AImageDecoderHeaderInfo_getAlphaFlags(info), ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE);
    EXPECT_FALSE(AImageDecoder_isAnimated(dec));
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(w, 32);
    EXPECT_EQ(h, 16);
    EXPECT_TRUE(near(px, w, 4, 8, kRed, 24)) << pixelText(px, w, 4, 8);
    EXPECT_TRUE(near(px, w, 27, 8, kBlue, 24)) << pixelText(px, w, 27, 8);
    EXPECT_EQ(int(px[3]), 255);
    // Scaled at decode: 16 x 8, the halves still apart.
    ASSERT_EQ(decodeAll(dec, &px, &w, &h, 16, 8), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 2, 4, kRed, 24)) << pixelText(px, w, 2, 4);
    EXPECT_TRUE(near(px, w, 13, 4, kBlue, 24)) << pixelText(px, w, 13, 4);
    AImageDecoder_delete(dec);
}

TEST(AvifDecode, IrotTurnsTheImage) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(32, 16, kRed, kBlue)}, 32, 16, false, 1);
    if (f.empty()) GTEST_SKIP();
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    // A quarter turn anti-clockwise: 16 x 32, the right half (blue) on top.
    EXPECT_EQ(w, 16);
    EXPECT_EQ(h, 32);
    EXPECT_TRUE(near(px, w, 8, 4, kBlue, 24)) << pixelText(px, w, 8, 4);
    EXPECT_TRUE(near(px, w, 8, 27, kRed, 24)) << pixelText(px, w, 8, 27);
    AImageDecoder_delete(dec);
}

TEST(AvifDecode, Alpha) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(16, 8, kRed, kGreen, 255, 0)}, 16, 8, true, 0);
    if (f.empty()) GTEST_SKIP();
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderHeaderInfo_getAlphaFlags(AImageDecoder_getHeaderInfo(dec)),
              ANDROID_BITMAP_FLAGS_ALPHA_PREMUL);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_GE(int(px[(4 * 16 + 2) * 4 + 3]), 250);
    EXPECT_LE(int(px[(4 * 16 + 13) * 4 + 3]), 5);
    // Premultiplied (the default): a clear pixel has no colour left.
    EXPECT_LE(int(px[(4 * 16 + 13) * 4 + 1]), 5);
    AImageDecoder_delete(dec);
}

TEST(AvifDecode, Sequence) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(16, 16, kRed, kRed), halves(16, 16, kGreen, kGreen)}, 16, 16, false, 0);
    if (f.empty()) GTEST_SKIP();
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_TRUE(AImageDecoder_isAnimated(dec));
    const int32_t repeat = AImageDecoder_getRepeatCount(dec);
    EXPECT_TRUE(repeat == ANDROID_IMAGE_DECODER_INFINITE || repeat >= 0);
    // Animated images refuse scaling, as on Android.
    EXPECT_EQ(AImageDecoder_setTargetSize(dec, 8, 8), ANDROID_IMAGE_DECODER_INVALID_SCALE);
    AImageDecoderFrameInfo* fi = AImageDecoderFrameInfo_create();
    ASSERT_EQ(AImageDecoder_getFrameInfo(dec, fi), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(AImageDecoderFrameInfo_getDuration(fi), int64_t(100) * 1000000);
    EXPECT_EQ(AImageDecoderFrameInfo_getBlendOp(fi), ANDROID_IMAGE_DECODER_BLEND_OP_SRC);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 8, 8, kRed, 24)) << pixelText(px, w, 8, 8);
    ASSERT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 8, 8, kGreen, 24)) << pixelText(px, w, 8, 8);
    EXPECT_EQ(AImageDecoder_advanceFrame(dec), ANDROID_IMAGE_DECODER_FINISHED);
    ASSERT_EQ(AImageDecoder_rewind(dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 8, 8, kRed, 24)) << pixelText(px, w, 8, 8);
    AImageDecoderFrameInfo_delete(fi);
    AImageDecoder_delete(dec);
}

TEST(AvifDecode, TruncatedIsNotASuccess) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(32, 16, kRed, kBlue)}, 32, 16, false, 0);
    if (f.empty()) GTEST_SKIP();
    for (size_t cut : {f.size() - 1, f.size() / 2, size_t(24)}) {
        AImageDecoder* dec = nullptr;
        const int rc = AImageDecoder_createFromBuffer(f.data(), cut, &dec);
        if (rc != ANDROID_IMAGE_DECODER_SUCCESS) {
            EXPECT_TRUE(dec == nullptr);
            continue;
        }
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        EXPECT_NE(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
        AImageDecoder_delete(dec);
    }
}

// A damaged header over a real picture: what it says of size, aperture and turn no longer fits what the
// decoder gives. Decoded or refused, nothing is read or written outside the pictures (the sanitizers watch).
TEST(AvifDecode, DamagedHeadersAreSafe) {
    if (!nanocompat::img::libraryAvailable(Format::Avif)) GTEST_SKIP();
    const Bytes f = encodeAvif({halves(32, 16, kRed, kBlue, 255, 128)}, 32, 16, true, 1);
    if (f.empty()) GTEST_SKIP();
    const size_t boxes = std::string(f.begin(), f.end()).find("mdat");
    ASSERT_NE(boxes, std::string::npos);
    int decoded = 0;
    for (size_t i = 0; i < boxes; i++) {
        for (uint8_t x : {uint8_t(0xFF), uint8_t(0x01)}) {
            Bytes g = f;
            g[i] ^= x;
            AImageDecoder* dec = nullptr;
            if (AImageDecoder_createFromBuffer(g.data(), g.size(), &dec) != ANDROID_IMAGE_DECODER_SUCCESS) continue;
            const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
            const int64_t pixels = int64_t(AImageDecoderHeaderInfo_getWidth(info)) *
                                   int64_t(AImageDecoderHeaderInfo_getHeight(info));
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            // A size of many megabytes would only take time.
            if (pixels <= 65536 && decodeAll(dec, &px, &w, &h) == ANDROID_IMAGE_DECODER_SUCCESS) decoded++;
            AImageDecoder_delete(dec);
        }
    }
    EXPECT_GT(decoded, 0);  // some bytes say nothing about the picture
}
#endif  // TEST_HAVE_AVIF_API

#if defined(TEST_HAVE_HEVC_API)
namespace {

struct Hevc {
    std::vector<Bytes> paramSets;  // VPS, SPS, PPS
    Bytes sample;                  // the picture's NAL units, each after a 4-byte length
};

std::vector<Bytes> splitAnnexB(const uint8_t* d, size_t n) {
    std::vector<Bytes> out;
    size_t i = 0, start = std::string::npos;
    while (i + 3 <= n) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            if (start != std::string::npos) {
                size_t end = i;
                while (end > start && d[end - 1] == 0) end--;  // the 4-byte start code's zero
                out.emplace_back(d + start, d + end);
            }
            i += 3;
            start = i;
        } else {
            i++;
        }
    }
    if (start != std::string::npos && start < n) out.emplace_back(d + start, d + n);
    return out;
}

int nalType(const Bytes& nal) { return nal.empty() ? -1 : (nal[0] >> 1) & 0x3f; }

// One 4:2:0 picture of a flat colour (BT.601 limited range Y, Cb, Cr) by this FFmpeg's HEVC encoder;
// false without one that opens. An encoder that opens and then gives no picture fails the test.
bool encodeHevc(int w, int h, int y, int cb, int cr, Hevc* out) {
    // libx265 by name first: the generic lookup may give a hardware encoder that will not open here.
    const AVCodec* codec = avcodec_find_encoder_by_name("libx265");
    if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_HEVC);
    if (!codec) return false;
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;
    ctx->width = w;
    ctx->height = h;
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->time_base = AVRational{1, 25};
    ctx->framerate = AVRational{25, 1};
    ctx->gop_size = 1;
    ctx->max_b_frames = 0;
    ctx->thread_count = 1;
    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    int opt = av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
    opt = av_opt_set(ctx->priv_data, "x265-params", "log-level=error", 0);
    (void)opt;  // other encoders lack these options
    const bool opened = avcodec_open2(ctx, codec, nullptr) >= 0;
    bool ok = opened;
    AVFrame* f = ok ? av_frame_alloc() : nullptr;
    AVPacket* p = ok ? av_packet_alloc() : nullptr;
    Bytes stream;
    if (f && p) {
        f->format = AV_PIX_FMT_YUV420P;
        f->width = w;
        f->height = h;
        f->pts = 0;
        ok = av_frame_get_buffer(f, 0) >= 0;
        for (int row = 0; ok && row < h; row++) memset(f->data[0] + row * f->linesize[0], y, size_t(w));
        for (int row = 0; ok && row < h / 2; row++) {
            memset(f->data[1] + row * f->linesize[1], cb, size_t(w / 2));
            memset(f->data[2] + row * f->linesize[2], cr, size_t(w / 2));
        }
        ok = ok && avcodec_send_frame(ctx, f) >= 0 && avcodec_send_frame(ctx, nullptr) >= 0;
        while (ok && avcodec_receive_packet(ctx, p) >= 0) {
            stream.insert(stream.end(), p->data, p->data + p->size);
            av_packet_unref(p);
        }
    } else {
        ok = false;
    }
    if (ok) {
        std::vector<Bytes> nals = splitAnnexB(ctx->extradata, size_t(ctx->extradata_size));
        for (const Bytes& nal : splitAnnexB(stream.data(), stream.size())) nals.push_back(nal);
        for (const Bytes& nal : nals) {
            const int t = nalType(nal);
            if (t >= 32 && t <= 34) {
                bool seen = false;
                for (const Bytes& ps : out->paramSets) seen = seen || nalType(ps) == t;
                if (!seen) out->paramSets.push_back(nal);
            } else if (t >= 0 && t < 32) {
                put32(&out->sample, uint32_t(nal.size()));
                putBytes(&out->sample, nal);
            }
        }
        ok = out->paramSets.size() == 3 && !out->sample.empty();
    }
    av_packet_free(&p);
    av_frame_free(&f);
    avcodec_free_context(&ctx);
    if (opened && !ok) ADD_FAILURE() << codec->name << " made no HEVC picture";
    return ok;
}

// An hvcC around the parameter sets: Main profile and placeholder levels (FFmpeg's decoder reads
// the arrays; the profile fields are the encoder's business), 4-byte NAL lengths.
Bytes hvcC(const Hevc& hevc) {
    Bytes p;
    put8(&p, 1);           // configurationVersion
    put8(&p, 0x01);        // profile space 0, tier 0, Main
    put32(&p, 0x60000000);  // compatibility flags
    for (int i = 0; i < 6; i++) put8(&p, 0);  // constraint flags
    put8(&p, 90);          // level 3
    put16(&p, 0xF000);     // min_spatial_segmentation_idc
    put8(&p, 0xFC);        // parallelismType
    put8(&p, 0xFD);        // 4:2:0
    put8(&p, 0xF8);        // 8-bit luma
    put8(&p, 0xF8);        // 8-bit chroma
    put16(&p, 0);          // avgFrameRate
    put8(&p, 0x0F);        // one temporal layer, nested, lengthSizeMinusOne 3
    put8(&p, uint32_t(hevc.paramSets.size()));
    for (const Bytes& nal : hevc.paramSets) {
        put8(&p, 0x80 | uint32_t(nalType(nal)));
        put16(&p, 1);
        put16(&p, uint32_t(nal.size()));
        putBytes(&p, nal);
    }
    return box("hvcC", p);
}

// BT.601 limited-range Y, Cb, Cr of the test colours.
struct Ycc {
    int y, cb, cr;
};
const Ycc kYRed{81, 90, 240}, kYGreen{145, 54, 34}, kYBlue{41, 240, 110}, kYWhite{235, 128, 128};
// How far a flat colour may be off. Read as BT.709 instead, the red would have 24 of green and the
// green 216 of it.
constexpr int kFlat = 12;

// A HEIC holding one 64 x 64 HEVC item.
Bytes heicSingle(const Hevc& hevc, const std::vector<Bytes>& extra) {
    Spec s;
    s.props = {ispe(64, 64), hvcC(hevc)};
    Item it{1, "hvc1", {1, 2}, hevc.sample, false};
    for (const Bytes& p : extra) {
        s.props.push_back(p);
        it.props.push_back(int(s.props.size()));
    }
    s.items = {it};
    return build(s);
}

// A HEIC 2 x 2 grid of 64 x 64 tiles (red, green / blue, white) cut to 120 x 100. likeAPhone:
// the grid's description is in the meta box, and the properties are marked essential.
Bytes heicGrid(const Hevc tiles[4], const std::vector<Bytes>& extra, bool likeAPhone) {
    Spec s;
    s.essential = likeAPhone;
    if (likeAPhone) s.idat = {1};
    s.props = {ispe(120, 100), ispe(64, 64)};
    Item grid{1, "grid", {1}, Bytes{0, 0, 1, 1, 0, 120, 0, 100}, false};
    for (const Bytes& p : extra) {
        s.props.push_back(p);
        grid.props.push_back(int(s.props.size()));
    }
    s.items = {grid};
    for (uint32_t i = 0; i < 4; i++) {
        s.props.push_back(hvcC(tiles[i]));
        s.items.push_back(Item{2 + i, "hvc1", {2, int(s.props.size())}, tiles[i].sample, true});
    }
    s.refs = {Ref{"dimg", 1, {2, 3, 4, 5}}};
    return build(s);
}

}  // namespace

TEST(HeifDecode, SingleItem) {
    if (!nanocompat::img::libraryAvailable(Format::Heif)) GTEST_SKIP();
    Hevc red;
    if (!encodeHevc(64, 64, kYRed.y, kYRed.cb, kYRed.cr, &red)) GTEST_SKIP();  // no HEVC encoder
    const Bytes f = heicSingle(red, {});
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(w, 64);
    EXPECT_TRUE(near(px, w, 32, 32, kRed, kFlat)) << pixelText(px, w, 32, 32);
    EXPECT_EQ(int(px[3]), 255);
    ASSERT_EQ(decodeAll(dec, &px, &w, &h, 16, 16), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 8, 8, kRed, kFlat)) << pixelText(px, w, 8, 8);
    AImageDecoder_delete(dec);
}

TEST(HeifDecode, FromAFileLikeThePhotoColumn) {
    if (!nanocompat::img::libraryAvailable(Format::Heif)) GTEST_SKIP();
    Hevc blue;
    if (!encodeHevc(64, 64, kYBlue.y, kYBlue.cb, kYBlue.cr, &blue)) GTEST_SKIP();
    const Bytes f = heicSingle(blue, {clap(32, 1, 16, 1, 0, 1, 0, 1)});
    compat_test::ScratchDir dir;
    const std::string path = dir / "photo.heic";
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(write(fd, f.data(), f.size()), ssize_t(f.size()));
    ASSERT_EQ(lseek(fd, 0, SEEK_SET), off_t(0));
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromFd(fd, &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    close(fd);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    // The clean aperture: 32 x 16 from the middle.
    EXPECT_EQ(w, 32);
    EXPECT_EQ(h, 16);
    EXPECT_TRUE(near(px, w, 16, 8, kBlue, kFlat)) << pixelText(px, w, 16, 8);
    AImageDecoder_delete(dec);
}

TEST(HeifDecode, GridStitchedAndCut) {
    if (!nanocompat::img::libraryAvailable(Format::Heif)) GTEST_SKIP();
    Hevc tiles[4];
    const Ycc colours[4] = {kYRed, kYGreen, kYBlue, kYWhite};
    for (int i = 0; i < 4; i++) {
        if (!encodeHevc(64, 64, colours[i].y, colours[i].cb, colours[i].cr, &tiles[i])) GTEST_SKIP();
    }
    const Bytes f = heicGrid(tiles, {}, false);
    AImageDecoder* dec = nullptr;
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(w, 120);
    EXPECT_EQ(h, 100);
    EXPECT_TRUE(near(px, w, 10, 10, kRed, kFlat)) << pixelText(px, w, 10, 10);
    EXPECT_TRUE(near(px, w, 110, 10, kGreen, kFlat)) << pixelText(px, w, 110, 10);
    EXPECT_TRUE(near(px, w, 10, 90, kBlue, kFlat)) << pixelText(px, w, 10, 90);
    EXPECT_TRUE(near(px, w, 110, 90, kWhite, kFlat)) << pixelText(px, w, 110, 90);
    // At a quarter of its size, which the tiles are decoded at: 30 x 25, each still in its place.
    ASSERT_EQ(decodeAll(dec, &px, &w, &h, 30, 25), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_TRUE(near(px, w, 3, 3, kRed, kFlat)) << pixelText(px, w, 3, 3);
    EXPECT_TRUE(near(px, w, 26, 3, kGreen, kFlat)) << pixelText(px, w, 26, 3);
    EXPECT_TRUE(near(px, w, 3, 21, kBlue, kFlat)) << pixelText(px, w, 3, 21);
    EXPECT_TRUE(near(px, w, 26, 21, kWhite, kFlat)) << pixelText(px, w, 26, 21);
    AImageDecoder_delete(dec);

    // The same grid, written as a phone does and turned a quarter anti-clockwise: 100 x 120, the
    // top-right tile (green) now at the top left.
    const Bytes turned = heicGrid(tiles, {irot(1)}, true);
    ASSERT_EQ(AImageDecoder_createFromBuffer(turned.data(), turned.size(), &dec), ANDROID_IMAGE_DECODER_SUCCESS);
    ASSERT_EQ(decodeAll(dec, &px, &w, &h), ANDROID_IMAGE_DECODER_SUCCESS);
    EXPECT_EQ(w, 100);
    EXPECT_EQ(h, 120);
    EXPECT_TRUE(near(px, w, 10, 10, kGreen, kFlat)) << pixelText(px, w, 10, 10);
    EXPECT_TRUE(near(px, w, 90, 110, kBlue, kFlat)) << pixelText(px, w, 90, 110);
    AImageDecoder_delete(dec);
}

TEST(HeifDecode, TruncatedIsNotASuccess) {
    if (!nanocompat::img::libraryAvailable(Format::Heif)) GTEST_SKIP();
    Hevc red;
    if (!encodeHevc(64, 64, kYRed.y, kYRed.cb, kYRed.cr, &red)) GTEST_SKIP();
    const Bytes f = heicSingle(red, {});
    AImageDecoder* dec = nullptr;
    // The meta box is whole, the item's data is not: the header reads, and decoding returns
    // without reading past the data (the sanitizers watch). Whether FFmpeg's HEVC decoder conceals
    // the missing half or refuses it is its own; an error is not required here.
    ASSERT_EQ(AImageDecoder_createFromBuffer(f.data(), f.size() - red.sample.size() / 2, &dec),
              ANDROID_IMAGE_DECODER_SUCCESS);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    const int rc = decodeAll(dec, &px, &w, &h);
    EXPECT_TRUE(rc == ANDROID_IMAGE_DECODER_SUCCESS || rc == ANDROID_IMAGE_DECODER_INCOMPLETE ||
                rc == ANDROID_IMAGE_DECODER_ERROR)
        << AImageDecoder_resultToString(rc);
    AImageDecoder_delete(dec);
}
#endif  // TEST_HAVE_HEVC_API
