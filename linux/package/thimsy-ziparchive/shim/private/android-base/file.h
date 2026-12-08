// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/file.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Only what libziparchive calls:
// the read and write loops and O_BINARY. Written from the documented behaviour, not copied from
// libbase. The functions are in an inline namespace of Thimsy's own, so a program that also links
// Nano's compat layer (whose android::base::ReadFullyAtOffset takes a borrowed_fd) never sees two
// definitions of one symbol. Defined in ../../zipshim.cpp.

#pragma once

#include <fcntl.h>
#include <stddef.h>
#include <sys/types.h>

#include <string>

#include "android-base/macros.h"
#include "android-base/off64_t.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {

// Reads exactly byte_count bytes; false on an error or an early end of file.
bool ReadFully(int fd, void* data, size_t byte_count);
// The same at an offset (pread), leaving the file position alone.
bool ReadFullyAtOffset(int fd, void* data, size_t byte_count, off64_t offset);
// Writes all of data; false on an error (errno says which).
bool WriteFully(int fd, const void* data, size_t byte_count);

}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
