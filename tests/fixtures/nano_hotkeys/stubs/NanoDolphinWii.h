// What NanoHotkeys.cpp uses of Nano's NanoDolphinWii.h (Thimsy's Wii Remote layouts for Dolphin), for
// building it on the host. The step has its own host test (tests/unit/test_dolphin_wii.py, over
// NanoDolphinWii_test.cpp): here it does nothing.
#pragma once

#include <set>
#include <string>
#include <vector>

namespace android {
namespace dolwii {
inline constexpr const char* kDataDir = "/system/etc/nano_dolphin_wii";
inline constexpr const char* kSwitchProp = "persist.gammaos.dolphin.wii_layouts";
struct Data {};
struct Root {
    std::string config, gameSettings;
};
struct Places {
    std::vector<Root> roots;
    Data data;
    std::string padName, oldPadName, sidecar;
    std::set<std::string> running;
    bool gameLayouts = true;
    std::string launchId3;
};
struct Result {
    std::vector<std::string> written, removed, notes;
};
inline bool loadData(const std::string&, Data*, std::string* why = nullptr) {
    if (why) *why = "host stub";
    return false;
}
inline Result run(const Places&) { return Result(); }
}  // namespace dolwii
}  // namespace android
