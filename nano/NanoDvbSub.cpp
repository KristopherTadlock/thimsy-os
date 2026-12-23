// NanoDvbSub - self-contained DVB subtitle decoder. See NanoDvbSub.h.
//
// Faithful translation of VLC's modules/codec/dvbsub.c (ETSI EN 300 743) plus a
// minimal MPEG-TS demuxer good enough to find and reassemble the subtitle PES.

#include "NanoDvbSub.h"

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
        : mStart(data), mEnd(data + len), mLen(len) {}

    // Total bytes in the buffer.
    size_t bytes() const { return mLen; }

    // Current bit position from the start (in bits).
    size_t pos() const { return mBitPos; }

    // Pointer to the start of the buffer (for object-data field slicing).
    const uint8_t* start() const { return mStart; }
    const uint8_t* end() const { return mEnd; }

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
    const uint8_t* mEnd;
    size_t mLen;
    size_t mBitPos = 0;
};

// ---------------------------------------------------------------------------
// DVB subtitle decoder state model (mirrors VLC's decoder_sys_t).
// ---------------------------------------------------------------------------

struct Color {  // a single CLUT entry stored as YCbCr + transparency
    uint8_t Y = 0, Cr = 0, Cb = 0, T = 0xff;
};

struct Clut {
    int id = 0;
    int version = -1;
    Color c2b[4];
    Color c4b[16];
    Color c8b[256];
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
    bool windowed = false;
    int x = 0, y = 0, maxX = 0, maxY = 0;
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
        std::vector<NanoDvbSub::Region> regions;  // empty = clearing display set
    };

    explicit DvbSubDecoder(const std::atomic<bool>* abort) : mAbort(abort) {
        defaultClutInit();
        defaultDdsInit();
    }

    // Nothing more is wanted: cancelled, or the timeline has all the memory it may have.
    bool done() const { return mHeld > kMaxTimelineBytes || (mAbort && mAbort->load()); }

    int displayWidth() const { return mDisplay.widthMinus1 + 1; }
    int displayHeight() const { return mDisplay.heightMinus1 + 1; }

    // Feed one DVB subtitle PES payload (starting at data_identifier) plus its
    // presentation time in seconds. Appends at most one DisplaySet to out.
    void decode(const uint8_t* buf, size_t len, double ptsSec,
                std::vector<DisplaySet>& out) {
        if (len < 2) return;

        // A change of PTS means a new display set; reset the DDS to SD default
        // (VLC does this: a new PTS is a good sign we may get a fresh DDS).
        if (mHasPts && ptsSec != mPts) defaultDdsInit();
        mPts = ptsSec;
        mHasPts = true;

        BitReader bs(buf, len);
        if (bs.read(8) != 0x20) return;  // data_identifier
        if (bs.read(8) != 0x00) return;  // subtitle_stream_id

        mPageUpdated = false;

        uint32_t sync = bs.read(8);
        while (sync == 0x0f && !done()) {
            decodeSegment(bs);
            sync = bs.read(8);
        }
        // End marker: (sync & 0x3f) == 0x3f, i.e. 0xff.

        // VLC renders when a page exists and was (re)composed in this packet.
        if (mHasPage && mPageUpdated) {
            DisplaySet ds;
            ds.pts = mPts;
            render(ds);
            mHeld += bytesOf(ds);
            out.push_back(std::move(ds));
        }
    }

