// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/mapped_file.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Written from the documented
// behaviour, not copied from libbase: a read-only window of a file mapped with mmap at any offset
// (the mapping starts at the page below it), unmapped when the object dies. libziparchive maps a
// zip's central directory with it. Defined in ../../zipshim.cpp.

#pragma once

#include <stddef.h>
#include <sys/mman.h>
#include <sys/types.h>

#include <memory>

#include "android-base/macros.h"
#include "android-base/off64_t.h"

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {

class MappedFile {
  public:
    // length bytes of fd from offset, with mmap's prot (PROT_READ). nullptr when mmap fails, but a
    // zero-length window (which mmap refuses with EINVAL) is an empty object with no data.
    static std::unique_ptr<MappedFile> FromFd(int fd, off64_t offset, size_t length, int prot);
    static std::unique_ptr<MappedFile> FromOsHandle(int handle, off64_t offset, size_t length, int prot) {
        return FromFd(handle, offset, length, prot);
    }
    ~MappedFile();

    // The first byte at the offset asked for (nullptr for an empty window), and the length asked for.
    char* data() const { return mBase == nullptr ? nullptr : mBase + mSlop; }
    size_t size() const { return mSize; }

  private:
    MappedFile(char* base, size_t size, size_t slop) : mBase(base), mSize(size), mSlop(slop) {}

    char* mBase;    // what mmap returned (page-aligned), or nullptr
    size_t mSize;   // the length asked for
    size_t mSlop;   // the offset's distance from the page below it
    DISALLOW_COPY_AND_ASSIGN(MappedFile);
};

}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
