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

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/falloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <algorithm>
#include <mutex>
#include <vector>

#include "NanoLogUrl.h"
#include "NanoMediaFetch.h"   // the requests and the HLS text rules (CU-MEDIA-APPS)
#include "platform/seams/Http.h"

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
// A film whose index stands farther behind than this cannot be played as it comes in: its beginning would
// have to stay on the drive until the index is there, twice (picture and sound).
static const int64_t kIndexFarthest = kPunchMarginIptv;
// How far the fetcher runs ahead of the reader: a film comes far faster than it plays, a paused channel
// goes on, and all of it would land on the drive that holds the settings (256 MiB on Linux).
static const int64_t kAheadMost  = 32LL * 1024 * 1024;
static const int64_t kAheadLeast = 4LL * 1024 * 1024;     // ... and on a drive that is short of room
static const int64_t kRoomShort  = 64LL * 1024 * 1024;    // less free than this is short of room
static const int64_t kRoomFloor  = 16LL * 1024 * 1024;    // never taken: the settings are saved there too
static const int kStationTries = 6;   // for a station that never sent anything, or that refuses

// How long a stream that played is asked for again while the network is away, and the first pause between
// two tries (it grows to five of them). A live channel whose list comes while a segment does not looks for
// a later one after half the time, before the channel itself would end (emptyPolls, about 80 s).
struct RetryTimes {
    std::chrono::milliseconds limit{120000};
    std::chrono::milliseconds pause{1000};
};
static RetryTimes& retryTimes() {
    static RetryTimes times;
    return times;
}

// Where the stream's bytes are kept while they play (setTempDir; /data/system by default, as before).
static std::string& tempDir() {
    static std::string dir = "/data/system";
    return dir;
}

// Removes what a run that ended while a stream played (a crash, the power) left there: its file had a name
// then (start() takes it away at once now).
static void removeLeftovers(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (const struct dirent* e = readdir(d)) {
        if (strncmp(e->d_name, "nano_hls_", 9) == 0) unlink((dir + "/" + e->d_name).c_str());
    }
    closedir(d);
}

// ---- data-source trampolines ----------------------------------------------
static ssize_t hlsReadAt(void* u, off64_t offset, void* buffer, size_t size) {
    return static_cast<NanoHls*>(u)->readAt(offset, buffer, size);
}
static ssize_t hlsGetSize(void* u) { return static_cast<NanoHls*>(u)->getSize(); }
static void    hlsClose(void* /*u*/) {}   // fds/source freed in ~NanoHls after the extractor is gone

// ---------------------------------------------------------------------------
void NanoHls::setTempDir(const std::string& dir) { tempDir() = dir; }

void NanoHls::setRetryTimes(std::chrono::milliseconds limit, std::chrono::milliseconds pause) {
    retryTimes().limit = limit;
    retryTimes().pause = pause;
}

NanoHls::NanoHls(const std::string& url, bool directHint, bool sound)
    : mUrl(url), mDirectHint(directHint), mSound(sound),
      mCapBytes(directHint ? kRadioCapBytes : kHlsCapBytes) {}

NanoHls::~NanoHls() {
    mStop.store(true);
    if (mThread.joinable()) mThread.join();
    if (mSource) { AMediaDataSource_delete(mSource); mSource = nullptr; }
    if (mReadFd >= 0) { close(mReadFd); mReadFd = -1; }
    if (mWriteFd >= 0) { close(mWriteFd); mWriteFd = -1; }
}

bool NanoHls::start() {
    int id = sHlsCounter.fetch_add(1);
    static std::once_flag swept;   // before any stream of this run has a file there
    std::call_once(swept, [] { removeLeftovers(tempDir()); });
    const std::string tmp = tempDir() + "/nano_hls_" + std::to_string((long)getpid()) + "_" + std::to_string(id) + ".ts";
    mWriteFd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (mWriteFd < 0) { HLOGW("NanoHls: cannot create %s", tmp.c_str()); return false; }
    mReadFd = open(tmp.c_str(), O_RDONLY | O_CLOEXEC);
    // Without its name from here on: the two descriptors keep the file, and it goes with them however
    // this process ends.
    unlink(tmp.c_str());
    if (mReadFd < 0) { close(mWriteFd); mWriteFd = -1; return false; }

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
    const int64_t wanted = offset + (int64_t)size;
    int64_t before = mWanted.load();
    while (wanted > before && !mWanted.compare_exchange_weak(before, wanted)) { /* retry */ }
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
    if (got > 0 && offset < mPunchedTo.load() && offset + got > kPunchKeepHead) {
        if (offset >= kPunchKeepHead) return -1;   // given back to the drive: the end, not zeros
        got = (ssize_t)(kPunchKeepHead - offset);
    }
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
    // keeps a larger margin behind the read frontier for the TS extractor's look-back, while there is room.
    const int64_t before = mPunchedTo.load();
    int64_t start = (before < kPunchKeepHead) ? kPunchKeepHead : before;
    int64_t target = mReadFrontier.load() - kPunchMargin;
    if (target - start < kPunchStep) return;            // punch in steps to limit syscalls
    if (!mDirectHint && freeBytes() >= kRoomShort) {
        target += kPunchMargin - kPunchMarginIptv;
        if (target - start < kPunchStep) return;
    }
    int64_t len = target - start;
    mPunchedTo.store(target);   // first: readAt looks here after its read
    if (fallocate(mWriteFd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, start, len) != 0)
        mPunchedTo.store(before);
}

