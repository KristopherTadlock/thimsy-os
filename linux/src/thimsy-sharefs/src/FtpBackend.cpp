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

// FTP and FTP over TLS over libcurl: MLSD listings (LIST once the server shows it has no MLSD),
// RETR from an offset (REST) for reads, STOR for a whole file, and MKD, DELE, RMD, RNFR and RNTO as
// commands. Paths are relative to the folder the server signs the user in to. A name with a line
// break is refused (EINVAL): it would end the command early.

#include <errno.h>
#include <time.h>

#include <string>
#include <utility>
#include <vector>

#include "Backend.h"
#include "Curl.h"
#include "FtpList.h"
#include "Url.h"

namespace thimsysharefs {

namespace {

bool badPath(const std::string& path) {
    return path.find_first_of("\r\n") != std::string::npos;
}

// A refused command's reply as an errno.
int errnoForReply(long reply) {
    switch (reply) {
        case 450: return EBUSY;     // file unavailable (busy)
        case 530:
        case 550: return EACCES;    // not signed in; not allowed (or no such file: checked before)
        case 552: return ENOSPC;    // storage exceeded
        case 553: return EINVAL;    // name not allowed
        default: return EIO;
    }
}

class FtpBackend : public Backend {
 public:
    explicit FtpBackend(const Options& o) : ep_(endpointFor(o)), curl_(o) {}

    Error probe(std::string* detail) override {
        if (!curl_.ok()) {
            *detail = "libcurl could not start";
            return Error::Failed;
        }
        std::vector<Entry> entries;
        Curl::Response last;
        if (listing("/", &entries, &last) == 0) return Error::None;
        Error e = classifyCurl(last.code, last.status);
        if (e == Error::None) e = Error::Failed;
        *detail = last.error + " (reply " + std::to_string(last.status) + ") from " + urlOf(ep_, "/", true);
        return e;
    }

    int stat(const std::string& path, Entry* out) override {
        if (badPath(path)) return -EINVAL;
        if (splitPath(path).empty()) {
            *out = Entry();
            out->dir = true;
            return 0;
        }
        std::vector<Entry> entries;
        const int r = list(parentPath(path), &entries);
        if (r != 0) return r;
        const std::string name = baseName(path);
        for (const Entry& e : entries) {
            if (e.name == name) {
                *out = e;
                return 0;
            }
        }
        return -ENOENT;
    }

    int list(const std::string& dir, std::vector<Entry>* out) override {
        if (badPath(dir)) return -EINVAL;
        return listing(dir, out, nullptr);
    }

    int read(const std::string& path, uint64_t off, size_t len, std::string* out) override {
        out->clear();
        if (badPath(path)) return -EINVAL;
        if (len == 0) return 0;
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.range = std::to_string(off) + "-" + std::to_string(off + len - 1);
        q.limit = len;
        Curl::Response r = curl_.perform(q);
        if (r.code == CURLE_BAD_DOWNLOAD_RESUME) return 0;   // the offset is past the end
        if (r.code != CURLE_OK) return -errnoForCurl(r.code);
        *out = std::move(r.body);
        return 0;
    }

    int upload(const std::string& path, int fd, uint64_t size) override {
        if (badPath(path)) return -EINVAL;
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.uploadFd = fd;
        q.uploadSize = size;
        const Curl::Response r = curl_.perform(q);
        if (r.code == CURLE_OK) return 0;
        if (r.code == CURLE_UPLOAD_FAILED) return -errnoForReply(r.status);
        return -errnoForCurl(r.code);
    }

    int makeDir(const std::string& path) override {
        if (badPath(path)) return -EINVAL;
        return commands({"MKD " + ftpCommandPath(ep_, path)});
    }

    int removeFile(const std::string& path) override {
        if (badPath(path)) return -EINVAL;
        return commands({"DELE " + ftpCommandPath(ep_, path)});
    }

    int removeDir(const std::string& path) override {
        if (badPath(path)) return -EINVAL;
        return commands({"RMD " + ftpCommandPath(ep_, path)});
    }

    int rename(const std::string& from, const std::string& to, bool dir, bool replace) override {
        if (badPath(from) || badPath(to)) return -EINVAL;
        const std::vector<std::string> move = {"RNFR " + ftpCommandPath(ep_, from), "RNTO " + ftpCommandPath(ep_, to)};
        Curl::Response last;
        const int r = commands(move, &last);
        if (r == 0 || !replace || dir) return r;
        // Some servers refuse to rename onto a file that exists: take it away, then rename. If the
        // rename still fails, the file being renamed is still there under its old name. Only when the
        // server took the old name (350) and refused the new one: with the old name gone, or no answer
        // to the rename (it may be done), the file taken away could be the only one.
        if (last.code != CURLE_QUOTE_ERROR || !hasReply(last.replies, 350)) return r;
        if (commands({"DELE " + ftpCommandPath(ep_, to)}) != 0) return r;
        return commands(move);
    }

    int space(uint64_t*, uint64_t*) override {
        return -ENOSYS;   // FTP has no standard way to ask
    }

 private:
    enum class Mlsd { Unknown, Yes, No };

    int listing(const std::string& dir, std::vector<Entry>* out, Curl::Response* last) {
        Curl::Request q;
        q.url = urlOf(ep_, dir, true);
        if (mlsd_ != Mlsd::No) {
            q.method = "MLSD";
            Curl::Response r = curl_.perform(q);
            if (r.code == CURLE_OK) {
                mlsd_ = Mlsd::Yes;
                *out = parseListing(r.body, true, time(nullptr));
                return 0;
            }
            const Error e = classifyCurl(r.code, r.status);
            const bool notTheCommand = mlsd_ == Mlsd::Unknown && e != Error::Unreachable && e != Error::SignIn &&
                                       e != Error::Tls && e != Error::Certificate && e != Error::NotFound;
            if (!notTheCommand) {
                if (last != nullptr) *last = r;
                return -errnoForCurl(r.code);
            }
            mlsd_ = Mlsd::No;   // the server does not know MLSD: LIST from now on
            q.method.clear();
        }
        Curl::Response r = curl_.perform(q);
        if (r.code != CURLE_OK) {
            if (last != nullptr) *last = r;
            return -errnoForCurl(r.code);
        }
        *out = parseListing(r.body, false, time(nullptr));
        return 0;
    }

    // Commands only, no transfer, from the sign-in folder: the URL names no folder, so curl first goes
    // back there from wherever the last request was. The commands' paths are relative to it.
    int commands(const std::vector<std::string>& cmds, Curl::Response* last = nullptr) {
        Curl::Request q;
        q.url = ep_.scheme + "://" + ep_.authority + "/";
        q.commands = cmds;
        q.noBody = true;
        q.keepReplies = last != nullptr;
        const Curl::Response r = curl_.perform(q);
        if (last != nullptr) *last = r;
        if (r.code == CURLE_OK) return 0;
        if (r.code == CURLE_QUOTE_ERROR) return -errnoForReply(r.status);
        return -errnoForCurl(r.code);
    }

    Endpoint ep_;
    Curl curl_;
    Mlsd mlsd_ = Mlsd::Unknown;
};

}  // namespace

std::unique_ptr<Backend> makeFtpBackend(const Options& o) {
    return std::unique_ptr<Backend>(new FtpBackend(o));
}

}  // namespace thimsysharefs
