// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Android's Show Touches / Pointer Location (platform/seams/TouchViz.h;
// parity-13): the framework's input pointer controller draws both, so Nano
// never does.
#include "platform/seams/TouchViz.h"

namespace nanoseam {
namespace touchviz {
bool nanoDraws() { return false; }
void setNanoDrawsForTest(bool) {}
}  // namespace touchviz
}  // namespace nanoseam
