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
#include "splash/SplashCore.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

#include "bootscreen/NanoBootStatus.h"
#include "NanoJson.h"
#include "NanoLocaleCode.h"

namespace nanosplash {

std::string readSmall(const std::string& path, size_t max, bool* there) {
    if (there) *there = false;
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return "";
    struct stat st;
    std::string text;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        if (there) *there = true;
        char buf[4096];
        while (text.size() <= max) {
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            text.append(buf, (size_t)n);
        }
        if (text.size() > max) text.clear();
    }
    ::close(fd);
    return text;
}

std::string firstLine(const std::string& text) { return text.substr(0, text.find('\n')); }

int brightnessFrom(const std::string& persistText) {
    const std::string want = std::string(kBrightnessKey) + "=";
    int level = kDefaultBrightness;
    for (size_t at = 0; at < persistText.size();) {
        const size_t end = std::min(persistText.find('\n', at), persistText.size());
        if (persistText.compare(at, want.size(), want) == 0) {
            const std::string v = persistText.substr(at + want.size(), end - at - want.size());
            level = kDefaultBrightness;
            if (!v.empty() && v.size() <= 3 && v.find_first_not_of("0123456789") == std::string::npos) {
                const int n = std::stoi(v);
                if (n >= 1 && n <= 255) level = n;
            }
        }
        at = end + 1;
    }
    return level;
}

Panel panelFrom(const std::string& deviceJson) {
    Panel p;
    android::njson::Value doc;
    if (!android::njson::parse(deviceJson, &doc)) return p;
    const android::njson::Value* panel = doc.find("panel");
    if (panel == nullptr || !panel->isObject()) return p;
    p.named = true;
    const int r = panel->getInt("rotation", 0);
    p.rotation = r == 90 || r == 180 || r == 270 ? r : 0;
    return p;
}

bool pixelsFit(uint32_t bitsPerPixel, uint32_t redOffset, uint32_t greenOffset, uint32_t blueOffset) {
    return bitsPerPixel == 32 && redOffset == 16 && greenOffset == 8 && blueOffset == 0;
}

Splash::Splash(Paths paths, const nanoboot::BootPack* pack, nanoboot::Surface frame, int rotation, Out out)
    : paths_(std::move(paths)), pack_(pack), frame_(frame), rotation_(rotation), out_(std::move(out)),
      status_(nanoboot::kStatusStarting) {}

// Nano's saved level, as soon as the settings can be read. Read again when the language comes: a
// factory reset may have taken the settings away in between.
void Splash::brightness(int64_t nowMs, bool langThere) {
    if (brightnessDone_) return;
    bool there = false;
    const std::string text = readSmall(paths_.persist, 1u << 20, &there);
    if (there || langThere) {
        const int level = brightnessFrom(text);
        if (level != level_) out_.backlight(level);
        level_ = level;
        brightnessReady_ = true;
        brightnessDone_ = langThere;
    } else if (nowMs - start_ >= kBrightnessWaitMs) {
        brightnessReady_ = true;   // the picture waits no longer, at the kernel's level
    }
}

bool Splash::tick(int64_t nowMs) {
    if (start_ < 0) start_ = nowMs;
    if (firstLine(readSmall(paths_.menuShown, 64)) == "1") {
        clear();
        return false;
    }
    bool langThere = false;
    const std::string locale = firstLine(readSmall(paths_.lang, 256, &langThere));
    if (langThere) lang_ = android::nanolocale::i18nCodeForLocale(locale);
    const std::string status = firstLine(readSmall(paths_.status, 64));
    if (!status.empty()) status_ = status;
    if (services_ < 0 && status_ == nanoboot::kStatusServices) services_ = nowMs;

    brightness(nowMs, langThere);
    if (!brightnessReady_) return true;

    const std::string say =
            services_ >= 0 && nowMs - services_ >= kFailAfterMs ? nanoboot::kStatusFailed : status_;
    if (!shown_) {
        pack_->paint(frame_, rotation_, say, lang_);
        out_.show(0, frame_.h);
    } else if (say != shownStatus_ || lang_ != shownLang_) {
        const nanoboot::Box b = pack_->paintStatus(frame_, rotation_, say, lang_);
        if (!b.empty()) out_.show(b.y, b.h);
    }
    shown_ = true;
    shownStatus_ = say;
    shownLang_ = lang_;
    return true;
}

void Splash::clear() {
    if (!shown_) return;
    for (int y = 0; y < frame_.h; y++) memset((uint8_t*)frame_.pixels + (size_t)y * frame_.pitch, 0, (size_t)frame_.w * 4);
    out_.show(0, frame_.h);
    shown_ = false;
}

}  // namespace nanosplash
