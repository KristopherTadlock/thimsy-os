// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Syncthing module (modules/Syncthing.h) with a fake daemon: nothing runs while Syncthing is
// off; the switch starts and stops the daemon; no pack, no start; a daemon that ends is started
// again with the back-off (and at once after its own shutdown or restart); Nano's restart key
// restarts it and is reset; a daemon that ignores SIGTERM gets SIGKILL; a daemon a session before
// left running is stopped before this session's starts; the log is looked at while it runs. And the
// pure rules: the switch's values, the delays, the command line and the reasons.
#include <signal.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Syncthing.h"
#include "session_sys_fake.h"
#include "thimsy/config.h"

using namespace sessionsys_test;
namespace st = thimsy::session::syncthing;

namespace {

// The daemon's side, recorded: starts go through the fake Services (so FakeServices::finish ends
// them), signals and the pid file are noted.
class FakeSyncthingIo : public SyncthingIo {
 public:
    explicit FakeSyncthingIo(FakeServices* svc) : svc_(svc) {}

    bool packPresent() override { return pack; }
    bool prepare(std::string* err) override {
        if (!prepareOk) *err = prepareError;
        return prepareOk;
    }
    pid_t start(Services::ExitFn onExit) override {
        SpawnSpec s;
        s.argv = st::daemonArgs("/pack/usr/bin/syncthing", "/home");
        s.env = st::daemonEnv("/home");
        return svc_->spawn(std::move(s), std::move(onExit));
    }
    void signal(pid_t pid, int sig) override { signals.emplace_back(pid, sig); }
    bool alive(pid_t pid) override { return pid == leftoverPid && leftoverAlive; }
    pid_t leftover() override { return leftoverAlive ? leftoverPid : 0; }
    void recordPid(pid_t pid) override { pidFile = pid; }
    void clearPid() override { pidFile = 0; }
    void trimLog() override { trims++; }
    void coverDrive(pid_t pid, const std::string& drive, bool on) override {
        covers.push_back(std::to_string(pid) + (on ? " on " : " off ") + drive);
    }
    bool newDrive() override { return driveWithoutView; }

    std::vector<std::string> covers;
    bool pack = true;
    bool prepareOk = true;
    std::string prepareError = "read-only file system";
    pid_t leftoverPid = 0;
    bool leftoverAlive = false;
    pid_t pidFile = 0;
    bool driveWithoutView = false;
    int trims = 0;
    std::vector<std::pair<pid_t, int>> signals;

 private:
    FakeServices* svc_;
};

struct StRig : Rig {
    FakeSyncthingIo* io = nullptr;
    SyncthingModule* mod = nullptr;

    void startModule() {
        std::unique_ptr<FakeSyncthingIo> owned(new FakeSyncthingIo(&svc));
        io = owned.get();
        std::unique_ptr<SyncthingModule> m(new SyncthingModule(std::move(owned)));
        mod = m.get();
        start(std::move(m));
    }
    std::string state() { return svc.store().get(st::kStateKey); }
    std::string error() { return svc.store().get(st::kErrorKey); }
    bool signalled(pid_t pid, int sig) const {
        for (const auto& s : io->signals) {
            if (s.first == pid && s.second == sig) return true;
        }
        return false;
    }
};

}  // namespace

TEST(SyncthingRules, TheSwitchReadsAsPropertyGetBool) {
    for (const char* on : {"1", "y", "yes", "true", "on"}) EXPECT_TRUE(st::switchOn(on)) << on;
    for (const char* off : {"0", "n", "no", "false", "off", "", "2", "On", "enabled"}) {
        EXPECT_FALSE(st::switchOn(off)) << off;
    }
}

TEST(SyncthingRules, TheBackOff) {
    EXPECT_EQ(st::restartDelay(0), 2000);
    EXPECT_EQ(st::restartDelay(1), 2000);
    EXPECT_EQ(st::restartDelay(2), 5000);
    EXPECT_EQ(st::restartDelay(3), 10000);
    EXPECT_EQ(st::restartDelay(4), 30000);
    EXPECT_EQ(st::restartDelay(5), 60000);
    EXPECT_EQ(st::restartDelay(50), 60000);
}

