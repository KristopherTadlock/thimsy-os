// android-base's string helpers that gammapad uses, for building its sources on the host
// (tests/unit/test_gammapad.py).
#pragma once

#include <string>
#include <vector>

namespace android {
namespace base {

inline std::vector<std::string> Split(const std::string& s, const std::string& delimiters) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t end = s.find_first_of(delimiters, start);
        out.push_back(s.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return out;
}

inline std::string Trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n\f\v");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n\f\v");
    return s.substr(start, end - start + 1);
}

inline bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}

}  // namespace base
}  // namespace android
