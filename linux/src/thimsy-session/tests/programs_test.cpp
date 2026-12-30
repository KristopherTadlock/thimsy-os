// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Programs that are files on the games drive (linux/docs/programs.md): the list, which programs a command needs,
// each reason one cannot run (core/Programs.h); what is on the drive, a group taken away, the folder tree
// (io/ProgramFiles.h); and the mounts, with every call that can fail (io/ProgramMounts.h).
#include "core/Programs.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "gtest/gtest.h"
#include "io/ProgramFiles.h"
#include "program_fakes.h"
#include "session_sys_fake.h"

using namespace programs_test;
using namespace thimsy::session::programs;

namespace {

List list() {
    List l;
    std::string err;
    EXPECT_TRUE(parseList(listText(), &l, &err));
    EXPECT_EQ("", err);
    return l;
}

struct Folder {
    std::string path = sessionsys_test::tempDir();
    ~Folder() { sessionsys_test::removeTree(path); }
    std::string read(const std::string& name) const {
        std::string t;
        readFile(path + "/" + name, &t);
        return t;
    }
    bool there(const std::string& name) const {
        struct stat st;
        return lstat((path + "/" + name).c_str(), &st) == 0;
    }
};

bool all(const std::string&) { return true; }
bool none(const std::string&) { return false; }

// "id" for a required one, "(id)" for one that comes along.
std::string namesOf(const std::vector<Need>& needs) {
    std::string out;
    for (const Need& n : needs) {
        const std::string id = n.required ? n.program->id : "(" + n.program->id + ")";
        out += (out.empty() ? "" : " ") + id;
    }
    return out;
}

}  // namespace

// ---- The list ----

TEST(ProgramList, Reads) {
    const List l = list();
    ASSERT_EQ(5u, l.size());
    EXPECT_EQ("retroarch/cores", l[2].folder);
    EXPECT_EQ(12288u, l[2].size);
    EXPECT_EQ(2u, l[2].dataBlocks);
    EXPECT_TRUE(byId(l, "core-fceumm") == &l[2]);
    EXPECT_TRUE(byId(l, "core") == nullptr);
    const DmTarget t = verityTarget(l[0], "/dev/loop3");
    EXPECT_EQ("verity", t.type);
    EXPECT_EQ(16u, t.length);
    EXPECT_EQ("1 /dev/loop3 /dev/loop3 4096 4096 2 2 sha256 " + std::string(64, 'a') + " -", t.params);
}

TEST(ProgramList, RefusesWhatIsNotAsItHasToBe) {
    const std::string good = listText();
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"\"format\":1", "\"format\":2"},
        {"\"id\":\"ppsspp\"", "\"id\":\"../x\""},
        {"\"id\":\"ppsspp\"", "\"id\":\"retroarch\""},          // twice
        {"\"kind\":\"program\"", "\"kind\":\"script\""},
        {"\"folder\":\"ppsspp\"", "\"folder\":\"../ppsspp\""},
        {"\"folder\":\"ppsspp\"", "\"folder\":\"a/b/c\""},
        {"ppsspp-111111111111.img", "ppsspp-11111111111.img"},
        {"ppsspp-111111111111.img", "other-111111111111.img"},
        {"\"size\":12288", "\"size\":8192"},                    // no room for its hash tree
        {"\"data_blocks\":2", "\"data_blocks\":0"},
        {std::string(64, 'a'), std::string(63, 'a') + " "},     // it goes to the kernel as one word
    };
    for (const auto& c : cases) {
        std::string text = good;
        const size_t at = text.find(c.first);
        ASSERT_NE(std::string::npos, at) << c.first;
        text.replace(at, c.first.size(), c.second);
        List l;
        std::string err;
        EXPECT_FALSE(parseList(text, &l, &err)) << c.second;
        EXPECT_NE("", err);
        EXPECT_TRUE(l.empty());
    }
    List l;
    std::string err;
    EXPECT_FALSE(parseList("{\"format\":1,\"programs\":[]}", &l, &err));
    EXPECT_FALSE(parseList("not json", &l, &err));
}

