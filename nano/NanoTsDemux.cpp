// NanoTsDemux - single-pass in-process MPEG-TS demuxer. See NanoTsDemux.h.
#include "NanoTsDemux.h"

#include "NanoAudio.h"
#include "NanoVideo.h"
#include "NanoHls.h"

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstring>
#include <algorithm>

#include <android/log.h>
#define TLOGI(...) __android_log_print(ANDROID_LOG_INFO,  "GammaOSNano", __VA_ARGS__)
#define TLOGW(...) __android_log_print(ANDROID_LOG_WARN,  "GammaOSNano", __VA_ARGS__)

namespace android {

namespace {
constexpr int kPkt = nanots::kPacket;
constexpr size_t kPcrScan = (size_t)kPkt * 300;   // ~56 KB; the clock comes at least every 0.1 s: 48 KB at most in a recording measured

// cc_data display-order reorder depth. Well above the MPEG-2 decode/display gap (a couple of
// B-frames) so the oldest buffered picture is final before it is decoded; ~0.5s of latency at
// 30fps, imperceptible for captions.
constexpr size_t kCcReorderWindow = 16;

// What is held in memory, whatever the stream says. A 1 GB handheld plays these.
constexpr size_t kMaxVideoPes = 8u << 20;        // one coded picture: MPEG-2 has at most 1.2 MB
constexpr size_t kMaxAudioPes = 128u << 10;      // the format allows 64 KB
constexpr size_t kMaxAudioRest = 1u << 20;       // sound the decoder has not taken: seconds of it
constexpr size_t kMaxVideoQueue = 32u << 20;     // the pictures that wait for the feeder thread
constexpr size_t kMaxAudioQueue = 4u << 20;      // the sound that waits for its thread (live)

int64_t ticksOf(double sec) { return (int64_t)(sec * (double)nanots::kSecond); }
double secondsOf(int64_t ticks) { return (double)ticks / (double)nanots::kSecond; }
}  // namespace

NanoTsDemux::~NanoTsDemux() { close(); }

// Scan a buffer for the TS sync alignment (offset where 0x47 repeats every 188 bytes).
static int findAlign(const uint8_t* buf, size_t n) {
    for (int off = 0; off < kPkt && off + 3 * kPkt < (int)n; off++) {
        if (buf[off] == 0x47 && buf[off + kPkt] == 0x47 && buf[off + 2 * kPkt] == 0x47)
            return off;
    }
    return -1;
}

bool NanoTsDemux::open(const std::string& path) {
    close();
    mPath = path;
    // This one object plays every title: nothing of the last one may stay. close() has joined its threads.
    mCcSeen.store(false);
    mCcProbe = 0;
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) { ::close(fd); return false; }
    mFileSize = st.st_size;
    mFd = fd;   // close() closes it on every way out below

    // The head: the program's tables, the first picture's time, the first clock. A full ATSC channel sends
    // 750 KB in a third of a second, and its PMT may come only every 0.4 s: a second look reads more.
    std::vector<uint8_t> head;
    ssize_t n = 0;
    bool found = false;
    for (size_t packets : {4000, 16000}) {
        head.resize((size_t)kPkt * packets);
        n = pread64(fd, head.data(), head.size(), 0);
        if (n < kPkt * 8) break;
        mAlign = findAlign(head.data(), (size_t)n);
        if (mAlign < 0) break;
        found = parsePsi(head.data(), (size_t)n);
        if (found || n < (ssize_t)head.size()) break;
    }
    if (!found) { close(); return false; }
    extractVideoCsd(head.data(), (size_t)n);   // H.264 SPS/PPS + dims (no-op for MPEG-2)

    // The first two points of the map; measure() reads the others.
    mMap.clear();
    int64_t lastPcr = -1;
    off64_t lastAt = 0;
    for (ssize_t i = mAlign; i + kPkt <= n; i += kPkt) {
        const int64_t pcr = nanots::packetPcr(&head[(size_t)i], mPcrPid);
        if (pcr < 0) continue;
        if (lastPcr < 0) mMap.add(i, pcr);
        lastPcr = pcr; lastAt = i;
    }
    if (lastPcr >= 0) {
        mMap.add(lastAt, lastPcr);
        mMap.finish(mFileSize);
    }
    mDurationSec = secondsOf(mMap.length());

    TLOGI("NanoTsDemux: open %s pmt=%d pcr=%d video=%d audio=%zu dur=%.1fs",
          path.c_str(), mTables.pmtPid(), mPcrPid, mVideoPid, mAudio.size(), mDurationSec);
    for (size_t k = 0; k < mAudio.size(); k++)
        TLOGI("NanoTsDemux:   audio[%zu] pid=%d lang=%s", k, mAudio[k].pid,
              mAudio[k].lang.empty() ? "?" : mAudio[k].lang.c_str());
    return true;
}

// Neither the head alone (the amount of data in a second changes all the time) nor first against last clock
// gives the length (HDHomeRun/ATSC captures have clock jumps: 70 min for a 47 min show), so the clock is
// read at 16 more places of the file.
void NanoTsDemux::measure() {
    if (mFd < 0 || mMap.empty()) return;
    constexpr int kPlaces = 16;
    std::vector<uint8_t> buf;
    for (int i = 1; i <= kPlaces; i++) {
        const off64_t from = (mFileSize - (off64_t)kPcrScan) / kPlaces * i;
        if (from <= mMap.lastByte()) continue;
        off64_t at = 0;
        const int64_t pcr = pcrFrom(from, buf, at);
        if (pcr >= 0) mMap.add(at, pcr);
    }
    mMap.finish(mFileSize);
    mDurationSec = secondsOf(mMap.length());
    TLOGI("NanoTsDemux: measured %.1fs", mDurationSec);
}

