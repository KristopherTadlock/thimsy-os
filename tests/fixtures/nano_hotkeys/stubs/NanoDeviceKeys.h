// What NanoHotkeys.cpp uses of Nano's NanoDeviceKeys.h, for building it on the host: the device's
// table entry, whose stick clicks a test may turn off (a device_keys.json entry with
// "stick_clicks": false).
#pragma once

#include "NanoHotkeyCombo.h"

namespace android {
namespace devkeys {
struct Map {
    bool stickClicks = true;
};
inline Map& testMap() {
    static Map m;
    return m;
}
inline const Map& current() { return testMap(); }
}  // namespace devkeys
}  // namespace android
