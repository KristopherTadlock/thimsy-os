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
// What thimsy-start, the small system that writes an update between two starts, has on the screen
// (linux/docs/update.md, "The start system"): the boot screen's picture with its texts
// (bootscreen/NanoBootStatus.h kStartTexts), a bar with the percent, and a file's name. It has no font,
// only the pack. That program is in Rust and draws it itself (rust/crates/thimsy-start, picture.rs), pixel for pixel
// as here: a change to one goes into the other. This is what nano-bootpack previews.
#pragma once

#include <string>

#include "splash/NanoBootPack.h"

namespace nanoboot {

struct StartView {
    std::string text;     // a key of kStartTexts
    int percent = -1;     // 0 to 100 with the bar and the hint, -1 without
    std::string file;     // the name of a file to copy, "" for none
};

// The whole screen. `lang` is a translation file's code, as BootPack takes it.
void paintStart(const BootPack& pack, const Surface& s, int rotation, const std::string& lang, const StartView& view);

}  // namespace nanoboot
