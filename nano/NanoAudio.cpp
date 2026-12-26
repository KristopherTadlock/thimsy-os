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

#define LOG_TAG "GammaOSNano"

#include "NanoAudio.h"
#include "NanoAc3.h"   // liba52 AC-3 -> int16 stereo (device has no AC-3 codec)
#include "NanoTsDescramble.h"   // descramble scrambled-flagged .ts so its audio track extracts
#include "NanoHls.h"   // in-process HTTP/HLS fetcher (IPTV audio over http)
#include "NanoLogUrl.h"   // a stream in the log without its login
#include "NanoIcyDemux.h"   // custom streaming demuxer for radio Ogg/FLAC/AAC
#include "NanoPlatform.h"   // the output streams (nanoplat::get().audio; AAudio on the firmware)

#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <log/log.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace android {

// AudioFormat PCM encodings (same int values NdkMediaFormat uses for PCM_ENCODING).
static const int kEncPcm16   = 2;
static const int kEncPcmFloat = 4;
static const int kEncPcm24   = 21;   // packed
static const int kEncPcm32   = 22;

// A decoder's output in one of the encodings above as 16-bit; false for any other.
static bool toPcm16(const uint8_t* p, size_t bytes, int enc, std::vector<int16_t>& out) {
    const int bits = enc == kEncPcm16 ? 16 : enc == kEncPcm24 ? 24 : (enc == kEncPcm32 || enc == kEncPcmFloat) ? 32 : 0;
    if (bits == 0) return false;
    const size_t each = (size_t)bits / 8, n = bytes / each;
    out.resize(n);
    for (size_t i = 0; i < n; i++) out[i] = nanoaudio::pcmFromBytes(p + i * each, bits, enc == kEncPcmFloat);
    return true;
}

// ---------------------------------------------------------------------------
// 512-point real FFT (iterative radix-2 Cooley-Tukey) for the visualizer bands.
// A precomputed twiddle table + bit-reversal; matches the web AnalyserNode
// fftSize=512 -> 256 magnitude bins.
// ---------------------------------------------------------------------------
static const int kFftN = 512;
static const int kFftBins = 256;

static float sTwidCos[kFftN / 2];
static float sTwidSin[kFftN / 2];
static int   sBitRev[kFftN];

static void fftTables() {
    for (int i = 0; i < kFftN / 2; i++) {
        float a = -2.0f * (float)M_PI * (float)i / (float)kFftN;
        sTwidCos[i] = cosf(a);
        sTwidSin[i] = sinf(a);
    }
    int bits = 9; // log2(512)
    for (int i = 0; i < kFftN; i++) {
        int x = i, r = 0;
        for (int b = 0; b < bits; b++) { r = (r << 1) | (x & 1); x >>= 1; }
        sBitRev[i] = r;
    }
}

// Several players may come here at once, each on its own thread.
static void fftInit() {
    static const bool ready = (fftTables(), true);
    (void)ready;
}

// In-place FFT of real input `in` (kFftN samples). Writes magnitudes (not yet
// scaled) into `mag` (kFftBins entries).
static void fftMagnitudes(const float* in, float* mag) {
    float re[kFftN], im[kFftN];
    for (int i = 0; i < kFftN; i++) { int j = sBitRev[i]; re[i] = in[j]; im[i] = 0.0f; }
    for (int len = 2; len <= kFftN; len <<= 1) {
        int half = len >> 1;
        int step = kFftN / len;
        for (int i = 0; i < kFftN; i += len) {
            int k = 0;
            for (int j = 0; j < half; j++) {
                float wc = sTwidCos[k], ws = sTwidSin[k];
                int a = i + j, b = i + j + half;
                float tr = re[b] * wc - im[b] * ws;
                float ti = re[b] * ws + im[b] * wc;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr;        im[a] += ti;
                k += step;
            }
        }
    }
    for (int i = 0; i < kFftBins; i++)
        mag[i] = sqrtf(re[i] * re[i] + im[i] * im[i]) / (float)kFftN;
}

// ---------------------------------------------------------------------------
// extractor helper: open `path`, find the first audio track, read format + tags.
// Returns the AMediaExtractor (track selected) + the track AMediaFormat via out
// params, or nullptr on failure. Caller deletes both + closes fd.
// ---------------------------------------------------------------------------
static const char* codecBadge(const char* mime) {
    if (!mime) return "AUDIO";
    if (!strcmp(mime, "audio/mpeg")) return "MP3";
    if (!strncmp(mime, "audio/mp4a", 10) || !strcmp(mime, "audio/aac")) return "AAC";
    if (!strcmp(mime, "audio/flac")) return "FLAC";
    if (!strcmp(mime, "audio/raw"))  return "PCM";
    if (!strcmp(mime, "audio/vorbis")) return "OGG";
    if (!strcmp(mime, "audio/opus"))   return "OPUS";
    if (!strcmp(mime, "audio/x-ms-wma")) return "WMA";
    if (!strcmp(mime, "audio/ac3"))    return "AC3";
    if (!strcmp(mime, "audio/eac3"))   return "EAC3";
    return "AUDIO";
}

// AC-3 (audio/ac3) is decoded by the vendored liba52, not AMediaCodec (the device has
// no AC-3 decoder). E-AC-3 / DTS are NOT handled by liba52 and remain unsupported.
static bool isAc3Mime(const char* mime) { return mime && !strcmp(mime, "audio/ac3"); }

static bool readMetaFromExtractor(AMediaExtractor* ex, int fd,
                                  NanoAudioPlayer::Meta& meta, int* trackOut,
                                  AMediaFormat** trackFmtOut, int wantTrack = -1) {
    int n = AMediaExtractor_getTrackCount(ex);
    int track = -1;
    AMediaFormat* tf = nullptr;
    const char* mime = nullptr;
    // If a specific audio track is requested and it really is audio, use it exactly.
    if (wantTrack >= 0 && wantTrack < n) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, wantTrack);
        const char* m = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && !strncmp(m, "audio/", 6)) {
            track = wantTrack; tf = f; mime = m;
        } else {
            AMediaFormat_delete(f);
        }
    }
    // Otherwise (or on a bad request) fall back to the first audio track.
    for (int i = 0; track < 0 && i < n; i++) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
        const char* m = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && !strncmp(m, "audio/", 6)) {
            track = i; tf = f; mime = m; break;
        }
        AMediaFormat_delete(f);
    }
    if (track < 0) return false;

    int32_t rate = 0, chans = 0, brate = 0;
    AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
    AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &chans);
    AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_BIT_RATE, &brate);
    int64_t durUs = 0;
    AMediaFormat_getInt64(tf, AMEDIAFORMAT_KEY_DURATION, &durUs);
    meta.sampleRate = rate;
    meta.channels = chans;
    meta.bitRate = brate;
    meta.durationSec = durUs > 0 ? (double)durUs / 1e6 : 0.0;
    meta.codec = codecBadge(mime);

    // Container-level tags (ID3 / Vorbis comment / MP4 atoms). getFileFormat now
    // surfaces these (the libstagefright fix); read the full set for the Information
    // page.
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    if (file) {
        const char* s = nullptr;
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_TITLE, &s) && s) meta.title = s;
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_ARTIST, &s) && s) meta.artist = s;
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_ALBUM, &s) && s) meta.album = s;
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_GENRE, &s) && s) {
            meta.genre = s;
            // ID3v1 genres arrive as "(NN)Refinement" or bare "(NN)". Drop the numeric
            // code prefix when a readable name follows (e.g. "(36)Game" -> "Game").
            if (meta.genre.size() > 2 && meta.genre[0] == '(') {
                size_t cp = meta.genre.find(')');
                if (cp != std::string::npos && cp + 1 < meta.genre.size())
                    meta.genre = meta.genre.substr(cp + 1);
            }
        }
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_YEAR, &s) && s) meta.year = s;
        if (AMediaFormat_getString(file, AMEDIAFORMAT_KEY_CDTRACKNUMBER, &s) && s) meta.track = s;
        AMediaFormat_delete(file);
    }
    (void)fd;
    if (trackOut) *trackOut = track;
    if (trackFmtOut) *trackFmtOut = tf; else AMediaFormat_delete(tf);
    return true;
}

