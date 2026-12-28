// NanoAacDec - a thin push-style wrapper over the platform AAC decoder (AMediaCodec
// "audio/mp4a-latm") that decodes ADTS-AAC elementary-stream frames to interleaved
// int16 PCM. It mirrors NanoAc3's interface (accumulate ES bytes, decode whole frames,
// report consumed) so NanoTsDemux can route a live .ts AAC PID through it exactly the
// way it routes AC-3 through liba52: one read pointer, one fed audio ring, no second
// extractor. Unlike AC-3 there is no vendored software decoder - AAC is a platform
// codec - so this drives an async AMediaCodec synchronously (feed each ADTS frame, drain
// whatever PCM is ready). The true output rate/channels are only known after the codec's
// OUTPUT_FORMAT_CHANGED (HE-AAC SBR doubles the ADTS base rate), reported back through
// decode() so the caller can open the fed ring at the correct format. Lazy + self-contained.
#ifndef GAMMAOS_NANO_AAC_DEC_H
#define GAMMAOS_NANO_AAC_DEC_H

#include <cstdint>
#include <vector>

namespace android {

class NanoAacDec {
public:
    NanoAacDec() = default;
    ~NanoAacDec();

    bool ready() const { return mCodec != nullptr; }
    void free();              // stop + delete the codec (full teardown when audio stops)
    void reset();             // flush the codec + forget partial-frame state (on seek/discontinuity)

    // Decode ADTS-AAC from a buffer that may hold zero or more whole frames. Appends
    // interleaved int16 PCM to `out`, sets outRate to the codec's true output rate (0 until the
    // codec has reported it via OUTPUT_FORMAT_CHANGED - the caller must wait for outRate > 0
    // before opening the fed ring), and returns the number of input bytes consumed (whole ADTS
    // frames only; a trailing partial frame is left for the next call). The codec is created
    // lazily from the first valid ADTS header, and anew where the headers name another format: that
    // call returns before the first frame of it, with the sound up to there, and the next one goes on.
    // `channels`: how many `out` is to have, whatever the stream has now or changes to. 0 leaves
    // it to the stream, mono as stereo, and is set to what that is once it is known.
    int decode(const uint8_t* data, int len, std::vector<int16_t>& out, int& outRate, int& channels);

private:
    bool ensureCodec(const uint8_t* adtsHdr);   // create + configure + start from an ADTS header
    // Pull all ready output buffers, waiting `waitUs` for each. True when the codec's last one came.
    bool drain(std::vector<int16_t>& out, int& channels, int64_t waitUs = 0);
    void finish(std::vector<int16_t>& out, int& channels);   // pull what the codec still holds, to its end

    void* mCodec = nullptr;     // AMediaCodec*
    uint8_t mMadeFrom[7] = {};  // the ADTS header it was made from
    int  mRate = 0;             // output sample rate (0 until OUTPUT_FORMAT_CHANGED)
    int  mChannels = 0;         // output channel count (0 until OUTPUT_FORMAT_CHANGED)
    int  mPcmEnc = 2;           // 2 = PCM_16BIT, 4 = PCM_FLOAT (from OUTPUT_FORMAT_CHANGED)
    int64_t mFedFrames = 0;     // monotonic input pts source (1024 samples per AAC frame)
};

} // namespace android

#endif // GAMMAOS_NANO_AAC_DEC_H
