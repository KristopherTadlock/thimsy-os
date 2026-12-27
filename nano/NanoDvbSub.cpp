// NanoDvbSub - self-contained DVB subtitle decoder. See NanoDvbSub.h.
//
// Faithful translation of VLC's modules/codec/dvbsub.c (ETSI EN 300 743) plus a
// minimal MPEG-TS demuxer good enough to find and reassemble the subtitle PES.
//
// Translated in part from VLC's modules/codec/dvbsub.c:
//   Copyright (C) 2003 ANEVIA
//   Copyright (C) 2003-2009 VLC authors and VideoLAN
//   Authors: Gildas Bazin, Damien Lucas, Laurent Aimar, Jean-Paul Saman, Derk-Jan Hartman, Simon Hailes
// That file, and so this one, is under the GNU Lesser General Public License, version 2.1 or (at your
// option) any later version. It comes without any warranty; see the license for details.

#include "NanoDvbSub.h"

#include "NanoTsRead.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <fcntl.h>
#include <unistd.h>

namespace {

// ---------------------------------------------------------------------------
// Big-endian MSB-first bit reader (mirrors VLC's bs_t for the bits we use).
// ---------------------------------------------------------------------------
class BitReader {
public:
    BitReader(const uint8_t* data, size_t len)
        : mStart(data), mLen(len) {}

    // Whole bytes not yet read.
    size_t left() const { return mLen - std::min(mLen, (mBitPos + 7) / 8); }

    // The next byte (for object-data field slicing); byte-aligned positions only.
    const uint8_t* here() const { return mStart + mBitPos / 8; }

    bool eof() const { return (mBitPos >> 3) >= mLen; }

    // Read up to 32 bits MSB-first. Reads past the end yield zero bits.
    uint32_t read(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++) {
            size_t byteIdx = mBitPos >> 3;
            int bit = 0;
            if (byteIdx < mLen) {
                int shift = 7 - (int)(mBitPos & 7);
                bit = (mStart[byteIdx] >> shift) & 1;
            }
            v = (v << 1) | (uint32_t)bit;
            mBitPos++;
        }
        return v;
    }

    void skip(int n) { mBitPos += n; }

    // Skip whole bytes.
    void skipBytes(size_t n) { mBitPos += n * 8; }

    // Align to the next byte boundary.
    void align() {
        if (mBitPos & 7) mBitPos = (mBitPos + 7) & ~size_t(7);
    }

private:
    const uint8_t* mStart;
    size_t mLen;
    size_t mBitPos = 0;
};

// ---------------------------------------------------------------------------
// DVB subtitle decoder state model (mirrors VLC's decoder_sys_t).
// ---------------------------------------------------------------------------

using Rgba = std::array<uint8_t, 4>;   // straight alpha

struct Clut {
    int id = 0;
    int version = -1;
    std::array<Rgba, 4> c2b{};
    std::array<Rgba, 16> c4b{};
    std::array<Rgba, 256> c8b{};
};

struct ObjectDef {
    int id = 0;
    int type = 0;
    int x = 0;
    int y = 0;
};

// What a file may ask for. A region is a part of the picture (up to 3840x2160), and those of a page do
// not overlap; the subtitles of a long film take some tens of megabytes at most.
constexpr int kMaxRegionSide = 4096;
constexpr size_t kMaxRegionPixels = (size_t)3840 * 2160;      // all regions together
constexpr size_t kMaxTimelineBytes = (size_t)64 * 1024 * 1024;

struct Region {
    int id = 0;
    int version = -1;
    int width = 0;
    int height = 0;
    int levelComp = 0;
    int depth = 0;       // 1 = 2bpp, 2 = 4bpp, 3 = 8bpp
    int clut = 0;
    std::vector<uint8_t> pixbuf;  // width*height palette indices
    std::vector<ObjectDef> objects;
};

struct RegionDef {
    int id = 0;
    int x = 0;
    int y = 0;
};

struct Page {
    int version = -1;
    int timeout = 0;
    std::vector<RegionDef> regionDefs;
};

struct Display {
    int version = 0xff;
    int widthMinus1 = 720 - 1;
    int heightMinus1 = 576 - 1;
    int x = 0, y = 0;   // the window regions are placed in
};

// Segment types (EN 300-743 table 2).
enum {
    ST_PAGE_COMPOSITION   = 0x10,
    ST_REGION_COMPOSITION = 0x11,
    ST_CLUT_DEFINITION    = 0x12,
    ST_OBJECT_DATA        = 0x13,
    ST_DISPLAY_DEFINITION = 0x14,
    ST_ALTERNATE_CLUT     = 0x16,
    ST_ENDOFDISPLAY       = 0x80,
    ST_STUFFING           = 0xff,
};

// Page composition state (EN 300-743 7.2.1 table 3).
enum {
    PCS_STATE_ACQUISITION = 0x01,
    PCS_STATE_CHANGE      = 0x02,
};

// ---------------------------------------------------------------------------
// The decoder. One per stream; fed PES payloads with their PTS.
// ---------------------------------------------------------------------------
class DvbSubDecoder {
public:
    // Output produced for one completed display set.
    struct DisplaySet {
        double pts = 0;
        double until = 0;   // when it goes even if no other set comes: kNoEnd without a time-out
        std::vector<NanoDvbSub::Region> regions;  // empty = clearing display set
    };

    static constexpr double kNoEnd = 1e18;

