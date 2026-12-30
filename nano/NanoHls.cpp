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

// The thread, the connections and the data source of NanoHls.h. What is fetched when, and the file that the
// reader has it from, are Rust: rust/crates/nano-core/src/hls.rs and hls/ring.rs.
#include "NanoHls.h"

#include "NanoMediaFetch.h"   // the requests and the HLS text rules (CU-MEDIA-APPS)
#include "platform/seams/Http.h"

#include <android/log.h>
#define HLOGW(...) __android_log_print(ANDROID_LOG_WARN, "GammaOSNano", __VA_ARGS__)

namespace android {

// How long a stream that played is asked for again while the network is away, and the first pause between
// two tries (hls.rs, RetryTimes).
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
      mHost([this](uint32_t which, nanoffi::In& in, nanoffi::Out& out) { answer(which, in, out); }, &mStop) {}

NanoHls::~NanoHls() {
    mStop.store(true);
    if (mThread.joinable()) mThread.join();
    if (mSource) { AMediaDataSource_delete(mSource); mSource = nullptr; }
}

bool NanoHls::start() {
    nanoffi::Object stream(nano_ffi_hls_new, nano_ffi_hls_free, &mHost, mUrl, mDirectHint, mSound, mIsList,
                           retryTimes().limit.count(), retryTimes().pause.count());
    const std::string failed = stream.call<std::string>(nano_ffi_hls_start, tempDir());
    if (!failed.empty()) { HLOGW("NanoHls: cannot create %s", failed.c_str()); return false; }
    mStream = std::move(stream);

    mSource = AMediaDataSource_new();
    AMediaDataSource_setUserdata(mSource, this);
    AMediaDataSource_setReadAt(mSource, hlsReadAt);
    AMediaDataSource_setGetSize(mSource, hlsGetSize);
    AMediaDataSource_setClose(mSource, hlsClose);

    mThread = std::thread([this] { mStream.fill(nano_ffi_hls_fetch, nullptr, 0); });
    return true;
}

ssize_t NanoHls::readAt(off64_t offset, void* buffer, size_t size) {
    return (ssize_t)mStream.fill(nano_ffi_hls_read, buffer, size, (int64_t)offset);
}

int64_t NanoHls::produced() const { return mStream ? mStream.fill(nano_ffi_hls_produced, nullptr, 0) : 0; }

int NanoHls::state() const { return mStream ? (int)mStream.fill(nano_ffi_hls_state, nullptr, 0) : 0; }

// On the fetch thread only.
void NanoHls::answer(uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
    const auto stopped = [this]() { return mStop.load(); };
    if (which == 4) {
        HLOGW("NanoHls: %s", in.take<std::string>().c_str());
        return;
    }
    const std::string url = in.take<std::string>();
    if (which == 1) {
        out(mediafetch::fetchText(url, stopped, /*playlistOnly=*/in.take<bool>()));
        return;
    }
    const auto range = in.take<mediafetch::ByteRange>();
    nanoseam::http::Request req = mediafetch::request(url, mediafetch::kIptvUserAgent, in.take<int>());
    req.rangeFirst = range.first;
    req.rangeLast = range.last;
    // An "ICY 200 OK" status line is read as body (--http0.9), and no ICY metadata is interleaved
    // with the audio (Icy-MetaData: 0).
    if (in.take<bool>()) mediafetch::askPlainIcy(&req);
    const bool paced = in.take<bool>();
    if (!nanoseam::http::urlAllowed(url)) { out(-1, false); return; }
    const nanoseam::http::ChunkFn onChunk = [this, paced](const char* data, size_t n) {
        const std::string_view piece = nanoffi::bytes(data, n);
        const int64_t goesOn = mStream.fill(nano_ffi_hls_write, nullptr, 0, piece, paced);
        if (goesOn < 0) HLOGW("NanoHls: no room for the stream, it ends here");
        return goesOn > 0;
    };
    const int code = mediafetch::exitCodeOf(nanoseam::http::stream(req, onChunk, -1, stopped));
    out(code, mediafetch::connectionLost(code));
}

} // namespace android
