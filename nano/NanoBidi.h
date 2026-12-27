/*
 * Copyright (C) 2026 GammaOS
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

// Bidirectional text for display. Self-contained (no NanoMenu dependency) so
// the overlay renderer shares it with gammaos-nano's glyph
// renderer (NanoMenuRender.cpp), which runs it on every drawn string.

#ifndef GAMMAOS_NANO_BIDI_H
#define GAMMAOS_NANO_BIDI_H

#include <string>

namespace android {

// True when the string reads right-to-left as a whole. When Nano's language is
// Arabic or Hebrew (NanoTextDirection.h) that is every text with a letter of
// these scripts, except a path or an address; otherwise the first letter
// decides (digits and punctuation are skipped). A text from nanoBidiLtr reads
// left-to-right. Used for caret placement, touch zones and field alignment, and
// by nanoBidiVisual itself, so they always agree.
bool nanoTextIsRtl(const char* s);

// True when the string contains ANY RTL letter (not just first-strong). The
// OSK preview uses this to avoid the caret-split path for a value that is
// LTR-first but has an embedded Arabic/Hebrew run: splitting at the caret and
// bidi-transforming each half independently would garble that run.
bool nanoTextHasRtl(const char* s);

// s to be drawn and measured as a left-to-right text, whatever letters it has:
// for a path without its start ("folder/game.zip", "...lder/game.zip"), which
// nothing in the text itself tells from a sentence.
std::string nanoBidiLtr(const std::string& s);

// Logical order -> visual order for the glyph renderer: Arabic contextual
// shaping (presentation forms + lam-alef ligatures, ZWJ/ZWNJ aware), RTL run
// reversal with embedded Latin/digit runs kept left-to-right, brackets kept in
// pairs and mirrored inside RTL runs, and stripping of zero-width
// joiner/direction codepoints (no bundled font has glyphs for them, so they
// would render as '?' boxes). Returns the input unchanged when it contains neither RTL nor
// zero-width codepoints.
std::string nanoBidiVisual(const std::string& s);

} // namespace android

#endif // GAMMAOS_NANO_BIDI_H
