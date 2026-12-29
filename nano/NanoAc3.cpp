// NanoAc3 - liba52 (a52dec 0.7.4) wrapper. See NanoAc3.h.
#include "NanoAc3.h"

#include <stdint.h>
#include <string.h>

#include <algorithm>

extern "C" {
#include "a52.h"     // vendored liba52 public API (sample_t = float; no LIBA52_DOUBLE)
}

namespace android {

// AC-3 sync word is 0x0B77. a52_syncinfo() validates the header and returns the full
// frame length (and the sample/bit rate) so we know when a whole frame is buffered.
static const int kA52FrameMax = 3840;   // max AC-3 frame size

// liba52 is not told how long a frame is, and reads as far as the frame's fields send it. So it gets a
// copy with zeros after it, long enough for any frame: the header takes at most 84 bytes and each of
// the 6 blocks 4119 (all channels' coefficients at 16 bits, 511 skipped bytes, the exponents and side
// information). The copy starts 2 bytes in: liba52 reads aligned words from the frame's 7th byte on.
static const int kFrameWords = 6400;
static const int kFrameAt = 2;
static_assert(kFrameWords * 4 >= kFrameAt + 84 + 6 * 4119 + 8, "no room for the longest read");
static_assert(kFrameWords * 4 >= kFrameAt + kA52FrameMax, "no room for the longest frame");

static const int kBlocks = 6;
static const int kBlockFrames = 256;
// a52_samples()'s whole buffer: 6 channels of output, then 6 of what the next block overlaps with.
static const int kA52Samples = 12 * kBlockFrames;
// After so many wrong checksums in a row (half a second) the stream is taken as one without right ones.
static const int kBadCrcsMax = 16;

// A/52 7.10: x^16 + x^15 + x^2 + 1 over all but the sync word, whose last two bytes make it 0.
struct Crc16Table {
    uint16_t v[256];
    constexpr Crc16Table() : v() {
        for (unsigned i = 0; i < 256; i++) {
            unsigned crc = i << 8;
            for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x8005 : crc << 1;
            v[i] = (uint16_t)crc;
        }
    }
};
static constexpr Crc16Table kCrc16;

static uint16_t crc16(const uint8_t* p, int n) {
    unsigned crc = 0;
    for (int i = 0; i < n; i++) crc = ((crc << 8) & 0xffff) ^ kCrc16.v[(crc >> 8) ^ p[i]];
    return (uint16_t)crc;
}

NanoAc3::~NanoAc3() {
    if (mState) { a52_free(mState); mState = nullptr; }
}

bool NanoAc3::init() {
    if (mState) return true;
    mState = a52_init(0);   // mm_accel 0 = generic C paths
    if (!mState) return false;
    mFrame.assign(kFrameWords, 0);
    mFrameBytes = 0;
    mCrcSeen = false;
    mBadCrcs = 0;
    return true;
}

void NanoAc3::free() {
    if (mState) { a52_free(mState); mState = nullptr; }
    std::vector<uint32_t>().swap(mFrame);
}

int NanoAc3::decode(const uint8_t* data, int len, std::vector<int16_t>& out, int& outRate) {
    mGaps.clear();
    if (!mState || !data || len < 7) return 0;
    // A frame carries nothing over to the next but the samples its first block overlaps with.
    const auto dropOverlap = [this] { std::fill_n(a52_samples(mState), kA52Samples, (sample_t)0); };
    if (mResetWanted.exchange(false)) {
        dropOverlap();
        mCrcSeen = false;
        mBadCrcs = 0;
    }
    int consumed = 0;
    int silentTo = 0;   // a damaged frame's silence stands for the bytes up to here
    while (len - consumed >= 7) {
        const uint8_t* buf = data + consumed;
        int flags = 0, rate = 0, bitrate = 0;
        int flen = a52_syncinfo(const_cast<uint8_t*>(buf), &flags, &rate, &bitrate);
        if (flen <= 0 || flen > kA52FrameMax) {
            // Not a frame boundary: advance one byte to resync. (Extractor access
            // units are normally frame-aligned, so this rarely triggers.)
            if (consumed >= silentTo) addGap(out.size(), 1);
            consumed++;
            continue;
        }
        if (len - consumed < flen) break;   // partial trailing frame: wait for more

        // A wrong checksum is damage only in a stream that has right ones: some are written without.
        bool damaged = false;
        if (crc16(buf + 2, flen - 2) == 0) {
            mCrcSeen = true;
            mBadCrcs = 0;
        } else if (mCrcSeen && consumed < silentTo) {
            consumed += 2;   // a sync word by chance, inside the frame that was cut short
            continue;
        } else if (mCrcSeen) {
            damaged = ++mBadCrcs <= kBadCrcsMax;
            mCrcSeen = damaged;
        }

        // The frame's whole time, silent until its blocks are decoded.
        const size_t base = out.size();
        out.resize(base + kBlocks * kBlockFrames * 2, 0);
        if (damaged) {
            dropOverlap();
            silentTo = consumed + flen;
            // No frame after it: bytes are missing, and the next frame starts somewhere inside.
            const bool cutShort = len - consumed >= flen + 2 && (buf[flen] != 0x0b || buf[flen + 1] != 0x77);
            consumed += cutShort ? 2 : flen;
            continue;
        }

        mRate = rate; outRate = rate;
        uint8_t* frame = reinterpret_cast<uint8_t*>(mFrame.data()) + kFrameAt;
        memcpy(frame, buf, (size_t)flen);
        if (flen < mFrameBytes) memset(frame + flen, 0, (size_t)(mFrameBytes - flen));
        mFrameBytes = flen;
        addFrame(flen);
        consumed += flen;

        // Downmix to stereo, normalize level, no bias.
        int outFlags = A52_STEREO | A52_ADJUST_LEVEL;
        sample_t level = 1.0f, bias = 0.0f;
        bool ok = a52_frame(mState, frame, &outFlags, &level, bias) == 0;
        // 6 blocks per frame, each 256 samples per channel. With A52_STEREO the output
        // is L then R (256 each). Interleave to int16.
        int16_t* pcm = out.data() + base;
        for (int blk = 0; ok && blk < kBlocks; blk++) {
            ok = a52_block(mState) == 0;
            if (!ok) break;
            const sample_t* s = a52_samples(mState);   // [0..255]=L, [256..511]=R
            for (int i = 0; i < kBlockFrames; i++) {
                float l = s[i], r = s[kBlockFrames + i];
                if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
                if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
                *pcm++ = (int16_t)(l * 32767.0f);
                *pcm++ = (int16_t)(r * 32767.0f);
            }
        }
        if (!ok) dropOverlap();   // a damaged block: the rest of the frame stays silent
    }
    return consumed;
}

} // namespace android
