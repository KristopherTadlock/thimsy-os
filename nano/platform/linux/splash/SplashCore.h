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
// thimsy-splash's decisions: which picture is on /dev/fb0, at which brightness, until Nano's menu is
// on the panel (splash_main.cpp has the framebuffer; linux/docs/init.md, "The boot screen"). Free of
// the device, so the host tests drive it with files and a clock of their own
// (tests/splash_test.cpp).
//
// It reads:
//   /run/thimsy/boot/status     a key of NanoBootStatus.h, from the init scripts (thimsy_status);
//                               missing or empty: the status shown stays
//   /run/thimsy/boot/lang       persist.sys.locale, from S00base once the settings may be read
//                               (nano_owner); its being there also says that nothing more is coming
//   persist.props               only persist.gammaos.nano.brightness, so the panel does not jump when
//                               Nano sets it
//   sys.thimsy.nano.menu_shown  1 once the menu's first frame is on the panel (display/Display.cpp):
//                               the end
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "splash/NanoBootPack.h"

namespace nanosplash {

struct Paths {
    std::string status = "/run/thimsy/boot/status";
    std::string lang = "/run/thimsy/boot/lang";
    std::string menuShown = "/run/thimsy/props/sys.thimsy.nano.menu_shown";
    std::string persist = "/storage/.config/thimsy/persist.props";
};

constexpr const char kBrightnessKey[] = "persist.gammaos.nano.brightness";
constexpr int kDefaultBrightness = 128;       // Nano's own with nothing saved (NanoMenu.cpp)
constexpr int64_t kBrightnessWaitMs = 300;    // the picture waits this long for the saved brightness
constexpr int64_t kFailAfterMs = 60000;       // from "services" to the text that says it failed
constexpr int64_t kSlowAfterMs = 10000;       // the start is no longer quick: look less often

// A small regular file's text, "" for none, a link, a FIFO or more than `max` bytes. Never waits:
// persist.props is in a folder Nano's user may write.
std::string readSmall(const std::string& path, size_t max, bool* there = nullptr);
std::string firstLine(const std::string& text);

// The level Nano will set from this persist.props text: a saved 1 to 255 as it is, else the default.
int brightnessFrom(const std::string& persistText);

// device.json's panel: whether it names one, and how it is mounted (0, 90, 180, 270).
struct Panel {
    bool named = false;
    int rotation = 0;
};
Panel panelFrom(const std::string& deviceJson);

// Whether the framebuffer holds the pixels this program writes: 32 bits, red at 16, green at 8.
bool pixelsFit(uint32_t bitsPerPixel, uint32_t redOffset, uint32_t greenOffset, uint32_t blueOffset);

class Splash {
 public:
    struct Out {
        // Rows y to y + rows of the picture changed: put them on the framebuffer.
        std::function<void(int y, int rows)> show;
        std::function<void(int level255)> backlight;
    };
    // `frame`: the framebuffer's whole picture in memory; `pack` may be one that did not load, then
    // the plain background shows.
    Splash(Paths paths, const nanoboot::BootPack* pack, nanoboot::Surface frame, int rotation, Out out);

    // One look at the files. False: the menu is on the panel; the picture was cleared.
    bool tick(int64_t nowMs);
    // Before the end, asked for or not: black, so nothing of it comes back when the last program on
    // the panel ends (the kernel shows the framebuffer again then).
    void clear();
    int64_t waitMs(int64_t nowMs) const { return nowMs - start_ < kSlowAfterMs ? 50 : 250; }

 private:
    void brightness(int64_t nowMs, bool langThere);

    Paths paths_;
    const nanoboot::BootPack* pack_;
    nanoboot::Surface frame_;
    int rotation_;
    Out out_;
    int64_t start_ = -1, services_ = -1;
    bool shown_ = false, brightnessDone_ = false, brightnessReady_ = false;
    int level_ = -1;
    std::string status_, lang_;         // the init scripts' last word
    std::string shownStatus_, shownLang_;
};

}  // namespace nanosplash