// Which streams there are, from the head (file and live HLS; mAlign is known), and the first picture's
// time, which is the player's zero. False when no program is named.
bool NanoTsDemux::parsePsi(const uint8_t* head, size_t n) {
    // The PAT's first program. A recording may hold one program while its PAT still lists the channel's
    // others: the next one is tried then. Twice through the head, as the PMT may come before the PAT.
    for (size_t which = 0;; which++) {
        mTables.start(which);
        for (int pass = 0; pass < 2 && !mTables.known(); pass++) {
            for (size_t i = (size_t)mAlign; i + kPkt <= n && !mTables.known(); i += kPkt) {
                nanots::TsPacket p;
                if (nanots::readPacket(&head[i], p)) mTables.feed(p, /*checked=*/false);
            }
        }
        if (mTables.known()) break;
        if (which + 1 >= mTables.programs() || which >= 63) return false;
    }
    const nanots::TsProgram& prog = mTables.program();
    mPcrPid = prog.pcrPid;
    mVideoPid = prog.video.pid;
    mVideoStreamType = prog.video.pid >= 0 ? prog.video.type : 0;
    mAudio.clear();
    for (const nanots::TsStream& a : prog.audio) {
        AudioTrack t; t.pid = a.pid; t.streamType = a.type; t.lang = a.lang;
        mAudio.push_back(t);
    }
    mTracks = prog.audio;

    int64_t zero = -1;
    for (size_t i = (size_t)mAlign; i + kPkt <= n && zero < 0; i += kPkt) {
        nanots::TsPacket p;
        int64_t pts = 0;
        if (nanots::readPacket(&head[i], p) && p.start && p.pid == mVideoPid &&
            nanots::pesPts(p.payload, (size_t)p.len, pts))
            zero = pts;
    }
    mClock.start(zero);
    return true;
}

// Extract the H.264 SPS/PPS (and frame dimensions) from the head so the fed HW decoder can
// be configured on a live URL where there is no system extractor to probe the track format.
// HLS segments are independently decodable, so SPS+PPS+IDR sit at the segment start, in the
// head. Reassemble the video PID's bytes (TS payloads concatenated; the PES headers stay
// inline but have forbidden_zero=1 so the NAL scan skips them) and pull the first SPS/PPS.
void NanoTsDemux::extractVideoCsd(const uint8_t* head, size_t n) {
    mVidSps.clear(); mVidPps.clear(); mVideoW = mVideoH = 0;
    if (mVideoStreamType != 0x1b) return;   // H.264 only (HEVC csd extraction deferred)
    // Concatenate the video PID's TS payloads from the head.
    std::vector<uint8_t> es; es.reserve(96 * 1024);
    for (size_t i = mAlign; i + kPkt <= n && es.size() < 96 * 1024; i += kPkt) {
        nanots::TsPacket p;
        if (!nanots::readPacket(&head[i], p) || p.pid != mVideoPid) continue;
        es.insert(es.end(), p.payload, p.payload + p.len);
    }
    // Walk Annex-B NAL units; capture the first SPS (type 7) and PPS (type 8).
    static const uint8_t kStart[4] = {0, 0, 0, 1};
    auto findStart = [&](size_t from, size_t& scLen) -> size_t {
        for (size_t k = from; k + 3 <= es.size(); k++) {
            if (es[k] == 0 && es[k + 1] == 0 && es[k + 2] == 1) { scLen = 3; return k; }
            if (k + 4 <= es.size() && es[k] == 0 && es[k + 1] == 0 && es[k + 2] == 0 && es[k + 3] == 1) { scLen = 4; return k; }
        }
        return es.size();
    };
    size_t scLen = 0; size_t s = findStart(0, scLen);
    while (s < es.size()) {
        size_t nalStart = s + scLen;
        size_t scLen2 = 0; size_t next = findStart(nalStart, scLen2);
        if (nalStart < es.size()) {
            int forbidden = es[nalStart] & 0x80;
            int type = es[nalStart] & 0x1f;
            size_t nalLen = next - nalStart;
            if (!forbidden && nalLen > 0) {
                if (type == 7 && mVidSps.empty()) {
                    mVidSps.assign(kStart, kStart + 4);
                    mVidSps.insert(mVidSps.end(), es.begin() + nalStart, es.begin() + next);
                    nanots::spsSize(&es[nalStart], nalLen, mVideoW, mVideoH);
                } else if (type == 8 && mVidPps.empty()) {
                    mVidPps.assign(kStart, kStart + 4);
                    mVidPps.insert(mVidPps.end(), es.begin() + nalStart, es.begin() + next);
                }
            }
        }
        if (!mVidSps.empty() && !mVidPps.empty()) break;
        s = next; scLen = scLen2;
    }
}

bool NanoTsDemux::videoCsd(std::vector<uint8_t>& sps, std::vector<uint8_t>& pps) const {
    sps = mVidSps; pps = mVidPps;
    return !mVidSps.empty();
}

ssize_t NanoTsDemux::readSrc(uint8_t* buf, size_t len, off64_t pos) {
    if (mHls) return mHls->readAt(pos, buf, len);
    if (mFd >= 0) return pread64(mFd, buf, len, pos);
    return -1;
}

// Live HLS open: parse the program from the streaming byte source (NanoHls). See the header.
bool NanoTsDemux::openFromHls(NanoHls* hls) {
    close();
    if (!hls) return false;
    auto fail = [&]() -> bool { hls->requestStop(); delete hls; mHls = nullptr; mLive = false; return false; };
    mLive = true; mPath = "(live)";
    mCcSeen.store(false); mCcProbe = 0;
    mHls = hls;
    // Pre-buffer so the head holds a full PAT/PMT (+ H.264 SPS/PPS at the segment start): up to ~8 s, and
    // up to 25 s for the first byte. All waiting is here, where cancelOpen() and a dead channel end it;
    // readAt() would hold on for as long.
    mCancelOpen.store(false);
    for (int i = 0; i < 2500 && hls->produced() < 256 * 1024 && !hls->finished(); i++) {
        if (mCancelOpen.load()) return fail();
        if (i >= 800 && hls->produced() > 0) break;
        usleep(10000);
    }
    if (hls->produced() == 0) return fail();
    const size_t kHead = (size_t)kPkt * 4000;   // ~752 KB
    std::vector<uint8_t> head(kHead);
    ssize_t n = readSrc(head.data(), kHead, 0);
    if (n < kPkt * 8) return fail();
    mAlign = findAlign(head.data(), (size_t)n);
    if (mAlign < 0) return fail();
    if (!parsePsi(head.data(), (size_t)n)) return fail();
    extractVideoCsd(head.data(), (size_t)n);
    mFileSize = 0; mDurationSec = 0.0; mMap.clear();   // live: no duration, no seek
    TLOGI("NanoTsDemux: openFromHls video=%d(%s %dx%d) audio=%zu sps=%zu pps=%zu",
          mVideoPid, videoMime(), mVideoW, mVideoH, mAudio.size(), mVidSps.size(), mVidPps.size());
    for (size_t k = 0; k < mAudio.size(); k++)
        TLOGI("NanoTsDemux:   audio[%zu] pid=%d type=0x%02x lang=%s", k, mAudio[k].pid,
              mAudio[k].streamType, mAudio[k].lang.empty() ? "?" : mAudio[k].lang.c_str());
    return true;
}

