// What NanoHotkeys.cpp uses of Nano's NanoButtonMapArcade.h (the arcade tables), for building it on
// the host; the module has its own host test (test_nano_units.py bmaparcade).
#pragma once

#include <string>

namespace android {
namespace bmap {
namespace arcade {
inline std::string tableFor(const std::string&) { return std::string(); }
inline std::string arcadeKey(const std::string&) { return std::string(); }
}  // namespace arcade
}  // namespace bmap
}  // namespace android
