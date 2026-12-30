// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Loop.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "thimsy/atomic_file.h"

#ifndef LOOP_CONFIGURE   // Linux 5.8; a build host's headers may be older
#define LOOP_CONFIGURE 0x4C0A
struct loop_config {
    __u32 fd;
    __u32 block_size;
    struct loop_info64 info;
    __u64 reserved[8];
};
#endif

namespace thimsy {
namespace session {
namespace {

int fail(std::string* err, const std::string& what) {
    const int e = errno;
    if (err) *err = what + ": " + strerror(e);
    errno = e;
    return -1;
}

// The file's name into the device's lo_file_name (for losetup -l), cut to fit, NUL-ended.
void setLoopName(__u8* dst, const std::string& name) {
    const size_t cap = static_cast<size_t>(LO_NAME_SIZE) - 1;
    const size_t n = name.size() < cap ? name.size() : cap;
    memcpy(dst, name.data(), n);
    dst[n] = 0;
}

}  // namespace

int attachLoop(const std::string& file, bool readOnly, std::string* dev, std::string* err) {
    const int backing = open(file.c_str(), (readOnly ? O_RDONLY : O_RDWR | O_NOFOLLOW) | O_CLOEXEC);
    if (backing < 0) return fail(err, "open " + file);
    const int loop = attachLoop(backing, file, readOnly, /*directIo=*/!readOnly, dev, err);
    const int e = errno;
    close(backing);   // the loop device holds the file now
    errno = e;
    return loop;
}

int attachLoop(int backing, const std::string& file, bool readOnly, bool directIo, std::string* dev,
               std::string* err) {
    const int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
    if (ctl < 0) return fail(err, "open /dev/loop-control");
    int loop = -1;
    // Another process may take the free device between the two calls: try a few times.
    for (int attempt = 0; attempt < 4 && loop < 0; attempt++) {
        const int n = ioctl(ctl, LOOP_CTL_GET_FREE);
        if (n < 0) break;
        *dev = "/dev/loop" + std::to_string(n);
        const int fd = open(dev->c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        struct loop_config cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.fd = static_cast<__u32>(backing);
        cfg.info.lo_flags = LO_FLAGS_AUTOCLEAR | (readOnly ? LO_FLAGS_READ_ONLY : 0) | (directIo ? LO_FLAGS_DIRECT_IO : 0);
        setLoopName(cfg.info.lo_file_name, file);
        if (ioctl(fd, LOOP_CONFIGURE, &cfg) == 0) {
            loop = fd;
            break;
        }
        if (errno == EINVAL || errno == ENOTTY) {
            // A kernel before 5.8: the older calls.
            if (ioctl(fd, LOOP_SET_FD, backing) == 0) {
                struct loop_info64 info;
                memset(&info, 0, sizeof info);
                info.lo_flags = LO_FLAGS_AUTOCLEAR;   // read-only already when the backing descriptor is
                setLoopName(info.lo_file_name, file);
                if (ioctl(fd, LOOP_SET_STATUS64, &info) == 0) {
                    if (directIo) ioctl(fd, LOOP_SET_DIRECT_IO, 1ul);
                    loop = fd;
                    break;
                }
                ioctl(fd, LOOP_CLR_FD, 0);
            }
        }
        const int e = errno;
        close(fd);   // EBUSY: taken meanwhile; try the next free one
        errno = e;
    }
    if (loop < 0) fail(err, "no loop device for " + file);
    const int e = errno;
    close(ctl);
    errno = e;
    return loop;
}

std::string loopFile(const std::string& sysfsBlock, const std::string& dev) {
    if (dev.compare(0, 9, "/dev/loop") != 0 || dev.find('/', 5) != std::string::npos) return "";
    std::string text;
    if (!readFile(sysfsBlock + "/" + dev.substr(5) + "/loop/backing_file", &text)) return "";
    while (!text.empty() && text.back() == '\n') text.pop_back();
    return text;
}

}  // namespace session
}  // namespace thimsy
