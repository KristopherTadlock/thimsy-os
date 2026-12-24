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

// WebDAV (RFC 4918) over libcurl: PROPFIND for attributes and listings (Depth 0 and 1), GET with a
// Range for reads, PUT for a whole file, MKCOL, DELETE, and MOVE with Overwrite: T, so a file saved
// as a temporary one and renamed over the old one replaces it. Quota (RFC 4331) when the server
// gives it.
//
// A file that is there is not PUT over: many servers empty it first and write what comes, so when the
// connection breaks they keep a part of the new content and nothing of the old. As on FTP the content
// goes to partPath() and a MOVE gives it its name. Not on Nextcloud and ownCloud, which put a whole
// file in place themselves and keep a file's older versions: a MOVE would throw the old one in their
// trash at every save.

#include <errno.h>

#include <string>
#include <utility>
#include <vector>

#include "Backend.h"
#include "Curl.h"
#include "DavXml.h"
#include "Url.h"

namespace thimsysharefs {

namespace {

constexpr long kMultiStatus = 207;

std::string describe(const Curl::Response& r) {
    if (r.code != CURLE_OK) return r.error;
    return "HTTP " + std::to_string(r.status);
}

// A failed request as a negative errno.
int failure(const Curl::Response& r) {
    if (r.code != CURLE_OK) return -errnoForCurl(r.code);
    const int e = errnoForHttpStatus(r.status);
    return e != 0 ? -e : -EIO;   // a 2xx where a 207 was due
}

bool success(const Curl::Response& r) {
    return r.code == CURLE_OK && r.status >= 200 && r.status < 300;
}

class DavBackend : public Backend {
 public:
    explicit DavBackend(const Options& o) : ep_(endpointFor(o)), curl_(o) {}

    Error probe(std::string* detail) override {
        if (!curl_.ok()) {
            *detail = "libcurl could not start";
            return Error::Failed;
        }
        const Curl::Response r = propfind("/", 0, false);
        const Error e = classifyCurl(r.code, r.status);
        if (e != Error::None) {
            *detail = describe(r) + " from " + urlOf(ep_, "/", true);
            return e;
        }
        std::vector<DavEntry> entries;
        if (r.status != kMultiStatus || !parseMultistatus(r.body, &entries, nullptr) || entries.empty()) {
            // A web server, but not WebDAV (or not at this path).
            *detail = "PROPFIND answered " + describe(r) + " without a WebDAV multistatus";
            return Error::Protocol;
        }
        if (!entries[0].collection) {
            *detail = "the share's path is a file, not a folder";
            return Error::NotFound;
        }
        curl_.settleAuth();
        return Error::None;
    }

    int stat(const std::string& path, Entry* out) override {
        const Curl::Response r = propfind(path, 0, false);
        if (!success(r) || r.status != kMultiStatus) return failure(r);
        std::vector<DavEntry> entries;
        if (!parseMultistatus(r.body, &entries, nullptr) || entries.empty()) return -EIO;
        const DavEntry& d = entries[0];
        if (!d.ok) return -ENOENT;
        Entry e;
        e.name = baseName(path);
        e.dir = d.collection;
        e.size = (d.hasLength && !d.collection) ? d.length : 0;
        e.mtime = d.mtime;
        *out = e;
        return 0;
    }

    int list(const std::string& dir, std::vector<Entry>* out) override {
        const Curl::Response r = propfind(dir, 1, false);
        if (!success(r) || r.status != kMultiStatus) return failure(r);
        std::vector<DavEntry> entries;
        if (!parseMultistatus(r.body, &entries, nullptr)) return -EIO;
        *out = davChildren(entries, serverPathOf(ep_, dir));
        return 0;
    }

    int read(const std::string& path, uint64_t off, size_t len, std::string* out) override {
        out->clear();
        if (len == 0) return 0;
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.range = std::to_string(off) + "-" + std::to_string(off + len - 1);
        q.rangeStart = off;
        q.limit = len;
        Curl::Response r = curl_.perform(q);
        if (r.code != CURLE_OK) return -errnoForCurl(r.code);
        if (r.status == 416) return 0;   // the range starts at or past the end
        if (r.status != 200 && r.status != 206) return failure(r);
        *out = std::move(r.body);
        return 0;
    }

