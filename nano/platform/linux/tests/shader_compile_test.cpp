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

// SHADER-CUSTOM's Linux spawner (W40-D6c, docs/linux/DECISIONS.md CU-W40-D6-3): the job file and the
// request, the result matched by the job's id (another job's line, or one an earlier Nano left, is not
// this one's), the stderr tail of a process that died, the end a session that never answers is given,
// the one-process lock, the files' atomic write, and the whole driver against a session that answers
// through the store, over a scratch run folder.

#include "ShaderCompileIo.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "shade/ShadeCompile.h"

namespace ts = thimsy::shade;
namespace ls = thimsy::shade::linuxsession;
namespace sc = nanolinux::shadercompile;

namespace {

class ShaderCompileTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        run_ = dir_ / "shaderc";
        ASSERT_EQ(mkdir(run_.c_str(), 0755), 0);
        paths_.runDir = run_;
        paths_.jobFile = run_ + "/job";
        paths_.stderrFile = run_ + "/stderr";
        paths_.lockFile = run_ + "/nano.lock";
    }
    sc::SessionShadeIo make() {
        return sc::SessionShadeIo(paths_, [this](const std::string& v) { requests_.push_back(v); },
                                  [this] { return now_; });
    }
    static ts::CompileJob job(const std::string& preset) {
        ts::CompileJob j;
        j.preset = preset;
        j.roots = {"/storage/emulated/0/GammaShader"};
        return j;
    }
    std::string run_;
    sc::SessionPaths paths_;
    std::vector<std::string> requests_;
    long long now_ = 5000;
};

void writeText(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// How many temporary files a write left in a folder.
int temporaries(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return -1;
    int n = 0;
    while (const dirent* e = readdir(d))
        if (std::string(e->d_name).find(".tmp.") != std::string::npos) n++;
    closedir(d);
    return n;
}

}  // namespace

// The job file is the session's format with an id, written whole, then one request.
TEST_F(ShaderCompileTest, ASpawnWritesTheJobAndAsksTheSession) {
    sc::SessionShadeIo io = make();
    ASSERT_TRUE(io.spawn(job("/storage/emulated/0/GammaShader/crt.slangp")));
    EXPECT_EQ(io.jobId(), 5000u);
    ASSERT_EQ(requests_.size(), 1u);
    EXPECT_EQ(requests_[0], ls::kVerb);
    ts::CompileJob back;
    unsigned long id = 0;
    std::string why;
    ASSERT_TRUE(ls::jobParse(compat_test::readFile(paths_.jobFile), &back, &id, &why)) << why;
    EXPECT_EQ(id, 5000u);
    EXPECT_EQ(back.preset, "/storage/emulated/0/GammaShader/crt.slangp");
    EXPECT_EQ(back.roots, std::vector<std::string>({"/storage/emulated/0/GammaShader"}));
    // No temporary file is left beside it.
    EXPECT_EQ(temporaries(run_), 0);
    // A second job in the same millisecond still gets a new id.
    ASSERT_TRUE(io.spawn(job("/storage/emulated/0/GammaShader/crt.slangp")));
    EXPECT_EQ(io.jobId(), 5001u);
}

// Review round 2, S3: a job whose text cannot be built (jobText gives "" for a path of SB_PATH_MAX
// bytes or more, one that is not absolute, or one with a newline) was written as an empty job file
// and asked for all the same. The session refuses such a job and writes no result, so the menu showed
// "compiling" until the 90 s without an answer ran out. It is not started now: no file, no request,
// no wait, and the job before it keeps its id and its file.
TEST_F(ShaderCompileTest, AJobWhoseTextCannotBeBuiltIsNotStarted) {
    sc::SessionShadeIo io = make();
    const std::string longPreset = "/" + std::string(SB_PATH_MAX, 'p') + ".slangp";
    ASSERT_EQ(ls::jobText(job(longPreset), 1), "");
    EXPECT_FALSE(io.spawn(job(longPreset)));
    EXPECT_TRUE(requests_.empty());
    EXPECT_EQ(access(paths_.jobFile.c_str(), F_OK), -1);
    EXPECT_EQ(io.jobId(), 0u);
    ts::CompileEnd end;
    EXPECT_FALSE(io.pollEnd(&end));   // nothing is waited for
    now_ += ts::kTimeoutMs + sc::kNoAnswerGraceMs + 1;
    EXPECT_FALSE(io.pollEnd(&end));

    // A root too long does the same, and a good job's file is left as it was.
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    const std::string written = compat_test::readFile(paths_.jobFile);
    const unsigned long id = io.jobId();
    ts::CompileJob bad = job("/p.slangp");
    bad.roots.push_back("/" + std::string(SB_PATH_MAX, 'r'));
    EXPECT_FALSE(io.spawn(bad));
    EXPECT_FALSE(io.spawn(job("relative.slangp")));
    EXPECT_FALSE(io.spawn(job("/a\nroot /etc")));
    EXPECT_EQ(requests_.size(), 1u);
    EXPECT_EQ(compat_test::readFile(paths_.jobFile), written);
    EXPECT_EQ(io.jobId(), id);
}

