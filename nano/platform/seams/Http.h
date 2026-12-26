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

// Http: Nano's HTTP and HTTPS fetches (OA-4 migration step 4, docs/linux/ARCHITECTURE-AUDIT.md;
// CU-HTTP-SEAM, docs/linux/IMPLEMENTATION.md B.11). Three ways to fetch, all blocking:
//
//   get       the body into memory, with a byte cap the caller must give (lists, playlists, JSON);
//   stream    the body in chunks to a callback, with an optional cap (HLS segments, endless radio);
//   download  the body into a file, replaced only when the whole body arrived (theme zips, lists).
//
// Every function blocks until the transfer ends: call it from a worker thread, never from the
// render or input thread. Nothing here runs per frame, and nothing is read while no fetch runs.
//
// Each platform:
//   Android (platform/firmware/Http.cpp): the commands Nano ran before, with the same program and
//     the same arguments (and -g, so [] and {} in a URL are sent as they are): /system/bin/curl
//     for get and stream and for a download, and /system/bin/gammaos-net download for a download
//     with Request::systemNetwork. The proxy is the system's (gammaos-net follows the Wi-Fi
//     network's proxy; curl uses none).
//   Linux (platform/linux/Http.cpp): libcurl, TLS verified against the image's CA bundle, the
//     proxy from persist.thimsy.net.proxy (read at each fetch's start).
//   Host (platform/host/Http.cpp): libcurl to loopback addresses only. A URL to any other host is
//     sent to the local fixture server named by THIMSY_HTTP_FIXTURE, or fails (Status::Network).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace nanoseam {
namespace http {

// Longest URL accepted (Nano's fetch sites refused 4000 and more before the seam).
constexpr size_t kMaxUrlLength = 4000;

enum class Status {
    Ok,          // the transfer completed; the answer was below 400 (Android: see httpCode)
    Cancelled,   // the cancel callback or the chunk callback asked to stop
    CapReached,  // more body than the cap: what fitted under the cap was delivered
    HttpError,   // the server answered 400 or more (the body was still delivered, as curl does)
    Timeout,     // Request::timeoutSec passed
    Tls,         // the TLS handshake or the certificate check failed
    Network,     // name lookup, connect, reset, proxy, or a protocol error
    BadRequest,  // the URL or an argument was refused before anything was sent
    Io,          // the local file could not be written or put in place
};

struct Request {
    std::string url;                   // http:// or https:// only (urlAllowed)
    std::string userAgent;             // "" sends the curl program's default ("curl/<version>")
    std::vector<std::string> headers;  // extra request headers, "Name: value"
    int timeoutSec = 30;               // the whole transfer (curl --max-time); 0: no limit
    bool followRedirects = true;       // follow 3xx answers (curl -L)
    bool acceptIcy = false;            // a Shoutcast "ICY 200 OK" answer is read as body (curl --http0.9)
    int64_t rangeFirst = -1;           // >= 0: ask for bytes rangeFirst..rangeLast (curl -r)
    int64_t rangeLast = -1;            // -1 with rangeFirst >= 0: to the end
    bool headOnly = false;             // HEAD: no body, Response::headers filled (get only)
    // An answer of 400 or more brings no body and is Status::HttpError on every build (curl -f), so a
    // server's error page is never taken for what was asked.
    bool failOnError = false;
    bool wantFinalUrl = false;         // fill Response::finalUrl (get only)
    // Android: a download goes through the system's network helper (gammaos-net), which uses the
    // validated network and the Wi-Fi proxy. Linux and the host: no difference. download only.
    bool systemNetwork = false;
    // A file the transfer's diagnostics are appended to ("" none). Android: the helper programs'
    // output; Linux and the host: one line for a failed transfer.
    std::string diagLog;
};

struct Response {
    Status status = Status::Network;
    // The last answer's status code; 0 when there was none. Android knows it only for headOnly
    // (curl prints the status line); its other fetches report 0, and an error page counts as Ok,
    // as the curl program without --fail does. Callers check the content, as they did before.
    int httpCode = 0;
    // The transport's own code: libcurl's CURLcode on Linux and the host, the program's exit
    // status on Android (-1 when it did not exit normally). curl's exit codes and CURLcode share
    // their numbers.
    int transportCode = -1;
    int64_t bytes = 0;  // body bytes delivered to the caller (written, for a download)
    // With Request::wantFinalUrl: the address that answered, after every redirect. "" when it is not
    // known (Android: a fetch that was stopped).
    std::string finalUrl;
    // The final answer's headers, in order (names as sent). Linux and the host fill them for every
    // fetch, Android for headOnly only.
    std::vector<std::pair<std::string, std::string>> headers;

