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
// extractor + HW codecs decode the stream exactly as for a local .ts). What is fetched when, and
// the file, are Rust (rust/crates/nano-core/src/hls.rs, hls/ring.rs); here are the thread, the
// connections and the data source.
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

#include "NanoFfiCall.h"

namespace android {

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
    int64_t produced() const;
    // Nothing more will come: the end, or a dead address.
    bool finished() const { return state() & 1; }
    // A live channel went on without the reader: the fetcher waited for it (a long pause) until the next
    // segment had left the server's list. What comes after the bytes at hand is from later on.
    bool missed() const { return state() & 2; }

    // The folder of the temp files (default /data/system). For the host tests; set it before start().
    static void setTempDir(const std::string& dir);
    // How long a stream is asked for again while the network is away, and the first pause between two
    // tries (2 minutes, 1 s). For the host tests; set them before start().
    static void setRetryTimes(std::chrono::milliseconds limit, std::chrono::milliseconds pause);

    // Internal (public for the C data-source trampolines). Do not call from app code.
    ssize_t readAt(off64_t offset, void* buffer, size_t size);
    ssize_t getSize() { return -1; }   // unknown / streaming

private:
    // What Rust asks while it fetches: an address as text, one streamed into the file, a line for the log.
    void answer(uint32_t which, nanoffi::In& in, nanoffi::Out& out);
    int state() const;

    std::string mUrl;
    AMediaDataSource* mSource = nullptr;
    bool mDirectHint = false;           // audio radio: continuous stream + bounded disk
    bool mSound = false;                // the consumer plays only the sound
    bool mIsList = false;               // takeAsList()
    std::atomic<bool> mStop{false};     // teardown requested
    nanoffi::Host mHost;                // answer(), stopped by mStop
    nanoffi::Object mStream;            // from start() on; the fetch thread and the readers are in it at once
    std::thread mThread;
};

} // namespace android

#endif // GAMMAOS_NANO_HLS_H
