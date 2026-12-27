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

// The host's Http (platform/seams/Http.h; CU-HTTP-SEAM): Linux's libcurl transport (HttpCurl.h),
// held to loopback addresses, so a headless run never reaches the internet:
//
//   - a URL whose host is localhost, 127.x.x.x or [::1] is fetched as it is (a scenario's own
//     fixture server, its TLS port included);
//   - any other URL goes to the local fixture server named by THIMSY_HTTP_FIXTURE (its origin, such
//     as http://127.0.0.1:8765): https://gitlab.com/a/b?c becomes <origin>/gitlab.com/a/b?c, which
//     nano/test/host/fixtures/http/http_fixture.py serves from <root>/gitlab.com/a/b;
//   - without THIMSY_HTTP_FIXTURE such a URL fails at once (Status::Network, curl code 7);
//   - every connection, redirects included, is refused unless it goes to a loopback address.
//
// No proxy and no CA bundle of the image (libcurl's default). Each fetch is logged as an event:
// {"ev":"http","fn":"get"|"stream"|"download","url":...,"to":...,"status":...,"code":N,"bytes":N}.

#include "platform/seams/Http.h"

#include <stdlib.h>

#include <string>

#include "HostControl.h"
#include "platform/linux/HttpCurl.h"

namespace nanoseam {
namespace http {

namespace {

constexpr const char* kFixtureEnv = "THIMSY_HTTP_FIXTURE";
constexpr int kCouldNotConnect = 7;  // CURLE_COULDNT_CONNECT

nanolinux::httpcurl::Transport transport() {
    nanolinux::httpcurl::Transport t;
    t.loopbackOnly = true;
    return t;
}

// localhost, a 127.x.x.x address (digits and dots only: 127.example.com is a name) or [::1].
bool loopbackHost(const std::string& host) {
    return host == "localhost" || host == "[::1]" ||
           (host.compare(0, 4, "127.") == 0 && host.find_first_not_of("0123456789.") == std::string::npos);
}

}  // namespace

// The URL the fake fetches for `url`, or "" when it may not fetch it. Not static: fake_http_test
// checks the rewrite.
std::string hostFetchTarget(const std::string& url) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return std::string();
    const size_t a = s + 3;
    const size_t e = url.find_first_of("/?#", a);
    std::string authority = url.substr(a, e == std::string::npos ? std::string::npos : e - a);
    std::string rest = e == std::string::npos ? std::string("/") : url.substr(e);
    if (rest[0] != '/') rest = "/" + rest;
    const size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);  // no user:password@ forwarded
    if (authority.empty()) return std::string();
    std::string host = authority;
    if (host[0] == '[') {
        const size_t rb = host.find(']');
        if (rb != std::string::npos) host = host.substr(0, rb + 1);
    } else {
        const size_t colon = host.find(':');
        if (colon != std::string::npos) host = host.substr(0, colon);
    }
    if (loopbackHost(host)) return url;
    const char* fixture = getenv(kFixtureEnv);
    if (fixture == nullptr || *fixture == '\0') return std::string();
    std::string origin(fixture);
    while (!origin.empty() && origin.back() == '/') origin.pop_back();
    return origin + "/" + authority + rest;
}

namespace {

void record(const char* fn, const Request& req, const std::string& to, const Response& r) {
    nanohost::event("http", "\"fn\":" + nanohost::jsonQuote(fn) + ",\"url\":" + nanohost::jsonQuote(req.url) +
                                    ",\"to\":" + nanohost::jsonQuote(to) + ",\"status\":" +
                                    nanohost::jsonQuote(statusName(r.status)) + ",\"code\":" +
                                    std::to_string(r.httpCode) + ",\"bytes\":" + std::to_string(r.bytes));
    nanolinux::httpcurl::logFailure(req.diagLog, fn, req, r);
}

// The request with its URL rewritten, or false with *r the refusal.
bool prepare(const Request& req, Request* out, Response* r) {
    if (!requestAllowed(req)) {
        r->status = Status::BadRequest;
        return false;
    }
    *out = req;
    out->url = hostFetchTarget(req.url);
    if (out->url.empty()) {
        r->status = Status::Network;
        r->transportCode = kCouldNotConnect;
        return false;
    }
    return true;
}

}  // namespace

Response get(const Request& req, std::string* body, int64_t maxBytes, const CancelFn& cancel) {
    Request q;
    Response r;
    if (prepare(req, &q, &r)) {
        r = nanolinux::httpcurl::get(q, transport(), body, maxBytes, cancel);
        if (r.finalUrl == q.url) r.finalUrl = req.url;   // no redirect: the caller's name for it
    } else if (body) {
        body->clear();
    }
    record("get", req, q.url, r);
    return r;
}

Response stream(const Request& req, const ChunkFn& onChunk, int64_t maxBytes, const CancelFn& cancel) {
    Request q;
    Response r;
    if (prepare(req, &q, &r)) r = nanolinux::httpcurl::stream(q, transport(), onChunk, maxBytes, cancel);
    record("stream", req, q.url, r);
    return r;
}

Response download(const Request& req, const std::string& path, const ProgressFn& progress,
                  const CancelFn& cancel, int64_t maxBytes) {
    Request q;
    Response r;
    if (prepare(req, &q, &r)) {
        r = nanolinux::httpcurl::download(q, transport(), path, progress, cancel, maxBytes);
    }
    record("download", req, q.url, r);
    return r;
}

}  // namespace http
}  // namespace nanoseam
