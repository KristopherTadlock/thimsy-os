// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/strings.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2): the prefix and suffix tests its
// iteration filter uses. Case-sensitive, as libbase's are.

#pragma once

#include <string>
#include <string_view>

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {

inline bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
inline bool StartsWith(std::string_view s, char prefix) {
    return !s.empty() && s.front() == prefix;
}
inline bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
inline bool EndsWith(std::string_view s, char suffix) {
    return !s.empty() && s.back() == suffix;
}

}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
