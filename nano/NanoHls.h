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

// NanoHls - in-process HTTP(S) / HLS byte-stream fetcher for the IPTV player.
//
// The platform NDK AMediaExtractor cannot open http(s) URLs from a native process
// (no Java MediaHTTPService -> setDataSource(url) returns UNSUPPORTED). NanoHls works
// around that: a worker thread fetches the stream through the Http seam (platform/seams/Http.h:
// the device's curl on Android, libcurl on Linux; NanoMediaFetch.h has the requests and the
// playlist rules) and concatenates the
// raw transport-stream bytes into a temp file, while an AMediaDataSource (custom source)
// serves those bytes to AMediaExtractor with blocking reads (so the system MPEG2TS
// extractor + HW codecs decode the stream exactly as for a local .ts).
//
// It transparently handles:
//   - HLS master playlists (#EXT-X-STREAM-INF -> pick a variant)
//   - HLS media playlists (VOD via #EXT-X-ENDLIST, or live by re-polling for new segments), with
//     fragmented MP4 (#EXT-X-MAP), parts of files (#EXT-X-BYTERANGE) and sound in a playlist of its own
//   - direct progressive streams (a non-playlist URL is streamed straight through)
//
// One NanoHls feeds ONE consumer (its single AMediaDataSource); the video and audio
// engines each own their own NanoHls so teardown stays self-contained and lifetime-safe
// with the player's async decoder release. AES-128 encrypted HLS is not supported (those channels
// fail to open and the UI falls back gracefully).

#ifndef GAMMAOS_NANO_HLS_H
#define GAMMAOS_NANO_HLS_H

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include <media/NdkMediaDataSource.h>

namespace nanoseam { namespace http { struct Request; } }

namespace android {

namespace mediafetch { struct ByteRange; struct Text; }

class NanoHls {
public:
    // directHint = the consumer is an audio-only continuous stream (Internet Radio): skip the
    // wasteful "fetch as text to sniff" probe for a direct (non-.m3u8) icecast/shoutcast URL,
    // stream it continuously with drop-reconnect, raise the byte cap, and keep the temp file's
    // disk footprint bounded by punching holes behind the read frontier (so multi-hour radio
    // does not fill /data). With directHint=false the behaviour is identical to before (IPTV).
    // sound = the consumer plays only the sound: a channel that keeps it in a playlist of its own
    // gives that one, not the picture's.
    explicit NanoHls(const std::string& url, bool directHint = false, bool sound = false);
    ~NanoHls();   // stops the fetcher, deletes the data source, removes the temp file

    // Launch the fetcher + create the backing temp file and the AMediaDataSource. Returns
    // false only on local setup failure (temp file). Network failures surface later as the
    // source returning EOS with no bytes (so the extractor open fails cleanly).
    bool start();

    // A station (directHint) whose address was asked already and gave an HLS list, whatever it ends in
    // (mediafetch::Station::hls). Before start().
    void takeAsList() { mIsList = true; }

    // The custom data source to hand to AMediaExtractor_setDataSourceCustom. Valid until
    // this NanoHls is destroyed; the owning extractor MUST be deleted before this object.
    AMediaDataSource* dataSource() const { return mSource; }

    // Unblock readAt immediately (returns EOS) and tell the fetcher to stop. MUST be called
    // before joining a decode worker that reads this source, or release() deadlocks: the
    // worker blocks in readAt at the live frontier while release() waits on the worker.
    void requestStop() { mStop.store(true); }

    // Bytes fetched so far (lets the caller pre-buffer before opening the extractor, so a
    // raw-codec container probe has the full setup headers and is not racing the first byte).
    int64_t produced() const { return mProduced.load(); }
    // Nothing more will come: the end, or a dead address.
    bool finished() const { return mDone.load(); }
    // A live channel went on without the reader: the fetcher waited for it (a long pause) until the next
    // segment had left the server's list. What comes after the bytes at hand is from later on.
    bool missed() const { return mMissed.load(); }

    // The folder of the temp files (default /data/system). For the host tests; set it before start().
    static void setTempDir(const std::string& dir);
    // How long a stream is asked for again while the network is away, and the first pause between two
    // tries (2 minutes, 1 s). For the host tests; set them before start().
    static void setRetryTimes(std::chrono::milliseconds limit, std::chrono::milliseconds pause);

