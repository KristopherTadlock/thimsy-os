// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Just enough of android-base/properties.h for ThimsySurfaceFilter.h and ThimsyShaderTarget.h to
// compile on the host (tests/android_crop_test.cpp): every property reads as unset, so the defaults
// are returned, and a write does nothing.
#pragma once

#include <string>

namespace android {
namespace base {

inline bool GetBoolProperty(const std::string& /*key*/, bool default_value) { return default_value; }

inline std::string GetProperty(const std::string& /*key*/, const std::string& default_value) {
    return default_value;
}

// ThimsyShaderTarget.h publishes the preset's target; nothing reads it on the host.
inline bool SetProperty(const std::string& /*key*/, const std::string& /*value*/) { return true; }

}  // namespace base
}  // namespace android
