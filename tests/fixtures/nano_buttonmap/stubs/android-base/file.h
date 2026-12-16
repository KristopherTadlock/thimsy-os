// Host stand-in (tests/unit/test_nano_units.py test_button_map_core): NanoDeviceKeys.cpp reads the
// device table through libbase. The host tests pass the table themselves; properties are unset.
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
