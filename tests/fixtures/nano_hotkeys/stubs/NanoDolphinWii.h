// What NanoHotkeys.cpp uses of Nano's NanoDolphinWii.h (Thimsy's Wii Remote layouts for Dolphin), for
// building it on the host. The step has its own host test (tests/unit/test_dolphin_wii.py, over
// NanoDolphinWii_test.cpp): here it does nothing, unless a test sets testDolphinRun (what each run was given).
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace dolwii {
inline constexpr const char* kDataDir = "/system/etc/nano_dolphin_wii";
inline constexpr const char* kSlots56Id = "slots56-dolphin:";
inline constexpr const char* kSwitchProp = "persist.gammaos.dolphin.wii_layouts";
struct Data {};
struct Root {
    std::string config, gameSettings;
    std::string configBefore, gameSettingsBefore;   // review58-5
};
struct Places {
    std::vector<Root> roots;
    Data data;
    std::string padName, oldPadName, sidecar;
    std::set<std::string> running;
    bool gameLayouts = true;
    bool controllerEnable = true;
    std::string launchId3;
};
struct Result {
    std::vector<std::string> written, removed, notes;
};
inline std::function<void(const Places&)>& testDolphinRun() {
    static std::function<void(const Places&)> f;
    return f;
}
inline bool loadData(const std::string&, Data*, std::string* why = nullptr) {
    if (testDolphinRun()) return true;
    if (why) *why = "host stub";
    return false;
}
inline Result run(const Places& p) {
    if (testDolphinRun()) testDolphinRun()(p);
    return Result();
}
}  // namespace dolwii
}  // namespace android
