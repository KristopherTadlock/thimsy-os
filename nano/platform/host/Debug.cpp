// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// The host's debugging credential rule (platform/seams/Debug.h; parity-14):
// settable, so scenarios can exercise the refusal.
#include "platform/seams/Debug.h"

#include <atomic>

namespace nanoseam {
namespace debug {
namespace {
std::atomic<bool> gSet{true};
}  // namespace
bool passwordSet() { return gSet.load(); }
SetResult setPassword(const std::string& text) {
    if (text.empty()) return SetResult::Failed;
    if (text == "thimsy") return SetResult::Public;   // as a release image
    gSet.store(true);
    return SetResult::Ok;
}
const char* helpText(const char*) { return nullptr; }
void setPasswordSetForTest(bool on) { gSet.store(on); }
}  // namespace debug
}  // namespace nanoseam