private:
    static size_t bytesOf(const DisplaySet& ds) {
        size_t n = sizeof(ds);
        for (const auto& r : ds.regions) n += sizeof(r) + r.palette.size() * 4 + r.runs.size();
        return n;
    }

    // ----- default CLUTs (EN 300-743 section 10), as in VLC ------------------
    static int16_t rgbToY(int r, int g, int b) { return (int16_t)((77 * r + 150 * g + 29 * b) / 256); }
    static int16_t rgbToU(int r, int g, int b) { return (int16_t)((-44 * r - 87 * g + 131 * b) / 256); }
    static int16_t rgbToV(int r, int g, int b) { return (int16_t)((131 * r - 110 * g - 21 * b) / 256); }

    void defaultClutInit() {
        // 4-entry CLUT.
        for (int i = 0; i < 4; i++) {
            int R = 0, G = 0, B = 0, T = 0;
            if (!(i & 0x2) && !(i & 0x1)) T = 0xFF;
            else if (!(i & 0x2) && (i & 0x1)) R = G = B = 0xFF;
            else if ((i & 0x2) && !(i & 0x1)) R = G = B = 0;
            else R = G = B = 0x7F;
            mDefaultClut.c2b[i].Y  = (uint8_t)rgbToY(R, G, B);
            mDefaultClut.c2b[i].Cb = (uint8_t)rgbToV(R, G, B);  // note: VLC stores V into Cb here
            mDefaultClut.c2b[i].Cr = (uint8_t)rgbToU(R, G, B);  // and U into Cr (matches VLC source)
            mDefaultClut.c2b[i].T  = (uint8_t)T;
        }
        // 16-entry CLUT.
        for (int i = 0; i < 16; i++) {
            int R = 0, G = 0, B = 0, T = 0;
            if (!(i & 0x8)) {
                if (!(i & 0x4) && !(i & 0x2) && !(i & 0x1)) {
                    T = 0xFF;
                } else {
                    R = (i & 0x1) ? 0xFF : 0;
                    G = (i & 0x2) ? 0xFF : 0;
                    B = (i & 0x4) ? 0xFF : 0;
                }
            } else {
                R = (i & 0x1) ? 0x7F : 0;
                G = (i & 0x2) ? 0x7F : 0;
                B = (i & 0x4) ? 0x7F : 0;
            }
            mDefaultClut.c4b[i].Y  = (uint8_t)rgbToY(R, G, B);
            mDefaultClut.c4b[i].Cr = (uint8_t)rgbToV(R, G, B);
            mDefaultClut.c4b[i].Cb = (uint8_t)rgbToU(R, G, B);
            mDefaultClut.c4b[i].T  = (uint8_t)T;
        }
        // 256-entry CLUT: VLC memsets to 0xFF (opaque white-ish placeholder).
        for (int i = 0; i < 256; i++) {
            mDefaultClut.c8b[i].Y = mDefaultClut.c8b[i].Cr =
                mDefaultClut.c8b[i].Cb = mDefaultClut.c8b[i].T = 0xFF;
        }
    }

    void defaultDdsInit() {
        mDisplay.version = 0xff;  // an invalid version so it is always different
        mDisplay.widthMinus1 = 720 - 1;
        mDisplay.heightMinus1 = 576 - 1;
        mDisplay.windowed = false;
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
    void decodeSegment(BitReader& bs) {
        int type = (int)bs.read(8);
        bs.read(16);  // page_id - we accept any page id (single-program file)
        int size = (int)bs.read(16);

        switch (type) {
            case ST_PAGE_COMPOSITION:   decodePageComposition(bs, size); break;
            case ST_REGION_COMPOSITION: decodeRegionComposition(bs, size); break;
            case ST_CLUT_DEFINITION:    decodeClut(bs, size); break;
            case ST_OBJECT_DATA:        decodeObject(bs, size); break;
            case ST_DISPLAY_DEFINITION: decodeDisplayDefinition(bs, size); break;
            case ST_ALTERNATE_CLUT:     bs.skipBytes(size); break;  // 10-bit/HDR not needed
            case ST_ENDOFDISPLAY:       bs.skipBytes(size); break;
            case ST_STUFFING:           bs.skipBytes(size); break;
            default:                    bs.skipBytes(size); break;
        }
    }

    void decodePageComposition(BitReader& bs, int segLen) {
        int timeout = (int)bs.read(8);
        int version = (int)bs.read(4);
        int state = (int)bs.read(2);
        bs.skip(2);  // reserved

        if (state == PCS_STATE_CHANGE) {
            // End of an epoch: reset the decoder buffers.
            freeAll();
        }

        // Version unchanged: nothing to do.
        if (mHasPage && mPage.version == version) {
            bs.skipBytes(segLen - 2);
            return;
        }

        // New version: drop the old region defs.
        mPage.regionDefs.clear();
        mPage.version = version;
        mPage.timeout = timeout;
        mHasPage = true;
        mPageUpdated = true;

        int n = (segLen - 2) / 6;
        if (n <= 0) return;
        for (int i = 0; i < n; i++) {
            RegionDef rd;
            rd.id = (int)bs.read(8);
            bs.skip(8);  // reserved
            rd.x = (int)bs.read(16);
            rd.y = (int)bs.read(16);
            bool listed = false;
            for (const auto& other : mPage.regionDefs) listed = listed || other.id == rd.id;
            if (!listed) mPage.regionDefs.push_back(rd);
        }
    }

    void decodeRegionComposition(BitReader& bs, int segLen) {
        int id = (int)bs.read(8);
        int version = (int)bs.read(4);

        Region* region = findRegion(id);
        if (region && region->version == version) {
            bs.skip(8 * (segLen - 1) - 4);
            return;
        }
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
        int processed = 10;
        while (processed < segLen) {
            ObjectDef o;
            o.id = (int)bs.read(16);
            o.type = (int)bs.read(2);
            bs.skip(2);  // provider
            o.x = (int)bs.read(12);
            bs.skip(4);  // reserved
            o.y = (int)bs.read(12);
            processed += 6;
            if (o.type == 0x01 || o.type == 0x02) {  // basic char / composite string
                bs.read(8);  // fg pixel code
                bs.read(8);  // bg pixel code
                processed += 2;
            }
            region->objects.push_back(o);
        }
    }

    void decodeClut(BitReader& bs, int segLen) {
        int id = (int)bs.read(8);
        int version = (int)bs.read(4);

        Clut* clut = findClut(id);
        if (clut && clut->version == version) {
            bs.skip(8 * segLen - 12);
            return;
        }
        if (!clut) {
            mCluts.emplace_back();
            clut = &mCluts.back();
        }

        // Initialise to the default CLUT, then apply the entries (VLC resets
        // the CLUT to the default before parsing a new version).
        std::memcpy(clut->c2b, mDefaultClut.c2b, sizeof(clut->c2b));
        std::memcpy(clut->c4b, mDefaultClut.c4b, sizeof(clut->c4b));
        std::memcpy(clut->c8b, mDefaultClut.c8b, sizeof(clut->c8b));

        clut->id = id;
        clut->version = version;
        bs.skip(4);  // reserved

        int processed = 2;
        while (processed < segLen) {
            int cid = (int)bs.read(8);
            int type = (int)bs.read(3);
            bs.skip(4);
            bool fullRange = bs.read(1) != 0;
            uint8_t y, cr, cb, t;
            if (fullRange) {
                y  = (uint8_t)bs.read(8);
                cr = (uint8_t)bs.read(8);
                cb = (uint8_t)bs.read(8);
                t  = (uint8_t)bs.read(8);
                processed += 6;
            } else {
                y  = (uint8_t)(bs.read(6) << 2);
                cr = (uint8_t)(bs.read(4) << 4);
                cb = (uint8_t)(bs.read(4) << 4);
                t  = (uint8_t)(bs.read(2) << 6);
                processed += 4;
            }
            // VLC: luma 0 is treated as fully transparent.
            if (y == 0) { cr = cb = 0; t = 0xff; }

            if ((type & 0x04) && cid < 4) {
                clut->c2b[cid] = {y, cr, cb, t};
            }
            if ((type & 0x02) && cid < 16) {
                clut->c4b[cid] = {y, cr, cb, t};
            }
            if (type & 0x01) {
                clut->c8b[cid] = {y, cr, cb, t};
            }
        }
    }

    void decodeDisplayDefinition(BitReader& bs, int segLen) {
        int version = (int)bs.read(4);
        if (mDisplay.version == version) {
            bs.skip(8 * segLen - 4);
            return;
        }
        mDisplay.version = version;
        mDisplay.windowed = bs.read(1) != 0;
        bs.skip(3);  // reserved
        mDisplay.widthMinus1 = (int)bs.read(16);
        mDisplay.heightMinus1 = (int)bs.read(16);
        if (mDisplay.windowed) {
            mDisplay.x = (int)bs.read(16);
            mDisplay.maxX = (int)bs.read(16);
            mDisplay.y = (int)bs.read(16);
            mDisplay.maxY = (int)bs.read(16);
        } else {
            mDisplay.x = 0;
            mDisplay.maxX = mDisplay.widthMinus1;
            mDisplay.y = 0;
            mDisplay.maxY = mDisplay.heightMinus1;
        }
    }

    void decodeObject(BitReader& bs, int segLen) {
        int id = (int)bs.read(16);
        bs.skip(4);  // version
        int codingMethod = (int)bs.read(2);

        if (codingMethod > 1) {
            bs.skip(8 * (segLen - 2) - 6);
            return;
        }

        // Render only if some region references this object.
        bool needed = false;
        for (auto& r : mRegions) {
            for (auto& o : r.objects) if (o.id == id) { needed = true; break; }
            if (needed) break;
        }
        if (!needed) {
            bs.skip(8 * (segLen - 2) - 6);
            return;
        }

        bs.skip(1);  // non_modifying_colour_flag
        bs.skip(1);  // reserved

        if (codingMethod == 0x00) {
            int topLen = (int)bs.read(16);
            int botLen = (int)bs.read(16);
            // Field data follows immediately, byte-aligned at this point.
            const uint8_t* base = bs.start() + bs.pos() / 8;
            const uint8_t* topField = base;
            const uint8_t* botField = topField + topLen;

            bs.skip(8 * (segLen - 7));

            // Sanity check.
            if (segLen < topLen + botLen + 7) return;
            if (topField + topLen + botLen > bs.end()) return;

            for (auto& r : mRegions) {
                for (auto& o : r.objects) {
                    if (o.id != id) continue;
                    if (done()) return;
                    renderPdata(r, o.x, o.y, topField, topLen);
                    if (botLen) {
                        renderPdata(r, o.x, o.y + 1, botField, botLen);
                    } else {
                        // Duplicate the top field into the bottom field rows.
                        renderPdata(r, o.x, o.y + 1, topField, topLen);
                    }
                }
            }
        }
        // codingMethod == 1 (characters) is not produced by typical encoders and
        // is not rendered here (VLC stores the raw codes but cannot map them).
    }

    // Decode one field of pixel-code data into a region (mirrors VLC's
    // dvbsub_render_pdata + the 2/4/8bpp run-length decoders).
    void renderPdata(Region& region, int x, int y,
                     const uint8_t* field, int fieldLen) {
        if (region.pixbuf.empty()) return;
        if (y < 0 || x < 0 || y >= region.height || x >= region.width) return;

        BitReader bs(field, (size_t)fieldLen);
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
                case 0x20:
                case 0x21:
                case 0x22:
                    // Map tables: VLC does not use them (indices index the CLUT
                    // directly at the region depth). Skip.
                    break;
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

    // ----- CLUT colour conversion (BT.601, straight RGBA8) ------------------
    static uint8_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

    static void ycbcrToRgba(const Color& c, uint8_t out[4]) {
        int Y = c.Y, Cr = c.Cr, Cb = c.Cb;
        int R = (int)std::lround(Y + 1.402 * (Cr - 128));
        int G = (int)std::lround(Y - 0.344136 * (Cb - 128) - 0.714136 * (Cr - 128));
        int B = (int)std::lround(Y + 1.772 * (Cb - 128));
        out[0] = clamp8(R);
        out[1] = clamp8(G);
        out[2] = clamp8(B);
        out[3] = (uint8_t)(255 - c.T);  // T = transparency, alpha = 255 - T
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

        int baseX = 0, baseY = 0;
        if (mDisplay.windowed) {
            baseX += mDisplay.x;
            baseY += mDisplay.y;
        }

        for (auto& rd : mPage.regionDefs) {
            Region* region = findRegion(rd.id);
            if (!region || region->pixbuf.empty()) continue;

            Clut* clut = findClut(region->clut);

            // Resolve the palette for this region depth, falling back to the
            // default CLUTs when the referenced CLUT is missing (per spec).
            const Color* palette;
            int paletteSize;
            if (region->depth == 1) {
                palette = clut ? clut->c2b : mDefaultClut.c2b;
                paletteSize = 4;
            } else if (region->depth == 2) {
                palette = clut ? clut->c4b : mDefaultClut.c4b;
                paletteSize = 16;
            } else {
                palette = clut ? clut->c8b : mDefaultClut.c8b;
                paletteSize = 256;
            }

            NanoDvbSub::Region outr;
            outr.x = baseX + rd.x;
            outr.y = baseY + rd.y;
            outr.w = region->width;
            outr.h = region->height;
            outr.palette.resize((size_t)paletteSize);
            for (int c = 0; c < paletteSize; c++) ycbcrToRgba(palette[c], outr.palette[(size_t)c].data());
            if (pack(region->pixbuf, outr)) ds.regions.push_back(std::move(outr));
        }
    }

    // State.
    const std::atomic<bool>* mAbort;
    size_t mHeld = 0;            // bytes of the display sets so far
    double mPts = 0;
    bool mHasPts = false;
    bool mHasPage = false;
    bool mPageUpdated = false;

    Page mPage;
    Display mDisplay;
    Clut mDefaultClut;
    std::vector<Region> mRegions;
    std::vector<Clut> mCluts;
};

// ---------------------------------------------------------------------------
// Minimal MPEG-TS reading: the program's streams, the player's zero, the subtitle PES.
// ---------------------------------------------------------------------------

constexpr int TS_PACKET = 188;
constexpr int64_t kPtsWrap = int64_t(1) << 33;            // a PTS has 33 bits: it starts again after 26.5 hours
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

struct TsPacket {
    int pid = 0;
    bool start = false;               // a section or PES begins in it
    int cc = 0;                       // continuity counter
    const uint8_t* payload = nullptr;
    int len = 0;
};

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
            if (pkt[0] != 0x47 || (pkt[1] & 0x80)) continue;   // out of step, or received with errors
            const int afc = (pkt[3] >> 4) & 0x03;
            if (!(afc & 0x01)) continue;                       // no payload
            const int off = afc == 0x03 ? 5 + pkt[4] : 4;
            if (off >= TS_PACKET) continue;
            TsPacket p;
            p.pid = ((pkt[1] & 0x1f) << 8) | pkt[2];
            p.start = (pkt[1] & 0x40) != 0;
            p.cc = pkt[3] & 0x0f;
            p.payload = pkt + off;
            p.len = TS_PACKET - off;
            if (!fn(p)) return;
        }
    }
}

