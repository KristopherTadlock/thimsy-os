// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Update module (src/modules/Update.h) through a real ModuleHost with a fake Services over a
// temporary root: the update verb (with a path, and without one from sys.gammaos.ota.package), the
// paths it refuses, one apply at a time, the doze while it writes, a child that dies without its
// state, and the boot step once the menu shows (settle, or on a trial boot the commit after the late
// drivers, rcD and ten more seconds, or at a switch-off after them; once per session). thimsy-update's own work on images and a GPT is linux/src/thimsy-update's
// tests/updater_test.cpp; here the children are recorded, not run.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "core/Requests.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/Update.h"
#include "thimsy/boot_marks.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

void writeFile(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++) {
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
    FILE* f = fopen(path.c_str(), "we");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-update-module-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

int exited(int code) { return (code & 0xff) << 8; }   // a waitpid status: exit(code)

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools" + nameOrPath; }
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        const pid_t pid = nextPid++;
        spawned.push_back(spec);
        exits[pid] = onExit;
        return pid;
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string&) override {}
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override { ++dozeChanges; }
    Env gameEnvironment(const GameInfo&) override { return Env(); }

    // The child pid ends with an exit code, as the session's reaper would report it.
    void finish(pid_t pid, int code) {
        auto it = exits.find(pid);
        ASSERT_TRUE(it != exits.end());
        ExitFn fn = it->second;
        exits.erase(it);
        if (fn) fn(pid, exited(code));
    }

    std::string root() const { return root_; }

    Ms clock = 1000;
    pid_t nextPid = 700;
    std::vector<SpawnSpec> spawned;
    std::map<pid_t, ExitFn> exits;
    std::vector<std::string> logs;
    std::vector<std::string> requests;
    int dozeChanges = 0;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

class UpdateModuleTest : public testing::Test {
 protected:
    void SetUp() override {
        writeFile(services.root() + "/proc/cmdline", "console=ttyS2 root=PARTUUID=abc\n");
        writeFile(services.root() + "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar", "tar");
        services.store().set(update::kMenuShownKey, "0");
    }
    void TearDown() override {
        if (host) host->stop();
    }

    void startHost() {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeUpdateModule());
        host.reset(new ModuleHost(std::move(mods)));
        host->start(services);
    }

    std::string request(const std::string& body) {
        Request r;
        std::string err;
        EXPECT_TRUE(parseRequest(body, &r, &err, &host->verbs())) << body << ": " << err;
        return host->request(r);
    }

    void menuShown() {
        services.store().set(update::kMenuShownKey, "1");
        host->keyChanged(update::kMenuShownKey);
    }

    void nanoCrashed(int count) {
        services.store().set(update::kNanoCrashesKey, std::to_string(count));
        host->keyChanged(update::kNanoCrashesKey);
    }

    // Moves the clock on in the session's own steps and runs the timers that came due.
    void advance(Ms ms) {
        for (Ms left = ms; left > 0; left -= 500) {
            services.clock += left < 500 ? left : 500;
            host->tick();
        }
    }
    void mark(const char* name) {
        writeFile(services.root() + bootmarks::kDir + "/" + name, "3.00\n");
    }
    // A trial boot with its menu on the panel.
    void trialAtTheMenu() {
        writeFile(services.root() + "/proc/cmdline", "console=ttyS2 root=PARTUUID=abc thimsy.slot=next\n");
        startHost();
        menuShown();
        host->tick();
    }
    void drivesChange() {
        services.store().set(update::kVolumesKey, std::to_string(++serial_));
        host->keyChanged(update::kVolumesKey);
    }
    std::vector<std::string> steps() const {
        std::vector<std::string> out;
        for (const SpawnSpec& s : services.spawned) out.push_back(s.argv[1]);
        return out;
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
    int serial_ = 0;
    const std::string file = "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar";
};

}  // namespace

