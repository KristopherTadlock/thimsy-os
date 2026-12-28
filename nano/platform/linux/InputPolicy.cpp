/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The Linux input policy (InputPolicy.h): padd's intercept and its tap.

#define LOG_TAG "ThimsyInput"

#include "InputPolicy.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoAbxy.h"

namespace nanolinux {
namespace input {

namespace {

// padd's TapRecord (linux/src/thimsy-padd/src/io/Control.h): 8 bytes on the wire, host order.
constexpr size_t kRecordSize = 8;
// The largest batch read at once. padd's largest are every button and axis of Thimsy Gamepad (under 50
// records, padd's Merger::emitTo) and the keys held on one keyboard let go together (HeldKeys::letGo).
constexpr size_t kMaxPacket = 512 * kRecordSize;

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// One request on the tap connection (padd_settings.d/router.inc): one packet, never blocking.
bool request(int fd, const char* text) {
    const size_t n = strlen(text);
    return send(fd, text, n, MSG_NOSIGNAL | MSG_DONTWAIT) == static_cast<ssize_t>(n);
}

}  // namespace

namespace {
std::atomic<LinuxInputPolicy*> gActive{nullptr};

int64_t monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}
}  // namespace

LinuxInputPolicy::LinuxInputPolicy(Options options) : options_(std::move(options)) {}

LinuxInputPolicy::~LinuxInputPolicy() {
    LinuxInputPolicy* self = this;
    gActive.compare_exchange_strong(self, nullptr);
    std::lock_guard<std::mutex> lock(mu_);
    silenced_ = false;
    closeTapLocked();  // a closed connection gives its lease back at once
}

LinuxInputPolicy* active() { return gActive.load(); }

void LinuxInputPolicy::standby(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    standby_ = on;
    if (silenced_) return;  // the lease's connection: silenceGamePad(false) decides
    if (!on) {
        closeTapLocked();
        return;
    }
    if (tap_ >= 0) return;
    const int64_t now = monotonicMs();
    if (lastStandbyTryMs_ != 0 && now - lastStandbyTryMs_ < kStandbyRetryMs) return;
    lastStandbyTryMs_ = now;
    tap_ = connectTap();
    if (tap_ >= 0) ALOGI("standby: connected to %s (no lease)", options_.tapPath.c_str());
}

bool LinuxInputPolicy::drainLocked() {
    bool summoned = false;
    unsigned char buf[kMaxPacket];
    for (;;) {
        ssize_t n = recv(tap_, buf, sizeof buf, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) closeTapLocked();
            break;
        }
        if (n == 0) {
            closeTapLocked();  // padd exited: the next standby() or silence connects again
            break;
        }
        for (size_t off = 0; off + kRecordSize <= static_cast<size_t>(n); off += kRecordSize) {
            uint16_t type;
            memcpy(&type, &buf[off], sizeof type);
            if (type == kTapSummonRecord) summoned = true;
        }
    }
    return summoned;
}

size_t LinuxInputPolicy::readStandby() {
    std::lock_guard<std::mutex> lock(mu_);
    if (silenced_) return 0;
    if (wanted_) {
        // silenceGamePad(true) could not take the lease (padd was not there at that moment, as
        // while the session restarts it) and the caller is not told, so it does not ask again:
        // the menu would stay up with no pad while the game kept it. Asked again at each read
        // while the silence is still wanted, as readTap reconnects; the next read is readTap's.
        // Nothing is given back here: a lease that came with a summon is the one wanted.
        if (takeLeaseLocked())
            ALOGI("silenceGamePad: on, at a later try (padd's intercept lease; the menu reads %s)",
                  options_.tapPath.c_str());
        return 0;
    }
    if (tap_ < 0) return 0;
    // padd gives every connected client a lease with a summon (overlay.md 4.4). Read while the pad
    // is not silenced, a summon's lease is one Nano has not taken (the menu came up touch-only, or
    // not at all), and is given back so the game keeps its pad; but not at the read that finds it.
    // The parked overlay reads its show key and then this feed, and padd writes the show key before
    // it sends the summon's record, so a summon that lands between the two reads is found here
    // before the overlay has seen its show key. Given back at once, the game had its pad for one
    // pass and the overlay took it again at the next (stack review round 2, I4). Held for one more
    // read instead: the parked loop wakes on the show key's change, the overlay that shows silences
    // the pad (taking this lease, which clears it) before its next read, and a menu that did not
    // take the pad has it given back at that read. A new summon at that read starts the wait again.
    const bool summoned = drainLocked();
    if (tap_ < 0) return 0;  // padd exited: the closed connection gave the lease back
    if (summoned) {
        summonLeasePending_ = true;
        return 0;
    }
    if (summonLeasePending_) {
        summonLeasePending_ = false;
        ALOGI("standby: a summon's lease not taken: given back");
        if (!request(tap_, kTapLeaseOff)) closeTapLocked();
    }
    return 0;
}