    // Internal (public for the C data-source trampolines). Do not call from app code.
    ssize_t readAt(off64_t offset, void* buffer, size_t size);
    ssize_t getSize() { return -1; }   // unknown / streaming

private:
    void fetchThread();
    // Stream a non-playlist URL straight to the temp file (direct progressive source, one
    // connection, as long as it lasts). IPTV's direct channels and films. head: its first bytes.
    void streamDirect(const std::string& url, const std::string& head);
    // Stream a continuous progressive source (Internet Radio): one long connection,
    // reconnecting on an unexpected drop, for two minutes while the network is away (a clean EOF, our
    // long cap or an address that refuses from the start ends it). Disk stays bounded by
    // maybePunch(); the logical offset keeps growing.
    void streamContinuous(const std::string& url);
    // Fetch one segment (or a part of its file), appending its bytes to the temp file. kCame: all of it, or
    // what came before the connection broke off (the reader may have that already, so it is never asked for
    // again). kNothing: refused, empty, or an address that cannot be asked. kLost: no byte came because the
    // network failed or the time was up, so another try may bring it.
    enum class Fetched { kCame, kNothing, kLost };
    Fetched fetchSegment(const std::string& url, const mediafetch::ByteRange& range);
    // Stream `req` into the temp file (Http's stream, stopped by mStop). Returns the curl exit code
    // the fetch amounts to (0 = clean end, 22 = refused, 28 = its time limit reached, other =
    // transfer error/drop; mediafetch::exitCodeOf), or -1 for a URL the seam refuses. paced: hold
    // the connection while the reader is far behind (waitForReader).
    int appendBytes(const nanoseam::http::Request& req, bool paced);
    // A playlist or station pointer as text (empty on failure), stopped by mStop.
    mediafetch::Text fetchText(const std::string& url, bool playlistOnly);
    // Fetch-thread only: wait while there is plenty the reader has not come to yet (a film, a paused
    // channel), so that the file never holds more than a stretch of the stream. goneAt: when the server
    // will have dropped what is fetched next (missed()).
    void waitForReader(std::chrono::steady_clock::time_point goneAt = std::chrono::steady_clock::time_point::max());
    // Fetch-thread only: the pause after `failed` failed tries in a row, ended by mStop.
    void pauseBeforeTry(int failed);
    int64_t freeBytes() const;   // on the temp file's drive
    bool full() const { return mNoRoom || mProduced.load() > mCapBytes; }   // the stream ends (fetch-thread only)
    // Punch out consumed bytes behind the read frontier so a long radio session does not grow
    // the temp file on disk without bound (no-op unless directHint; fetch-thread only).
    void maybePunch();
    void setDone() { mDone.store(true); }

    std::string mUrl;
    int mWriteFd = -1;                  // append writer (fetcher thread)
    int mReadFd = -1;                   // pread reader (data-source callback)
    AMediaDataSource* mSource = nullptr;
    bool mDirectHint = false;           // audio radio: continuous stream + bounded disk
    bool mSound = false;                // the consumer plays only the sound
    bool mIsList = false;               // takeAsList()
    bool mNoRoom = false;               // the drive is full: the stream ends (fetch-thread only)
    int64_t mCapBytes = 0;              // stop a session at this many bytes (large for radio)

    std::atomic<int64_t> mProduced{0};    // bytes written + visible to readAt
    std::atomic<int64_t> mReadFrontier{0};// highest offset+len served by readAt (for hole-punch)
    std::atomic<int64_t> mWanted{0};      // highest offset+len asked for (waitForReader)
    std::atomic<int64_t> mPunchedTo{0};   // bytes already hole-punched (written by the fetch thread)
    std::atomic<bool> mMissed{false};     // missed()
    std::atomic<bool> mDone{false};     // no more bytes (VOD end / fatal / cap reached)
    std::atomic<bool> mStop{false};     // teardown requested
    std::thread mThread;
    bool mStarted = false;
};

} // namespace android

#endif // GAMMAOS_NANO_HLS_H
