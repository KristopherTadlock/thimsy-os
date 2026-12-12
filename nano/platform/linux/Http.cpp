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

// Linux's Http (platform/seams/Http.h; CU-HTTP-SEAM): libcurl, the library the image already links
// for the scraper (there is no curl program on the image, and ShellGate refuses one). TLS is
// verified against the image's CA bundle (Buildroot's ca-certificates); the proxy is
// persist.thimsy.net.proxy, which NET-WIFI's Internet Connection wizard writes, read when each fetch
// starts (never per frame: a fetch is a user's action on a worker thread). Request::systemNetwork
// makes no difference here: the image has one network stack and no validation step.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/Http.h"

#include <unistd.h>

#include <string>

#include <cutils/properties.h>
#include <log/log.h>

#include "HttpCurl.h"

namespace nanoseam {
namespace http {

namespace {

// Buildroot's ca-certificates installs it; libcurl's own default is used when it is missing (the
// host tests run this file on a desktop whose libcurl knows its own bundle).
constexpr const char* kCaBundle = "/etc/ssl/certs/ca-certificates.crt";
constexpr const char* kProxyKey = android::netproxy::kProxyKey;   // NanoProxyKey.h

nanolinux::httpcurl::Transport transport() {
    nanolinux::httpcurl::Transport t;
    char v[PROPERTY_VALUE_MAX] = {0};
    property_get(kProxyKey, v, "");
    t.proxy = nanolinux::httpcurl::proxyFromKey(v);
    if (access(kCaBundle, R_OK) == 0) t.caBundle = kCaBundle;
    return t;
}

void logResult(const char* fn, const Request& req, const Response& r) {
    if (r.ok() || r.status == Status::Cancelled) return;
    nanolinux::httpcurl::logFailure(req.diagLog, fn, req, r);
    ALOGW("http: %s: %s (http %d, curl %d)", fn, statusName(r.status), r.httpCode, r.transportCode);
}

}  // namespace

Response get(const Request& req, std::string* body, int64_t maxBytes, const CancelFn& cancel) {
    const Response r = nanolinux::httpcurl::get(req, transport(), body, maxBytes, cancel);
    logResult("get", req, r);
    return r;
}

Response stream(const Request& req, const ChunkFn& onChunk, int64_t maxBytes, const CancelFn& cancel) {
    const Response r = nanolinux::httpcurl::stream(req, transport(), onChunk, maxBytes, cancel);
    logResult("stream", req, r);
    return r;
}

Response download(const Request& req, const std::string& path, const ProgressFn& progress,
                  const CancelFn& cancel, int64_t maxBytes) {
    const Response r = nanolinux::httpcurl::download(req, transport(), path, progress, cancel, maxBytes);
    logResult("download", req, r);
    return r;
}

}  // namespace http
}  // namespace nanoseam
