// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc's failures and warnings (docs/linux/slang-global-shaders.md 4.11). A failure is an
// exception of one class, carrying the status it ends in: parse_fail for the preset, its includes,
// the pragmas and the limits; compile_fail for glslang, SPIRV-Cross and the slang rules. Every
// glslang and SPIRV-Cross refusal is caught and turned into one (4.1), so a bad preset never aborts.
#ifndef THIMSY_SHADERC_DIAG_H
#define THIMSY_SHADERC_DIAG_H

#include <stdexcept>
#include <string>
#include <vector>

namespace thimsy {
namespace shaderc {

enum class Fail { Parse, Compile };

class ShadercError : public std::runtime_error {
public:
    ShadercError(Fail kind, const std::string& message) : std::runtime_error(message), mKind(kind) {}
    Fail kind() const { return mKind; }

private:
    Fail mKind;
};

[[noreturn]] inline void parseFail(const std::string& message) { throw ShadercError(Fail::Parse, message); }
[[noreturn]] inline void compileFail(const std::string& message) { throw ShadercError(Fail::Compile, message); }

// Warnings, in the order they were found. The status file prefixes each with "warning: ".
struct Diagnostics {
    std::vector<std::string> warnings;
    void warn(const std::string& w) { warnings.push_back(w); }
};

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_DIAG_H