void NanoTsDemux::close() {
    stop();
    if (mFd >= 0) { ::close(mFd); mFd = -1; }
    if (mHls) { mHls->requestStop(); delete mHls; mHls = nullptr; }
    mLive = false;
    mVidSps.clear(); mVidPps.clear(); mVideoW = mVideoH = 0;
    mAudio.clear(); mTracks.clear();
    mTables = nanots::TsTables();
    mMap.clear();
    mVideoPid = mPcrPid = -1;
    mDurationSec = 0.0;
    { std::lock_guard<std::mutex> lk(mCueMx); mCues.clear(); }
}

const char* NanoTsDemux::videoMime() const {
    switch (mVideoStreamType) {
        case 0x1b: return "video/avc";
        case 0x24: return "video/hevc";
        case 0x10: return "video/mp4v-es";
        default:   return "video/mpeg2";    // 0x01/0x02 MPEG-1/2 (the common ATSC case)
    }
}

// The first program clock from byte `from` on, and the byte `at` it stands; -1 when there is none near.
int64_t NanoTsDemux::pcrFrom(off64_t from, std::vector<uint8_t>& buf, off64_t& at) {
    buf.resize(kPcrScan);
    const ssize_t n = readSrc(buf.data(), kPcrScan, from);
    if (n < 4 * kPkt) return -1;
    const int a = findAlign(buf.data(), (size_t)n);
    if (a < 0) return -1;
    for (ssize_t i = a; i + kPkt <= n; i += kPkt) {
        const int64_t pcr = nanots::packetPcr(&buf[(size_t)i], mPcrPid);
        if (pcr >= 0) { at = from + i; return pcr; }
    }
    return -1;
}

// Where to read on for a seek (recorded .ts). The map says between which two of its points the time is and
// what the clock says there; halving that stretch finds it to half a second, across a clock that starts
// again. Where the clock jumps in the stretch, the map's own guess has to do. At most 18 reads of 56 KB.
off64_t NanoTsDemux::seekByte(double targetSec) {
    if (mMap.empty() || targetSec <= 0) return mAlign;
    const nanots::TsMap::Place place = mMap.find(ticksOf(targetSec));
    off64_t best = place.guess;
    if (place.pcr >= 0) {
        off64_t lo = place.lo, hi = place.hi, near = -1;
        int64_t nearest = 5 * nanots::kSecond;     // farther away than this is no find
        std::vector<uint8_t> buf;
        for (int it = 0; it < 18 && hi - lo > 2 * kPkt; it++) {
            const off64_t mid = lo + (hi - lo) / 2;
            off64_t at = 0;
            const int64_t pcr = pcrFrom(mid, buf, at);
            if (pcr < 0 || at >= hi) { hi = mid; continue; }      // none in between: search earlier
            const int64_t off = nanots::ptsDiff(pcr, place.pcr), size = off < 0 ? -off : off;
            if (size < nearest) { nearest = size; near = at; }
            if (size < nanots::kSecond / 2) break;                // close enough
            if (off < 0) lo = at + kPkt; else hi = mid;
        }
        if (near >= 0) best = near;
    }
    if (best > mFileSize - kPkt) best = mFileSize - kPkt;
    best -= (best - mAlign) % kPkt;
    return best < mAlign ? mAlign : best;
}

bool NanoTsDemux::start(NanoVideo* video, NanoAudioPlayer* audio, int audioIndex, double startSec,
                        bool audioPreOpened) {
    if (mFd < 0 && !mHls) return false;
    stop();
    mVideoSink = video;
    mSink = audio;
    mFedRate = audioPreOpened ? kRecordingRate : 0;   // live (false): the demuxer opens the fed ring lazily
    mFedChans = 2;
    // Arm gate: the caller already opened+prerolled the ring (file path) so the host may arm as
    // soon as the first frame lands; live defers until ensureAudioFed() finishes the lazy open.
    mLiveAudioReady.store(audio == nullptr || audioPreOpened);
    mTrack = (audio && audioIndex >= 0 && audioIndex < (int)mTracks.size()) ? audioIndex : -1;
    mAudPid = mTrack >= 0 ? mTracks[(size_t)mTrack].pid : -1;
    mAudType = mTrack >= 0 ? mTracks[(size_t)mTrack].type : 0;
    mVidPid = mVideoPid;
    mFreshTrack = mAudioCut = false;
    mAudioOrigin.store(-1);
    mSound.forget();
    mPendTrack.store(-1);
    mPendSeek.store(-1.0);
    mStop.store(false);
    // Audio-master pacing: the picture follows the audio playback clock so the two stay in
    // lip-sync (both come off one read pointer; the audio plays continuously, the video tracks
    // it). Only when there is an audio sink; otherwise NanoVideo paces to the wall clock.
    if (mVideoSink) {
        // Gate on isPlaying() so scan/seek/pause (audio stopped) falls back to wall-clock pacing
        // instead of freezing the picture against a halted audio clock.
        if (mSink) { NanoAudioPlayer* a = mSink; mVideoSink->setClockFn([a]{ return (a->isPlaying() && a->clockArmed()) ? a->position() : -1.0; }); }
        else mVideoSink->setClockFn(nullptr);
    }
    // Video always drains on the feeder thread (live AND recorded) so the worker never blocks on
    // feedVideo's bounded queue - that block starved the inline audio decode and drained the ring
    // over a long recorded playback (the ~30min false-buffering stall). Audio stays inline on the
    // worker for recorded (the feedPcm ring is the worker's natural 1x back-pressure); live decodes
    // audio on its own thread because the AAC codec is heavy and would otherwise contend.
    mVidFeedGen.store(0);
    if (mVideoSink) mVidFeeder = std::thread(&NanoTsDemux::vidFeederFunc, this);
    if (mLive && mSink) mAudDecoder = std::thread(&NanoTsDemux::audDecoderFunc, this);
    mWorker = std::thread(&NanoTsDemux::workerFunc, this, startSec);
    return true;
}