TEST(UpdatePaths, OnlyUpdateFilesUnderStorage) {
    EXPECT_TRUE(update::acceptablePath("/storage/THIMSY/thimsy-linux-1-x.update.tar"));
    EXPECT_TRUE(update::acceptablePath("/storage/emulated/0/Download/a.update.tar"));
    EXPECT_FALSE(update::acceptablePath("/storage/THIMSY/a.zip"));
    EXPECT_FALSE(update::acceptablePath("/tmp/a.update.tar"));
    EXPECT_FALSE(update::acceptablePath("/storage/../dev/a.update.tar"));
    EXPECT_FALSE(update::acceptablePath("/storage/THIMSY//a.update.tar"));
    EXPECT_FALSE(update::acceptablePath("storage/a.update.tar"));
    EXPECT_FALSE(update::acceptablePath("/storage/.update.tar"));
    EXPECT_TRUE(update::trialBoot("console=ttyS2 thimsy.slot=next quiet"));
    EXPECT_FALSE(update::trialBoot("thimsy.slot=nextish"));
}

TEST_F(UpdateModuleTest, TheVerbRunsOneApplyAndDozesWhileItWrites) {
    startHost();
    EXPECT_EQ("ok", request("5:update:" + file));
    ASSERT_EQ(1u, services.spawned.size());
    const std::vector<std::string> argv = services.spawned[0].argv;
    ASSERT_EQ(3u, argv.size());
    EXPECT_EQ("/tools/usr/libexec/thimsy/thimsy-update", argv[0]);
    EXPECT_EQ("apply", argv[1]);
    EXPECT_EQ(services.root() + file, argv[2]);
    EXPECT_EQ(services.root() + update::kLog, services.spawned[0].logFile);
    EXPECT_EQ("checking", services.store().get(update::kStateKey));
    EXPECT_EQ("0", services.store().get(update::kProgressKey));
    EXPECT_EQ("Update: a system update is being written", host->dozeReason());
    // A second request while it runs is refused and leaves the running apply's state alone,
    // even with a path that would be refused on its own.
    services.store().set(update::kStateKey, "writing");
    EXPECT_EQ(0u, request("6:update:" + file).find("error:"));
    EXPECT_EQ(0u, request("16:update:/etc/passwd").find("error:"));
    EXPECT_EQ(1u, services.spawned.size());
    EXPECT_EQ("writing", services.store().get(update::kStateKey));
    // thimsy-update writes "ready" itself and exits 0.
    services.store().set(update::kStateKey, "ready");
    services.finish(700, 0);
    EXPECT_EQ("ready", services.store().get(update::kStateKey));
    EXPECT_GE(services.dozeChanges, 2);
}

// Power was pressed while the update was prepared: the doze must not end in a suspend in the moment before
// Nano asks for the restart. A Nano that never asks does not keep the device up for good.
TEST_F(UpdateModuleTest, AWrittenUpdateHoldsTheDozeUntilTheRestart) {
    startHost();
    EXPECT_EQ("ok", request("5:update:" + file));
    services.store().set(update::kStateKey, "ready");
    services.finish(700, 0);
    EXPECT_EQ("Update: a system update waits for the restart", host->dozeReason());
    advance(update::kRestartWaitMs - 1000);
    EXPECT_EQ("Update: a system update waits for the restart", host->dozeReason());
    const int before = services.dozeChanges;
    advance(1000);
    EXPECT_EQ("", host->dozeReason());
    EXPECT_EQ(before + 1, services.dozeChanges);
}

TEST_F(UpdateModuleTest, AFailedUpdateHoldsNoDoze) {
    startHost();
    EXPECT_EQ("ok", request("5:update:" + file));
    services.store().set(update::kStateKey, "failed:io");
    services.finish(700, 1);
    EXPECT_EQ("", host->dozeReason());
}

TEST_F(UpdateModuleTest, TheBareVerbTakesNanosPackageKey) {
    startHost();
    services.store().set(update::kPackageKey, file);
    EXPECT_EQ("ok", request("7:update"));
    ASSERT_EQ(1u, services.spawned.size());
    EXPECT_EQ(services.root() + file, services.spawned[0].argv[2]);
}

