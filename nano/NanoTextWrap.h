// Line breaking for Nano's wrapped text: where a line may break, a greedy wrap to a width, the "..."
// cut of a text longer than its lines, and how many lines an XMB item description may use.
//
// Lines break at spaces. Chinese and Japanese have no spaces between words, so a line may also break
// between two of their characters, except before closing punctuation, a small kana or the long vowel
// mark, and after an opening bracket (the basic kinsoku rules). Thai has no spaces between words
// either, and finding its word breaks needs a dictionary; Thai text puts spaces between phrases, so a
// phrase is kept whole when it fits a line and is broken between its characters only when it is wider
// than a line on its own (never inside a character cluster or next to a leading or following vowel:
// clusterBreak). A long word in any script is broken the same way, so no line runs past its width
// unless one character is wider than it.
//
// The code is Rust (NanoTextWrap.cpp calls it). No Android code: host tested.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace android {
namespace textwrap {

// The width of a text in pixels, as NanoMenu::measureText gives it at one size.
using Measure = std::function<float(const std::string&)>;

// An XMB item description always has kDescLines lines, and up to kDescLinesMax where the screen has
// room for them (descLineCap).
constexpr int kDescLines = 4;
constexpr int kDescLinesMax = 14;
// A description line beyond kDescLines must end within this part of the screen's height, from the top:
// the next item of the list, which moves down with it, stays on the screen.
constexpr float kDescBottom = 0.82f;

// Whether a line may break between two characters with no space between them: never inside a
// cluster (before a combining mark or a joiner's partner) nor next to a Thai leading or following
// vowel (after a leading vowel, before a following vowel). It can still split a Thai consonant
// cluster: this is no dictionary.
bool clusterBreak(uint32_t prev, uint32_t cp);
// A character of a script written without spaces between words that may break next to any other
// (Chinese, Japanese): CJK ideographs, kana, CJK punctuation and full-width forms. Not Hangul:
// Korean puts spaces between words.
bool cjk(uint32_t cp);
// Whether a line may break between prev and cp with no space: one of them is cjk, the break is not
// inside a cluster, cp may start a line (not closing punctuation, a small kana or the long vowel
// mark) and prev may end one (not an opening bracket or quote).
bool cjkBreak(uint32_t prev, uint32_t cp);

// text in lines no wider than maxW, filled greedily: lines break at spaces (which are dropped) and
// between CJK characters; a run that is wider than a line on its own (Thai, which has no spaces
// between words, or one long word) breaks at its characters (clusterBreak). A '\n' starts a line.
// A single character wider than maxW gets a line of its own. An empty text gives no lines.
std::vector<std::string> wrap(const std::string& text, float maxW, const Measure& meas);

// The first maxLines of lines; when there were more, the last of them cut with "..." so it fits
// maxW, cut at a space or CJK break, else at a character.
std::vector<std::string> clip(std::vector<std::string> lines, size_t maxLines, float maxW,
                              const Measure& meas);

// How many lines an XMB item description may use on a screen screenH high, its first line's
// baseline at firstBaseline, lineH apart, each reaching descent below its baseline (device pixels):
// kDescLines, and up to kDescLinesMax while the last one ends within kDescBottom of the height.
int descLineCap(float screenH, float firstBaseline, float lineH, float descent);

}  // namespace textwrap
}  // namespace android
