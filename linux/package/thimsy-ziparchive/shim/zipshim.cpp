// SPDX-License-Identifier: MIT
//
// What Thimsy's libbase and liblog stand-ins declare (private/android-base/*.h, private/log/log.h),
// linked into libziparchive by build/Makefile (thimsy-ziparchive; docs/linux/DECISIONS.md
// CU-ARCHIVE-2). Written from the documented behaviour of libbase and liblog, not copied from them.
//
// Logging goes to stderr, where Nano's own log goes on Linux (the session keeps it), one line per
// message, warnings and above. Every function here leaves errno as it found it, except the read and
// write loops, whose errno is the answer.

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <string>

#include "android-base/file.h"
#include "android-base/logging.h"
#include "android-base/mapped_file.h"
#include "log/log.h"

namespace {

constexpr int kPrioWarn = 5;    // liblog's ANDROID_LOG_WARN: lower ones are dropped
constexpr int kPrioFatal = 7;
constexpr size_t kLineMax = 1024;

char prioLetter(int prio) {
    static const char kLetters[] = "??VDIWEF";
    return prio >= 0 && prio < 8 ? kLetters[prio] : '?';
}

const char* baseName(const char* path) {
    if (path == nullptr) return "?";
    const char* slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

void writeLine(int prio, const char* tag, const char* text) {
    fprintf(stderr, "%c %s: %s\n", prioLetter(prio), tag != nullptr && *tag != '\0' ? tag : "ziparchive", text);
}

}  // namespace

extern "C" void thimsy_zipshim_log(int prio, const char* tag, const char* fmt, ...) {
    if (prio < kPrioWarn) return;
    const int savedErrno = errno;
    char line[kLineMax];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt != nullptr ? fmt : "", ap);
    va_end(ap);
    writeLine(prio, tag, line);
    errno = savedErrno;
}

extern "C" int thimsy_zipshim_error_write_log(int tag, const char* sub_tag) {
    thimsy_zipshim_log(kPrioWarn, "ziparchive", "security event %#x %s", static_cast<unsigned>(tag),
                       sub_tag != nullptr ? sub_tag : "");
    return 0;
}

namespace thimsy_zipshim {

LogMessage::LogMessage(const char* file, unsigned line, LogSeverity severity, int error)
    : mFile(file), mLine(line), mSeverity(severity), mError(error) {}

LogMessage::~LogMessage() {
    if (mSeverity < WARNING) return;
    const int savedErrno = errno;
    std::string text = mBuffer.str();
    if (mError >= 0) {
        text += ": ";
        text += strerror(mError);
    }
    const int prio = mSeverity == WARNING ? kPrioWarn : mSeverity == ERROR ? 6 : kPrioFatal;
    char where[256];
    snprintf(where, sizeof where, "%s:%u] ", baseName(mFile), mLine);
    writeLine(prio, "ziparchive", (std::string(where) + text).c_str());
    if (mSeverity == FATAL) {
        fflush(stderr);
        abort();
    }
    errno = savedErrno;
}

}  // namespace thimsy_zipshim

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {

bool ReadFully(int fd, void* data, size_t byte_count) {
    uint8_t* p = static_cast<uint8_t*>(data);
    while (byte_count > 0) {
        const ssize_t n = TEMP_FAILURE_RETRY(read(fd, p, byte_count));
        if (n <= 0) return false;   // an error (errno set) or the end of the file
        p += n;
        byte_count -= static_cast<size_t>(n);
    }
    return true;
}

bool ReadFullyAtOffset(int fd, void* data, size_t byte_count, off64_t offset) {
    uint8_t* p = static_cast<uint8_t*>(data);
    while (byte_count > 0) {
        // build/Makefile sets _FILE_OFFSET_BITS=64, so off_t holds any off64_t.
        const ssize_t n = TEMP_FAILURE_RETRY(pread(fd, p, byte_count, static_cast<off_t>(offset)));
        if (n <= 0) return false;
        p += n;
        byte_count -= static_cast<size_t>(n);
        offset += n;
    }
    return true;
}

bool WriteFully(int fd, const void* data, size_t byte_count) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    while (byte_count > 0) {
        const ssize_t n = TEMP_FAILURE_RETRY(write(fd, p, byte_count));
        if (n < 0) return false;
        if (n == 0) {   // a write that takes nothing would loop for ever
            errno = EIO;
            return false;
        }
        p += n;
        byte_count -= static_cast<size_t>(n);
    }
    return true;
}

std::unique_ptr<MappedFile> MappedFile::FromFd(int fd, off64_t offset, size_t length, int prot) {
    static const long kPageSize = sysconf(_SC_PAGESIZE);
    const off64_t page = kPageSize > 0 ? kPageSize : 4096;
    if (offset < 0) {
        errno = EINVAL;
        return nullptr;
    }
    const size_t slop = static_cast<size_t>(offset % page);
    if (length > SIZE_MAX - slop) {
        errno = EOVERFLOW;
        return nullptr;
    }
    void* base = mmap(nullptr, length + slop, prot, MAP_SHARED, fd, static_cast<off_t>(offset - static_cast<off64_t>(slop)));
    if (base == MAP_FAILED) {
        // mmap refuses an empty mapping; an empty window is still a valid answer.
        if (errno == EINVAL && length == 0) return std::unique_ptr<MappedFile>(new MappedFile(nullptr, 0, 0));
        return nullptr;
    }
    return std::unique_ptr<MappedFile>(new MappedFile(static_cast<char*>(base), length, slop));
}

MappedFile::~MappedFile() {
    if (mBase != nullptr) {
        const int savedErrno = errno;
        munmap(mBase, mSize + mSlop);
        errno = savedErrno;
    }
}

}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
