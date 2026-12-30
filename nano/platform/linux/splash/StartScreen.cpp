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
#include "splash/StartScreen.h"

#include <algorithm>

#include "bootscreen/NanoBootStatus.h"

namespace nanoboot {
namespace {

constexpr uint8_t kTrack[3] = {0x3a, 0x3a, 0x55}, kBar[3] = {0xff, 0xff, 0xff};

std::string charKey(char c) { return std::string("c") + c; }

int gapOf(const BootPack& pack) { return std::max(1, startRowHeight(pack.width(), pack.height()) / 14); }

// A run of characters: its width, and drawn from x on in the bar's row, moved down by dy.
int run(const BootPack& pack, const Surface* s, int rotation, const std::string& text, int x, int dy) {
    const int from = x, gap = gapOf(pack);
    for (char c : text) {
        const Box b = pack.boxOf(charKey(c), "en");
        if (b.empty()) {   // a space, or what the pack has no picture of
            x += 4 * gap;
            continue;
        }
        if (s != nullptr) pack.overlay(*s, rotation, charKey(c), "en", x - b.x, dy);
        x += b.w + gap;
    }
    return x - from;
}

}  // namespace

void paintStart(const BootPack& pack, const Surface& s, int rotation, const std::string& lang, const StartView& view) {
    pack.paint(s, rotation, "", lang);
    if (!pack.ok()) return;
    pack.overlay(s, rotation, view.text, lang, 0, 0);
    const int row = startRowHeight(pack.width(), pack.height());
    if (view.percent >= 0) {
        pack.overlay(s, rotation, kStartHint, lang, 0, 0);
        // The bar is as high as a digit's middle third and level with it.
        const Box digit = pack.boxOf(charKey('0'), "en");
        const int percent = std::min(view.percent, 100), side = std::min(pack.width(), pack.height());
        Box bar;
        bar.w = side / 2;
        bar.h = std::max(2, digit.h / 3);
        bar.x = (pack.width() - bar.w) / 2;
        bar.y = digit.y + (digit.h - bar.h) / 2;
        pack.fill(s, rotation, bar, kTrack);
        run(pack, &s, rotation, std::to_string(percent) + " %", bar.x + bar.w + row / 2, 0);
        bar.w = bar.w * percent / 100;
        pack.fill(s, rotation, bar, kBar);
    }
    if (!view.file.empty()) {
        const int w = run(pack, nullptr, rotation, view.file, 0, 0);
        run(pack, &s, rotation, view.file, (pack.width() - w) / 2, (kStartRows - 1 - kStartCharsRow) * row);
    }
}

}  // namespace nanoboot
