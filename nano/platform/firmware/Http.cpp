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

// The firmware Http (platform/seams/Http.h; CU-HTTP-SEAM): the fetch commands Nano's shared code ran
// before the seam, with the same programs and the same arguments in the same order. Today's callers
// and the command each one ran:
//
//   NanoHls.cpp fetchText          /system/bin/curl -s -f -L --max-time 15 -A gammaos-nano-iptv
//                                    -w <kFinalUrlMark>%{url_effective} URL
//   NanoHls.cpp appendBytes        /system/bin/curl -s -f -L --max-time N [--http0.9 -H Icy-MetaData: 0]
//                                    [-r a-b] -A gammaos-nano-iptv URL
//   NanoIcyDemux.cpp probe         /system/bin/curl -s -f -L --max-time 8 --http0.9 -H Icy-MetaData: 0
//                                    -r 0-8191 -A gammaos-nano-radio URL
//   NanoMenuIptv/Radio list        /system/bin/curl -s -f -L --max-time 30 -A gammaos-nano-<x> -o DST URL
//                                    (NanoMediaFetch.h's fetchList)
//
// The sites had neither -f (Request::failOnError) nor -w (Request::wantFinalUrl): those came later.
//
//   NanoMenuEsdeMenu themes        /system/bin/gammaos-net download URL DST   (systemNetwork)
//
// The table also keeps the two shapes it was written for whose sites have not moved onto the seam:
//
//   NanoMenuSetupWizard lookup     curl -s --max-time 6 URL              (followRedirects false)
//   NanoMenuPS3Menu clock          curl -sI --max-time 8 URL              (headOnly, followRedirects false)
//
// The setup wizard's time-zone lookup still runs curl through popen, and the clock's is the Clock
// seam's own (platform/firmware/Clock.cpp, platform/seams/Clock.h).
//
// The sites ran curl through popen with the words shell-quoted ("... 2>/dev/null"); here the same
// words go to execv without the shell, stdout to a pipe and stderr to /dev/null (or the diagnostics
// file). The shell only split the words, so curl sees the same argument vector; the setup and clock
// sites' bare "curl" was /system/bin/curl on Android's PATH.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/Http.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <log/log.h>