// CLOCK_MONOTONIC in milliseconds has ten digits after 11.6 days of uptime, and the session reads
// nine: the job written then must still be one the session takes, and its result still ends it.
TEST_F(ShaderCompileTest, AJobAfterTwelveDaysOfUptimeIsStillOneTheSessionReads) {
    now_ = 12LL * 24 * 3600 * 1000;   // 1036800000
    sc::SessionShadeIo io = make();
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    ts::CompileJob back;
    unsigned long id = 0;
    std::string why;
    ASSERT_TRUE(ls::jobParse(compat_test::readFile(paths_.jobFile), &back, &id, &why)) << why;
    EXPECT_EQ(id, io.jobId());
    EXPECT_LE(id, ls::kJobIdMax);
    ts::CompileEnd end;
    EXPECT_FALSE(io.pollEnd(&end));
    property_set(ls::kResultKey, ls::resultValue(id, ts::CompileEnd()).c_str());
    ASSERT_TRUE(io.pollEnd(&end));
    EXPECT_EQ(end.how, ts::Ended::Exited);
    // The next one, a moment later, has its own id.
    now_ += 40;
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    EXPECT_NE(io.jobId(), id);
    ASSERT_TRUE(ls::jobParse(compat_test::readFile(paths_.jobFile), &back, &id, &why)) << why;
    EXPECT_EQ(id, io.jobId());
}

// Only the line with this job's id ends it; the stderr tail comes with a process that died.
TEST_F(ShaderCompileTest, TheResultIsTheOneWithThisJobsId) {
    sc::SessionShadeIo io = make();
    ts::CompileEnd end;
    EXPECT_FALSE(io.pollEnd(&end));   // nothing asked yet
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    EXPECT_FALSE(io.pollEnd(&end));   // no result yet
    ts::CompileEnd other;
    other.how = ts::Ended::Signalled;
    other.code = 9;
    property_set(ls::kResultKey, ls::resultValue(4999, other).c_str());   // an earlier job's
    EXPECT_FALSE(io.pollEnd(&end));
    std::string longErr(3000, 'x');
    longErr += "the end\n";
    writeText(paths_.stderrFile, longErr);
    ts::CompileEnd oom;
    oom.how = ts::Ended::OutOfMemory;
    property_set(ls::kResultKey, ls::resultValue(5000, oom).c_str());
    ASSERT_TRUE(io.pollEnd(&end));
    EXPECT_EQ(end.how, ts::Ended::OutOfMemory);
    EXPECT_EQ(end.stderrTail.size(), ts::kStderrTailMax);
    EXPECT_EQ(end.stderrTail.substr(end.stderrTail.size() - 8), "the end\n");
    EXPECT_FALSE(io.pollEnd(&end));   // reported once
    // An exit carries no stderr: the status file speaks for it.
    now_ = 9000;
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    property_set(ls::kResultKey, ls::resultValue(9000, ts::CompileEnd()).c_str());
    ASSERT_TRUE(io.pollEnd(&end));
    EXPECT_EQ(end.how, ts::Ended::Exited);
    EXPECT_EQ(end.code, 0);
    EXPECT_TRUE(end.stderrTail.empty());
}

