// NanoTsDemux - a single-pass, in-process MPEG-TS demuxer for the .ts video path.
//
// ATSC / HDHomeRun captures carry MULTIPLE elementary streams in one program (one
// MPEG-2 video, several AC-3 audio services, CEA-608 captions inside the video
// user_data) and flag the program scrambled with a CA_descriptor even though the
// payload is clear. Android's system MPEG2TSExtractor exposes only the first audio
// track, discards the in-band captions, and (through our binder-bridged descramble
// data source) re-parses the whole container on every open/seek - slow and heavy.
//
// NanoTsDemux reads the file ONCE with its own buffered fd reader, parses PAT/PMT at the open and
// follows them (every audio PID + the video PID + the PCR PID), and on a single
// worker thread routes, from ONE read pointer: the video PID's PES to NanoVideo (fed
// mode -> HW MPEG-2 codec), the SELECTED audio PID's PES through liba52 (NanoAc3) into
// a NanoAudioPlayer fed ring, and (when enabled) the video user_data to a CEA-608
// caption decoder. Because A and V come off the same read pointer they stay in lockstep
// with no second extractor and no byte-position guesswork; audio-track switching is an
// O(1) PID re-route on the shared clock. It ignores the CA_descriptor and transport
// scrambling bits entirely (the payload is clear), so no descramble shim, no binder,
// and no system MPEG2TSExtractor (whose AC-3 parser crashes on these captures).
//
// How the stream is read (packets, tables, times, gaps, places in the file) is in NanoTsRead.h, which the
// host tests build; here are the threads, the decoders and the two sinks.
//
// Lazy + self-contained: nothing is allocated until open(); stop()/close() join the
// worker and free everything.
#ifndef GAMMAOS_NANO_TS_DEMUX_H
#define GAMMAOS_NANO_TS_DEMUX_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <thread>
#include <vector>

#include "NanoAc3.h"
#include "NanoAacDec.h"
#include "NanoAudioCore.h"
#include "NanoCea608.h"
#include "NanoTsRead.h"

class NanoVideo;   // defined at global scope (NanoVideo.h is outside any namespace)

namespace android {

class NanoAudioPlayer;
class NanoHls;     // in-process HTTP/HLS byte-stream fetcher (live source)

class NanoTsDemux {
public:
    struct AudioTrack {
        int pid = -1;
        int streamType = 0;     // 0x81 ATSC AC-3, 0x0f ISO/IEC 13818-7 AAC-ADTS (others ignored)
        std::string lang;       // ISO-639 (e.g. "eng"), empty if absent
    };
    struct Cue { double startSec = 0, endSec = 0; std::string text; };

    NanoTsDemux() = default;
    ~NanoTsDemux();

    // Parse PAT/PMT (one bounded head read) + a first estimate of the duration from the head's PCR.
    // Fills audioTracks()/videoPid()/duration(). Returns false if the file is not an MPEG-TS with a
    // parseable program.
    bool open(const std::string& path);
    // Read the clock at some places of the file, for the right duration() and for seeks (up to 16 reads
    // of 56 KB). For a file that will be played here, after open() and before start().
    void measure();
    // Live variant: parse PAT/PMT from an HLS byte stream (NanoHls) instead of a file. The
    // HLS segments are MPEG-TS, so the same single-read-pointer demux feeds both the picture
    // and the audio - this is what locks live A/V together (vs the old two-connection path).
    // For H.264 video it also extracts SPS/PPS from the stream head (no system extractor to
    // probe the format on a live URL). Recognizes H.264+AAC and MPEG-2+AC-3. The NanoHls is
    // adopted (this object stops + deletes it in close()). Returns false if the stream is not
    // a parseable muxed MPEG-TS program (so the caller can fall back to the two-connection path).
    bool openFromHls(NanoHls* hls);
    // Any thread: an openFromHls() that waits for a slow or dead channel gives up.
    void cancelOpen() { mCancelOpen.store(true); }
    void close();

