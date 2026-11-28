// What NanoHotkeys.cpp uses of Nano's NanoRaConfig.h, for building it on the host: RetroArch with
// its default config.
#pragma once

#include <string>

namespace android {
namespace nanora {
inline constexpr const char* kRaDefCfgDir = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
inline constexpr const char* kRaConfigLock = "/data/system/gammaos-hotkeys.lock";
inline constexpr const char* kRaDirProp = "persist.gammaos.retroarch.dir";
inline std::string raLaunchConfigNow(const std::string&, std::string*) { return std::string(); }
}  // namespace nanora
}  // namespace android