TEST_F(UpdateModuleTest, WithNoKeyTheBareVerbReadsNanosPreparedSource) {
    startHost();
    writeFile(services.root() + update::kPreparedSource, file + "\n");
    EXPECT_EQ("ok", request("15:update"));
    ASSERT_EQ(1u, services.spawned.size());
    EXPECT_EQ(services.root() + file, services.spawned[0].argv[2]);
}

// Nano's user owns /run/thimsy/update and the session reads the name as root: a link there is not
// followed (its target's first line never reaches the answer, which every user can read), and a
// FIFO is not waited on.
TEST_F(UpdateModuleTest, ThePreparedSourceIsReadOnlyAsARegularFileAndNeverEchoed) {
    startHost();
    const std::string source = services.root() + update::kPreparedSource;
    writeFile(services.root() + "/root-only", "the-secret-first-line-of-a-file-only-root-reads\n");
    writeFile(source, "x");   // makes the folder
    ASSERT_EQ(0, unlink(source.c_str()));
    ASSERT_EQ(0, symlink((services.root() + "/root-only").c_str(), source.c_str()));
    services.store().set(update::kStateKey, "queued");
    std::string answer = request("20:update");
    EXPECT_EQ("error:not an update file under /storage", answer);
    EXPECT_EQ("failed:nofile", services.store().get(update::kStateKey));

    // A link to a real update file is refused too: the name itself must be the file.
    ASSERT_EQ(0, unlink(source.c_str()));
    writeFile(services.root() + "/elsewhere", file + "\n");
    ASSERT_EQ(0, symlink((services.root() + "/elsewhere").c_str(), source.c_str()));
    EXPECT_EQ("error:not an update file under /storage", request("21:update"));

    // A FIFO nobody writes: a plain open would never return; the alarm ends the test if it waits.
    ASSERT_EQ(0, unlink(source.c_str()));
    ASSERT_EQ(0, mkfifo(source.c_str(), 0644));
    alarm(20);
    EXPECT_EQ("error:not an update file under /storage", request("22:update"));
    alarm(0);

    // What the file says is not in the answer, whatever it is; the asker's own path still is.
    ASSERT_EQ(0, unlink(source.c_str()));
    writeFile(source, "/etc/shadow-or-anything\n");
    answer = request("23:update");
    EXPECT_EQ("error:not an update file under /storage", answer);
    writeFile(source, "/storage/THIMSY/missing.update.tar\n");
    EXPECT_EQ("error:no file", request("24:update"));
    EXPECT_EQ("error:not an update file under /storage: /etc/passwd", request("25:update:/etc/passwd"));
    EXPECT_TRUE(services.spawned.empty());
    bool logged = false;
    for (const std::string& l : services.logs) logged = logged || l.find("no prepared source") != std::string::npos;
    EXPECT_TRUE(logged);
}

TEST_F(UpdateModuleTest, RefusedPathsStartNothingAndSayNofile) {
    startHost();
    // Each refusal writes failed:nofile, so Nano shows it at once instead of its queued timeout.
    services.store().set(update::kStateKey, "queued");
    EXPECT_EQ(0u, request("8:update:/storage/THIMSY/missing.update.tar").find("error:no file"));
    EXPECT_EQ("failed:nofile", services.store().get(update::kStateKey));
    services.store().set(update::kStateKey, "queued");
    EXPECT_EQ(0u, request("9:update:/etc/passwd").find("error:not an update file"));
    EXPECT_EQ("failed:nofile", services.store().get(update::kStateKey));
    services.store().set(update::kStateKey, "queued");
    EXPECT_EQ(0u, request("10:update").find("error:"));   // no package key
    EXPECT_EQ("failed:nofile", services.store().get(update::kStateKey));
    EXPECT_TRUE(services.spawned.empty());
}

TEST_F(UpdateModuleTest, AChildThatDiesWithoutItsStateLeavesFailed) {
    startHost();
    ASSERT_EQ("ok", request("11:update:" + file));
    services.store().set(update::kStateKey, "writing");
    services.finish(700, 139);
    EXPECT_EQ("failed:crashed", services.store().get(update::kStateKey));
    // A refusal thimsy-update wrote itself is kept.
    ASSERT_EQ("ok", request("12:update:" + file));
    services.store().set(update::kStateKey, "failed:device");
    services.finish(701, 1);
    EXPECT_EQ("failed:device", services.store().get(update::kStateKey));
}

