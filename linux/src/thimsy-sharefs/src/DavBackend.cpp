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
// goes beside it and a MOVE gives it its name (StoreBeside.h). Not on Nextcloud, ownCloud and
// OpenCloud, which put a whole file in place themselves and keep a file's older versions: a MOVE would
// throw the old one in their trash at every save.

#include <errno.h>

#include <string>
#include <utility>
#include <vector>

#include "Backend.h"
#include "Curl.h"
#include "DavXml.h"
#include "StoreBeside.h"
#include "Url.h"

namespace thimsysharefs {

namespace {

constexpr long kMultiStatus = 207;
// The longest listing read, some 90,000 files: a server that sends without an end must not fill the
// device's memory. A longer one is cut, which is an error.
constexpr size_t kLongestListing = 64u << 20;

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

// How a DELETE or a MOVE ended, as an errno. A 207 is a success only to HTTP: it lists what of the
// folder, or that the file itself, was not deleted or moved (RFC 4918, 9.6.1 and 9.9.4).
int done(const Curl::Response& r) {
    if (!success(r)) return failure(r);
    if (r.status != kMultiStatus) return 0;
    std::vector<DavEntry> entries;
    if (!parseMultistatus(r.body, &entries, nullptr)) return -EIO;
    for (const DavEntry& e : entries) {
        if (e.ok) continue;
        const int refused = davRefusal(e.status);
        return refused == -ENOENT ? -EIO : refused;
    }
    return 0;
}

class DavBackend : public Backend, private StoreSteps {
 public:
    explicit DavBackend(const Options& o)
        : ep_(endpointFor(o)), curl_(o), keepsOldItself_(keepsVersions(serverPathOf(ep_, "/"), o.user)) {}

