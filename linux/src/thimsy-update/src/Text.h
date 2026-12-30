// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The kernel's and the image's small text files.
#pragma once

#include <string>

namespace thimsy {
namespace update {

std::string readSmall(const std::string& path);   // at most 64 KiB, "" when it cannot be read
std::string firstLine(const std::string& text);   // without its line end and spaces before it
// The value of the line KEY=value ("" when there is none).
std::string valueOf(const std::string& text, const std::string& key);
// The value of the word KEY=value of a command line; *there says whether the word is there at all.
std::string wordOf(const std::string& cmdline, const std::string& key, bool* there = nullptr);

}  // namespace update
}  // namespace thimsy
