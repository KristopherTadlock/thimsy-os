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

#include "NanoHls.h"

#include <fcntl.h>
#include <linux/falloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "NanoMediaFetch.h"   // the requests and the HLS text rules (CU-MEDIA-APPS)
#include "platform/seams/Http.h"
#include "platform/seams/Folders.h"

#include <android/log.h>
#define HLOGI(...) __android_log_print(ANDROID_LOG_INFO, "GammaOSNano", __VA_ARGS__)
#define HLOGW(...) __android_log_print(ANDROID_LOG_WARN, "GammaOSNano", __VA_ARGS__)

namespace android {

static std::atomic<int> sHlsCounter{0};
static const int64_t kHlsCapBytes = 48LL * 1024 * 1024 * 1024;   // ~unlimited; /data bounded by hole-punch (~hours of live)
static const int64_t kRadioCapBytes = 64LL * 1024 * 1024 * 1024;  // ~effectively unlimited (disk bounded by hole-punch)
static const int kDirectMaxTimeSec = 6 * 60 * 60;          // one continuous radio connection (6 h)
static const int kFirstByteDeadlineMs = 25000;             // open fails if no bytes in 25 s
// Hole-punch geometry for continuous radio: never punch the first KEEP_HEAD bytes (header sniff
// zone), keep MARGIN bytes behind the reader, and punch in STEP-sized chunks to limit syscalls.
static const int64_t kPunchKeepHead = 1LL * 1024 * 1024;
static const int64_t kPunchMargin   = 4LL * 1024 * 1024;
// IPTV reads through the system MPEG2TSExtractor (or NanoTsDemux), which can look back a little
// for PES/PTS reassembly, so keep a much larger margin behind the read frontier than radio's raw
// forward reader - 64 MB on /data is trivial and removes any risk of reading into a freed hole.
static const int64_t kPunchMarginIptv = 64LL * 1024 * 1024;
static const int64_t kPunchStep     = 8LL * 1024 * 1024;

// Where the stream's bytes are kept while they play (setTempDir; /data/system by default, as before).
static std::string& tempDir() {
    static std::string dir = NANO_STATE_DIR;
    return dir;
}

// ---- data-source trampolines ----------------------------------------------
static ssize_t hlsReadAt(void* u, off64_t offset, void* buffer, size_t size) {
    return static_cast<NanoHls*>(u)->readAt(offset, buffer, size);
}
static ssize_t hlsGetSize(void* u) { return static_cast<NanoHls*>(u)->getSize(); }
static void    hlsClose(void* /*u*/) {}   // fds/source freed in ~NanoHls after the extractor is gone

// ---------------------------------------------------------------------------
void NanoHls::setTempDir(const std::string& dir) { tempDir() = dir; }

NanoHls::NanoHls(const std::string& url, bool directHint)
    : mUrl(url), mDirectHint(directHint),
      mCapBytes(directHint ? kRadioCapBytes : kHlsCapBytes) {}

NanoHls::~NanoHls() {
    mStop.store(true);
    if (mThread.joinable()) mThread.join();
    if (mSource) { AMediaDataSource_delete(mSource); mSource = nullptr; }
    if (mReadFd >= 0) { close(mReadFd); mReadFd = -1; }
    if (mWriteFd >= 0) { close(mWriteFd); mWriteFd = -1; }
    if (!mTmpPath.empty()) unlink(mTmpPath.c_str());
}

bool NanoHls::start() {
    int id = sHlsCounter.fetch_add(1);
    mTmpPath = tempDir() + "/nano_hls_" + std::to_string((long)getpid()) + "_" + std::to_string(id) + ".ts";
    mWriteFd = open(mTmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (mWriteFd < 0) { HLOGW("NanoHls: cannot create %s", mTmpPath.c_str()); return false; }
    mReadFd = open(mTmpPath.c_str(), O_RDONLY);
    if (mReadFd < 0) { close(mWriteFd); mWriteFd = -1; unlink(mTmpPath.c_str()); return false; }

    mSource = AMediaDataSource_new();
    AMediaDataSource_setUserdata(mSource, this);
    AMediaDataSource_setReadAt(mSource, hlsReadAt);
    AMediaDataSource_setGetSize(mSource, hlsGetSize);
    AMediaDataSource_setClose(mSource, hlsClose);

    mStarted = true;
    mThread = std::thread(&NanoHls::fetchThread, this);
    return true;
}

ssize_t NanoHls::readAt(off64_t offset, void* buffer, size_t size) {
    if (size == 0) return 0;
    int waitedMs = 0;
    for (;;) {
        if (mStop.load()) return -1;
        int64_t prod = mProduced.load();
        // For a continuous radio stream, wait for the WHOLE requested chunk before returning so
        // the raw-codec container sniffers/parsers (Ogg/FLAC/ADTS-AAC) get complete reads - a
        // partial read makes them bail and the open fails. For other sources (e.g. the MPEG-TS
        // IPTV path, which resyncs on partial data) one available byte is enough. A short bound
        // keeps live-frontier playback reads from ever stalling on a too-large request.
        bool ready = mDirectHint ? (prod >= offset + (int64_t)size) : (offset < prod);
        if (ready) break;
        if (mDone.load()) { if (offset < prod) break; return -1; }   // EOF: serve the remainder
        if (mDirectHint && offset < prod && waitedMs >= 1500) break; // have some data, don't stall
        usleep(5000); waitedMs += 5;
        if (prod == 0 && waitedMs >= kFirstByteDeadlineMs) return -1;  // never connected
    }
    int64_t prod = mProduced.load();
    size_t avail = (size_t)(prod - offset);
    size_t n = avail < size ? avail : size;
    ssize_t got = pread(mReadFd, buffer, n, (off_t)offset);
    if (got > 0) {
        int64_t end = offset + got;
        int64_t cur = mReadFrontier.load();
        while (end > cur && !mReadFrontier.compare_exchange_weak(cur, end)) { /* retry */ }
    }
    return got > 0 ? got : (mDone.load() ? -1 : 0);
}

// Punch out the consumed prefix of the temp file so a multi-hour radio session does not grow it
// without bound on /data. Keeps the first kPunchKeepHead bytes (header sniff zone) and a margin
// behind the reader; the logical file size is preserved (KEEP_SIZE) so read offsets stay valid.
void NanoHls::maybePunch() {
    // Both IPTV and radio free the consumed prefix so /data stays bounded (KEEP_SIZE preserves the
    // logical offsets so reads remain valid). Radio uses a tight margin (raw forward reader); IPTV
    // keeps a larger margin behind the read frontier for the TS extractor's look-back.
    int64_t margin = mDirectHint ? kPunchMargin : kPunchMarginIptv;
    int64_t target = mReadFrontier.load() - margin;
    int64_t start = (mPunchedTo < kPunchKeepHead) ? kPunchKeepHead : mPunchedTo;
    if (target - start < kPunchStep) return;            // punch in steps to limit syscalls
    int64_t len = target - start;
    if (fallocate(mWriteFd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, start, len) == 0)
        mPunchedTo = target;
}

// A playlist or station pointer as text, stopped by a teardown (mStop).
std::string NanoHls::fetchText(const std::string& url) {
    return mediafetch::fetchText(url, [this]() { return mStop.load(); });
}

int NanoHls::appendBytes(const std::string& url, int maxTimeSec, bool icyAudio) {
    if (!nanoseam::http::urlAllowed(url)) return -1;
    nanoseam::http::Request req = mediafetch::request(url, mediafetch::kIptvUserAgent, maxTimeSec);
    // A direct Icecast or Shoutcast radio stream: an "ICY 200 OK" status line is read as body
    // (--http0.9), and no ICY metadata is interleaved with the audio (Icy-MetaData: 0).
    if (icyAudio) mediafetch::askPlainIcy(&req);
    const nanoseam::http::ChunkFn onChunk = [this](const char* data, size_t n) {
        size_t off = 0;
        while (off < n) {
            const ssize_t w = write(mWriteFd, data + off, n - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
        mProduced.fetch_add((int64_t)off);
        maybePunch();
        return mProduced.load() <= mCapBytes;   // past the cap: stop the transfer
    };
    const nanoseam::http::Response r =
        nanoseam::http::stream(req, onChunk, -1, [this]() { return mStop.load(); });
    return mediafetch::exitCodeOf(r);
}

bool NanoHls::fetchSegment(const std::string& url) {
    int64_t before = mProduced.load();
    appendBytes(url, mediafetch::kSegmentTimeoutSec, false);
    return mProduced.load() > before;
}

void NanoHls::streamDirect(const std::string& url) {
    // A non-playlist URL: stream the raw media straight through (progressive .ts/.mp4), one pass.
    appendBytes(url, mediafetch::kSegmentTimeoutSec, false);
    setDone();
}

void NanoHls::streamContinuous(const std::string& url) {
    // Continuous progressive source (icecast/shoutcast radio). One long connection; reconnect on
    // an unexpected drop so a brief blip does not end playback. A clean end (exit 0 = finite
    // resource / server close) or our 6 h cap (exit 28) ends it; repeated quick failures give up.
    int fails = 0;
    while (!mStop.load() && mProduced.load() <= mCapBytes) {
        int64_t before = mProduced.load();
        int rc = appendBytes(url, kDirectMaxTimeSec, true);
        if (mStop.load()) break;
        if (rc == mediafetch::kExitOk || rc == mediafetch::kExitTimeout) break;   // clean end / long cap
        int64_t got = mProduced.load() - before;
        if (got >= 64 * 1024) fails = 0;                // delivered audio then dropped -> reconnect
        else if (++fails >= 6) break;                   // repeated quick failures -> give up
        for (int s = 0; s < 2 && !mStop.load(); s++) usleep(500000);   // ~1 s backoff
    }
    setDone();
}

void NanoHls::fetchThread() {
    // Internet Radio (directHint): resolve a station pointer, stream a direct icecast URL
    // continuously without the wasteful text probe, and let .m3u8 fall through to HLS below.
    if (mDirectHint) {
        std::string target = mUrl;
        std::string ext = mediafetch::urlPathExt(target);
        if (ext == "pls" || ext == "asx" || ext == "m3u") {
            std::string body = fetchText(target);
            std::string r = body.empty() ? std::string() : mediafetch::resolveStationPointer(body, target);
            if (!r.empty()) { target = r; ext = mediafetch::urlPathExt(target); }
            else if (mediafetch::looksLikePlaylist(body)) { /* an EXTM3U HLS .m3u: fall through to HLS */ ext = "m3u8"; }
        }
        if (ext != "m3u8") { streamContinuous(target); return; }
        mUrl = target;   // HLS station: continue into the HLS handler below using the resolved URL
    }

    std::string playlistUrl = mUrl;
    std::string text = fetchText(playlistUrl);
    if (text.empty()) { HLOGW("NanoHls: empty fetch for %s", mUrl.c_str()); setDone(); return; }

    if (!mediafetch::looksLikePlaylist(text)) {
        if (mDirectHint) streamContinuous(mUrl); else streamDirect(mUrl);   // direct media stream
        return;
    }

    // Master playlist: pick the lowest-bandwidth variant (most reliable on this device).
    if (mediafetch::isMasterPlaylist(text)) {
        const std::string bestUrl = mediafetch::pickLowestVariant(text);
        if (bestUrl.empty()) { HLOGW("NanoHls: no variant in master"); setDone(); return; }
        playlistUrl = mediafetch::urlResolve(mUrl, bestUrl);
        text = fetchText(playlistUrl);
        if (text.empty() || !mediafetch::looksLikePlaylist(text)) { setDone(); return; }
    }

    // Media playlist loop (VOD: fetch all then done; live: re-poll for new segments).
    int64_t lastSeq = -1;
    int emptyPolls = 0;
    for (;;) {
        if (mStop.load()) break;
        if (mProduced.load() > mCapBytes) { HLOGI("NanoHls: byte cap reached"); break; }

        const mediafetch::MediaPlaylist pl = mediafetch::parseMediaPlaylist(text);

        if (pl.encrypted && lastSeq < 0) { HLOGW("NanoHls: AES-encrypted stream unsupported"); break; }

        // Live media-sequence reset (server failover / encoder restart re-numbers from a
        // lower base): if the WHOLE new window sits below our watermark, none of its
        // segments would ever be fetched and the stream silently stalls. Adopt the new
        // frontier so playback continues. (A window that merely slid forward past us keeps
        // maxSeq >= lastSeq and is handled normally as a gap.)
        const int64_t resynced = mediafetch::resyncLastSeq(lastSeq, pl);
        if (resynced != lastSeq) {
            HLOGW("NanoHls: media-sequence reset (%lld < %lld), re-syncing",
                  (long long)(pl.mediaSeq + (int64_t)pl.segments.size() - 1), (long long)lastSeq);
            lastSeq = resynced;
        }

        bool fetchedAny = false;
        for (size_t i = 0; i < pl.segments.size(); i++) {
            if (mStop.load()) break;
            int64_t seq = pl.mediaSeq + (int64_t)i;
            if (seq <= lastSeq) continue;
            std::string segUrl = mediafetch::urlResolve(playlistUrl, pl.segments[i]);
            fetchSegment(segUrl);
            lastSeq = seq;
            fetchedAny = true;
            if (mProduced.load() > mCapBytes) break;
        }

        if (pl.endList) break;         // VOD complete
        if (mStop.load()) break;
        // Live: re-poll the media playlist for new segments.
        if (!fetchedAny) { if (++emptyPolls > 40) break; }   // ~2 min with nothing new -> give up
        else emptyPolls = 0;
        // pace at ~2s (or one target-duration); short enough for live, light on the server
        for (int s = 0; s < 4 && !mStop.load(); s++) usleep(500000);
        std::string nt = fetchText(playlistUrl);
        if (!nt.empty() && mediafetch::looksLikePlaylist(nt)) text = nt;
    }
    setDone();
    // Unlink the temp file now that no more bytes will be written. The reader fd stays
    // valid (the inode lives until ~NanoHls closes the fds), so this never disrupts an
    // in-flight teardown read - it just guarantees the file is removed promptly even if the
    // decoder's async teardown (which would otherwise call ~NanoHls) is slow on this device.
    if (!mTmpPath.empty()) unlink(mTmpPath.c_str());
}

} // namespace android
