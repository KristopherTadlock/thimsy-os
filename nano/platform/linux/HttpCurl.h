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

// The libcurl transport behind platform/seams/Http.h (CU-HTTP-SEAM), shared by Linux's Http.cpp and
// the host's fake (platform/host/Http.cpp), which differ only in the Transport they pass: Linux the
// image's CA bundle and persist.thimsy.net.proxy, the host loopback addresses only. Header-only
// because sources.txt's [linux] and [host] sections each list only their own folder's files.
//
// One easy handle per fetch (no shared connection cache: fetches are rare and on worker threads).
// The options follow the curl program's defaults where the two differ, so a fetch behaves as the
// same words did on Android: a "curl/<version>" User-Agent when none is given, up to 50 redirects
// with followRedirects, no compressed encodings asked for, an error page delivered as body.
#pragma once

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "platform/seams/Http.h"

namespace nanolinux {
namespace httpcurl {

using nanoseam::http::CancelFn;
using nanoseam::http::ChunkFn;
using nanoseam::http::ProgressFn;
using nanoseam::http::Request;
using nanoseam::http::Response;
using nanoseam::http::Status;

struct Transport {
    std::string proxy;          // libcurl's CURLOPT_PROXY; "" none (environment proxies ignored too)
    std::string caBundle;       // CURLOPT_CAINFO; "" libcurl's built-in default
    bool loopbackOnly = false;  // connect only to 127.0.0.0/8 and ::1 (the host's fake)
};

// The proxy key's value (persist.thimsy.net.proxy, NET-WIFI writes it) as libcurl's proxy URL:
// "host:port", "host" (port 8080, the port Android's proxy dialog suggests; CU-HTTP-SEAM-4) or a
// full "http://host:port". Blank: no proxy.
inline std::string proxyFromKey(const std::string& value) {
    size_t b = 0, e = value.size();
    while (b < e && (value[b] == ' ' || value[b] == '\t')) b++;
    while (e > b && (value[e - 1] == ' ' || value[e - 1] == '\t' || value[e - 1] == '\n' || value[e - 1] == '\r')) e--;
    std::string v = value.substr(b, e - b);
    if (v.empty()) return v;
    size_t hostStart = 0;
    const size_t scheme = v.find("://");
    if (scheme == std::string::npos) {
        v = "http://" + v;
        hostStart = 7;
    } else {
        hostStart = scheme + 3;
    }
    size_t hostEnd = v.find('/', hostStart);
    if (hostEnd == std::string::npos) hostEnd = v.size();
    const std::string hostPort = v.substr(hostStart, hostEnd - hostStart);
    bool hasPort;
    if (!hostPort.empty() && hostPort[0] == '[') {  // [v6] or [v6]:port
        const size_t rb = hostPort.find(']');
        hasPort = rb != std::string::npos && rb + 1 < hostPort.size() && hostPort[rb + 1] == ':';
    } else {
        hasPort = hostPort.find(':') != std::string::npos;
    }
    if (!hasPort && !hostPort.empty()) v.insert(hostEnd, ":8080");
    return v;
}

namespace detail {

struct Xfer {
    const ChunkFn* sink = nullptr;
    const CancelFn* cancel = nullptr;
    const ProgressFn* progress = nullptr;
    int64_t max = -1;
    int64_t got = 0;
    int64_t lastNow = -1;
    bool capped = false;
    bool cancelled = false;
    int httpCode = 0;
    std::vector<std::pair<std::string, std::string>> headers;
};

inline size_t onWrite(char* data, size_t size, size_t count, void* user) {
    Xfer& x = *static_cast<Xfer*>(user);
    const size_t n = size * count;
    if (x.cancel && *x.cancel && (*x.cancel)()) {
        x.cancelled = true;
        return 0;
    }
    size_t take = n;
    if (x.max >= 0 && x.got + static_cast<int64_t>(n) > x.max) {
        take = static_cast<size_t>(x.max - x.got);
        x.capped = true;
    }
    if (take > 0 && x.sink && *x.sink && !(*x.sink)(data, take)) {
        x.cancelled = true;
        return 0;
    }
    x.got += static_cast<int64_t>(take);
    return x.capped ? 0 : n;  // a short count stops the transfer (CURLE_WRITE_ERROR)
}

inline size_t onHeader(char* data, size_t size, size_t count, void* user) {
    Xfer& x = *static_cast<Xfer*>(user);
    const size_t n = size * count;
    nanoseam::http::addHeaderLine(std::string(data, n), &x.headers, &x.httpCode);
    return n;
}

inline int onProgress(void* user, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
    Xfer& x = *static_cast<Xfer*>(user);
    if (x.cancel && *x.cancel && (*x.cancel)()) {
        x.cancelled = true;
        return 1;  // CURLE_ABORTED_BY_CALLBACK
    }
    if (x.progress && *x.progress && static_cast<int64_t>(now) != x.lastNow) {
        x.lastNow = static_cast<int64_t>(now);
        (*x.progress)(x.lastNow, total > 0 ? static_cast<int64_t>(total) : -1);
    }
    return 0;
}

// The address in numeric form (getnameinfo: no lookup), so no sockaddr is read past its size.
inline bool loopbackAddress(const curl_sockaddr* a) {
    if (a->family != AF_INET && a->family != AF_INET6) return false;
    char host[NI_MAXHOST] = {0};
    if (getnameinfo(&a->addr, static_cast<socklen_t>(a->addrlen), host, sizeof host, nullptr, 0,
                    NI_NUMERICHOST) != 0) {
        return false;
    }
    const std::string h(host);
    return h.compare(0, 4, "127.") == 0 || h == "::1" || h.compare(0, 11, "::ffff:127.") == 0;
}

// CURLOPT_OPENSOCKETFUNCTION for Transport::loopbackOnly: every connection, redirects included,
// goes to a loopback address or is refused (CURLE_COULDNT_CONNECT).
inline curl_socket_t openLoopbackOnly(void*, curlsocktype, curl_sockaddr* a) {
    if (!loopbackAddress(a)) return CURL_SOCKET_BAD;
    return socket(a->family, a->socktype | SOCK_CLOEXEC, a->protocol);
}

inline void globalInit() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

inline const std::string& defaultUserAgent() {
    static const std::string ua = [] {
        const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
        return std::string("curl/") + (v && v->version ? v->version : "8");
    }();
    return ua;
}

}  // namespace detail

// One fetch: the body to `sink` (may be empty: headOnly), at most maxBytes (< 0: no cap). The
// response's status, codes, byte count and the final answer's headers.
inline Response perform(const Request& req, const Transport& t, const ChunkFn& sink, int64_t maxBytes,
                        const CancelFn& cancel, const ProgressFn& progress) {
    Response r;
    if (!nanoseam::http::urlAllowed(req.url) || req.timeoutSec < 0 ||
        (req.rangeFirst >= 0 && req.rangeLast >= 0 && req.rangeLast < req.rangeFirst)) {
        r.status = Status::BadRequest;
        return r;
    }
    detail::globalInit();
    CURL* h = curl_easy_init();
    if (h == nullptr) return r;  // Status::Network
    detail::Xfer x;
    x.sink = &sink;
    x.cancel = &cancel;
    x.progress = &progress;
    x.max = maxBytes;
    curl_slist* headers = nullptr;
    for (const std::string& line : req.headers) headers = curl_slist_append(headers, line.c_str());
    const std::string range = req.rangeFirst >= 0
            ? std::to_string(req.rangeFirst) + "-" + (req.rangeLast >= 0 ? std::to_string(req.rangeLast) : "")
            : std::string();

    curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, req.followRedirects ? 1L : 0L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 50L);
    curl_easy_setopt(h, CURLOPT_USERAGENT,
                     req.userAgent.empty() ? detail::defaultUserAgent().c_str() : req.userAgent.c_str());
    if (headers) curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers);
    if (req.timeoutSec > 0) curl_easy_setopt(h, CURLOPT_TIMEOUT, static_cast<long>(req.timeoutSec));
    curl_easy_setopt(h, CURLOPT_HTTP09_ALLOWED, req.acceptIcy ? 1L : 0L);
    if (!range.empty()) curl_easy_setopt(h, CURLOPT_RANGE, range.c_str());
    if (req.headOnly) curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, &detail::onWrite);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &x);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, &detail::onHeader);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &x);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, &detail::onProgress);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &x);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    if (!t.caBundle.empty()) curl_easy_setopt(h, CURLOPT_CAINFO, t.caBundle.c_str());
    curl_easy_setopt(h, CURLOPT_PROXY, t.proxy.c_str());  // "" also turns off http_proxy and friends
    if (!t.proxy.empty()) curl_easy_setopt(h, CURLOPT_NOPROXY, "localhost,127.0.0.1,::1");
    if (t.loopbackOnly) {
        curl_easy_setopt(h, CURLOPT_OPENSOCKETFUNCTION, &detail::openLoopbackOnly);
    }

    const CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
    curl_slist_free_all(headers);

    r.transportCode = static_cast<int>(rc);
    r.httpCode = code > 0 ? static_cast<int>(code) : x.httpCode;
    r.bytes = x.got;
    r.headers = std::move(x.headers);
    if (x.cancelled) {
        r.status = Status::Cancelled;
    } else if (x.capped) {
        r.status = Status::CapReached;
    } else if (rc != CURLE_OK) {
        r.status = nanoseam::http::statusForCurlCode(static_cast<int>(rc));
    } else {
        r.status = r.httpCode >= 400 ? Status::HttpError : Status::Ok;
    }
    return r;
}

