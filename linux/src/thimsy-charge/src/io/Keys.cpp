// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Keys.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

namespace thimsy {
namespace charge {

namespace {

constexpr size_t kKeyBytes = KEY_MAX / 8 + 1;

bool testBit(const unsigned char* bits, int bit) { return (bits[bit / 8] >> (bit % 8)) & 1; }

}  // namespace

PowerKeys::~PowerKeys() {
    for (int fd : fds_) {
        ioctl(fd, EVIOCGRAB, 0);
        close(fd);
    }
}

bool PowerKeys::open(const std::string& root, const std::string& name, std::string* err) {
    const std::string dir = root + "/dev/input";
    std::vector<std::string> nodes;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (strncmp(e->d_name, "event", 5) == 0) nodes.push_back(e->d_name);
        }
        closedir(d);
    }
    std::sort(nodes.begin(), nodes.end());
    for (const std::string& n : nodes) {
        const std::string path = dir + "/" + n;
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char devName[256];
        memset(devName, 0, sizeof devName);
        if (ioctl(fd, EVIOCGNAME(sizeof devName - 1), devName) < 0) devName[0] = '\0';
        unsigned char keys[kKeyBytes];
        memset(keys, 0, sizeof keys);
        const bool hasPower = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0 && testBit(keys, KEY_POWER);
        const bool wanted = name.empty() ? hasPower : (name == devName && hasPower);
        if (!wanted) {
            close(fd);
            continue;
        }
        if (ioctl(fd, EVIOCGRAB, 1) != 0) {
            // Read it all the same: the screen still works; the session may also see the key.
            fprintf(stderr, "thimsy-charge: %s (%s): EVIOCGRAB failed: %s\n", path.c_str(), devName, strerror(errno));
        }
        // Once, after the grab and before the first read(): the kernel empties this descriptor's
        // queue of key events here, so the state is the truth and only later events follow.
        unsigned char state[kKeyBytes];
        memset(state, 0, sizeof state);
        if (ioctl(fd, EVIOCGKEY(sizeof state), state) >= 0 && testBit(state, KEY_POWER)) downAtOpen_ = true;
        fds_.push_back(fd);
    }
    if (fds_.empty()) {
        if (err) *err = name.empty() ? "no input device reports KEY_POWER" : "no input device named '" + name + "' with KEY_POWER";
        return false;
    }
    return true;
}

bool PowerKeys::read(int fd, const std::function<void(bool down)>& onKey) {
    struct input_event ev[32];
    for (;;) {
        const ssize_t n = ::read(fd, ev, sizeof ev);
        if (n < 0) {
            if (errno == EINTR) continue;
            return errno == EAGAIN || errno == EWOULDBLOCK;   // EAGAIN: all read
        }
        if (n == 0) return false;   // evdev never gives end of file: the node is gone
        const size_t count = static_cast<size_t>(n) / sizeof ev[0];
        for (size_t i = 0; i < count; ++i) {
            if (ev[i].type != EV_KEY || ev[i].code != KEY_POWER) continue;
            if (ev[i].value == 1) onKey(true);
            if (ev[i].value == 0) onKey(false);
        }
    }
}

void PowerKeys::drop(int fd) {
    auto it = std::find(fds_.begin(), fds_.end(), fd);
    if (it == fds_.end()) return;
    fds_.erase(it);
    ioctl(fd, EVIOCGRAB, 0);
    close(fd);
}

}  // namespace charge
}  // namespace thimsy
