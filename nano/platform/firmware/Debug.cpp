// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Android's debugging credential rule (platform/seams/Debug.h; parity-14):
// adbd's per-computer question is the authorization, so Nano asks nothing.
#include "platform/seams/Debug.h"

namespace nanoseam {
namespace debug {
bool passwordSet() { return true; }
SetResult setPassword(const std::string&) { return SetResult::Failed; }
const char* helpText(const char*) { return nullptr; }
void setPasswordSetForTest(bool) {}
}  // namespace debug
}  // namespace nanoseam
