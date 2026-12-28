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

// One libcurl easy handle, kept for the client's life so its connection, TLS session and DNS
// answer are reused (curl_easy_reset keeps them; a big WebDAV upload has a handle and a connection
// of its own), and the options every request shares: the sign-in
// (CURLOPT_USERNAME and CURLOPT_PASSWORD, never in a URL or a log), TLS and its check,
// the protocols allowed (only the share's own), the time limits (10 s to connect; a transfer that
// moves less than a byte a second for 30 s is ended, but the answer to a big WebDAV upload may take
// longer: Options.h), and no signals (curl's resolver would otherwise use SIGALRM). Not thread safe:
// the file system runs one thread.
#pragma once

#include <curl/curl.h>
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "Options.h"
#include "ShareTypes.h"

namespace thimsysharefs {

class Curl {
 public:
    struct Request {
        std::string url;
        std::string method;                 // "" for GET (HTTP) or the transfer (FTP)
        std::vector<std::string> headers;
        const std::string* body = nullptr;  // sent as the request body (PROPFIND)
        int uploadFd = -1;                  // PUT (HTTP) or STOR (FTP): size bytes from the start
        uint64_t uploadSize = 0;
        bool noBody = false;                // no transfer: FTP commands only, an HTTP request without a body back
        std::string range;                  // "first-last"
        uint64_t rangeStart = 0;            // with range: a server that ignores it sends the whole file
        size_t limit = SIZE_MAX;            // keep at most this much of the answer
        // FTP commands, sent once curl is in the URL's folder (CURLOPT_PREQUOTE). Not CURLOPT_QUOTE,
        // which sends them before that: a kept connection is then still in the last request's folder.
        std::vector<std::string> commands;
        bool keepReplies = false;           // FTP: the server's reply lines into Response.replies
        bool attributes = false;            // FTP, with noBody: the file's size and time into Response
        long timeoutMs = 0;                 // 0: only the low-speed limit
    };
    struct Response {
        CURLcode code = CURLE_OK;
        long status = 0;                    // HTTP status, or FTP's last reply code
        std::string body;
        std::string replies;                // with keepReplies
        int64_t size = -1;                  // with attributes; -1: the server did not say
        int64_t mtime = -1;
        // WebDAV: the scheme, host and port that redirects led to, "https://nas:443", when it is not the
        // URL's own: curl leaves the sign-in out there.
        std::string movedTo;
        bool onlyHostMoved = false;         // with movedTo: the scheme and the port are the URL's own
        std::string error;                  // curl's message, for the log
    };

    explicit Curl(const Options& o);
    ~Curl();
    Curl(const Curl&) = delete;
    Curl& operator=(const Curl&) = delete;

    bool ok() const { return h_ != nullptr; }
    Response perform(const Request& r);
    // After the first answer that asked for a sign-in method: use just the server's own (Basic when
    // it offers it, else Digest, else what curl chooses), so later requests do not each try first
    // without one.
    void settleAuth();

 private:
    CURL* h_ = nullptr;
    const Options& o_;
    long auth_ = static_cast<long>(CURLAUTH_ANY);
    bool own_ = false;                      // made for one big upload
    char err_[CURL_ERROR_SIZE];
};

// What a failed request means while reaching the share (curl's code, then the HTTP status).
Error classifyCurl(CURLcode code, long status);
// An errno for a failed operation: the server unreachable EHOSTUNREACH, a time-out ETIMEDOUT, a
// refused sign-in or access EACCES, no such file ENOENT, a full disk ENOSPC, anything else EIO.
int errnoForCurl(CURLcode code);

}  // namespace thimsysharefs
