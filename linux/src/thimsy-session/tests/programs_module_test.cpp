// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Programs module (modules/Programs.h; linux/docs/programs.md 4) on a fake root, with the kernel's side as
// a fake: when it looks and what it writes for Nano, what a launch is told and gets, damage found while a
// program runs, Safely Remove, the shaders, the folder tree and the requests.
#include "modules/Programs.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "gtest/gtest.h"
#include "program_fakes.h"
#include "session_sys_fake.h"

using namespace programs_test;
using namespace sessionsys_test;
using namespace thimsy::session::programs;

namespace {

constexpr const char* kDrive = "/storage/1234-ABCD";
const std::vector<std::string> kPpsspp = {"/usr/bin/PPSSPPSDL", "a.iso"};

struct Case {
    Kernel k;
    Rig r;

    explicit Case(bool listed = true) {
        if (listed) r.svc.write(kListFile, listText());
        r.svc.write(kReadmeFile, "What this is\n");
    }
    std::string drive() const { return r.svc.root() + kDrive; }
    void volumes(const std::string& state = "mounted", const char* more = "") {
        r.svc.write("/run/thimsy/volumes.json",
                    "{\"version\":1,\"volumes\":[{\"id\":\"1234-ABCD\",\"state\":\"" + state + "\",\"path\":\"" +
                        (state == "mounted" ? kDrive : "") + "\",\"boot_disk\":true,\"read_only\":false" + more + "}]}");
    }
    // The menu shows, with the drive as it is.
    void start(bool menu = true) {
        r.start(makeProgramsModuleWith(std::unique_ptr<ProgramSys>(new FakeProgramSys(k))));
        ASSERT_TRUE(r.running("Programs"));
        if (menu) r.setKey("sys.thimsy.nano.menu_shown", "1");
    }
    void ready() {
        fillDrive(drive());
        volumes();
        r.svc.store().set("sys.thimsy.boot.deferred_done", "1");
        start();
    }
    void drivesChanged() {
        r.setKey("sys.thimsy.volumes.serial", std::to_string(++serial_));
    }
    json::Value look() const {
        json::Value v;
        json::parse(r.svc.read(kLookFile), &v);
        return v;
    }
    std::string state() const { return look()["state"].asString(); }
    std::string rev() { return r.svc.store().get(kKeyRev); }
    std::shared_ptr<ProgramMounts> launch(const std::vector<std::string>& argv, std::string* why) {
        std::shared_ptr<ProgramMounts> m;
        *why = r.host->mountPrograms(argv, &m);
        return m;
    }

 private:
    int serial_ = 0;
};

}  // namespace

TEST(ProgramsModule, WithoutTheListNothingHappens) {
    Case c(false);
    c.volumes();
    fillDrive(c.drive());
    c.start();
    EXPECT_FALSE(c.r.svc.exists(kLookFile));
    EXPECT_EQ("", c.r.host->programTrouble(kPpsspp));
    std::string why;
    EXPECT_TRUE(c.launch(kPpsspp, &why) == nullptr);
    EXPECT_EQ("", why);
    EXPECT_TRUE(c.k.calls.empty());
    EXPECT_FALSE(c.r.svc.exists(std::string(kDrive) + "/Linux/README.txt"));
    EXPECT_EQ("ok", c.r.ask("1:programs:look"));
    EXPECT_NE("ok", c.r.ask("2:programs:get:*"));
}

TEST(ProgramsModule, NothingBeforeTheMenuShows) {
    Case c;
    c.volumes();
    fillDrive(c.drive());
    c.start(false);
    c.drivesChanged();
    EXPECT_FALSE(c.r.svc.exists(kLookFile));
    EXPECT_EQ(0, c.k.count("file"));
    c.r.setKey("sys.thimsy.nano.menu_shown", "1");
    EXPECT_EQ("ready", c.state());
    EXPECT_EQ(kDrive, c.look()["drive"].asString());
    EXPECT_EQ("ok", c.look()["programs"]["ppsspp"].asString());
    EXPECT_EQ("1", c.rev());
}

TEST(ProgramsModule, ASessionThatStartsAgainLooksAtOnce) {
    Case c;
    fillDrive(c.drive());
    c.volumes();
    c.r.svc.store().set("sys.thimsy.nano.menu_shown", "1");
    c.start(false);
    EXPECT_EQ("ready", c.state());
}

TEST(ProgramsModule, ALaunchBeforeTheFirstLook) {
    // Quick Resume starts a game before the menu.
    Case c;
    fillDrive(c.drive());
    c.volumes();
    c.start(false);
    std::string why;
    EXPECT_TRUE(c.launch(kPpsspp, &why) != nullptr);
    EXPECT_EQ("", why);
}