// shaderc could not be started (no memory for the fork, say), so nothing opened the stderr file: what
// the preset before left in it is not shown as this one's error.
TEST_F(ShaderCompileTest, TheErrorTextOfTheJobBeforeIsNotThisOnes) {
    sc::SessionShadeIo io = make();
    writeText(paths_.stderrFile, "other.slang:12: syntax error\n");
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    ts::CompileEnd notStarted;
    notStarted.how = ts::Ended::NotStarted;
    property_set(ls::kResultKey, ls::resultValue(io.jobId(), notStarted).c_str());
    ts::CompileEnd end;
    ASSERT_TRUE(io.pollEnd(&end));
    EXPECT_EQ(end.how, ts::Ended::NotStarted);
    EXPECT_EQ(end.stderrTail, "");
}

// A session that never answers: not started, once its own limit and the grace have passed.
TEST_F(ShaderCompileTest, ASessionThatNeverAnswersEndsTheJobAsNotStarted) {
    sc::SessionShadeIo io = make();
    ASSERT_TRUE(io.spawn(job("/p.slangp")));
    ts::CompileEnd end;
    now_ += ts::kTimeoutMs + sc::kNoAnswerGraceMs;
    EXPECT_FALSE(io.pollEnd(&end));
    now_ += 1;
    ASSERT_TRUE(io.pollEnd(&end));
    EXPECT_EQ(end.how, ts::Ended::NotStarted);
}

// No run folder (no ShaderCompile module): no job, and the launcher is told at once.
TEST_F(ShaderCompileTest, NoRunFolderNoJob) {
    ASSERT_EQ(rmdir(run_.c_str()), 0);
    sc::SessionShadeIo io = make();
    EXPECT_FALSE(io.spawn(job("/p.slangp")));
    EXPECT_TRUE(requests_.empty());
    EXPECT_FALSE(io.claim());
}

// One process at a time: the lock is held until the holder goes.
TEST_F(ShaderCompileTest, OneDriverAtATime) {
    {
        sc::SessionShadeIo first = make();
        ASSERT_TRUE(first.claim());
        EXPECT_TRUE(first.claim());   // still its own
        sc::SessionShadeIo second = make();
        EXPECT_FALSE(second.claim());
    }
    sc::SessionShadeIo third = make();
    EXPECT_TRUE(third.claim());
}

// The files and keys: an atomic write, a missing file, canonical paths, the store.
TEST_F(ShaderCompileTest, TheFilesAndKeys) {
    ts::FileShadeIo io;
    const std::string f = dir_ / "meta";
    ASSERT_TRUE(io.writeFile(f, "CURV|Curvature|0.5|0|1|0.05\n"));
    std::string text;
    ASSERT_TRUE(io.readFile(f, &text));
    EXPECT_EQ(text, "CURV|Curvature|0.5|0|1|0.05\n");
    ts::FileStat st;
    ASSERT_TRUE(io.statFile(f, &st));
    EXPECT_EQ(st.size, (long long)text.size());
    EXPECT_GT(st.mtimeNs, 0);
    EXPECT_FALSE(io.statFile(dir_.path(), &st));   // a folder is not a file
    EXPECT_FALSE(io.readFile(dir_ / "none", &text));
    EXPECT_FALSE(io.writeFile(dir_ / "no/such/folder", "x"));
    ASSERT_EQ(symlink(f.c_str(), (dir_ / "link").c_str()), 0);
    EXPECT_EQ(io.canonical(dir_ / "link"), io.canonical(f));
    EXPECT_EQ(io.canonical(dir_ / "none"), "");
    EXPECT_EQ(io.canonical(""), "");
    io.removeFile(f);
    EXPECT_FALSE(io.readFile(f, &text));
    io.setProperty(ts::kCompileKey, "compiling");
    EXPECT_EQ(io.getProperty(ts::kCompileKey), "compiling");
    EXPECT_FALSE(io.spawn(job("/p.slangp")));   // the host's: no compiler
}

