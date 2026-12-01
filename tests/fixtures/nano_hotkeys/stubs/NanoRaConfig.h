// What NanoHotkeys.cpp uses of Nano's NanoRaConfig.h, for building it on the host. A test may put
// RetroArch's default config folder and the lock elsewhere, and names the config RetroArch's
// launches pass in the test.ra_launch_config property (unset: the default one).
#pragma once

#include <string>

#include <cutils/properties.h>

namespace android {
namespace nanora {
inline char kRaDefCfgDir[512] = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
inline char kRaConfigLock[512] = "/data/system/gammaos-hotkeys.lock";
inline constexpr const char* kRaDirProp = "persist.gammaos.retroarch.dir";
inline std::string raLaunchConfigNow(const std::string&, std::string*) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("test.ra_launch_config", v, "");
    return v[0] ? std::string(v) : std::string(kRaDefCfgDir) + "/retroarch.cfg";
}
}  // namespace nanora
}  // namespace android