TEST(ProgramList, FileNames) {
    EXPECT_TRUE(isFileOf("ppsspp", "ppsspp-0123456789ab.img"));
    EXPECT_FALSE(isFileOf("ppsspp", "ppsspp-0123456789ab.img.part"));
    EXPECT_TRUE(isFileOf("ppsspp", "ppsspp-0123456789ab.img.part", true));
    EXPECT_FALSE(isFileOf("ppsspp", "ppsspp-0123456789AB.img"));
    EXPECT_FALSE(isFileOf("ppsspp", "ppsspp2-0123456789ab.img"));
    EXPECT_FALSE(isFileOf("ppsspp", "my notes.txt"));
    // An id that begins as another's does.
    EXPECT_FALSE(isFileOf("retroarch", "retroarch-shaders-0123456789ab.img"));
}

// ---- What a command needs ----

TEST(ProgramNeeds, OneProgram) {
    const List l = list();
    EXPECT_EQ("ppsspp", namesOf(needed(l, {"/usr/bin/PPSSPPSDL", "/storage/X/ROMs/psp/a.iso"}, none)));
    EXPECT_EQ("", namesOf(needed(l, {"/usr/bin/PPSSPPSDL2"}, all)));
    EXPECT_EQ("", namesOf(needed(l, {}, all)));
    // A program of the system's own gets nothing, the shared data neither.
    EXPECT_EQ("", namesOf(needed(l, {"/usr/bin/foot"}, all)));
}

TEST(ProgramNeeds, ACoreInAnyWordAndTheDataThatIsThere) {
    const List l = list();
    EXPECT_EQ("retroarch core-fceumm (retroarch-shaders)",
              namesOf(needed(l, {"/usr/bin/retroarch", "-L", "/usr/lib/libretro/fceumm_libretro.so", "a.nes"}, all)));
    EXPECT_EQ("retroarch core-fceumm",
              namesOf(needed(l, {"/usr/bin/retroarch", "-L", "/usr/lib/libretro/fceumm_libretro.so"}, none)));
}

TEST(ProgramNeeds, RetroarchAloneGetsAllCoresThatAreThere) {
    const List l = list();
    EXPECT_EQ("retroarch (core-gambatte)", namesOf(needed(l, {"/usr/bin/retroarch", "--menu"}, [](const std::string& id) {
                  return id == "core-gambatte";
              })));
}

TEST(ProgramNeeds, WhatComesWithIt) {
    std::string text = listText();
    const std::string without = "\"/usr/bin/PPSSPPSDL\"],\"with\":[";
    text.replace(text.find(without), without.size(), without + "\"retroarch-shaders\"");
    List l;
    ASSERT_TRUE(parseList(text, &l, nullptr));
    EXPECT_EQ("ppsspp (retroarch-shaders)", namesOf(needed(l, {"/usr/bin/PPSSPPSDL"}, all)));
    EXPECT_EQ("ppsspp", namesOf(needed(l, {"/usr/bin/PPSSPPSDL"}, none)));
}

// ---- Why not ----

TEST(ProgramTrouble, EachWhy) {
    const List l = list();
    const std::vector<Need> needs = needed(l, {"/usr/bin/retroarch", "/usr/lib/libretro/fceumm_libretro.so"}, all);
    Look look;
    look.state = DriveState::Preparing;
    EXPECT_EQ("program:preparing:retroarch", troubleOf(look, needs));
    look.state = DriveState::NoDrive;
    EXPECT_EQ("program:nodrive:retroarch", troubleOf(look, needs));
    look.state = DriveState::Ready;
    look.programs = {{"retroarch", FileState::Ok}, {"core-fceumm", FileState::Ok}};
    EXPECT_EQ("", troubleOf(look, needs));   // the shaders are missing: it runs without
    for (const auto& c : std::map<FileState, std::string>{
             {FileState::Missing, "missing"}, {FileState::Other, "other"}, {FileState::Damaged, "damaged"}}) {
        look.programs["core-fceumm"] = c.first;
        EXPECT_EQ("program:" + c.second + ":core-fceumm", troubleOf(look, needs));
        EXPECT_TRUE(isTrouble(troubleOf(look, needs)));
    }
    look.state = DriveState::None;
    look.programs.clear();
    EXPECT_EQ("program:missing:retroarch", troubleOf(look, needs));
    EXPECT_EQ("", troubleOf(look, {}));
    EXPECT_FALSE(isTrouble("app"));
    // The store takes 91 bytes.
    EXPECT_LE(trouble("preparing", std::string(48, 'x')).size() + std::string("launch_failed:").size(), 91u);
}