void NanoTsDemux::stop() {
    // Under the queues' locks: a thread that has just looked and is about to wait would miss the call below.
    {
        std::lock_guard<std::mutex> vid(mLiveVidMx);
        std::lock_guard<std::mutex> aud(mLiveAudMx);
        mStop.store(true);
    }
    if (mVideoSink) mVideoSink->setClockFn(nullptr);   // drop the audio-clock fn before audio is freed
    if (mVideoSink) mVideoSink->flushFed(0.0);   // unblock a feedVideo waiting on a full queue (worker or feeder)
    mLiveVidCv.notify_all();   // wake the live feeder + any worker push blocked on a full video queue
    mLiveAudCv.notify_all();   // wake the live audio decoder + any worker push blocked on a full audio queue
    // Live: the worker may be blocked in NanoHls::readAt at the live frontier; unblock it (returns
    // EOS) before joining, or the join deadlocks. Only when a worker is actually running, so start()'s
    // pre-stop never kills a freshly-adopted source.
    if (mHls && mWorker.joinable()) mHls->requestStop();
    if (mVidFeeder.joinable()) mVidFeeder.join();   // joins before mVideoSink is cleared below
    if (mAudDecoder.joinable()) mAudDecoder.join(); // joins before mSink/mAac/mAc3 are freed below
    if (mWorker.joinable()) mWorker.join();
    { std::lock_guard<std::mutex> lk(mLiveVidMx); mLiveVidQ.clear(); mLiveVidBytes = 0; }
    { std::lock_guard<std::mutex> lk(mLiveAudMx); mLiveAudQ.clear(); mLiveAudBytes = 0; }
    mAudioPes.free();
    mVideoPes.free();
    mAc3Buf.clear(); mAacBuf.clear();
    std::vector<int16_t>().swap(mPcm);
    std::vector<int16_t>().swap(mPcmAtRate);
    mAc3.free();                  // release the liba52 state (no idle audio-decoder footprint when closed)
    mAac.free();                  // release the AAC AMediaCodec (nothing resident when closed)
    mFedRate = 0;
    mLiveAudioReady.store(false);
    mCea608.reset();             // drop caption state + cues (nothing resident when closed)
    mCcReorder.clear();
    { std::lock_guard<std::mutex> lk(mCueMx); mCues.clear(); }
    mSink = nullptr;
    mVideoSink = nullptr;
}

void NanoTsDemux::selectAudio(int audioIndex) {
    if (audioIndex < 0 || audioIndex >= (int)mAudio.size()) return;
    mPendTrack.store(audioIndex);
}

void NanoTsDemux::seek(double targetSec) {
    if (targetSec < 0) targetSec = 0;
    mVidFeedGen.fetch_add(1);   // what the feeder still holds is from before the seek
    if (mVideoSink) mVideoSink->flushFed(targetSec);  // unblock a (possibly paused) feedVideo
    mPendSeek.store(targetSec);
}

// The time of the first sound played since the open or the last seek, on the pictures' scale. The host sets
// the audio clock to it: in a broadcast the first sound and the first picture can be seconds apart. After a
// seek there is none until the worker has moved and sound has come from the new place. The host asks again
// in every frame, and the last place's time would set the clock wrong by as much as was played before.
bool NanoTsDemux::audioOriginSec(double& outSec) const {
    if (mPendSeek.load() >= 0 || mSeeking.load()) return false;   // in this order: see workerFunc
    const int64_t t = mAudioOrigin.load();
    if (t < 0) return false;
    outSec = secondsOf(t);
    return true;
}

void NanoTsDemux::setCea608(bool enable, int ccChannel) {
    mCcChannel.store(ccChannel);
    mCcEnable.store(enable);
    mCcGen.fetch_add(1);   // force the worker to (re)configure + reset the decoder cleanly
}

bool NanoTsDemux::hasCea608(int /*ccChannel*/) { return mCcSeen.load(); }

void NanoTsDemux::copyCea608Cues(std::vector<Cue>& out) {
    std::lock_guard<std::mutex> lk(mCueMx);
    out = mCues;
}

// Open the audio fed ring lazily (live) once the decoder reports a real rate. No-op when the
// caller already opened it (recorded-.ts path: audioPreOpened=true). See NanoTsDemux.h.
void NanoTsDemux::ensureAudioFed(int rate, int channels) {
    if (mFedRate > 0 || !mSink || rate <= 0) return;
    if (channels < 2) channels = 2;
    if (mSink->openFed(rate, channels)) {
        // Start-together: the audio is held, muted, until the picture's first frame arms the shared
        // origin, so both begin at the same place. Discarding it meanwhile (~2s in a slow HW MPEG-2 cold
        // start) began the audio that far ahead of the picture (the .ts lip-sync bug); a channel is not
        // later for it, as the pictures of that time are all still to be shown.
        mSink->setPrerollMute(true);
        mSink->play();
        mFedRate = rate;
        mFedChans = channels;
        mLiveAudioReady.store(true);   // AFTER preroll+play so the host's arm/un-mute always follows
        TLOGI("NanoTsDemux: live audio fed ring opened %dHz x%d", rate, channels);
    }
}

