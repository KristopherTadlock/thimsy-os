// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Syncthing module (SYNCTHING, FEATURE-GAPS N-7; linux/docs/session.md "Syncthing";
// DECISIONS.md CU-SYNCTHING): Settings > Network Shares > Syncthing on Linux. Nano's client
// (NanoMenuSyncthing.cpp) switches the service with persist.gammaos.syncthing.enabled and asks for
// a restart with sys.gammaos.syncthing.restart=1, the keys Android's init acts on (syncthing.rc);
// this module does init's part. Nano talks to the daemon itself, over its REST API on
// 127.0.0.1:8384, with the API key from the daemon's config.xml.
//
//   - The daemon is the Syncthing pack's (OQ-SYNCTHING, OA-83: an optional pack, not in every
//     root): /storage/thimsy/packs/syncthing.erofs on the card's data partition, which card assembly
//     puts there when the tier built the syncthing package (the installer's profile may leave it
//     out). It is mounted only inside the daemon's own mount namespace, only while it runs: nothing
//     is mounted, read or started while Syncthing is off. Without the pack the module publishes why
//     and starts nothing.
//   - Home /storage/.config/thimsy/syncthing (config.xml, the keys, the database). A fresh config
//     serves the web GUI on 127.0.0.1:8384 only; Nano's Web Interface switch moves it to
//     0.0.0.0:8384 with a sign-in, then asks for a restart.
//   - The daemon runs as a user of its own, syncthing (1004:1004), with group library and no other
//     (ROOT-ORDERS-9). Its page on 127.0.0.1 has no password, so any game or app can tell it what
//     to do; it must therefore not be Nano, whose processes and settings lead to the orders root
//     takes. Its files stay nano's on the disk, home included (given to nano first, by the session
//     and on the folder's own descriptor, never through a link), so Nano reads its config.xml: the
//     daemon has the views a game has (core/LaunchViews.h planSyncthingViews), in which nano's
//     files are its own.
//   - Its mount namespace shows /storage/.config with only its home in it, /run/thimsy with only
//     the pack in it, /storage/thimsy read-only, /dev with only null, zero, full, random and
//     urandom, /sys read-only without what is mounted under it (configfs, the cgroup tree), and
//     /proc/sys, /proc/sysrq-trigger, /proc/irq and /proc/bus read-only. The folders of the
//     system's programs are empty in it and nothing it can write may be run, so a setting of
//     Syncthing's that names a command runs nothing.
//   - It syncs internal storage, the ports, .local and the drives under /storage. A drive put in
//     later appears by itself, but as nano's: the module starts the daemon again
//     kDriveRestartMs after the last change, with a view of it.
//   - Supervision: a daemon that ends while Syncthing is on is started again, after 2 s, 5 s, 10 s,
//     30 s, then every 60 s (back to 2 s after a run of 60 s or more); one that ends with 0 or 3
//     (shut down or restarted from its own GUI) is started again after 1 s. It runs with
//     --no-restart, as syncthing.rc: one process, no Syncthing monitor, so every exit reaches the
//     module. A switch-off or a restart sends SIGTERM to its process group, and SIGKILL after 10 s.
//   - Publishes sys.thimsy.syncthing.state (off, starting, running, stopping, failed) and
//     sys.thimsy.syncthing.error (why it is not running, in English, which Nano shows on the
//     Status row; "" while it runs).
//   - Resets sys.gammaos.syncthing.restart to 0 after acting on it, so the next 1 is a change.
//   - A daemon left by a session before (its pid file names a live syncthing) is stopped first
//     (SIGTERM, then SIGKILL after 10 s): a second one would find the database locked.
//   - While the PortsImage module moves the ports' folder into an image, or grows the image (kHoldKey), no
//     daemon runs: it is stopped, kHeldKey says that none is there, and it starts again afterwards. A save it
//     received in the old folder during the move would be lost, and with the folder gone for a moment it
//     could take its files for deleted and tell the other devices.
//   - Its output goes to /run/thimsy/log/syncthing.log, cut back to nothing when it passes 1 MiB
//     (looked at before each start and every 10 minutes while it runs); Nano's Logs screen reads
//     the daemon's own buffer.
//   - nice 10, best-effort I/O at the lowest level, oom_score_adj 300: syncing gives way to a game.
//
// Nothing per frame, and no timer at all while Syncthing is off (OA-4 R3/R4: Nano shows the row
// only where the image has the marker syncthing, Cap::Syncthing).
#pragma once

#include <sys/types.h>

#include <memory>
#include <string>
#include <vector>

#include "core/Accounts.h"
#include "core/LaunchViews.h"
#include "core/Module.h"

