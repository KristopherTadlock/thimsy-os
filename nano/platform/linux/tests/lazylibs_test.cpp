/*
 * Copyright (C) 2026 The Thimsy OS Project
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

// The libraries thimsy-nano loads at their first use (lazy/LazyLib.h), linked as the image's Nano is, with
// --wrap for each function. Nothing is loaded before it is used; every kind of use works; and with each
// library missing on purpose the same uses say that they failed, with one line in the log, and never crash.
// http_test, archiverar_test and media_test are linked through the same wrappers (mk.d/startup-libs.mk).
//
// Each case runs in a process of its own, since a library once loaded, or found missing, stays so. dlopen is
// wrapped: it looks for a library named in gMissing in a folder that does not exist.

#include "lazy/LazyLib.h"

#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <functional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <android/imagedecoder.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <curl/curl.h>
#include <openssl/sha.h>

#include "NanoAc3.h"
#include "NanoArchive.h"
#include "NanoDigest.h"
#include "compat_test_util.h"
#include "platform/seams/Http.h"

using nanolinux::lazy::Lib;

namespace {
std::set<std::string>& gMissing() {
    static auto* s = new std::set<std::string>;
    return *s;
}
}  // namespace

extern "C" void* __real_dlopen(const char* name, int flags);
extern "C" void* __wrap_dlopen(const char* name, int flags) {
    if (name != nullptr && gMissing().count(name) != 0) return __real_dlopen((std::string("/nonexistent/") + name).c_str(), flags);
    return __real_dlopen(name, flags);
}

namespace {

// 8x8 pictures, the first (200, 40, 30) and a second frame (30, 40, 200); the GIF is imagedecoder_test's 2x2.
const uint8_t kJpeg[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01,
    0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04,
    0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0a, 0x07, 0x07, 0x06, 0x08, 0x0c, 0x0a, 0x0c,
    0x0c, 0x0b, 0x0a, 0x0b, 0x0b, 0x0d, 0x0e, 0x12, 0x10, 0x0d, 0x0e, 0x11, 0x0e, 0x0b, 0x0b, 0x10, 0x16, 0x10,
    0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0c, 0x0f, 0x17, 0x18, 0x16, 0x14, 0x18, 0x12, 0x14, 0x15, 0x14, 0xff,
    0xdb, 0x00, 0x43, 0x01, 0x03, 0x04, 0x04, 0x05, 0x04, 0x05, 0x09, 0x05, 0x05, 0x09, 0x14, 0x0d, 0x0b, 0x0d,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0xff, 0xc0, 0x00, 0x11,
    0x08, 0x00, 0x08, 0x00, 0x08, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
    0x15, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x07, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xc4, 0x00, 0x15, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x08, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xda, 0x00,
    0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0x89, 0x00, 0x2a, 0x5b, 0x0f, 0xff, 0xd9,
};
const uint8_t kWebp[] = {
    0x52, 0x49, 0x46, 0x46, 0x1e, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c, 0x11, 0x00,
    0x00, 0x00, 0x2f, 0x07, 0xc0, 0x01, 0x00, 0x07, 0x50, 0x94, 0x22, 0xd7, 0xa3, 0xff, 0x81, 0x88, 0xe8, 0x7f,
    0x00, 0x00,
};
const uint8_t kWebpTwoFrames[] = {
    0x52, 0x49, 0x46, 0x46, 0x88, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58, 0x0a, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00, 0x41, 0x4e, 0x49, 0x4d, 0x06, 0x00,
    0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x41, 0x4e, 0x4d, 0x46, 0x2a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00, 0x64, 0x00, 0x00, 0x02, 0x56, 0x50, 0x38, 0x4c,
    0x11, 0x00, 0x00, 0x00, 0x2f, 0x07, 0xc0, 0x01, 0x00, 0x07, 0x50, 0x94, 0x22, 0xd7, 0xa3, 0xff, 0x81, 0x88,
    0xe8, 0x7f, 0x00, 0x00, 0x41, 0x4e, 0x4d, 0x46, 0x2a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x07, 0x00, 0x00, 0x07, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x56, 0x50, 0x38, 0x4c, 0x11, 0x00, 0x00, 0x00,
    0x2f, 0x07, 0xc0, 0x01, 0x00, 0x07, 0x50, 0x94, 0x7a, 0x14, 0xb9, 0xff, 0x81, 0x88, 0xe8, 0x7f, 0x00, 0x00,
};
const uint8_t kAvif[] = {
    0x00, 0x00, 0x00, 0x20, 0x66, 0x74, 0x79, 0x70, 0x61, 0x76, 0x69, 0x66, 0x00, 0x00, 0x00, 0x00, 0x61, 0x76,
    0x69, 0x66, 0x6d, 0x69, 0x66, 0x31, 0x6d, 0x69, 0x61, 0x66, 0x4d, 0x41, 0x31, 0x41, 0x00, 0x00, 0x00, 0xf2,
    0x6d, 0x65, 0x74, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x68, 0x64, 0x6c, 0x72, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x69, 0x63, 0x74, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x6c, 0x69, 0x62, 0x61, 0x76, 0x69, 0x66, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x70, 0x69,
    0x74, 0x6d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x1e, 0x69, 0x6c, 0x6f, 0x63, 0x00, 0x00,
    0x00, 0x00, 0x44, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x1a, 0x00, 0x00,
    0x00, 0x1c, 0x00, 0x00, 0x00, 0x28, 0x69, 0x69, 0x6e, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x1a, 0x69, 0x6e, 0x66, 0x65, 0x02, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x61, 0x76, 0x30, 0x31,
    0x43, 0x6f, 0x6c, 0x6f, 0x72, 0x00, 0x00, 0x00, 0x00, 0x6a, 0x69, 0x70, 0x72, 0x70, 0x00, 0x00, 0x00, 0x4b,
    0x69, 0x70, 0x63, 0x6f, 0x00, 0x00, 0x00, 0x14, 0x69, 0x73, 0x70, 0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x10, 0x70, 0x69, 0x78, 0x69, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x08, 0x08, 0x08, 0x00, 0x00, 0x00, 0x0c, 0x61, 0x76, 0x31, 0x43, 0x81, 0x20, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x13, 0x63, 0x6f, 0x6c, 0x72, 0x6e, 0x63, 0x6c, 0x78, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x80, 0x00,
    0x00, 0x00, 0x17, 0x69, 0x70, 0x6d, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x04,
    0x01, 0x02, 0x83, 0x04, 0x00, 0x00, 0x00, 0x24, 0x6d, 0x64, 0x61, 0x74, 0x12, 0x00, 0x0a, 0x05, 0x38, 0x08,
    0xbf, 0x60, 0x90, 0x32, 0x11, 0x17, 0xc0, 0x09, 0x24, 0x92, 0x44, 0x00, 0x00, 0xb0, 0x13, 0x6a, 0xd7, 0x37,
    0x8b, 0x95, 0x43, 0xb8,
};
const uint8_t kGif[] = {
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x02, 0x00, 0x02, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00,
    0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45, 0x54, 0x53,
    0x43, 0x41, 0x50, 0x45, 0x32, 0x2e, 0x30, 0x03, 0x01, 0x00, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x00,
    0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x00, 0x02, 0x04,
    0x04, 0x43, 0x71, 0x05, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x14, 0x00, 0x03, 0x00, 0x2c, 0x01, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x4c, 0x01, 0x00, 0x3b,
};

struct Outcome {
    bool ended = false;   // the child came to its end: no crash, no sanitizer report
    std::string said;     // what the case returned
    std::string log;      // what it logged
};

// Runs `what` in a child with the libraries `missing` not to be found.
Outcome inChild(const std::set<std::string>& missing, const std::function<std::string()>& what) {
    Outcome out;
    const int said = memfd_create("said", 0), log = memfd_create("log", 0);
    fflush(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        gMissing() = missing;
        dup2(log, STDERR_FILENO);
        const std::string s = what();
        const bool ok = write(said, s.data(), s.size()) == (ssize_t)s.size();
        _exit(ok ? 0 : 1);
    }
    int status = -1;
    waitpid(pid, &status, 0);
    out.ended = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    for (auto [fd, to] : {std::make_pair(said, &out.said), std::make_pair(log, &out.log)}) {
        char buf[4096];
        lseek(fd, 0, SEEK_SET);
        for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) to->append(buf, (size_t)n);
        close(fd);
    }
    return out;
}

int count(const std::string& in, const std::string& what) {
    int n = 0;
    for (size_t at = in.find(what); at != std::string::npos; at = in.find(what, at + what.size())) n++;
    return n;
}

// The lazy libraries that are in this process's memory, by the names the build found.
const std::vector<const char*>& allNames() {
    static const std::vector<const char*> v = {
        NANO_LAZY_SONAME_CURL, NANO_LAZY_SONAME_CRYPTO, NANO_LAZY_SONAME_ARCHIVE, NANO_LAZY_SONAME_AVUTIL,
        NANO_LAZY_SONAME_SWRESAMPLE, NANO_LAZY_SONAME_SWSCALE, NANO_LAZY_SONAME_AVCODEC, NANO_LAZY_SONAME_AVFORMAT,
        NANO_LAZY_SONAME_JPEG, NANO_LAZY_SONAME_WEBP, NANO_LAZY_SONAME_WEBPDEMUX, NANO_LAZY_SONAME_GIF,
        NANO_LAZY_SONAME_AVIF};
    return v;
}
std::string loaded() {
    const std::string maps = compat_test::readFile("/proc/self/maps");   // the file's own name is longer: libgif.so.7.2.0
    std::string s;
    for (const char* n : allNames())
        if (maps.find(std::string("/") + n) != std::string::npos) s += std::string(n) + " ";
    return s;
}

// --- what a user does with each library ----------------------------------------------------------

// "ok" when the picture's frame `frame` decodes and its first pixel is mostly `channel`.
std::string picture(const uint8_t* d, size_t n, int frame, int channel) {
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromBuffer(d, n, &dec) != ANDROID_IMAGE_DECODER_SUCCESS) return "refused";
    std::string r = "ok";
    const AImageDecoderHeaderInfo* h = AImageDecoder_getHeaderInfo(dec);
    const size_t stride = AImageDecoder_getMinimumStride(dec);
    std::vector<uint8_t> px(stride * (size_t)AImageDecoderHeaderInfo_getHeight(h));
    for (int i = 0; r == "ok" && i <= frame; i++) {
        if (i > 0 && AImageDecoder_advanceFrame(dec) != ANDROID_IMAGE_DECODER_SUCCESS) r = "no next frame";
        else if (AImageDecoder_decodeImage(dec, px.data(), stride, px.size()) != ANDROID_IMAGE_DECODER_SUCCESS) r = "refused";
    }
    AImageDecoder_delete(dec);
    if (r == "ok" && px[(size_t)channel] < 150) r = "wrong colour";
    return r;
}
std::string jpeg() { return picture(kJpeg, sizeof kJpeg, 0, 0); }
std::string webp() { return picture(kWebp, sizeof kWebp, 0, 0); }
std::string webpTwoFrames() { return picture(kWebpTwoFrames, sizeof kWebpTwoFrames, 1, 2); }
std::string gif() { return picture(kGif, sizeof kGif, 0, 0); }
std::string avif() { return picture(kAvif, sizeof kAvif, 0, 0); }

std::string digest() {
    const std::string md5 = [] {
        android::nanodigest::Digest d(EVP_md5());
        d.update("abc", 3);
        return android::nanodigest::toHex(d.finish());
    }();
    unsigned char sha[SHA_DIGEST_LENGTH];
    memset(sha, 0x55, sizeof sha);
    SHA1(reinterpret_cast<const unsigned char*>("abc"), 3, sha);
    if (md5 == "900150983cd24fb0d6963f7d28e17f72" && sha[0] == 0xa9 && sha[19] == 0x9d) return "ok";
    return md5.empty() && sha[0] == 0 && sha[19] == 0 ? "refused" : "wrong digest";
}

// Nothing listens on port 1: with libcurl the server refuses, without it the fetch cannot start.
std::string fetch() {
    nanoseam::http::Request req;
    req.url = "http://127.0.0.1:1/x";
    std::string body;
    const nanoseam::http::Response r = nanoseam::http::get(req, &body, 1000);
    if (r.ok() || !body.empty()) return "a body from nowhere";
    return r.transportCode == CURLE_COULDNT_CONNECT ? "ok" : "refused";
}

std::string comic() {
    std::vector<nanoarc::rar::Item> items;
    nanoarc::Err err = nanoarc::Err::None;
    nanoarc::rar::Reader* r = nanoarc::rar::open(std::string(PDF_TEST_FIXTURES) + "/archive/comic.cbr", &items, &err);
    std::vector<uint8_t> page;
    const bool ok = r != nullptr && items.size() == 5 && nanoarc::rar::load(r, 0, 72, &page) == nanoarc::Err::None;
    nanoarc::rar::close(r);
    if (ok) return "ok";
    return r == nullptr && err != nanoarc::Err::None ? "refused" : "wrong";
}

// A quarter of a second of 8 kHz stereo sound, 16 bits: through the demuxer, the decoder and the resampler.
std::string sound() {
    std::vector<uint8_t> v;
    auto text = [&](const char* s) { v.insert(v.end(), s, s + 4); };
    auto le = [&](uint32_t x, int n) {
        for (int i = 0; i < n; i++) v.push_back((uint8_t)(x >> (8 * i)));
    };
    const uint32_t bytes = 8000;
    text("RIFF"), le(36 + bytes, 4), text("WAVE"), text("fmt "), le(16, 4), le(1, 2), le(2, 2), le(8000, 4);
    le(32000, 4), le(4, 2), le(16, 2), text("data"), le(bytes, 4);
    v.resize(v.size() + bytes, 1);
    const int fd = memfd_create("wav", 0);
    if (write(fd, v.data(), v.size()) != (ssize_t)v.size()) return "no file";
    std::string r = "refused";
    AMediaExtractor* ex = AMediaExtractor_new();
    if (ex != nullptr && AMediaExtractor_setDataSourceFd(ex, fd, 0, (off64_t)v.size()) == AMEDIA_OK &&
        AMediaExtractor_getTrackCount(ex) == 1) {
        AMediaExtractor_selectTrack(ex, 0);
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, 0);
        const char* mime = "";
        AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime);
        AMediaCodec* c = AMediaCodec_createDecoderByType(mime);
        size_t got = 0;
        if (c != nullptr && AMediaCodec_configure(c, f, nullptr, nullptr, 0) == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK) {
            bool in = true;
            for (int i = 0; i < 500; i++) {
                if (const ssize_t b = in ? AMediaCodec_dequeueInputBuffer(c, 2000) : -1; b >= 0) {
                    size_t cap = 0;
                    uint8_t* to = AMediaCodec_getInputBuffer(c, (size_t)b, &cap);
                    const ssize_t n = AMediaExtractor_readSampleData(ex, to, cap);
                    in = n >= 0;
                    AMediaCodec_queueInputBuffer(c, (size_t)b, 0, in ? (size_t)n : 0, 0,
                                                 in ? 0 : AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    if (in) AMediaExtractor_advance(ex);
                }
                AMediaCodecBufferInfo info;
                const ssize_t o = AMediaCodec_dequeueOutputBuffer(c, &info, 2000);
                if (o < 0) continue;
                got += (size_t)info.size;
                AMediaCodec_releaseOutputBuffer(c, (size_t)o, false);
                if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) break;
            }
            AMediaCodec_stop(c);
        }
        if (c != nullptr) AMediaCodec_delete(c);
        AMediaFormat_delete(f);
        if (got > 0) r = got == bytes ? "ok" : "a part only";
    }
    AMediaExtractor_delete(ex);
    close(fd);
    return r;
}

// Everything, twice: the second time finds what the first found.
std::string everything() {
    std::string s;
    for (int i = 0; i < 2; i++)
        s += "jpeg " + jpeg() + ", webp " + webp() + ", webp two " + webpTwoFrames() + ", gif " + gif() + ", avif " + avif() +
             ", digest " + digest() + ", fetch " + fetch() + ", comic " + comic() + ", sound " + sound() + "\n";
    return s;
}
std::string expected(const std::set<std::string>& refused) {
    std::string line;
    for (const char* n : {"jpeg", "webp", "webp two", "gif", "avif", "digest", "fetch", "comic", "sound"})
        line += std::string(line.empty() ? "" : ", ") + n + (refused.count(n) != 0 ? " refused" : " ok");
    return line + "\n" + line + "\n";
}

}  // namespace

TEST(LazyLibs, NothingIsLoadedAtTheStart) {
    EXPECT_EQ(loaded(), "");
}

TEST(LazyLibs, EveryUseWorksAsBefore) {
    const Outcome o = inChild({}, everything);
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, expected({}));
    EXPECT_EQ(count(o.log, "cannot be loaded"), 0) << o.log;
}

TEST(LazyLibs, AUseLoadsItsOwnLibraryOnly) {
    const Outcome o = inChild({}, [] {
        const std::string first = jpeg();
        return first + " " + loaded();
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, std::string("ok ") + NANO_LAZY_SONAME_JPEG + " ");
}

// Each library missing on purpose: what needs it says no, the rest works, one line in the log, no crash.
TEST(LazyLibs, AMissingLibraryIsAMessageNotACrash) {
    const struct { const char* name; std::set<std::string> refused; } cases[] = {
        {NANO_LAZY_SONAME_JPEG, {"jpeg"}},
        {NANO_LAZY_SONAME_WEBP, {"webp"}},
        {NANO_LAZY_SONAME_WEBPDEMUX, {"webp two"}},
        {NANO_LAZY_SONAME_GIF, {"gif"}},
        {NANO_LAZY_SONAME_AVIF, {"avif"}},
        {NANO_LAZY_SONAME_CRYPTO, {"digest"}},
        {NANO_LAZY_SONAME_CURL, {"fetch"}},
        {NANO_LAZY_SONAME_ARCHIVE, {"comic"}},
        {NANO_LAZY_SONAME_AVUTIL, {"sound"}},
        {NANO_LAZY_SONAME_SWRESAMPLE, {"sound"}},
        {NANO_LAZY_SONAME_AVCODEC, {"sound"}},
        {NANO_LAZY_SONAME_AVFORMAT, {"sound"}},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.name);
        const Outcome o = inChild({c.name}, everything);
        EXPECT_TRUE(o.ended) << o.log;
        EXPECT_EQ(o.said, expected(c.refused));
        EXPECT_EQ(count(o.log, std::string(c.name) + " cannot be loaded"), 1) << o.log;
        EXPECT_EQ(count(o.log, "cannot be loaded"), 1) << o.log;
    }
}

TEST(LazyLibs, WithNoneOfThemNothingCrashes) {
    const Outcome o = inChild({allNames().begin(), allNames().end()}, everything);
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, expected({"jpeg", "webp", "webp two", "gif", "avif", "digest", "fetch", "comic", "sound"}));
}

// NanoAc3 (Dolby sound) has its own way into libavcodec.
TEST(LazyLibs, Ac3WithoutADecoderDoesNotStart) {
    for (const char* name : {NANO_LAZY_SONAME_AVCODEC, NANO_LAZY_SONAME_AVUTIL}) {
        SCOPED_TRACE(name);
        const Outcome o = inChild({name}, [] {
            android::NanoAc3 ac3;
            const bool ready = ac3.init();
            const uint8_t junk[64] = {0x0b, 0x77};
            std::vector<int16_t> pcm;
            int rate = 0;
            ac3.decode(junk, sizeof junk, pcm, rate);
            ac3.reset();
            ac3.free();
            return std::string(ready ? "ready" : "refused") + (pcm.empty() ? "" : " with sound");
        });
        EXPECT_TRUE(o.ended) << o.log;
        EXPECT_EQ(o.said, "refused");
    }
}

// The page lock's thread loads them all once the menu is up.
TEST(LazyLibs, LoadAllLoadsEveryOne) {
    std::string all;
    for (const char* n : allNames()) all += std::string(n) + " ";
    Outcome o = inChild({}, [] {
        const std::string missing = std::to_string(nanolinux::lazy::loadAll());
        return missing + " " + loaded();
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, "0 " + all);
    o = inChild({NANO_LAZY_SONAME_GIF}, [] {
        const std::string missing = std::to_string(nanolinux::lazy::loadAll());
        return missing + " " + gif() + " " + jpeg();
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, "1 refused ok");
    EXPECT_EQ(count(o.log, "cannot be loaded"), 1) << o.log;
}

// CU-MENU-MEMORY-1: read ahead with what they need themselves, and still not loaded.
TEST(LazyLibs, ReadAheadFindsWhatTheyNeedToo) {
    const Outcome o = inChild({}, [] {
        std::string dir;   // of this machine's libraries: where libc is
        dl_iterate_phdr([](dl_phdr_info* i, size_t, void* to) {
            const std::string name = i->dlpi_name;
            if (name.find("/libc.so") != std::string::npos) *static_cast<std::string*>(to) = name.substr(0, name.rfind('/'));
            return 0;
        }, &dir);
        const int found = nanolinux::lazy::readAheadAll(dir.c_str());
        return std::string(found > (int)allNames().size() ? "more" : "only them") + " " + loaded();
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, "more ");
    EXPECT_EQ(nanolinux::lazy::readAheadAll("/nonexistent"), 0);
}

TEST(LazyLibs, AFunctionTheLibraryLacksIsNullAndSaidOnce) {
    const Outcome o = inChild({}, [] {
        const bool a = nanolinux::lazy::find(Lib::gif, "nano_no_such_function") == nullptr;
        const bool b = nanolinux::lazy::find(Lib::gif, "nano_no_such_function") == nullptr;
        return std::string(a && b ? "null" : "found") + " " + gif();
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, "null ok");
    EXPECT_EQ(count(o.log, "has no nano_no_such_function"), 1) << o.log;
}

TEST(LazyLibs, ManyThreadsAtOnce) {
    const Outcome o = inChild({}, [] {
        std::vector<std::thread> t;
        std::vector<std::string> r(8);
        for (size_t i = 0; i < r.size(); i++)
            t.emplace_back([&r, i] { r[i] = i % 2 != 0 ? std::to_string(nanolinux::lazy::loadAll()) : digest() + webp() + sound(); });
        for (auto& x : t) x.join();
        std::string s;
        for (auto& x : r) s += x + " ";
        return s;
    });
    EXPECT_TRUE(o.ended) << o.log;
    EXPECT_EQ(o.said, "okokok 0 okokok 0 okokok 0 okokok 0 ");
}
