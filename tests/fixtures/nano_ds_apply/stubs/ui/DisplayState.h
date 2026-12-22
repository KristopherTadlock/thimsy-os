#pragma once

namespace android::ui {
struct DisplayState {
    struct {
        int getWidth() const { return 0; }
        int getHeight() const { return 0; }
    } layerStackSpaceRect;
};
}  // namespace android::ui
