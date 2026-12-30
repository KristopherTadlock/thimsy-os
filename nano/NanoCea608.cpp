// NanoCea608.h's functions, which are Rust: rust/crates/nano-core/src/cea608.rs.
#include "NanoCea608.h"

#include <algorithm>
#include <tuple>

namespace android {

template <class W>
static void wire(W& w, NanoCea608::Cue& c) { w(c.startSec, c.endSec, c.text); }

void NanoCea608::setChannel(int ch) {
    mChannel = std::min(std::max(ch, 0), 3);
    reset();
}

void NanoCea608::reset() {
    mRust = nanoffi::Object(nano_ffi_cea608_new, nano_ffi_cea608_free, nullptr, mChannel);
    mSawData = false;
    mHasCaptions = false;
    mCueCount = 0;
}

bool NanoCea608::feedGa94(const uint8_t* p, size_t len, double ptsSec) {
    bool changed = false;
    std::tie(changed, mSawData, mHasCaptions, mCueCount) = mRust.call<std::tuple<bool, bool, bool, size_t>>(
            nano_ffi_cea608_feed, nanoffi::bytes(p, len), ptsSec);
    return changed;
}

void NanoCea608::copyCues(std::vector<Cue>& out) const {
    out = mRust.call<std::vector<Cue>>(nano_ffi_cea608_cues);
}

} // namespace android