// Section reassembler for PSI (PAT/PMT). Collects payload across TS packets
// using payload_unit_start_indicator and the pointer_field.
struct SectionAssembler {
    std::vector<uint8_t> buf;
    int expectLen = -1;  // total section length (incl. header) or -1

    // Feed a TS payload. Returns a complete section in 'section' if one is ready.
    bool feed(const uint8_t* payload, int len, bool pusi, std::vector<uint8_t>& section) {
        const uint8_t* p = payload;
        int remaining = len;
        if (pusi) {
            if (remaining < 1) return false;
            int ptr = p[0];
            p += 1; remaining -= 1;
            if (ptr > remaining) ptr = remaining;
            // Bytes before the pointer belong to a previous section; ignore for
            // simplicity (PAT/PMT here start fresh at the pointer).
            p += ptr; remaining -= ptr;
            buf.clear();
            expectLen = -1;
        }
        if (buf.empty() && !pusi) return false;  // waiting for a start
        buf.insert(buf.end(), p, p + remaining);
        if (expectLen < 0 && buf.size() >= 3) {
            int sectionLen = ((buf[1] & 0x0f) << 8) | buf[2];
            expectLen = sectionLen + 3;  // 3-byte prefix before section_length field count
        }
        if (expectLen > 0 && (int)buf.size() >= expectLen) {
            section.assign(buf.begin(), buf.begin() + expectLen);
            buf.clear();
            expectLen = -1;
            return true;
        }
        return false;
    }
};