int64_t NanoHls::freeBytes() const {
    struct statvfs v;
    if (fstatvfs(mWriteFd, &v) != 0) return INT64_MAX;   // not known: the write says when it is full
    return (int64_t)v.f_bavail * (int64_t)v.f_frsize;
}

void NanoHls::waitForReader(std::chrono::steady_clock::time_point goneAt) {
    while (!mStop.load()) {
        const int64_t ahead = mProduced.load() - mWanted.load();
        if (ahead <= kAheadLeast || (ahead <= kAheadMost && freeBytes() >= kRoomShort)) return;
        if (std::chrono::steady_clock::now() > goneAt) mMissed.store(true);
        usleep(20000);
        maybePunch();   // the reader goes on: what it leaves behind makes room
    }
}

void NanoHls::pauseBeforeTry(int failed) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point until = Clock::now() + retryTimes().pause * std::min(std::max(failed, 1), 5);
    while (!mStop.load() && Clock::now() < until) usleep(20000);
}

// A playlist or station pointer as text, stopped by a teardown (mStop).
mediafetch::Text NanoHls::fetchText(const std::string& url, bool playlistOnly) {
    return mediafetch::fetchText(url, [this]() { return mStop.load(); }, playlistOnly);
}

int NanoHls::appendBytes(const nanoseam::http::Request& req, bool paced) {
    if (!nanoseam::http::urlAllowed(req.url)) return -1;
    const nanoseam::http::ChunkFn onChunk = [this, paced](const char* data, size_t n) {
        if (paced) waitForReader();
        if (freeBytes() < kRoomFloor) mNoRoom = true;
        size_t off = 0;
        while (off < n && !mNoRoom) {
            const ssize_t w = write(mWriteFd, data + off, n - off);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) mNoRoom = true;
            else off += (size_t)w;
        }
        if (mNoRoom) HLOGW("NanoHls: no room for the stream, it ends here");
        mProduced.fetch_add((int64_t)off);
        maybePunch();
        return !mNoRoom && mProduced.load() <= mCapBytes;   // past the cap: stop the transfer
    };
    const nanoseam::http::Response r =
        nanoseam::http::stream(req, onChunk, -1, [this]() { return mStop.load(); });
    return mediafetch::exitCodeOf(r);
}

NanoHls::Fetched NanoHls::fetchSegment(const std::string& url, const mediafetch::ByteRange& range) {
    int64_t before = mProduced.load();
    nanoseam::http::Request req =
        mediafetch::request(url, mediafetch::kIptvUserAgent, mediafetch::kSegmentTimeoutSec);
    req.rangeFirst = range.first;
    req.rangeLast = range.last;
    const int rc = appendBytes(req, /*paced=*/false);   // its time limit goes on while it waits: the loop waits between two
    if (mProduced.load() > before) return Fetched::kCame;
    return !mStop.load() && mediafetch::connectionLost(rc) ? Fetched::kLost : Fetched::kNothing;
}

void NanoHls::streamDirect(const std::string& url, const std::string& head) {
    // A non-playlist URL: stream the raw media straight through (a channel's .ts, a film's .mp4) on one
    // connection. When it ends the player says so.
    if (mediafetch::indexBehindFilm(head) > kIndexFarthest) {
        HLOGW("NanoHls: the film's index is at its end, not playable as a stream: %s", logUrl(url).c_str());
        setDone();
        return;
    }
    appendBytes(mediafetch::request(url, mediafetch::kIptvUserAgent, kDirectMaxTimeSec), /*paced=*/true);
    setDone();
}