    const std::vector<AudioTrack>& audioTracks() const { return mAudio; }
    int videoPid() const { return mVideoPid; }
    const char* videoMime() const;          // codec mime for the video stream type (e.g. "video/mpeg2")
    int videoWidth() const { return mVideoW; }    // from the SPS (H.264) / 0 if unknown (hint only)
    int videoHeight() const { return mVideoH; }
    // H.264/HEVC codec-specific data extracted from the stream head (SPS+PPS, each with a
    // 4-byte annexB start code), for configuring the fed HW decoder on a live URL where there
    // is no system extractor to probe the track format. Empty for MPEG-2 (no csd needed).
    bool videoCsd(std::vector<uint8_t>& sps, std::vector<uint8_t>& pps) const;
    bool live() const { return mLive; }
    double duration() const { return mDurationSec; }
    bool isOpen() const { return mFd >= 0 || mHls != nullptr; }

    // Start the single demux worker: feed `video` (NanoVideo in fed mode) the picture and
    // decode the audio track at `audioIndex` via liba52 into `audio` (NanoAudio in fed
    // mode at the track rate/stereo). Either sink may be null. The worker paces itself on
    // the sinks' bounded queues (blocks when full), so it never reads unboundedly ahead.
    // Idempotent stop() joins it.
    // audioPreOpened: the caller already opened the audio fed ring, at kRecordingRate and in stereo
    // (the recorded-.ts path: a broadcast's format nearly always, and the output starts while the
    // picture's decoder does). false (live) defers it - the demuxer opens the fed ring lazily once the
    // audio decoder reports its true rate/channels (AAC: only after OUTPUT_FORMAT_CHANGED).
    // The ring keeps its format while the title plays. Sound in another one, of this track, the next
    // programme or a track chosen later, is converted to it; the clock goes on and nothing is cut.
    static constexpr int kRecordingRate = 48000;
    bool start(NanoVideo* video, NanoAudioPlayer* audio, int audioIndex, double startSec,
               bool audioPreOpened = true);
    void stop();

    // O(1) audio-track switch: re-route to a different audio PID and flush. The shared
    // read pointer means playback continues at the same position (no re-open).
    void selectAudio(int audioIndex);

    // Live start-together gate: true once the audio fed ring is open + preroll-muted + playing (or
    // immediately when the caller pre-opened it). The host must wait for this before arming the
    // shared origin (armOrigin un-mutes), otherwise on a fast-decoding stream the picture's first
    // frame arms BEFORE the lazy open, and the lazy open's preroll-mute then leaves audio muted
    // with no second arm. Set after preroll so the un-mute always follows it (race-free).
    bool liveAudioReady() const { return mLiveAudioReady.load(); }

    // The audio-clock origin (seconds from the first picture): the first decoded audio PES's time. The host arms
    // the audio clock to THIS, not the video's first frame PTS - on a broadcast capture the first
    // audio PES and first video frame can carry PTS that differ by seconds, so anchoring the audio
    // clock to the video origin leaves the audio content offset by that gap (the 2s lip-sync bug).
    // Re-derived after each seek; false from seek() on until sound of the new place was decoded.
    bool audioOriginSec(double& outSec) const;

    // Seek near targetSec (the place is found by the PCR), repositioning the single
    // read pointer and flushing BOTH sinks so video + audio resume together (in sync) at
    // the new position.
    void seek(double targetSec);
    bool sought() const { return mVidFeedGen.load() != 0; }   // since start()

