// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Power.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <string>

namespace thimsy {
namespace charge {

namespace {

bool writeFile(const std::string& path, const std::string& value, std::string* err) {
    const int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = path + ": " + strerror(errno);
        return false;
    }
    const ssize_t n = write(fd, value.data(), value.size());
    const int e = errno;
    close(fd);
    if (n != static_cast<ssize_t>(value.size())) {
        if (err) *err = path + ": " + strerror(n < 0 ? e : EIO);
        return false;
    }
    return true;
}

}  // namespace

void setBacklightPower(const std::string& root, bool on) {
    const std::string dir = root + "/sys/class/backlight";
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        writeFile(dir + "/" + e->d_name + "/bl_power", on ? "0" : "4", nullptr);
    }
    closedir(d);
}

bool suspendFor(const std::string& root, long seconds, std::string* err) {
    const std::string alarm = root + "/sys/class/rtc/rtc0/wakealarm";
    if (!writeFile(alarm, "0", err)) return false;
    if (!writeFile(alarm, "+" + std::to_string(seconds < 1 ? 1 : seconds), err)) return false;
    return writeFile(root + "/sys/power/state", "mem", err);
}

}  // namespace charge
}  // namespace thimsy