    // `pages`: the track's own page number and the one it may share, or -1 for all.
    DvbSubDecoder(const int (&pages)[2], const std::atomic<bool>* abort)
        : mPageIds{pages[0], pages[1]}, mAbort(abort) {
        defaultClutInit();
    }

    // Nothing more is wanted: cancelled, or the timeline has all the memory it may have.
    bool done() const { return mHeld > kMaxTimelineBytes || (mAbort && mAbort->load()); }

    // Feed one DVB subtitle PES payload (starting at data_identifier) plus its
    // presentation time in seconds. The page as it is after it goes to out.
    void decode(const uint8_t* buf, size_t len, double ptsSec,
                std::vector<DisplaySet>& out) {
        BitReader bs(buf, len);
        if (bs.read(8) != 0x20) return;  // data_identifier
        if (bs.read(8) != 0x00) return;  // subtitle_stream_id

        bool news = false;
        while (!done() && bs.read(8) == 0x0f && decodeSegment(bs, news)) {}

        // Not only a new page version counts: regions, colours and objects can change under the same one.
        if (!mHasPage || !news) return;
        DisplaySet ds;
        ds.pts = ptsSec;
        ds.until = mPage.timeout > 0 ? ptsSec + mPage.timeout : kNoEnd;
        render(ds);
        add(std::move(ds), out);
    }

private:
    static size_t bytesOf(const DisplaySet& ds) {
        size_t n = sizeof(ds);
        for (const auto& r : ds.regions) n += sizeof(r) + r.palette.size() * 4 + r.runs.size();
        return n;
    }

    static bool samePicture(const DisplaySet& a, const DisplaySet& b) {
        return a.regions.size() == b.regions.size() &&
               std::equal(a.regions.begin(), a.regions.end(), b.regions.begin(),
                          [](const NanoDvbSub::Region& p, const NanoDvbSub::Region& q) {
                              return p.x == q.x && p.y == q.y && p.w == q.w && p.h == q.h &&
                                     p.canvasW == q.canvasW && p.canvasH == q.canvasH &&
                                     p.palette == q.palette && p.runs == q.runs;
                          });
    }

    void add(DisplaySet&& ds, std::vector<DisplaySet>& out) {
        if (!out.empty() && out.back().pts == ds.pts) {   // one set in several PES: the later has all of it
            mHeld -= bytesOf(out.back());
            out.pop_back();
        }
        if (!out.empty() && out.back().pts <= ds.pts && ds.pts <= out.back().until &&
            samePicture(out.back(), ds)) {                // sent again for those who tuned in later
            out.back().until = std::max(out.back().until, ds.until);
            return;
        }
        mHeld += bytesOf(ds);
        out.push_back(std::move(ds));
    }