// Parse the PAT section, return the first program's PMT PID (-1 if none).
int parsePat(const std::vector<uint8_t>& s) {
    if (s.size() < 8 || s[0] != 0x00 || !(s[5] & 0x01)) return -1;   // table_id, current_next
    int sectionLen = ((s[1] & 0x0f) << 8) | s[2];
    int end = 3 + sectionLen - 4;  // minus CRC32
    int i = 8;  // skip table_id, len, transport_stream_id(2), ver/cur(1), sec_num, last_sec_num
    while (i + 4 <= end && i + 4 <= (int)s.size()) {
        int programNumber = (s[i] << 8) | s[i + 1];
        int pid = ((s[i + 2] & 0x1f) << 8) | s[i + 3];
        i += 4;
        if (programNumber != 0) return pid;  // network PID has program_number 0
    }
    return -1;
}

// What the PMT says of the program.
struct Program {
    int videoPid = -1;            // the one NanoTsDemux plays: the first
    std::vector<int> audioPids;
    int subPid = -1;
};

// Parse a PMT section. The subtitle PID is that of the stream (stream_type 0x06) with a DVB
// subtitling_descriptor (tag 0x59); without one, that of the first such stream that no descriptor says
// is something else. Returns whether the section was a PMT.
bool parsePmt(const std::vector<uint8_t>& s, Program& prog) {
    if (s.size() < 12 || s[0] != 0x02 || !(s[5] & 0x01)) return false;   // table_id, current_next
    prog = Program();
    int sectionLen = ((s[1] & 0x0f) << 8) | s[2];
    int end = 3 + sectionLen - 4;  // minus CRC32
    if (end > (int)s.size()) end = (int)s.size();
    int programInfoLen = ((s[10] & 0x0f) << 8) | s[11];
    int i = 12 + programInfoLen;

    int unnamed = -1;             // the first private stream that may be subtitles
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
            for (int d = i + 5; d + 2 <= descEnd; d += 2 + s[d + 1]) {
                const int tag = s[d];
                if (tag == 0x59) subtitles = true;
                else if (tag == 0x6a || tag == 0x7a || tag == 0x7b || tag == 0x7c) audio = true;  // AC-3, E-AC-3, DTS, AAC
                else if (tag != 0x0a && tag != 0x52) other = true;   // teletext and others; not a language or a stream number
            }
            if (subtitles) { if (prog.subPid < 0) prog.subPid = pid; }
            else if (!audio && !other && unnamed < 0) unnamed = pid;
        }
        if (audio) prog.audioPids.push_back(pid);
        i = descEnd;
    }
    if (prog.subPid < 0) prog.subPid = unnamed;
    return true;
}

