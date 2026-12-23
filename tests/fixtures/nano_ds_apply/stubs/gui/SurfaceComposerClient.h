// What NanoDsLayoutApply.cpp uses of SurfaceFlinger's client, for building it on the host: no displays.
#pragma once

#include <memory>
#include <vector>

#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>

namespace android {
enum { NO_ERROR = 0, NAME_NOT_FOUND = -2 };
template <typename T>
using sp = std::shared_ptr<T>;
class IBinder {};
struct PhysicalDisplayId {};
struct SurfaceComposerClient {
    static std::vector<PhysicalDisplayId> getPhysicalDisplayIds() { return {}; }
    static sp<IBinder> getPhysicalDisplayToken(PhysicalDisplayId) { return nullptr; }
    static int getDisplayState(const sp<IBinder>&, ui::DisplayState*) { return NAME_NOT_FOUND; }
    static int getActiveDisplayMode(const sp<IBinder>&, ui::DisplayMode*) { return NAME_NOT_FOUND; }
};
}  // namespace android
