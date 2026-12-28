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

#include "Curl.h"

#include <errno.h>
#include <stdio.h>
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>

namespace thimsysharefs {

namespace {

// Where an answer goes: past what a server that ignored the range sent before it, and no more
// than the limit (the transfer is then ended).
struct Sink {
    CURL* h = nullptr;
    std::string* out = nullptr;
    bool ranged = false;
    uint64_t rangeStart = 0;
    bool checked = false;
    uint64_t skip = 0;
    size_t limit = SIZE_MAX;
    bool full = false;
};

size_t onData(char* p, size_t size, size_t nmemb, void* ud) {
    Sink* s = static_cast<Sink*>(ud);
    const size_t n = size * nmemb;
    if (!s->checked) {
        s->checked = true;
        if (s->ranged) {
            long code = 0;
            curl_easy_getinfo(s->h, CURLINFO_RESPONSE_CODE, &code);
            // 200 to a Range request: the whole file follows; skip to the range's start.
            if (code == 200) s->skip = s->rangeStart;
        }
    }
    size_t at = 0;
    if (s->skip > 0) {
        at = static_cast<size_t>(std::min<uint64_t>(s->skip, n));
        s->skip -= at;
    }
    if (at < n) {
        const size_t room = s->limit - std::min(s->limit, s->out->size());
        const size_t take = std::min(room, n - at);
        s->out->append(p + at, take);
        if (take < n - at) {
            s->full = true;
            return 0;   // enough: curl ends the transfer (CURLE_WRITE_ERROR, read as done)
        }
    }
    return n;
}

// FTP's replies, a line a call. Far more than any request here gets is dropped.
size_t onReply(char* p, size_t size, size_t nmemb, void* ud) {
    std::string* out = static_cast<std::string*>(ud);
    const size_t n = size * nmemb;
    if (out->size() + n <= 64 * 1024) out->append(p, n);
    return n;
}

// An upload's source: the spool file from its start.
struct Source {
    int fd = -1;
    uint64_t off = 0;
    uint64_t size = 0;
    // A big upload's, for onProgress.
    std::chrono::seconds quiet{0};
    std::chrono::steady_clock::time_point movedAt;
    curl_off_t sent = 0;
    bool stalled = false;
};

size_t onUpload(char* buf, size_t size, size_t nitems, void* ud) {
    Source* s = static_cast<Source*>(ud);
    if (s->off >= s->size) return 0;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(size * nitems, s->size - s->off));
    for (;;) {
        const ssize_t n = pread(s->fd, buf, want, static_cast<off_t>(s->off));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return CURL_READFUNC_ABORT;
        s->off += static_cast<uint64_t>(n);
        return static_cast<size_t>(n);
    }
}

// Back to where curl asks: a kept connection the server closed just as the upload began, or a
// redirect, makes it send the body once more. Without this such an upload (a save) fails.
int onSeek(void* ud, curl_off_t offset, int origin) {
    Source* s = static_cast<Source*>(ud);
    if (origin != SEEK_SET || offset < 0) return CURL_SEEKFUNC_FAIL;
    s->off = static_cast<uint64_t>(offset);
    return CURL_SEEKFUNC_OK;
}

// Called about once a second, also while nothing moves. The longer wait of a big upload is for the
// answer alone: a server that stops in the middle of the file is gone after the usual time.
int onProgress(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t sent) {
    Source* s = static_cast<Source*>(ud);
    const auto now = std::chrono::steady_clock::now();
    if (sent != s->sent || s->off >= s->size) {
        s->sent = sent;
        s->movedAt = now;
        return 0;
    }
    if (now - s->movedAt < s->quiet) return 0;
    s->stalled = true;
    return 1;   // curl ends the transfer (CURLE_ABORTED_BY_CALLBACK, read as a time-out)
}

// "https://nas:443", with the port also where the URL leaves it out; "" for what is no URL. *service: the
// same without the host.
std::string originOf(const char* url, std::string* service) {
    std::string out;
    CURLU* u = curl_url();
    if (u == nullptr) return out;
    char* scheme = nullptr;
    char* host = nullptr;
    char* port = nullptr;
    if (curl_url_set(u, CURLUPART_URL, url, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_PORT, &port, CURLU_DEFAULT_PORT) == CURLUE_OK) {
        out = std::string(scheme) + "://" + host + ":" + port;
        *service = std::string(scheme) + ":" + port;
    }
    curl_free(scheme);
    curl_free(host);
    curl_free(port);
    curl_url_cleanup(u);
    return out;
}

}  // namespace