TEST(SyncthingRules, TheCommandLineAndTheReasons) {
    EXPECT_EQ(st::daemonArgs("/run/thimsy/syncthing/pack/usr/bin/syncthing", "/storage/.config/thimsy/syncthing"),
              (std::vector<std::string>{"/run/thimsy/syncthing/pack/usr/bin/syncthing", "serve",
                                        "--home=/storage/.config/thimsy/syncthing", "--no-browser", "--no-upgrade",
                                        "--no-port-probing", "--no-restart"}));
    EXPECT_EQ(st::daemonEnv("/h"), (std::vector<std::string>{"HOME=/h", "STNODEFAULTFOLDER=1"}));
    EXPECT_NE(st::exitProblem(126).find("could not be started"), std::string::npos);
    EXPECT_NE(st::exitProblem(127).find("no syncthing program"), std::string::npos);
    EXPECT_NE(st::exitProblem(-1).find("a signal"), std::string::npos);
    EXPECT_NE(st::exitProblem(1).find("exit code 1"), std::string::npos);
    EXPECT_TRUE(st::plannedExit(0));
    EXPECT_TRUE(st::plannedExit(3));
    EXPECT_FALSE(st::plannedExit(1));
    EXPECT_FALSE(st::plannedExit(-1));
    // Nano's SyncthingPaths.cpp names the same pack and home (the two share no code, I5).
    EXPECT_STREQ(st::kPackFile, "/storage/thimsy/packs/syncthing.erofs");
    EXPECT_STREQ(st::kHome, "/storage/.config/thimsy/syncthing");
}

// ROOT-ORDERS-9: any game can steer the daemon through its page, so it must be neither Nano nor root,
// nor a launch, nor in the group that may write the store.
TEST(SyncthingRules, TheDaemonIsAUserOfItsOwn) {
    const UserCreds c = st::daemonCreds();
    for (uid_t other : {static_cast<uid_t>(0), kNanoUid, kGameUid, kAppUid}) EXPECT_NE(c.uid, other);
    for (gid_t other : {static_cast<gid_t>(0), kNanoGid, kGameGid, kAppGid}) EXPECT_NE(c.gid, other);
    EXPECT_EQ(c.groups, (std::vector<gid_t>{kLibraryGid}));
    EXPECT_STREQ(st::kHome, kSyncthingHome);
}

TEST(SyncthingRules, OnlyADriveItHasNoViewOfIsNew) {
    const auto mounted = [](const std::string& at, const std::string& source, const std::string& fs) {
        MountInfo m;
        m.mountPoint = at;
        m.source = source;
        m.fsType = fs;
        m.mountOptions = "rw";
        return m;
    };
    const LaunchViewPlan plan = planSyncthingViews();
    const MountInfo a = mounted("/storage/A", "/dev/sda1", "exfat");
    const MountInfo b = mounted("/storage/B", "/dev/sdb1", "exfat");
    const auto names = [&plan](const std::vector<MountInfo>& m) { return st::driveNames(m, plan); };
    std::vector<std::string> known = names({a});
    EXPECT_FALSE(st::newDrive(names({a}), &known));
    EXPECT_TRUE(st::newDrive(names({a, b}), &known));
    EXPECT_TRUE(st::newDrive(names({a, b}), &known));   // until a daemon is started with it
    EXPECT_FALSE(st::newDrive({}, &known));             // ejected
    EXPECT_TRUE(st::newDrive(names({a}), &known));      // and put in again: its view went with it
    known = names({a});
    EXPECT_TRUE(st::newDrive(names({mounted("/storage/A", "/dev/sdc1", "exfat")}), &known));
    // The ports of a drive, mounted after the daemon had its view of the plain folder there.
    known = names({a});
    const MountInfo ports = mounted("/storage/ports", "/dev/sda1", "exfat");
    EXPECT_TRUE(st::newDrive(names({a, ports}), &known));
    known = names({a, ports});
    EXPECT_FALSE(st::newDrive(names({a, ports}), &known));
}