// A write's temporary name is its own: one left by a killed process is not in the way, nothing is
// left behind, and a file over the read limit is not read.
TEST_F(ShaderCompileTest, AWriteLeavesOnlyItsFile) {
    ts::FileShadeIo io(ts::kSharedFile);
    const std::string f = dir_ / "values";
    ASSERT_TRUE(io.writeFile(f, "CURV=0.5\n"));
    ASSERT_TRUE(io.writeFile(f, "CURV=0.6\n"));
    std::string text;
    ASSERT_TRUE(io.readFile(f, &text));
    EXPECT_EQ(text, "CURV=0.6\n");
    struct stat st;
    ASSERT_EQ(stat(f.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0666u);   // GammaShader is shared storage: over the umask
    EXPECT_EQ(temporaries(dir_.path()), 0);
    ASSERT_TRUE(io.writeFile(f, std::string(ts::kReadMax + 1, 'x')));
    EXPECT_FALSE(io.readFile(f, &text));
}

// The installed compiler's line comes from the file thimsy-shaderc's build installs: its first line.
// With no file the policy is told nothing ("": it then refuses no cached bundle for its compiler).
TEST_F(ShaderCompileTest, TheConfigNamesTheInstalledCompiler) {
    const std::string file = dir_ / "compiler";
    EXPECT_EQ(sc::linuxConfig(dir_ / "no-builtins", file).compiler, "");
    writeText(file, "thimsy-shaderc 1.0.0 glslang=15.1.0 spirv-cross=1.4.309.0\n");
    EXPECT_EQ(sc::linuxConfig(dir_ / "no-builtins", file).compiler,
              "thimsy-shaderc 1.0.0 glslang=15.1.0 spirv-cross=1.4.309.0");
    writeText(file, "thimsy-shaderc 1.0.1 glslang=15 spirv-cross=1 \r\nmore\n");
    EXPECT_EQ(sc::linuxConfig(dir_ / "no-builtins", file).compiler, "thimsy-shaderc 1.0.1 glslang=15 spirv-cross=1");
    writeText(file, "\n");
    EXPECT_EQ(sc::linuxConfig(dir_ / "no-builtins", file).compiler, "");
}

// The whole driver: Boot compiles a preset with no bundle, the session's answer through the store
// ends it, and the result is published.
TEST_F(ShaderCompileTest, TheDriverOverTheSessionsSpawner) {
    const std::string user = dir_ / "GammaShader";
    const std::string cache = dir_ / "cache";
    ASSERT_EQ(mkdir(user.c_str(), 0755), 0);
    ASSERT_EQ(mkdir(cache.c_str(), 0755), 0);
    writeText(user + "/crt.slangp", "shaders = 1\n");
    sc::SessionShadeIo io = make();
    ts::ShadeConfig cfg = sc::linuxConfig(dir_ / "no-builtins");
    EXPECT_EQ(cfg.cacheDir, ls::kCacheDir);
    EXPECT_EQ(cfg.statusPath, ls::kStatusFile);
    EXPECT_TRUE(cfg.builtinDir.empty());
    EXPECT_GT(cfg.ramBytes, 0u);
    cfg.cacheDir = cache;
    cfg.userDir = user;
    cfg.statusPath = run_ + "/status";
    cfg.roots = {user};
    property_set("persist.gammaos.shader.enable", "1");
    property_set("persist.gammaos.shader.type", "custom-vk");
    property_set(ts::kPresetKey, (user + "/crt.slangp").c_str());
    ts::ShadeDriver d(io, cfg);
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.shown().compile, "compiling");
    ASSERT_EQ(requests_.size(), 1u);
    // The session's shaderc fails to parse it.
    writeText(run_ + "/status", "parse_fail\ncrt.slangp:1: no passes\n");
    property_set(ls::kResultKey, ls::resultValue(io.jobId(), [] {
                                     ts::CompileEnd e;
                                     e.code = 1;
                                     return e;
                                 }()).c_str());
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.ends(), 1u);
    EXPECT_EQ(d.shown().compile, "parse_fail");
    EXPECT_EQ(d.shown().errorLine, "crt.slangp:1: no passes");
    EXPECT_EQ(io.getProperty(ts::kBundleKey), "");   // no bundle for a failure (an empty value unsets the key)
    EXPECT_EQ(compat_test::readFile(user + "/.shader_error"), "crt.slangp:1: no passes\n");
}
