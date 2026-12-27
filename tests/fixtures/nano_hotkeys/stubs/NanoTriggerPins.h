// What NanoHotkeys.cpp uses of Nano's NanoTriggerPins.h, for building it on the host. The move of the
// emulators' L2/R2 key pins to the trigger axes has its own host test (tests/unit/test_trigger_pins.py,
// over NanoTriggerPins_test.cpp): here it does nothing.
#pragma once

#include <set>
#include <string>
#include <vector>

namespace android {
namespace trigpins {
struct Places {
    std::vector<std::string> raConfigs;
    std::string raDefaultConfigDir;
    std::vector<std::string> dolphinConfigDirs;
    std::string dolphinRenameId;
    std::string ppssppSystemDir;
    std::vector<std::string> seedlessKeymaps;
    std::string seedlessConfig;
    std::vector<std::string> yabaKeymaps;
    std::string azaharPrefs;
    std::string azaharConfigDir;
    std::string padName;
    std::string sidecar;
    std::set<std::string> running;
    bool padAnalogOnly = true;
};
inline bool padAnalogOnly(bool found, bool hasTl2, bool hasTr2) { return found && !hasTl2 && !hasTr2; }
struct Result {
    std::vector<std::string> changed, notes;
};
inline Result run(const Places&) { return Result(); }
}  // namespace trigpins
}  // namespace android