// The games drive is mounted at about the menu's first frame: a settle that comes too early for it runs again.
TEST_F(UpdateModuleTest, FilesLeftAreClearedOnceTheGamesDriveIsThere) {
    startHost();
    drivesChange();
    EXPECT_TRUE(services.spawned.empty());   // the menu first
    menuShown();
    services.finish(700, update::kFilesLeft);
    EXPECT_EQ(1u, services.spawned.size());
    drivesChange();   // another drive
    ASSERT_EQ(2u, services.spawned.size());
    drivesChange();   // the games drive, while that one looks
    EXPECT_EQ(2u, services.spawned.size());
    services.finish(701, update::kFilesLeft);
    ASSERT_EQ(3u, services.spawned.size());
    services.finish(702, 0);
    drivesChange();
    EXPECT_EQ((std::vector<std::string>{"settle", "settle", "settle"}), steps());
}

TEST_F(UpdateModuleTest, AStartWithNoUpdateBehindItSettlesOnceWhateverTheDrivesDo) {
    startHost();
    menuShown();
    drivesChange();
    services.finish(700, 0);
    drivesChange();
    drivesChange();
    EXPECT_EQ((std::vector<std::string>{"settle"}), steps());
}

// An apply clears what an earlier update left by itself, and its own files must stay.
TEST_F(UpdateModuleTest, FilesLeftWaitWhileAnUpdateIsWritten) {
    startHost();
    menuShown();
    services.finish(700, update::kFilesLeft);
    ASSERT_EQ("ok", request("31:update:" + file));
    drivesChange();
    EXPECT_EQ((std::vector<std::string>{"settle", "apply"}), steps());
}

TEST_F(UpdateModuleTest, TheMenuShownSettlesOnAPlainBootOncePerSession) {
    startHost();
    EXPECT_TRUE(services.spawned.empty());
    menuShown();
    ASSERT_EQ(1u, services.spawned.size());
    EXPECT_EQ("settle", services.spawned[0].argv[1]);
    // The key raised once more changes nothing.
    services.store().set(update::kMenuShownKey, "0");
    host->keyChanged(update::kMenuShownKey);
    menuShown();
    EXPECT_EQ(1u, services.spawned.size());
    // While it settles, an apply is refused as busy.
    services.store().set(update::kStateKey, "queued");
    EXPECT_EQ(0u, request("13:update:" + file).find("error:"));
    EXPECT_EQ("failed:busy", services.store().get(update::kStateKey));
    services.finish(700, 0);
    EXPECT_EQ(std::vector<std::string>{"programs:look"}, services.requests);   // another version's may have gone
    EXPECT_EQ("ok", request("14:update:" + file));
}

using Steps = std::vector<std::string>;

// BOOT-1S 1.8: drivers and services start after the menu, so the menu alone keeps nothing.
TEST_F(UpdateModuleTest, ATrialIsKeptTenSecondsAfterTheLateDriversAndServices) {
    mark("late-modules");
    trialAtTheMenu();
    advance(20000);
    EXPECT_EQ(Steps(), steps());
    mark(bootmarks::kDeferredDone);   // the services: a driver still loads
    advance(20000);
    EXPECT_EQ(Steps(), steps());
    mark("late-modules-done");
    advance(update::kMarksPollMs);    // seen at the next look at the latest
    advance(update::kQuietMs - 1000);
    EXPECT_EQ(Steps(), steps());
    advance(1000);
    EXPECT_EQ(Steps{"commit"}, steps());
    advance(60000);
    EXPECT_EQ(Steps{"commit"}, steps());   // once
}

TEST_F(UpdateModuleTest, WithNoLateDriversTheServicesAreEnough) {
    trialAtTheMenu();
    mark(bootmarks::kDeferredDone);
    advance(update::kMarksPollMs + update::kQuietMs);
    EXPECT_EQ(Steps{"commit"}, steps());
}