// The first program's streams, from the file's head: read until its PMT names subtitles.
void findProgram(int fd, const std::atomic<bool>* abort, Program& prog) {
    int pmtPid = -1;
    SectionAssembler patAsm, pmtAsm;
    std::vector<uint8_t> section;
    eachPacket(fd, kHeadBudget, abort, [&](const TsPacket& p) {
        if (p.pid == 0) {
            if (patAsm.feed(p.payload, p.len, p.start, section)) {
                const int found = parsePat(section);
                if (found >= 0 && found != pmtPid) { pmtPid = found; pmtAsm = SectionAssembler(); }
            }
        } else if (p.pid == pmtPid && pmtAsm.feed(p.payload, p.len, p.start, section)) {
            parsePmt(section, prog);
        }
        return prog.subPid < 0;
    });
}

// The PTS (90 kHz) of the PES that begins at `pes`; false when it is not one or has none.
bool pesPts(const uint8_t* pes, size_t len, int64_t& pts) {
    if (len < 14 || pes[0] != 0x00 || pes[1] != 0x00 || pes[2] != 0x01) return false;
    if ((pes[6] & 0xc0) != 0x80 || !(pes[7] & 0x80) || pes[8] < 5) return false;
    const uint8_t* p = pes + 9;
    pts = ((int64_t)(p[0] & 0x0e) << 29) | ((int64_t)p[1] << 22) | ((int64_t)(p[2] & 0xfe) << 14) |
          ((int64_t)p[3] << 7) | (int64_t)(p[4] >> 1);
    return true;
}

