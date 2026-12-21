// What NanoHotkeys.cpp uses of the HotkeyPaths seam (SYNC54 slice 3), for building it on the
// host: the firmware's answers, so the fixture's Android-shaped profiles behave as on device.
// The Linux answers have their own tests (hotkeypaths_test, test_hotkey_profiles.py).
#pragma once

#include <set>
#include <string>
#include <vector>

namespace nanoseam {

inline bool hotkeyAndroidEmulatorFiles() { return true; }
inline const char* hotkeyLaunchRoot() { return "/data/data/"; }
inline std::set<std::string> hotkeyRunningEmulators() { return {}; }
inline std::vector<std::string> hotkeyProfileDirs() {
    return {"/system/etc/gammaos/hotkeys", "/data/system/gammaos/hotkeys"};
}

}  // namespace nanoseam
