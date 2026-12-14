// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-readfile: root's scripts read a name that Nano's user may have made or replaced.
//
//   thimsy-readfile [--max BYTES] FILE
//
// Writes FILE's bytes to standard output and exits 0 when FILE is a regular file under that very
// name of at most BYTES bytes (default 1 MiB). Exits 1, writing nothing to standard output, when it
// is missing, a link (not followed), a FIFO, a device or a folder (none is waited on), bigger than
// BYTES, or cannot be read; the reason goes to standard error, except for a missing file. Exits 64
// on a usage error.
//
// The shell cannot open a name without following a link or without waiting on a FIFO: "test -f"
// and then "<" leave a moment in which the name can be changed, and a FIFO put there holds the
// script until something writes to it (review round 2, what CU-REVIEW-26 and -28 left). This opens
// as libthimsy's readRegularFile does, in one step, and reads the whole file before writing any of
// it, so a reader never sees part of a file that was refused.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cstdint>
#include <string>

#include "thimsy/atomic_file.h"

namespace {

constexpr size_t kDefaultMax = 1u << 20;

int usage() {
    fputs("usage: thimsy-readfile [--max BYTES] FILE\n", stderr);
    return 64;
}

}  // namespace

int main(int argc, char** argv) {
    size_t max = kDefaultMax;
    int i = 1;
    if (i < argc && strcmp(argv[i], "--max") == 0) {
        if (i + 1 >= argc) return usage();
        const char* text = argv[i + 1];
        char* end = nullptr;
        errno = 0;
        const unsigned long long v = strtoull(text, &end, 10);
        if (!*text || *text == '-' || !end || *end || errno != 0 || v > SIZE_MAX) return usage();
        max = static_cast<size_t>(v);
        i += 2;
    }
    if (argc - i != 1 || argv[i][0] == '\0') return usage();
    const char* path = argv[i];
    std::string data;
    if (!thimsy::readRegularFile(path, &data, max)) {
        const int e = errno;
        if (e == ENOENT) return 1;
        if (e == ELOOP) {
            fprintf(stderr, "thimsy-readfile: %s is a link: not followed\n", path);
        } else if (e == EINVAL) {
            fprintf(stderr, "thimsy-readfile: %s is not a regular file\n", path);
        } else if (e == EFBIG) {
            fprintf(stderr, "thimsy-readfile: %s is over %zu bytes\n", path, max);
        } else {
            fprintf(stderr, "thimsy-readfile: %s: %s\n", path, strerror(e));
        }
        return 1;
    }
    if (!data.empty() && fwrite(data.data(), 1, data.size(), stdout) != data.size()) return 1;
    return fflush(stdout) == 0 ? 0 : 1;
}