inline Response get(const Request& req, const Transport& t, std::string* body, int64_t maxBytes,
                    const CancelFn& cancel) {
    if (body) body->clear();
    if (maxBytes < 0) {
        Response r;
        r.status = Status::BadRequest;
        return r;
    }
    std::string text;
    const ChunkFn sink = [&text](const char* d, size_t n) {
        text.append(d, n);
        return true;
    };
    Response r = perform(req, t, sink, maxBytes, cancel, ProgressFn());
    if (body) body->swap(text);
    return r;
}

inline Response stream(const Request& req, const Transport& t, const ChunkFn& onChunk, int64_t maxBytes,
                       const CancelFn& cancel) {
    if (req.headOnly || !onChunk) {
        Response r;
        r.status = Status::BadRequest;
        return r;
    }
    return perform(req, t, onChunk, maxBytes, cancel, ProgressFn());
}

// Writes `path`.part, then renames it over `path` only on Status::Ok (after an fsync, so a power cut
// leaves the old file or the whole new one). Any failure removes the part file and leaves `path`.
inline Response download(const Request& req, const Transport& t, const std::string& path,
                         const ProgressFn& progress, const CancelFn& cancel, int64_t maxBytes) {
    Response r;
    if (req.headOnly || path.empty() || !nanoseam::http::urlAllowed(req.url)) {
        r.status = Status::BadRequest;
        return r;
    }
    const std::string part = path + ".part";
    const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        r.status = Status::Io;
        return r;
    }
    bool ioError = false;
    const ChunkFn sink = [fd, &ioError](const char* d, size_t n) {
        while (n > 0) {
            const ssize_t w = write(fd, d, n);
            if (w < 0) {
                if (errno == EINTR) continue;
                ioError = true;
                return false;
            }
            d += w;
            n -= static_cast<size_t>(w);
        }
        return true;
    };
    r = perform(req, t, sink, maxBytes, cancel, progress);
    if (ioError) r.status = Status::Io;
    bool ok = r.ok();
    if (ok && fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (ok && rename(part.c_str(), path.c_str()) != 0) ok = false;
    if (!ok) {
        unlink(part.c_str());
        if (r.ok()) r.status = Status::Io;
        return r;
    }
    if (progress) progress(r.bytes, r.bytes);
    return r;
}

// Appends one line about a failed fetch to `log` ("" nothing): the status, the codes and the URL's
// scheme and host (a playlist URL the user typed may carry a token).
inline void logFailure(const std::string& log, const char* fn, const Request& req, const Response& r) {
    if (log.empty() || r.ok()) return;
    FILE* f = fopen(log.c_str(), "ae");
    if (f == nullptr) return;
    const size_t s = req.url.find("://");
    const size_t e = s == std::string::npos ? std::string::npos : req.url.find_first_of("/?#", s + 3);
    const std::string host = e == std::string::npos ? req.url.substr(0, 64) : req.url.substr(0, e);
    fprintf(f, "http: %s %s: %s (http %d, curl %d, %lld bytes)\n", fn, host.c_str(),
            nanoseam::http::statusName(r.status), r.httpCode, r.transportCode, static_cast<long long>(r.bytes));
    fclose(f);
}

}  // namespace httpcurl
}  // namespace nanolinux
