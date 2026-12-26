// Which way Nano's own language reads. NanoI18n sets it with the language's texts and NanoBidi lays
// text out by it. A header of its own: neither then needs the other to link.
#pragma once

#include <atomic>

namespace android {

inline std::atomic<bool> gNanoTextRtl{false};

// Is Nano's language Arabic or Hebrew?
inline bool nanoLanguageIsRtl() { return gNanoTextRtl.load(std::memory_order_relaxed); }
inline void nanoSetLanguageRtl(bool rtl) { gNanoTextRtl.store(rtl, std::memory_order_relaxed); }

}  // namespace android