TEST(ProgramLook, Json) {
    Look look;
    look.state = DriveState::Ready;
    look.drive = "/storage/1234-ABCD";
    look.programs = {{"ppsspp", FileState::Ok}, {"retroarch", FileState::Other}};
    json::Value v;
    ASSERT_TRUE(json::parse(lookJson(look), &v));
    EXPECT_EQ(1, v["format"].asInt(0));
    EXPECT_EQ("ready", v["state"].asString());
    EXPECT_EQ("/storage/1234-ABCD", v["drive"].asString());
    EXPECT_EQ("ok", v["programs"]["ppsspp"].asString());
    EXPECT_EQ("other", v["programs"]["retroarch"].asString());
}

TEST(ProgramDrive, TheBootCardsOnly) {
    EXPECT_EQ("", gamesDriveOf("").path);
    EXPECT_EQ("", gamesDriveOf("{\"volumes\":[{\"id\":\"A\",\"state\":\"mounted\",\"path\":\"/storage/A\"}]}").path);
    const std::string both =
        "{\"volumes\":[{\"id\":\"A\",\"state\":\"mounted\",\"path\":\"/storage/A\",\"boot_disk\":false},"
        "{\"id\":\"B\",\"state\":\"%\",\"path\":\"/storage/B\",\"boot_disk\":true,\"read_only\":true}]}";
    auto with = [&both](const std::string& state) {
        std::string t = both;
        return t.replace(t.find('%'), 1, state);
    };
    const GamesDrive d = gamesDriveOf(with("mounted"));
    EXPECT_EQ("/storage/B", d.path);
    EXPECT_EQ("B", d.id);
    EXPECT_FALSE(d.writable);
    EXPECT_TRUE(gamesDriveOf(with("checking")).checking);
    EXPECT_EQ("", gamesDriveOf(with("checking")).path);
    EXPECT_FALSE(gamesDriveOf(with("ejected")).checking);
}

// ---- The files ----

TEST(ProgramFiles, EachState) {
    Folder f;
    const List l = list();
    Marks marks;
    for (const auto& kv : lookAt(f.path, l, &marks)) EXPECT_EQ(FileState::Missing, kv.second);
    EXPECT_EQ(DriveState::None, stateOf(lookAt(f.path, l, &marks)));

    fillDrive(f.path);
    writeAt(f.path + "/" + kPpssppFile, "short");
    ASSERT_EQ(0, unlink((f.path + "/" + kCoreFile).c_str()));
    writeAt(f.path + "/Linux/opt/retroarch/cores/core-fceumm-aaaaaaaaaaaa.img", "an older one");
    ASSERT_EQ(0, unlink((f.path + "/" + kCore2File).c_str()));
    ASSERT_EQ(0, symlink("/etc/passwd", (f.path + "/" + kCore2File).c_str()));
    std::map<std::string, FileState> now = lookAt(f.path, l, &marks);
    EXPECT_EQ(FileState::Damaged, now["ppsspp"]);
    EXPECT_EQ(FileState::Other, now["core-fceumm"]);
    EXPECT_NE(FileState::Ok, now["core-gambatte"]);   // a link is no program
    EXPECT_EQ(FileState::Ok, now["retroarch"]);
    EXPECT_EQ(DriveState::Ready, stateOf(now));
}

TEST(ProgramFiles, AFolderThatIsALinkIsNotFollowed) {
    Folder f, other;
    fillDrive(other.path);
    ASSERT_EQ(0, symlink((other.path + "/Linux").c_str(), (f.path + "/Linux").c_str()));
    const List l = list();
    Marks marks;
    for (const auto& kv : lookAt(f.path, l, &marks)) EXPECT_EQ(FileState::Missing, kv.second);
    EXPECT_NE(0, removeGroup(f.path, l, "ppsspp"));
    EXPECT_TRUE(other.there(kPpssppFile));
}

