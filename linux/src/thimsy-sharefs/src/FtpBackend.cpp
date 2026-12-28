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
//
// A file that is there is not stored over: a STOR empties it first, and has no length, so when the
// connection breaks the server takes the part it got for the whole file. The new content goes into
// ".<name>.thimsy-part" beside it, which then takes its name (StoreBeside.h). One that never got there
// whole stays for the next store of that file to write over.
//
// A link is shown as what it points to, which takes a request or two for each link and none for
// anything else. DELE, RNFR and RNTO act on the link itself; RETR and STOR go through it.

#include <errno.h>
#include <time.h>

#include <string>
#include <utility>
#include <vector>

#include "Backend.h"
#include "Curl.h"
#include "FtpLinks.h"
#include "FtpList.h"
#include "StoreBeside.h"
#include "Url.h"

namespace thimsysharefs {

namespace {

// How long a server may take to say what one link points to.
constexpr long kLinkMs = 10000;

bool badPath(const std::string& path) {
    return path.find_first_of("\r\n") != std::string::npos;
}

// A refused command's reply as an errno.
int errnoForReply(long reply) {
    switch (reply) {
        case 450: return EBUSY;     // file unavailable (busy)
        case 530:
        case 550: return EACCES;    // not signed in; not allowed (or no such file: checked before)
        case 452:
        case 552: return ENOSPC;    // storage exceeded
        case 553: return EINVAL;    // name not allowed
        default: return EIO;
    }
}

class FtpBackend : public Backend, private StoreSteps {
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
        const std::string dir = parentPath(path);
        const int r = listing(dir, &entries, nullptr);
        if (r != 0) return r;
        const std::string name = baseName(path);
        for (Entry& e : entries) {
            if (e.name != name) continue;
            if (e.link) {
                const int l = follow(dir, &e);
                if (l != 0) return l;
            }
            *out = e;
            return 0;
        }
        return -ENOENT;
    }

    int list(const std::string& dir, std::vector<Entry>* out) override {
        if (badPath(dir)) return -EINVAL;
        std::vector<Entry> all;
        const int r = listing(dir, &all, nullptr);
        if (r != 0) return r;
        out->clear();
        links_.forgetIn(dir);
        for (Entry& e : all) {
            if (e.link) {
                const int l = follow(dir, &e);
                if (l == -ENOENT) continue;
                if (l != 0) return l;
            }
            out->push_back(std::move(e));
        }
        return 0;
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

    int upload(const std::string& path, const Upload& u) override {
        if (badPath(path)) return -EINVAL;
        return u.keepOld ? beside_.store(path, u) : put(path, u).error;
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
        Curl::Response last;
        return move(from, to, replace && !dir, &last);
    }

    int space(uint64_t*, uint64_t*) override {
        return -ENOSYS;   // FTP has no standard way to ask
    }

 private:
    enum class Mlsd { Unknown, Yes, No };

    // STOR.
    Answer put(const std::string& path, const Upload& u) override {
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.uploadFd = u.fd;
        q.uploadSize = u.size;
        q.keepReplies = true;
        const Curl::Response r = curl_.perform(q);
        if (r.code == CURLE_OK) return {Step::Done, 0};
        if (r.code == CURLE_REMOTE_DISK_FULL) return {Step::NoRoom, -ENOSPC};
        // The server's own no, before the content (CURLE_UPLOAD_FAILED) or after it. When it closes the
        // data connection in the middle, curl does not wait for the reply that says why.
        const bool toTheName = r.code == CURLE_UPLOAD_FAILED;
        const bool toTheContent = r.code == CURLE_PARTIAL_FILE || r.code == CURLE_WEIRD_SERVER_REPLY;
        if ((toTheName || toTheContent) && (r.status == 452 || r.status == 552 || ftpSaysFull(r.replies))) {
            return {Step::NoRoom, -ENOSPC};
        }
        if (toTheName) {
            return {ftpRefusesName(r.status) ? Step::Refused : Step::Failed, -errnoForReply(r.status)};
        }
        const bool cut = toTheContent || r.code == CURLE_SEND_ERROR;
        return {cut ? Step::CutShort : Step::Failed, -errnoForCurl(r.code)};
    }

    Answer moveOver(const std::string& from, const std::string& to) override {
        Curl::Response last;
        const int r = move(from, to, true, &last);
        return answered(r, last);
    }

    Answer drop(const std::string& path) override {
        Curl::Response last;
        const int r = commands({"DELE " + ftpCommandPath(ep_, path)}, &last);
        Answer a = answered(r, last);
        if (a.step == Step::Refused && last.status < 500) a.step = Step::Failed;   // a 4xx: not now
        return a;
    }

    // SIZE first: some servers' listings leave out names that begin with a dot (vsftpd). The listing
    // then, as SIZE can fail for a file that is in use.
    int look(const std::string& path, uint64_t* size) override {
        Entry e;
        int r = attributes(path, &e);
        if (r == -ENOENT) r = stat(path, &e);
        if (r == 0) *size = e.size;
        return r;
    }

    // What commands() came to.
    static Answer answered(int result, const Curl::Response& last) {
        if (result == 0) return {Step::Done, 0};
        return {last.code == CURLE_QUOTE_ERROR ? Step::Refused : Step::Failed, result};
    }

    // RNFR and RNTO. *last: the answer to the last command that was sent.
    int move(const std::string& from, const std::string& to, bool replace, Curl::Response* last) {
        const std::string oldName = "RNFR " + ftpCommandPath(ep_, from);
        const std::string newName = "RNTO " + ftpCommandPath(ep_, to);
        const int r = commands({oldName, newName}, last);
        if (r == 0 || !replace) return r;
        // Some servers refuse to rename onto a file that exists: take it away, then rename. If the
        // rename still fails, the file being renamed is still there under its old name. Only when the
        // server took the old name (350) and refused the new one: with the old name gone, or no answer
        // to the rename (it may be done), the file taken away could be the only one. All in one go, so
        // there is no file under that name for as short as can be; a refused command ends it.
        if (last->code != CURLE_QUOTE_ERROR || !hasReply(last->replies, 350)) return r;
        return commands({"DELE " + ftpCommandPath(ep_, to), oldName, newName}, last);
    }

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
        *out = parseListing(r.body, false, time(nullptr), &padding_);
        return 0;
    }