Curl::Curl(const Options& o) : o_(o) {
    err_[0] = '\0';
    h_ = curl_easy_init();
}

Curl::~Curl() {
    if (h_ != nullptr) curl_easy_cleanup(h_);
}

void Curl::settleAuth() {
    if (h_ == nullptr || o_.protocol != Protocol::Webdav) return;
    long avail = 0;
    if (curl_easy_getinfo(h_, CURLINFO_HTTPAUTH_AVAIL, &avail) != CURLE_OK || avail == 0) return;
    const unsigned long offered = static_cast<unsigned long>(avail);
    if ((offered & CURLAUTH_BASIC) != 0) {
        auth_ = static_cast<long>(CURLAUTH_BASIC);
    } else if ((offered & CURLAUTH_DIGEST) != 0) {
        auth_ = static_cast<long>(CURLAUTH_DIGEST);
    }
}

Curl::Response Curl::perform(const Request& r) {
    Response res;
    if (h_ == nullptr) {
        res.code = CURLE_FAILED_INIT;
        res.error = "curl_easy_init failed";
        return res;
    }
    const bool ftp = o_.protocol == Protocol::Ftp;
    // FTP needs no more: its server writes the file as it comes, and curl waits a minute for the reply.
    const uint64_t more = ftp || r.uploadFd < 0 ? 0 : r.uploadSize / o_.quietStep;
    if (more > 0 && !own_) {
        // On a connection of its own, for the keepalive below: curl sets that only on a new one, and an
        // idle share must not send probes. CURLOPT_FRESH_CONNECT is not enough: with Digest the server
        // refuses the first try, and curl sends the file over a connection it kept from before.
        Curl own(o_);
        own.auth_ = auth_;
        own.own_ = true;
        return own.perform(r);
    }
    curl_easy_reset(h_);
    err_[0] = '\0';
    curl_easy_setopt(h_, CURLOPT_URL, r.url.c_str());
    curl_easy_setopt(h_, CURLOPT_ERRORBUFFER, err_);
    curl_easy_setopt(h_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h_, CURLOPT_USERAGENT, "thimsy-sharefs/1");
    curl_easy_setopt(h_, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    curl_easy_setopt(h_, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h_, CURLOPT_LOW_SPEED_TIME, static_cast<long>(o_.quietS) + static_cast<long>(more));
    if (r.timeoutMs > 0) curl_easy_setopt(h_, CURLOPT_TIMEOUT_MS, r.timeoutMs);
    // Only the share's own protocols, redirects included.
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h_, CURLOPT_PROTOCOLS_STR, ftp ? "ftp,ftps" : "http,https");
    curl_easy_setopt(h_, CURLOPT_REDIR_PROTOCOLS_STR, ftp ? "ftp,ftps" : "http,https");
#else
    const long protocols = ftp ? static_cast<long>(CURLPROTO_FTP | CURLPROTO_FTPS)
                               : static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(h_, CURLOPT_PROTOCOLS, protocols);
    curl_easy_setopt(h_, CURLOPT_REDIR_PROTOCOLS, protocols);
#endif
    if (!o_.user.empty()) {
        curl_easy_setopt(h_, CURLOPT_USERNAME, o_.user.c_str());
        curl_easy_setopt(h_, CURLOPT_PASSWORD, o_.password.c_str());
        if (!ftp) curl_easy_setopt(h_, CURLOPT_HTTPAUTH, auth_);
    }
    if (!ftp) {
        curl_easy_setopt(h_, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(h_, CURLOPT_MAXREDIRS, 3L);
        // A PROPFIND sent to a folder's name without its "/" is often redirected to it: keep the
        // method's body on the second request.
        curl_easy_setopt(h_, CURLOPT_POSTREDIR, static_cast<long>(CURL_REDIR_POST_ALL));
    } else {
        // One CWD to the folder, then the command on the name.
        curl_easy_setopt(h_, CURLOPT_FTP_FILEMETHOD, static_cast<long>(CURLFTPMETHOD_SINGLECWD));
    }
    if (o_.tls) {
        // FTP on any port but 990: AUTH TLS before the sign-in, required for the whole session.
        if (ftp && o_.port != 990) curl_easy_setopt(h_, CURLOPT_USE_SSL, static_cast<long>(CURLUSESSL_ALL));
        curl_easy_setopt(h_, CURLOPT_SSL_VERIFYPEER, o_.insecure ? 0L : 1L);
        curl_easy_setopt(h_, CURLOPT_SSL_VERIFYHOST, o_.insecure ? 0L : 2L);
    }
    if (!r.method.empty()) curl_easy_setopt(h_, CURLOPT_CUSTOMREQUEST, r.method.c_str());
    struct curl_slist* headers = nullptr;
    for (const std::string& h : r.headers) headers = curl_slist_append(headers, h.c_str());
    if (headers != nullptr) curl_easy_setopt(h_, CURLOPT_HTTPHEADER, headers);
    struct curl_slist* commands = nullptr;
    for (const std::string& c : r.commands) commands = curl_slist_append(commands, c.c_str());
    if (commands != nullptr) curl_easy_setopt(h_, CURLOPT_PREQUOTE, commands);
    if (r.keepReplies) {
        curl_easy_setopt(h_, CURLOPT_HEADERFUNCTION, onReply);
        curl_easy_setopt(h_, CURLOPT_HEADERDATA, &res.replies);
    }
    if (r.body != nullptr) {
        curl_easy_setopt(h_, CURLOPT_POSTFIELDS, r.body->data());
        curl_easy_setopt(h_, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(r.body->size()));
    }
    Source src;
    src.fd = r.uploadFd;
    src.size = r.uploadSize;
    if (r.uploadFd >= 0) {
        curl_easy_setopt(h_, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(h_, CURLOPT_READFUNCTION, onUpload);
        curl_easy_setopt(h_, CURLOPT_READDATA, &src);
        curl_easy_setopt(h_, CURLOPT_SEEKFUNCTION, onSeek);
        curl_easy_setopt(h_, CURLOPT_SEEKDATA, &src);
        curl_easy_setopt(h_, CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(r.uploadSize));
    }
    if (more > 0) {
        src.quiet = std::chrono::seconds(o_.quietS);
        src.movedAt = std::chrono::steady_clock::now();
        curl_easy_setopt(h_, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h_, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(h_, CURLOPT_XFERINFODATA, &src);
        // While the answer is awaited the kernel asks the server's whether it is still there: one that
        // was switched off, or Wi-Fi that went, ends the wait after about a minute (10 s, then the
        // kernel's 9 probes 5 s apart).
        curl_easy_setopt(h_, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(h_, CURLOPT_TCP_KEEPIDLE, 10L);
        curl_easy_setopt(h_, CURLOPT_TCP_KEEPINTVL, 5L);
    }
    if (r.noBody) curl_easy_setopt(h_, CURLOPT_NOBODY, 1L);
    if (r.attributes) curl_easy_setopt(h_, CURLOPT_FILETIME, 1L);   // MDTM, beside the SIZE it asks anyway
    if (!r.range.empty()) curl_easy_setopt(h_, CURLOPT_RANGE, r.range.c_str());
    Sink sink;
    sink.h = h_;
    sink.out = &res.body;
    sink.ranged = !r.range.empty() && !ftp;
    sink.rangeStart = r.rangeStart;
    sink.limit = r.limit;
    curl_easy_setopt(h_, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(h_, CURLOPT_WRITEDATA, &sink);

    res.code = curl_easy_perform(h_);
    if (res.code == CURLE_WRITE_ERROR && sink.full) res.code = CURLE_OK;
    if (res.code == CURLE_ABORTED_BY_CALLBACK && src.stalled) res.code = CURLE_OPERATION_TIMEDOUT;
    curl_easy_getinfo(h_, CURLINFO_RESPONSE_CODE, &res.status);
    char* last = nullptr;
    if (!ftp && curl_easy_getinfo(h_, CURLINFO_EFFECTIVE_URL, &last) == CURLE_OK && last != nullptr &&
        r.url != last) {
        std::string service;
        std::string endService;
        const std::string start = originOf(r.url.c_str(), &service);
        const std::string end = originOf(last, &endService);
        if (strcasecmp(end.c_str(), start.c_str()) != 0) {
            res.movedTo = end;
            res.onlyHostMoved = strcasecmp(endService.c_str(), service.c_str()) == 0;
        }
    }
    if (r.attributes && res.code == CURLE_OK) {
        curl_off_t size = -1;
        curl_off_t mtime = -1;
        curl_easy_getinfo(h_, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &size);
        curl_easy_getinfo(h_, CURLINFO_FILETIME_T, &mtime);
        res.size = static_cast<int64_t>(size);
        res.mtime = static_cast<int64_t>(mtime);
    }
    res.error = err_[0] != '\0' ? std::string(err_) : std::string(curl_easy_strerror(res.code));
    // The handle keeps pointers into this call's lists and buffers until the next reset: none of
    // them is read after perform returns.
    curl_slist_free_all(headers);
    curl_slist_free_all(commands);
    return res;
}

Error classifyCurl(CURLcode code, long status) {
    switch (code) {
        case CURLE_OK:
            return classifyHttpStatus(status);
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_RESOLVE_PROXY:
        case CURLE_COULDNT_CONNECT:
        case CURLE_OPERATION_TIMEDOUT:
            return Error::Unreachable;
        case CURLE_LOGIN_DENIED:
            return Error::SignIn;
        case CURLE_PEER_FAILED_VERIFICATION:
            return Error::Certificate;
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_USE_SSL_FAILED:
        case CURLE_SSL_CERTPROBLEM:
        case CURLE_SSL_CIPHER:
        case CURLE_SSL_CACERT_BADFILE:
            return Error::Tls;
        case CURLE_REMOTE_ACCESS_DENIED:   // FTP: the folder could not be entered
        case CURLE_REMOTE_FILE_NOT_FOUND:
            return Error::NotFound;
        case CURLE_WEIRD_SERVER_REPLY:
        case CURLE_UNSUPPORTED_PROTOCOL:
        case CURLE_GOT_NOTHING:
        case CURLE_FTP_WEIRD_PASV_REPLY:
        case CURLE_FTP_WEIRD_227_FORMAT:
        case CURLE_TOO_MANY_REDIRECTS:
            return Error::Protocol;
        default:
            return Error::Failed;
    }
}

int errnoForCurl(CURLcode code) {
    switch (code) {
        case CURLE_OK: return 0;
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_CONNECT: return EHOSTUNREACH;
        case CURLE_OPERATION_TIMEDOUT: return ETIMEDOUT;
        case CURLE_LOGIN_DENIED:
        case CURLE_REMOTE_ACCESS_DENIED: return EACCES;
        case CURLE_REMOTE_FILE_NOT_FOUND: return ENOENT;
        case CURLE_REMOTE_DISK_FULL: return ENOSPC;
        case CURLE_FILESIZE_EXCEEDED: return EFBIG;
        default: return EIO;
    }
}

}  // namespace thimsysharefs
