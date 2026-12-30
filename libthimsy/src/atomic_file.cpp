// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The header's functions over rust/crates/thimsy-base/src/atomic_file.rs.
#include "thimsy/atomic_file.h"

#include <errno.h>
#include <stdint.h>

#include "ffi.h"

namespace thimsy {
namespace {

// The callers read errno after a false.
bool done(int32_t e) {
    if (e != 0) errno = e;
    return e == 0;
}

}  // namespace

bool writeFileAtomic(const std::string& path, std::string_view data, const AtomicWriteOptions& opts, std::string* err) {
    return done(thimsy_file_write(ffi::text(path), ffi::text(data), opts.mode, opts.durable, opts.keepOwner, ffi::assign, err));
}

bool readFile(const std::string& path, std::string* out) {
    return done(thimsy_file_read(ffi::text(path), false, 0, ffi::assign, out));
}

bool readRegularFile(const std::string& path, std::string* out) { return readRegularFile(path, out, SIZE_MAX); }

bool readRegularFile(const std::string& path, std::string* out, size_t maxBytes) {
    return done(thimsy_file_read(ffi::text(path), true, maxBytes, ffi::assign, out));
}

std::string atomicTempPrefix(const std::string& path) {
    std::string out;
    thimsy_file_temp_prefix(ffi::text(path), ffi::assign, &out);
    return out;
}

void removeStaleTemps(const std::string& path) { thimsy_file_remove_stale_temps(ffi::text(path)); }

bool makeDirs(const std::string& dir, mode_t mode) { return done(thimsy_make_dirs(ffi::text(dir), mode)); }

void setAtomicWriteTestHook(AtomicWriteHook hook) { thimsy_file_set_test_hook(hook); }

}  // namespace thimsy
