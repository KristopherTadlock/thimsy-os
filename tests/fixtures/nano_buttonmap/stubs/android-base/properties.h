// Host stand-in for <android-base/properties.h>: no system properties on the host, so every one reads
// as its default (the button map tests pass their own property readers where a value matters).
#pragma once
#include <string>
namespace android { namespace base {
inline std::string GetProperty(const std::string&, const std::string& def) { return def; }
}}
