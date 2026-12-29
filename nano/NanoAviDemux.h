// NanoAviDemux - plays .avi files for the PS3 XMB video player. Android's NDK
// AMediaExtractor has no AVI support on this device, so AVI files (typically DivX /
// Xvid / MPEG-4 ASP video with MP3 / PCM / AC-3 audio) will not play through the
// normal path. The Allwinner SoC DOES have HW decoders for those codecs
// (OMX.allwinner.video.decoder.{divx,xvid,mpeg4,...}), so the only missing piece is
// the container parse + demux.
//
// This mirrors NanoTsDemux: NanoAviFile reads the container ONCE and enumerates the
// streams, then a single worker here reads the 'movi' chunks and routes the video elementary
// stream to NanoVideo (fed mode -> HW codec) and the audio to a decoder feeding NanoAudio, with
// no second extractor. Pictures and audio each have their own place in the file: a decoder can hold
// several pictures back until it gets more (FFmpeg's threads, B pictures), and in a still scene or a
// slide show the next ones are much further ahead than the seconds of audio that fit into the ring.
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
    // Start a worker that reads the movi samples from startSec on: each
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
    void go(double sec);           // both places: the pictures from the key picture before sec, the audio from sec
    void feedPictures();           // the next ones, as long as the sink has room; never waits
    bool feedSound();              // the next piece of the audio, waiting for the ring; false: there is none left
    std::thread mWorker;
    std::atomic<bool> mStop{false};
    std::atomic<double> mPendSeek{-1.0};
    std::atomic<int> mPendTrack{-1};
    NanoVideo* mVideoSink = nullptr;

    // the pictures (worker side)
    int mPicture = 0;                    // the sample to go on from
    int mLead = 0;                       // Place::lead, those still to come
    bool mHeld = false;                  // Place::held, until that picture was read
    double mFrom = 0.0;                  // the place the pictures started for
    std::vector<uint8_t> mPictureData;   // read and not yet taken by the sink; empty: none
    int64_t mPicturePtsUs = 0;
    bool mPicturesEnded = false;         // the sink was told that there are no more

    // audio decode (worker side)
    void audioOpenDecoder();                                   // MP3 codec / AC-3 state of mTrack
    void audioCloseDecoder();                                  // free codec/state + clear buffers
    void audioDecodeSample(const uint8_t* data, size_t len);   // one movi audio chunk -> PCM -> sink
    void audioFeedStereo(const int16_t* pcm, size_t nSamples, int chIn);  // up-mix mono, then feed
    void feedPcmBlocking(const int16_t* pcm, size_t nSamples); // feed with back-pressure; the pictures go on
    void feedSilence(int64_t frames);                          // the same
    void audioLost(int i);                                     // sample i cannot be read: silence in its place
    void audioBegin(double sec, int from);                     // the audio starts at sec; `from`: see soundStart
    void audioSwitch(int track);
    void audioNewDecoder(int from);                            // in place of an MP3 decoder that died
    double audioFedTo() const;                                 // the place in the film the sink has the audio up to
    android::NanoAudioPlayer* mAudioSink = nullptr;
    android::NanoAc3* mAc3 = nullptr;    // AC-3 path (heap, lazy)
    std::vector<uint8_t> mAc3Buf;        // AC-3 ES accumulator across chunks
    NanoAviSoundGaps mAc3Gaps;           // the silence for what is damaged
    AMediaCodec* mMp3Codec = nullptr;    // MP3 path
    int mDeadDecoders = 0;               // MP3 decoders that died one after the other, without any audio
    int mMp3Ch = 0;                      // MP3 output channels (from OUTPUT_FORMAT_CHANGED, else strf)
    int mTrack = 0;
    int mSound = 0;                      // the sample to go on from
    std::vector<uint8_t> mSoundData;
    bool mAudioEnded = false;            // the sink was told that the sound ended
    double mFedAt = 0.0;                 // where the audio started,
    int64_t mFedSamples = 0;             // and what the sink got since then (both channels, silence too)
    int64_t mSkipFrames = 0;             // decoded frames before the place the audio starts at
    int64_t mSilenceFrames = 0;          // still to feed before its first chunk, which is later
};

#endif // GAMMAOS_NANO_AVI_DEMUX_H