// The store keeps a value of 91 bytes at most and refuses a longer one, so a longer problem would
// never reach Nano's Status row.
TEST(SyncthingRules, MessagesFitTheStore) {
    for (int code : {126, 127, -1, 1, 255}) EXPECT_LE(st::exitProblem(code).size(), thimsy::kMaxValueLength) << code;
    EXPECT_LE(std::string(st::kNoPackProblem).size(), thimsy::kMaxValueLength);
    EXPECT_LE(std::string(st::kNoStartProblem).size(), thimsy::kMaxValueLength);
    // The io side's real error names the path, which alone is 38 bytes: the reason is what is shown.
    const std::string real = "make /storage/.config/thimsy/syncthing: Read-only file system";
    EXPECT_EQ(st::folderProblem(real), "Syncthing's folder could not be made: Read-only file system");
    // A reason that is itself too long is cut, never refused.
    const std::string cut = st::folderProblem("/run/thimsy/syncthing is not the session's own folder (owner 1000, mode 0755), left alone");
    EXPECT_EQ(cut.size(), thimsy::kMaxValueLength);
    EXPECT_EQ(cut.compare(cut.size() - 3, 3, "..."), 0);
    EXPECT_EQ(cut.compare(0, 38, "Syncthing's folder could not be made: "), 0);
    EXPECT_EQ(st::fitProblem("short"), "short");
    EXPECT_EQ(st::fitProblem(std::string(91, 'x')), std::string(91, 'x'));
    EXPECT_EQ(st::fitProblem(std::string(92, 'x')), std::string(88, 'x') + "...");
}

TEST(Syncthing, OffStartsNothingAndSetsNoTimer) {
    StRig rig;
    rig.svc.store().set(st::kErrorKey, "left by a session before");
    rig.startModule();
    ASSERT_TRUE(rig.running("Syncthing"));
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.state(), "off");
    EXPECT_EQ(rig.error(), "");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    rig.setKey(st::kEnabledKey, "0");
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
}

TEST(Syncthing, TheSwitchStartsAndStopsTheDaemon) {
    StRig rig;
    rig.startModule();
    rig.setKey(st::kEnabledKey, "1");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv[1], "serve");
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.error(), "");
    const pid_t pid = rig.svc.pids[0];
    EXPECT_EQ(rig.mod->daemonPid(), pid);
    EXPECT_EQ(rig.io->pidFile, pid);

    rig.setKey(st::kEnabledKey, "0");
    EXPECT_TRUE(rig.signalled(pid, SIGTERM));
    EXPECT_EQ(rig.state(), "stopping");
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.state(), "off");
    EXPECT_EQ(rig.mod->daemonPid(), -1);
    EXPECT_EQ(rig.io->pidFile, 0);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);   // not started again
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
}

TEST(Syncthing, OnAtStartStartsAtOnce) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "true");
    rig.startModule();
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.state(), "running");
}

TEST(Syncthing, NoPackNoStart) {
    StRig rig;
    rig.startModule();
    rig.io->pack = false;
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.state(), "failed");
    EXPECT_NE(rig.error().find("pack is not on this card"), std::string::npos);
    EXPECT_EQ(rig.host->nextDeadline(), kNever);   // nothing retried until the switch moves
    rig.setKey(st::kEnabledKey, "0");
    EXPECT_EQ(rig.state(), "off");
    EXPECT_EQ(rig.error(), "");
    rig.io->pack = true;
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
}

TEST(Syncthing, AnEndedDaemonIsStartedAgainWithTheBackOff) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    ASSERT_TRUE(rig.svc.finish(0, 1));
    EXPECT_EQ(rig.mod->failures(), 1);
    EXPECT_EQ(rig.state(), "starting");
    EXPECT_NE(rig.error().find("exit code 1"), std::string::npos);
    rig.advance(1999);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.advance(1);
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.error(), "");

    ASSERT_TRUE(rig.svc.finish(1, 2));
    EXPECT_EQ(rig.mod->failures(), 2);
    rig.advance(4999);
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    rig.advance(1);
    ASSERT_EQ(rig.svc.spawned.size(), 3u);

    // A run of a minute or more: the count starts again.
    rig.advance(SyncthingModule::kStableRunMs);
    ASSERT_TRUE(rig.svc.finish(2, 1));
    EXPECT_EQ(rig.mod->failures(), 1);
    rig.advance(2000);
    EXPECT_EQ(rig.svc.spawned.size(), 4u);
}