namespace nanoseam {
namespace http {

namespace {

constexpr const char* kCurl = "/system/bin/curl";
constexpr const char* kNetHelper = "/system/bin/gammaos-net";
constexpr int kPollMs = 100;  // how often a running program is checked for a cancel
// Before the final address curl prints behind the body (-w) for Request::wantFinalUrl.
constexpr const char* kFinalUrlMark = "\nthimsy-final-url:";

// curl's words for `r`, in the order the fetch sites wrote them. `outPath` non-empty adds -o.
std::vector<std::string> curlArgv(const Request& r, const std::string& outPath) {
    std::vector<std::string> a = {kCurl, r.headOnly ? "-sI" : "-s"};
    if (r.failOnError) a.push_back("-f");
    if (r.followRedirects) a.push_back("-L");
    if (r.timeoutSec > 0) {
        a.push_back("--max-time");
        a.push_back(std::to_string(r.timeoutSec));
    }
    if (r.acceptIcy) a.push_back("--http0.9");
    for (const std::string& h : r.headers) {
        a.push_back("-H");
        a.push_back(h);
    }
    if (r.rangeFirst >= 0) {
        a.push_back("-r");
        a.push_back(std::to_string(r.rangeFirst) + "-" + (r.rangeLast >= 0 ? std::to_string(r.rangeLast) : ""));
    }
    if (!r.userAgent.empty()) {
        a.push_back("-A");
        a.push_back(r.userAgent);
    }
    if (!outPath.empty()) {
        a.push_back("-o");
        a.push_back(outPath);
    }
    a.push_back(r.url);
    return a;
}

struct Child {
    pid_t pid = -1;
    int out = -1;  // the read end of the program's stdout, or -1
};

// Starts argv[0] with argv. pipeOut: its stdout to a pipe (Child::out); otherwise to the
// diagnostics file (or /dev/null). stderr to the diagnostics file (or /dev/null), as "2>/dev/null"
// did. Only async-signal-safe calls between fork and exec.
bool spawn(const std::vector<std::string>& argv, bool pipeOut, const std::string& diagLog, Child* c) {
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const std::string& s : argv) cargv.push_back(const_cast<char*>(s.c_str()));
    cargv.push_back(nullptr);
    int fds[2] = {-1, -1};
    if (pipeOut && pipe2(fds, O_CLOEXEC) != 0) {
        ALOGE("http: pipe failed: %s", strerror(errno));
        return false;
    }
    const char* errPath = diagLog.empty() ? "/dev/null" : diagLog.c_str();
    const int errFlags = diagLog.empty() ? O_WRONLY : (O_WRONLY | O_CREAT | O_APPEND);
    const pid_t pid = fork();
    if (pid < 0) {
        ALOGE("http: fork failed: %s", strerror(errno));
        if (fds[0] >= 0) close(fds[0]);
        if (fds[1] >= 0) close(fds[1]);
        return false;
    }
    if (pid == 0) {
        const int err = open(errPath, errFlags, 0644);
        if (pipeOut) {
            dup2(fds[1], STDOUT_FILENO);
        } else if (err >= 0) {
            dup2(err, STDOUT_FILENO);
        }
        if (err >= 0) {
            dup2(err, STDERR_FILENO);
            if (err > STDERR_FILENO) close(err);
        }
        execv(cargv[0], cargv.data());
        _exit(127);
    }
    if (pipeOut) close(fds[1]);
    c->pid = pid;
    c->out = pipeOut ? fds[0] : -1;
    return true;
}

// Waits for the program and returns its exit status (-1 when it did not exit normally). early: the
// caller stopped reading (cancel, cap), so the program is told to stop first; closing the pipe
// alone, as pclose did, would leave an idle stream's curl waiting for its next write.
int finish(Child* c, bool early) {
    if (c->out >= 0) {
        close(c->out);
        c->out = -1;
    }
    if (c->pid <= 0) return -1;
    if (early) kill(c->pid, SIGTERM);
    int status = 0;
    while (waitpid(c->pid, &status, 0) < 0 && errno == EINTR) {
    }
    c->pid = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// Reads the program's stdout to `sink` until it ends, the sink refuses, the cap is passed or
// `cancel` says stop. Fills the response's bytes, transportCode and status (not httpCode).
template <class Sink>
void pump(Child* c, Sink&& sink, int64_t maxBytes, const CancelFn& cancel, Response* r) {
    bool cancelled = false, capped = false;
    std::vector<char> buf(65536);
    while (true) {
        if (cancel && cancel()) {
            cancelled = true;
            break;
        }
        struct pollfd p = {c->out, POLLIN, 0};
        const int pr = poll(&p, 1, kPollMs);
        if (pr < 0 && errno != EINTR) break;
        if (pr <= 0) continue;
        const ssize_t n = read(c->out, buf.data(), buf.size());
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }
        if (n == 0) break;  // the program closed its stdout: it is ending
        size_t take = static_cast<size_t>(n);
        if (maxBytes >= 0 && r->bytes + static_cast<int64_t>(take) > maxBytes) {
            take = static_cast<size_t>(maxBytes - r->bytes);
            capped = true;
        }
        if (take > 0 && !sink(buf.data(), take)) {
            cancelled = true;
            break;
        }
        r->bytes += static_cast<int64_t>(take);
        if (capped) break;
    }
    r->transportCode = finish(c, cancelled || capped);
    r->status = cancelled ? Status::Cancelled : capped ? Status::CapReached : statusForCurlCode(r->transportCode);
}

// The headers curl -I printed, into the response (the last answer's, after any redirect).
void parseHeaders(const std::string& text, Response* r) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        addHeaderLine(text.substr(pos, nl - pos), &r->headers, &r->httpCode);
        pos = nl + 1;
    }
    if (r->status == Status::Ok && r->httpCode >= 400) r->status = Status::HttpError;
}

// Takes the final address curl printed behind the body (-w) out of *text and into the response. The body
// was read past maxBytes to have room for it: a longer one is cut to that here.
void takeFinalUrl(int64_t maxBytes, std::string* text, Response* r) {
    const std::string mark = kFinalUrlMark;
    const size_t at = text->rfind(mark);
    if (at != std::string::npos) {
        r->finalUrl = text->substr(at + mark.size());
        text->resize(at);
    }
    if (static_cast<int64_t>(text->size()) > maxBytes) {
        text->resize(static_cast<size_t>(maxBytes));
        r->status = Status::CapReached;
    }
    r->bytes = static_cast<int64_t>(text->size());
}

int64_t fileSize(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_size) : -1;
}