TEST(ProgramsModule, EachStateOfTheDrive) {
    Case c;
    c.start();
    EXPECT_EQ("preparing", c.state());   // the drives are not known yet
    EXPECT_EQ("program:preparing:ppsspp", c.r.host->programTrouble(kPpsspp));
    c.r.setKey("sys.thimsy.boot.deferred_done", "1");
    EXPECT_EQ("nodrive", c.state());
    EXPECT_EQ("program:nodrive:ppsspp", c.r.host->programTrouble(kPpsspp));
    c.volumes("checking");
    c.drivesChanged();
    EXPECT_EQ("preparing", c.state());
    c.volumes();
    makeDirs(c.drive());
    c.drivesChanged();
    EXPECT_EQ("none", c.state());   // an old library
    EXPECT_EQ("program:missing:ppsspp", c.r.host->programTrouble(kPpsspp));
    const std::string rev = c.rev();
    c.drivesChanged();
    EXPECT_EQ(rev, c.rev());   // nothing new: Nano is not told
    fillDrive(c.drive());
    c.r.ask("1:programs:look");
    EXPECT_EQ("ready", c.state());
    EXPECT_NE(rev, c.rev());
    // A command of the system's never needs the drive.
    c.volumes("ejected");
    c.drivesChanged();
    EXPECT_EQ("", c.r.host->programTrouble({"/usr/bin/foot"}));
}

TEST(ProgramsModule, TheFirstStartAtWorkForLong) {
    // The session has stopped waiting for the services; the copy still runs.
    Case c;
    makeDirs(c.r.svc.root() + kFirstBootLock);
    c.r.svc.store().set("sys.thimsy.boot.deferred_done", "1");
    c.start();
    EXPECT_EQ("preparing", c.state());
    EXPECT_NE("", c.r.host->dozeReason());
    rmdir((c.r.svc.root() + kFirstBootLock).c_str());
    c.r.advance(kFirstBootPollMs + 1);
    EXPECT_EQ("nodrive", c.state());
    EXPECT_EQ("", c.r.host->dozeReason());
}

TEST(ProgramsModule, AListThatCannotBeUsed) {
    Case c;
    c.r.svc.write(kListFile, "{\"format\":9}");
    fillDrive(c.drive());
    c.volumes();
    c.start();
    EXPECT_TRUE(c.r.svc.logged("kmsg Programs: ") || c.r.svc.logged("cannot be used"));
    EXPECT_TRUE(c.r.running("Programs"));   // the session and the menu go on
}

TEST(ProgramsModule, ALaunchGetsItsPrograms) {
    Case c;
    c.ready();
    std::string why;
    std::shared_ptr<ProgramMounts> m = c.launch(kPpsspp, &why);
    ASSERT_TRUE(m != nullptr);
    EXPECT_TRUE(m->has("ppsspp"));
    EXPECT_TRUE(m->has(kShaders));
    EXPECT_FALSE(m->has("retroarch"));
    // The system's own commands get none.
    EXPECT_TRUE(c.launch({"/usr/bin/foot"}, &why) == nullptr);
    EXPECT_EQ("", why);
    EXPECT_EQ("", c.r.host->programsDone(m));
}

TEST(ProgramsModule, AFileThatWentOrCameSinceTheLook) {
    Case c;
    c.ready();
    unlink((c.drive() + "/" + kPpssppFile).c_str());
    std::string why;
    EXPECT_TRUE(c.launch(kPpsspp, &why) == nullptr);
    EXPECT_EQ("program:missing:ppsspp", why);
    EXPECT_EQ("missing", c.look()["programs"]["ppsspp"].asString());   // Nano hears it too
    writeAt(c.drive() + "/" + kPpssppFile, std::string(12288, 'x'));
    EXPECT_EQ("", c.r.host->programTrouble(kPpsspp));
}

TEST(ProgramsModule, DamageFoundWhileItRan) {
    Case c;
    c.ready();
    std::string why;
    std::shared_ptr<ProgramMounts> m = c.launch(kPpsspp, &why);
    ASSERT_TRUE(m != nullptr);
    c.k.bad.insert(m->all[0].device);
    EXPECT_EQ("program:damaged:ppsspp", c.r.host->programsDone(m));
    m.reset();
    EXPECT_EQ("damaged", c.look()["programs"]["ppsspp"].asString());
    EXPECT_TRUE(c.launch(kPpsspp, &why) == nullptr);
    EXPECT_EQ("program:damaged:ppsspp", why);
    // Copied back, it runs again.
    writeAt(c.drive() + "/" + kPpssppFile, std::string(12288, 'y'));
    const struct timespec times[2] = {{1000, 0}, {2000, 0}};
    utimensat(AT_FDCWD, (c.drive() + "/" + kPpssppFile).c_str(), times, 0);
    EXPECT_TRUE(c.launch(kPpsspp, &why) != nullptr);
}

