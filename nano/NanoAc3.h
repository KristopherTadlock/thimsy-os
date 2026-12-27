// NanoAc3 - a thin C++ wrapper over the vendored liba52 (a52dec 0.7.4, GPL-2) that
// decodes AC-3 elementary-stream frames to interleaved int16 stereo PCM. The device
// has no hardware or software AC-3 decoder, so NanoAudio routes audio/ac3 tracks here
// instead of AMediaCodec; everything downstream (the PCM ring, AAudio, the FFT tap) is
// unchanged. Lazy + self-contained: a52_init on init(), a52_free on destruction.
#ifndef GAMMAOS_NANO_AC3_H
#define GAMMAOS_NANO_AC3_H

#include <atomic>
#include <cstdint>
#include <vector>

struct a52_state_s;

namespace android {

class NanoAc3 {
public:
    NanoAc3() = default;
    ~NanoAc3();

    bool init();              // allocate the liba52 state (idempotent)
    bool ready() const { return mState != nullptr; }
    void free();              // release the liba52 state (full teardown when audio stops)
    // Forget what was decoded so far (on seek/flush), from the next decode() on: a live stream decodes
    // on a thread of its own, so another thread may ask.
    void reset() { mResetWanted.store(true); }

    // Decode AC-3 from a buffer that may hold zero or more whole frames. Appends
    // interleaved int16 stereo PCM to `out`, sets outRate to the stream sample rate,
    // and returns the number of input bytes consumed (whole frames only; a trailing
    // partial frame is left for the next call). Returns 0 if no full frame is present.
    // A damaged frame gives silence of its length, so the sound stays with the picture (Android's
    // liba52; on Linux FFmpeg conceals what it can).
    int decode(const uint8_t* data, int len, std::vector<int16_t>& out, int& outRate);

private:
    a52_state_s* mState = nullptr;
    int mRate = 48000;
    std::atomic<bool> mResetWanted{false};
    // liba52 only (NanoAc3.cpp):
    std::vector<uint32_t> mFrame;   // the frame being decoded, with zeros after it
    int mFrameBytes = 0;            // how long the last frame in it was
    bool mCrcSeen = false;          // a frame of this stream had a right checksum
    int mBadCrcs = 0;               // frames in a row whose checksum was wrong since
};

} // namespace android

#endif // GAMMAOS_NANO_AC3_H