// ---------------------------------------------------------------------------
// NanoAudioPlayer
// ---------------------------------------------------------------------------
NanoAudioPlayer::NanoAudioPlayer() {}
NanoAudioPlayer::~NanoAudioPlayer() { release(); }

void NanoAudioPlayer::init() {
    if (mInited) return;
    fftInit();
    memset(mFftPublish, 0, sizeof(mFftPublish));
    mInited = true;
}

bool NanoAudioPlayer::probe(const std::string& path, Meta& out, int wantTrack) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) { ::close(fd); return false; }
    AMediaExtractor* ex = AMediaExtractor_new();
    // Scrambled-flagged .ts (CA descriptor in the PMT): feed the descramble data source
    // so the audio track (e.g. AC-3) is visible to the extractor. Without this the probe
    // fails on a scrambled .ts and open() bails before the decode thread starts.
    AMediaDataSource* tsDs = nullptr; void* tsUd = nullptr; int tsPmt = -1;
    media_status_t ms;
    if (tsNeedsDescramble(fd, tsPmt)) {
        tsDs = tsMakeDataSource(fd, (off64_t)st.st_size, tsPmt, &tsUd);
        ms = tsDs ? AMediaExtractor_setDataSourceCustom(ex, tsDs) : AMEDIA_ERROR_UNKNOWN;
    } else {
        ms = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    }
    bool ok = false;
    if (ms == AMEDIA_OK) {
        AMediaFormat* tf = nullptr;
        ok = readMetaFromExtractor(ex, fd, out, nullptr, &tf, wantTrack);
        if (tf) AMediaFormat_delete(tf);
    }
    AMediaExtractor_delete(ex);
    tsFreeDataSource(tsDs, tsUd);   // after the extractor that used it
    ::close(fd);
    return ok && out.sampleRate > 0 && out.channels > 0;
}

// The output at this format: the stream, and a ring of about 3 s. The one that is open stays when it
// already has the format. For the thread that fills the ring, or while none does.
bool NanoAudioPlayer::ensureOutput(int rate, int channels) {
    std::lock_guard<std::mutex> lk(mStreamMutex);
    if (!mStream || mClock.rate() != rate || mStreamChans != channels) {
        closeStreamLocked();   // so nothing reads the ring or the clock here
        mRing.clear();
        if (!nanoaudio::formatOk(rate, channels)) {
            ALOGW("NanoAudio: %dHz x%d is not a format to play", rate, channels);
            mClock.setRate(0); mStreamChans = 0;
            return false;
        }
        mClock.setRate(rate); mStreamChans = channels;
        if (!openStreamLocked(rate, channels)) {
            mClock.setRate(0); mStreamChans = 0;
            return false;
        }
        mRing.reserve(nanoaudio::ringSamples(rate, channels));
    }
    playOrRecoverLocked();
    return true;
}

// Build the output stream, paused. Caller holds mStreamMutex and closed the last one.
bool NanoAudioPlayer::openStreamLocked(int rate, int channels) {
    nanoplat::AudioFormat format;
    format.name = "NanoAudio";
    format.rate = rate;
    format.channels = channels;
    const unsigned serial = mStreamSerial + 1;
    // Output-device change (headphone plug/unplug, BT connect) DISCONNECTS the stream; the recovery
    // worker reopens it on the new default device (must not close/reopen in the callback).
    nanoplat::AudioStream* s = nanoplat::get().audio->open(format,
        [this](int16_t* frames, int count) { return fillAudio(frames, count); },
        [this, serial]() { requestRecover(serial); }).release();
    if (!s) return false;
    mStream = s;
    mStreamSerial = serial;
    mStarted = false;
    // clkdbg (symptom-C diagnosis): AAudio may negotiate a rate/channel count different from the
    // request; position() divides the callback frame count by the rate asked for, so a mismatch would
    // skew the A/V clock. Log both to confirm whether requested == device on this device.
    ALOGI("NanoAudio: stream open req=%dHz x%d, device=%dHz x%d", rate, channels,
          s->sampleRate(), s->channelCount());
    return true;
}

void NanoAudioPlayer::closeStreamLocked() {
    if (mStream) {
        delete static_cast<nanoplat::AudioStream*>(mStream);   // stops and closes it
        mStream = nullptr;
    }
    mStarted = false;
}

bool NanoAudioPlayer::startWantedLocked() {
    if (mStarted.load()) return true;
    if (!mStream || !mWantPlay || !static_cast<nanoplat::AudioStream*>(mStream)->start()) return false;
    mStarted = true;
    mStopped = false;
    return true;
}

void NanoAudioPlayer::playOrRecoverLocked() {
    // No rate: nothing has opened the output yet; the decoder does, and playback starts there.
    if (mWantPlay && !startWantedLocked() && mClock.rate() > 0) requestRecover(mStreamSerial);
}

// ---- recovery: the stream went away, or would not start ----
// Audioserver is alive for a route change, so the AAudio calls return promptly (the audioserver-death
// case never reaches here - that error callback does not fire). The decode thread keeps the ring
// filled, so a fresh stream resumes playback on the new device.
void NanoAudioPlayer::requestRecover(unsigned serial) {
    std::lock_guard<std::mutex> lk(mRecoverMx);
    if (mShutdown.load()) return;
    mRecoverSerial = serial;
    mRecoverPending = true;
    if (mRecoverActive) return;
    if (mRecoverThread.joinable()) mRecoverThread.join();   // it is through: its last act was to say so
    mRecoverActive = true;
    mRecoverThread = std::thread(&NanoAudioPlayer::recoverWorker, this);
}

void NanoAudioPlayer::recoverWorker() {
    for (;;) {
        unsigned serial;
        {
            std::lock_guard<std::mutex> lk(mRecoverMx);
            if (!mRecoverPending || mShutdown.load()) { mRecoverActive = false; return; }
            mRecoverPending = false;
            serial = mRecoverSerial;
        }
        // A device that was just plugged in or out can need a moment: 0.1 s to the next try, then longer.
        for (int waitMs = 100; !reopenStream(serial); waitMs = std::min(waitMs * 2, 2000))
            for (int t = 0; t < waitMs && !mShutdown.load(); t += 50) usleep(50000);
    }
}

bool NanoAudioPlayer::reopenStream(unsigned& serial) {
    std::lock_guard<std::mutex> lk(mStreamMutex);
    const int rate = mClock.rate(), channels = mStreamChans;
    if (mShutdown.load() || serial != mStreamSerial || rate <= 0) return true;   // closed or replaced since
    closeStreamLocked();
    const bool opened = openStreamLocked(rate, channels);
    if (opened) {
        serial = mStreamSerial;
        startWantedLocked();
    }
    ALOGI("NanoAudio: stream %s after route change (playing=%d)", opened ? "recovered" : "not back yet",
          (int)mStarted.load());
    return mStarted.load() || !mWantPlay;   // paused: play() asks again
}

void NanoAudioPlayer::stopDecoder() {
    mDecodeStop = true;
    if (mDecodeThread.joinable()) mDecodeThread.join();
    mDecodeStop = false;
}