TEST(ProgramFiles, DamagedUntilTheFileIsAnother) {
    Folder f;
    fillDrive(f.path);
    const List l = list();
    Marks marks;
    FileMark m;
    ASSERT_TRUE(markOf(f.path, l[0], &m));
    marks[l[0].file] = m;
    EXPECT_EQ(FileState::Damaged, lookAt(f.path, l, &marks)["ppsspp"]);
    EXPECT_EQ(1u, marks.size());
    // Copied back: another time.
    const struct timespec times[2] = {{1000, 0}, {2000, 0}};
    ASSERT_EQ(0, utimensat(AT_FDCWD, (f.path + "/" + kPpssppFile).c_str(), times, 0));
    EXPECT_EQ(FileState::Ok, lookAt(f.path, l, &marks)["ppsspp"]);
    EXPECT_TRUE(marks.empty());
}

TEST(ProgramFiles, RemovesAGroupAndNothingElse) {
    Folder f;
    fillDrive(f.path);
    const std::string cores = f.path + "/Linux/opt/retroarch/cores/";
    writeAt(cores + "core-fceumm-aaaaaaaaaaaa.img", "older");
    writeAt(cores + "core-fceumm-bbbbbbbbbbbb.img.part", "half");
    writeAt(cores + "my-core.img", "the user's");
    EXPECT_EQ(0, removeGroup(f.path, list(), "retroarch-cores"));
    EXPECT_FALSE(f.there(kCoreFile));
    EXPECT_FALSE(f.there(kCore2File));
    EXPECT_FALSE(f.there("Linux/opt/retroarch/cores/core-fceumm-aaaaaaaaaaaa.img"));
    EXPECT_FALSE(f.there("Linux/opt/retroarch/cores/core-fceumm-bbbbbbbbbbbb.img.part"));
    EXPECT_TRUE(f.there("Linux/opt/retroarch/cores/my-core.img"));
    EXPECT_TRUE(f.there(kRetroarchFile));
    EXPECT_TRUE(f.there(kPpssppFile));
}

TEST(ProgramFiles, TheFolderTree) {
    Folder f, sys;
    writeAt(sys.path + "/README.txt", "What this is\n");
    EXPECT_FALSE(treeIsThere(f.path));
    // Without the text nothing is made that would count as done.
    EXPECT_NE(0, makeTree(f.path, sys.path + "/none"));
    EXPECT_FALSE(treeIsThere(f.path));
    writeAt(f.path + "/Linux/etc/mine.conf", "keep");
    EXPECT_EQ(0, makeTree(f.path, sys.path + "/README.txt"));
    EXPECT_TRUE(treeIsThere(f.path));
    EXPECT_EQ("What this is\n", f.read("Linux/README.txt"));
    for (const char* d : {"opt", "usr/local", "home/player", "etc", "var/update"}) EXPECT_TRUE(f.there(std::string("Linux/") + d));
    for (const char* d : {"opt", "usr", "etc", "var"}) EXPECT_TRUE(f.there(std::string("Linux/") + d + "/.nomedia"));
    EXPECT_FALSE(f.there("Linux/home/.nomedia"));   // a user's pictures there are his
    EXPECT_EQ("keep", f.read("Linux/etc/mine.conf"));
    EXPECT_FALSE(f.there("Linux/README.txt.part"));
    // Again: nothing is an error.
    EXPECT_EQ(0, makeTree(f.path, sys.path + "/README.txt"));
}

TEST(ProgramFiles, ATreeBehindALinkIsNotMade) {
    Folder f, other, sys;
    writeAt(sys.path + "/README.txt", "x");
    ASSERT_EQ(0, symlink(other.path.c_str(), (f.path + "/Linux").c_str()));
    EXPECT_NE(0, makeTree(f.path, sys.path + "/README.txt"));
    EXPECT_FALSE(other.there("opt"));
}

// ---- The mounts ----

namespace {

struct Mounting {
    Folder drive;
    List l = list();
    Kernel k;
    unsigned next = 1;
    ProgramFailure failure;
    std::vector<std::string> logs;