void NanoHls::streamContinuous(const std::string& url) {
    // Continuous progressive source (icecast/shoutcast radio). One long connection; reconnect on
    // an unexpected drop so a blip does not end playback. A clean end (exit 0 = finite
    // resource / server close) or our 6 h cap (exit 28) ends it; so does a station that keeps refusing,
    // or a network that stays away.
    using Clock = std::chrono::steady_clock;
    nanoseam::http::Request req = mediafetch::request(url, mediafetch::kIptvUserAgent, kDirectMaxTimeSec);
    // An "ICY 200 OK" status line is read as body (--http0.9), and no ICY metadata is interleaved
    // with the audio (Icy-MetaData: 0).
    mediafetch::askPlainIcy(&req);
    int fails = 0;   // tries that brought little or nothing
    int away = 0;    // tries in a row that did not reach the station that played
    Clock::time_point lostAt = Clock::now();   // when the last connection that brought something ended
    while (!mStop.load() && !full()) {
        const int64_t before = mProduced.load();
        const Clock::time_point askedAt = Clock::now();
        const int rc = appendBytes(req, /*paced=*/true);
        if (mStop.load() || full()) break;
        const Clock::time_point now = Clock::now();
        if (rc == mediafetch::kExitOk) break;           // clean end
        // The long cap. A connection that never came about ends with the same code, after minutes.
        if (rc == mediafetch::kExitTimeout && now - askedAt >= std::chrono::seconds(kDirectMaxTimeSec - 60)) break;
        // The station is gone (404) or full (503): the player is told now, not after six tries.
        if (rc == mediafetch::kExitHttpError && mProduced.load() == 0) break;
        const int64_t got = mProduced.load() - before;
        if (got > 0) { lostAt = now; away = 0; }
        if (got == 0 && mProduced.load() > 0 && mediafetch::connectionLost(rc)) {
            // Without a network every try fails at once (Android ends the connection too): by time, not by
            // count. Counted from the drop, which Linux notices only about two minutes after the last sound.
            if (now - lostAt >= retryTimes().limit) break;
            pauseBeforeTry(++away);
            continue;
        }
        if (got >= 64 * 1024) fails = 0;                // delivered audio then dropped -> reconnect
        else if (++fails >= kStationTries) break;       // repeated quick failures -> give up
        pauseBeforeTry(1);
    }
    setDone();
}