void NanoAudioPlayer::endDecoder() {
    stopHls();   // the decoder may wait in a read for a station that has gone quiet
    stopDecoder();
}

void NanoAudioPlayer::stopHls() {
    std::lock_guard<std::mutex> lk(mHlsMx);
    if (mExHls) mExHls->requestStop();
}

bool NanoAudioPlayer::streamMissed() {
    std::lock_guard<std::mutex> lk(mHlsMx);
    return mExHls && mExHls->missed();
}

void NanoAudioPlayer::dropHls() {
    NanoHls* hls;
    {
        std::lock_guard<std::mutex> lk(mHlsMx);
        hls = mExHls;
        mExHls = nullptr;
    }
    delete hls;
}

void NanoAudioPlayer::icyFree() {
    if (mIcy) { mIcy->requestStop(); delete mIcy; mIcy = nullptr; }   // dtor joins the worker
}

void NanoAudioPlayer::resetPlayback(double sec) {
    nanoaudio::CallbackGate::Hold hold(mGate);   // the last track's stream may still be running
    mEos = false;
    mRing.clear();
    mClock.reset(sec);
    mClockArmed = false;
}

bool NanoAudioPlayer::open(const std::string& path, int audioTrackIndex, bool radioStream) {
    std::lock_guard<std::timed_mutex> opening(mOpenMx);
    init();
    cancelSeeks();                                 // they were for the last track...
    { std::lock_guard<std::mutex> lk(mSeekMx); }   // ...and one already at work ends first
    mShutdown.store(false);   // re-arm route-change recovery for this playback

    icyFree();                     // drop any prior radio demuxer
    endDecoder();                  // join any previous decode (thread no longer owns the extractor)
    mOpenFailed.store(false);      // clear any prior open error (those threads could still set it)
    mRadioStream = radioStream;    // continuous-stream hint for NanoHls (Internet Radio)

    // Internet Radio: the platform AMediaExtractor cannot open Ogg (Vorbis/FLAC/Opus) or ADTS-AAC
    // over a streaming source (0 tracks). Route those to NanoIcyDemux (custom demux -> AMediaCodec
    // -> fed PCM). MP3 / HLS / unknown fall through to the extractor below (which handles them).
    std::string from = path;       // the station's own address, when `path` is a pointer to it
    if (radioStream) {
        NanoIcyDemux::Codec c = NanoIcyDemux::probe(path, [this] { return mShutdown.load(); }, &from);
        if (mShutdown.load()) return false;   // release() came while the station was asked
        if (c == NanoIcyDemux::kOgg || c == NanoIcyDemux::kAac) {
            freeExtractor();
            resetPlayback(0.0);
            mPendingSeekUs = -1; mStopped = false;
            mCurrentPath = from;
            { std::lock_guard<std::mutex> lk(mMetaMutex); mMeta = Meta{};
              mMeta.codec = (c == NanoIcyDemux::kAac) ? "AAC" : "OGG"; }
            mIcy = new NanoIcyDemux(from, this, c);
            if (mIcy->start()) return true;   // worker calls openFed + play + feedPcm; sets openFailed on error
            delete mIcy; mIcy = nullptr;
            mOpenFailed.store(true);
            return false;
        }
        // c == kUnknown: fall through to the extractor (MP3 etc.)
    }

    // Parse the container + select the track ONCE here (fills the meta) and cache the
    // demuxer; the decode thread and every later seek reuse it without re-parsing.
    Meta m;
    if (!setupExtractor(from, audioTrackIndex, m)) {
        ALOGW("NanoAudio: open failed %s", logUrl(from).c_str());
        mOpenFailed.store(true);
        freeExtractor();
        return false;
    }
    if (mShutdown.load()) { freeExtractor(); return false; }   // release() came meanwhile

    // Reset playback state.
    resetPlayback(0.0);
    mOriginPts.store(0.0); mPrerollMute.store(false);   // Step 1: clean slate (music default; video re-mutes)
    mPendingSeekUs = -1;
    mStopped = false;
    { std::lock_guard<std::mutex> lk(mMetaMutex); mMeta = m; }

    // AC-3 is decoded by liba52 and downmixed to stereo, so the output is 2-channel regardless of
    // the coded channel count (which may be 5.1). The container's rate/channels can be missing, or
    // AAudio can reject them (e.g. mp4a-latm AAC in a .mov reports a rate AAudio will not open). Do
    // NOT fail here - that dropped the audio entirely: the decode thread opens the output with the
    // TRUE values from the decoder (see `output` there), and playback starts then if play() was asked.
    const int outChans = m.codec == "AC3" ? 2 : m.channels;
    if (m.sampleRate <= 0 || outChans <= 0 || !ensureOutput(m.sampleRate, outChans))
        ALOGI("NanoAudio: stream not up at open (container rate/ch %d/%d); deferring to decoder",
              m.sampleRate, outChans);

    mCurrentPath = from;
    mDecodeStop = false;
    mDecodeThread = std::thread(&NanoAudioPlayer::decodeThreadFunc, this, from);
    return true;
}

bool NanoAudioPlayer::openFed(int rate, int channels) {
    init();
    cancelSeeks();
    mShutdown.store(false);   // re-arm route-change recovery for this playback
    endDecoder();                  // no decode thread runs in fed mode, but be safe
    freeExtractor();               // fed mode owns no extractor
    resetPlayback(0.0);
    mOriginPts.store(0.0); mPrerollMute.store(false);   // Step 1: clean slate (video re-mutes after openFed)
    mPendingSeekUs = -1;
    mStopped = false;
    { std::lock_guard<std::mutex> lk(mMetaMutex); mMeta = Meta{}; mMeta.sampleRate = rate; mMeta.channels = channels; }
    if (!ensureOutput(rate, channels)) return false;
    mCurrentPath.clear();
    return true;
}

size_t NanoAudioPlayer::feedPcm(const int16_t* s, size_t n) { return mRing.write(s, n); }

void NanoAudioPlayer::seekFed(double sec) {
    if (sec < 0) sec = 0;
    suspendOutput();               // drops what the output still holds, where it can
    resetPlayback(sec);
    mStopped = false;
    resumeOutput();
}

void NanoAudioPlayer::play() {
    std::lock_guard<std::mutex> lk(mStreamMutex);
    if (mShutdown.load()) return;   // released: nothing is open
    mWantPlay = true;
    playOrRecoverLocked();
}

void NanoAudioPlayer::pause() {
    {
        std::lock_guard<std::mutex> lk(mStreamMutex);
        mWantPlay = false;
    }
    suspendOutput();
}

void NanoAudioPlayer::suspendOutput() {
    std::lock_guard<std::mutex> lk(mStreamMutex);
    if (mStream && mStarted) {
        static_cast<nanoplat::AudioStream*>(mStream)->pause();
        mStarted = false;
    }
}

void NanoAudioPlayer::resumeOutput() {
    std::lock_guard<std::mutex> lk(mStreamMutex);
    playOrRecoverLocked();
}

// Step 1 A/V start-together: un-mute and shift the clock into the video's PTS domain. Called once
// by the host the moment the picture has decoded its first frame, with that frame's PTS. The
// origin is the OFFSET between the video PTS domain and this engine's own 0-based position, so
// position() == videoFirstPts at the arm instant and tracks the video thereafter. For a 0-based
// path with a seek already applied (mp4/mov resume, .ts normalized) the raw position already
// equals the media time, so the offset is ~0; for live (raw MPEG-TS PTS, no seek) it is the raw
// first PTS. Computed while still muted (mClock stands still), so the read is stable. Idempotent.
void NanoAudioPlayer::armOrigin(double videoFirstPtsSec) {
    mOriginPts.store(videoFirstPtsSec - mClock.seconds());
    mPrerollMute.store(false);
}

