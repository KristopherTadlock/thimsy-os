// What NanoHotkeys.cpp uses of Nano's NanoRaConfig.h, for building it on the host. A test may put
// RetroArch's default config folder and the lock elsewhere, and names the config RetroArch's
// launches pass in the test.ra_launch_config property (unset: the default one). D1's MAME migration
// (arcade_controls_plan.md §6.3) has its own host test (test_nano_units.py mameprofiles): here it
// finds no file and does nothing.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cutils/properties.h>

namespace android {
namespace nanora {
inline char kRaDefCfgDir[512] = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
inline char kRaConfigLock[512] = "/data/system/gammaos-hotkeys.lock";
inline constexpr const char* kRaDirProp = "persist.gammaos.retroarch.dir";
inline constexpr const char* kRaDefSd = "/storage/emulated/0/RetroArch";
inline constexpr const char* kRaDefCfgRaw = "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
inline std::string raLaunchConfigNow(const std::string&, std::string*) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("test.ra_launch_config", v, "");
    return v[0] ? std::string(v) : std::string(kRaDefCfgDir) + "/retroarch.cfg";
}
inline std::string raRawPath(const std::string& p) { return p; }

struct MameMigration {
    std::string defaultCfg, launchCfg, defaultDir, sidecar;
    bool retroarchRunning = false;
    std::function<std::string(const std::string&)> raw;
};
enum class MameMigrated : uint8_t { kDone, kAlreadyDone, kRetroArchRuns, kNoFile, kFailed };
inline MameMigrated migrateMameProfiles(const MameMigration&, std::vector<std::string>*) { return MameMigrated::kNoFile; }
}  // namespace nanora
}  // namespace android
