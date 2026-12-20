// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Linux's Show Touches / Pointer Location (platform/seams/TouchViz.h;
// parity-13): no framework draws them, so Nano does (NanoTouchViz.h), gated by
// Cap::TouchViz (the device's touch flag and the touch-viz marker).
#include "platform/seams/TouchViz.h"

namespace nanoseam {
namespace touchviz {
bool nanoDraws() { return true; }
void setNanoDrawsForTest(bool) {}
}  // namespace touchviz
}  // namespace nanoseam