    // CEA-608 captions: enable extraction from the video PES user_data and decode the
    // given line-21 channel (0=CC1..3=CC4). Disabled by default (zero cost when off).
    // Cues accumulate; copyCues() returns a snapshot for the renderer.
    void setCea608(bool enable, int ccChannel);
    void copyCea608Cues(std::vector<Cue>& out);
    // Whether the stream actually carries CEA-608 on the named channel (probe result).
    bool hasCea608(int ccChannel);

private:
    // ---- demux internals ----
    struct AudInfo {                // what comes with a piece of audio ES
        int type = 0;               // 0x81 AC-3, 0x0f AAC
        bool timed = false;
        int64_t t = 0;              // mClock's time, when timed
        bool fresh = false;         // the first of another track
        bool broken = false;        // packets are missing before it
    };
    void workerFunc(double startSec);
    void handlePacket(const uint8_t* raw); // route one 188-byte packet
    void routeAudio(int track);
    void programChanged();                 // the PMT names other PIDs than before
    void flushAudioPes();                  // decode whatever audio PES is pending
    void emitAudioPes(bool cut);           // mAudioPes is complete
    void decodeAudioES(const uint8_t* es, size_t esLen, const AudInfo& info);   // AC-3/AAC -> PCM -> fed ring (worker or aud thread)
    bool placeSound(int64_t t);            // same thread: silence for what is missing, false for what was heard
    size_t feedSound(const int16_t* pcm, size_t n);
    int64_t feedDecoded(int rate, int channels);   // mPcm, converted where the ring has another format
    bool pictureNeedsMore();
    void audDecoderFunc();                 // live: decode mLiveAudQ off the demux thread
    void flushVideoPes();                  // feed whatever video PES is pending
    void emitVideoPes();                   // mVideoPes is complete
    void vidFeederFunc();                  // live: drain mLiveVidQ into the video sink off the demux thread
    void scanVideoUserData(const uint8_t* es, size_t len, double ptsSec);
    void ccReorderFlush(size_t keep);        // feed buffered cc_data to the decoder in PTS (display) order
    off64_t seekByte(double targetSec);      // recorded .ts; worker only
    int64_t pcrFrom(off64_t from, std::vector<uint8_t>& buf, off64_t& at);
    // Read len bytes at byte offset `pos` from the active source (file fd or, for live, the
    // HLS byte stream). Returns bytes read, 0/-1 on EOF/teardown. The live read blocks until
    // bytes arrive at the live edge (NanoHls::readAt), so the worker paces to the stream.
    ssize_t readSrc(uint8_t* buf, size_t len, off64_t pos);
    // Shared PAT/PMT parse over a head buffer (file + live). Fills video/audio PIDs + the PCR
    // PID. Returns false if no parseable program. extractVideoCsd() additionally pulls H.264
    // SPS/PPS + dimensions out of the head for the live (no-system-extractor) fed open.
    bool parsePsi(const uint8_t* head, size_t n);
    void extractVideoCsd(const uint8_t* head, size_t n);
    // Live: open the audio fed ring lazily once the decoder reports its true rate/channels
    // (AAC: only known after OUTPUT_FORMAT_CHANGED; HE-AAC SBR doubles the ADTS base rate).
    // Mono opens it in stereo. No-op when the sink ring is already open (the recorded-.ts path pre-opens it).
    void ensureAudioFed(int rate, int channels);

    std::string mPath;
    int mFd = -1;
    NanoHls* mHls = nullptr;         // live byte source (adopted; closed in close()); null for files
    bool mLive = false;              // live HLS (no seek, no duration, lazy audio fed ring)
    off64_t mFileSize = 0;
    int mAlign = 0;                  // byte offset of the first 0x47 sync

    // program model (from PMT)
    int mPcrPid = -1;
    int mVideoPid = -1;
    int mVideoStreamType = 0;                // PMT stream_type of the video ES (0x02 MPEG-2, etc)
    int mVideoW = 0, mVideoH = 0;            // SPS-derived dimensions (H.264); 0 = hint/unknown
    std::vector<uint8_t> mVidSps, mVidPps;   // H.264 csd (annexB, with start codes) from the head
    std::vector<AudioTrack> mAudio;          // as at the open: the player's list
    double mDurationSec = 0.0;
    nanots::TsMap mMap;                      // where each time is in the file; empty for live
    std::atomic<bool> mCancelOpen{false};

    // What plays now. Set by open() and start(), then the worker's alone.
    nanots::TsTables mTables;
    std::vector<nanots::TsStream> mTracks;   // mAudio's tracks, at the PIDs they have now
    nanots::TsClock mClock;
    int mTrack = -1;                         // index in mTracks
    int mAudPid = -1, mAudType = 0;
    int mVidPid = -1;
    bool mFreshTrack = false;                // the next piece of sound is the first of another track
    bool mAudioCut = false;                  // packets are missing before the next piece of sound

    // worker
    std::thread mWorker;
    std::atomic<bool> mStop{false};
    std::atomic<int> mPendTrack{-1};         // requested audio track (-1 = none)
    std::atomic<double> mPendSeek{-1.0};     // requested seek sec (-1 = none)
    std::atomic<bool> mSeeking{false};       // the worker has taken it and is not there yet
    NanoAudioPlayer* mSink = nullptr;
    NanoVideo* mVideoSink = nullptr;         // picture sink (fed mode); null = audio-only