    Mounting() { fillDrive(drive.path); }
    std::shared_ptr<ProgramMounts> mount(const std::vector<std::string>& argv) {
        return mountPrograms(std::make_shared<FakeProgramSys>(k), drive.path, needed(l, argv, all), "thimsy-prog-",
                             &next, &failure, [this](const std::string& s) { logs.push_back(s); });
    }
};

const std::vector<std::string> kGame = {"/usr/bin/retroarch", "-L", "/usr/lib/libretro/fceumm_libretro.so"};

}  // namespace

TEST(ProgramMounts, AllOfThem) {
    Mounting m;
    std::shared_ptr<ProgramMounts> p = m.mount(kGame);
    ASSERT_TRUE(p != nullptr);
    ASSERT_EQ(3u, p->all.size());
    EXPECT_EQ("thimsy-prog-1", p->all[0].device);
    EXPECT_TRUE(p->has("core-fceumm"));
    EXPECT_FALSE(p->has("ppsspp"));
    EXPECT_NE(-1, m.k.at("table thimsy-prog-1 verity 1 /dev/loop0 /dev/loop0 4096 4096 2 2 sha256 aaaa"));
    // Each device is told to go with its last user while it is still held, so nothing stays when the
    // session dies; the files and loop devices' descriptors are not needed any more.
    EXPECT_TRUE(m.k.devices.empty());
    std::map<std::string, int> kinds;
    for (const auto& o : m.k.open) kinds[o.second]++;
    EXPECT_EQ((std::map<std::string, int>{{"device", 3}, {"mount", 3}}), kinds);
    p->dropMounts();
    EXPECT_EQ(3u, m.k.open.size());
    p.reset();
    EXPECT_TRUE(m.k.nothingLeft());
}

TEST(ProgramMounts, ACallThatFailsLeavesNothing) {
    struct Case {
        const char* call;
        int error;
        const char* why;
    };
    for (const Case& c : {Case{"file ", ENOENT, "missing"}, Case{"file ", EIO, "damaged"}, Case{"file ", EINVAL, "damaged"},
                          Case{"file ", EMFILE, "failed"}, Case{"loop", EBUSY, "failed"}, Case{"create", ENOMEM, "failed"},
                          Case{"table", EINVAL, "failed"}, Case{"table", ENOMEM, "failed"}, Case{"resume", EIO, "failed"},
                          Case{"open", ENOENT, "failed"}, Case{"mount", EIO, "failed"}, Case{"remove", EIO, "failed"}}) {
        // At the first program, and at the second with the first one mounted.
        for (const char* one : {"", "2"}) {
            Mounting m;
            std::string call = c.call;
            if (*one) {
                if (call == "file ") call += kCoreFile;
                else if (call == "loop") continue;
                else call += call == "mount" ? " /dev/dm-2" : " thimsy-prog-2";
            }
            m.k.failures = {{call, c.error}};
            EXPECT_TRUE(m.mount(kGame) == nullptr) << call << " " << c.error;
            EXPECT_EQ(c.why, m.failure.why) << call << " " << c.error;
            EXPECT_EQ(*one ? "core-fceumm" : "retroarch", m.failure.id) << call;
            EXPECT_NE("", m.failure.detail);
            EXPECT_TRUE(m.k.nothingLeft()) << call << " " << c.error;
        }
    }
}

TEST(ProgramMounts, AWrongSizeAndAWrongBlockAreDamage) {
    Mounting m;
    writeAt(m.drive.path + "/" + kCoreFile, "short");
    EXPECT_TRUE(m.mount(kGame) == nullptr);
    EXPECT_EQ("damaged", m.failure.why);
    EXPECT_TRUE(m.k.nothingLeft());
    Mounting n;
    n.k.failures = {{"mount /dev/dm-1", EIO}};
    n.k.bad = {"thimsy-prog-1"};
    EXPECT_TRUE(n.mount(kGame) == nullptr);
    EXPECT_EQ("damaged", n.failure.why);
}