// A device short of memory: the kernel kills the daemon before the game (kOomScoreAdj), and its folders
// must go on syncing after that.
TEST(Syncthing, ADaemonKilledForItsMemoryIsStartedAgain) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    const pid_t pid = rig.svc.pids[0];
    ASSERT_EQ(rig.svc.exits.count(pid), 1u);
    Services::ExitFn ended = std::move(rig.svc.exits[pid]);
    rig.svc.exits.erase(pid);
    ended(pid, SIGKILL);   // the wait status of a process that signal 9 ended
    EXPECT_EQ(rig.state(), "starting");
    EXPECT_NE(rig.error().find("a signal"), std::string::npos);
    EXPECT_EQ(rig.io->pidFile, 0);
    rig.advance(2000);
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.error(), "");
}

TEST(Syncthing, ItsOwnShutdownOrRestartIsStartedAgainAfterASecond) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.mod->failures(), 0);
    EXPECT_EQ(rig.error(), "");
    rig.advance(SyncthingModule::kQuickRestartMs);
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    ASSERT_TRUE(rig.svc.finish(1, 3));
    rig.advance(SyncthingModule::kQuickRestartMs);
    EXPECT_EQ(rig.svc.spawned.size(), 3u);
}

TEST(Syncthing, SwitchedOffWhileWaitingToStartAgain) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    ASSERT_TRUE(rig.svc.finish(0, 1));
    rig.setKey(st::kEnabledKey, "0");
    EXPECT_EQ(rig.state(), "off");
    EXPECT_EQ(rig.error(), "");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    rig.advance(60000);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
}

TEST(Syncthing, TheRestartKeyRestartsAndIsReset) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    const pid_t first = rig.svc.pids[0];
    rig.setKey(st::kRestartKey, "1");
    EXPECT_EQ(rig.svc.store().get(st::kRestartKey), "0");
    // The session's run-directory watch sees the module's own write of 0 (ignored by the module), so
    // Nano's next 1 is a change.
    rig.host->keyChanged(st::kRestartKey);
    EXPECT_TRUE(rig.signalled(first, SIGTERM));
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    ASSERT_TRUE(rig.svc.finish(0, 0));
    ASSERT_EQ(rig.svc.spawned.size(), 2u);   // at once: the stop was asked for
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.mod->failures(), 0);

    // While off, the key changes nothing but is reset.
    rig.setKey(st::kEnabledKey, "0");
    ASSERT_TRUE(rig.svc.finish(1, 0));
    rig.setKey(st::kRestartKey, "1");
    EXPECT_EQ(rig.svc.store().get(st::kRestartKey), "0");
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
}

TEST(Syncthing, ANewDriveRestartsItOnceTheDrivesAreAllIn) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    const pid_t first = rig.svc.pids[0];
    rig.setKey(st::kDrivesKey, "2");   // an eject, or a drive it has already
    rig.advance(SyncthingModule::kDriveRestartMs);
    EXPECT_FALSE(rig.signalled(first, SIGTERM));

    rig.io->driveWithoutView = true;
    rig.setKey(st::kDrivesKey, "3");
    rig.advance(SyncthingModule::kDriveRestartMs - 1);
    rig.setKey(st::kDrivesKey, "4");   // the card's second partition
    rig.advance(SyncthingModule::kDriveRestartMs - 1);
    EXPECT_FALSE(rig.signalled(first, SIGTERM));
    rig.advance(1);
    EXPECT_TRUE(rig.signalled(first, SIGTERM));
    rig.io->driveWithoutView = false;   // the next start gives it its view
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.mod->failures(), 0);
}

// CU-PM-READY-13: no daemon runs while the ports' folder moves into an image, or the image grows.
TEST(Syncthing, HeldWhileThePortsFolderMoves) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    const auto held = [&rig] { return rig.svc.store().get(st::kHeldKey); };
    const pid_t first = rig.svc.pids[0];
    rig.setKey(st::kHoldKey, "1");
    EXPECT_TRUE(rig.signalled(first, SIGTERM));
    EXPECT_EQ(held(), "");                   // not before it has ended
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(held(), "1");
    EXPECT_EQ(rig.state(), "starting");
    rig.setKey(st::kRestartKey, "1");        // nothing starts it meanwhile
    rig.setKey(st::kEnabledKey, "0");
    EXPECT_EQ(rig.state(), "off");
    rig.setKey(st::kEnabledKey, "1");
    rig.advance(SyncthingModule::kStableRunMs);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.setKey(st::kHoldKey, "");
    EXPECT_EQ(held(), "");
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.mod->failures(), 0);

    // While a restart is under way, and one let go before the daemon has ended.
    rig.setKey(st::kRestartKey, "1");
    rig.setKey(st::kHoldKey, "1");
    ASSERT_TRUE(rig.svc.finish(1, 0));
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(held(), "1");
    rig.setKey(st::kHoldKey, "");
    ASSERT_EQ(rig.svc.spawned.size(), 3u);
    rig.setKey(st::kHoldKey, "1");
    rig.setKey(st::kHoldKey, "");
    ASSERT_TRUE(rig.svc.finish(2, 0));
    EXPECT_EQ(rig.svc.spawned.size(), 4u);
    EXPECT_EQ(held(), "");
}