TEST(ProgramsModule, AKernelFailure) {
    Case c;
    c.ready();
    c.k.failures = {{"create", ENOMEM}};
    std::string why;
    EXPECT_TRUE(c.launch(kPpsspp, &why) == nullptr);
    EXPECT_EQ("program:failed:ppsspp", why);
    EXPECT_EQ("ok", c.look()["programs"]["ppsspp"].asString());   // the file is as it was
}

TEST(ProgramsModule, SafelyRemove) {
    Case c;
    c.ready();
    std::string why;
    std::shared_ptr<ProgramMounts> m = c.launch(kPpsspp, &why);
    ASSERT_TRUE(m != nullptr);
    EXPECT_EQ("", c.r.host->releaseDrive("AAAA-BBBB"));   // another drive
    EXPECT_EQ(kInUse, c.r.host->releaseDrive("1234-ABCD"));
    EXPECT_EQ(1, c.k.count("unbind"));   // the start's; the shaders stay
    m.reset();
    EXPECT_EQ("", c.r.host->releaseDrive("1234-ABCD"));
    EXPECT_EQ(2, c.k.count("unbind"));
    EXPECT_TRUE(c.k.nothingLeft());
    // It stays after all (something else had a file open): the shaders come back.
    const int binds = c.k.count("bind");
    c.r.advance(kLookAgainMs + 1);
    EXPECT_EQ(binds + 1, c.k.count("bind"));
}

// The kernel frees a program's loop device a moment after its last user, and gives the number to the next one.
TEST(ProgramsModule, SafelyRemoveWaitsForAProgramsOwnLoopDevice) {
    for (const bool own : {true, false}) {
        Case c;
        c.ready();
        std::string why;
        std::shared_ptr<ProgramMounts> m = c.launch(kPpsspp, &why);
        ASSERT_TRUE(m != nullptr);
        const std::string node = m->all[0].loop;
        m.reset();
        c.k.loopFiles[node] = own ? std::string(kDrive) + "/" + kPpssppFile : "/storage/.config/thimsy/swapfile";
        EXPECT_EQ("", c.r.host->releaseDrive("1234-ABCD"));
        const int asked = c.k.count("loop has " + node);
        EXPECT_EQ(own, asked > 1);
    }
}

TEST(ProgramsModule, TheShadersForNano) {
    Case c;
    c.ready();
    EXPECT_EQ(1, c.k.count("bind /usr/share/retroarch/shaders"));
    c.drivesChanged();
    EXPECT_EQ(1, c.k.count("bind"));   // once
    c.volumes("ejected");
    c.drivesChanged();
    EXPECT_TRUE(c.k.nothingLeft());
    EXPECT_EQ(2, c.k.count("unbind"));
    c.volumes();
    c.drivesChanged();
    EXPECT_EQ(2, c.k.count("bind"));
    c.r.host->stop();
    EXPECT_TRUE(c.k.nothingLeft());
}

TEST(ProgramsModule, ShadersThatDoNotMount) {
    Case c;
    c.k.failures = {{"bind", EPERM}};
    c.ready();
    EXPECT_TRUE(c.k.nothingLeft());
    EXPECT_EQ("ready", c.state());
}

TEST(ProgramsModule, TheFolderTree) {
    Case c;
    c.volumes();
    makeDirs(c.drive());
    c.start();
    EXPECT_TRUE(c.r.svc.exists(std::string(kDrive) + "/Linux/README.txt"));
    EXPECT_TRUE(c.r.svc.exists(std::string(kDrive) + "/Linux/home/player"));
    // The user deleted it: not made again before the drive comes the next time.
    removeTree(c.drive() + "/Linux");
    c.drivesChanged();
    EXPECT_FALSE(c.r.svc.exists(std::string(kDrive) + "/Linux"));
    c.volumes("ejected");
    c.drivesChanged();
    c.volumes();
    c.drivesChanged();
    EXPECT_TRUE(c.r.svc.exists(std::string(kDrive) + "/Linux/README.txt"));
}

TEST(ProgramsModule, NoFoldersOnADriveThatIsReadOnly) {
    Case c;
    makeDirs(c.drive());
    c.r.svc.write("/run/thimsy/volumes.json",
                  std::string("{\"volumes\":[{\"id\":\"1234-ABCD\",\"state\":\"mounted\",\"path\":\"") + kDrive +
                      "\",\"boot_disk\":true,\"read_only\":true}]}");
    c.start();
    EXPECT_FALSE(c.r.svc.exists(std::string(kDrive) + "/Linux"));
    EXPECT_EQ("none", c.state());
}

