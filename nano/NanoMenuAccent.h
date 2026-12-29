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

// The accent of the Minima look (its home, the Quick Menu and their dialogs) by the Colour setting.
// "Original" is one red all year; the XMB's wave alone follows the month. No Android code: host tested
// (NanoMenuAccent_test).
#pragma once

namespace android {
namespace menuaccent {

struct Rgb { float r, g, b; };

// #CA1B22, Anbernic's dark red (the owner, 2026-12-28).
constexpr Rgb kOriginal = {202.0f / 255.0f, 27.0f / 255.0f, 34.0f / 255.0f};

enum class Source { Original, Preset, Custom };

// idx: the Colour setting, 0 = Original, then the other presets, `presets` itself = Custom, which counts
// only with a stored colour that can be read. Anything else is Original.
constexpr Source source(int idx, int presets, bool customRead) {
    if (idx == presets && customRead) return Source::Custom;
    return idx > 0 && idx < presets ? Source::Preset : Source::Original;
}

// Whether near-black text reads better than white on this accent (the permission prompt's focused button).
// Squares stand in for the sRGB curve: near enough to choose the better one on every preset.
constexpr bool darkTextOn(float r, float g, float b) {
    return 0.2126f * r * r + 0.7152f * g * g + 0.0722f * b * b > 0.2f;
}

}  // namespace menuaccent
}  // namespace android