TEST(Syncthing, HeldWhileItIsOffOrFails) {
    StRig rig;
    rig.startModule();
    rig.setKey(st::kHoldKey, "1");           // off: said at once, and it does not start until then
    EXPECT_EQ(rig.svc.store().get(st::kHeldKey), "1");
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(st::kHoldKey, "");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    // Between two tries of a daemon that ends.
    ASSERT_TRUE(rig.svc.finish(0, 1));
    rig.setKey(st::kHoldKey, "1");
    EXPECT_EQ(rig.svc.store().get(st::kHeldKey), "1");
    rig.advance(SyncthingModule::kStableRunMs);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.setKey(st::kHoldKey, "");
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
}

// A session started again: PortsFolder holds before this module starts, and the daemon of before still ends.
TEST(Syncthing, HeldFromTheStartWaitsForALeftoverDaemon) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.svc.store().set(st::kHoldKey, "1");
    std::unique_ptr<FakeSyncthingIo> owned(new FakeSyncthingIo(&rig.svc));
    FakeSyncthingIo* io = owned.get();
    io->leftoverPid = 4242;
    io->leftoverAlive = true;
    rig.io = io;
    rig.start(std::unique_ptr<Module>(new SyncthingModule(std::move(owned))));
    EXPECT_EQ(rig.svc.store().get(st::kHeldKey), "");
    io->leftoverAlive = false;
    rig.advance(SyncthingModule::kLeftoverPollMs);
    EXPECT_EQ(rig.svc.store().get(st::kHeldKey), "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Syncthing, TheCoversOfADriveGoBeforeItDoes) {
    StRig rig;
    rig.startModule();
    rig.host->coverDrive("/storage/1234-ABCD", false);
    EXPECT_TRUE(rig.io->covers.empty());   // no daemon runs
    rig.setKey(st::kEnabledKey, "1");
    ASSERT_EQ(rig.svc.pids.size(), 1u);
    rig.host->coverDrive("/storage/1234-ABCD", false);
    rig.host->coverDrive("/storage/1234-ABCD", true);
    const std::string pid = std::to_string(rig.svc.pids[0]);
    EXPECT_EQ(rig.io->covers,
              (std::vector<std::string>{pid + " off /storage/1234-ABCD", pid + " on /storage/1234-ABCD"}));
}

TEST(Syncthing, ADriveThatWentAgainRestartsNothing) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    rig.io->driveWithoutView = true;
    rig.setKey(st::kDrivesKey, "2");
    rig.io->driveWithoutView = false;
    rig.advance(SyncthingModule::kDriveRestartMs);
    EXPECT_FALSE(rig.signalled(rig.svc.pids[0], SIGTERM));
}

TEST(Syncthing, ADriveStartsNoDaemonThatIsOff) {
    StRig rig;
    rig.startModule();
    rig.io->driveWithoutView = true;
    rig.setKey(st::kDrivesKey, "2");
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Syncthing, ADaemonThatIgnoresSigtermIsKilled) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    const pid_t pid = rig.svc.pids[0];
    rig.setKey(st::kEnabledKey, "0");
    rig.advance(SyncthingModule::kStopTimeoutMs - 1);
    EXPECT_FALSE(rig.signalled(pid, SIGKILL));
    rig.advance(1);
    EXPECT_TRUE(rig.signalled(pid, SIGKILL));
    ASSERT_TRUE(rig.svc.finish(0, 137));
    EXPECT_EQ(rig.state(), "off");
}

TEST(Syncthing, SwitchedOnAgainWhileStopping) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    rig.setKey(st::kEnabledKey, "0");
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_EQ(rig.svc.spawned.size(), 1u);   // the old one is still ending
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.state(), "running");
}