    Error probe(std::string* detail) override {
        if (!curl_.ok()) {
            *detail = "libcurl could not start";
            return Error::Failed;
        }
        const Curl::Response r = propfind("/", 0, false);
        const Error e = classifyCurl(r.code, r.status);
        if (e != Error::None) {
            *detail = describe(r) + " from " + urlOf(ep_, "/", true);
            if (r.movedTo.empty()) return e;
            *detail += ", redirected to " + r.movedTo;
            // curl does not take the sign-in along to there, so a 401 says nothing about it: the share's
            // port or encryption setting is wrong, which Nano's text for Protocol names, or only its
            // server address, which the text for Failed names.
            if (e == Error::SignIn) return r.onlyHostMoved ? Error::Failed : Error::Protocol;
            // A certificate, when HTTPS is off: only with HTTPS on can the player allow a self-signed one.
            return e == Error::Certificate && ep_.scheme == "http" ? Error::Protocol : e;
        }
        std::vector<DavEntry> entries;
        if (r.status != kMultiStatus || !parseMultistatus(r.body, &entries, nullptr) || entries.empty()) {
            // A web server, but not WebDAV (or not at this path).
            *detail = "PROPFIND answered " + describe(r) + " without a WebDAV multistatus";
            return Error::Protocol;
        }
        if (!entries[0].ok) {
            *detail = "PROPFIND answered HTTP " + std::to_string(entries[0].status) + " in its multistatus";
            return classifyHttpStatus(entries[0].status);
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
        if (!success(r) || r.status != kMultiStatus) return notThere(path, failure(r));
        std::vector<DavEntry> entries;
        if (!parseMultistatus(r.body, &entries, nullptr) || entries.empty()) return -EIO;
        const DavEntry& d = entries[0];
        if (!d.ok) return davRefusal(d.status);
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
        if (!success(r) || r.status != kMultiStatus) return notThere(dir, failure(r));
        std::vector<DavEntry> entries;
        if (!parseMultistatus(r.body, &entries, nullptr)) return -EIO;
        bool alone = false;
        const int e = davChildren(entries, serverPathOf(ep_, dir), out, &alone);
        if (e != 0 || !alone) return e;
        // Empty, if the one path the server named is the folder's own. Asked by the listing's URL: without
        // its "/" a server may redirect to its own path, which leads past a proxy that rewrites paths.
        const Curl::Response self = propfind(dir, 0, false, true);
        if (!success(self) || self.status != kMultiStatus) {
            const int refused = failure(self);
            return refused == -ENOENT ? -EIO : refused;   // it was there a moment ago
        }
        std::vector<DavEntry> own;
        if (!parseMultistatus(self.body, &own, nullptr) || own.empty()) return -EIO;
        return hrefPath(own[0].href) == hrefPath(entries[0].href) ? 0 : -EIO;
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

    int upload(const std::string& path, const Upload& u) override {
        return u.keepOld && !keepsOldItself_ ? beside_.store(path, u) : put(path, u).error;
    }

    int makeDir(const std::string& path) override {
        const Curl::Response r = simple("MKCOL", urlOf(ep_, path, true), {});
        if (success(r)) return 0;
        if (r.code == CURLE_OK && r.status == 405) return -EEXIST;   // RFC 4918 9.3.1
        return failure(r);
    }

    int removeFile(const std::string& path) override {
        return done(simple("DELETE", urlOf(ep_, path, false), {}));
    }

    int removeDir(const std::string& path) override {
        return done(simple("DELETE", urlOf(ep_, path, true), {}));
    }

    int rename(const std::string& from, const std::string& to, bool dir, bool replace) override {
        const Curl::Response r = move(from, to, dir, replace);
        if (r.code == CURLE_OK && r.status == 412) return -EEXIST;   // Overwrite: F and something is there
        return done(r);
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
    // "Not there" is believed only while the share's own folder is: with the server behind it stopped or
    // still starting, a proxy can answer 404 to everything, and a save that seems gone is made anew.
    int notThere(const std::string& path, int error) {
        if (error != -ENOENT) return error;
        if (path == "/") return -EIO;
        const Curl::Response r = propfind("/", 0, false);
        return success(r) && r.status == kMultiStatus ? -ENOENT : -EIO;
    }

    // folder: the path is known to be one, which its URL says with a "/" at the end.
    Curl::Response propfind(const std::string& path, int depth, bool quota, bool folder = false) {
        const std::string body = propfindBody(quota);
        Curl::Request q;
        q.url = urlOf(ep_, path, folder || depth > 0);   // the share's own always has the "/"
        q.method = "PROPFIND";
        q.headers = {"Depth: " + std::to_string(depth), "Content-Type: application/xml; charset=utf-8"};
        q.body = &body;
        q.limit = kLongestListing;
        return curl_.perform(q);
    }

    Answer put(const std::string& path, const Upload& u) override {
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.uploadFd = u.fd;
        q.uploadSize = u.size;
        const Curl::Response r = curl_.perform(q);
        if (success(r)) return {Step::Done, 0};
        if (r.code != CURLE_OK) return {r.code == CURLE_SEND_ERROR ? Step::CutShort : Step::Failed, failure(r)};
        if (r.status == 507) return {Step::NoRoom, -ENOSPC};
        return {httpMayRefuseName(r.status) ? Step::Refused : Step::Failed, failure(r)};
    }

    // One behind a proxy often answers 502 to every MOVE. After a 504 the server may still be at it.
    Answer moveOver(const std::string& from, const std::string& to) override {
        const Curl::Response r = move(from, to, false, true);
        if (success(r) && r.status != kMultiStatus) return {Step::Done, 0};   // 207 lists what failed
        if (r.code != CURLE_OK || httpNotNow(r.status)) return {Step::Failed, failure(r)};
        uint64_t size = 0;
        if (r.status == 404 && look(from, &size) != 0) return {Step::Failed, -EIO};   // done by an earlier one
        return {Step::Refused, failure(r)};
    }

    Answer drop(const std::string& path) override {
        const Curl::Response r = simple("DELETE", urlOf(ep_, path, false), {});
        if (r.code != CURLE_OK) return {Step::Failed, failure(r)};
        if ((success(r) && r.status != kMultiStatus) || r.status == 404 || r.status == 410) return {Step::Done, 0};
        // A 5xx is a server in trouble, but for "not implemented".
        const bool forGood = !httpNotNow(r.status) && (r.status < 500 || r.status == 501);
        return {forGood ? Step::Refused : Step::Failed, failure(r)};
    }

    // By its folder's listing where the server says neither yes nor no: some refuse every request for a
    // name that begins with a dot, there or not.
    int look(const std::string& path, uint64_t* size) override {
        const Curl::Response r = propfind(path, 0, false);
        if (r.code != CURLE_OK) return failure(r);
        if (r.status == 404 || r.status == 410) return notThere(path, -ENOENT);
        std::vector<DavEntry> entries;
        if (r.status == kMultiStatus && parseMultistatus(r.body, &entries, nullptr) && !entries.empty() &&
            entries[0].ok) {
            *size = entries[0].hasLength ? entries[0].length : 0;
            return 0;
        }
        std::vector<Entry> all;
        const int l = list(parentPath(path), &all);
        if (l != 0) return l;
        const std::string name = baseName(path);
        for (const Entry& e : all) {
            if (e.name != name) continue;
            if (e.error != 0) return e.error;
            *size = e.size;
            return 0;
        }
        return -ENOENT;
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
    const bool keepsOldItself_;
    StoreBeside beside_{*this};
};

}  // namespace

std::unique_ptr<Backend> makeDavBackend(const Options& o) {
    return std::unique_ptr<Backend>(new DavBackend(o));
}

}  // namespace thimsysharefs