void NanoAudioPlayer::togglePause() {
    if (mStarted.load()) pause(); else play();
}

void NanoAudioPlayer::stop() {
    pause();
    cancelSeeks();
    {
        std::lock_guard<std::mutex> lk(mSeekMx);
        if (mRadioStream) {        // a station has no start to go back to: let it go (Play opens it again)
            icyFree();
            pause();               // it may have connected, and started, just now
            endDecoder();
            freeExtractor();
            resetPlayback(0.0);
        } else {
            seekSync(0.0);         // sync (not the async seek()) + serialised
        }
    }
    mStopped = true;
}

// Blocking seek core: stop + reposition + restart the decode thread on the cached extractor. The
// full restart (the decode thread re-seeks at its start, line ~788) is the PROVEN path that recovers
// audio output cleanly after a seek - an in-loop AMediaCodec_flush alone did NOT recover FLAC output.
// Repositions to an ABSOLUTE media time, so mClock then IS the media time; clear any leftover
// start-together origin (armOrigin) or position() = mOriginPts + sec desyncs the audio-master clock
// (observed -78s, which froze the picture via the video's audio-master pacing).
void NanoAudioPlayer::seekSync(double sec) {
    if (mRadioStream) return;      // live: there is nowhere else to go
    if (sec < 0) sec = 0;
    suspendOutput();               // drops what the output still holds, where it can
    stopDecoder();                 // join the decoder
    resetPlayback(sec);
    mOriginPts.store(0.0);
    mPendingSeekUs = (int64_t)(sec * 1e6);
    mStopped = false;
    mDecodeStop = false;
    if (mExtractor)
        mDecodeThread = std::thread(&NanoAudioPlayer::decodeThreadFunc, this, mCurrentPath);
    resumeOutput();                // not when pause() or stop() came meanwhile
}

void NanoAudioPlayer::seek(double sec) {
    if (sec < 0) sec = 0;
    // Run the (blocking) seekSync on its own worker so the caller (the render thread) never blocks
    // joining the decode thread - that join can exceed the 8s render watchdog on a slow source (SIGABRT),
    // and made scrubbing wait for each seek. COALESCE: keep at most ONE worker alive; it drains to the
    // LATEST target, skipping intermediate scrub positions. Rapid scrubbing previously spawned a worker
    // per input, each doing a full slow cue-less-MKV seekSync serialized on mSeekMx - the pile-up seen in
    // the exit-after-scrub tombstone (release() waiting behind the whole queue). mSeekMx still serialises
    // the actual seekSync vs stop()/release(); mSeekReqMx is a small lock over the request state only.
    {
        std::lock_guard<std::mutex> rq(mSeekReqMx);
        if (mShutdown.load()) return;           // released: nothing to seek in
        mSeekTarget = sec;
        mSeekPending = true;
        if (mSeekWorkerActive) return;          // an existing worker will pick up this newer target
        if (mSeekThread.joinable()) mSeekThread.join();   // it is through: its last act was to say so
        mSeekWorkerActive = true;
        mSeekThread = std::thread(&NanoAudioPlayer::seekWorker, this);
    }
}

void NanoAudioPlayer::seekWorker() {
    for (;;) {
        double t;
        unsigned gen;
        {
            std::lock_guard<std::mutex> rq(mSeekReqMx);
            if (!mSeekPending || mShutdown.load()) { mSeekWorkerActive = false; return; }
            t = mSeekTarget;
            gen = mSeekGen;
            mSeekPending = false;               // claim the current target (a newer seek() re-sets it)
        }
        std::lock_guard<std::mutex> sk(mSeekMx);   // serialise vs stop()/release()
        {
            std::lock_guard<std::mutex> rq(mSeekReqMx);
            if (gen != mSeekGen) continue;      // another track, a stop or a release came first
        }
        seekSync(t);
    }
}

void NanoAudioPlayer::cancelSeeks() {
    std::lock_guard<std::mutex> rq(mSeekReqMx);
    mSeekGen++;
    mSeekPending = false;
}

bool NanoAudioPlayer::isPlaying() const { return mStarted.load() && !mStopped.load(); }
bool NanoAudioPlayer::isPaused() const { return !mStarted.load() && !mStopped.load(); }
bool NanoAudioPlayer::isStopped() const { return mStopped.load(); }

bool NanoAudioPlayer::ended() {
    return mEos.load() && mRing.readable() < (size_t)std::max(1, mStreamChans.load());   // less than a frame left
}

double NanoAudioPlayer::position() const {
    return mOriginPts.load() + mClock.seconds();   // Step 1: origin-shift into the video PTS domain
}

double NanoAudioPlayer::duration() const {
    std::lock_guard<std::mutex> lk(mMetaMutex);
    return mMeta.durationSec;
}

void NanoAudioPlayer::setVolume(float v01) {
    if (v01 < 0) v01 = 0; if (v01 > 1) v01 = 1;
    mVol = v01;
}

NanoAudioPlayer::Meta NanoAudioPlayer::meta() const {
    std::lock_guard<std::mutex> lk(mMetaMutex);
    return mMeta;
}

void NanoAudioPlayer::release() {
    mShutdown.store(true);   // block any new route-change recovery / queued async seek
    stopHls();               // unblock an open() or a decode thread parked in the HLS readAt
    // An open() on another thread (the home ends while a station connects) gives up at its next look;
    // the wait is bounded, as a server may take its time to answer.
    std::unique_lock<std::timed_mutex> opening(mOpenMx, std::chrono::milliseconds(1500));
    // The seek worker ends at its next look, after at most the one seekSync it is in. It is joined
    // before mSeekMx is taken, as it needs that lock to get there.
    cancelSeeks();
    std::thread seeker;
    {
        std::lock_guard<std::mutex> rq(mSeekReqMx);
        seeker.swap(mSeekThread);
    }
    if (seeker.joinable()) seeker.join();
    std::lock_guard<std::mutex> seekLk(mSeekMx);
    icyFree();                     // stop + join the radio demuxer (its worker calls openFed and feedPcm)
    mShutdown.store(true);         // that openFed may have taken it back
    std::thread recoverer;
    {
        std::lock_guard<std::mutex> lk(mRecoverMx);
        recoverer.swap(mRecoverThread);
    }
    if (recoverer.joinable()) recoverer.join();
    endDecoder();
    freeExtractor();               // decode thread joined: safe to drop the cached demuxer
    std::lock_guard<std::mutex> lk(mStreamMutex);
    mWantPlay = false;
    closeStreamLocked();
    mClock.setRate(0); mStreamChans = 0;
    mRing.release();
}

// ---- AAudio data callback (runs on the audio thread): lock-free ring drain ----
int32_t NanoAudioPlayer::fillAudio(void* audioData, int32_t numFrames) {
    int16_t* dst = static_cast<int16_t*>(audioData);
    const int ch = mStreamChans;
    if (mGate.enter()) {
        fillFromRing(dst, numFrames, ch);
        mGate.leave();
    } else {
        std::fill(dst, dst + (size_t)numFrames * (size_t)ch, (int16_t)0);   // a seek or a new track is being set up
    }
    return nanoplat::Audio::kFillContinue;
}

