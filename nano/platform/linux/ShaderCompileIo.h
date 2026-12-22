/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Linux's spawner for the shared launch policy (platform/seams/ShaderCompile.h; CU-W40-D6-3):
// thimsy-session's ShaderCompile module runs the compile (CU-W40-D6-2). spawn() writes the job file
// (shade/ShadeCompile.h's linuxsession::jobText, with an id) and asks `shaderc`; pollEnd() reads
// sys.thimsy.shaderc.result and takes the line whose id is the job's, then the stderr file's tail for
// a process that died. A session that never answers (no ShaderCompile module, or it stopped) ends the
// job as not started 30 s after its own 60 s limit, so Nano never shows "Preparing..." for ever.
//
// The id is the monotonic clock in ms when the job was written (one more than the last if that is not
// later): unique across Nano's processes in a boot, so a result for the other process's job, or for
// one an earlier Nano left, never reads as this one's. claim() is the one-process lock (flock on
// <run dir>/nano.lock), held until the process exits.
#pragma once

#include <functional>
#include <string>

#include "shade/ShadeFileIo.h"

namespace nanolinux {
namespace shadercompile {

struct SessionPaths {
    std::string runDir = thimsy::shade::linuxsession::kRunDir;
    std::string jobFile = thimsy::shade::linuxsession::kJobFile;
    std::string stderrFile = thimsy::shade::linuxsession::kStderrFile;
    std::string lockFile = std::string(thimsy::shade::linuxsession::kRunDir) + "/nano.lock";
};

constexpr long long kNoAnswerGraceMs = 30000;   // past the session's own limit (kTimeoutMs)
constexpr const char kBuiltinDir[] = "/usr/share/thimsy/shaders/builtin";
// The installed compiler's line, which thimsy-shaderc's build installs beside the binary
// (nano/shaderc/CMakeLists.txt: what `thimsy-shaderc --version` prints).
constexpr const char kCompilerFile[] = "/usr/share/thimsy/shaderc/compiler";

class SessionShadeIo : public thimsy::shade::FileShadeIo {
 public:
    using Request = std::function<void(const std::string& verb)>;
    using Clock = std::function<long long()>;   // CLOCK_MONOTONIC, in ms

    // Defaults: the real run folder, controlkeys::sessionRequest, CLOCK_MONOTONIC.
    explicit SessionShadeIo(SessionPaths paths = SessionPaths(), Request request = Request(), Clock clock = Clock());
    ~SessionShadeIo() override;

    bool spawn(const thimsy::shade::CompileJob& job) override;
    bool pollEnd(thimsy::shade::CompileEnd* out) override;

    bool claim();
    unsigned long jobId() const { return id_; }   // the last job's (0: none yet)

 private:
    SessionPaths paths_;
    Request request_;
    Clock clock_;
    unsigned long id_ = 0;
    bool waiting_ = false;
    long long sentMs_ = 0;
    int lockFd_ = -1;
};

// Linux's places (linuxsession's), the built-in bundles' folder when it is there, the RAM, and the
// installed compiler's line from compilerFile ("" when the file is not there: the launch policy
// then cannot tell a bundle an earlier compiler made, which is logged).
thimsy::shade::ShadeConfig linuxConfig(const std::string& builtinDir = kBuiltinDir,
                                       const std::string& compilerFile = kCompilerFile);

}  // namespace shadercompile
}  // namespace nanolinux
