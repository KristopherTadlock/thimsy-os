// What NanoDsLayoutApply.cpp uses of Nano's NanoDisplayTargetSf.h, for building it on the host: no displays.
#pragma once

#include <cstdint>
#include <vector>

#include <gui/SurfaceComposerClient.h>

namespace android::nanodisplay {
inline constexpr uint32_t kBlankLayerStack = 0xffffffffu;
struct Display {
    bool internal = false, ghost = false, hasLayerStack = false;
    uint32_t layerStack = 0;
};
struct Choice {
    int target = -1, second = -1, blankSecond = -1, secondMonitor = -1;
    bool monitor = false;
};
inline std::vector<Display> sfDisplays(const std::vector<PhysicalDisplayId>&) { return {}; }
inline Choice sfChoose(const std::vector<Display>&) { return {}; }
}  // namespace android::nanodisplay