// Waits for a program that writes `path` itself (or `partPath` first, then renames it), reporting
// the size of the file being written as progress, and stops it on a cancel or when that file
// passes maxBytes. A stop removes the file being written: `path`, or only `partPath`. With
// neither a cancel nor a cap nor a progress callback it waits as the theme installer's helper did
// (one blocking waitpid).
void watchFile(Child* c, const std::string& path, const std::string& partPath, const ProgressFn& progress,
               const CancelFn& cancel, int64_t maxBytes, Response* r) {
    bool cancelled = false, capped = false;
    if (c->out < 0 && !cancel && !progress && maxBytes < 0) {
        r->transportCode = finish(c, false);
    } else {
        int64_t last = -1;
        while (true) {
            if (c->out >= 0) {  // curl -o: drain its (silent) stdout as the popen sites did
                struct pollfd p = {c->out, POLLIN, 0};
                if (poll(&p, 1, kPollMs) > 0) {
                    char drain[256];
                    const ssize_t n = read(c->out, drain, sizeof drain);
                    if (n == 0) break;
                    if (n < 0 && errno != EINTR && errno != EAGAIN) break;
                }
            } else {
                int status = 0;
                const pid_t w = waitpid(c->pid, &status, WNOHANG);
                if (w == c->pid) {
                    c->pid = -1;
                    r->transportCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
                    break;
                }
                if (w < 0 && errno != EINTR) break;
                usleep(kPollMs * 1000);
            }
            // gammaos-net: only the part file grows; `path` is the old file until the rename.
            const int64_t size = fileSize(partPath.empty() ? path : partPath);
            if (progress && size >= 0 && size != last) progress(size, -1);
            last = size;
            if (maxBytes >= 0 && size > maxBytes) {
                capped = true;
                break;
            }
            if (cancel && cancel()) {
                cancelled = true;
                break;
            }
        }
        if (c->pid > 0) r->transportCode = finish(c, cancelled || capped);
        if (c->out >= 0) {
            close(c->out);
            c->out = -1;
        }
    }
    if (cancelled || capped) {
        // curl -o was writing `path` itself: remove it. gammaos-net writes `partPath` and renames it
        // only when done, so `path` is still the old whole file (or, after a rename just before the
        // stop, the new whole one): remove only the part file.
        if (partPath.empty()) {
            unlink(path.c_str());
        } else {
            unlink(partPath.c_str());
        }
        r->status = cancelled ? Status::Cancelled : Status::CapReached;
        r->bytes = 0;
        return;
    }
    const int64_t size = fileSize(path);
    r->bytes = size > 0 ? size : 0;
    if (maxBytes >= 0 && size > maxBytes) {  // the program finished between two looks
        unlink(path.c_str());
        r->status = Status::CapReached;
        r->bytes = 0;
        return;
    }
    if (progress && size >= 0) progress(size, size);
    r->status = statusForCurlCode(r->transportCode);
}

}  // namespace

Response get(const Request& req, std::string* body, int64_t maxBytes, const CancelFn& cancel) {
    Response r;
    if (body) body->clear();
    if (!requestAllowed(req) || maxBytes < 0) {
        r.status = Status::BadRequest;
        return r;
    }
    const bool finalUrl = req.wantFinalUrl && !req.headOnly;
    std::vector<std::string> argv = curlArgv(req, "");
    if (finalUrl) argv.insert(argv.end() - 1, {"-w", std::string(kFinalUrlMark) + "%{url_effective}"});
    Child c;
    if (!spawn(argv, true, req.diagLog, &c)) return r;
    std::string own;
    std::string& text = body && !req.headOnly ? *body : own;
    const int64_t room = finalUrl ? static_cast<int64_t>(2 * kMaxUrlLength) : 0;
    pump(&c, [&](const char* d, size_t n) { text.append(d, n); return true; },
         req.headOnly ? -1 : maxBytes + room, cancel, &r);
    if (req.headOnly) {
        parseHeaders(text, &r);
        r.bytes = 0;
    } else if (finalUrl) {
        takeFinalUrl(maxBytes, &text, &r);
    }
    if (!r.ok()) ALOGW("http: get %s: %s (rc %d)", urlForLog(req.url).c_str(), statusName(r.status), r.transportCode);
    return r;
}

Response stream(const Request& req, const ChunkFn& onChunk, int64_t maxBytes, const CancelFn& cancel) {
    Response r;
    if (!requestAllowed(req) || req.headOnly || !onChunk) {
        r.status = Status::BadRequest;
        return r;
    }
    Child c;
    if (!spawn(curlArgv(req, ""), true, req.diagLog, &c)) return r;
    pump(&c, onChunk, maxBytes, cancel, &r);
    if (!r.ok() && r.status != Status::Cancelled) {
        ALOGW("http: stream %s: %s (rc %d)", urlForLog(req.url).c_str(), statusName(r.status), r.transportCode);
    }
    return r;
}

Response download(const Request& req, const std::string& path, const ProgressFn& progress,
                  const CancelFn& cancel, int64_t maxBytes) {
    Response r;
    if (!requestAllowed(req) || req.headOnly || path.empty()) {
        r.status = Status::BadRequest;
        return r;
    }
    Child c;
    if (req.systemNetwork) {
        // The theme installer's fetch: the framework helper (an app_process with a validated network
        // and the Wi-Fi proxy), stdout and stderr to the diagnostics file as esdeRunProc's were. It
        // writes `path`.part and renames it itself. Its exit status is not curl's.
        if (!spawn({kNetHelper, "download", req.url, path}, false, req.diagLog, &c)) return r;
        watchFile(&c, path, path + ".part", progress, cancel, maxBytes, &r);
        if (r.status != Status::Cancelled && r.status != Status::CapReached) {
            r.status = r.transportCode == 0 ? Status::Ok : Status::Network;
        }
    } else {
        if (!spawn(curlArgv(req, path), true, req.diagLog, &c)) return r;
        watchFile(&c, path, "", progress, cancel, maxBytes, &r);
    }
    if (!r.ok()) ALOGW("http: download %s: %s (rc %d)", urlForLog(req.url).c_str(), statusName(r.status), r.transportCode);
    return r;
}

}  // namespace http
}  // namespace nanoseam