void NanoAudioPlayer::fillFromRing(int16_t* dst, int32_t numFrames, int ch) {
    if (ch <= 0) return;
    const int32_t want = numFrames * ch;
    int32_t toRead = (int32_t)std::min((size_t)want, mRing.readable());
    toRead -= toRead % ch;   // whole frames only: half a one would swap the sides from then on

    // Step 1 start-together preroll: emit SILENCE and FREEZE the clock until the host arms the
    // origin, but keep DRAINING the ring so the shared .ts/.avi demux worker (video then audio off
    // one read pointer) never wedges on a full audio ring. mClockArmed stays false -> clockArmed()
    // keeps the video on wall-clock pacing until real audio actually starts.
    if (mPrerollMute.load(std::memory_order_relaxed)) {
        for (int32_t i = 0; i < want; i++) dst[i] = 0;
        // drain (fed/live): discard the muted audio so the shared .ts/.avi worker never wedges on a
        // full ring / the stream stays at the live edge. HOLD (mp4/mov separate decoder): leave the
        // ring intact (the decoder back-pressures) so playback begins at content time 0 in lock-step
        // with the picture's first frame, not skipped ahead by a long video cold start (the bbb
        // audio-leads-video desync). Either way do NOT count -> the clock is held at origin until arm.
        if (mPrerollDrain.load(std::memory_order_relaxed))
            mRing.skip((size_t)toRead);
        return;
    }
    mRing.read(dst, (size_t)toRead, mVol.load(std::memory_order_relaxed));
    for (int32_t i = toRead; i < want; i++) dst[i] = 0;   // underrun -> silence
    // Presentation clock. Once real audio has flowed since the last seek/open, silence
    // emitted on a mid-stream underrun is still played time, so advance by the FULL request
    // (counting only real frames would freeze the clock on underrun). But BEFORE the first
    // real frame (the decoder is still priming / a slow container like TS is re-parsing) the
    // stream has not actually started: advancing on that startup silence races the clock
    // seconds ahead of the picture and makes the video A/V resync reseek forever. So hold the
    // clock until real audio appears, then arm it.
    if (toRead > 0) mClockArmed.store(true, std::memory_order_relaxed);
    // Advance the presentation clock ONLY by real content frames played (toRead/ch), never by
    // underrun (toRead < want) OR startup priming silence. Counting the full request on a
    // mid-stream underrun advanced position() through silence that was not real content, so the
    // picture (which paces to this clock) slowly drifted AHEAD of the audio over a long clip.
    // With the picture-holds-for-audio pacing, a brief underrun now holds both together instead
    // of accumulating drift. Before the first real frame toRead is 0, so the clock still does
    // not race on startup silence (mClockArmed gates the video slew the same way).
    const int frames = toRead / ch;
    mClock.add(frames);

    // FFT tap: roll the emitted frames (downmixed to mono) into a 512-sample window
    // and publish a linear copy for getBands() on the UI thread.
    for (int f = 0; f < frames; f++) {
        float s = 0.0f;
        for (int c = 0; c < ch; c++) s += (float)dst[f * ch + c];
        s = (s / (float)ch) / 32768.0f;
        mFftRoll[mFftRollPos] = s;
        if (++mFftRollPos >= kFftN) mFftRollPos = 0;
    }
    if (frames > 0) {
        int w = mFftWhich.load(std::memory_order_relaxed) ^ 1;
        int p = mFftRollPos;
        for (int i = 0; i < kFftN; i++) { mFftPublish[w][i] = mFftRoll[p]; if (++p >= kFftN) p = 0; }
        mFftWhich.store(w, std::memory_order_release);
    }
}

void NanoAudioPlayer::getBands(Bands& out) {
    init();
    int w = mFftWhich.load(std::memory_order_acquire);
    float win[kFftN];
    // Hann window.
    for (int i = 0; i < kFftN; i++) {
        float h = 0.5f * (1.0f - cosf(2.0f * (float)M_PI * (float)i / (float)(kFftN - 1)));
        win[i] = mFftPublish[w][i] * h;
    }
    float mag[kFftBins];
    fftMagnitudes(win, mag);

    // Web AnalyserNode getByteFrequencyData mapping: smoothed magnitude -> dB ->
    // byte (minDb -100, maxDb -30) -> 0..1. Per-bin temporal smoothing 0.82.
    for (int i = 0; i < kFftBins; i++) {
        mFftSmooth[i] = 0.82f * mFftSmooth[i] + 0.18f * mag[i];
        float db = 20.0f * log10f(mFftSmooth[i] + 1e-9f);
        float b = (db + 100.0f) / 70.0f;     // map [-100,-30] dB -> [0,1]
        if (b < 0) b = 0; else if (b > 1) b = 1;
        out.bins[i] = b;
    }
    // mpBands(): bass = mean(bins[0,0.10n)), mid = [0.10n,0.45n), treble = rest.
    int bEnd = (int)(kFftBins * 0.10f);   // 25
    int mEnd = (int)(kFftBins * 0.45f);   // 115
    float sb = 0, sm = 0, st = 0;
    for (int i = 0; i < bEnd; i++) sb += out.bins[i];
    for (int i = bEnd; i < mEnd; i++) sm += out.bins[i];
    for (int i = mEnd; i < kFftBins; i++) st += out.bins[i];
    out.bass = bEnd > 0 ? sb / bEnd : 0;
    out.mid = (mEnd - bEnd) > 0 ? sm / (mEnd - bEnd) : 0;
    out.treble = (kFftBins - mEnd) > 0 ? st / (kFftBins - mEnd) : 0;
}

// Parse the container + select the audio track once, caching the demuxer so seeks (which
// restart the decode thread) never re-parse. Must run with the decode thread stopped.
bool NanoAudioPlayer::setupExtractor(const std::string& path, int wantTrack, Meta& outMeta) {
    freeExtractor();                                  // drop any previous cache
    // Network stream (http/https, incl. HLS .m3u8): point the extractor at the URL; the
    // platform fetches the manifest/segments. No fd, no descramble (IPTV is clear).
    bool isUrl = path.compare(0, 7, "http://") == 0 || path.compare(0, 8, "https://") == 0;
    if (isUrl) {
        // Native AMediaExtractor cannot fetch http(s) (UNSUPPORTED). Fetch in-process via
        // curl/HLS and feed the bytes through a custom data source (mirrors the video path).
        // Internet Radio (mRadioStream) hints continuous streaming + bounded disk in NanoHls.
        NanoHls* hls = new NanoHls(path, mRadioStream, /*sound=*/true);
        if (!hls->start()) { delete hls; return false; }
        { std::lock_guard<std::mutex> lk(mHlsMx); mExHls = hls; }
        if (mShutdown.load()) { dropHls(); return false; }   // release() came just before
        if (mRadioStream) {
            // Pre-buffer before the container probe: a raw-codec icecast stream (Ogg/FLAC/AAC)
            // needs its full setup headers present when AMediaExtractor sniffs + enumerates
            // tracks, otherwise the probe races the first byte and finds 0 tracks. Wait up to
            // ~3s for 256 KB (plenty for any header); abort early on teardown or a dead station.
            for (int i = 0; i < 300 && hls->produced() < 256 * 1024 && !hls->finished(); i++) {
                if (mShutdown.load()) { dropHls(); return false; }
                usleep(10000);
            }
        }
        AMediaExtractor* ex = AMediaExtractor_new();
        media_status_t dst = AMediaExtractor_setDataSourceCustom(ex, hls->dataSource());
        if (dst != AMEDIA_OK) {
            ALOGW("NanoAudio: setDataSourceCustom failed (%d) for %s", (int)dst, logUrl(path).c_str());
            AMediaExtractor_delete(ex); dropHls(); return false;
        }
        int track = -1;
        AMediaFormat* tf = nullptr;
        if (!readMetaFromExtractor(ex, -1, outMeta, &track, &tf, wantTrack)) {
            ALOGW("NanoAudio: no audio track in stream %s (tracks=%zu)",
                  logUrl(path).c_str(), AMediaExtractor_getTrackCount(ex));
            AMediaExtractor_delete(ex); dropHls(); return false;
        }
        AMediaExtractor_selectTrack(ex, track);
        const char* mime = nullptr;
        AMediaFormat_getString(tf, AMEDIAFORMAT_KEY_MIME, &mime);
        mExtractor = ex; mExFormat = tf; mExTsDs = nullptr; mExTsUd = nullptr; mExFd = -1;
        mExTrack = track; mExPath = path; mExUseAc3 = isAc3Mime(mime);
        return true;
    }
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) { ::close(fd); return false; }

    AMediaExtractor* ex = AMediaExtractor_new();
    // Scrambled-flagged .ts (CA descriptor in the PMT): feed the descramble data source so
    // the audio track (e.g. AC-3) is extractable, the same source the video path uses.
    AMediaDataSource* tsDs = nullptr; void* tsUd = nullptr; int tsPmt = -1;
    media_status_t dst;
    if (tsNeedsDescramble(fd, tsPmt)) {
        tsDs = tsMakeDataSource(fd, (off64_t)st.st_size, tsPmt, &tsUd);
        dst = tsDs ? AMediaExtractor_setDataSourceCustom(ex, tsDs) : AMEDIA_ERROR_UNKNOWN;
    } else {
        dst = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    }
    if (dst != AMEDIA_OK) {
        AMediaExtractor_delete(ex); tsFreeDataSource(tsDs, tsUd); ::close(fd); return false;
    }
    int track = -1;
    AMediaFormat* tf = nullptr;
    if (!readMetaFromExtractor(ex, fd, outMeta, &track, &tf, wantTrack)) {
        AMediaExtractor_delete(ex); tsFreeDataSource(tsDs, tsUd); ::close(fd); return false;
    }
    AMediaExtractor_selectTrack(ex, track);
    const char* mime = nullptr;
    AMediaFormat_getString(tf, AMEDIAFORMAT_KEY_MIME, &mime);

    mExtractor = ex; mExFormat = tf; mExTsDs = tsDs; mExTsUd = tsUd; mExFd = fd;
    mExTrack = track; mExPath = path; mExUseAc3 = isAc3Mime(mime);
    return true;
}

