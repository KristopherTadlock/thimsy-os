<<<<<<< HEAD
// Host stand-in for <android-base/properties.h>: no system properties on the host, so every one reads
// as its default (the button map tests pass their own property readers where a value matters).
#pragma once
#include <string>
namespace android { namespace base {
inline std::string GetProperty(const std::string&, const std::string& def) { return def; }
}}
=======
// Host stand-in (tests/unit/test_nano_units.py test_button_map_core): NanoDeviceKeys.cpp reads the
// device table through libbase. The host tests pass the table themselves; properties are unset.
#pragma once
#include <string>
namespace android {
namespace base {
inline std::string GetProperty(const std::string&, const std::string& def) { return def; }
}  // namespace base
}  // namespace android
>>>>>>> bmapyaba53
