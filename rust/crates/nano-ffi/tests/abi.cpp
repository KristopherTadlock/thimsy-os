// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

// nano/NanoFfi.h against the library, from C++ as Nano calls it: neither compiler sees the other side's
// types, so only a call shows that the two agree. Every function the header declares is called here
// (tests/run.sh rust).
#include <stdio.h>
#include <string.h>

#include "NanoFfi.h"

static int failures = 0;

#define CHECK(what)                                              \
    do {                                                         \
        if (!(what)) {                                           \
            fprintf(stderr, "abi.cpp:%d: %s\n", __LINE__, #what); \
            failures++;                                          \
        }                                                        \
    } while (0)

int main() {
    const std::string whole = android::nanoffi::version();
    CHECK(whole.rfind("nano-ffi ", 0) == 0);
    CHECK(whole.find(", rustc ") != std::string::npos);

    // As snprintf: the length of the whole text, whatever fits, and never a byte past the size given.
    CHECK(nano_ffi_version(nullptr, 0) == whole.size());
    char out[8];
    memset(out, '#', sizeof(out));
    CHECK(nano_ffi_version(out, 0) == whole.size());
    CHECK(out[0] == '#');
    CHECK(nano_ffi_version(out, 5) == whole.size());
    CHECK(memcmp(out, "nano\0###", 8) == 0);

    if (failures == 0) printf("%s\n", whole.c_str());
    return failures == 0 ? 0 : 1;
}