// One PES of the track that plays. `cut`: packets are missing at its end.
void NanoTsDemux::emitAudioPes(bool cut) {
    const std::vector<uint8_t>& pes = mAudioPes.bytes();
    AudInfo info;
    info.type = mAudType;
    info.fresh = mFreshTrack;
    info.broken = mAudioCut;
    mAudioCut = mAudioCut || cut;
    const uint8_t* es = nullptr; size_t esLen = 0;
    if (!nanots::pesPayload(pes.data(), pes.size(), &es, &esLen) || esLen == 0) return;
    int64_t pts = 0;
    info.timed = nanots::pesPts(pes.data(), pes.size(), pts);
    if (info.timed) info.t = mClock.at(nanots::TsClock::kAudio, pts);
    mFreshTrack = false;
    mAudioCut = cut;
    if (mLive) {
        // Hand the audio ES to the audio decoder thread (audDecoderFunc) so the demux worker never
        // decodes inline. Decoding the AAC AMediaCodec on the worker (between video pushes) starved
        // it - the worker spent its time on video, so the codec was fed only a fraction of realtime.
        // Block only if the queue is huge (a genuinely stuck decoder), so the worker keeps reading.
        constexpr size_t kLiveAudQMax = 400;
        std::unique_lock<std::mutex> lk(mLiveAudMx);
        mLiveAudCv.wait(lk, [&]{ return mStop.load() || mLiveAudQ.empty() ||
                                        (mLiveAudQ.size() < kLiveAudQMax && mLiveAudBytes + esLen <= kMaxAudioQueue); });
        if (mStop.load()) return;
        LiveSound s;
        s.es.assign(es, es + esLen);
        s.info = info;
        mLiveAudQ.push_back(std::move(s));
        mLiveAudBytes += esLen;
        mLiveAudCv.notify_one();
    } else {
        decodeAudioES(es, esLen, info);
    }
}

// Whether the first picture can only come from further on in the stream: none is there yet, and the
// decoder has all there were (none before the first key picture).
bool NanoTsDemux::pictureNeedsMore() {
    if (!mVideoSink || mVideoSink->firstFrameReady()) return false;
    std::lock_guard<std::mutex> lk(mLiveVidMx);
    return mLiveVidQ.empty();
}

// Writes sound into the fed ring, waiting while it is full. Returns how much of it went in; a seek, a new
// track and the end cut it short. The ring holds its sound until the first picture, so where that one lies
// behind more sound than it has room for, the oldest goes.
size_t NanoTsDemux::feedSound(const int16_t* pcm, size_t n) {
    if (!mSink || mFedRate <= 0) return n;
    size_t off = 0;
    while (off < n && !mStop.load() && mPendSeek.load() < 0 && mPendTrack.load() < 0) {
        const size_t w = mSink->feedPcm(pcm + off, n - off);
        off += w;
        if (w != 0) continue;
        if (pictureNeedsMore()) mSink->drainPreroll();
        usleep(2000);
    }
    return off;
}

// Writes mPcm into the fed ring, in the ring's format, and returns how many frames went in. In the usual
// case, where it has that format, this is feedSound() alone.
int64_t NanoTsDemux::feedDecoded(int rate, int channels) {
    if (mFedRate > 0) nanoaudio::toChannels(mPcm, 0, channels, mFedChans);
    const bool other = mFedRate > 0 && rate > 0 && rate != mFedRate;
    if (other) mRateChange.convert(mPcm, mFedChans, rate, mFedRate, mPcmAtRate);
    const std::vector<int16_t>& pcm = other ? mPcmAtRate : mPcm;
    return (int64_t)(feedSound(pcm.data(), pcm.size()) / (size_t)mFedChans);
}

// Puts the sound that starts at `t` where the clock will be then. False when it was heard already.
bool NanoTsDemux::placeSound(int64_t t) {
    using Do = nanots::TsSoundLine::Do;
    switch (mSound.next(t, !mAc3Buf.empty())) {
        case Do::Play:
            return true;
        case Do::Skip:
            mAc3Buf.clear();   // its frame would go on in what is left out
            return false;
        case Do::Fill: {
            const int rate = mSound.rate();
            const std::vector<int16_t> quiet(1024 * (size_t)mFedChans, 0);
            for (int64_t left = mSound.silence() * mFedChans; left > 0;) {
                const size_t n = (size_t)std::min<int64_t>(left, (int64_t)quiet.size());
                const size_t fed = feedSound(quiet.data(), n);
                mSound.played((int64_t)(fed / (size_t)mFedChans), rate);
                if (fed < n) break;
                left -= (int64_t)n;
            }
            return true;
        }
        case Do::Move:
            if (mSink) mSink->armOrigin(secondsOf(t));   // the ring ran empty long ago
            mSound.startAt(t);
            return true;
    }
    return true;
}

