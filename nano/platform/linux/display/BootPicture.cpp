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
#define LOG_TAG "ThimsyDisplay"

#include "BootPicture.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoLocaleCode.h"
#include "bootscreen/NanoBootStatus.h"

namespace nanolinux {
namespace display {

namespace {

int sysIoctl(int fd, unsigned long request, void* arg) { return ::ioctl(fd, request, arg); }

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

std::string smallFile(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    char buf[64];
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    ::close(fd);
    return n > 0 ? std::string(buf, (size_t)n) : std::string();
}

}  // namespace

BootPicture::BootPicture(Options options) : options_(std::move(options)) {
    if (options_.ioctl == nullptr) options_.ioctl = sysIoctl;
}
BootPicture::BootPicture() : BootPicture(Options()) {}

bool BootPicture::wanted() {
    if (state_ == State::NotAsked) {
        state_ = State::Off;
        if (prop(kMenuShownKey) != "1" && ::access(options_.statusFile.c_str(), F_OK) == 0) {
            state_ = State::On;
            key_ = nanoboot::kStatusMenu;
            lang_ = android::nanolocale::i18nCodeForLocale(prop("persist.sys.locale"));
        }
    }
    return state_ == State::On;
}

int BootPicture::turnOf(int drmFd, uint32_t connectorId) const {
    const std::string sf = prop(kSfOrientationKey);
    if (!sf.empty()) return rotationFromSfOrientation(sf);
    const char* source = "";
    return pickRotation(
            prop(kRotationSourceKey), [&] { return readPanelOrientation(drmFd, connectorId, options_.ioctl); },
            [&] { return smallFile(options_.fbconRotatePath); }, [] { return prop(kDeviceRotationKey); }, &source);
}

void BootPicture::paint(int drmFd, uint32_t connectorId, bool monitor, const nanoboot::Surface& buffer) {
    if (!wanted() || buffer.pixels == nullptr) return;
    Target t;
    t.buffer = buffer;
    t.rotation = monitor ? 0 : turnOf(drmFd, connectorId);
    const bool side = t.rotation == 90 || t.rotation == 270;
    const std::string size = std::to_string(side ? buffer.h : buffer.w) + "x" + std::to_string(side ? buffer.w : buffer.h);
    if (!pack_.ok() && !pack_.load(options_.packDir + "/" + size + ".pack") &&
        !pack_.load(options_.packDir + "/default.pack")) {
        ALOGW("boot picture: no pack for %s", size.c_str());
        state_ = State::Off;
        return;
    }
    pack_.paint(t.buffer, t.rotation, key_, lang_);
    // A buffer at the address of an earlier one is not that one: its display was not lit.
    targets_.erase(std::remove_if(targets_.begin(), targets_.end(),
                                  [&](const Target& o) { return o.buffer.pixels == buffer.pixels; }),
                   targets_.end());
    targets_.push_back(t);
    ALOGI("boot picture: %s on connector %u, turned %d", size.c_str(), connectorId, t.rotation);
}

void BootPicture::status(const char* key, const std::vector<nanoboot::Surface>& lit) {
    if (state_ != State::On || key == nullptr || key_ == key) return;
    key_ = key;
    for (const Target& t : targets_) {
        const bool mapped = std::any_of(lit.begin(), lit.end(), [&](const nanoboot::Surface& s) {
            return s.pixels == t.buffer.pixels && s.w == t.buffer.w && s.h == t.buffer.h && s.pitch == t.buffer.pitch;
        });
        if (mapped) pack_.paintStatus(t.buffer, t.rotation, key_, lang_);
    }
}

void BootPicture::finish() {
    state_ = State::Off;
    targets_.clear();
    pack_ = nanoboot::BootPack();
}

}  // namespace display
}  // namespace nanolinux