void NanoAudioPlayer::freeExtractor() {
    if (mExFormat) { AMediaFormat_delete(static_cast<AMediaFormat*>(mExFormat)); mExFormat = nullptr; }
    if (mExtractor) { AMediaExtractor_delete(static_cast<AMediaExtractor*>(mExtractor)); mExtractor = nullptr; }
    tsFreeDataSource(static_cast<AMediaDataSource*>(mExTsDs), mExTsUd);   // null-safe
    mExTsDs = nullptr; mExTsUd = nullptr;
    dropHls();   // after the extractor (it read through the source)
    if (mExFd >= 0) { ::close(mExFd); mExFd = -1; }
    mExPath.clear(); mExTrack = -1; mExUseAc3 = false;
}

// ---- decoder worker: AMediaExtractor + AMediaCodec -> int16 PCM ring ----
// Uses the cached extractor/format built by setupExtractor() (parsed once in open()).
// A seek restarts this thread, which only seeks the existing extractor - no re-parse.
void NanoAudioPlayer::decodeThreadFunc(std::string /*path*/) {
    AMediaExtractor* ex = static_cast<AMediaExtractor*>(mExtractor);
    AMediaFormat* tf = static_cast<AMediaFormat*>(mExFormat);
    if (!ex || !tf) { mEos = true; return; }

    const char* mime = nullptr;
    AMediaFormat_getString(tf, AMEDIAFORMAT_KEY_MIME, &mime);
    bool useAc3 = mExUseAc3;          // decode AC-3 via liba52, not AMediaCodec
    AMediaCodec* codec = (!useAc3 && mime) ? AMediaCodec_createDecoderByType(mime) : nullptr;
    bool rawPcm = false;
    if (!useAc3 && (!codec || AMediaCodec_configure(codec, tf, nullptr, nullptr, 0) != AMEDIA_OK ||
        AMediaCodec_start(codec) != AMEDIA_OK)) {
        // No decoder. Plain samples (a WAV) are copied straight through; compressed data played that way
        // would be loud noise.
        if (codec) { AMediaCodec_delete(codec); codec = nullptr; }
        if (!mime || strcmp(mime, "audio/raw") != 0) { mEos = true; return; }
        rawPcm = true;
    }

    // Honour a pending seek (from seek()).
    int64_t sk = mPendingSeekUs.exchange(-1);
    if (sk >= 0) {
        AMediaExtractor_seekTo(ex, sk, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
        if (codec) AMediaCodec_flush(codec);
    }

    int32_t pcmEnc = kEncPcm16;
    bool sawInputEos = false;
    std::vector<int16_t> tmp16;

    // What the samples are: the container's word until the decoder gives its own.
    int32_t rate = 0, chans = 0;
    AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
    AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &chans);

    // The output at that format. False when this thread is to end: it was asked to, or no output takes
    // the format; the track then failed and the player goes on to the next.
    auto output = [&]() -> bool {
        if (rate > 0 && mClock.rate() == rate && mStreamChans == chans) return true;
        // What is stored still plays, at the format it has.
        while (!mDecodeStop.load() && mClock.rate() > 0 &&
               mRing.readable() >= (size_t)std::max(1, mStreamChans.load())) usleep(5000);
        ALOGI("NanoAudio: decoder output %dHz x%d; (re)opening stream", rate, chans);
        for (int i = 0; i < 30 && !mDecodeStop.load(); i++) {   // 3 s, for a device that is just changing
            if (ensureOutput(rate, chans)) {
                std::lock_guard<std::mutex> lk(mMetaMutex);
                mMeta.sampleRate = rate; mMeta.channels = chans;
                return true;
            }
            if (!nanoaudio::formatOk(rate, chans)) break;
            usleep(100000);
        }
        if (!mDecodeStop.load()) mOpenFailed.store(true);
        return false;
    };
    // Stores samples, at the pace they are played. False as output()'s.
    auto writeRing = [&](const int16_t* s, size_t n) -> bool {
        if (!output()) return false;
        while (n > 0 && !mDecodeStop.load()) {
            const size_t w = mRing.write(s, n);
            if (w == 0) { usleep(2000); continue; }
            s += w; n -= w;
        }
        return true;
    };

    // The same for a decoder's bytes, in the encoding it gives.
    auto writeDecoded = [&](const uint8_t* p, size_t bytes) -> bool {
        if (pcmEnc == kEncPcm16) return writeRing(reinterpret_cast<const int16_t*>(p), bytes / sizeof(int16_t));
        if (toPcm16(p, bytes, pcmEnc, tmp16)) return writeRing(tmp16.data(), tmp16.size());
        ALOGW("NanoAudio: cannot play samples of encoding %d", pcmEnc);
        mOpenFailed.store(true);
        return false;
    };

    if (useAc3) {
        // AC-3 -> int16 stereo via liba52. Each extractor access unit is one AC-3 frame.
        NanoAc3 ac3; ac3.init();
        const size_t kBuf = 8192;
        std::vector<uint8_t> buf(kBuf);
        std::vector<int16_t> pcm;
        ALOGI("NanoAudio: AC-3 (liba52) path, stream=%dHz/%dch", mClock.rate(), mStreamChans.load());
        chans = 2;   // downmixed
        while (!mDecodeStop.load()) {
            int64_t sk2 = mPendingSeekUs.exchange(-1);
            if (sk2 >= 0) { AMediaExtractor_seekTo(ex, sk2, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC); ac3.reset(); }
            ssize_t got = AMediaExtractor_readSampleData(ex, buf.data(), kBuf);
            if (got <= 0) { mEos = true; break; }
            pcm.clear();
            int frameRate = 0;
            ac3.decode(buf.data(), (int)got, pcm, frameRate);
            if (frameRate > 0) rate = frameRate;   // the container may have none, or the wrong one
            if (!pcm.empty() && !writeRing(pcm.data(), pcm.size())) break;
            AMediaExtractor_advance(ex);
        }
    } else if (rawPcm) {
        // Direct passthrough of extractor PCM samples (WAV; 16-bit unless the container says otherwise).
        AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_PCM_ENCODING, &pcmEnc);
        const size_t kBuf = 65536;   // the platform's WAV reader hands out 32 KB at a time
        std::vector<uint8_t> buf(kBuf);
        while (!mDecodeStop.load()) {
            ssize_t got = AMediaExtractor_readSampleData(ex, buf.data(), kBuf);
            if (got <= 0) { mEos = true; break; }
            if (!writeDecoded(buf.data(), (size_t)got)) break;
            AMediaExtractor_advance(ex);
        }
    } else {
        // Errors in a row. A decoder that has died answers every call with one: the track ends there.
        int errors = 0;
        while (!mDecodeStop.load()) {
            const int errorsBefore = errors;
            if (!sawInputEos) {
                ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 2000);
                if (ib >= 0) {
                    size_t cap = 0;
                    uint8_t* in = AMediaCodec_getInputBuffer(codec, (size_t)ib, &cap);
                    ssize_t ss = in ? AMediaExtractor_readSampleData(ex, in, cap) : -1;
                    media_status_t queued;
                    if (ss < 0) {
                        queued = AMediaCodec_queueInputBuffer(codec, (size_t)ib, 0, 0, 0,
                                                              AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        sawInputEos = true;
                    } else {
                        int64_t pts = AMediaExtractor_getSampleTime(ex);
                        queued = AMediaCodec_queueInputBuffer(codec, (size_t)ib, 0, (size_t)ss,
                                                              pts < 0 ? 0 : (uint64_t)pts, 0);
                        AMediaExtractor_advance(ex);
                    }
                    if (queued != AMEDIA_OK) errors++;
                } else if (ib != AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
                    errors++;
                }
            }
            AMediaCodecBufferInfo info;
            ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
            if (ob >= 0) {
                errors = 0;
                size_t osz = 0;
                uint8_t* out = AMediaCodec_getOutputBuffer(codec, (size_t)ob, &osz);
                const bool ok = !out || info.size <= 0 || writeDecoded(out + info.offset, (size_t)info.size);
                AMediaCodec_releaseOutputBuffer(codec, (size_t)ob, false);
                if (!ok || (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)) break;
            } else if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                errors = 0;
                AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
                if (of) {
                    int32_t enc = 0;
                    if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_PCM_ENCODING, &enc)) pcmEnc = enc;
                    // The codec's output format carries the true rate/channels even when the
                    // container omitted them (e.g. mp4a-latm AAC): the output follows it.
                    int32_t r2 = 0, c2 = 0;
                    AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &r2);
                    AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c2);
                    AMediaFormat_delete(of);
                    if (r2 > 0 && c2 > 0) {
                        rate = r2; chans = c2;
                        if (!output()) break;
                    }
                }
            } else if (ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER && ob != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
                errors++;
            }
            if (errors > 20) {
                ALOGW("NanoAudio: the decoder no longer answers; ending the track");
                break;
            }
            if (errors > errorsBefore) usleep(5000);
        }
    }

    // Drop only the codec; the extractor/format/datasource/fd are cached members reused on
    // the next seek-restart (freed in freeExtractor() once the thread is stopped for good).
    if (codec) { AMediaCodec_stop(codec); AMediaCodec_delete(codec); }
    if (!mDecodeStop.load()) mEos = true;   // natural end
}