// Decode one audio ES chunk (AC-3 via liba52, AAC via AMediaCodec) and feed the PCM to the audio
// fed ring. Runs inline on the demux worker for a recorded .ts, or on the dedicated audio decoder
// thread for live - so a slow/contended AAC decode never blocks the worker from reading the stream.
// The decoders and their buffers are that one thread's: a new track comes to it with the sound.
void NanoTsDemux::decodeAudioES(const uint8_t* es, size_t esLen, const AudInfo& info) {
    if (info.fresh) {
        mAc3.reset();
        mAac.free();   // made for the last track's format
    }
    if (info.fresh || info.broken) { mAc3Buf.clear(); mAacBuf.clear(); }
    // The picture starts the title. Sound from before it (a recording starts anywhere, and the sound is
    // sent after its picture) would hold all that follows back by as much.
    const bool first = mAudioOrigin.load() < 0;
    if (first && (!info.timed || info.t < 0)) return;

    mPcm.clear();
    int rate = 0;                                          // known when a frame was decoded
    if (info.type == 0x0f) {                               // AAC (ADTS) -> AMediaCodec
        mSound.forget();                                   // its samples come late: not to be counted here
        if (first) mAudioOrigin.store(info.t);
        mAacBuf.insert(mAacBuf.end(), es, es + esLen);
        int chans = mFedRate > 0 ? mFedChans : 0;          // the ring's; the first sound says how it is opened
        int consumed = mAac.decode(mAacBuf.data(), (int)mAacBuf.size(), mPcm, rate, chans);
        if (consumed > 0) mAacBuf.erase(mAacBuf.begin(), mAacBuf.begin() + consumed);
        if (mAacBuf.size() > kMaxAudioRest) mAacBuf.clear();   // the decoder is stuck
        if (rate > 0) ensureAudioFed(rate, chans);
        feedDecoded(rate, chans);
    } else {                                               // AC-3 -> liba52
        if (first) mSound.startAt(info.t);
        else if (info.timed && !placeSound(info.t)) return;
        mAc3Buf.insert(mAc3Buf.end(), es, es + esLen);
        int consumed = mAc3.decode(mAc3Buf.data(), (int)mAc3Buf.size(), mPcm, rate);
        if (consumed > 0) mAc3Buf.erase(mAc3Buf.begin(), mAc3Buf.begin() + consumed);
        if (mAc3Buf.size() > kMaxAudioRest) mAc3Buf.clear();   // there is no decoder
        if (first && rate > 0) mAudioOrigin.store(info.t);     // before the host can hear of an open ring
        if (rate > 0) ensureAudioFed(rate, 2);
        // Counted as it lies in the ring, where the silence for what is missing goes too.
        const int64_t frames = feedDecoded(rate, 2);
        mSound.played(frames, rate > 0 && mFedRate > 0 ? mFedRate : rate);
    }
}

// Live audio decoder thread: drains coded audio ES off the demux worker and decodes + feeds it,
// so the worker keeps reading + routing while the AAC/AC-3 decode runs at its own pace.
void NanoTsDemux::audDecoderFunc() {
    while (!mStop.load()) {
        LiveSound s;
        {
            std::unique_lock<std::mutex> lk(mLiveAudMx);
            mLiveAudCv.wait(lk, [&]{ return !mLiveAudQ.empty() || mStop.load(); });
            if (mStop.load()) break;
            s = std::move(mLiveAudQ.front());
            mLiveAudQ.pop_front();
            mLiveAudBytes -= s.es.size();
            mLiveAudCv.notify_one();   // wake the demux worker if it was waiting on a full queue
        }
        decodeAudioES(s.es.data(), s.es.size(), s.info);
    }
}

void NanoTsDemux::flushAudioPes() {
    mAudioPes.end(false, [this](bool cut) { emitAudioPes(cut); });
}

// Feed one reassembled video PES to the picture sink (the access unit is one coded
// MPEG-2 picture for broadcast TS) and, when captions are on, scan its user_data.
void NanoTsDemux::emitVideoPes() {
    const std::vector<uint8_t>& pes = mVideoPes.bytes();
    const uint8_t* es = nullptr; size_t esLen = 0;
    if (!nanots::pesPayload(pes.data(), pes.size(), &es, &esLen)) return;
    // Counted from the first picture (a broadcast's clock starts anywhere, e.g. ~19300s), so position()
    // maps onto [0, duration] and the seek bar, the seeks and the captions' times agree.
    int64_t pts = 0;
    int64_t t = nanots::pesPts(pes.data(), pes.size(), pts) ? mClock.at(nanots::TsClock::kVideo, pts)
                                                            : mClock.next(nanots::TsClock::kVideo);
    if (t < 0) t = 0;   // the first pictures come out of order
    const double ptsSec = secondsOf(t);
    // Captions: decode when a CC track is selected; otherwise a BOUNDED presence probe
    // (first ~300 pictures) so a non-captioned stream costs nothing after a couple seconds.
    if (mCcEnable.load()) {
        scanVideoUserData(es, esLen, ptsSec);
    } else if (!mCcSeen.load() && mCcProbe < 300) {
        scanVideoUserData(es, esLen, ptsSec);
        mCcProbe++;
    }
    if (mVideoSink && esLen) {
        // Start feeding the codec at a clean keyframe so a cold HW decoder gets a decodable first
        // access unit (mid-GOP pictures fault it). MPEG-1/2: a sequence header (00 00 01 B3).
        // H.264: an SPS (NAL 7) or IDR (NAL 5) - the codec is configured with the SPS/PPS csd, so
        // an IDR is decodable. HEVC: a VPS/SPS or IRAP NAL.
        if (!mVideoStartedFeed) {
            bool h264 = (mVideoStreamType == 0x1b);
            bool h265 = (mVideoStreamType == 0x24);
            if (h264 || h265) {
                bool ok = false;
                for (size_t i = 0; i + 4 <= esLen; i++) {
                    if (es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1) {
                        if (h264) { int t = es[i + 3] & 0x1f; if (t == 5 || t == 7) { ok = true; break; } }
                        else { int t = (es[i + 3] >> 1) & 0x3f;
                               if ((t >= 16 && t <= 23) || t == 32 || t == 33) { ok = true; break; } }
                    }
                }
                if (!ok) return;            // drop until the first keyframe
            } else {
                bool hasSeq = false; size_t seqAt = 0;
                for (size_t i = 0; i + 4 <= esLen; i++)
                    if (es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1 && es[i + 3] == 0xB3) { hasSeq = true; seqAt = i; break; }
                if (!hasSeq) return;            // drop pre-sequence-header pictures
                // MPEG-2 sequence header: aspect_ratio_information is the high nibble of the byte
                // after horizontal(12)+vertical(12). 2=DAR 4:3, 3=16:9, 4=2.21:1 (1/other = square
                // pixels). SD broadcast is usually 720x480/576 anamorphic; tell the sink its true
                // display shape so the picture is not stretched (the web XMB gets this from the
                // browser). Parse once per feed start (cheap; same value re-applied after a seek).
                if ((mVideoStreamType == 0x01 || mVideoStreamType == 0x02) && seqAt + 8 <= esLen) {
                    int arc = es[seqAt + 7] >> 4;
                    float dar = (arc == 2) ? (4.0f / 3.0f)
                              : (arc == 3) ? (16.0f / 9.0f)
                              : (arc == 4) ? 2.21f : 0.0f;
                    mVideoSink->setDisplayAspect(dar);
                }
            }
            mVideoStartedFeed = true;
        }
        const int64_t outPts = t * 100 / 9;   // us
        // Hand the coded AU to the feeder thread (see vidFeederFunc) for BOTH live and recorded.
        // Block only if the queue is genuinely huge (a stuck decoder), so the demux worker keeps
        // feeding audio through the picture's cold-start decode-ahead instead of stalling on
        // feedVideo back-pressure. For recorded the worker is bounded ~3s ahead by the audio ring
        // (feedPcm) well before this 10s cap, so memory stays small; the cap only matters for live.
        constexpr size_t kLiveVidQMax = 300;   // ~10s of compressed video; drains to ~0 in steady state
        std::unique_lock<std::mutex> lk(mLiveVidMx);
        mLiveVidCv.wait(lk, [&]{ return mStop.load() || mLiveVidQ.empty() ||
                                        (mLiveVidQ.size() < kLiveVidQMax && mLiveVidBytes + esLen <= kMaxVideoQueue); });
        if (mStop.load()) return;
        mLiveVidQ.push_back({ std::vector<uint8_t>(es, es + esLen), outPts, mVidFeedGen.load(), false });
        mLiveVidBytes += esLen;
        mLiveVidCv.notify_one();
    }
}

