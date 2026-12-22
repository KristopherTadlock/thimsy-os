// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// The host's Show Touches / Pointer Location (platform/seams/TouchViz.h;
// parity-13): settable, so the headless scenarios can turn Nano's drawing on.
#include "platform/seams/TouchViz.h"

#include <atomic>

namespace nanoseam {
namespace touchviz {
namespace {
std::atomic<bool> gDraws{true};
}  // namespace
bool nanoDraws() { return gDraws.load(); }
void setNanoDrawsForTest(bool on) { gDraws.store(on); }
}  // namespace touchviz
}  // namespace nanoseam
