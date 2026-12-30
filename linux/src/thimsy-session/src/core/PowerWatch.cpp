// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/PowerWatch.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "core/VolumePolicy.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

const char* toString(PowerStep s) {
    switch (s) {
        case PowerStep::Orderly: return "orderly";
        case PowerStep::Forced: return "forced";
        case PowerStep::Guard: return "guard";
        case PowerStep::Emergency: return "emergency";
    }
    return "?";
}

PowerWatch::PowerWatch(PowerWatchConfig config) : config_(config) {}

void PowerWatch::onKey(bool down, Ms t) {
    if (down) {
        // Every press starts a hold, also after a release the session missed: a missed release
        // never makes a later short press look long.
        held_ = true;
        heldSince_ = t;
    } else {
        held_ = false;
    }
}

void PowerWatch::noteResumed(Ms now) {
    lastTick_ = now;
    if (underwaySince_ >= 0) return;   // a shutdown under way goes on being watched
    held_ = false;
    triggered_ = false;
}

std::vector<PowerStep> PowerWatch::onTick(Ms now, KeyState physical, bool underway) {
    std::vector<PowerStep> out;
    lastTick_ = now;
    // The kernel's own state: a release the session did not see ends the hold.
    if (held_ && physical == KeyState::Up) held_ = false;

    if (!triggered_) {
        if (held_ && now - heldSince_ >= config_.orderlyMs) {
            triggered_ = true;
            triggerAt_ = heldSince_;
            if (underway) {
                // Nano (or a power verb) started one already: watch it.
                underwaySince_ = now;
                out.push_back(PowerStep::Guard);
            } else {
                out.push_back(PowerStep::Orderly);
            }
        }
        return out;
    }

    if (underwaySince_ < 0) {
        if (underway) {
            underwaySince_ = now;
            out.push_back(PowerStep::Guard);
        } else if (now - triggerAt_ >= config_.forcedMs) {
            if (held_ && heldSince_ == triggerAt_) {
                out.push_back(PowerStep::Forced);
                underwaySince_ = now;
                out.push_back(PowerStep::Guard);
            } else {
                triggered_ = false;   // let go before then with nothing under way: start over
            }
        }
        return out;
    }

    if (!emergencyDone_ && now - underwaySince_ >= config_.emergencyMs) {
        emergencyDone_ = true;
        out.push_back(PowerStep::Emergency);
    }
    return out;
}

Ms PowerWatch::nextDeadline() const {
    if (!triggered_) return held_ ? heldSince_ + config_.orderlyMs : kNever;
    if (underwaySince_ < 0) return earliest(lastTick_ + config_.pollMs, triggerAt_ + config_.forcedMs);
    if (!emergencyDone_) return underwaySince_ + config_.emergencyMs;
    return kNever;
}

// ---- On the device -------------------------------------------------------------------------------

namespace {

bool bitSet(const unsigned char* bits, int bit) { return (bits[bit / 8] & (1u << (bit % 8))) != 0; }

// mountinfo's octal escapes (\040 for a space, \011, \012, \134) back to the path's bytes.
std::string unescapeMountPath(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3' &&
            s[i + 2] >= '0' && s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
            out += static_cast<char>((s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0'));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

void kmsgLine(const char* text) {
    int fd = open("/dev/kmsg", O_WRONLY | O_APPEND | O_CLOEXEC);
    if (fd < 0) return;
    ssize_t n = write(fd, text, strlen(text));
    (void)n;
    close(fd);
}

}  // namespace

KeyState powerKeyState(const std::vector<int>& fds) {
    bool answered = false;
    for (int fd : fds) {
        unsigned char caps[KEY_MAX / 8 + 1];
        memset(caps, 0, sizeof caps);
        // Only a node that has the key counts (the volume keys' node and the Thimsy Gamepad do not).
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof caps), caps) < 0 || !bitSet(caps, KEY_POWER)) continue;
        unsigned char state[KEY_MAX / 8 + 1];
        memset(state, 0, sizeof state);
        if (ioctl(fd, EVIOCGKEY(sizeof state), state) < 0) continue;
        answered = true;
        if (bitSet(state, KEY_POWER)) return KeyState::Down;
    }
    return answered ? KeyState::Up : KeyState::Unknown;
}

std::string shutdownLine(const std::string& verb, Ms asked, Ms closed) {
    char times[64];
    snprintf(times, sizeof times, " %lld.%02lld %lld.%02lld\n", static_cast<long long>(asked / 1000),
             static_cast<long long>(asked % 1000 / 10), static_cast<long long>(closed / 1000),
             static_cast<long long>(closed % 1000 / 10));
    return verb + times;
}

void emergencyPowerOff(bool reboot) {
    kmsgLine("thimsy-session: emergency power-off: sync, read-only remount, kernel power-off\n");
    sync();
    std::string text;
    if (readFile("/proc/self/mountinfo", &text)) {
        const std::vector<MountInfo> mounts = parseMountInfo(text);
        // The innermost first: a mount under another is listed after it.
        for (auto it = mounts.rbegin(); it != mounts.rend(); ++it) {
            if (it->source.compare(0, 5, "/dev/") != 0) continue;   // block-backed only
            const std::string mp = unescapeMountPath(it->mountPoint);
            mount(nullptr, mp.c_str(), nullptr, MS_REMOUNT | MS_RDONLY, nullptr);
        }
    }
    sync();
    ::reboot(reboot ? RB_AUTOBOOT : RB_POWER_OFF);
}

pid_t startShutdownGuard(Ms delayMs, bool reboot) {
    const pid_t pid = fork();
    if (pid != 0) return pid;   // the session: the guard's pid, or -1
    // The guard. The session blocks its signals for its signalfd; the guard takes them as usual,
    // so init's SIGTERM at the end of a clean shutdown ends it.
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    signal(SIGTERM, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    setsid();   // a group of its own: no group signal of the session's reaches it
    for (int fd = 3; fd < 1024; ++fd) close(fd);   // the session's nodes and sockets
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += static_cast<time_t>(delayMs / 1000);
    until.tv_nsec += static_cast<long>((delayMs % 1000) * 1000000);
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec += 1;
        until.tv_nsec -= 1000000000L;
    }
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, nullptr) == EINTR) {
    }
    emergencyPowerOff(reboot);
    _exit(1);
}

}  // namespace session
}  // namespace thimsy
