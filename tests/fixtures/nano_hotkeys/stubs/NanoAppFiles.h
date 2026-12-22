// What NanoHotkeys.cpp uses of Nano's NanoAppFiles.h, for building it on the host: the emulators'
// folders are where they start out.
#pragma once

#include <cstddef>
#include <string>

namespace android {
namespace appdef {
inline constexpr size_t kMaxSettingsFile = 16u << 20;   // as Nano's (bmapsize56)
inline constexpr const char* kFlycastDefHome = "/storage/emulated/0/Android/data/com.flycast.emulator/files";
inline constexpr const char* kAzaharPrefs = "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
}  // namespace appdef

inline std::string ppssppMemstickAt(const std::string&) { return std::string(); }
inline std::string flycastHomeAt(const std::string&, std::string*) { return std::string(); }
// Azahar's user folder: none set (its ${azahar} rules wait).
inline std::string azaharDir(const std::string&, std::string* uri) { uri->clear(); return std::string(); }

}  // namespace android