TEST(ProgramsModule, RemovesAGroup) {
    Case c;
    c.ready();
    EXPECT_NE("ok", c.r.ask("1:programs:remove:nothing"));
    std::string why;
    std::shared_ptr<ProgramMounts> m = c.launch(kPpsspp, &why);
    EXPECT_EQ("error:busy", c.r.ask("2:programs:remove:ppsspp"));
    EXPECT_TRUE(c.r.svc.exists(std::string(kDrive) + "/" + kPpssppFile));
    m.reset();
    EXPECT_EQ("ok", c.r.ask("3:programs:remove:ppsspp"));
    EXPECT_EQ("missing", c.look()["programs"]["ppsspp"].asString());
    // The shaders' group: they are Nano's while they are there.
    EXPECT_EQ("ok", c.r.ask("4:programs:remove:retroarch"));
    EXPECT_FALSE(c.r.svc.exists(std::string(kDrive) + "/" + kShadersFile));
    EXPECT_TRUE(c.k.nothingLeft());
    EXPECT_EQ("ok", c.look()["programs"]["core-fceumm"].asString());
}

TEST(ProgramsModule, NothingIsRemovedWhileAnUpdateIsWritten) {
    Case c;
    c.ready();
    c.r.svc.store().set("sys.thimsy.update.state", "writing");
    EXPECT_EQ("error:busy", c.r.ask("1:programs:remove:ppsspp"));
    EXPECT_EQ("error:busy", c.r.ask("2:programs:get:*"));
    EXPECT_EQ("failed:busy", c.r.svc.store().get(kKeyState));
    EXPECT_TRUE(c.r.svc.spawned.empty());
}

TEST(ProgramsModule, GetsOneBack) {
    Case c;
    c.ready();
    unlink((c.drive() + "/" + kPpssppFile).c_str());
    const std::string file = std::string(kDrive) + "/thimsy-rk3566-1.update.tar";
    c.r.svc.write(file, "an update");
    c.r.svc.write(kSourceFile, file + "\n");
    EXPECT_EQ("ok", c.r.ask("1:programs:get:ppsspp"));
    ASSERT_EQ(1u, c.r.svc.spawned.size());
    EXPECT_EQ("programs " + c.r.svc.root() + file + " ppsspp", c.r.svc.spawnedArgs()[0]);
    EXPECT_EQ("copying:0", c.r.svc.store().get(kKeyState));
    EXPECT_NE("", c.r.host->dozeReason());
    EXPECT_EQ("error:busy", c.r.ask("2:programs:get:*"));
    EXPECT_EQ("error:busy", c.r.ask("3:programs:remove:ppsspp"));
    fillDrive(c.drive());
    c.r.svc.store().set(kKeyState, "done");
    EXPECT_TRUE(c.r.svc.finish(0, 0));
    EXPECT_EQ("done", c.r.svc.store().get(kKeyState));
    EXPECT_EQ("ok", c.look()["programs"]["ppsspp"].asString());
    EXPECT_EQ("", c.r.host->dozeReason());
}

TEST(ProgramsModule, GettingThatFails) {
    Case c;
    c.ready();
    EXPECT_NE("ok", c.r.ask("1:programs:get:ppsspp"));   // no file is named
    EXPECT_EQ("failed:nofile", c.r.svc.store().get(kKeyState));
    c.r.svc.write(kSourceFile, "/etc/passwd\n");
    EXPECT_NE("ok", c.r.ask("2:programs:get:ppsspp"));
    EXPECT_TRUE(c.r.svc.spawned.empty());
    const std::string file = std::string(kDrive) + "/a.update.tar";
    c.r.svc.write(file, "x");
    c.r.svc.write(kSourceFile, file + "\n");
    c.r.svc.failSpawn = true;
    EXPECT_NE("ok", c.r.ask("3:programs:get:ppsspp"));
    EXPECT_EQ("failed:io", c.r.svc.store().get(kKeyState));
    c.r.svc.failSpawn = false;
    // It died without a word, and it said why.
    EXPECT_EQ("ok", c.r.ask("4:programs:get:ppsspp"));
    c.r.svc.finish(0, 1);
    EXPECT_EQ("failed:io", c.r.svc.store().get(kKeyState));
    EXPECT_EQ("ok", c.r.ask("5:programs:get:ppsspp"));
    c.r.svc.store().set(kKeyState, "failed:space");
    c.r.svc.finish(1, 1);
    EXPECT_EQ("failed:space", c.r.svc.store().get(kKeyState));
}
