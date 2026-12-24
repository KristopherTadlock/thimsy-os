// NanoAviDemux - plays .avi files for the PS3 XMB video player. Android's NDK
// AMediaExtractor has no AVI support on this device, so AVI files (typically DivX /
// Xvid / MPEG-4 ASP video with MP3 / PCM / AC-3 audio) will not play through the
// normal path. The Allwinner SoC DOES have HW decoders for those codecs
// (OMX.allwinner.video.decoder.{divx,xvid,mpeg4,...}), so the only missing piece is
// the container parse + demux.
//
// This mirrors NanoTsDemux: NanoAviFile reads the container ONCE and enumerates the
// streams, then a single worker here reads the interleaved 'movi' chunks from one read
// pointer and routes the video elementary stream to NanoVideo (fed mode -> HW codec) and
// the audio to a decoder feeding NanoAudio - so A and V stay in lockstep with no second
// extractor.
#ifndef GAMMAOS_NANO_AVI_DEMUX_H
#define GAMMAOS_NANO_AVI_DEMUX_H

#include "NanoAviFile.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

class NanoVideo;        // global scope (NanoVideo.h is outside any namespace), like NanoTsDemux
struct AMediaCodec;     // NDK MP3 decoder (opaque, C type)
namespace android {
class NanoAudioPlayer;  // fed-mode PCM sink for the audio track (android namespace)
class NanoAc3;          // liba52 AC-3 decoder
}

class NanoAviDemux : public NanoAviFile {
public:
    NanoAviDemux() = default;
    ~NanoAviDemux() { close(); }

    bool open(const std::string& path, const std::atomic<bool>* cancel = nullptr) {
        close();
        return NanoAviFile::open(path, cancel);
    }
    void close() { stop(); NanoAviFile::close(); }

    // ---- playback worker (feeds NanoVideo fed mode + NanoAudio fed mode) ----
    // Start a worker that reads the interleaved movi samples in order from startSec: each
    // coded video frame goes to `video` (NanoVideo fed mode) with its PTS, and each chunk of
    // the chosen audio track (the first one) is decoded (PCM passthrough / MP3 via AMediaCodec
    // / AC-3 via liba52) to int16 stereo and pushed to `audio` (NanoAudio fed mode), which may
    // be null. The audio's clock then is the time in the film. Back-pressured by the sinks'
    // bounded queues. Idempotent stop() joins it.
    bool start(NanoVideo* video, android::NanoAudioPlayer* audio, double startSec);
    void stop();
    void seekWorker(double sec);   // picture and audio go on from sec
    void selectAudio(int track);   // another audio track (0 to audioTrackCount() - 1), from where the audio is

private:
    // worker
    void workerFunc(double startSec);
    std::thread mWorker;
    std::atomic<bool> mStop{false};
    std::atomic<double> mPendSeek{-1.0};
    std::atomic<int> mPendTrack{-1};
    NanoVideo* mVideoSink = nullptr;

    // audio decode (worker side)
    void audioOpenDecoder();                                   // MP3 codec / AC-3 state of mTrack
    void audioCloseDecoder();                                  // free codec/state + clear buffers
    void audioDecodeSample(const uint8_t* data, size_t len);   // one movi audio chunk -> PCM -> sink
    void audioFeedStereo(const int16_t* pcm, size_t nSamples, int chIn);  // up-mix mono, then feed
    void feedPcmBlocking(const int16_t* pcm, size_t nSamples); // feed with back-pressure
    void audioBegin(double sec, int from);                     // the audio starts at sec; `from`: see soundStart
    void audioSilence(double until);                           // up to its first chunk, when that is later
    void audioSwitch(int track, int next);                     // `next`: the sample the worker is at
    android::NanoAudioPlayer* mAudioSink = nullptr;
    android::NanoAc3* mAc3 = nullptr;    // AC-3 path (heap, lazy)
    std::vector<uint8_t> mAc3Buf;        // AC-3 ES accumulator across chunks
    AMediaCodec* mMp3Codec = nullptr;    // MP3 path
    int mMp3Ch = 0;                      // MP3 output channels (from OUTPUT_FORMAT_CHANGED, else strf)
    int mTrack = 0;
    int mAudioFirst = -1;                // its first sample to feed; -1: none
    int mAudioLast = -1;                 // its last one; after it the sink is told that the sound ended
    bool mAudioEnded = false;            // it was told
    double mFedAt = 0.0;                 // where the audio started,
    int64_t mFedSamples = 0;             // and what the sink got since then (both channels, silence too)
    int64_t mSkipFrames = 0;             // decoded frames before the place the audio starts at
    double mSilenceAt = 0.0, mSilenceTo = 0.0;   // still to be filled with silence
};

#endif // GAMMAOS_NANO_AVI_DEMUX_H
