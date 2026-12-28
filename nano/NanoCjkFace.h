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

// Which face of NotoSansCJK-Regular.ttc draws a language. The file (Android's own and the Linux image's) is a
// collection: every face has the same characters, but a Chinese character that is written differently in
// Japan, Korea, China and Taiwan (将, 置) has that face's own form. The one place that knows their order, for
// the menus, the Button Map, the boot text and the CPU Quick Menu. A collection with fewer faces, or a plain
// font under its name, is drawn from its first face: the wrong form of a character, never no text.
// Pure: no FreeType (host-tested).
#pragma once

#include <string>

namespace android {
namespace nanocjk {

enum Face { kJapanese = 0, kKorean = 1, kSimplified = 2, kTraditional = 3 };

// The face for a translation code (nanolocale::i18nCodeForLocale: "ja", "ko", "zh-cn", "zh-tw").
inline int faceFor(const std::string& code) {
    if (code == "ko") return kKorean;
    if (code == "zh-cn") return kSimplified;
    if (code == "zh-tw") return kTraditional;
    return kJapanese;
}

// The same where the text also has names in other languages, most of them Japanese games and songs: only a
// Chinese Nano leaves the Japanese face. Nano's Korean texts are all Hangul, which looks the same in every
// face, so a Korean Nano keeps the Japanese forms in those names.
inline int menuFaceFor(const std::string& code) {
    const int face = faceFor(code);
    return face == kKorean ? (int)kJapanese : face;
}

// The face to open in one file of a list of fonts: `face` in the collection, the first in any other file.
inline int faceIn(const std::string& path, int face) {
    return path.size() > 4 && path.compare(path.size() - 4, 4, ".ttc") == 0 ? face : 0;
}

// open(face), and the file's first face where it has no such one. open: bool(int face).
template <class Open>
bool openFace(int face, Open open) {
    return open(face) || (face != 0 && open(0));
}

}  // namespace nanocjk
}  // namespace android
