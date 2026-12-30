// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// For the test programs that link with --wrap (platform/linux/tests/platform.mk's and headless/tests'). libthimsy is
// one Rust library, whose standard library calls execvp and ioctl somewhere, so every program with it needs their
// wrappers, also a test that has no shell gate and no fake devices and calls neither. A test's own wrapper is taken
// over these, which are weak. One of these called is a test that lacks its gate: it stops there.
#include <cstdio>
#include <cstdlib>

namespace {
[[noreturn]] void unexpected(const char* what) {
    fprintf(stderr, "%s without the wrapper that this program is linked for (test/host/UnusedWraps.cpp)\n", what);
    abort();
}
}  // namespace

extern "C" {
int __wrap_execvp(const char* file, char* const argv[]);
int __wrap_ioctl(int fd, unsigned long request, ...);

__attribute__((weak)) int __wrap_execvp(const char*, char* const[]) { unexpected("execvp"); }
__attribute__((weak)) int __wrap_ioctl(int, unsigned long, ...) { unexpected("ioctl"); }
}
