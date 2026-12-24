/*
 * Copyright (C) 2026 GammaOS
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

// GammaOS Nano standalone audio engine for the PS3-XMB music player.
//
// A self-contained, GL-free module that decodes an audio file (mp3/flac/m4a/aac/
// ogg/opus/wav) to interleaved int16 PCM on a worker thread, streams it out via
// AAudio (the same output API the GammaEQ preview uses), and taps the PCM into a
// 512-point FFT so the visualizers get the same bass/mid/treble + 256 frequency
// bins the web app reads from its AnalyserNode (index.html mpInitAudio / mpBands).
//
// 1:1 mapping to the web player's audio model:
//   - HTMLAudioElement playback        -> AMediaExtractor + AMediaCodec -> AAudio
//   - AnalyserNode fftSize=512         -> a 512-sample Hann-windowed real FFT
//   - smoothingTimeConstant=0.82       -> per-bin temporal smoothing 0.82
//   - mpBands() bass/mid/treble        -> band splits at 0.10 / 0.45 of 256 bins
//
// Everything is lazy: init() is cheap, open() spins the decoder + opens the stream
// only when the user plays a track, and release() tears it all down on exit. The
// audio callback is lock-free (atomic ring indices, zero-fill on underrun); the
// decoder self-throttles by polling the ring's free space.

#ifndef GAMMAOS_NANO_AUDIO_H
#define GAMMAOS_NANO_AUDIO_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoAudioCore.h"   // the ring, the clock, the callback's gate and the menu sounds' voices

namespace android {

class NanoHls;       // in-process HTTP/HLS fetcher for IPTV audio (open() of an http URL)
class NanoIcyDemux;  // custom streaming demuxer for radio Ogg/FLAC/AAC the extractor can't open

class NanoAudioPlayer {
public:
    struct Meta {
        std::string title;
        std::string artist;
        std::string album;
        std::string codec;       // badge text: MP3 / AAC / PCM / FLAC ...
        std::string genre;       // container tag (may be empty)
        std::string year;        // container tag "date"/"year" (may be empty)
        std::string track;       // raw "cdtracknum" tag, e.g. "3" or "3/12" (may be empty)
        double durationSec = 0.0;
        int sampleRate = 0;
        int channels = 0;
        int bitRate = 0;         // bits/sec, when the track format exposes it
    };

    // 256 frequency bins (0..1) + the three band energies (0..1), matching the web
    // mpBands() shape (bass = mean of bins[0,0.10n), mid = [0.10n,0.45n), treble = rest).
    struct Bands {
        float bass = 0.0f;
        float mid = 0.0f;
        float treble = 0.0f;
        float bins[256] = {0.0f};
    };

    NanoAudioPlayer();
    ~NanoAudioPlayer();

    void init();                               // idempotent, cheap; safe to call repeatedly

    // Start decoding `path`. Reopens the AAudio stream if the format changed. Call play() to
    // start; a player that was playing goes on with the new track. Returns false if the file can't
    // be opened; one that opens but gives no sound sets openFailed() and ended() later.
    // audioTrackIndex: -1 = first audio track (default); >=0 = that exact extractor track
    // (used by the video player to switch between multiple embedded audio tracks).
    // radioStream: the path is an Internet Radio URL - hint NanoHls to stream it continuously
    // with bounded disk (see NanoHls directHint); ignored for local files.
    bool open(const std::string& path, int audioTrackIndex = -1, bool radioStream = false);

    // "Fed" mode: an external producer (NanoTsDemux) decodes and pushes PCM via
    // feedPcm() instead of NanoAudio running its own extractor + decode thread. Sets up
    // only the ring + AAudio + clock at the given format. feedPcm() returns the number of
    // int16 samples written (non-blocking; 0 if the ring is full - the producer paces on
    // that). seekFed() rebases the presentation clock to `sec` and clears the ring (the
    // producer repositions its own source).
    bool openFed(int rate, int channels);
    size_t feedPcm(const int16_t* s, size_t nSamples);
    void seekFed(double sec);
    void endFed() { mEos.store(true); }          // the producer has no more: ended() once the ring is empty
    void moreFed() { mEos.store(false); }        // it has some after all (another track goes on)

    void play();
    void pause();
    void togglePause();
    void stop();                               // pause + seek to 0 (marks "stopped"); a radio station is let go
    void seek(double sec);                      // FF / REW / scrub (async: runs seekSync off-thread)
    void seekSync(double sec);                   // blocking seek core (render-thread-safe callers only)

    bool isPlaying() const;
    bool isPaused() const;
    bool isStopped() const;
    bool ended();                              // EOS decoded AND ring drained (drives auto-advance)
    bool openFailed() const { return mOpenFailed.load(); }   // last open() could not be decoded (UI error)
    void markOpenFailed() { mOpenFailed.store(true); }       // NanoIcyDemux signals a failed radio open
    void setCodecLabel(const std::string& c) {               // NanoIcyDemux sets the codec badge (openFed clears meta)
        std::lock_guard<std::mutex> lk(mMetaMutex); mMeta.codec = c;
    }

    double position() const;                    // elapsed seconds
    double duration() const;                    // track length seconds (from metadata)
    void   setVolume(float v01);                // 0..1, applied in the callback

    // Step 1 A/V start-together (video player only; music never calls these). After open the
    // host sets the preroll mute so the stream plays SILENT and its clock stays frozen at the
    // origin while the ring keeps draining (so the shared .ts/.avi demux worker never wedges on
    // a full audio ring). When the picture has its first frame the host calls armOrigin(pts):
    // it un-mutes and shifts position() into the video's PTS domain so both clocks agree.
    // drain=true (fed .ts shared worker, live edge): discard ring audio while muted so the
    // shared demux worker never wedges on a full ring / the stream stays at the live edge. drain=false
    // (mp4/.mov separate decoder, .avi): HOLD the audio (let the decoder back-pressure) so it begins at
    // content time 0 in lock-step with the picture's first frame instead of being skipped ahead by
    // a long cold start (the bbb desync). drainPreroll(): the .avi worker's way out when the ring is
    // full before there is a picture; it changes nothing once the audio plays.
    void   setPrerollMute(bool m, bool drain = true) { mPrerollMute.store(m); mPrerollDrain.store(drain); }
    void   drainPreroll() { mPrerollDrain.store(true); }
    void   armOrigin(double originPtsSec);      // un-mute + set the shared PTS origin
    bool   clockArmed() const { return mClockArmed.load(); }  // real PCM has flowed (clock is live)

    Meta meta() const;                          // thread-safe copy of the current track's tags
    void getBands(Bands& out);                  // compute the FFT bins/bands for this frame

    void release();                             // stop stream, join decoder, free buffers

    // Metadata + duration only, no playback: used by the library scanner. Cheap-ish
    // (opens an extractor, reads the container/track format, closes). Thread-safe
    // (static, touches no instance state).
    static bool probe(const std::string& path, Meta& out, int wantTrack = -1);

    // --- internal: called by the AAudio data callback (public so the C trampoline
    // in the .cpp can reach it; do not call from app code) ---
    int32_t fillAudio(void* audioData, int32_t numFrames);

private:
    void fillFromRing(int16_t* dst, int32_t numFrames, int channels);   // fillAudio, past the gate
    void decodeThreadFunc(std::string path);   // worker: extractor+codec -> ring
    void stopDecoder();                         // signal + join the decode thread
    void endDecoder();                          // stopDecoder() for good: a stream's read ends at once
    void resetPlayback(double sec);             // nothing stored, position `sec` (decoder joined)
    // Parse the container + select the audio track ONCE (fills outMeta), caching the
    // extractor/format/datasource/fd below so seek() (decode-thread restart) reuses them
    // instead of re-parsing. Must be called with the decode thread stopped.
    bool setupExtractor(const std::string& path, int wantTrack, Meta& outMeta);
    void freeExtractor();                        // tear the cached demuxer down (thread stopped)

    // ---- output ----
    // The callback reads mRing, mClock and mStreamChans; they change only under mGate's Hold or with
    // the stream closed.
    nanoaudio::CallbackGate mGate;
    void* mStream = nullptr;                    // nanoplat::AudioStream* (opaque); null while it is down
    unsigned mStreamSerial = 0;                 // which stream that is, so a late recovery leaves the next one alone
    bool mWantPlay = false;                     // play() was asked for: a stream that opens later starts then
    std::atomic<int> mStreamChans{0};           // the output's channels; its rate is mClock.rate() (0: none yet)
    std::mutex mStreamMutex;                    // guards mStream and the three after it; held to open, close, start, pause
    bool ensureOutput(int rate, int channels);  // stream + ring at this format; plays on when wanted
    bool openStreamLocked(int rate, int channels);
    void closeStreamLocked();
    bool startWantedLocked();                   // true: it runs
    void playOrRecoverLocked();                 // starts it, or has the recovery worker open it again
    void suspendOutput();                       // pause, and go on: without a word to mWantPlay, so a
    void resumeOutput();                        // pause() in between holds

    std::timed_mutex mOpenMx;                    // held by open(), so release() can wait for it
    std::mutex mSeekMx;                          // serialises the async seek worker vs stop()/release()
    // Seek coalescing: rapid scrubbing (hold-right) used to spawn one detached seek() worker PER input,
    // each running a full slow cue-less-MKV seekSync serialized on mSeekMx - a pile-up that desynced A/V
    // and, on teardown, made release() wait behind the whole queue (render-watchdog SIGABRT). Now a SINGLE
    // worker drains to the LATEST requested target, skipping intermediate scrub positions.
    std::mutex mSeekReqMx;                        // guards the request state below (small/fast, never held across a seek)
    double mSeekTarget = 0.0;                     // latest requested seek position (s)
    bool mSeekPending = false;                    // a newer target is waiting for the worker
    bool mSeekWorkerActive = false;              // a coalescing worker is currently draining
    unsigned mSeekGen = 0;                       // a seek asked for before open(), stop() or release() is dropped
    std::thread mSeekThread;                     // that worker; joined by release()
    void seekWorker();
    void cancelSeeks();
    std::atomic<bool> mStarted{false};          // requestStart issued (playing)
    std::atomic<bool> mStopped{false};          // user pressed Stop (vs Pause)
    // Route-change recovery: an AAudio output stream is DISCONNECTED when the output device
    // changes (e.g. a headphone is plugged in). Unlike AudioTrack (which AudioFlinger silently
    // re-routes), an AAudio stream must be reopened by the app or it goes silent. One worker does
    // it, away from the callback and the render thread, and tries again while the new device is not
    // ready; release() joins it. mShutdown ends it and the seek worker.
    std::mutex mRecoverMx;                      // guards the request state below (small/fast)
    bool mRecoverPending = false;
    bool mRecoverActive = false;
    unsigned mRecoverSerial = 0;                // the stream that went away
    std::thread mRecoverThread;
    void requestRecover(unsigned serial);       // any thread, the platform's audio thread too
    void recoverWorker();
    bool reopenStream(unsigned& serial);        // true: nothing left to do
    std::atomic<bool> mShutdown{false};
    std::atomic<bool> mOpenFailed{false};       // the track could not be opened or gave no sound (UI shows an error)

    // ---- PCM ring (SPSC: decoder produces, callback consumes) ----
    nanoaudio::PcmRing mRing;
    std::atomic<float>  mVol{1.0f};

    // ---- decoder thread ----
    std::thread mDecodeThread;
    std::atomic<bool> mDecodeStop{false};       // ask the decoder to exit
    bool mRadioStream = false;                    // open() flagged this as a continuous Internet Radio URL (NanoHls directHint)

    // ---- cached demuxer (parsed once in open(), reused across seek() restarts) ----
    // Stored as void* so the NDK media headers stay out of this header. A seek restarts the
    // decode thread but reuses these, so it never re-parses the container; this is essential
    // for slow sources (large MPEG-TS via the descramble data source) where re-parsing on
    // every A/V resync drift correction starves playback into a death spiral.
    void* mExtractor = nullptr;                  // AMediaExtractor*
    void* mExFormat = nullptr;                   // AMediaFormat* of the selected track
    void* mExTsDs = nullptr;                     // AMediaDataSource* (TS descramble) or null
    void* mExTsUd = nullptr;                     // descramble userdata
    int   mExFd = -1;                            // fd backing the extractor
    NanoHls* mExHls = nullptr;                    // in-process HTTP/HLS fetcher (http URL); freed after the extractor
    std::mutex mHlsMx;                            // guards that pointer: release() ends its reads while open() waits in one
    void stopHls();                               // its reads end at once, for good
    void dropHls();
    NanoIcyDemux* mIcy = nullptr;                 // radio Ogg/FLAC/AAC custom demuxer (fed mode); null otherwise
    void icyFree();                               // stop + join + delete the radio demuxer (idempotent)
    std::string mExPath;                         // path the cached extractor was built for
    int   mExTrack = -1;                         // selected track index
    bool  mExUseAc3 = false;                     // selected track is AC-3 (liba52 path)
    std::atomic<bool> mEos{false};              // decoder hit end-of-stream
    std::atomic<int64_t> mPendingSeekUs{-1};    // seek (us) the next decode consumes at start
    std::string mCurrentPath;                   // path of the open track (for re-seek respawn)

    // ---- position / metadata ----
    nanoaudio::PlayClock mClock;                // the last seek plus the frames the callback has emitted
    std::atomic<double> mOriginPts{0.0};        // Step 1: PTS origin added to position() (0 = music/default)
    std::atomic<bool> mPrerollMute{false};      // Step 1: emit silence + freeze the clock until armOrigin()
    std::atomic<bool> mPrerollDrain{true};      // while muted: true=discard ring (fed/live), false=hold (mp4/mov)
    std::atomic<bool> mClockArmed{false};       // real audio has flowed since the last seek/open;
                                                // before that, underrun silence must NOT advance the
                                                // clock (else it races ahead during a slow re-prime)
    Meta mMeta;
    mutable std::mutex mMetaMutex;

    // ---- FFT tap (callback writes the latest 512 mono samples; UI reads) ----
    float mFftRoll[512] = {0.0f};               // callback-owned rolling mono window
    int   mFftRollPos = 0;                      // callback-owned write cursor into mFftRoll
    float mFftPublish[2][512];                  // double-buffered mono window (callback writes, UI reads)
    std::atomic<int> mFftWhich{0};              // index of the most-recently-written buffer
    float mFftSmooth[256] = {0.0f};             // per-bin temporal smoothing state (UI thread)

    bool mInited = false;
};

// ---- Low-latency retriggerable one-shot SFX (e.g. the PS3 XMB nav cursor) ------------------------
// Fully decoupled from the render thread: trigger() only flips an atomic voice flag (microseconds);
// a persistent AAudio data callback mixes the pre-decoded PCM voices on the audio thread. Handles
// rapid retrigger (holding a nav direction) and overlap, and idle-stops the stream to save power.
// Its threads are detached and never waited for: a player lives as long as the process.
// Volume follows the system STREAM_MUSIC (AAUDIO_USAGE_MEDIA) exactly like the other nano sounds,
// with the per-voice master baked into the PCM so it matches the DSi effects.
class NanoSfxPlayer {
public:
    bool    load(const std::string& wavPath, float master);   // decode once (mono upmixed); cheap, bg-callable
    // Any audio file Android decodes (MP3, AAC, WAV...), at most maxMs of it, faded out over its last
    // 150 ms when cut short. Blocking; call it off the render thread.
    bool    loadMedia(const std::string& path, float master, int maxMs);
    bool    prepare();                                        // open the stream now (blocks until the audio service answers)
    void    trigger();                                        // fire one playback; non-blocking (render-thread safe)
    void    release();                                        // stop and close the stream; the clip stays loaded and a later trigger reopens it
    bool    loaded() const { return mLoaded.load(); }
    int32_t fillCb(void* audioData, int32_t numFrames);       // AAudio data callback (public for the trampoline)
private:
    bool openStreamLocked();            // at the clip's rate
    void closeStreamLocked();
    void startThread(unsigned parkGen);   // trigger()'s: opens and starts the stream
    void recoverStream(unsigned serial);  // reopen on the new device after a route-change disconnect
    void setClip(std::vector<int16_t>& pcm, int rate);   // takes pcm over
    nanoaudio::CallbackGate mGate;      // the callback reads mPcm; it changes only under a Hold
    std::vector<int16_t> mPcm;          // stereo interleaved S16, master gain baked in
    int   mRate = 48000;                // the clip's
    void* mStream = nullptr;            // nanoplat::AudioStream*
    int   mStreamRate = 0;              // what it was opened at
    unsigned mStreamSerial = 0;         // which stream that is, so a late recovery leaves the next one alone
    std::mutex mStreamM;                // guards all of the above
    nanoaudio::SfxVoices mVoices;
    std::atomic<bool> mLoaded{false};
    std::atomic<bool> mRunning{false};  // stream started
    std::atomic<bool> mStarting{false};
    std::atomic<unsigned> mParkGen{0};  // release() makes a start still on its way void
    int   mIdleCb = 0;                  // callback-owned idle counter (-> idle-stop)
};

} // namespace android

#endif // GAMMAOS_NANO_AUDIO_H