    // Makes a link's entry that of the file or folder it points to. -ENOENT when there is none to
    // show: it points to nothing, leads round in a circle, or the server refuses it. No answer at all
    // is an error, for the listing too: were the link of a save left out then, a program would take
    // the save for missing and start a new one over it.
    int follow(const std::string& dir, Entry* e) {
        const std::string path = childPath(dir, e->name);
        std::string place;
        int r = enter(path, &place);
        if (r == 0) {
            if (!links_.ready()) {
                std::string base;
                r = enter("/", &base);
                if (r != 0) return r;
                links_.setBase(base);
            }
            if (!links_.follow(dir, e->name, place)) return -ENOENT;
            e->dir = true;
            e->size = 0;
            return 0;
        }
        if (r != -ENOENT) return r;
        return attributes(path, e);
    }

    // A file's size and time, asked by its name. -ENOENT: the server has none there, refuses it, or
    // does not say its size.
    int attributes(const std::string& path, Entry* e) {
        Curl::Request q;
        q.url = urlOf(ep_, path, false);
        q.noBody = true;
        q.attributes = true;
        q.timeoutMs = kLinkMs;
        const Curl::Response f = curl_.perform(q);
        if (refused(f.code)) return -ENOENT;
        if (f.code != CURLE_OK) return -errnoForCurl(f.code);
        if (f.size < 0) return -ENOENT;   // with no size it would read as an empty file
        e->size = static_cast<uint64_t>(f.size);
        // The target's time: by it a program, and the kernel's cache, see that the file changed.
        if (f.mtime > 0) e->mtime = static_cast<time_t>(f.mtime);
        return 0;
    }

    // Goes into a folder and asks where that is on the server ("" when it does not say). -ENOENT: not
    // a folder, or not one the server lets the user into.
    int enter(const std::string& path, std::string* place) {
        Curl::Request q;
        q.url = urlOf(ep_, path, true);
        q.noBody = true;
        q.commands = {"PWD"};
        q.keepReplies = true;
        q.timeoutMs = kLinkMs;
        const Curl::Response r = curl_.perform(q);
        if (r.code == CURLE_REMOTE_ACCESS_DENIED) return -ENOENT;
        if (r.code != CURLE_OK && r.code != CURLE_QUOTE_ERROR) return -errnoForCurl(r.code);
        *place = r.code == CURLE_OK ? pwdFolder(r.replies) : std::string();
        return 0;
    }

    static bool refused(CURLcode code) {
        return code == CURLE_REMOTE_FILE_NOT_FOUND || code == CURLE_REMOTE_ACCESS_DENIED;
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
    size_t padding_ = std::string::npos;   // LIST's blanks before every name (parseListing)
    FtpLinks links_;
    StoreBeside beside_{*this};
};

}  // namespace

std::unique_ptr<Backend> makeFtpBackend(const Options& o) {
    return std::unique_ptr<Backend>(new FtpBackend(o));
}

}  // namespace thimsysharefs