namespace thimsy {
namespace session {

namespace syncthing {

// Nano's keys (the same names as Android's).
constexpr const char kEnabledKey[] = "persist.gammaos.syncthing.enabled";
constexpr const char kRestartKey[] = "sys.gammaos.syncthing.restart";
// This module's.
constexpr const char kStateKey[] = "sys.thimsy.syncthing.state";
constexpr const char kErrorKey[] = "sys.thimsy.syncthing.error";

// The pack (Nano's SyncthingPaths.cpp names the same file), the daemon's home and the module's own
// folder in /run, which holds the pack's mount point and the pid file.
constexpr const char kPackFile[] = "/storage/thimsy/packs/syncthing.erofs";
constexpr const char kHome[] = "/storage/.config/thimsy/syncthing";
constexpr const char kRunDir[] = "/run/thimsy/syncthing";
constexpr const char kPackMount[] = "/run/thimsy/syncthing/pack";
constexpr const char kBinaryInPack[] = "/usr/bin/syncthing";
constexpr const char kPidFile[] = "/run/thimsy/syncthing/syncthing.pid";
constexpr const char kLogFile[] = "/run/thimsy/log/syncthing.log";

// The session's: it moves when a drive comes or goes (core/UsbGadget.h has it too).
constexpr const char kDrivesKey[] = "sys.thimsy.volumes.serial";
// The PortsImage module's: it moves when the ports' image is mounted or goes.
constexpr const char kPortsKey[] = "sys.thimsy.ports.image";
// The PortsImage module's: "1" while the daemon must leave the ports' folder alone.
constexpr const char kHoldKey[] = "sys.thimsy.ports.hold";
// The answer: "1" once no daemon runs, until kHoldKey goes.
constexpr const char kHeldKey[] = "sys.thimsy.syncthing.held";

// The daemon's user: its own ids and group library (network shares, a drive with no view).
UserCreds daemonCreds();

// The folders of the system's programs, empty in the daemon's namespace. The libraries are not
// here: the daemon's own program uses them.
extern const char* const kProgramFolders[5];

// What is mounted in the daemon's sight: the drives, and a file system on a folder the plan has a view of
// (the ports' image), each with its device.
std::vector<std::string> driveNames(const std::vector<MountInfo>& mounts, const LaunchViewPlan& plan);
// The ones a running daemon was started with, against the ones mounted now. Forgets the ones that went,
// so the same drive put in again counts as new. True when one is there that it has no view of.
bool newDrive(const std::vector<std::string>& now, std::vector<std::string>* known);

// The daemon's scheduling: below Nano and a game.
constexpr int kNice = 10;
constexpr int kOomScoreAdj = 300;

// The values persist.gammaos.syncthing.enabled may hold, read as Android's property_get_bool reads
// them: 1, y, yes, true, on are on; anything else (0, n, no, false, off, "", other) is off.
bool switchOn(const std::string& value);

// How long to wait before starting again after the n-th failure in a row (n >= 1): 2 s, 5 s, 10 s,
// 30 s, then 60 s.
Ms restartDelay(int failures);

// The daemon's command line, syncthing.rc's: <binary> serve --home=<home> --no-browser --no-upgrade
// --no-port-probing --no-restart (the GUI address stays the config's: Nano's Web Interface switch
// sets it; no monitor process, so a restart from its GUI exits 3 and the module starts it again).
std::vector<std::string> daemonArgs(const std::string& binary, const std::string& home);
// The variables added to its environment: HOME, and STNODEFAULTFOLDER=1 so a first start makes no
// "Default Folder" inside the config folder (the user adds folders where they want them).
std::vector<std::string> daemonEnv(const std::string& home);

// Why the daemon ended, for sys.thimsy.syncthing.error: code is io/Proc.h's exitCodeOf (-1 for a
// signal). 126 is the start failing before the program ran (the pack's mount, the namespace or the
// user), 127 a pack without the program.
std::string exitProblem(int code);

// The other problems the key takes. The store refuses a value over 91 bytes
// (thimsy::kMaxValueLength), which would leave Nano's Status row with no reason at all, so every
// text is at most that long (syncthing_test's MessagesFitTheStore).
extern const char kNoPackProblem[];    // the pack file is not on the card
extern const char kNoStartProblem[];   // the session could not start the daemon's process
// The home or the run folder could not be made. err is the io side's "<step> <path>: <reason>": the
// reason alone is shown (the whole line is in the session's log), cut to fit.
std::string folderProblem(const std::string& err);
// text when it fits the store, else its start with "..." in the last three bytes.
std::string fitProblem(std::string text);

// Whether an exit with this code is the daemon's own choice (0: shut down from its GUI or REST;
// 3: its restart, which --no-restart leaves to the module, as init on Android): started again
// after kQuickRestartMs, not counted as a failure.
bool plannedExit(int code);

}  // namespace syncthing

// The system side, so the tests can give a fake.
class SyncthingIo {
 public:
    virtual ~SyncthingIo() = default;
    // Whether the pack is on the card (the file, non-empty).
    virtual bool packPresent() = 0;
    // The home (0700), the run folder and the pack's mount point. False with *err when one cannot be
    // made.
    virtual bool prepare(std::string* err) = 0;
    // Starts the daemon (its own process group); onExit runs on the session's loop when it ends.
    // Its pid, or -1 when it could not be started.
    virtual pid_t start(Services::ExitFn onExit) = 0;
    // sig to the daemon's process group.
    virtual void signal(pid_t pid, int sig) = 0;
    virtual bool alive(pid_t pid) = 0;
    // The pid file: a daemon a session before left running (alive and named syncthing), else 0.
    virtual pid_t leftover() = 0;
    virtual void recordPid(pid_t pid) = 0;
    virtual void clearPid() = 0;
    // Whether a drive is mounted that the running daemon has no view of (newDrive).
    virtual bool newDrive() = 0;
    // Cuts the log file back to nothing when it passes kLogCapBytes.
    virtual void trimLog() = 0;
    // The covers over what of the system's is on the drive (io/DriveCovers.h), in the daemon's namespace.
    virtual void coverDrive(pid_t pid, const std::string& drive, bool on) = 0;
};

// The device's (the namespace, the pack's loop mount, the dropped privileges) or, with
// ctx.fakeHw(), the fake hardware's: the tool directory's syncthing under the root, started as the
// session's user with no namespace; the pack file is still what says it is installed. ctx must
// outlive it.
std::unique_ptr<SyncthingIo> makeSyncthingIo(Context& ctx);

class SyncthingModule : public Module {
 public:
    // SIGKILL this long after a SIGTERM the daemon did not end on.
    static constexpr Ms kStopTimeoutMs = 10000;
    // A run at least this long resets the failure count.
    static constexpr Ms kStableRunMs = 60000;
    // The wait after a planned exit (plannedExit).
    static constexpr Ms kQuickRestartMs = 1000;
    // How often a leftover daemon is looked at while the module waits for it to end.
    static constexpr Ms kLeftoverPollMs = 250;
    // How often the log's size is looked at while the daemon runs.
    static constexpr Ms kLogCheckMs = 600000;
    // The restart for a new drive waits this long after the last change: a card's drives come one
    // after another.
    static constexpr Ms kDriveRestartMs = 3000;
    static constexpr long kLogCapBytes = 1024L * 1024L;

