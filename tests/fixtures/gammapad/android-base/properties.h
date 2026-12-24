// android-base's properties, for building gammapad's sources on the host (tests/unit/test_gammapad.py):
// an in-process store, as libbase keeps on a host. An empty value reads as the default, as there.
#pragma once

#include <cstdlib>
#include <limits>
#include <map>
#include <string>
#include <utility>

namespace android {
namespace base {

inline std::map<std::string, std::string>& hostProperties() {
    static std::map<std::string, std::string> properties;
    return properties;
}

inline std::string GetProperty(const std::string& key, const std::string& defaultValue) {
    auto it = hostProperties().find(key);
    return it == hostProperties().end() || it->second.empty() ? defaultValue : it->second;
}

inline bool SetProperty(const std::string& key, const std::string& value) {
    hostProperties()[key] = value;
    return true;
}

template <typename T>
T GetIntProperty(const std::string& key, T defaultValue, T min = std::numeric_limits<T>::min(),
                 T max = std::numeric_limits<T>::max()) {
    std::string value = GetProperty(key, "");
    if (value.empty()) return defaultValue;
    char* end = nullptr;
    long long v = std::strtoll(value.c_str(), &end, 0);
    if (end == value.c_str() || *end != '\0' || v < min || v > max) return defaultValue;
    return static_cast<T>(v);
}

inline bool GetBoolProperty(const std::string& key, bool defaultValue) {
    std::string value = GetProperty(key, "");
    if (value == "1" || value == "y" || value == "yes" || value == "on" || value == "true") return true;
    if (value == "0" || value == "n" || value == "no" || value == "off" || value == "false") return false;
    return defaultValue;
}

class CachedProperty {
public:
    explicit CachedProperty(std::string name) : name_(std::move(name)) {}
    const char* Get(bool* changed = nullptr) {
        std::string now = GetProperty(name_, "");
        if (changed) *changed = now != value_;
        value_ = now;
        return value_.c_str();
    }

private:
    std::string name_;
    std::string value_;
};

}  // namespace base
}  // namespace android