    int upload(const std::string& path, int fd, uint64_t size, bool keepOld) override {
        const std::string part = partPath(path);
        bool stored = false;
        if (keepOld && !keepsOldItself_) {
            const Curl::Response p = put(part, fd, size);
            stored = success(p);
            if (stored) {
                const Curl::Response m = move(part, path, false, true);
                if (success(m) && m.status != kMultiStatus) return 0;   // 207 lists what failed
                if (m.code != CURLE_OK) return failure(m);
                // It renames nothing (one behind a proxy often answers 502): in place. The whole of it
                // stays beside until that has worked.
            } else {
                if (p.code != CURLE_OK || !httpMayRefuseName(p.status)) return failure(p);
                // Something there to remove: the server took the name and could not write the content
                // (a full disk is a 405 on some), so the old file is not to be tried.
                const Curl::Response d = simple("DELETE", urlOf(ep_, part, false), {});
                if (d.code != CURLE_OK || success(d)) return failure(p);
            }
        }
        const Curl::Response r = put(path, fd, size);
        if (!success(r)) return failure(r);
        if (stored) simple("DELETE", urlOf(ep_, part, false), {});
        return 0;
    }

    int makeDir(const std::string& path) override {
        const Curl::Response r = simple("MKCOL", urlOf(ep_, path, true), {});
        if (success(r)) return 0;
        if (r.code == CURLE_OK && r.status == 405) return -EEXIST;   // RFC 4918 9.3.1
        return failure(r);
    }

    int removeFile(const std::string& path) override {
        const Curl::Response r = simple("DELETE", urlOf(ep_, path, false), {});
        return success(r) ? 0 : failure(r);
    }

    int removeDir(const std::string& path) override {
        const Curl::Response r = simple("DELETE", urlOf(ep_, path, true), {});
        return success(r) ? 0 : failure(r);
    }

    int rename(const std::string& from, const std::string& to, bool dir, bool replace) override {
        const Curl::Response r = move(from, to, dir, replace);
        if (success(r)) return 0;
        if (r.code == CURLE_OK && r.status == 412) return -EEXIST;   // Overwrite: F and something is there
        return failure(r);
    }

    int space(uint64_t* total, uint64_t* available) override {
        const Curl::Response r = propfind("/", 0, true);
        if (!success(r) || r.status != kMultiStatus) return -ENOSYS;
        std::vector<DavEntry> entries;
        DavQuota quota;
        if (!parseMultistatus(r.body, &entries, &quota) || !quota.known) return -ENOSYS;
        *available = quota.available;
        *total = quota.available + quota.used;
        return 0;
    }

 private:
    Curl::Response propfind(const std::string& path, int depth, bool quota) {
        const std::string body = propfindBody(quota);
        Curl::Request q;
        q.url = urlOf(ep_, path, path == "/" || depth > 0);
        q.method = "PROPFIND";
        q.headers = {"Depth: " + std::to_string(depth), "Content-Type: application/xml; charset=utf-8"};
        q.body = &body;
        return curl_.perform(q);
    }

    Curl::Response put(const std::string& path, int fd, uint64_t size) {
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.uploadFd = fd;
        q.uploadSize = size;
        return curl_.perform(q);
    }

    Curl::Response move(const std::string& from, const std::string& to, bool dir, bool replace) {
        return simple("MOVE", urlOf(ep_, from, dir),
                      {"Destination: " + urlOf(ep_, to, dir), std::string("Overwrite: ") + (replace ? "T" : "F")});
    }

    Curl::Response simple(const char* method, const std::string& url, std::vector<std::string> headers) {
        Curl::Request q;
        q.url = url;
        q.method = method;
        q.headers = std::move(headers);
        return curl_.perform(q);
    }

    Endpoint ep_;
    Curl curl_;
    // Both serve their files below /remote.php/ (dav or webdav).
    const bool keepsOldItself_ = (serverPathOf(ep_, "/") + "/").find("/remote.php/") != std::string::npos;
};

}  // namespace

std::unique_ptr<Backend> makeDavBackend(const Options& o) {
    return std::unique_ptr<Backend>(new DavBackend(o));
}

}  // namespace thimsysharefs