// a - b for two PTS less than 13 hours apart, whichever side of the counter's wrap each is on.
int64_t ptsDiff(int64_t a, int64_t b) {
    int64_t d = (a - b) & (kPtsWrap - 1);
    return d >= kPtsWrap / 2 ? d - kPtsWrap : d;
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
    mDisplayWidth = 720;
    mDisplayHeight = 576;
    mOpen = false;
}

bool NanoDvbSub::probe(const std::string& path, int& outPid) {
    outPid = -1;
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    Program prog;
    findProgram(fd, nullptr, prog);
    ::close(fd);
    outPid = prog.subPid;
    return outPid >= 0;
}

bool NanoDvbSub::open(const std::string& path, int pid, const std::atomic<bool>* abort, Zero zero) {
    close();
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    Program prog;
    findProgram(fd, abort, prog);
    const int subPid = pid >= 0 ? pid : prog.subPid;
    if (subPid < 0) { ::close(fd); return false; }
    int64_t zeroPts = 0;
    const bool haveZero = findZero(fd, prog, zero, abort, zeroPts);

    // Each PES is decoded as it is complete, so only the timeline stays in memory.
    DvbSubDecoder dec(abort);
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
        if (p.pid != subPid) return true;
        pesAsm.feed(p, whole);
        return !dec.done();
    });
    ::close(fd);
    if (abort && abort->load()) return false;   // cancelled (deselect/teardown)
    pesAsm.finish(whole);

    mDisplayWidth = dec.displayWidth();
    mDisplayHeight = dec.displayHeight();

    // The timeline: a display set shows until the next one, which may be empty (it clears the screen).
    constexpr double kLastDuration = 8.0;
    std::stable_sort(sets.begin(), sets.end(),
                     [](const DvbSubDecoder::DisplaySet& a, const DvbSubDecoder::DisplaySet& b) { return a.pts < b.pts; });
    for (size_t i = 0; i < sets.size(); i++) {
        const double start = sets[i].pts;
        const double end = i + 1 < sets.size() ? sets[i + 1].pts : start + kLastDuration;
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
