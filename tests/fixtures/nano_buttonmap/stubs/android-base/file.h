// Host stand-in for <android-base/file.h>: only what NanoDeviceKeys.cpp calls (test_nano_units' button
// map programs). Reads the whole file, as libbase does.
#pragma once
#include <fstream>
#include <sstream>
#include <string>
namespace android { namespace base {
inline bool ReadFileToString(const std::string& p, std::string* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream s; s << f.rdbuf(); *out = s.str(); return true;
}
}}