TEST(Syncthing, ALeftoverDaemonIsStoppedFirst) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    std::unique_ptr<FakeSyncthingIo> owned(new FakeSyncthingIo(&rig.svc));
    FakeSyncthingIo* io = owned.get();
    io->leftoverPid = 4242;
    io->leftoverAlive = true;
    rig.io = io;
    rig.start(std::unique_ptr<Module>(new SyncthingModule(std::move(owned))));
    EXPECT_TRUE(rig.signalled(4242, SIGTERM));
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.state(), "stopping");
    rig.advance(SyncthingModule::kLeftoverPollMs);
    EXPECT_TRUE(rig.svc.spawned.empty());
    io->leftoverAlive = false;
    rig.advance(SyncthingModule::kLeftoverPollMs);
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.state(), "running");
}

TEST(Syncthing, ALeftoverDaemonThatIgnoresSigtermIsKilled) {
    StRig rig;
    std::unique_ptr<FakeSyncthingIo> owned(new FakeSyncthingIo(&rig.svc));
    FakeSyncthingIo* io = owned.get();
    io->leftoverPid = 4242;
    io->leftoverAlive = true;
    rig.io = io;
    rig.start(std::unique_ptr<Module>(new SyncthingModule(std::move(owned))));
    rig.advance(SyncthingModule::kStopTimeoutMs);
    EXPECT_TRUE(rig.signalled(4242, SIGKILL));
    io->leftoverAlive = false;
    rig.advance(SyncthingModule::kLeftoverPollMs);
    EXPECT_EQ(rig.state(), "off");   // switched off: nothing started
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
}

TEST(Syncthing, AFolderThatCannotBeMadeIsTriedAgain) {
    StRig rig;
    rig.startModule();
    rig.io->prepareOk = false;
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_NE(rig.error().find("read-only file system"), std::string::npos);
    rig.io->prepareOk = true;
    rig.advance(2000);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.error(), "");
}

// Its view of the storage could not be made, or no memory for the child: no daemon comes of that start,
// and only the module's own timer tries again.
TEST(Syncthing, AStartThatFailsIsTriedAgain) {
    StRig rig;
    rig.startModule();
    rig.svc.failSpawn = true;
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(rig.state(), "starting");
    EXPECT_EQ(rig.error(), std::string(st::kNoStartProblem));
    rig.advance(2000);
    EXPECT_EQ(rig.mod->failures(), 2);
    rig.svc.failSpawn = false;
    rig.advance(4999);
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.advance(1);
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.state(), "running");
    EXPECT_EQ(rig.error(), "");
}

// The system side's error names the folder's path: with the sentence before it, it is over the
// store's 91 bytes, and the store refuses such a value whole.
TEST(Syncthing, TheRealFoldersErrorStillReachesNano) {
    StRig rig;
    rig.startModule();
    rig.io->prepareOk = false;
    rig.io->prepareError = "make /storage/.config/thimsy/syncthing: Read-only file system";
    rig.setKey(st::kEnabledKey, "1");
    EXPECT_EQ(rig.state(), "starting");
    EXPECT_EQ(rig.error(), "Syncthing's folder could not be made: Read-only file system");
}

TEST(Syncthing, TheLogIsLookedAtWhileItRuns) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    EXPECT_EQ(rig.io->trims, 1);   // before the start
    rig.advance(SyncthingModule::kLogCheckMs);
    EXPECT_EQ(rig.io->trims, 2);
    rig.advance(SyncthingModule::kLogCheckMs);
    EXPECT_EQ(rig.io->trims, 3);
    rig.setKey(st::kEnabledKey, "0");
    ASSERT_TRUE(rig.svc.finish(0, 0));
    rig.advance(SyncthingModule::kLogCheckMs);
    EXPECT_EQ(rig.io->trims, 3);
    EXPECT_EQ(rig.host->nextDeadline(), kNever);
}

TEST(Syncthing, TheSessionEndingAsksTheDaemonToStop) {
    StRig rig;
    rig.svc.store().set(st::kEnabledKey, "1");
    rig.startModule();
    const pid_t pid = rig.svc.pids[0];
    rig.host->stop();
    EXPECT_TRUE(rig.signalled(pid, SIGTERM));
    EXPECT_EQ(rig.io->pidFile, pid);   // kept: a session started again waits for it
    rig.host.reset();
}