void NanoHls::fetchThread() {
    // Internet Radio (directHint): resolve a station pointer, stream a direct icecast URL
    // continuously without the wasteful text probe, and let .m3u8 fall through to HLS below.
    if (mDirectHint && !mIsList) {
        std::string target = mUrl;
        std::string ext = mediafetch::urlPathExt(target);
        if (ext == "pls" || ext == "asx" || ext == "m3u") {
            const mediafetch::Text pointer = fetchText(target, /*playlistOnly=*/false);
            if (mediafetch::isHls(pointer.body)) {
                ext = "m3u8";   // an HLS .m3u: fall through to HLS
            } else {
                const std::vector<std::string> to = mediafetch::stationPointers(pointer.body, pointer.url);
                if (!to.empty()) { target = to.front(); ext = mediafetch::urlPathExt(target); }
            }
        }
        if (ext != "m3u8") { streamContinuous(target); return; }
        mUrl = target;   // HLS station: continue into the HLS handler below using the resolved URL
    }

    std::string playlistUrl = mUrl;
    mediafetch::Text list = fetchText(playlistUrl, /*playlistOnly=*/true);
    if (list.body.empty()) { HLOGW("NanoHls: empty fetch for %s", logUrl(mUrl).c_str()); setDone(); return; }

    if (!mediafetch::looksLikePlaylist(list.body)) {
        if (mDirectHint) streamContinuous(mUrl); else streamDirect(mUrl, list.body);   // direct media stream
        return;
    }

    // Master playlist: pick the lowest-bandwidth variant (most reliable on this device).
    if (mediafetch::isMasterPlaylist(list.body)) {
        const mediafetch::Variant variant = mediafetch::pickLowestVariant(list.body, /*picture=*/!mDirectHint);
        std::string uri = variant.uri;
        if (mDirectHint || mSound) {
            const std::string sound = mediafetch::audioRendition(list.body, variant.audioGroup);
            if (!sound.empty()) uri = sound;
        }
        if (uri.empty()) { HLOGW("NanoHls: no variant in master"); setDone(); return; }
        playlistUrl = mediafetch::urlResolve(list.url, uri);
        list = fetchText(playlistUrl, /*playlistOnly=*/true);
        if (!mediafetch::looksLikePlaylist(list.body)) { setDone(); return; }
    }

    // Media playlist loop (VOD: fetch all then done; live: re-poll for new segments). Every poll asks
    // playlistUrl again, not the address it was sent on to: that one may be good for a short time only.
    using Clock = std::chrono::steady_clock;
    auto listAt = Clock::now();   // when `list` came
    int64_t lastSeq = -1;
    int emptyPolls = 0;
    std::string map;   // the #EXT-X-MAP that is in the file
    bool encrypted = false;
    int64_t lostSeq = -1;         // the segment whose connection was lost before a byte came, and since when
    auto lostAt = Clock::now();
    // One segment, behind the header it needs. A header that was lost with the connection holds the segment
    // back: nothing could decode it.
    const auto fetchOne = [&](const mediafetch::Segment& seg) {
        if (!seg.mapUri.empty()) {
            const std::string need = seg.mapUri + "@" + std::to_string(seg.mapRange.first);
            if (need != map) {
                const Fetched header = fetchSegment(mediafetch::urlResolve(list.url, seg.mapUri), seg.mapRange);
                if (header == Fetched::kLost) return Fetched::kLost;
                if (header == Fetched::kCame) map = need;
                if (mStop.load() || full()) return Fetched::kNothing;
            }
        }
        return fetchSegment(mediafetch::urlResolve(list.url, seg.uri), seg.range);
    };
    for (;;) {
        if (mStop.load()) break;

        const mediafetch::MediaPlaylist pl = mediafetch::parseMediaPlaylist(list.body);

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
            lostSeq = -1;   // the numbers begin anew
        }
        if (lastSeq < 0) lastSeq = pl.mediaSeq + (int64_t)mediafetch::firstSegment(pl) - 1;

        bool fetchedAny = false;
        bool lookingOn = false;   // behind lost segments, for one that comes
        double upTo = 0.0;   // the list's seconds up to this segment's end: about as long as a server keeps it
        for (size_t i = 0; i < pl.segments.size(); i++) {
            const mediafetch::Segment& seg = pl.segments[i];
            upTo += seg.seconds;
            int64_t seq = pl.mediaSeq + (int64_t)i;
            if (seq <= lastSeq) continue;
            encrypted = seg.encrypted;
            if (encrypted) break;
            waitForReader(pl.endList ? Clock::time_point::max()
                                     : listAt + std::chrono::seconds((int64_t)std::min(std::max(upTo, 0.0), 1e6)));
            if (mStop.load()) break;
            Fetched got = fetchOne(seg);
            if (got == Fetched::kLost && !lookingOn) {
                if (seq != lostSeq) { lostSeq = seq; lostAt = Clock::now(); }
                // A film's segments stay on the server: the same one again until it comes. When the network
                // stays away the film ends here; it does not go on somewhere later in the story.
                for (int tries = 1; pl.endList && got == Fetched::kLost &&
                                    Clock::now() - lostAt < retryTimes().limit; tries++) {
                    pauseBeforeTry(tries);
                    if (mStop.load()) break;
                    got = fetchOne(seg);
                }
                if (got == Fetched::kLost && pl.endList) {
                    if (mStop.load()) break;
                    // The list says which it is: when it does not come either, the network is away.
                    if (!mediafetch::looksLikePlaylist(fetchText(playlistUrl, /*playlistOnly=*/true).body)) {
                        if (!mStop.load()) HLOGW("NanoHls: the network stays away, the film ends here");
                        break;
                    }
                    got = fetchOne(seg);   // the network may have come back just now
                } else if (got == Fetched::kLost && Clock::now() - lostAt < retryTimes().limit / 2) {
                    break;   // a live channel's list is asked again first: it says whether the segment is still there
                }
                // All that time the list came and this segment did not. Its neighbours may be as dead (an ad's
                // pieces on a blocked server), so they get no wait each.
                lookingOn = got == Fetched::kLost;
            }
            if (got == Fetched::kCame) { fetchedAny = true; lookingOn = false; }
            // Lost ones are given up when one behind them comes. When none does, the next round begins at the
            // first of them again, and emptyPolls ends a channel that brings nothing at all.
            if (!lookingOn) lastSeq = seq;
            if (full()) break;
        }

        if (encrypted) { HLOGW("NanoHls: AES-encrypted stream unsupported"); break; }
        if (pl.endList || full()) break;   // VOD complete / nowhere to put more
        if (mStop.load()) break;
        // Live: re-poll the media playlist for new segments.
        if (!fetchedAny) { if (++emptyPolls > 40) break; }   // ~2 min with nothing new -> give up
        else emptyPolls = 0;
        // pace at ~2s (or one target-duration); short enough for live, light on the server
        for (int s = 0; s < 4 && !mStop.load(); s++) usleep(500000);
        mediafetch::Text next = fetchText(playlistUrl, /*playlistOnly=*/true);
        if (mediafetch::takesOver(next, lastSeq)) {
            list = std::move(next);
            listAt = Clock::now();
        } else if (!mediafetch::looksLikePlaylist(next.body)) {
            lostAt = Clock::now();   // the list does not come either: that is not the segment's fault
        }
    }
    setDone();
}

} // namespace android
