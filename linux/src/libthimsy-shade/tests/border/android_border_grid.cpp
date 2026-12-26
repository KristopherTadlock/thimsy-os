// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Android's own ThimsyBorderGrid.cpp, out of the patch series, with the names border/ThimsyBorderGrid.h
// runs beside the C port's: the same renames as there.

#include "ThimsyPixelGrid.h"

namespace android::renderengine::skia::pixelgrid {
// formatState's two-lock form is ThimsyPixelGrid's; the rename below would take it along.
inline std::string androidFormatState(const AxisLock& x, const AxisLock& y, bool texelX, bool texelY) {
    return formatState(x, y, texelX, texelY);
}
} // namespace android::renderengine::skia::pixelgrid

#include "android_border_names.h"

#include "pixelgrid/ThimsyBorderGrid.cpp"
