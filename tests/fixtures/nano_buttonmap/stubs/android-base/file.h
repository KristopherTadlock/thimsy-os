// Host stand-in for libbase (tests/unit/test_nano_units.py: the button map programs, xboxpad52 and
// bmapyaba53): NanoDeviceKeys.cpp reads the device table through it; properties are unset on the host.
#pragma once
#include <fstream>
#include <sstream>
#include <string>
namespace android {
namespace base {
inline bool ReadFileToString(const std::string& p, std::string* out, bool = false) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}
}  // namespace base
}  // namespace android