// Live feeder thread: drains coded video AUs into the picture decoder off the demux worker, so the
// decoder's bounded-input back-pressure never blocks the worker from feeding the audio ring.
void NanoTsDemux::vidFeederFunc() {
    while (!mStop.load()) {
        LiveAu au;
        {
            std::unique_lock<std::mutex> lk(mLiveVidMx);
            mLiveVidCv.wait(lk, [&]{ return !mLiveVidQ.empty() || mStop.load(); });
            if (mStop.load()) break;
            au = std::move(mLiveVidQ.front());
            mLiveVidQ.pop_front();
            mLiveVidBytes -= au.es.size();
            mLiveVidCv.notify_one();   // wake the demux worker if it was waiting on a full queue
        }
        // Drop a pre-seek AU still in flight: the worker bumps mVidFeedGen + clears the queue on a
        // seek and flushes the decoder, so feeding a stale picture here would flash the old position.
        if (au.gen != mVidFeedGen.load()) continue;
        if (au.eos) { if (mVideoSink) mVideoSink->feedVideoEos(); continue; }  // FIFO end-of-stream
        if (mVideoSink) mVideoSink->feedVideo(au.es.data(), au.es.size(), au.ptsUs);  // may block on the decoder
    }
}

void NanoTsDemux::flushVideoPes() {
    mVideoPes.end(false, [this](bool) { emitVideoPes(); });
}

void NanoTsDemux::handlePacket(const uint8_t* raw) {
    nanots::TsPacket p;
    if (!nanots::readPacket(raw, p)) return;
    if (p.pid == mAudPid) {
        // Frames put together across a gap decode to noise, so a missing packet ends the piece there.
        mAudioPes.feed(p, kMaxAudioPes, /*cutAtGap=*/true, [this](bool cut) { emitAudioPes(cut); });
    } else if (p.pid == mVidPid) {
        // The picture's decoder conceals what is missing.
        if (mVideoSink || mCcEnable.load() || (!mCcSeen.load() && mCcProbe < 300))
            mVideoPes.feed(p, kMaxVideoPes, /*cutAtGap=*/false, [this](bool) { emitVideoPes(); });
    } else if (mTables.feed(p, /*checked=*/true)) {
        programChanged();
    }
}

// Plays track `track` from here on, at the PID it has now.
void NanoTsDemux::routeAudio(int track) {
    if (track < 0 || track >= (int)mTracks.size()) return;
    mTrack = track;
    const nanots::TsStream& to = mTracks[(size_t)track];
    if (to.pid == mAudPid && to.type == mAudType) return;
    flushAudioPes();
    mAudioPes.reset();
    mAudPid = to.pid;
    mAudType = to.type;
    mFreshTrack = true;
}

// The stream names other PIDs than before (the next programme, an advertisement put in): the picture and
// the track that play go on there. A picture of another format would need another decoder: it stays away.
void NanoTsDemux::programChanged() {
    const nanots::TsProgram& now = mTables.program();
    nanots::followTracks(mTracks, now);
    if (mTrack >= 0) routeAudio(mTrack);
    if (now.video.pid >= 0 && now.video.pid != mVidPid && now.video.type == mVideoStreamType) {
        flushVideoPes();
        mVideoPes.reset();
        mVidPid = now.video.pid;
        mVideoStartedFeed = false;
    }
    TLOGI("NanoTsDemux: the program changed: video=%d audio=%d of %zu", mVidPid, mAudPid, now.audio.size());
}