    bool ok() const { return status == Status::Ok; }
    // The first header named `name` (case-insensitive), or "".
    std::string header(const std::string& name) const;
};

// true: stop the transfer now. Polled at least every 250 ms on Android and on every progress tick
// of libcurl (about once a second while nothing arrives, more often while data flows).
using CancelFn = std::function<bool()>;
// A piece of the body. Return false to stop (Status::Cancelled).
using ChunkFn = std::function<bool(const char* data, size_t len)>;
// Bytes received so far and the total, -1 when the server did not say. Called on the fetching
// thread; keep it short (store into an atomic).
using ProgressFn = std::function<void(int64_t done, int64_t total)>;

// The body into *body (replaced). maxBytes must be >= 0: a longer body stops at maxBytes with
// Status::CapReached. With headOnly the body stays empty and Response::headers is filled. *body grows
// as the bytes arrive and `cancel` runs on the same thread, so it may look at what is there so far.
Response get(const Request& req, std::string* body, int64_t maxBytes, const CancelFn& cancel = {});

// The body to onChunk, piece by piece. maxBytes < 0: no cap; otherwise at most maxBytes are
// delivered, then Status::CapReached.
Response stream(const Request& req, const ChunkFn& onChunk, int64_t maxBytes,
                const CancelFn& cancel = {});

// The body into the file `path`. Linux and the host write `path`.part and rename it over `path`
// only on Status::Ok; on any failure `path` is left as it was and the part file removed. Android
// writes as its programs do: curl -o writes `path` itself, and on a cancel or a cap Nano removes
// `path`; gammaos-net download (systemNetwork) writes `path`.part and renames it, and on a cancel
// or a cap Nano removes only the part file, so the old `path` stays. maxBytes < 0: no cap.
Response download(const Request& req, const std::string& path, const ProgressFn& progress = {},
                  const CancelFn& cancel = {}, int64_t maxBytes = -1);

// --- shared rules (the same on every platform) ---------------------------------------------------

// A URL the seam accepts: http:// or https:// (lower case, as before), shorter than kMaxUrlLength,
// with no single quote and no control character. The quote rule is the shell quoting's of the
// fetch sites before the seam; keeping it keeps the URLs both builds accept the same.
inline bool urlAllowed(const std::string& url) {
    if (url.empty() || url.size() >= kMaxUrlLength) return false;
    if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) return false;
    for (char c : url) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '\'' || u < 0x20 || u == 0x7f) return false;
    }
    return true;
}

// A request the seam accepts on every build: urlAllowed, a timeout of 0 or more, and a range whose
// last byte is not before its first. Checked before anything is sent, so a request Linux refuses is
// not fetched on Android (OA-72).
inline bool requestAllowed(const Request& r) {
    return urlAllowed(r.url) && r.timeoutSec >= 0 &&
           !(r.rangeFirst >= 0 && r.rangeLast >= 0 && r.rangeLast < r.rangeFirst);
}

// The status for a curl exit code or a CURLcode (the same numbers), when nothing else decided it.
inline Status statusForCurlCode(int code) {
    switch (code) {
        case 0:
            return Status::Ok;
        case 3:  // URL malformed
            return Status::BadRequest;
        case 22:  // 400 or more, with failOnError
            return Status::HttpError;
        case 23:  // write error: the receiving side refused the data
            return Status::Io;
        case 28:  // operation timed out
            return Status::Timeout;
        case 42:  // aborted by a callback
            return Status::Cancelled;
        case 63:  // maximum file size exceeded
            return Status::CapReached;
        case 35:  // SSL connect error
        case 53:  // SSL engine not found
        case 54:  // SSL engine set failed
        case 58:  // local certificate problem
        case 59:  // SSL cipher
        case 60:  // peer certificate failed verification
        case 64:  // use SSL failed
        case 66:  // SSL engine init failed
        case 77:  // CA bundle unreadable
        case 80:  // SSL shutdown failed
        case 82:  // CRL file unreadable
        case 83:  // issuer check failed
        case 90:  // pinned public key mismatch
        case 91:  // invalid certificate status
        case 98:  // client certificate required
            return Status::Tls;
        default:
            return Status::Network;
    }
}

inline const char* statusName(Status s) {
    switch (s) {
        case Status::Ok: return "ok";
        case Status::Cancelled: return "cancelled";
        case Status::CapReached: return "cap";
        case Status::HttpError: return "http-error";
        case Status::Timeout: return "timeout";
        case Status::Tls: return "tls";
        case Status::Network: return "network";
        case Status::BadRequest: return "bad-request";
        case Status::Io: return "io";
    }
    return "?";
}

inline std::string Response::header(const std::string& name) const {
    for (const auto& h : headers) {
        if (h.first.size() != name.size()) continue;
        bool same = true;
        for (size_t i = 0; i < name.size() && same; i++) {
            char a = h.first[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            same = a == b;
        }
        if (same) return h.second;
    }
    return std::string();
}

// A URL's scheme and host, for a log line: a URL the user typed may carry a user name, a password or
// a token.
inline std::string urlForLog(const std::string& url) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return "?";
    const std::string rest = url.substr(s + 3, url.find_first_of("/?#", s + 3) - (s + 3));
    const size_t at = rest.rfind('@');
    return url.substr(0, s + 3) + (at == std::string::npos ? rest : rest.substr(at + 1));
}

// Adds one header line (a raw line of the answer, CR LF stripped or not) to *headers: a status line
// ("HTTP/1.1 200 OK", "ICY 200 OK") starts a new answer (the earlier one was a redirect or a 100)
// and sets *httpCode; a blank line is ignored; "Name: value" is added with the value trimmed.
inline void addHeaderLine(std::string line, std::vector<std::pair<std::string, std::string>>* headers,
                          int* httpCode) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) return;
    if (line.compare(0, 5, "HTTP/") == 0 || line.compare(0, 4, "ICY ") == 0) {
        headers->clear();
        const size_t sp = line.find(' ');
        int code = 0;
        for (size_t i = sp == std::string::npos ? line.size() : sp + 1;
             i < line.size() && line[i] >= '0' && line[i] <= '9' && code < 1000; i++) {
            code = code * 10 + (line[i] - '0');
        }
        if (httpCode) *httpCode = code;
        return;
    }
    const size_t colon = line.find(':');
    if (colon == std::string::npos || colon == 0) return;
    size_t v = colon + 1;
    while (v < line.size() && (line[v] == ' ' || line[v] == '\t')) v++;
    size_t e = line.size();
    while (e > v && (line[e - 1] == ' ' || line[e - 1] == '\t')) e--;
    headers->emplace_back(line.substr(0, colon), line.substr(v, e - v));
}

}  // namespace http
}  // namespace nanoseam