TEST(ProgramMounts, WhatOnlyComesAlongIsLeftOut) {
    Mounting m;
    m.k.failures = {{std::string("file ") + kShadersFile, EIO}};
    std::shared_ptr<ProgramMounts> p = m.mount(kGame);
    ASSERT_TRUE(p != nullptr);
    EXPECT_EQ(2u, p->all.size());
    ASSERT_EQ(1u, m.logs.size());
    EXPECT_NE(std::string::npos, m.logs[0].find("retroarch-shaders is left out"));
}

TEST(ProgramMounts, ANameThatIsTakenAndTheKernelsModule) {
    Mounting m;
    m.k.verity = false;
    m.k.failures = {{"create thimsy-prog-1", EBUSY}, {"create thimsy-prog-2", EBUSY}};   // a dead session's games
    std::shared_ptr<ProgramMounts> p = m.mount({"/usr/bin/PPSSPPSDL"});
    ASSERT_TRUE(p != nullptr);
    EXPECT_EQ("thimsy-prog-3", p->all[0].device);
    EXPECT_EQ(1, m.k.count("modprobe dm_verity"));
    EXPECT_EQ(5u, m.next);   // the shaders have 4
    m.mount({"/usr/bin/PPSSPPSDL"});
    EXPECT_EQ(1, m.k.count("modprobe dm_verity"));
}

TEST(ProgramMounts, BeforeDeviceMapperIsLoaded) {
    Mounting m;
    m.k.verity = false;
    m.k.failures = {{"create thimsy-prog-1", -ENXIO}};
    std::shared_ptr<ProgramMounts> p = m.mount({"/usr/bin/PPSSPPSDL"});
    ASSERT_TRUE(p != nullptr);
    EXPECT_EQ("thimsy-prog-1", p->all[0].device);
    EXPECT_EQ(1, m.k.count("modprobe dm_verity"));
    Mounting none;   // a kernel without it
    none.k.failures = {{"create", ENXIO}, {"modprobe", ENOENT}};
    EXPECT_TRUE(none.mount({"/usr/bin/PPSSPPSDL"}) == nullptr);
    EXPECT_EQ("failed", none.failure.why);
    EXPECT_EQ(1, none.k.count("create"));
    EXPECT_TRUE(none.k.nothingLeft());
}

TEST(ProgramMounts, InTheChild) {
    Mounting m;
    std::shared_ptr<ProgramMounts> p = m.mount(kGame);
    m.k.calls.clear();
    std::string err;
    ASSERT_TRUE(applyPrograms(*p, &err));
    EXPECT_EQ((std::vector<std::string>{
                  "tmpfs /opt size=64k,mode=0755", "mkdir /opt/retroarch", "attach /opt/retroarch",
                  "mkdir /opt/core-fceumm", "attach /opt/core-fceumm", "mkdir /opt/retroarch-shaders",
                  "attach /opt/retroarch-shaders", "ro /opt",
                  "overlay /opt/retroarch/usr:/opt/core-fceumm/usr:/opt/retroarch-shaders/usr:/usr /usr"}),
              m.k.calls);
    for (const char* call : {"tmpfs", "mkdir", "attach", "ro", "overlay"}) {
        m.k.failures = {{call, EPERM}};
        err.clear();
        EXPECT_FALSE(applyPrograms(*p, &err)) << call;
        EXPECT_NE("", err);
    }
    // Nothing to mount: nothing is done.
    m.k.calls.clear();
    EXPECT_TRUE(applyPrograms(ProgramMounts(std::make_shared<FakeProgramSys>(m.k), "/x"), &err));
    EXPECT_TRUE(m.k.calls.empty());
}

TEST(ProgramMounts, AllCoresFitTheKernelsPage) {
    // An overlay's options are one page. 60 programs, twice what there is.
    Kernel k;
    ProgramMounts m(std::make_shared<FakeProgramSys>(k), "/x");
    for (int i = 0; i < 60; ++i) {
        ProgramMounts::One o;
        o.id = "core-a_long_name_of_a_core_" + std::to_string(100 + i);
        m.all.push_back(o);
    }
    std::string err;
    ASSERT_TRUE(applyPrograms(m, &err));
    EXPECT_LT(k.calls.back().size(), 4096u);
}