// The session's key is also set when rcD could not start or did not end: it keeps no trial.
TEST_F(UpdateModuleTest, ServicesThatNeverFinishKeepNoTrial) {
    trialAtTheMenu();
    services.store().set(bootmarks::kDeferredDoneKey, "1");
    host->keyChanged(bootmarks::kDeferredDoneKey);
    advance(400000);
    EXPECT_EQ(Steps(), steps());
    size_t said = 0;
    for (const std::string& l : services.logs) said += l.find("it is not kept") != std::string::npos;
    EXPECT_EQ(1u, said);
    EXPECT_EQ(0, host->beforeShutdown());
    EXPECT_EQ(Steps(), steps());
}

// A user who switches off soon after the start: nothing before the services have finished, the commit
// (which the shutdown waits for) after them.
TEST_F(UpdateModuleTest, ASwitchOffKeepsATrialOnlyAfterTheServices) {
    trialAtTheMenu();
    EXPECT_EQ(0, host->beforeShutdown());
    EXPECT_FALSE(host->holdsShutdown());
    EXPECT_EQ(Steps(), steps());
    mark(bootmarks::kDeferredDone);
    EXPECT_EQ(update::kCommitWaitMs, host->beforeShutdown());
    EXPECT_EQ(Steps{"commit"}, steps());
    EXPECT_TRUE(host->holdsShutdown());
    services.finish(700, 0);
    EXPECT_FALSE(host->holdsShutdown());
    advance(60000);
    EXPECT_EQ(Steps{"commit"}, steps());
}

TEST_F(UpdateModuleTest, ASwitchOffDuringTheTenSecondsCommitsOnce) {
    mark(bootmarks::kDeferredDone);
    trialAtTheMenu();
    advance(3000);
    EXPECT_EQ(Steps(), steps());
    EXPECT_EQ(update::kCommitWaitMs, host->beforeShutdown());
    advance(update::kQuietMs);
    EXPECT_EQ(Steps{"commit"}, steps());
}

// The commit comes while the system is in use: a sleep asked for just then waits for it as a doze.
TEST_F(UpdateModuleTest, ASleepWaitsForTheCommit) {
    mark(bootmarks::kDeferredDone);
    trialAtTheMenu();
    advance(update::kQuietMs - 1000);
    EXPECT_EQ("", host->dozeReason());
    const int before = services.dozeChanges;
    advance(1000);
    ASSERT_EQ(Steps{"commit"}, steps());
    EXPECT_EQ("Update: a system update is being settled", host->dozeReason());
    services.finish(700, 0);
    EXPECT_EQ("", host->dozeReason());
    EXPECT_EQ(before + 2, services.dozeChanges);   // the session looks again: the doze ends in the suspend
}

// A switch-off without the menu, on a trial whose services ran all the same (rcD's fallback).
TEST_F(UpdateModuleTest, ASwitchOffWithoutTheMenuKeepsNoTrial) {
    writeFile(services.root() + "/proc/cmdline", "root=PARTUUID=abc thimsy.slot=next\n");
    mark(bootmarks::kDeferredDone);
    startHost();
    EXPECT_EQ(0, host->beforeShutdown());
    EXPECT_EQ(Steps(), steps());
}

// A shutdown lets a settle that runs finish as well, and waits for nothing on a plain boot after it.
TEST_F(UpdateModuleTest, AShutdownWaitsForTheStepThatRuns) {
    startHost();
    menuShown();
    EXPECT_EQ(update::kCommitWaitMs, host->beforeShutdown());
    services.finish(700, 0);
    EXPECT_EQ(0, host->beforeShutdown());
    EXPECT_EQ(Steps{"settle"}, steps());
}