void NanoTsDemux::workerFunc(double startSec) {
    if (mSink) mSink->seekFed(startSec);
    off64_t pos = seekByte(startSec);
    mClock.seek(mMap.empty() ? 0 : ticksOf(startSec));
    mAudioPes.reset();
    mVideoPes.reset(); mVideoStartedFeed = false;
    mAc3Buf.clear();
    mAc3.init();        // allocate the liba52 state (without this decode() no-ops -> silent audio)
    mAc3.reset();
    mCea608.reset(); mCcGenApplied = -1; mCcReorder.clear();   // captions decode fresh from this start position

    const size_t kChunk = (size_t)kPkt * 64;     // ~12 KB working set
    std::vector<uint8_t> buf(kChunk);
    int partial = 0;                             // bytes carried from a short read

    while (!mStop.load()) {
        // pending audio-track switch (O(1): flush + re-route, keep streaming).
        const int track = mPendTrack.exchange(-1);
        if (track >= 0 && mTrack >= 0) routeAudio(track);

        // pending seek (reposition the single read pointer + flush BOTH sinks so A/V resume
        // together at the new position). Live has no byte<->time model and no past window, so
        // seeking is a no-op there (the UI disables it; this guard is belt-and-suspenders).
        // mSeeking is set before the request is taken, so audioOriginSec() sees one of the two.
        const bool asked = mPendSeek.load() >= 0;
        if (asked) mSeeking.store(true);
        const double sk = asked ? mPendSeek.exchange(-1.0) : -1.0;
        if (sk >= 0 && !mLive) {
            pos = seekByte(sk);
            mClock.seek(mMap.empty() ? 0 : ticksOf(sk));
            partial = 0;
            // Invalidate any video AUs the feeder still holds from before this seek, and drop the
            // ones already queued, so the feeder never feeds a stale pre-seek picture after flushFed.
            mVidFeedGen.fetch_add(1);
            { std::lock_guard<std::mutex> lk(mLiveVidMx); mLiveVidQ.clear(); mLiveVidBytes = 0; }
            mLiveVidCv.notify_all();
            mAudioOrigin.store(-1);   // from the first sound of the new place
            mSound.forget();
            mAudioCut = false;
            mAudioPes.reset();
            mVideoPes.reset(); mVideoStartedFeed = false;
            mAc3Buf.clear(); mAc3.reset();
            mAacBuf.clear(); mAac.reset();
            mCea608.reset(); mCcReorder.clear(); { std::lock_guard<std::mutex> lk(mCueMx); mCues.clear(); }   // captions re-decode from here
            if (mSink) mSink->seekFed(sk);
            if (mVideoSink) mVideoSink->flushFed(sk);
            TLOGI("NanoTsDemux: seek %.2f -> byte %lld", sk, (long long)pos);
        }
        if (asked) mSeeking.store(false);

        ssize_t got = readSrc(buf.data() + partial, kChunk - partial, pos);
        if (got <= 0) {                          // EOF: park (the picture may repeat or seek back)
            flushAudioPes();
            flushVideoPes();
            if (mCcEnable.load()) ccReorderFlush(0);   // the last pictures' captions
            // Signal EOS THROUGH the feeder queue (not directly) so every queued video AU is fed
            // before end-of-stream - feeding EOS directly would race the feeder still draining the
            // queue and drop the file's last seconds. The inner park (until seek/stop) means this
            // marker is enqueued once per EOF; a seek clears the queue (and any unfed marker).
            if (mVideoSink) {
                std::lock_guard<std::mutex> lk(mLiveVidMx);
                mLiveVidQ.push_back({ std::vector<uint8_t>(), 0, mVidFeedGen.load(), true });
                mLiveVidCv.notify_one();
            }
            while (!mStop.load() && mPendSeek.load() < 0 && mPendTrack.load() < 0) usleep(10000);
            continue;
        }
        pos += got;
        int total = partial + (int)got;
        // align to a sync byte if needed (first chunk after a seek).
        int start = 0;
        if (buf[0] != 0x47) { int a = findAlign(buf.data(), total); start = a < 0 ? total : a; }
        int i = start;
        for (; i + kPkt <= total; i += kPkt) handlePacket(buf.data() + i);
        // carry the trailing partial packet.
        partial = total - i;
        if (partial > 0 && partial < kPkt) memmove(buf.data(), buf.data() + i, partial);
        else partial = 0;
    }
}

// CEA-608 extraction from the MPEG-2 picture user_data (00 00 01 B2 'GA94' 0x03 cc_data).
// Records presence (mCcSeen) for the track UI; when a CC track is selected (mCcEnable) it
// routes the cc_data through NanoCea608 and publishes the cue snapshot under mCueMx. Worker only.
void NanoTsDemux::scanVideoUserData(const uint8_t* es, size_t len, double ptsSec) {
    for (size_t i = 0; i + 9 <= len; i++) {
        if (es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1 && es[i + 3] == 0xB2 &&
            es[i + 4] == 'G' && es[i + 5] == 'A' && es[i + 6] == '9' && es[i + 7] == '4' &&
            es[i + 8] == 0x03) {
            mCcSeen.store(true);
            if (mCcEnable.load()) {
                int gen = mCcGen.load();
                if (gen != mCcGenApplied) {
                    mCea608.setChannel(mCcChannel.load());   // (re)select channel + reset the decoder
                    mCcGenApplied = gen;
                    mCcReorder.clear();                      // drop pre-switch pictures
                    std::lock_guard<std::mutex> lk(mCueMx); mCues.clear();
                }
                // Buffer this picture's cc_data with its PTS; decode in display order below.
                // Copy only the cc_data span (header + cc_count*3 + trailing marker), not the
                // whole picture, so the reorder buffer stays tiny.
                const uint8_t* cc = es + i + 9;
                size_t avail = len - (i + 9);
                if (avail >= 2) {
                    int cnt = cc[0] & 0x1f;
                    size_t need = (size_t)(2 + cnt * 3 + 1);
                    if (cnt > 0 && need <= avail) {
                        mCcReorder.push_back({ ptsSec >= 0.0 ? ptsSec : 0.0,
                                               std::vector<uint8_t>(cc, cc + need) });
                        ccReorderFlush(kCcReorderWindow);
                    }
                }
            }
            return;
        }
    }
}

// Drain the cc_data reorder buffer down to `keep` entries, feeding the oldest-by-PTS pictures
// into the line-21 decoder so captions are processed in DISPLAY order. A window well above the
// MPEG-2 reorder depth guarantees the minimum-PTS entry left is final before it is emitted.
void NanoTsDemux::ccReorderFlush(size_t keep) {
    bool changed = false;
    while (mCcReorder.size() > keep) {
        size_t mi = 0;
        for (size_t k = 1; k < mCcReorder.size(); k++)
            if (mCcReorder[k].pts < mCcReorder[mi].pts) mi = k;
        CcUnit u = std::move(mCcReorder[mi]);
        mCcReorder.erase(mCcReorder.begin() + mi);
        if (mCea608.feedGa94(u.data.data(), u.data.size(), u.pts)) changed = true;
    }
    if (changed) {
        std::vector<NanoCea608::Cue> tmp;
        mCea608.copyCues(tmp);
        std::lock_guard<std::mutex> lk(mCueMx);
        mCues.clear();
        for (const auto& c : tmp) mCues.push_back({c.startSec, c.endSec, c.text});
    }
}

} // namespace android
