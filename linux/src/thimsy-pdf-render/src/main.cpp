// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-pdf-render <file>: draws one PDF's pages for Nano's manual viewer (linux/docs/manuals.md;
// DECISIONS.md CU-PDF). Nano starts it per open manual with standard input and output on a socket
// and speaks core/Protocol.h's protocol. It holds the document open, so a page turn costs one page's
// drawing, not a new parse of the file.
//
// Before anything else it makes itself cheap to lose: its address space is capped at
// kAddressSpaceBytes, the OOM killer is asked to take it first, and a broken pipe is an error, not a
// signal. A damaged PDF can then cost this process, never Nano. It is no sandbox: it runs as Nano's
// user, with that user's files; a page that takes too long is Nano's to end (PdfLinux.h's limits).

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <poppler-global.h>

#include "core/Protocol.h"
#include "io/PopplerDoc.h"

using namespace thimsy::pdfrender;

namespace {

// The helper's address space: one 4096 x 4096 page is 64 MiB in Poppler's bitmap and 64 MiB again
// as the reply, plus the document and Poppler's caches. TODO Phase 0 (CU-PDF-7): measure the peak on
// a large scanned manual on a 1 GB RK3566 and set this from it.
constexpr rlim_t kAddressSpaceBytes = 768ull << 20;
// Poppler's complaints about a damaged file: the first few go to standard error (Nano's log).
constexpr int kMaxDebugLines = 20;

int gDebugLines = 0;

void popplerDebug(const std::string& msg, void*) {
    if (gDebugLines++ < kMaxDebugLines) fprintf(stderr, "thimsy-pdf-render: %s\n", msg.c_str());
}

void limitSelf() {
    struct rlimit rl;
    if (getrlimit(RLIMIT_AS, &rl) == 0 && (rl.rlim_max == RLIM_INFINITY || rl.rlim_max > kAddressSpaceBytes)) {
        rl.rlim_cur = kAddressSpaceBytes;
        rl.rlim_max = kAddressSpaceBytes;
        setrlimit(RLIMIT_AS, &rl);
    }
    int fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        const char v[] = "1000";
        if (write(fd, v, sizeof v - 1) < 0) {}
        close(fd);
    }
    signal(SIGPIPE, SIG_IGN);
}

bool writeAll(const void* data, size_t n) {
    const char* p = static_cast<const char*>(data);
    while (n > 0) {
        const ssize_t w = write(1, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

bool writeAll(const std::string& s) { return writeAll(s.data(), s.size()); }

// Reads one line from standard input into *line (without '\n'). False at the end of input, on an
// error, or for a line over kMaxLine (the caller is not Nano, or is broken: the helper ends).
bool readLine(std::string* buf, std::string* line) {
    for (;;) {
        const size_t nl = buf->find('\n');
        if (nl != std::string::npos) {
            if (nl > kMaxLine) return false;
            line->assign(*buf, 0, nl);
            buf->erase(0, nl + 1);
            return true;
        }
        if (buf->size() > kMaxLine) return false;
        char tmp[256];
        const ssize_t n = read(0, tmp, sizeof tmp);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        buf->append(tmp, (size_t)n);
    }
}

}  // namespace

int main(int argc, char** argv) {
    limitSelf();
    if (argc != 2 || argv[1][0] == '\0') {
        fprintf(stderr, "usage: thimsy-pdf-render <file.pdf>  (requests on standard input; linux/docs/manuals.md)\n");
        return 2;
    }
    poppler::set_debug_error_function(popplerDebug, nullptr);

    PopplerDoc::OpenError err = PopplerDoc::OpenError::None;
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(argv[1], &err);
    if (!doc) {
        writeAll(errorReply(err == PopplerDoc::OpenError::Password ? "password" : "open"));
        return 0;
    }
    if (!writeAll(openOkReply(doc->pages()))) return 0;

    std::string buf, line;
    std::vector<uint8_t> px;
    while (readLine(&buf, &line)) {
        const Request r = parseRequest(line);
        switch (r.kind) {
            case Request::Quit:
                return 0;
            case Request::Size: {
                double w = 0.0, h = 0.0;
                if (!writeAll(doc->shownSize(r.page, &w, &h) ? sizeReply(w, h) : errorReply("page"))) return 0;
                break;
            }
            case Request::Render: {
                if (r.page >= doc->pages()) {
                    if (!writeAll(errorReply("page"))) return 0;
                    break;
                }
                if (!doc->render(r.page, r.w, r.h, &px)) {
                    if (!writeAll(errorReply("render"))) return 0;
                    break;
                }
                if (!writeAll(renderHeader(r.w, r.h)) || !writeAll(px.data(), px.size())) return 0;
                // The pixels are not kept: the next page may be another size, and memory matters
                // more than an allocation per page.
                std::vector<uint8_t>().swap(px);
                break;
            }
            case Request::Bad:
                if (!writeAll(errorReply("request"))) return 0;
                break;
        }
    }
    return 0;
}
