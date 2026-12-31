// Host stand-in for libbase (tests/unit/test_nano_units.py: the button map programs, xboxpad52 and
// bmapyaba53): NanoDeviceKeys.cpp reads the device table through it; properties are unset on the host.
#pragma once
#include <string>
namespace android {
namespace base {
inline std::string GetProperty(const std::string&, const std::string& def) { return def; }
inline bool SetProperty(const std::string&, const std::string&) { return false; }
}  // namespace base
}  // namespace android
