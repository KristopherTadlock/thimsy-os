// Host shim: every property has its default.
#pragma once
#include <string>
namespace android { namespace base {
inline bool GetBoolProperty(const std::string&, bool d) { return d; }
template <typename T> T GetIntProperty(const std::string&, T d, T = 0, T = 0) { return d; }
inline std::string GetProperty(const std::string&, const std::string& d) { return d; }
}}
