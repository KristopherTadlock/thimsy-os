// What NanoHotkeys.cpp uses of Nano's NanoAppFiles.h, for building it on the host: the emulators'
// folders are where they start out.
#pragma once

#include <string>

namespace android {
namespace appdef {
inline constexpr const char* kFlycastDefHome = "/storage/emulated/0/Android/data/com.flycast.emulator/files";
}  // namespace appdef

inline std::string ppssppMemstickAt(const std::string&) { return std::string(); }
inline std::string flycastHomeAt(const std::string&, std::string*) { return std::string(); }

}  // namespace android