    // Live: a held (paced) picture must never back-pressure the single demux worker into starving
    // the audio it also feeds off the one read pointer. So in live mode the worker pushes coded
    // video access units (cheap, compressed) into this bounded queue and a separate feeder thread
    // drains them into NanoVideo::feedVideo() (which blocks on the decoder's bounded input). The
    // worker thus keeps reading + feeding the audio ring continuously; the queue absorbs the
    // cold-start decode-ahead burst (a few seconds of compressed video). RECORDED files use this
    // path too (not just live): if the worker fed video inline it would block on feedVideo's bounded
    // queue (~0.8s) and decode audio only between feeds, so over a long playback the audio ring
    // (~3s) slowly drained to empty -> the clock froze -> false buffering after ~30min. With the
    // feeder draining video, the worker's only back-pressure is the audio ring (feedPcm, drains at
    // exactly 1x), so it keeps the ring full indefinitely. mVidFeedGen is bumped on each seek so the
    // feeder drops pre-seek AUs already in flight (the worker also clears the queue on seek).
    struct LiveAu { std::vector<uint8_t> es; int64_t ptsUs; uint32_t gen; bool eos = false; };
    std::deque<LiveAu> mLiveVidQ;
    size_t mLiveVidBytes = 0;                // guarded by mLiveVidMx, as the queue
    std::mutex mLiveVidMx;
    std::condition_variable mLiveVidCv;
    std::thread mVidFeeder;
    std::atomic<uint32_t> mVidFeedGen{0};    // bumped on seek; feeder drops AUs stamped with an older gen
    // Live audio decode is ALSO off the demux worker: decoding the AAC AMediaCodec inline (between
    // video pushes) starved it (the worker spends its time on video), so the worker routes audio ES
    // into this queue and a dedicated thread decodes it - the same way the file path runs audio on
    // its own decode thread. Keeps the audio decoder fed continuously regardless of the video pace.
    struct LiveSound { std::vector<uint8_t> es; AudInfo info; };
    std::deque<LiveSound> mLiveAudQ;
    size_t mLiveAudBytes = 0;                // guarded by mLiveAudMx, as the queue
    std::mutex mLiveAudMx;
    std::condition_variable mLiveAudCv;
    std::thread mAudDecoder;
    // The decoding thread's (the worker for a file, mAudDecoder for live): the decoders, their buffers, mSound.
    NanoAc3 mAc3;
    NanoAacDec mAac;                         // AAC decoder (ADTS AAC PID); idle for AC-3 streams
    nanots::TsSoundLine mSound;              // AC-3 only
    std::atomic<int64_t> mAudioOrigin{-1};   // ticks: the first sound's time since the open or a seek
    nanots::TsPes mAudioPes;
    std::vector<uint8_t> mAc3Buf;            // AC-3 ES accumulator across PES
    std::vector<uint8_t> mAacBuf;            // AAC (ADTS) ES accumulator across PES
    std::vector<int16_t> mPcm, mPcmAtRate;   // what one piece decoded to; the same at the ring's rate
    nanoaudio::RateChange mRateChange;
    int mFedRate = 0, mFedChans = 2;         // the fed ring's format; no rate: it is not open (eager or lazy)
    std::atomic<bool> mLiveAudioReady{false};// set after the fed ring is open+prerolled+playing (arm gate)

    // CEA-608
    std::atomic<bool> mCcEnable{false};
    std::atomic<int> mCcChannel{0};
    nanots::TsPes mVideoPes;                        // video PES reassembly (picture + caption probe)
    bool mVideoStartedFeed = false;          // worker-only: a sequence header has been fed (clean codec start)
    std::mutex mCueMx;
    std::vector<Cue> mCues;                  // shared snapshot (guarded by mCueMx); worker writes, UI reads
    std::atomic<bool> mCcSeen{false};
    int mCcProbe = 0;                        // worker-only: frames probed for CC presence (bounded)
    NanoCea608 mCea608;                      // worker-only: the line-21 decoder
    std::atomic<int> mCcGen{0};              // bumped by setCea608 (enable/disable/channel change)
    int mCcGenApplied = -1;                  // worker-only: last mCcGen applied to mCea608
    // cc_data rides in each coded picture in DECODE order, but line-21 captions must be
    // processed in DISPLAY order (B-frame reordering otherwise scrambles the characters).
    // Buffer each picture's cc_data with its PTS and drain the oldest in PTS order once the
    // window exceeds the max MPEG-2 reorder depth. Worker-only.
    struct CcUnit { double pts; std::vector<uint8_t> data; };
    std::vector<CcUnit> mCcReorder;          // worker-only: pending cc_data, drained in PTS order
};

} // namespace android

#endif // GAMMAOS_NANO_TS_DEMUX_H
