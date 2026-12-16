<<<<<<< HEAD
// Host stand-in for <android-base/file.h>: only what NanoDeviceKeys.cpp calls (test_nano_units' button
// map programs). Reads the whole file, as libbase does.
=======
// Host stand-in (tests/unit/test_nano_units.py test_button_map_core): NanoDeviceKeys.cpp reads the
// device table through libbase. The host tests pass the table themselves; properties are unset.
>>>>>>> bmapyaba53
#pragma once
#include <fstream>
#include <sstream>
#include <string>
<<<<<<< HEAD
namespace android { namespace base {
inline bool ReadFileToString(const std::string& p, std::string* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream s; s << f.rdbuf(); *out = s.str(); return true;
}
}}
=======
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
>>>>>>> bmapyaba53