// ============================ NanoSfxPlayer (low-latency SFX) ============================

bool NanoSfxPlayer::load(const std::string& wavPath, float master) {
    FILE* f = fopen(wavPath.c_str(), "rb");
    if (!f) { ALOGW("NanoSfx: cannot open %s", wavPath.c_str()); return false; }
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size <= 0) { fclose(f); return false; }
    std::vector<uint8_t> bytes(std::min((size_t)size, nanoaudio::kMaxWavBytes));
    rewind(f);
    bytes.resize(fread(bytes.data(), 1, bytes.size(), f));
    fclose(f);
    // 16/24/32-bit integer PCM and 32-bit IEEE float. ES-DE themes ship a mix of depths (Analogue's
    // scroll/systembrowse are 32-bit).
    nanoaudio::WavClip clip;
    if (!nanoaudio::wavToStereo(bytes.data(), bytes.size(), master, clip)) {
        ALOGW("NanoSfx: cannot play %s", wavPath.c_str());
        return false;
    }
    ALOGI("NanoSfx: loaded %s (%dHz %dch, %zu samp, master %.2f)", wavPath.c_str(), clip.rate, clip.channels,
          clip.pcm.size(), master);
    setClip(clip.pcm, clip.rate);
    return true;
}

// The new clip takes the last one's place, also while that one is heard.
void NanoSfxPlayer::setClip(std::vector<int16_t>& pcm, int rate) {
    {
        std::lock_guard<std::mutex> lk(mStreamM);
        {
            nanoaudio::CallbackGate::Hold hold(mGate);
            mPcm.swap(pcm);
            mVoices.stopAll();
        }
        mRate = rate;
        if (mStream && mStreamRate != rate) closeStreamLocked();   // it would play at the wrong pitch
    }
    mLoaded.store(true);
}

