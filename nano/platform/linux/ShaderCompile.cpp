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

// Linux's custom-shader parts (platform/seams/ShaderCompile.h; SHADER-CUSTOM, CU-W40-D6-3): the
// session's spawner (ShaderCompileIo.h), Linux's places, and the preset browser's roots.

#define LOG_TAG "ThimsyShaderCompile"

#include "ShaderCompileIo.h"
#include "platform/seams/ShaderCompile.h"

#include <string.h>
#include <sys/file.h>
#include <sys/sysinfo.h>
#include <time.h>

#include <algorithm>

#include <log/log.h>

#include "ControlKeys.h"
#include "NanoPlatform.h"

namespace ts = thimsy::shade;
namespace ls = thimsy::shade::linuxsession;

namespace nanolinux {
namespace shadercompile {

namespace {

long long monotonicMs() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<long long>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

bool isDir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

}  // namespace

SessionShadeIo::SessionShadeIo(SessionPaths paths, Request request, Clock clock)
    : paths_(std::move(paths)), request_(std::move(request)), clock_(std::move(clock)) {
    if (!request_) request_ = [](const std::string& verb) { controlkeys::sessionRequest(verb); };
    if (!clock_) clock_ = monotonicMs;
}

SessionShadeIo::~SessionShadeIo() {
    if (lockFd_ >= 0) close(lockFd_);
}

bool SessionShadeIo::spawn(const ts::CompileJob& job) {
    // Within the nine digits the session reads, whatever the uptime (ShadeCompile.h jobId).
    const unsigned long id = ls::jobId(clock_(), id_);
    // No text: a path the job file cannot carry (not absolute, a newline, SB_PATH_MAX bytes or more).
    // An empty job would be refused by the session with no result line, and the wait below would run
    // its whole 90 s before the error showed.
    const std::string text = ls::jobText(job, id);
    if (text.empty()) {
        ALOGW("shader compile: no job for %s: a path the job file cannot carry", job.preset.c_str());
        return false;
    }
    if (!writeFile(paths_.jobFile, text)) {
        ALOGW("shader compile: cannot write %s (%s): is thimsy-session's ShaderCompile module up?",
              paths_.jobFile.c_str(), strerror(errno));
        return false;
    }
    // What the job before wrote: a shaderc that never gets as far as opening the file leaves it, and
    // pollEnd would show it as this preset's error.
    removeFile(paths_.stderrFile);
    id_ = id;
    waiting_ = true;
    sentMs_ = clock_();
    request_(ls::kVerb);
    ALOGI("shader compile: job %lu for %s", id, job.preset.c_str());
    return true;
}

bool SessionShadeIo::pollEnd(ts::CompileEnd* out) {
    if (!waiting_) return false;
    unsigned long id = 0;
    ts::CompileEnd e;
    if (ls::resultParse(getProperty(ls::kResultKey), &id, &e) && id == id_) {
        if (e.how != ts::Ended::Exited) {
            std::string err;
            if (readFile(paths_.stderrFile, &err) && err.size() > ts::kStderrTailMax)
                err.erase(0, err.size() - ts::kStderrTailMax);
            e.stderrTail = err;
        }
        waiting_ = false;
        *out = e;
        return true;
    }
    if (clock_() - sentMs_ > ts::kTimeoutMs + kNoAnswerGraceMs) {
        ALOGW("shader compile: no result for job %lu from thimsy-session", id_);
        waiting_ = false;
        *out = ts::CompileEnd();
        out->how = ts::Ended::NotStarted;
        return true;
    }
    return false;
}

bool SessionShadeIo::claim() {
    if (lockFd_ >= 0) return true;
    if (!isDir(paths_.runDir)) return false;   // no session runner (yet)
    const int fd = open(paths_.lockFile.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return false;
    }
    lockFd_ = fd;
    return true;
}

ts::ShadeConfig linuxConfig(const std::string& builtinDir, const std::string& compilerFile) {
    ts::ShadeConfig c;
    c.binary = ls::kBinary;
    c.cacheDir = ls::kCacheDir;
    c.userDir = ls::kUserDir;
    c.statusPath = ls::kStatusFile;
    if (isDir(builtinDir)) c.builtinDir = builtinDir;
    // The first line of the file thimsy-shaderc's build installs. A cached bundle whose manifest
    // names another compiler is compiled again (ShadeCompile.h's lookup).
    std::string line;
    if (ts::FileShadeIo().readFile(compilerFile, &line)) {
        line.erase(std::min(line.find('\n'), line.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() < SB_TEXT_MAX) c.compiler = line;
    }
    if (c.compiler.empty())
        ALOGW("shader compile: no compiler line in %s: a bundle an earlier thimsy-shaderc cached is not told apart",
              compilerFile.c_str());
    struct sysinfo si;
    if (sysinfo(&si) == 0) c.ramBytes = static_cast<unsigned long long>(si.totalram) * si.mem_unit;
    return c;
}

}  // namespace shadercompile
}  // namespace nanolinux

namespace nanoseam {
namespace shadercompile {

namespace {
nanolinux::shadercompile::SessionShadeIo& theIo() {
    static nanolinux::shadercompile::SessionShadeIo io;
    return io;
}
}  // namespace

thimsy::shade::ShadeIo* io() { return &theIo(); }

thimsy::shade::ShadeConfig config() { return nanolinux::shadercompile::linuxConfig(); }

bool claim() { return theIo().claim(); }

std::string rootPath(Root root) {
    switch (root) {
        case Root::GammaShader: return "/data/media/0/GammaShader";
        case Root::RetroArchShaders: return "/usr/share/retroarch/shaders";
        case Root::RetroArchPresets: {
            // The launcher's RetroArch config folder, the one every launch's config sits beside.
            const nanoplat::RetroArchFiles f = nanoplat::get().launcher->retroarchFiles();
            return f.defaultConfigDir;
        }
    }
    return std::string();
}

}  // namespace shadercompile
}  // namespace nanoseam