int LinuxInputPolicy::leaseTap() const {
    int fd = connectTap();
    if (fd < 0) return -1;
    if (!request(fd, kTapLeaseOn)) {
        const int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int LinuxInputPolicy::connectTap() const {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (options_.tapPath.empty() || options_.tapPath.size() >= sizeof addr.sun_path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(addr.sun_path, options_.tapPath.data(), options_.tapPath.size());
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    // A local socket connects at once or fails; a full backlog (EAGAIN) counts as a failure.
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

void LinuxInputPolicy::closeTapLocked() {
    if (tap_ >= 0) close(tap_);
    tap_ = -1;
    summonLeasePending_ = false;  // a closed connection gives its lease back
}

nanotouch::DigitizerMount LinuxInputPolicy::digitizerMount() {
    const nanotouch::DigitizerMount m = nanotouch::mountFromDevice(
        prop(kTouchKey), prop(kTouchSwapKey), prop(kTouchInvertXKey), prop(kTouchInvertYKey));
    if (m.known) {
        ALOGI("touch: %s (swap %d, invert x %d, invert y %d)",
              m.turnWithPanel ? "turned back with the panel" : "device.json's calibration",
              m.swap ? 1 : 0, m.flipX ? 1 : 0, m.flipY ? 1 : 0);
    }
    return m;
}

bool LinuxInputPolicy::hasTouchscreen() { return nanotouch::flagText(prop(kTouchKey)); }

void LinuxInputPolicy::touchPressed(int rawX, int rawY, float x, float y) {
    touchLogged_ = true;
    ALOGI("touch: the first one: the touchscreen's %d,%d is the picture's %.0f,%.0f", rawX, rawY, x, y);
}

bool LinuxInputPolicy::takeLeaseLocked() {
    // The standby connection, when there is one: what waited on it was sent before the menu
    // took the pad (a summon's record, a batch padd sent with a summon's lease), and is
    // dropped, as the overlay's show drains the device nodes on Android. Then the lease, asked
    // again: padd's summon may have given it already, and asking twice holds one.
    if (tap_ >= 0) {
        drainLocked();
        if (tap_ >= 0 && request(tap_, kTapLeaseOn)) {
            silenced_ = true;
            summonLeasePending_ = false;  // a summon's lease still held is the one taken
            return true;
        }
        closeTapLocked();
    }
    // Connected first, then the lease asked on the same connection, so the first batch padd
    // sends once intercept is on is not missed.
    int fd = leaseTap();
    if (fd < 0) return false;
    tap_ = fd;
    silenced_ = true;
    return true;
}

bool LinuxInputPolicy::wantsDevice(const char* path) {
    if (!options_.overlay || path == nullptr) return true;
    const char* slash = strrchr(path, '/');
    const std::string file = options_.sysDir + "/class/input/" + (slash ? slash + 1 : path) + "/device/phys";
    char phys[128] = {};
    const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;
    const ssize_t n = read(fd, phys, sizeof phys - 1);
    close(fd);
    if (n <= 0) return true;
    // padd's keyboard and mouse ("thimsy-padd/keys", "thimsy-padd/mouse") are read: no game writes them.
    constexpr char kPadPhys[] = "thimsy-padd/p";
    return strncmp(phys, kPadPhys, sizeof kPadPhys - 1) != 0;
}

void LinuxInputPolicy::silenceGamePad(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    wanted_ = on;
    if (on == silenced_) return;
    if (on) {
        if (takeLeaseLocked()) {
            ALOGI("silenceGamePad: on (padd's intercept lease; the menu reads %s)", options_.tapPath.c_str());
        } else {
            // Said once; readStandby asks again while the silence is still wanted.
            ALOGW("silenceGamePad: padd's tap %s: %s; leaving the pad to the game until it answers",
                  options_.tapPath.c_str(), strerror(errno));
        }
    } else {
        // The lease given back. The connection is closed (which alone would give it back too),
        // unless it stays as the standby connection.
        bool sent = tap_ >= 0 && request(tap_, kTapLeaseOff);
        if (tap_ >= 0 && !sent)
            ALOGW("silenceGamePad: %s: %s; closing it gives the lease back", options_.tapPath.c_str(), strerror(errno));
        silenced_ = false;
        summonLeasePending_ = false;
        if (!standby_ || !sent) closeTapLocked();
        ALOGI("silenceGamePad: off%s", tap_ >= 0 ? " (the connection kept for standby)" : "");
    }
}

bool LinuxInputPolicy::requestGameAction(const char* actionName) {
    const char* action = actionName != nullptr ? actionName : "";
    const std::string req = std::string(kTapActionRequest) + action;
    std::lock_guard<std::mutex> lock(mu_);
    if (silenced_ && tap_ >= 0) {
        // The menu's lease, then the action, in that order on one connection: padd runs the action
        // only after this lease is given back (and the game has thawed).
        if (!request(tap_, kTapLeaseOff)) {
            ALOGW("game action %s: %s: %s; the lease kept", action, options_.tapPath.c_str(), strerror(errno));
            return false;
        }
        if (!request(tap_, req.c_str())) {
            const int e = errno;
            // The action could not be asked: the lease is taken again, so the pad stays where the
            // menu's own state says (the caller's silenceGamePad(false) gives it back).
            const bool again = request(tap_, kTapLeaseOn);
            ALOGW("game action %s: %s: %s; the lease %s", action, options_.tapPath.c_str(), strerror(e),
                  again ? "taken again" : "lost, the connection closed");
            if (!again) {
                silenced_ = false;
                closeTapLocked();
            }
            return false;
        }
        silenced_ = false;
        wanted_ = false;
        summonLeasePending_ = false;
        if (!standby_) closeTapLocked();
        ALOGI("game action %s: asked, after the lease given back%s", action,
              tap_ >= 0 ? " (the connection kept for standby)" : "");
        return true;
    }
    if (tap_ >= 0) {
        if (request(tap_, req.c_str())) {
            ALOGI("game action %s: asked on the standby connection", action);
            return true;
        }
        closeTapLocked();  // padd went: the next standby() connects again
    }
    const int fd = connectTap();
    if (fd < 0) {
        ALOGW("game action %s: padd's tap %s: %s; nothing asked", action, options_.tapPath.c_str(), strerror(errno));
        return false;
    }
    const bool ok = request(fd, req.c_str());
    if (!ok) ALOGW("game action %s: %s: %s; nothing asked", action, options_.tapPath.c_str(), strerror(errno));
    else ALOGI("game action %s: asked", action);
    close(fd);
    return ok;
}

bool LinuxInputPolicy::silenced() const {
    std::lock_guard<std::mutex> lock(mu_);
    return silenced_;
}

int LinuxInputPolicy::tapFd() const {
    std::lock_guard<std::mutex> lock(mu_);
    return tap_;
}

size_t LinuxInputPolicy::readTap(std::vector<struct input_event>* out, std::vector<int>* players,
                                 std::vector<int>* ruleCodes) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!silenced_) return 0;
    if (tap_ < 0) {
        tap_ = leaseTap();  // padd restarted: its new tap, and the lease asked again there
        if (tap_ < 0) return 0;
        ALOGI("readTap: reconnected to %s, intercept asked again", options_.tapPath.c_str());
    }
    size_t added = 0;
    std::vector<unsigned char> buf(kMaxPacket);
    for (;;) {
        ssize_t n = recv(tap_, buf.data(), buf.size(), MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                ALOGW("readTap: %s: %s", options_.tapPath.c_str(), strerror(errno));
                closeTapLocked();
            }
            break;
        }
        if (n == 0) {
            ALOGW("readTap: padd closed %s", options_.tapPath.c_str());
            closeTapLocked();
            break;
        }
        // Stamped CLOCK_MONOTONIC, the rescue core's clock (as Android's
        // evdev fds are, EVIOCSCLOCKID in nano_rescue.cpp), so forMenu
        // compares like with like. The stamp is the read time, and the tap
        // is leased only from the menu's open, so forMenu's before-the-open
        // check does not fire on Linux; the opening press's release is
        // refused because the decoder never saw its press (TapKeys).
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        int player = 0;  // the packet's pad record says whose it is; 0: a keyboard's (no pad state)
        for (size_t off = 0; off + kRecordSize <= static_cast<size_t>(n); off += kRecordSize) {
            uint16_t type, code;
            int32_t value;
            memcpy(&type, &buf[off], sizeof type);
            memcpy(&code, &buf[off + 2], sizeof code);
            memcpy(&value, &buf[off + 4], sizeof value);
            if (type == kTapPadRecord) {
                player = code;
                // Its value is the pad's code family (nano/NanoPadStandard.h's PadCodes; 0, gamepad.rst,
                // from an older padd too), so its top and left buttons read at their positions.
                if (player > 0)
                    nanoabxy::setCodes(nanoabxy::tapKey(player), android::bmap::padCodesFromNumber(value));
                continue;
            }
            struct input_event ev;
            memset(&ev, 0, sizeof ev);
            ev.input_event_sec = now.tv_sec;
            ev.input_event_usec = now.tv_nsec / 1000;
            ev.type = type;
            ev.code = code;
            ev.value = value;
            // The code a capture stores (I1): the key as padd sent it, before the print turns it below.
            if (ruleCodes) {
                ruleCodes->push_back(type == EV_KEY && player > 0
                                             ? nanoabxy::ruleCodeWith(nanoabxy::tapKey(player), code,
                                                                      [](int) { return true; }, nanoabxy::storedCodes)
                                             : code);
            }
            // Each pad's face buttons by their print, with that pad's own tag and held state.
            if (player > 0) nanoabxy::unswapTagged(nanoabxy::tapKey(player), ev);
            out->push_back(ev);
            if (players) players->push_back(player);
            ++added;
        }
    }
    return added;
}

std::unique_ptr<LinuxInputPolicy> create(Options options) {
    // The newest one made is the one the platform's seams reach (MenuFeed.cpp): LinuxPlatform makes
    // one, and a test makes its own.
    std::unique_ptr<LinuxInputPolicy> p(new LinuxInputPolicy(std::move(options)));
    gActive.store(p.get());
    return p;
}

}  // namespace input
}  // namespace nanolinux