bool NanoSfxPlayer::loadMedia(const std::string& path, float master, int maxMs) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    AMediaExtractor* ex = AMediaExtractor_new();
    bool ok = fstat(fd, &st) == 0 && ex && AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) == AMEDIA_OK;
    AMediaCodec* codec = nullptr;
    int rate = 0, ch = 0;
    for (size_t t = 0; ok && t < AMediaExtractor_getTrackCount(ex) && !codec; t++) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, t);
        const char* mime = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime && !strncmp(mime, "audio/", 6)) {
            AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
            AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
            codec = AMediaCodec_createDecoderByType(mime);
            if (codec && (AMediaCodec_configure(codec, f, nullptr, nullptr, 0) != AMEDIA_OK
                          || AMediaCodec_start(codec) != AMEDIA_OK)) {
                AMediaCodec_delete(codec);
                codec = nullptr;
            }
            if (codec) AMediaExtractor_selectTrack(ex, t);
        }
        AMediaFormat_delete(f);
    }
    std::vector<int16_t> pcm;   // as decoded, interleaved
    std::vector<int16_t> tmp;
    int32_t enc = kEncPcm16;
    bool playable = true;       // the samples are of an encoding toPcm16() knows
    if (codec && nanoaudio::formatOk(rate, ch)) {
        size_t want = (size_t)rate * ch * (size_t)maxMs / 1000;
        bool inEnd = false;
        for (int spins = 0; pcm.size() < want && spins < 20000; spins++) {
            if (!inEnd) {
                const ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 5000);
                if (ib >= 0) {
                    size_t cap = 0;
                    uint8_t* buf = AMediaCodec_getInputBuffer(codec, ib, &cap);
                    const ssize_t n = buf ? AMediaExtractor_readSampleData(ex, buf, cap) : -1;
                    if (n < 0) {
                        AMediaCodec_queueInputBuffer(codec, ib, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        inEnd = true;
                    } else {
                        AMediaCodec_queueInputBuffer(codec, ib, 0, n, AMediaExtractor_getSampleTime(ex), 0);
                        AMediaExtractor_advance(ex);
                    }
                }
            }
            AMediaCodecBufferInfo info;
            const ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000);
            if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
                if (!of) continue;
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_PCM_ENCODING, &enc);
                AMediaFormat_delete(of);
                if (!nanoaudio::formatOk(rate, ch)) break;
                want = (size_t)rate * ch * (size_t)maxMs / 1000;
            } else if (ob >= 0) {
                size_t cap = 0;
                const uint8_t* buf = AMediaCodec_getOutputBuffer(codec, ob, &cap);
                if (buf && info.size > 0) {
                    playable = toPcm16(buf + info.offset, (size_t)info.size, enc, tmp);
                    if (playable) pcm.insert(pcm.end(), tmp.begin(), tmp.end());
                }
                AMediaCodec_releaseOutputBuffer(codec, ob, false);
                if (!playable || (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)) break;
            }
        }
        AMediaCodec_stop(codec);
    }
    if (codec) AMediaCodec_delete(codec);
    if (ex) AMediaExtractor_delete(ex);
    close(fd);
    if (pcm.empty() || !playable || !nanoaudio::formatOk(rate, ch) || ch > 2) {
        ALOGW("NanoSfx: cannot decode %s", path.c_str());
        return false;
    }
    const size_t frames = std::min(pcm.size() / ch, (size_t)rate * (size_t)maxMs / 1000);
    const bool cut = frames < pcm.size() / ch;
    const size_t fade = cut ? std::min(frames, (size_t)rate * 150 / 1000) : 0;
    int g = (int)(master * 32768.0f + 0.5f); if (g < 0) g = 0; else if (g > 32768) g = 32768;
    std::vector<int16_t> out(frames * 2);
    for (size_t i = 0; i < frames; i++) {
        float f = 1.0f;
        if (i + fade >= frames && fade) f = 0.5f * (1.0f + cosf(3.14159265f * (float)(i + fade - frames) / (float)fade));
        for (int c = 0; c < 2; c++) {
            const int v = (int)(((int)pcm[i * ch + (ch == 2 ? c : 0)] * g) >> 15);
            out[i * 2 + c] = (int16_t)lrintf((float)std::clamp(v, -32768, 32767) * f);
        }
    }
    setClip(out, rate);
    ALOGI("NanoSfx: loaded %s (%dHz %dch, %zu frames of it, master %.2f)", path.c_str(), rate, ch, frames, master);
    return true;
}

bool NanoSfxPlayer::prepare() {
    if (!mLoaded.load()) return false;
    std::lock_guard<std::mutex> lk(mStreamM);
    return openStreamLocked();
}

int32_t NanoSfxPlayer::fillCb(void* audioData, int32_t numFrames) {
    int16_t* out = (int16_t*)audioData;
    if (!mGate.enter()) {   // another clip is just being put in
        std::fill(out, out + (size_t)numFrames * 2, (int16_t)0);
        return nanoplat::Audio::kFillContinue;
    }
    const bool any = mVoices.mix(out, numFrames, mPcm.data(), mPcm.size());
    mGate.leave();
    if (any) {
        mIdleCb = 0;
    } else if (++mIdleCb > 150) {   // ~1.5s idle -> stop
        mIdleCb = 0;
        // trigger() turns its voice on and then looks at mRunning, so one of the two sees the other: a
        // press at this very moment keeps the stream going or starts it again.
        mRunning.store(false);
        if (!mVoices.active()) return nanoplat::Audio::kFillStop;
        mRunning.store(true);
    }
    return nanoplat::Audio::kFillContinue;
}

bool NanoSfxPlayer::openStreamLocked() {        // mStreamM held
    if (mStream && mStreamRate == mRate) return true;
    closeStreamLocked();
    nanoplat::AudioFormat format;   // usage MEDIA, as every stream: follow STREAM_MUSIC == the DSi sounds
    format.name = "NanoSfx";
    format.rate = mRate;
    format.channels = 2;
    format.lowLatency = true;
    const unsigned serial = mStreamSerial + 1;
    // Route-change recovery: on a headphone plug/unplug AAudio disconnects the stream and stops
    // delivering callbacks, so without this the SFX went silent until the app restarted. Reopen on
    // the new device, the same way NanoAudioPlayer does for the music stream.
    nanoplat::AudioStream* s = nanoplat::get().audio->open(format,
        [this](int16_t* frames, int count) { return fillCb(frames, count); },
        [this, serial]() { std::thread(&NanoSfxPlayer::recoverStream, this, serial).detach(); }).release();
    if (!s) return false;
    mStream = s;
    mStreamRate = mRate;
    mStreamSerial = serial;
    return true;
}

void NanoSfxPlayer::closeStreamLocked() {       // mStreamM held
    if (mStream) { delete static_cast<nanoplat::AudioStream*>(mStream); mStream = nullptr; }   // stops and closes it
    mRunning.store(false);
}

// Reopen the SFX stream after an AAUDIO_ERROR_DISCONNECTED (output device changed). Runs on a
// detached one-shot thread. The old stream is dead, so close it and build a fresh one on the new
// device; restart it if playback was running so queued voices keep sounding. Nothing to do when
// release() or a new clip closed that stream first: the next trigger opens one.
void NanoSfxPlayer::recoverStream(unsigned serial) {
    std::lock_guard<std::mutex> lk(mStreamM);
    if (!mStream || serial != mStreamSerial) return;
    const bool wasRunning = mRunning.load();
    closeStreamLocked();
    if (!openStreamLocked()) { ALOGW("NanoSfx: stream reopen after route change failed"); return; }
    if (wasRunning && static_cast<nanoplat::AudioStream*>(mStream)->start())
        mRunning.store(true);
    ALOGI("NanoSfx: stream recovered after route change (playing=%d)", (int)mRunning.load());
}

void NanoSfxPlayer::trigger() {
    if (!mLoaded.load()) return;
    mVoices.start();                                     // (lock-free)
    if (!mRunning.load() && !mStarting.exchange(true))   // (re)start the stream off the render thread
        std::thread(&NanoSfxPlayer::startThread, this, mParkGen.load()).detach();
}

void NanoSfxPlayer::startThread(unsigned parkGen) {
    std::lock_guard<std::mutex> lk(mStreamM);
    if (parkGen != mParkGen.load()) return;   // parked since; release() resets mStarting
    // A stream that is only just stopping refuses the start for a moment; one that keeps refusing is
    // dead and is opened anew.
    auto wanted = [&] { return !mRunning.load() && parkGen == mParkGen.load(); };
    for (int attempt = 0; attempt < 2 && wanted(); attempt++) {
        if (!openStreamLocked()) break;
        for (int i = 0; i < 10 && wanted(); i++) {
            if (static_cast<nanoplat::AudioStream*>(mStream)->start()) mRunning.store(true);
            else usleep(5000);
        }
        if (!mRunning.load()) closeStreamLocked();
    }
    if (!mRunning.load()) mVoices.stopAll();   // not all of them at once at the next press
    mStarting.store(false);
}

// Park: the game must find AudioFlinger's mixer in standby before its exclusive stream opens, so
// the home closes this stream (the idle stop alone leaves it open for 1.5 s and the mixer for 3 s
// more). A later trigger reopens it as usual.
void NanoSfxPlayer::release() {
    // A trigger opens the stream on its own thread, so an open started just before this call (the
    // launch sound, most of the time) would otherwise land after the close and leave the mixer
    // awake. From here on it finds another number and gives up.
    mParkGen.fetch_add(1);
    std::lock_guard<std::mutex> lk(mStreamM);
    closeStreamLocked();
    mStarting.store(false);
    mVoices.stopAll();
}

} // namespace android