    // io: nullptr makes the device's (or the fake hardware's) at start; tests give their own.
    explicit SyncthingModule(std::unique_ptr<SyncthingIo> io = nullptr);

    const char* name() const override { return "Syncthing"; }
    void declare(Declarations& d) override;
    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override;
    void onTimer(Context& ctx, int id) override;
    void coverDrive(Context& ctx, const std::string& drive, bool on) override;

    // For tests.
    pid_t daemonPid() const { return pid_; }
    int failures() const { return failures_; }

 private:
    enum Timer { kStartTimer = 1, kKillTimer = 2, kLeftoverTimer = 3, kLogTimer = 4, kDriveTimer = 5 };

    // Starts or stops the daemon to match the switch and kHoldKey, unless a step is under way.
    void evaluate(Context& ctx);
    void startDaemon(Context& ctx);
    void stopDaemon(Context& ctx, const std::string& why);
    void restartDaemon(Context& ctx, const std::string& why);
    void daemonEnded(Context& ctx, pid_t pid, int waitStatus);
    void scheduleStart(Context& ctx, Ms delay);
    void publish(Context& ctx, const std::string& state, const std::string& error);

    std::unique_ptr<SyncthingIo> io_;
    bool wanted_ = false;          // the switch
    bool held_ = false;            // kHoldKey
    pid_t pid_ = -1;               // the daemon this session started
    Ms startedAt_ = 0;
    bool stopping_ = false;        // SIGTERM sent, waiting for its end
    bool restartAfterStop_ = false;
    int failures_ = 0;             // unplanned ends in a row
    pid_t leftover_ = 0;           // a session before's daemon being stopped
    Ms leftoverDeadline_ = 0;
    bool leftoverKilled_ = false;
    std::string state_;            // last published
    std::string error_;
};

std::unique_ptr<Module> makeSyncthingModule();

}  // namespace session
}  // namespace thimsy
