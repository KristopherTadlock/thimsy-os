// GammaOS Nano: line breaking for wrapped text, without ICU. The rules are Rust:
// rust/crates/nano-core/src/text_wrap.rs.

#include "NanoTextWrap.h"

#include <algorithm>
#include <atomic>
#include <iterator>

#include "NanoFfiCall.h"

namespace android {
namespace textwrap {

// What the Rust asks: how many parts of a text, from the first on, are no wider than a line.
static nanoffi::Host widthOf(const Measure& meas, float maxW) {
    return nanoffi::Host([&meas, maxW](uint32_t, nanoffi::In& in, nanoffi::Out& out) {
        const auto text = in.take<std::string>();
        std::string part;
        size_t fitting = 0;
        bool fits = true;
        for (size_t left = in.list(); left > 0; left--) {
            const auto [from, to] = in.take<std::pair<size_t, size_t>>();
            if (!fits) continue;
            fits = !(meas(part.assign(text, from, to - from)) > maxW);
            fitting += fits;
        }
        out(fitting);
    });
}

// What a character has to do with line breaks: text_wrap.rs's `class`.
enum Class : uint8_t { kStaysWithLast = 1, kKeepsNext = 2, kCjk = 4, kMayNotStart = 8, kMayNotEnd = 16 };

// Dialogs ask for each character of a Thai text, for every frame: a page of 256 is asked for once, and kept.
static uint8_t classOf(uint32_t cp) {
    static std::atomic<const uint8_t*> pages[0x400];   // up to U+3FFFF, past which there is nothing
    if (cp >> 8 >= std::size(pages)) return 0;
    std::atomic<const uint8_t*>& kept = pages[cp >> 8];
    const uint8_t* page = kept.load(std::memory_order_acquire);
    if (!page) {
        const auto classes = nanoffi::call<std::vector<uint8_t>>(nano_ffi_wrap_classes, cp >> 8);
        uint8_t* mine = new uint8_t[256];
        std::copy_n(classes.data(), 256, mine);
        if (kept.compare_exchange_strong(page, mine, std::memory_order_acq_rel)) page = mine;
        else delete[] mine;   // another thread was first
    }
    return page[cp & 0xFF];
}

bool clusterBreak(uint32_t prev, uint32_t cp) { return !(classOf(cp) & kStaysWithLast) && !(classOf(prev) & kKeepsNext); }
bool cjk(uint32_t cp) { return classOf(cp) & kCjk; }
bool cjkBreak(uint32_t prev, uint32_t cp) {
    return (cjk(prev) || cjk(cp)) && clusterBreak(prev, cp) && !(classOf(cp) & kMayNotStart) &&
           !(classOf(prev) & kMayNotEnd);
}

std::vector<std::string> wrap(const std::string& text, float maxW, const Measure& meas) {
    return nanoffi::call<std::vector<std::string>>(nano_ffi_wrap_text, widthOf(meas, maxW), text);
}

std::vector<std::string> clip(std::vector<std::string> lines, size_t maxLines, float maxW,
                              const Measure& meas) {
    if (lines.size() <= maxLines) return lines;
    lines.resize(maxLines);
    if (!lines.empty()) lines.back() = nanoffi::call<std::string>(nano_ffi_wrap_cut, widthOf(meas, maxW), lines.back());
    return lines;
}

int descLineCap(float screenH, float firstBaseline, float lineH, float descent) {
    int n = kDescLines;
    while (n < kDescLinesMax && firstBaseline + (float)n * lineH + descent <= kDescBottom * screenH) n++;
    return n;
}

}  // namespace textwrap
}  // namespace android
