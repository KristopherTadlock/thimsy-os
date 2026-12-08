// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/utf8.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Outside Windows, libbase's
// utf8 namespace is the C library's own functions: file names are bytes, UTF-8 by convention.

#pragma once

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {
namespace utf8 {

using ::fopen;
using ::mkdir;
using ::open;
using ::unlink;

}  // namespace utf8
}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