// The session crashed and init started it again: the marks say where the boot stands, and the ten
// seconds are counted afresh.
TEST_F(UpdateModuleTest, ASessionStartedAgainOnATrialCountsAgain) {
    writeFile(services.root() + "/proc/cmdline", "root=PARTUUID=abc thimsy.slot=next\n");
    services.store().set(update::kMenuShownKey, "1");
    mark(bootmarks::kDeferredDone);
    startHost();
    host->tick();
    advance(update::kQuietMs - 500);
    EXPECT_EQ(Steps(), steps());
    advance(1000);
    EXPECT_EQ(Steps{"commit"}, steps());
}

TEST_F(UpdateModuleTest, NanoLightingTheScreenKeepsNoTrial) {
    // Nano's splash (first_frame) came, the menu never did: the trial stays one, and the card goes back.
    writeFile(services.root() + "/proc/cmdline", "root=PARTUUID=abc thimsy.slot=next\n");
    startHost();
    services.store().set("sys.thimsy.nano.first_frame", "1");
    host->keyChanged("sys.thimsy.nano.first_frame");
    EXPECT_TRUE(services.spawned.empty());
}

TEST_F(UpdateModuleTest, ASessionStartedAfterTheMenuShowedStillSettles) {
    services.store().set(update::kMenuShownKey, "1");
    startHost();
    ASSERT_EQ(1u, services.spawned.size());
    EXPECT_EQ("settle", services.spawned[0].argv[1]);
}

// ---- A menu that crashes on a trial boot --------------------------------------------------------

TEST_F(UpdateModuleTest, ACrashOfTheMenuStartsTheWaitAgain) {
    mark(bootmarks::kDeferredDone);
    trialAtTheMenu();
    advance(update::kQuietMs - 1000);
    nanoCrashed(1);
    advance(update::kQuietMs);
    EXPECT_EQ(Steps(), steps());
    EXPECT_EQ(0, host->beforeShutdown());   // no switch-off keeps it before the wait is over
    EXPECT_EQ(Steps(), steps());
    advance(update::kMarksPollMs);
    EXPECT_EQ(Steps{"commit"}, steps());
    nanoCrashed(2);
    nanoCrashed(3);                         // the new system is the card's by now
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(UpdateModuleTest, TheThirdCrashRestartsTheDeviceWithTheMenuOrWithout) {
    for (const bool menu : {true, false}) {
        services.requests.clear();
        services.store().set(update::kNanoCrashesKey, "");
        writeFile(services.root() + "/proc/cmdline", "root=PARTUUID=abc thimsy.slot=next\n");
        startHost();
        if (menu) menuShown();
        host->tick();
        nanoCrashed(1);
        nanoCrashed(2);
        EXPECT_TRUE(services.requests.empty());
        nanoCrashed(3);
        EXPECT_EQ(std::vector<std::string>{"reboot"}, services.requests);
        nanoCrashed(4);                     // the shutdown is on its way
        EXPECT_EQ(1u, services.requests.size());
        EXPECT_EQ(0, host->beforeShutdown());
        EXPECT_EQ(Steps(), steps());
        host->stop();
        host.reset();
    }
}

TEST_F(UpdateModuleTest, CrashesOnAPlainBootChangeNothing) {
    startHost();
    menuShown();
    for (int i = 1; i < 6; i++) nanoCrashed(i);
    EXPECT_TRUE(services.requests.empty());
    EXPECT_EQ(Steps{"settle"}, steps());
}

// ---- "Install without a way back?" --------------------------------------------------------------

TEST_F(UpdateModuleTest, WithoutAWayBackOnlyForTheOneItWasAnsweredFor) {
    startHost();
    services.store().set(update::kNoBackupKey, "1");
    EXPECT_EQ("ok", request("21:update:" + file));
    ASSERT_EQ(1u, services.spawned.size());
    const std::vector<std::string> want = {"/tools" + std::string(update::kTool), "apply", "--without-backup",
                                           services.root() + file};
    EXPECT_EQ(want, services.spawned[0].argv);
    EXPECT_EQ("", services.store().get(update::kNoBackupKey));
    services.finish(700, 1);
    EXPECT_EQ("ok", request("22:update:" + file));
    ASSERT_EQ(2u, services.spawned.size());
    EXPECT_EQ(3u, services.spawned[1].argv.size());
}