    // ----- default CLUTs (EN 300-743 section 10), given there as RGB ----------
    static Rgba rgba(int r, int g, int b, int a) {
        return {(uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a};
    }

    void defaultClutInit() {   // colour 0 is transparent in each
        mDefaultClut.c2b[1] = rgba(255, 255, 255, 255);
        mDefaultClut.c2b[2] = rgba(0, 0, 0, 255);
        mDefaultClut.c2b[3] = rgba(127, 127, 127, 255);
        for (int i = 1; i < 16; i++) {
            const int on = i < 8 ? 255 : 127;
            mDefaultClut.c4b[(size_t)i] = rgba((i & 1) ? on : 0, (i & 2) ? on : 0, (i & 4) ? on : 0, 255);
        }
        for (int i = 1; i < 256; i++) {
            if (i < 8) {
                mDefaultClut.c8b[(size_t)i] = rgba((i & 1) ? 255 : 0, (i & 2) ? 255 : 0, (i & 4) ? 255 : 0, 63);
                continue;
            }
            const bool upper = (i & 0x80) != 0, eighth = (i & 0x08) != 0;
            const int base = upper && !eighth ? 127 : 0;
            const int low = upper ? 43 : 85, high = upper ? 85 : 170;
            const auto part = [&](int bit) {
                return base + ((i & bit) ? low : 0) + ((i & (bit << 4)) ? high : 0);
            };
            mDefaultClut.c8b[(size_t)i] = rgba(part(1), part(2), part(4), !upper && eighth ? 127 : 255);
        }
    }

    void freeAll() {
        mCluts.clear();
        mRegions.clear();
        mHasPage = false;
        mPage = Page();
    }

    Region* findRegion(int id) {
        for (auto& r : mRegions) if (r.id == id) return &r;
        return nullptr;
    }
    Clut* findClut(int id) {
        for (auto& c : mCluts) if (c.id == id) return &c;
        return nullptr;
    }

    // ----- segment dispatch -------------------------------------------------
    // Reads one segment, within its own length. Sets `news` when it says something of the page's picture.
    // False when the segment is cut off: the rest of the PES is not there.
    bool decodeSegment(BitReader& bs, bool& news) {
        const int type = (int)bs.read(8);
        const int page = (int)bs.read(16);
        const size_t size = bs.read(16);
        if (size > bs.left()) return false;
        BitReader seg(bs.here(), size);
        bs.skipBytes(size);
        if (mPageIds[0] >= 0 && page != mPageIds[0]) {
            // Another language, unless it is the page they share: objects and colours. parsePmt sees to it that
            // this is no language's own. Which regions show, and where, is never said there.
            if (page != mPageIds[1] || type == ST_PAGE_COMPOSITION) return true;
        }

        switch (type) {
            case ST_PAGE_COMPOSITION:   if (decodePageComposition(seg)) news = true; break;
            case ST_REGION_COMPOSITION: if (decodeRegionComposition(seg)) news = true; break;
            case ST_CLUT_DEFINITION:    if (decodeClut(seg)) news = true; break;
            case ST_OBJECT_DATA:        if (decodeObject(seg)) news = true; break;
            case ST_DISPLAY_DEFINITION: decodeDisplayDefinition(seg); break;
            default:                    break;   // end of display set, stuffing, 10-bit colours
        }
        return true;
    }

    // Each of these reads one segment; false when it is too short to be one.
    bool decodePageComposition(BitReader& bs) {
        if (bs.left() < 2) return false;
        int timeout = (int)bs.read(8);
        int version = (int)bs.read(4);
        int state = (int)bs.read(2);
        bs.skip(2);  // reserved

        if (state == PCS_STATE_CHANGE) {
            // End of an epoch: reset the decoder buffers.
            freeAll();
        }

        // Version unchanged: the same page again.
        if (mHasPage && mPage.version == version) return true;

        // New version: drop the old region defs.
        mPage.regionDefs.clear();
        mPage.version = version;
        mPage.timeout = timeout;
        mHasPage = true;

        while (bs.left() >= 6) {
            RegionDef rd;
            rd.id = (int)bs.read(8);
            bs.skip(8);  // reserved
            rd.x = (int)bs.read(16);
            rd.y = (int)bs.read(16);
            bool listed = false;
            for (const auto& other : mPage.regionDefs) listed = listed || other.id == rd.id;
            if (!listed) mPage.regionDefs.push_back(rd);
        }
        return true;
    }

    bool decodeRegionComposition(BitReader& bs) {
        if (bs.left() < 10) return false;
        int id = (int)bs.read(8);
        int version = (int)bs.read(4);

        Region* region = findRegion(id);
        if (region && region->version == version) return true;
        if (!region) {
            mRegions.emplace_back();
            region = &mRegions.back();
        }

        region->id = id;
        region->version = version;
        bool fill = bs.read(1) != 0;
        bs.skip(3);  // reserved

        int width = (int)bs.read(16);
        int height = (int)bs.read(16);
        int levelComp = (int)bs.read(3);
        int depth = (int)bs.read(3);
        bs.skip(2);  // reserved
        int clut = (int)bs.read(8);

        int bg8 = (int)bs.read(8);
        int bg4 = (int)bs.read(4);
        int bg2 = (int)bs.read(2);
        bs.skip(2);  // reserved

        region->objects.clear();

        // One that no screen could show is left out.
        size_t others = 0;
        for (const auto& r : mRegions) if (&r != region) others += r.pixbuf.size();
        if (width > kMaxRegionSide || height > kMaxRegionSide ||
            others + (size_t)width * (size_t)height > kMaxRegionPixels)
            width = height = 0;

        // (Re)allocate the pixel buffer when the size changes.
        if (region->width != width || region->height != height) {
            size_t alloc = (size_t)width * (size_t)height;
            std::vector<uint8_t>(alloc, 0).swap(region->pixbuf);
            fill = !region->pixbuf.empty();
            // depth is implicitly reset to be re-set below
        }

        if (fill && !region->pixbuf.empty()) {
            int bg = (depth == 1) ? bg2 : (depth == 2) ? bg4 : bg8;
            std::memset(region->pixbuf.data(), bg, region->pixbuf.size());
        }

        region->width = width;
        region->height = height;
        region->levelComp = levelComp;
        region->depth = depth;
        region->clut = clut;

        // Object definitions follow (6 or 8 bytes each).
        while (bs.left() >= 6) {
            ObjectDef o;
            o.id = (int)bs.read(16);
            o.type = (int)bs.read(2);
            bs.skip(2);  // provider
            o.x = (int)bs.read(12);
            bs.skip(4);  // reserved
            o.y = (int)bs.read(12);
            if (o.type == 0x01 || o.type == 0x02) bs.skip(16);  // character(s): fg and bg pixel code
            region->objects.push_back(o);
        }
        return true;
    }

    bool decodeClut(BitReader& bs) {
        if (bs.left() < 2) return false;
        int id = (int)bs.read(8);
        int version = (int)bs.read(4);

        Clut* clut = findClut(id);
        if (clut && clut->version == version) return true;
        if (!clut) {
            mCluts.emplace_back();
            clut = &mCluts.back();
        }

        // Initialise to the default CLUT, then apply the entries (VLC resets
        // the CLUT to the default before parsing a new version).
        *clut = mDefaultClut;
        clut->id = id;
        clut->version = version;
        bs.skip(4);  // reserved

        while (bs.left() >= 4) {
            const size_t cid = bs.read(8);
            int type = (int)bs.read(3);
            bs.skip(4);
            bool fullRange = bs.read(1) != 0;
            int y, cr, cb, t;
            if (fullRange) {
                if (bs.left() < 4) break;
                y  = (int)bs.read(8);
                cr = (int)bs.read(8);
                cb = (int)bs.read(8);
                t  = (int)bs.read(8);
            } else {
                y  = (int)bs.read(6) << 2;
                cr = (int)bs.read(4) << 4;
                cb = (int)bs.read(4) << 4;
                t  = (int)bs.read(2) << 6;
            }
            const Rgba colour = ycbcrToRgba(y, cr, cb, t);
            if ((type & 0x04) && cid < 4) clut->c2b[cid] = colour;
            if ((type & 0x02) && cid < 16) clut->c4b[cid] = colour;
            if (type & 0x01) clut->c8b[cid] = colour;
        }
        return true;
    }

    // The canvas holds until another one is defined: it need not come with every set.
    void decodeDisplayDefinition(BitReader& bs) {
        if (bs.left() < 5) return;
        int version = (int)bs.read(4);
        if (mDisplay.version == version) return;
        bool windowed = bs.read(1) != 0;
        if (windowed && bs.left() < 12) return;
        bs.skip(3);  // reserved
        mDisplay.version = version;
        mDisplay.widthMinus1 = (int)bs.read(16);
        mDisplay.heightMinus1 = (int)bs.read(16);
        mDisplay.x = mDisplay.y = 0;
        if (windowed) {
            mDisplay.x = (int)bs.read(16);
            bs.skip(16);  // its right edge
            mDisplay.y = (int)bs.read(16);
        }
    }

    bool decodeObject(BitReader& bs) {
        if (bs.left() < 7) return false;
        int id = (int)bs.read(16);
        bs.skip(4);  // version
        int codingMethod = (int)bs.read(2);
        bs.skip(2);  // non_modifying_colour_flag, reserved
        // Characters (method 1) are not produced by typical encoders and are not
        // rendered here (VLC stores the raw codes but cannot map them).
        if (codingMethod != 0x00) return false;

        const size_t topLen = bs.read(16);
        const size_t botLen = bs.read(16);
        if (topLen + botLen > bs.left()) return false;
        const uint8_t* topField = bs.here();
        const uint8_t* botField = topField + topLen;

        bool used = false;
        for (auto& r : mRegions) {
            for (auto& o : r.objects) {
                if (o.id != id) continue;
                if (done()) return used;
                used = true;
                renderPdata(r, o.x, o.y, topField, topLen);
                if (botLen) {
                    renderPdata(r, o.x, o.y + 1, botField, botLen);
                } else {
                    // Duplicate the top field into the bottom field rows.
                    renderPdata(r, o.x, o.y + 1, topField, topLen);
                }
            }
        }
        return used;
    }

    // Decode one field of pixel-code data into a region (mirrors VLC's
    // dvbsub_render_pdata + the 2/4/8bpp run-length decoders).
    void renderPdata(Region& region, int x, int y,
                     const uint8_t* field, size_t fieldLen) {
        if (region.pixbuf.empty()) return;
        if (y < 0 || x < 0 || y >= region.height || x >= region.width) return;

        BitReader bs(field, fieldLen);
        int offset = 0;
        uint8_t* rowBase = region.pixbuf.data() + (size_t)y * region.width;

        while (!bs.eof()) {
            if (y >= region.height) return;
            uint8_t code = (uint8_t)bs.read(8);
            switch (code) {
                case 0x10:
                    pdata2bpp(bs, rowBase + x, region.width - x, offset);
                    break;
                case 0x11:
                    pdata4bpp(bs, rowBase + x, region.width - x, offset);
                    break;
                case 0x12:
                    pdata8bpp(bs, rowBase + x, region.width - x, offset);
                    break;
                // Map tables: VLC does not use them (indices index the CLUT
                // directly at the region depth). Skip their entries.
                case 0x20: bs.skipBytes(2); break;    // 2 to 4 bit: 4 of 4 bits
                case 0x21: bs.skipBytes(4); break;    // 2 to 8 bit: 4 of 8 bits
                case 0x22: bs.skipBytes(16); break;   // 4 to 8 bit: 16 of 8 bits
                case 0xf0:  // end of line
                    rowBase += 2 * region.width;
                    offset = 0;
                    y += 2;
                    break;
                default:
                    break;
            }
        }
    }

    static void emit(uint8_t* p, int width, int& off, int count, int color) {
        if (count <= 0) return;
        if (off + count > width) { off = width + 1; return; }  // signal overflow
        if (count == 1) p[off] = (uint8_t)color;
        else std::memset(p + off, color, count);
        off += count;
    }

    void pdata2bpp(BitReader& s, uint8_t* p, int width, int& off) {
        bool stop = false;
        while (!stop && !s.eof()) {
            int count = 0, color = 0;
            color = (int)s.read(2);
            if (color != 0x00) {
                count = 1;
            } else {
                if (s.read(1) == 0x01) {            // switch 1
                    count = 3 + (int)s.read(3);
                    color = (int)s.read(2);
                } else {
                    if (s.read(1) == 0x00) {        // switch 2
                        switch (s.read(2)) {        // switch 3
                            case 0x00: stop = true; break;
                            case 0x01: count = 2; break;
                            case 0x02: count = 12 + (int)s.read(4); color = (int)s.read(2); break;
                            case 0x03: count = 29 + (int)s.read(8); color = (int)s.read(2); break;
                            default: break;
                        }
                    } else {
                        count = 1;  // 1 pixel of colour 0
                    }
                }
            }
            if (!count) continue;
            if (off + count > width) break;
            emit(p, width, off, count, color);
            if (off > width) break;
        }
        s.align();
    }

    void pdata4bpp(BitReader& s, uint8_t* p, int width, int& off) {
        bool stop = false;
        while (!stop && !s.eof()) {
            int count = 0, color = 0;
            color = (int)s.read(4);
            if (color != 0x00) {
                count = 1;
            } else {
                if (s.read(1) == 0x00) {            // switch 1
                    count = (int)s.read(3);
                    if (count != 0x00) count += 2;
                    else stop = true;
                } else {
                    if (s.read(1) == 0x00) {        // switch 2
                        count = 4 + (int)s.read(2);
                        color = (int)s.read(4);
                    } else {
                        switch (s.read(2)) {        // switch 3
                            case 0x0: count = 1; break;
                            case 0x1: count = 2; break;
                            case 0x2: count = 9 + (int)s.read(4); color = (int)s.read(4); break;
                            case 0x3: count = 25 + (int)s.read(8); color = (int)s.read(4); break;
                            default: break;
                        }
                    }
                }
            }
            if (!count) continue;
            if (off + count > width) break;
            emit(p, width, off, count, color);
            if (off > width) break;
        }
        s.align();
    }

    void pdata8bpp(BitReader& s, uint8_t* p, int width, int& off) {
        bool stop = false;
        while (!stop && !s.eof()) {
            int count = 0, color = 0;
            color = (int)s.read(8);
            if (color != 0x00) {
                count = 1;
            } else {
                if (s.read(1) == 0x00) {            // switch 1
                    count = (int)s.read(7);
                    if (count == 0x00) stop = true;
                } else {
                    count = (int)s.read(7);
                    color = (int)s.read(8);
                }
            }
            if (!count) continue;
            if (off + count > width) break;
            emit(p, width, off, count, color);
            if (off > width) break;
        }
        s.align();
    }

    // ----- CLUT colour conversion (BT.601 video levels, straight RGBA8) -------
    static int clamp8(double v) { return v <= 0.0 ? 0 : v >= 255.0 ? 255 : (int)std::lround(v); }

    static Rgba ycbcrToRgba(int y, int cr, int cb, int t) {
        if (y == 0) return Rgba{};               // luma 0 is fully transparent
        const double l = 1.164383 * (y - 16);    // black is 16, white 235
        return rgba(clamp8(l + 1.596027 * (cr - 128)),
                    clamp8(l - 0.391762 * (cb - 128) - 0.812968 * (cr - 128)),
                    clamp8(l + 2.017232 * (cb - 128)),
                    255 - t);                    // T = transparency
    }

    // The pixels as `out`'s runs. False when none of them can be seen.
    static bool pack(const std::vector<uint8_t>& pixels, NanoDvbSub::Region& out) {
        const bool small = out.palette.size() <= 16;
        const size_t longest = small ? 16 : 256;
        bool visible = false;
        for (size_t i = 0; i < pixels.size();) {
            size_t n = 1;
            while (n < longest && i + n < pixels.size() && pixels[i + n] == pixels[i]) n++;
            const uint8_t colour = pixels[i] < out.palette.size() ? pixels[i] : 0;
            if (small) {
                out.runs.push_back((uint8_t)(((n - 1) << 4) | colour));
            } else {
                out.runs.push_back((uint8_t)(n - 1));
                out.runs.push_back(colour);
            }
            visible = visible || out.palette[colour][3] != 0;
            i += n;
        }
        out.runs.shrink_to_fit();
        return visible;
    }

    // ----- compose the current page into output regions ---------------------
    void render(DisplaySet& ds) {
        if (!mHasPage) return;

        for (auto& rd : mPage.regionDefs) {
            Region* region = findRegion(rd.id);
            if (!region || region->pixbuf.empty()) continue;

            Clut* clut = findClut(region->clut);

            // Resolve the palette for this region depth, falling back to the
            // default CLUTs when the referenced CLUT is missing (per spec).
            const Clut& colours = clut ? *clut : mDefaultClut;
            const Rgba* palette = colours.c8b.data();
            size_t paletteSize = colours.c8b.size();
            if (region->depth == 1) {
                palette = colours.c2b.data();
                paletteSize = colours.c2b.size();
            } else if (region->depth == 2) {
                palette = colours.c4b.data();
                paletteSize = colours.c4b.size();
            }

            NanoDvbSub::Region outr;
            outr.x = mDisplay.x + rd.x;
            outr.y = mDisplay.y + rd.y;
            outr.w = region->width;
            outr.h = region->height;
            outr.canvasW = mDisplay.widthMinus1 + 1;
            outr.canvasH = mDisplay.heightMinus1 + 1;
            outr.palette.assign(palette, palette + paletteSize);
            if (pack(region->pixbuf, outr)) ds.regions.push_back(std::move(outr));
        }
    }

    // State.
    int mPageIds[2];
    const std::atomic<bool>* mAbort;
    size_t mHeld = 0;            // bytes of the display sets so far
    bool mHasPage = false;

    Page mPage;
    Display mDisplay;
    Clut mDefaultClut;
    std::vector<Region> mRegions;
    std::vector<Clut> mCluts;
};

// ---------------------------------------------------------------------------
// Minimal MPEG-TS reading: the program's streams, the player's zero, the subtitle PES. The packets, the
// tables' sections and the times are read as NanoTsDemux does (NanoTsRead.h).
// ---------------------------------------------------------------------------

using nanots::pesPts;
using nanots::ptsDiff;
using nanots::SectionAssembler;
using nanots::TsPacket;

constexpr int TS_PACKET = nanots::kPacket;
constexpr int64_t kHeadBudget = 8 * 1024 * 1024;          // PAT, PMT and the first pictures are at the head
constexpr size_t kMaxPes = 6 + 0xffff;                    // the largest PES whose length is given

// Where 0x47 recurs every 188 bytes for four packets, or -1.
long findTsAlignment(const uint8_t* d, size_t n) {
    for (size_t off = 0; off + 4 * TS_PACKET <= n; off++) {
        if (d[off] == 0x47 && d[off + TS_PACKET] == 0x47 && d[off + 2 * TS_PACKET] == 0x47 &&
            d[off + 3 * TS_PACKET] == 0x47)
            return (long)off;
    }
    return -1;
}

// Calls fn(packet) for the file's packets that carry a payload, until fn returns false, `budget` bytes
// were read (-1: all) or `abort` is set. Reads in pieces: a recording can have gigabytes. A file that
// does not start as a transport stream is left at once; where bytes are missing later on, the packets
// are found again.
template <typename Fn>
void eachPacket(int fd, int64_t budget, const std::atomic<bool>* abort, Fn&& fn) {
    std::vector<uint8_t> chunk((size_t)TS_PACKET * 512);
    bool synced = false;
    int64_t pos = 0;
    while (budget < 0 || pos < budget) {
        if (abort && abort->load()) return;
        const ssize_t n = pread(fd, chunk.data(), chunk.size(), pos);
        if (n < TS_PACKET) return;
        if (!synced || chunk[0] != 0x47) {
            const long at = findTsAlignment(chunk.data(), (size_t)n);
            if (at < 0 && !synced) return;
            synced = true;
            if (at != 0) {
                pos += at > 0 ? (int64_t)at : (int64_t)n;
                continue;
            }
        }
        const int nPkts = (int)(n / TS_PACKET);
        pos += (int64_t)nPkts * TS_PACKET;
        for (int i = 0; i < nPkts; i++) {
            const uint8_t* pkt = chunk.data() + (size_t)i * TS_PACKET;
            TsPacket p;
            if (!nanots::readPacket(pkt, p)) continue;
            if (!fn(p)) return;
        }
    }
}

// What a PMT says of its program.
struct Program {
    int number = -1;
    int videoPid = -1;            // the one the player shows: the first
    std::vector<int> audioPids;
    std::vector<NanoDvbSub::Track> subs;
};

// The three letters of a language code at `p`, in lower case; empty when they are none or say "undetermined".
std::string languageAt(const uint8_t* p) {
    std::string code;
    for (int k = 0; k < 3; k++) {
        const int c = p[k] | 0x20;
        if (c < 'a' || c > 'z') return {};
        code += (char)c;
    }
    return code == "und" ? std::string() : code;
}

// Parse a PMT section. The subtitles are the streams (stream_type 0x06) with a DVB subtitling_descriptor
// (tag 0x59), one track for each language in it; without any, the first such stream that no descriptor says
// is something else. Returns whether the section was a PMT.
bool parsePmt(const std::vector<uint8_t>& s, Program& prog) {
    if (s.size() < 12 || s[0] != 0x02 || !(s[5] & 0x01)) return false;   // table_id, current_next
    prog = Program();
    prog.number = (s[3] << 8) | s[4];
    int sectionLen = ((s[1] & 0x0f) << 8) | s[2];
    int end = 3 + sectionLen - 4;  // minus CRC32
    if (end > (int)s.size()) end = (int)s.size();
    int programInfoLen = ((s[10] & 0x0f) << 8) | s[11];
    int i = 12 + programInfoLen;

    NanoDvbSub::Track unnamed;    // the first private stream that may be subtitles
    while (i + 5 <= end) {
        int streamType = s[i];
        int pid = ((s[i + 1] & 0x1f) << 8) | s[i + 2];
        int esInfoLen = ((s[i + 3] & 0x0f) << 8) | s[i + 4];
        int descEnd = i + 5 + esInfoLen;
        if (descEnd > end) descEnd = end;

        bool audio = streamType == 0x03 || streamType == 0x04 || streamType == 0x0f ||
                     streamType == 0x11 || streamType == 0x81 || streamType == 0x87;
        if (streamType == 0x01 || streamType == 0x02 || streamType == 0x1b || streamType == 0x24) {
            if (prog.videoPid < 0) prog.videoPid = pid;
        } else if (streamType == 0x06) {
            bool subtitles = false, other = false;
            std::string lang;                 // the stream's, from a descriptor that is not the subtitles' own
            std::vector<NanoDvbSub::Track> found;
            for (int d = i + 5; d + 2 <= descEnd; d += 2 + s[d + 1]) {
                const int tag = s[d];
                const int body = d + 2, bodyEnd = std::min(body + s[d + 1], descEnd);
                if (tag == 0x59) {
                    subtitles = true;
                    // Eight bytes a language: its code, its type, its own page and the one it shares.
                    for (int e = body; e + 8 <= bodyEnd; e += 8) {
                        NanoDvbSub::Track t;
                        t.pid = pid;
                        t.pages[0] = (s[e + 4] << 8) | s[e + 5];
                        t.pages[1] = (s[e + 6] << 8) | s[e + 7];
                        t.lang = languageAt(&s[e]);
                        const auto same = std::find_if(found.begin(), found.end(), [&](const NanoDvbSub::Track& f) {
                            return f.pages[0] == t.pages[0];
                        });
                        if (same == found.end()) found.push_back(t);          // else the same pictures again
                        else if (same->lang.empty()) same->lang = t.lang;
                    }
                } else if (tag == 0x6a || tag == 0x7a || tag == 0x7b || tag == 0x7c) {
                    audio = true;             // AC-3, E-AC-3, DTS, AAC
                } else if (tag == 0x0a) {     // a language
                    if (body + 3 <= bodyEnd && lang.empty()) lang = languageAt(&s[body]);
                } else if (tag != 0x52) {
                    other = true;             // teletext and the like; a stream number says nothing
                }
            }
            if (subtitles) {
                if (found.empty()) {          // the descriptor names none
                    found.emplace_back();
                    found[0].pid = pid;
                }
                if (found.size() == 1) {      // all there is in the stream, whatever number its pages have
                    found[0].pages[0] = found[0].pages[1] = -1;
                    if (found[0].lang.empty()) found[0].lang = lang;
                }
                // A page that is another language's own is not a shared one: its regions and objects have the
                // same numbers, and would be drawn over this language's.
                for (NanoDvbSub::Track& t : found) {
                    if (std::any_of(found.begin(), found.end(),
                                    [&](const NanoDvbSub::Track& f) { return f.pages[0] == t.pages[1]; }))
                        t.pages[1] = t.pages[0];
                }
                const bool listed = std::any_of(prog.subs.begin(), prog.subs.end(),
                                                [&](const NanoDvbSub::Track& t) { return t.pid == pid; });
                if (!listed) prog.subs.insert(prog.subs.end(), found.begin(), found.end());
            } else if (!audio && !other && unnamed.pid < 0) {
                unnamed.pid = pid;
                unnamed.lang = lang;
            }
        }
        if (audio) prog.audioPids.push_back(pid);
        i = descEnd;
    }
    if (prog.subs.empty() && unnamed.pid >= 0) prog.subs.push_back(unnamed);
    return true;
}

// The streams of the program the player shows, from the file's head: the first in the PAT's order that is in
// the recording and has a picture (a PAT often still names every channel the broadcaster sent). Reads until
// its PMT names subtitles. A damaged table counts only as long as no whole one came.
void findProgram(int fd, const std::atomic<bool>* abort, Program& prog) {
    struct Table {
        int pid = -1;
        SectionAssembler parts;
        bool seen = false, whole = false;
        Program program;
    };
    std::vector<int> pids;                       // what the PAT lists, and a table for each
    std::vector<Table> tables;
    SectionAssembler patParts;
    std::vector<uint8_t> section;
    eachPacket(fd, kHeadBudget, abort, [&](const TsPacket& p) {
        if (p.pid == 0) {
            if (!patParts.feed(p.payload, p.len, p.start, section)) return true;
            const std::vector<int> now = nanots::patPrograms(section);
            if (now.empty() || now == pids || !(pids.empty() || nanots::sectionIntact(section))) return true;
            pids = now;
            tables.assign(pids.size(), Table());
            for (size_t k = 0; k < pids.size(); k++) tables[k].pid = pids[k];
            return true;
        }
        bool news = false;
        for (Table& t : tables) {
            if (t.pid != p.pid || !t.parts.feed(p.payload, p.len, p.start, section)) continue;
            const bool whole = nanots::sectionIntact(section);
            if (t.whole ? !whole || !t.program.subs.empty() : t.seen && !whole) continue;
            Program now;
            if (!parsePmt(section, now)) continue;
            if (t.whole && now.number != t.program.number) continue;   // two programs' tables on one PID
            t.program = now;
            t.seen = true;
            t.whole = whole;
            news = true;
        }
        if (!news) return true;
        for (const Table& t : tables) {
            if (!t.whole) return true;           // it may still come
            if (t.program.videoPid >= 0) return t.program.subs.empty();
        }
        return true;
    });

    const Table* best = nullptr;
    for (const Table& t : tables) {
        if (t.seen && (!best || (best->program.videoPid < 0 && t.program.videoPid >= 0))) best = &t;
    }
    if (best) prog = best->program;
}

// The PTS the player calls 0 (NanoDvbSub::Zero). False when the head has none.
bool findZero(int fd, const Program& prog, NanoDvbSub::Zero zero, const std::atomic<bool>* abort, int64_t& pts) {
    std::vector<int> wait;                       // the streams whose first PTS is still to come
    if (prog.videoPid >= 0) wait.push_back(prog.videoPid);
    if (zero == NanoDvbSub::Zero::EarliestStream)
        wait.insert(wait.end(), prog.audioPids.begin(), prog.audioPids.end());
    if (wait.empty()) return false;
    bool found = false;
    eachPacket(fd, kHeadBudget, abort, [&](const TsPacket& p) {
        if (!p.start) return true;
        const auto it = std::find(wait.begin(), wait.end(), p.pid);
        int64_t first = 0;
        if (it == wait.end() || !pesPts(p.payload, (size_t)p.len, first)) return true;
        if (!found || ptsDiff(first, pts) < 0) pts = first;
        found = true;
        wait.erase(it);
        return !wait.empty();
    });
    return found;
}

// PES reassembler for the subtitle PID. A PES with a lost packet is left out: what comes after the gap
// would be read as something else.
struct PesAssembler {
    std::vector<uint8_t> buf;
    bool started = false;
    int lastCc = -1;

    // The whole PES's size, or 0 when it does not say.
    size_t length() const {
        if (buf.size() < 6) return 0;
        const size_t n = ((size_t)buf[4] << 8) | buf[5];
        return n ? 6 + n : 0;
    }

    void drop() {
        buf.clear();
        started = false;
    }

    // Calls whole(pes) for each PES that is complete with this packet.
    template <typename Fn>
    void feed(const TsPacket& p, Fn&& whole) {
        if (p.start) {
            finish(whole);
            buf.assign(p.payload, p.payload + p.len);
            started = true;
        } else {
            if (!started || p.cc == lastCc) return;   // a packet may be sent twice
            if (p.cc != ((lastCc + 1) & 0x0f) || buf.size() + (size_t)p.len > kMaxPes + TS_PACKET) {
                drop();
                return;
            }
            buf.insert(buf.end(), p.payload, p.payload + p.len);
        }
        lastCc = p.cc;
        const size_t want = length();
        if (want && buf.size() >= want) {
            buf.resize(want);
            whole(buf);
            drop();
        }
    }

    // The next PES begins, or the file ends: one that does not give its length ends here.
    template <typename Fn>
    void finish(Fn&& whole) {
        if (started && !length()) whole(buf);
        drop();
    }
};

// The payload of a private_stream_1 PES, and its PTS (90 kHz), -1 without one. False for anything else.
bool parsePesHeader(const std::vector<uint8_t>& pes, int64_t& pts,
                    const uint8_t*& payload, size_t& payloadLen) {
    if (pes.size() < 9) return false;
    if (!(pes[0] == 0x00 && pes[1] == 0x00 && pes[2] == 0x01 && pes[3] == 0xbd)) return false;
    if ((pes[6] & 0xc0) != 0x80) return false;   // not the expected '10' marker
    const size_t headerEnd = 9 + (size_t)pes[8];
    if (headerEnd > pes.size()) return false;
    if (!pesPts(pes.data(), pes.size(), pts)) pts = -1;

    payload = pes.data() + headerEnd;
    payloadLen = pes.size() - headerEnd;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// NanoDvbSub public API
// ---------------------------------------------------------------------------

NanoDvbSub::~NanoDvbSub() { close(); }

void NanoDvbSub::Region::paint(std::vector<uint8_t>& rgba) const {
    const size_t pixels = (size_t)w * (size_t)h;
    rgba.assign(pixels * 4, 0);
    const bool small = palette.size() <= 16;
    size_t at = 0;
    for (size_t i = 0; i < runs.size();) {
        size_t n = 0, colour = 0;
        if (small) {
            n = (size_t)(runs[i] >> 4) + 1;
            colour = runs[i] & 0x0f;
            i += 1;
        } else {
            if (i + 1 >= runs.size()) return;
            n = (size_t)runs[i] + 1;
            colour = runs[i + 1];
            i += 2;
        }
        if (colour >= palette.size()) return;
        for (; n > 0 && at < pixels; n--, at++) std::memcpy(&rgba[at * 4], palette[colour].data(), 4);
    }
}

void NanoDvbSub::close() {
    mRegions.clear();
    mRegions.shrink_to_fit();
    mOpen = false;
}

std::vector<NanoDvbSub::Track> NanoDvbSub::probe(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return {};
    Program prog;
    findProgram(fd, nullptr, prog);
    ::close(fd);
    return prog.subs;
}

bool NanoDvbSub::open(const std::string& path, const Track& track, const std::atomic<bool>* abort, Zero zero) {
    close();
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    Program prog;
    findProgram(fd, abort, prog);
    const Track sub = track.pid < 0 && !prog.subs.empty() ? prog.subs[0] : track;
    if (sub.pid < 0) { ::close(fd); return false; }
    int64_t zeroPts = 0;
    const bool haveZero = findZero(fd, prog, zero, abort, zeroPts);

    // Each PES is decoded as it is complete, so only the timeline stays in memory.
    DvbSubDecoder dec(sub.pages, abort);
    std::vector<DvbSubDecoder::DisplaySet> sets;
    PesAssembler pesAsm;
    double lastPts = 0;
    bool haveLastPts = false;
    auto whole = [&](const std::vector<uint8_t>& pes) {
        int64_t pts = -1;
        const uint8_t* payload = nullptr;
        size_t payloadLen = 0;
        if (!parsePesHeader(pes, pts, payload, payloadLen)) return;
        if (pts >= 0) {
            lastPts = (double)(haveZero ? ptsDiff(pts, zeroPts) : pts) / 90000.0;
            haveLastPts = true;
        }
        if (haveLastPts) dec.decode(payload, payloadLen, lastPts, sets);   // without a PTS: goes with the last
    };
    eachPacket(fd, -1, abort, [&](const TsPacket& p) {
        if (p.pid != sub.pid) return true;
        pesAsm.feed(p, whole);
        return !dec.done();
    });
    ::close(fd);
    if (abort && abort->load()) return false;   // cancelled (deselect/teardown)
    pesAsm.finish(whole);

    // The timeline: a display set shows until its time is out or the next one comes, which may be empty (it
    // clears the screen).
    constexpr double kLastDuration = 8.0;
    std::stable_sort(sets.begin(), sets.end(),
                     [](const DvbSubDecoder::DisplaySet& a, const DvbSubDecoder::DisplaySet& b) { return a.pts < b.pts; });
    for (size_t i = 0; i < sets.size(); i++) {
        const double start = sets[i].pts;
        double end = sets[i].until;
        if (i + 1 < sets.size()) end = std::min(end, sets[i + 1].pts);
        else if (end >= DvbSubDecoder::kNoEnd) end = start + kLastDuration;
        if (end <= start) continue;
        for (auto& r : sets[i].regions) {
            r.startSec = start;
            r.endSec = end;
            mRegions.push_back(std::move(r));
        }
    }

    mOpen = !mRegions.empty();
    return mOpen;
}
