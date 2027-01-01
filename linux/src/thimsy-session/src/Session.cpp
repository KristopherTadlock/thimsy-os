// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Session.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "core/AudioRoute.h"
#include "core/DeferredWatch.h"
#include "core/GpuEnv.h"
#include "core/InputNodes.h"
#include "core/InputRepeater.h"
#include "core/KeyMachine.h"
#include "core/LaunchAgain.h"
#include "core/LaunchViews.h"
#include "core/Module.h"
#include "core/NanoJail.h"
#include "core/NodePolicy.h"
#include "core/PortsFolder.h"
#include "core/PowerWatch.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "core/Supervisor.h"
#include "core/VolumePolicy.h"
#include "io/Blkid.h"
#include "io/Cgroup.h"
#include "io/DeepSleepGuard.h"
#include "io/Evdev.h"
#include "io/Idmap.h"
#include "io/Mounter.h"
#include "io/Netlink.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/RunPaths.h"
#include "io/SleepLog.h"
#include "io/Sysfs.h"
#include "modules/Battery.h"
#include "modules/Launch.h"
#include "modules/Perf.h"
#include "modules/SleepNotice.h"
#include "thimsy/atomic_file.h"
#include "thimsy/boot_marks.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/padd_protocol.h"
#include "NanoProxyKey.h"   // Nano's shared proxy rules (CU-W40-D15-1)

namespace thimsy {
namespace session {
namespace {

// Paths on the device; every one is read through the root prefix.
constexpr const char* kRunDir = "/run/thimsy";
constexpr const char* kPropsDir = "/run/thimsy/props";
constexpr const char* kPersistFile = "/storage/.config/thimsy/persist.props";
// The ext2/3/4 drives the user chose to keep read-only, one id per line (W8-IDMAP-15).
constexpr const char* kKeepReadOnlyFile = "/storage/.config/thimsy/keep-read-only";
constexpr const char* kKeepReadOnlyDir = "/storage/.config/thimsy";   // kKeepReadOnlyFile's two parts,
constexpr const char* kKeepReadOnlyName = "keep-read-only";           // for the read at start
constexpr size_t kKeepReadOnlyMax = 64 * 1024;
constexpr const char* kStateDir = "/run/thimsy/session";
// <dev>.pid of every running check, so a respawned session can stop what an earlier one left.
constexpr const char* kFsckDir = "/run/thimsy/session/fsck";
// OA-27's switch (nonroot_nano_plan.md L3, W40-D14c): Nano and its scraper start as nano (1000) with
// the GPU, input and sound groups and kNanoLimits (core/Accounts.h), and the ext2/3/4 drives are
// mounted for nano (PolicyConfig::nanoRunsAsNano). Under fake hardware (the E2E, as the test's own
// user) nothing is dropped.
constexpr bool kNanoRunsAsNano = true;
constexpr const char* kLogDir = "/run/thimsy/log";
constexpr const char* kVolumesJson = "/run/thimsy/volumes.json";
constexpr const char* kMediaRwDir = "/run/thimsy/media_rw";
// The overlay's heartbeat for thimsy-rescue (overlay.md 8.1): NanoRescueShm.h keeps Android's
// /dev/nano/overlay_hb, so /dev/nano links to this tmpfs folder, which the overlay (Nano's uid) writes.
constexpr const char* kNanoShmDir = "/run/thimsy/nano";
constexpr const char* kNanoShmLink = "/dev/nano";
constexpr const char* kDeviceJson = "/usr/share/thimsy/device.json";
// padd's list of its devices is a line for each (thimsy/input_devices.h).
constexpr size_t kInputListMax = 16 * 1024;
constexpr const char* kGpuJson = "/usr/share/thimsy/gpu.json";
// S03modules' marks: the GPU's driver loads beside this session's start, and it has (or could not).
constexpr const char* kGpuModule = "/run/thimsy/boot/gpudriver";
constexpr const char* kGpuModuleDone = "/run/thimsy/boot/gpudriver-done";
constexpr Ms kGpuModuleWaitMs = 3000;
constexpr const char* kDeferredMarker = "/run/thimsy/session/deferred-started";

constexpr const char* kKeyFirstFrame = "sys.thimsy.nano.first_frame";
// "1" once rcD has finished AND the session has read the uevents that were waiting when it did
// (reap, Role::Deferred): D60firstboot's announcement of the games drive is among them, so a
// reader that waits for this key (Nano's ROM seeding) never sees the empty list from before it.
// rcD's own deferred-done breadcrumb cannot say that: it is written before the session's loop
// has read the event. "0" from the session's start until then (linux/docs/session.md). The key, the
// breadcrumbs and the give-up are thimsy/boot_marks.h's, which Nano reads them by too.
constexpr const char* kKeyDeferredDone = bootmarks::kDeferredDoneKey;
// The two keys of the first drive scan (thimsy/boot_marks.h): D10cards', and the session's answer.
constexpr const char* kKeyCardsSent = bootmarks::kCardsSentKey;
constexpr const char* kKeyDrivesScanned = bootmarks::kDrivesScannedKey;
// rcD's own breadcrumb, written after its last script (init/lib.sh's thimsy_mark): a session
// respawned while an earlier session's rcD still runs watches for it (init, tick).
const std::string kDeferredDoneMark = std::string(bootmarks::kDir) + "/" + bootmarks::kDeferredDone;
// rcD's start breadcrumb, stamped with the seconds since boot (thimsy_mark's uptime): the give-up
// counts 300 s from it (thimsy/boot_marks.h's kDeferredGiveUpSec).
const std::string kDeferredStartMark = std::string(bootmarks::kDir) + "/" + bootmarks::kDeferredStart;
constexpr const char* kKeyRequest = "sys.thimsy.session.request";
constexpr const char* kKeyDone = "sys.thimsy.session.done";
constexpr const char* kKeyTaken = "sys.thimsy.session.taken";
constexpr const char* kKeyPaddRequest = padd::kPaddRequestKey;
constexpr const char* kKeyPowerctl = "sys.powerctl";
constexpr const char* kKeyScrapeRun = "sys.gammaos.nano.scrape_run";
// Android init's state of the scrape service, which Nano reads (nanoscraper::kServiceProp) to tell a
// running scrape from one that died and to wait for the last scraper to exit before it starts the
// next. The session is the scraper's init on Linux, so it keeps the key: "running" from the spawn,
// "stopped" from the exit (and at start, so a respawned session leaves no stale "running").
constexpr const char* kKeyNanoCrashes = "sys.thimsy.nano.crashes";   // since the boot, for the Update module
constexpr const char* kKeyScrapeSvc = "init.svc.gammaos-nano-scrape";
constexpr const char* kKeyGamePid = "sys.thimsy.game.pid";
// Nano's "an app is in front" state: Android's framework sets and clears these; on Linux Nano's
// launcher sets app_launched when it takes a launch, and the session clears both (clearAppState).
constexpr const char* kKeyAppLaunched = "sys.gammaos.nano.app_launched";
constexpr const char* kKeyAppDrawn = "sys.gammaos.nano.app_drawn";
// Nano's now-playing state (nano/NanoMenuMedia.cpp nanoPublishMediaState), which thimsy-btagent's
// media bridge shows a Bluetooth remote. Nano writes them; the session resets them when Nano is gone
// (clearNanoState).
constexpr const char* kKeyMediaState = "sys.gammaos.nano.media.state";
constexpr const char* kKeyMediaKind = "sys.gammaos.nano.media.kind";
constexpr const char* kKeyVolumesSerial = "sys.thimsy.volumes.serial";
constexpr const char* kKeyHudVolume = "sys.thimsy.hud.volume";
// The brightness twin (parity-08): the new level (1-255, Nano's scale) after a brightness step,
// for the parked overlay's bar over a game.
constexpr const char* kKeyHudBrightness = "sys.thimsy.hud.brightness";
// Each kind's step count, written after its level at every step (parity-08): a step at a limit
// rewrites the same level, which the store does not count as a change in another process, so the
// count is what tells Nano a step happened (Nano's platform/linux/HudKeys.h reads it).
constexpr const char* kKeyHudVolumeSteps = "sys.thimsy.hud.volume.n";
constexpr const char* kKeyHudBrightnessSteps = "sys.thimsy.hud.brightness.n";
constexpr const char* kKeyPowerLong = "sys.thimsy.key.power_long";
// SESSION-POWER (DECISIONS.md CU-SESSION-POWER).
// Set first by every shutdown the session runs (OA-17), before the game is closed.
constexpr const char* kKeyShutdownStarted = "sys.thimsy.shutdown_started";
// Which end it is, for Nano's words: "1" a restart, "0" a power-off. Written before the flag above.
constexpr const char* kKeyShutdownRestart = "sys.thimsy.shutdown_restart";
// Nano's own flag, which its shutdown sets before it saves and closes a game: a shutdown under way.
constexpr const char* kKeyNanoShutdownStarted = "sys.gammaos.shutdown_started";
// thimsy-padd's function button state (PADD-CHORDS, C-9b): "1" while held.
constexpr const char* kKeyPaddFn = "sys.thimsy.padd.fn";
// Written with a new value at each Volume press the session uses as brightness: padd then counts
// the function button as used in a chord (no Quick Menu on release, no hold to quit; PADD-CHORDS'
// chords.inc, CU-PADD-CHORDS-4). A running count, carried on from the key's last value.
constexpr const char* kKeyPaddFnUsed = "sys.thimsy.padd.fn_used";
// The Quick Menu raised over a game (padd mirrors it, overlay.md 4.2): Nano's menu is in front.
constexpr const char* kKeyShowOverlay = "sys.gammaos.nano.show_overlay";
// "1" while the device sleeps without a suspend (holdScreenOff), "0" once it wakes: Nano runs on
// meanwhile, and stops taking input and drawing on it (nano's Power::heldDark).
constexpr const char* kKeyPowerHeld = "sys.thimsy.power.held";
// "1" once a lit wake has let the game run (execStep); padd's kGameWokenKey.
constexpr const char* kKeyGameWoken = "sys.thimsy.game.woken";
// Nano's brightness record (1-255), which its own brightness bar reads and writes.
constexpr const char* kKeyNanoBrightness = "persist.gammaos.nano.brightness";
// The index and range Nano's volume bar reads (Y-2b), as PhoneWindowManager publishes them.
constexpr const char* kKeyNanoVolume = "persist.gammaos.nano.volume";
constexpr const char* kKeyNanoVolmax = "persist.gammaos.nano.volmax";
// The volume and brightness keys persist this long after the last press or repeat (flushPersist).
constexpr Ms kPersistRestMs = 1000;
// The longest the orderly shutdown waits for the game to end: the quit's SIGKILL comes at 3 s.
constexpr Ms kGameCloseWaitMs = 4000;
// For rcK (CU-SHUTDOWN): "poweroff" or "reboot", and when it was asked for and when nothing was open any
// more, in /proc/uptime's seconds. With it rcK ends the device itself, without init's own two waits of
// 1 s, and says how long each step took. In boot/, root's own folder.
constexpr const char* kShutdownFile = "/run/thimsy/boot/shutdown";
// How long Nano has to end after its SIGTERM when the session stops.
constexpr int kNanoEndMs = 2000;
// Fake hardware: where the emergency power-off is recorded instead of done.
constexpr const char* kEmergencyMarker = "/run/thimsy/session/emergency";

enum Tag : uint64_t { kTagSignal = 1, kTagInotify, kTagUevent, kTagEvdev, kTagPaddPidfd, kTagGamePidfd, kTagModuleFd };
uint64_t tag(Tag t, int fd) { return (static_cast<uint64_t>(t) << 32) | static_cast<uint32_t>(fd); }

Ms monoNow() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// Milliseconds of CLOCK_BOOTTIME, which goes on counting through a suspend, as Nano's give-up
// for the deferred services and init/lib.sh's breadcrumbs (/proc/uptime) count. Every
// clock_gettime on it is checked; on a kernel without it (none the image runs) the monotonic
// clock, consistently, so a deadline set on one is only ever compared with the same clock.
Ms bootNow() {
    static const bool haveBoot = [] {
        struct timespec probe;
        return clock_gettime(CLOCK_BOOTTIME, &probe) == 0;
    }();
    struct timespec ts;
    if (!haveBoot || clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return monoNow();
    return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

std::string baseName(const std::string& p) {
    size_t s = p.rfind('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

// Whether a child has ended; reap() still collects it.
bool childEnded(pid_t pid) {
    siginfo_t si;
    memset(&si, 0, sizeof si);
    return waitid(P_PID, static_cast<id_t>(pid), &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid == pid;
}

// Ends a drive's check (its process group) and sees it gone, 2 s at most: the next step may check or
// mount the same device again, never under a check that still writes to it. False when it has not
// ended (it waits for a card that does not answer).
bool stopCheck(pid_t pid) {
    for (int sig : {SIGTERM, SIGKILL}) {
        kill(-pid, sig);
        for (int i = 0; i < 100; ++i) {
            if (childEnded(pid)) return true;
            usleep(10000);
        }
    }
    return false;
}

Ownership ownershipFor(NanoAccess a) {
    switch (a) {
        case NanoAccess::Owned: return Ownership::Nano;
        case NanoAccess::Idmapped: return Ownership::Idmapped;
        case NanoAccess::ReadOnly: return Ownership::NeedsDecision;
        case NanoAccess::FsError: return Ownership::FsError;
    }
    return Ownership::NeedsDecision;
}

// The session is also what its modules see of it (core/Module.h, Services).
class Session : public Services {
 public:
    explicit Session(const Options& o)
        : opts_(o), sysfs_(o.root), evdev_(sysfs_, o.fakeHw), modules_(makeModules()) {
        PolicyConfig pc;
        pc.mediaRwDir = "/mnt/media_rw";
        pc.nanoRunsAsNano = kNanoRunsAsNano;
        vols_ = VolumeManager(pc);
        // The stage's ladder when a module takes the close (the Launch module, STAGE-2), else the
        // game's group signalled here (pgid 0: none in front). Returns how long the shutdown waits for
        // the game and every parked launch.
        closeGame_ = [this](int pgid) -> Ms {
            bool running = false;
            const Ms wait = modules_.closeGame(/*now=*/false, &running);
            if (running) return wait;
            // No stage closes the running game (a parked launch's wait may still be longer).
            runSup(sup_.quitGame(monoNow(), pgid));   // nothing for no game
            return std::max(wait, kGameCloseWaitMs);
        };
    }
    ~Session() override;

    bool init();
    int loop();

    // Services, for the modules.
    ConfigStore& store() override { return *store_; }
    Ms now() const override { return monoNow(); }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return opts_.fakeHw; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override;
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override;
    void log(const std::string& msg) override;
    void kmsg(const std::string& msg) override;
    void request(const std::string& body) override;
    void answer(const Request& r, const std::string& result) override;
    int gamePgid() const override;
    bool nanoRunning() const override { return sup_.nanoRunning(); }
    void dozeReasonsChanged() override;
    bool lidClosed() const override { return keys_.lidClosed(); }
    Env gameEnvironment(const GameInfo& game) override;
    std::vector<std::string> gpuEnvironment() const override { return gpuEnv_; }
    std::string holdNanoForLaunch() override;
    void cancelLaunch() override;
    bool killNano() override;
    void launchEnded() override;
    bool watchFd(int fd, bool priorityOnly = false) override;
    void unwatchFd(int fd) override;
    void launchJail(std::vector<std::string>* mask, std::vector<std::string>* dirs) override;
    bool giveNanoLog(const std::string& name) override;
    void portRuns(bool on) override;
    void wakeScreen(const std::string& why) override;
    void keepScreenOff(const std::string& why) override;
    bool screenKeptOff() const override { return screenDark_ || keepDark_; }
    bool powerPressed() override;

 private:
    enum class Role { Nano, Padd, Scrape, Fsck, NtfsMount, Deferred, Tool, Module };
    struct Child {
        Role role;
        int job;
    };

    std::string P(const std::string& abs) const { return opts_.root + abs; }
    std::vector<std::string> childEnv() const;

    void loadDeviceFacts();
    void loadGpuEnv();
    void waitForGpu();
    std::string chooseAudioCard();
    void loadBootDisk();
    std::vector<std::string> jailPlan() const;
    void killOrphanNano();
    void linkHeartbeatDir();
    void killOrphanFsck();
    void checkNanoJail();
    void ownRunDirs();
    bool nanoLogOwner(uid_t* uid, gid_t* gid) const;
    void ownNanoLogs();
    void applyNodePolicy();
    bool applyNodePolicyTo(const std::string& devname, bool quiet);
    bool addFd(int fd, Tag t);
    void delFd(int fd);
    // The evdev nodes (core/InputNodes.h): their owner and mode, and which of them this session reads.
    void updateInputNodes(bool settle);
    // The uevent file of the input device above an event node ("/devices/.../input12/event7").
    std::map<std::string, std::string> inputDeviceOf(const std::string& eventDevpath) const;
    void tellPrograms(const std::string& msg);   // core/InputRepeater.h; "" sends nothing
    void readInputList();
    void registerEvdev();
    void adoptMounts();
    bool saveKeptReadOnly();
    void coldplug();

    void runSup(const std::vector<SupAction>& acts);
    void runVol(const std::vector<VolAction>& acts);
    bool loadNtfs(std::string* err);
    ReadOnlyWhy whyReadOnly(const std::string& mountPoint) const;
    bool startNtfsMount(const VolAction& a, std::string* err);
    int ntfsMountChild(const VolAction& a);
    bool ntfsMountUnderWay(const std::string& mountPoint) const;
    void ntfsMountEnded(int job, int status);
    void mountDone(const VolAction& a, bool ok, std::string err, Ownership own, ReadOnlyWhy why);
    bool deviceHeld(const std::string& dev);
    void publishVolumes();
    void onKeyEvents(const std::vector<KeyEvent>& events);
    void onKeyActions(const std::vector<KeyAction>& acts);
    void handleUevent(const Uevent& ev);
    void drainUevents();   // every uevent waiting now, handled (reap's deferred-done key)
    void drivesAnnounced();   // D10cards has run, or this session scanned: kKeyDrivesScanned, when it holds
    void setDeferredDone();   // rcD's end, or no rcD to wait for: both keys
    void drainStore();     // every property change waiting now, handled (reap's Nano, asking before it exits)
    void handleBlock(const std::string& name, const Uevent* ev);
    void onPropChanged(const std::string& key);
    void takeRequest(const std::string& v);
    void takePaddRequests();
    void handleRequest(const Request& r, bool wantsAnswer);
    void reap();
    void onSignal();
    void tick();

    int gamePid() const;
    void gameEnded(Ms now);
    void clearAppState(const char* why);
    void notePendingLaunch(pid_t nano, bool crashed, bool wroteCore);
    void clearNanoState(const char* why);
    std::vector<std::string> nanoEnvironment();
    void addProxyEnvironment(Env& env);
    void startModules();
    void watchPersistFile();
    void doSleep();
    std::string dozeHeldBy();
    SleepContext sleepContext();
    void runSleep(const SleepPlan& plan);
    void suspend(const Step& s);
    std::string wantedUp();
    void stayDark(const SleepPlan& plan);
    bool powerSinceSleep(bool* known);
    void wakeFromDoze();
    void finishDoze();
    void finishDozeIfFree();
    void holdScreenOff(const SleepPlan& plan);
    void wakeAfterACrash();
    void execStep(const Step& s);
    bool volumeKeysCount() const;
    void stepVolume(int dir);
    void setVolumeLevel(int percent);
    VolumeOutput volumeOutputNow() const;
    void followVolumeOutput(bool apply);
    void applyVolume();
    void setMixerLevel(VolumeOutput out, int level);
    void volumeAfterRestore(bool deferredOver);
    void writeVolumeMirror();
    void stepBrightnessKey(int dir);
    void writeHudStep(const char* levelKey, const char* stepsKey, int level);
    void flushPersist(Ms now, bool all);
    std::string setBrightness(int percent);
    void power(Verb v, const std::string& why = "requested");
    void finishShutdown();
    void askInitToEnd(const std::string& why);
    void forceShutdown();
    bool shutdownUnderway();
    void runPowerWatch(Ms now);
    pid_t spawnChild(SpawnSpec spec, Role role, int job = 0);
    // Nano's user, groups and limits from the root's /etc/group, a missing group logged for `who`.
    UserCreds nanoCredsLogged(const std::string& who);

    Options opts_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    KeyMachine keys_;
    Supervisor sup_;
    PendingLaunch launchAgain_;   // what the Nano that crashed last had queued, until the next one starts
    bool homeAsked_ = false;      // restart-nano: the next Nano is the home, whatever this one has queued
    VolumeManager vols_;
    RequestFilter reqFilter_;
    std::string lastRequest_;   // the last line of the request key as it was read (newRequests)
    std::string lastPaddRequest_;   // the same of padd's
    Evdev evdev_;
    std::unique_ptr<UeventSource> uevents_;
    std::unique_ptr<UeventSink> udevSink_;   // null when it could not be opened
    InputRepeater repeater_;
    // The device-node policy (core/NodePolicy.h): /etc/mdev.d's rules and the root's accounts.
    std::vector<NodeRule> nodeRules_;
    Accounts accounts_;
    InputNodes inputNodes_;
    bool inputDirOurs_ = false;   // /run/thimsy/input is root's own, so padd's list in it counts
    int inputWd_ = -1;
    std::unique_ptr<Mounter> mounter_;

    int epfd_ = -1;
    int sigfd_ = -1;
    int inofd_ = -1;
    std::set<int> evdevFds_;
    int paddPidfd_ = -1;
    pid_t paddPid_ = 0;   // for gamePid's owner check
    int gamePidfd_ = -1;
    int gamePollPid_ = 0;
    int gameWatchPid_ = 0;   // the game Nano left running (WatchGame), until it ends
    Ms gamePollAt_ = kNever;
    // A respawned session waiting for an earlier session's rcD to finish (kDeferredDoneMark):
    // when to look again (CLOCK_MONOTONIC, the loop's clock), and when to give up: 300 s after
    // deferred-start, as Nano's own give-up counts it (core/DeferredWatch.h), so past that the
    // key must not hold its seeding up either. The give-up is an instant of CLOCK_BOOTTIME
    // (bootNow), as Nano's is, so a suspend during the wait does not move it later. From the
    // respawn only when the breadcrumb holds no stamp.
    Ms deferredWatchAt_ = kNever;
    Ms deferredGiveUpBoot_ = kNever;
    int logFd_ = -1;

    std::map<pid_t, Child> children_;
    std::map<int, pid_t> fsckPids_;
    std::map<int, std::string> fsckPidFiles_;   // job -> its file under kFsckDir
    std::map<std::string, pid_t> stuckChecks_;  // by device: a check that did not end when stopped
    struct NtfsMount {
        VolAction action;
        int answer = -1;   // the reading end of the pipe the child says on how it went
    };
    std::map<int, NtfsMount> ntfsMounts_;       // by job: the children that mount an NTFS drive
    std::vector<VolAction> ntfsWaiting_;         // mounts that wait for a late one at the same place to end
    std::vector<std::string> nanoJail_;          // the eMMC nodes masked in the running Nano's namespace
    bool rootShared_ = false;                    // "/" was made shared: Nano's namespace sees later mounts
    bool jailRestartPending_ = false;            // checkNanoJail asked for a restart that has not spawned yet
    BootDisk boot_;
    std::string family_;
    std::string memSleepPref_;
    std::vector<std::string> gpuEnv_;   // gpu.json's "env", for Nano, the games and the stage (its overlay)
    // device.json's sound cards: the built-in one (the volume keys' mixer) and the HDMI one, which
    // External Display > Audio Output may give Nano instead (core/AudioRoute.h).
    AudioCards audioCards_;
    KeyConfig keyConfig_;
    int volumeLevel_ = 60;
    Ms persistVolumeAt_ = kNever;
    // The output the level belongs to and the key it is kept in (AUDIO-BT's Multi-Volume,
    // core/AudioRoute.h): persist.thimsy.audio.volume, or .<output> while Multi-Volume is on.
    VolumeOutput volumeOutput_ = VolumeOutput::Speaker;
    std::string volumeKey_ = kKeySharedVolume;
    // Multi-Volume as drainStore last read it, before the modules saw the same change. Never read anew:
    // a switch that Jack has not heard of yet would take the headphones' own level for a new output's.
    bool multiVolume_ = false;
    // Function + Volume's level (C-9b), kept until the keys rest (persistBrightnessAt_); -1: none.
    int pendingBrightness_ = -1;
    Ms persistBrightnessAt_ = kNever;
    uint64_t volumesSerial_ = 0;
    uint64_t powerLongCount_ = 0;
    // The sleep's saved levels: each backlight that was lit and the level the wake gives back.
    std::vector<std::pair<std::string, std::string>> savedBrightness_;
    // SESSION-POWER. The long Power hold (core/PowerWatch.h, OA-17).
    PowerWatch powerWatch_;
    pid_t guardPid_ = 0;                // the forked 60 s guard (a device only)
    bool emergencyDone_ = false;
    // The orderly shutdown waiting for the game to end (power()), and the verb it ends in.
    Verb shutdownVerb_ = Verb::PowerOff;
    bool shutdownWaiting_ = false;
    Ms shutdownWaitUntil_ = kNever;
    Ms shutdownPollAt_ = kNever;
    Ms shutdownAskedBoot_ = kNever;     // bootNow() at its first step
    pid_t shutdownToolPid_ = 0;         // BusyBox poweroff or reboot, while it runs
    // The "close game" hook point of the shutdown (OA-17): the stage's ladder through the modules
    // (STAGE-2, W40-D1), the parked launches' too; with no stage, the game's process group gets
    // SIGCONT and SIGTERM, and SIGKILL 3 s later. Returns how long the shutdown waits. It goes on
    // once no launch is open (ModuleHost::launchOpen), not when the game alone has gone: the stage
    // reports how the close ended after that, and the Launch module writes Quick Resume's record from
    // it at the launch's end (parity-07). shutdownWaitUntil_ caps the wait.
    std::function<Ms(int pgid)> closeGame_;
    // The marks of each sleep on the card, on a development image (io/SleepLog.h).
    bool devImage_ = false;
    SleepLog sleepLog_;
    // The note that sends a device whose deep sleep did not wake back to s2idle (every image).
    DeepSleepGuard deepSleep_;
    // Function + Volume (C-9b): the brightness step (device.json power.brightness_steps).
    int brightnessStep_ = kAndroidBrightnessStep;
    // A wake kept dark (PlugWake, Services::keepScreenOff): keepDark_ while the wake runs,
    // screenDark_ while the backlight stays off with savedBrightness_ kept, sleepAgain_ until the
    // device sleeps again.
    bool keepDark_ = false;
    bool screenDark_ = false;
    bool sleepAgain_ = false;
    Ms sleepAt_ = 0;                    // when the sleep that turned the screen off began
    std::vector<KeyEvent> heldKeys_;    // read, and still to be handled by the loop (powerPressed)
    bool powerSeen_ = false;            // powerSinceSleep found a press since the last runSleep began
    bool deepNow_ = false;              // this sleep's mem_sleep is deep
    bool sleptDeep_ = false;            // and the kernel did not refuse it
    bool gaveUp_ = false;               // it refused every try, and nobody wants the device up
    bool powerAtSleep_ = false;         // outside power as this sleep began
    bool quit_ = false;
    bool sleeping_ = false;
    // A sleep asked for while the scraper runs (W37-screen, SleepPlan.h's doze): the screen is off
    // and the game stopped, and the device suspends once the scraper exits, or the power key wakes it.
    bool dozing_ = false;
    Ms dozeAt_ = 0;                 // when the doze began
    std::vector<Step> dozeWake_;    // the doze's wake, for the power key
    bool dozeCheck_ = false;        // what held the doze has changed: tick() looks who still holds it
    // The doze is the whole sleep of a device that must not suspend (power.mem_sleep "none",
    // SleepPlan.h): nothing ends it but a wake.
    bool holding_ = false;
    bool parked_ = false;   // a doze set sys.thimsy.power.held (Module::dozeParksNano)

    // Session modules (core/Module.h; src/modules/). Declared last: built after evdev_, destroyed
    // first.
    json::Value device_;                    // device.json, for the modules
    int persistWd_ = -1;                    // the persist file's directory, watched while a module needs it
    std::map<pid_t, ExitFn> moduleExits_;   // the modules' children
    ModuleHost modules_;
};

Session::~Session() {
    for (int fd : {epfd_, sigfd_, inofd_, paddPidfd_, gamePidfd_, logFd_}) {
        if (fd >= 0) close(fd);
    }
}

std::string Session::tool(const std::string& nameOrPath) const {
    if (!opts_.toolDir.empty()) {
        std::string t = opts_.toolDir + "/" + baseName(nameOrPath);
        if (access(t.c_str(), X_OK) == 0) return t;
    }
    if (!nameOrPath.empty() && nameOrPath[0] == '/') return P(nameOrPath);
    return nameOrPath;
}

std::vector<std::string> Session::childEnv() const {
    std::vector<std::string> env;
    if (!opts_.root.empty()) env.push_back("THIMSY_ROOT=" + opts_.root);
    if (!opts_.toolDir.empty()) env.push_back("THIMSY_TOOLDIR=" + opts_.toolDir);
    return env;
}

void Session::log(const std::string& msg) {
    Ms t = monoNow();
    char head[32];
    snprintf(head, sizeof head, "%lld.%03lld ", static_cast<long long>(t / 1000), static_cast<long long>(t % 1000));
    std::string line = head + msg + "\n";
    if (logFd_ >= 0) {
        ssize_t n = write(logFd_, line.data(), line.size());
        (void)n;
    }
    if (opts_.verbose) {
        ssize_t n = write(2, line.data(), line.size());
        (void)n;
    }
}

void Session::kmsg(const std::string& msg) {
    log(msg);
    int fd = open(P("/dev/kmsg").c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
    if (fd < 0) return;
    std::string line = "thimsy-session: " + msg + "\n";
    ssize_t n = write(fd, line.data(), line.size());
    (void)n;
    close(fd);
}

UserCreds Session::nanoCredsLogged(const std::string& who) {
    std::vector<std::string> missing;
    UserCreds c = nanoCreds(readAccounts(opts_.root), nanoGroupNames(), kNanoLimits, &missing);
    for (const std::string& g : missing) log("no group " + g + " in /etc/group: " + who + " runs without it");
    return c;
}

pid_t Session::spawnChild(SpawnSpec spec, Role role, int job) {
    std::vector<std::string> env = childEnv();
    spec.env.insert(spec.env.end(), env.begin(), env.end());
    std::string err;
    // The free function (io/Proc.h); Session::spawn is the modules' (Services).
    pid_t pid = session::spawn(spec, &err);
    if (pid > 0) {
        children_[pid] = Child{role, job};
    } else {
        log("cannot start " + (spec.argv.empty() ? std::string("(nothing)") : spec.argv[0]) + ": " + err);
    }
    return pid;
}

pid_t Session::spawn(SpawnSpec spec, ExitFn onExit) {
    if (spec.argv.empty()) {
        log("a module asked to start nothing");
        return -1;
    }
    if (spec.logFile.empty()) spec.logFile = P(std::string(kLogDir) + "/session-tools.log");
    pid_t pid = spawnChild(std::move(spec), Role::Module);
    if (pid > 0 && onExit) moduleExits_[pid] = std::move(onExit);
    return pid;
}

void Session::request(const std::string& body) {
    Request r;
    std::string err;
    if (!parseRequest(body, &r, &err, &modules_.verbs())) {
        log("a module's request '" + body + "' refused: " + err);
        return;
    }
    handleRequest(r, false);
}

void Session::answer(const Request& r, const std::string& result) {
    if (r.wantsAnswer) store_->set(kKeyDone, doneValue(r, result));
}

// The GPU pack's environment, then the modules' contributions, then the Wi-Fi network's proxy.
// SESSION-LAUNCH's Launch module adds overlay.md 4.2's variables; ALSA_CARD comes only from a module
// (AUDIO-ROUTE's AudioCard).
Env Session::gameEnvironment(const GameInfo& game) {
    Env env;
    for (const std::string& kv : gpuEnv_) env.setEntry(kv);
    modules_.gameEnvironment(game, env);
    addProxyEnvironment(env);
    return env;
}

// persist.thimsy.net.proxy, read now, as the proxy variables (NanoProxyKey.h; CU-W40-D15-1). A
// program started by the session reads them once, so one started before a network change keeps the
// old proxy until it is started again; Nano's own fetches read the key at each fetch instead.
void Session::addProxyEnvironment(Env& env) {
    for (const auto& kv : android::netproxy::environmentFor(store_->get(android::netproxy::kProxyKey))) {
        env.set(kv.first, kv.second);
    }
}

// Nano's environment: the GPU pack's, the modules' contributions, then the session's ALSA_CARD
// (Sound card, session.md) unless a module set one, which wins. The card is chosen after the modules
// have run: the DisplayRoute module publishes the docked keys there for this Nano (CU-DISP-OUT-6), and
// the card reads sys.thimsy.display.docked.
std::vector<std::string> Session::nanoEnvironment() {
    Env env;
    for (const std::string& kv : gpuEnv_) env.setEntry(kv);
    for (const std::string& kv : nanoHomeEnvironment(opts_.root)) env.setEntry(kv);
    env.unset("ALSA_CARD");   // the session's choice, not the GPU pack's
    modules_.nanoEnvironment(env);
    const bool moduleCard = env.has("ALSA_CARD");
    const std::string card = chooseAudioCard();
    if (!moduleCard) env.set("ALSA_CARD", card);
    if (env.get("ALSA_CARD") != card) log("a module set Nano's ALSA_CARD to '" + env.get("ALSA_CARD") + "'");
    return env.entries();
}

// Only noted here: the rest of the sleep suspends, and the module that calls this is one of several that
// hear the same event. Suspended inside the call, the modules after it would hear of it only after the
// wake: an unplug that lets the docked doze go (Doze) must reach PlugWake first, which holds the doze
// for its 10 s look. tick() finishes the doze.
void Session::dozeReasonsChanged() {
    if (dozing_) dozeCheck_ = true;
}

// SESSION-LAUNCH's Launch module (core/Supervisor.h, "launch"): Nano is held while the session's own
// launch runs, and started again when it ends.
std::string Session::holdNanoForLaunch() {
    if (sup_.shuttingDown()) return "shutting down";
    if (sup_.launchPending() || sup_.launchActive()) return "a launch is already starting or running";
    if (sup_.waitingForGame()) return "a game Nano started is still running";
    runSup(sup_.launchRequested(monoNow()));
    return "";
}

void Session::cancelLaunch() { sup_.cancelLaunch(); }

bool Session::killNano() {
    const pid_t pid = sup_.nanoPid();
    if (pid <= 1) return true;
    std::string status;
    if (readFile("/proc/" + std::to_string(pid) + "/status", &status) && writingCore(status)) return false;
    kill(-pid, SIGKILL);
    return true;
}

void Session::launchEnded() {
    clearAppState("the launch ended");
    runSup(sup_.launchEnded(monoNow()));
}

bool Session::watchFd(int fd, bool priorityOnly) {
    if (epfd_ < 0 || fd < 0) return false;
    struct epoll_event e;
    memset(&e, 0, sizeof e);
    e.events = priorityOnly ? EPOLLPRI : EPOLLIN;   // hang-up and error are always told
    e.data.u64 = tag(kTagModuleFd, fd);
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &e) == 0) return true;
    log("cannot watch a module's descriptor " + std::to_string(fd) + ": " + strerror(errno));
    return false;
}

void Session::unwatchFd(int fd) {
    if (epfd_ >= 0 && fd >= 0) delFd(fd);
}

// A launch's stage and game get Nano's jail (NanoJail.h): before the session forked them, Nano did,
// and they inherited its namespace. Fake hardware applies none, as for Nano.
void Session::launchJail(std::vector<std::string>* mask, std::vector<std::string>* dirs) {
    if (opts_.fakeHw) return;
    *mask = jailPlan();
    *dirs = jailDirsFor(rootShared_, !mask->empty());
}

// A module's plug change (PlugWake) or the request "wake" (Doze): a doze ends with the screen on.
// A Power press under way belongs to this wake, as the press that resumed a suspended device does
// (KeyMachine::noteResumed): Nano's home wakes its own sleep loop on Power's press and asks for
// "wake" (sys.gammaos.nano.dowake) before the release comes, and the release's sleep would
// otherwise doze the device again at once.
void Session::wakeScreen(const std::string& why) {
    if (!dozing_) return;
    log("doze: " + why + " wakes the screen");
    wakeFromDoze();
    keys_.noteResumed(monoNow());
}

// From a wake step before the backlight comes back: this wake stays dark, and the device sleeps
// again once it is over (sleepAgain_, in tick()).
void Session::keepScreenOff(const std::string& why) {
    if (!sleeping_) {
        log("keep the screen off asked outside a wake (" + why + "): nothing done");
        return;
    }
    if (!keepDark_) log("wake: the screen stays off (" + why + ")");
    keepDark_ = true;
}

// The press itself, from the key's own device: the kernel hands it over before it counts a charger's
// interrupt that came with it (rk808's regmap-irq takes the RK817's PWRON_FALL before PLUG_IN and
// PLUG_OUT), and a press that comes later is found by the next look. What is read here is handled by
// the loop as usual. A press the loop took itself during a dark doze is still down in keys_. True when
// no device can tell.
bool Session::powerPressed() {
    if (!sleeping_ && !screenDark_) return true;   // not in a suspend's wake
    // The dark doze's tap whose release is still to come. While the screen is lit the flag may be older
    // than the sleep; every wake clears it.
    if (screenDark_ && keys_.powerHeld()) {
        powerSeen_ = true;              // noteResumed forgets the press, and the wake's own look comes after
        keys_.noteResumed(monoNow());   // its release is no new sleep
    }
    bool known = false;
    return powerSinceSleep(&known) || !known;
}

// A press of Power since the sleep turned the screen off. known: a device could tell.
bool Session::powerSinceSleep(bool* known) {
    if (powerSeen_) return true;
    for (int fd : evdev_.fds()) {   // the lid's too (wantedUp)
        // One that went away: the loop closes it.
        if (evdev_.read(fd, monoNow(), &heldKeys_) && evdev_.hasPower(fd)) *known = true;
    }
    for (const KeyEvent& ev : heldKeys_) {
        if (ev.type != EV_KEY || ev.code != KEY_POWER || ev.value != 1 || ev.time < sleepAt_) continue;
        keys_.noteResumed(monoNow());   // it wakes the screen: its release is no new sleep
        powerSeen_ = true;
        return true;
    }
    return false;
}

// Before Nano starts, so their environment contributions reach the first Nano. A module's start must
// be quick (core/Module.h).
void Session::startModules() {
    modules_.start(*this);
    std::string list;
    for (const std::string& n : modules_.names()) list += " " + n;
    log("modules:" + (list.empty() ? std::string(" none") : list));
    for (const std::string& v : modules_.verbs().prefixes()) log("module verb " + v);
    watchPersistFile();
}

// persist.* keys live in one file, not in the run directory the session watches. Only a module
// watching one makes the session watch that file's directory too (IN_MOVED_TO: the store replaces
// the file atomically).
void Session::watchPersistFile() {
    if (!modules_.watchesPersistKeys() || inofd_ < 0) return;
    std::string dir = P(kPersistFile);
    dir = dir.substr(0, dir.rfind('/'));
    persistWd_ = inotify_add_watch(inofd_, dir.c_str(), IN_MOVED_TO | IN_CLOSE_WRITE);
    if (persistWd_ < 0) log("cannot watch " + dir + " for the modules' persist keys: " + strerror(errno));
}

void Session::loadDeviceFacts() {
    std::string text;
    json::Value dj;
    if (readFile(P(kDeviceJson), &text)) {
        std::string err;
        if (!json::parse(text, &dj, &err)) log("device.json: " + err);
    }
    device_ = dj;
    memSleepPref_ = dj["power"]["mem_sleep"].asString("");
    devImage_ = store_->get("ro.thimsy.build.type") == "dev";
    sleepLog_.start(sysfs_, devImage_);
    const std::string deep =
        deepSleep_.start(sysfs_, store_->get("ro.thimsy.build.version") + " " + store_->get("ro.thimsy.build.date.utc"),
                         opts_.fakeHw ? 60000 : kNoteWaitMs);
    if (!deep.empty()) log(deep);
    if (deepSleep_.turnedOff()) store_->set(sleepnotice::kDeepFailedKey, "1");
    audioCards_ = audioCardsFromDevice(dj);
    // The family: S02props' file, else ro.thimsy.family, else the only family on the root.
    std::string f;
    if (sysfs_.readLine("/run/thimsy/family", &f) && !f.empty()) {
        family_ = f;
    } else if (!(f = store_->get("ro.thimsy.family")).empty()) {
        family_ = f;
    } else {
        std::vector<std::string> fams = sysfs_.list("/usr/share/thimsy/family");
        if (fams.size() == 1) family_ = fams.front();
    }
    // The level of the output that plays now (Multi-Volume: its own, else the shared one).
    multiVolume_ = androidBool(store_->get(kKeyMultiVolumeSwitch), false);
    volumeOutput_ = volumeOutputNow();
    volumeKey_ = volumeKeyFor(volumeOutput_, multiVolume_);
    volumeLevel_ = volumeLevelFrom(store_->get(volumeKey_), store_->get(kKeySharedVolume), volumeLevel_);
    // Nano's volume bar starts from the level the session keeps (Y-2b).
    writeVolumeMirror();
    // Function + Volume's step (C-9b): device.json's step count, else Android's step.
    const json::Value& steps = dj["power"]["brightness_steps"];
    brightnessStep_ = brightnessStepFor(steps.isInt() ? static_cast<int>(steps.asInt()) : 0);
    // The power chip's own long-press cut-off (a Phase 0 fact per device): at or under the 7 s hold
    // the orderly shutdown never gets its turn.
    const json::Value& cutoff = dj["power"]["pmic_cutoff_ms"];
    if (cutoff.isInt() && cutoff.asInt() > 0 && cutoff.asInt() <= powerWatch_.config().orderlyMs) {
        log("device.json power.pmic_cutoff_ms " + std::to_string(cutoff.asInt()) +
            ": the power chip cuts the power before the 7 s hold's orderly shutdown");
    }
}

// External Display > Audio Output (core/AudioRoute.h): the card for the Nano about to start. The
// AudioCard module (modules/AudioCard.h) chooses again on each change and publishes
// sys.thimsy.audio.card; this choice is Nano's ALSA_CARD at its start. A plug-in or unplug at the
// home starts Nano again (the DisplayRoute module, CU-DISP-OUT-3), so the card follows. The HDMI
// card only while Nano shows on the monitor, Docked (kKeyDisplayDocked, which the DisplayRoute module
// sets) or as Dual Screen's main screen: a TV with no picture gets no sound.
std::string Session::chooseAudioCard() {
    AudioRoute r = chooseAudioRoute(audioCards_, readAudioFacts(*store_, sysfs_, audioCards_));
    log("sound for Nano: card " + r.card + " (" + r.why + ")");
    return r.card;
}

// The GPU pack's environment (core/GpuEnv.h): read once, as the root is read-only.
void Session::loadGpuEnv() {
    std::string text, err;
    std::vector<std::string> skipped;
    if (!readFile(P(kGpuJson), &text)) {
        log("no gpu.json: Nano gets no GPU environment of a pack");
    } else if (!gpuEnvFromJson(text, &gpuEnv_, &err, &skipped)) {
        log(err + ": Nano gets no GPU environment of a pack");
        gpuEnv_.clear();
    }
    struct statvfs st;
    const bool known = statvfs(P(kStorageDir).c_str(), &st) == 0;
    addMesaCacheLimit(known ? static_cast<uint64_t>(st.f_blocks) * st.f_frsize : 0, &gpuEnv_);
    for (const std::string& k : skipped) log("gpu.json: env \"" + k + "\" left out (bad name or value)");
    std::string all;
    for (const std::string& kv : gpuEnv_) all += " " + kv;
    log("GPU environment for Nano:" + (all.empty() ? std::string(" none") : all));
}

// Nano needs the GPU's node, with its group set, when it starts. The driver is usually there by now; one that
// hangs must not keep the home away for good, so the wait ends and Nano says what it finds.
void Session::waitForGpu() {
    struct stat st;
    if (stat(P(kGpuModule).c_str(), &st) != 0) return;   // none is loading: built in, or no such module
    const Ms from = monoNow();
    while (stat(P(kGpuModuleDone).c_str(), &st) != 0) {
        if (monoNow() - from >= kGpuModuleWaitMs) {
            log("the GPU's driver is still loading after " + std::to_string(kGpuModuleWaitMs) + " ms: going on");
            return;
        }
        usleep(2000);
    }
    const Ms waited = monoNow() - from;
    if (waited > 0) log("waited " + std::to_string(waited) + " ms for the GPU's driver");
}

void Session::loadBootDisk() {
    std::map<std::string, std::string> kv = sysfs_.readUevent("/run/thimsy/bootdisk");
    boot_.disk = kv["BOOT_DISK"];
    boot_.emmc = kv["BOOT_EMMC"] == "1";
    if (boot_.disk.empty()) {
        log("no boot disk in /run/thimsy/bootdisk: drives are told apart by partition type only");
    } else {
        log("boot disk " + boot_.disk + (boot_.emmc ? " (eMMC)" : ""));
    }
}

std::vector<std::string> Session::jailPlan() const {
    std::vector<std::string> plan = planJail("/dev", sysfs_.list("/dev"), sysfs_.emmcDisks());
    return plan;
}

// /run/thimsy and its config store, group nano (OA-27; nonroot_nano_plan.md 4.2, L1). S00base sets
// them at boot; set again here for a session started on a /run made without it. /run/thimsy is
// root:nano 1775: Nano's user binds the stage's and the overlay's sockets there and makes the
// updater's folder, and the sticky bit keeps it from removing or renaming what root made (S00base
// also sets fs.protected_regular and fs.protected_fifos to 2, so a root O_CREAT never opens a file
// or FIFO nano made in it). The store's run dir is root:nano 2770: Nano is the store's other
// writer, and new keys take group nano (libthimsy's runKeyMode). Not in a test root, whose user may
// not own group 1000.
void Session::ownRunDirs() {
    if (!opts_.root.empty()) return;
    gid_t nano = kNanoGid;
    if (!accounts_.gid(kNanoName, &nano)) {
        log("no group nano in /etc/group: /run/thimsy stays root's");
        return;
    }
    struct Dir {
        const char* path;
        mode_t mode;
    };
    for (const Dir& d : {Dir{kRunDir, 01775}, Dir{kPropsDir, 02770}}) {
        std::string err;
        if (applyDir(d.path, 0, nano, d.mode, &err) == NodeResult::Failed) log(err);
    }
}

// The log files Nano's programs open themselves, as nano since OA-27's switch (W40-D14c):
// thimsy-stage appends the game's output to game.log and starts the overlay and thimsy-rescue with
// overlay.log and rescue.log, and Nano's log ring renames nano.log at 128 KiB to keep its older half.
// /run/thimsy/log stays root's, 0755: the session opens its own logs there by path with O_CREAT, so
// nano must not be able to put a link in it, and so nano cannot make a file in it either. The
// session makes these four in Nano's own folder, log/nano (0700, nano's), and gives them to nano
// (io/RunPaths.h giveFileIn: no link, no second name). Nano can rename there, so its ring keeps
// the older half (nano.log.1) instead of cutting the file to nothing. Root opens these logs only
// without following a link and without waiting on a FIFO (io/Proc.cpp), so a name a game plants
// in nano's folder is never followed and never hangs a start. In a test root the folder and the
// files are the test's user's (nanoLogOwner), so the E2E runs the same steps.
void Session::ownNanoLogs() {
    uid_t uid;
    gid_t gid;
    if (!nanoLogOwner(&uid, &gid)) return;
    const std::string dir = P(std::string(kLogDir) + "/nano");
    std::string err;
    if (!ownDir(dir, uid, gid, 0700, &err)) {
        log(err);
        return;
    }
    for (const char* name : {"nano.log", "overlay.log", "rescue.log", "game.log"}) giveNanoLog(name);
}

// Who Nano's log folder (log/nano) and its files belong to: nano on a device, where Nano runs as
// nano; in a test root, whose user is not root and runs Nano as itself, that user. False when Nano
// runs as root, with no folder of its own.
bool Session::nanoLogOwner(uid_t* uid, gid_t* gid) const {
    if (!opts_.root.empty()) {
        *uid = geteuid();
        *gid = getegid();
        return true;
    }
    if (!kNanoRunsAsNano) return false;
    *uid = launch::kNanoUid;
    *gid = launch::kNanoGid;
    return true;
}

// One of Nano's logs made again as the folder owner's, just before root opens it for a child it
// starts (Nano's nano.log here, the direct path's game.log in the Launch module). Nano's user can
// remove any name in its own folder at any time, and ownNanoLogs runs only at the session's start:
// root's open with O_CREAT would then make the file root:root 0644, which Nano's log ring could
// no longer open (every line retrying the open, the ring never rotating while the child's output
// grows the file in RAM), and which the next session's giveFileIn would drop as another owner's.
// True when the folder has an owner: the caller sets SpawnSpec::logMustExist, so a name removed
// between this and the child's open gives /dev/null, never a file of root's.
bool Session::giveNanoLog(const std::string& name) {
    uid_t uid;
    gid_t gid;
    if (!nanoLogOwner(&uid, &gid)) return false;
    std::string err;
    if (!giveFileIn(P(std::string(kLogDir) + "/nano"), name, uid, gid, 0644, &err)) log(err);
    return true;
}

// An evdev node by its path under /dev: its rule's owner and mode are core/InputNodes.h's to change.
bool isEventNode(const std::string& devname) { return devname.compare(0, 11, "input/event") == 0; }

// The device-node policy (core/NodePolicy.h): every node /etc/mdev.d names, and every backlight's
// brightness (group nano 0664, which Nano's brightness slider writes once it runs as nano; Nano
// drives every backlight, NanoBacklight.h, and a two-panel device's Control Center each by name).
void Session::applyNodePolicy() {
    int set = 0;
    for (const std::string& name : listDevNodes(P("/dev"))) {
        if (!isEventNode(name)) set += applyNodePolicyTo(name, true) ? 1 : 0;   // updateInputNodes' own
    }
    if (set > 0) log("node policy: " + std::to_string(set) + " nodes set");
    gid_t nano = kNanoGid;
    if (!opts_.root.empty() || !accounts_.gid(kNanoName, &nano)) return;
    for (const std::string& bl : sysfs_.backlights()) {
        std::string err;
        if (applyFile(bl + "/brightness", 0, nano, 0664, &err) == NodeResult::Failed) log(err);
    }
}

// One node (a path under /dev, as a uevent's DEVNAME gives it). True when its owner or mode changed;
// logged unless quiet (the walk counts them instead).
bool Session::applyNodePolicyTo(const std::string& devname, bool quiet) {
    if (nodeRules_.empty() || devname.empty() || devname[0] == '/' || devname.find("..") != std::string::npos) {
        return false;
    }
    std::string why;
    std::optional<NodeAction> a = planNode(nodeRules_, devname, accounts_, &why);
    if (!a) {
        if (!why.empty()) log("node rules: " + why);
        return false;
    }
    if (isEventNode(devname)) {
        gid_t uinput = 0;
        if (!accounts_.gid("uinput", &uinput)) uinput = 0;
        if (!InputNodes::actionFor(inputNodes_.use(baseName(devname)), uinput, &*a)) return false;
    }
    std::string err;
    switch (applyNode(P("/dev"), *a, &err)) {
        case NodeResult::Set:
            if (!quiet) {
                char mode[8];
                snprintf(mode, sizeof mode, "%04o", static_cast<unsigned>(a->mode));
                log("node " + devname + ": " + std::to_string(a->uid) + ":" + std::to_string(a->gid) + " " + mode);
            }
            return true;
        case NodeResult::Failed:
            log("node " + devname + ": " + err);
            return false;
        default:
            return false;
    }
}

// overlay.md 8.1 (D13c): Android's init makes /dev/nano (gammaos-nano.rc); here /dev is devtmpfs,
// so the session links it to a folder on /run every boot. A /dev/nano that is something else is left
// alone and logged: the overlay then has no heartbeat, and from kFirstHeartbeatMs (RescueLinux.h) into a
// game thimsy-rescue answers every Quick Menu request with the CPU menu.
void Session::linkHeartbeatDir() {
    const std::string dir = P(kNanoShmDir);
    // The overlay writes the heartbeat as Nano's user, nano since OA-27's switch (W40-D14c). The
    // folder is nano's from then on, and /run/thimsy lets nano replace a folder it owns, so a session
    // that starts again gives it through its own descriptor (io/RunPaths.h): a link nano left in
    // its place is refused, never followed by a chown.
    if (kNanoRunsAsNano) {
        std::string err;
        if (!ownDir(dir, launch::kNanoUid, launch::kNanoGid, 0755, &err)) log(std::string(kNanoShmDir) + ": " + err);
    } else if (!makeDirs(dir)) {
        log(std::string("cannot make ") + kNanoShmDir + ": " + strerror(errno));
        return;
    }
    const std::string link = P(kNanoShmLink);
    makeDirs(P("/dev"));
    struct stat st;
    if (lstat(link.c_str(), &st) == 0) {
        char target[256];
        const ssize_t n = S_ISLNK(st.st_mode) ? readlink(link.c_str(), target, sizeof target - 1) : -1;
        if (n < 0 || std::string(target, static_cast<size_t>(n)) != kNanoShmDir) {
            log(std::string(kNanoShmLink) + " is not a link to " + kNanoShmDir + ": left as it is");
        }
        return;
    }
    if (symlink(kNanoShmDir, link.c_str()) != 0) log(std::string("link ") + kNanoShmLink + ": " + strerror(errno));
}

void Session::killOrphanNano() {
    pid_t pid = readPidFile(P("/run/thimsy/nano.pid"));
    if (pid <= 1 || !alive(pid)) return;
    if (cmdline(pid).find(baseName(opts_.nanoPath)) == std::string::npos) return;
    log("stopping Nano " + std::to_string(pid) + " left by an earlier session");
    kill(-pid, SIGTERM);
    kill(pid, SIGTERM);
    for (int i = 0; i < 40 && alive(pid); ++i) usleep(50000);
    if (alive(pid)) {
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        for (int i = 0; i < 20 && alive(pid); ++i) usleep(50000);   // the card is free for the next one
    }
}

// A check (fsck) started by an earlier session that died is still writing to its drive, and a
// coldplug here would check or mount that drive again under it (device-safety-4). Each check has a
// pid file; stop every one that still runs, as a clean stop does (SIGTERM to its group), before
// any drive is looked at. The drive is checked again from the start.
void Session::killOrphanFsck() {
    for (const std::string& name : sysfs_.list(kFsckDir)) {
        std::string file = P(std::string(kFsckDir) + "/" + name);
        pid_t pid = readPidFile(file);
        if (pid > 1 && alive(pid) && cmdline(pid).find("fsck") != std::string::npos) {
            log("stopping the check " + std::to_string(pid) + " (" + name + ") left by an earlier session");
            kill(-pid, SIGTERM);
            kill(pid, SIGTERM);
            for (int i = 0; i < 100 && alive(pid); ++i) usleep(50000);
            if (alive(pid)) {
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                for (int i = 0; i < 20 && alive(pid); ++i) usleep(50000);
            }
        }
        unlink(file.c_str());
    }
}

// Nano's mask is planned when it starts. An eMMC whose host controller probes late (after rcS, on a
// deferred regulator or clock) gets its nodes later, and they would be open to Nano and its games
// (security-3). So after every block uevent, and once the uevents are open at start, compare the
// plan with the running Nano's: new eMMC nodes start Nano again, with a plan that masks them.
void Session::checkNanoJail() {
    if (!sup_.nanoRunning() || jailRestartPending_) return;
    std::vector<std::string> added;
    for (const std::string& p : jailPlan()) {
        if (std::find(nanoJail_.begin(), nanoJail_.end(), p) == nanoJail_.end()) added.push_back(p);
    }
    if (added.empty()) return;
    std::string list;
    for (const std::string& p : added) list += (list.empty() ? "" : " ") + p;
    log("eMMC nodes appeared after Nano started (" + list + "): starting Nano again so its namespace masks them");
    kmsg("restarting nano: eMMC nodes appeared after it started");
    jailRestartPending_ = true;
    runSup(sup_.restartNano(monoNow()));   // not homeAsked_: a launch this Nano has queued goes on
}

bool Session::addFd(int fd, Tag t) {
    struct epoll_event e;
    memset(&e, 0, sizeof e);
    e.events = EPOLLIN;
    e.data.u64 = tag(t, fd);
    return epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &e) == 0;
}

void Session::delFd(int fd) { epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, nullptr); }

void Session::readInputList() {
    std::string text, err;
    if (inputDirOurs_ &&
        !readRegularIn(P(thimsy::padd::kInputDir), thimsy::padd::kInputDevicesFile, kInputListMax, &text, &err)) {
        text.clear();   // not written yet: padd has made nothing
    }
    inputNodes_.setListed(thimsy::padd::parseInputDevices(text));
}

// Run for each input uevent, when padd's list changes, when a port starts or has ended, and when a
// device has waited long enough for the list. The nodes come first: nobody but root can open a new one
// until its owner and mode are set here, so none is ever open to a launch before it is decided.
void Session::updateInputNodes(bool settle) {
    readInputList();
    const std::vector<InputNode> nodes = inputNodes(sysfs_);
    std::map<std::string, NodeUse> before;
    for (const InputNode& n : nodes) before[n.event] = inputNodes_.use(n.event);
    inputNodes_.update(nodes, monoNow(), settle);
    for (const InputNode& n : nodes) {
        const NodeUse use = inputNodes_.use(n.event);
        if (use == NodeUse::Foreign && before[n.event] != use) {
            log("input " + n.event + " (" + n.input + ") is the port's own: Nano and the session do not read it");
        }
        applyNodePolicyTo("input/" + n.event, settle);
        if (use != NodeUse::Later) tellPrograms(repeater_.ready("input/" + n.event));
    }
    registerEvdev();
}

std::map<std::string, std::string> Session::inputDeviceOf(const std::string& eventDevpath) const {
    const size_t slash = eventDevpath.rfind('/');
    if (slash == std::string::npos || eventDevpath.find("..") != std::string::npos) return {};
    return sysfs_.readUevent("/sys" + eventDevpath.substr(0, slash) + "/uevent");
}

void Session::tellPrograms(const std::string& msg) {
    std::string err;
    if (msg.empty() || !udevSink_ || udevSink_->send(msg, &err)) return;
    log("telling the programs of " + msg.substr(0, msg.find('\0')) + ": " + err);
}

void Session::portRuns(bool on) {
    inputNodes_.setPortRuns(on);
    updateInputNodes(false);
}

void Session::registerEvdev() {
    evdev_.scan();
    std::vector<int> now = evdev_.fds();
    std::set<int> nowSet(now.begin(), now.end());
    for (int fd : evdevFds_) {
        if (!nowSet.count(fd)) delFd(fd);
    }
    for (int fd : now) {
        // Every one is offered: the scan closes a node that has gone and may open a new one under the
        // same number, which epoll does not have yet. The ones it has are refused (EEXIST).
        if (addFd(fd, kTagEvdev)) log("reading input " + evdev_.nameOf(fd));
    }
    evdevFds_ = nowSet;
}

// mountinfo, not /proc/mounts: its superblock options tell a drive whose filesystem went read-only
// by itself from one the session mounted read-only (W8-IDMAP-16).
void Session::adoptMounts() {
    std::string text;
    if (!readFile(P("/proc/self/mountinfo"), &text)) return;
    const std::vector<MountInfo> mounts = parseMountInfo(text);
    for (size_t i = 0; i < mounts.size(); ++i) {
        const MountInfo& m = mounts[i];
        if (m.mountPoint.compare(0, 9, "/storage/") != 0 || m.source.compare(0, 5, "/dev/") != 0) continue;
        std::string id = m.mountPoint.substr(9);
        if (id.empty() || id.find('/') != std::string::npos) continue;
        if (m.mountPoint == portsfolder::kPortsDir) continue;   // a drive's folder: the PortsFolder module's
        // A mount its device knows nothing of is of a card pulled while no session ran: the card, put
        // in again, is another device. Taken for that card's, it would take saves and lose them.
        if (!opts_.fakeHw && deviceHold(P(m.source)) == DeviceHold::Free) {
            const bool top = std::none_of(mounts.begin() + static_cast<std::ptrdiff_t>(i) + 1, mounts.end(),
                                          [&m](const MountInfo& o) { return o.mountPoint == m.mountPoint; });
            std::string err;
            if (top && mounter_->unmount(P(m.mountPoint), /*lazy=*/true, &err)) {
                unlink(P(std::string(kMediaRwDir) + "/" + id).c_str());
            }
            log(m.source + " at " + m.mountPoint + " is of a card that was pulled" +
                (err.empty() ? "" : "; detaching it failed: " + err));
            continue;
        }
        vols_.adoptMounted(baseName(m.source), id, ownershipOfMount(m.fsType, m.mountOptions, m.superOptions),
                           m.fsType == "ntfs" && superblockTakesNoWrites(m.superOptions) ? whyReadOnly(m.mountPoint)
                                                                                         : ReadOnlyWhy::None);
        log("found " + m.source + " mounted at " + m.mountPoint);
    }
}

// Whenever the set changes: a drive declined, or taken after a decline.
bool Session::saveKeptReadOnly() {
    std::string err;
    const std::string text = keptReadOnlyText(vols_.keptReadOnly());
    if (writeFileAtomic(P(kKeepReadOnlyFile), text, AtomicWriteOptions(), &err)) return true;
    log("cannot save " + std::string(kKeepReadOnlyFile) + ": " + err);
    return false;
}

void Session::coldplug() {
    for (const std::string& name : vols_.coldplugOrder(sysfs_.blockNames())) handleBlock(name, nullptr);
}

bool Session::init() {
    sigset_t mask;
    sigemptyset(&mask);
    for (int s : {SIGCHLD, SIGTERM, SIGINT, SIGHUP}) sigaddset(&mask, s);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    signal(SIGPIPE, SIG_IGN);
    sigfd_ = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    for (const char* d : {kRunDir, kPropsDir, kStateDir, kFsckDir, kLogDir, kMediaRwDir}) makeDirs(P(d));
    accounts_ = readAccounts(opts_.root);
    ownRunDirs();
    linkHeartbeatDir();
    logFd_ = open(P(std::string(kLogDir) + "/session.log").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    log("thimsy-session starting" + std::string(opts_.fakeHw ? " (fake hardware)" : "") +
        (opts_.root.empty() ? "" : ", root " + opts_.root));
    ownNanoLogs();

    ConfigStore::Roots roots;
    roots.persistFile = P(kPersistFile);
    roots.runDir = P(kPropsDir);
    std::string err;
    store_ = ConfigStore::open(roots, &err);
    if (!store_) {
        log("cannot open the config store: " + err);
        return false;
    }
    loadDeviceFacts();
    loadGpuEnv();
    keys_ = KeyMachine(keyConfig_);
    loadBootDisk();
    if (!family_.empty()) log("family " + family_);
    {
        std::vector<std::string> notes;
        nodeRules_ = loadNodeRules(P(kNodeRulesDir), &notes);
        for (const std::string& n : notes) log("node rules: " + n);
    }
    store_->set(kKeyScrapeSvc, "stopped");   // this session runs no scraper yet
    // A shutdown an earlier session of this boot had begun ended with it: left at "1", Nano and the
    // long Power hold would take this session for one that is powering off.
    if (!store_->get(kKeyShutdownStarted).empty()) store_->set(kKeyShutdownStarted, "");
    // What the key holds was an earlier session's to carry out: Nano is not to ask for it again.
    lastRequest_ = lastRequest(store_->get(kKeyRequest));
    store_->set(kKeyTaken, takenValue(lastRequest_));

    epfd_ = epoll_create1(EPOLL_CLOEXEC);
    if (epfd_ < 0 || sigfd_ < 0) {
        log("epoll or signalfd failed");
        return false;
    }
    addFd(sigfd_, kTagSignal);
    inofd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inofd_ < 0 || inotify_add_watch(inofd_, P(kPropsDir).c_str(), IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE) < 0) {
        log("cannot watch the config store: " + std::string(strerror(errno)));
        return false;
    }
    addFd(inofd_, kTagInotify);
    // padd's too: a quit or a command from before this session is not to run now. Read once the key is
    // watched: one written before that would run late, with padd's next one.
    lastPaddRequest_ = lastRequest(store_->get(kKeyPaddRequest));
    wakeAfterACrash();
    startModules();

    if (!opts_.fakeHw) {
        // Mounts made later must reach Nano's namespace, a slave of this one.
        if (mount(nullptr, "/", nullptr, MS_REC | MS_SHARED, nullptr) == 0) {
            rootShared_ = true;
        } else {
            // Without it a namespace of Nano's own would not see drives mounted later, so with no
            // eMMC to mask Nano shares this namespace and the directories stay visible (jailDirsFor).
            kmsg("making / shared failed: " + std::string(strerror(errno)) +
                 "; with no eMMC Nano keeps this namespace and /sys/class/typec and /sys/kernel/config"
                 " are not hidden");
        }
        mounter_ = makeSyscallMounter(P(kPrivateStageDir));
    } else {
        mounter_ = makeCommandMounter(tool("mount"), tool("umount"), P(std::string(kLogDir) + "/mount.log"), childEnv());
    }

    // padd's list of its own devices (core/InputNodes.h). padd runs before the session, so the folder
    // is there; made here only when padd could not start.
    inputDirOurs_ = trustedDir(P(thimsy::padd::kInputDir), /*make=*/true, &err);
    if (inputDirOurs_) {
        inputWd_ = inotify_add_watch(inofd_, P(thimsy::padd::kInputDir).c_str(), IN_MOVED_TO | IN_CLOSE_WRITE);
    }
    if (inputWd_ < 0) {
        log("padd's list of devices is not read (" + (inputDirOurs_ ? std::string(strerror(errno)) : err) +
            "): games' rumble may not work");
    }
    evdev_.setReadable([this](const std::string& node) {
        const NodeUse use = inputNodes_.use(node);
        return use == NodeUse::Read || use == NodeUse::Pad;
    });

    // Nano first: everything else can wait for it. Its nodes' groups before it opens them.
    waitForGpu();
    applyNodePolicy();
    // A launch an earlier session left runs until its module ends it (Launch.cpp's start): a device
    // it may have made is not Nano's until then.
    inputNodes_.setPortRuns(!CgroupTree(P("/sys/fs/cgroup"), opts_.fakeHw).launches().empty());
    updateInputNodes(/*settle=*/true);
    killOrphanNano();
    killOrphanFsck();
    // Before Nano starts, so the staging point's own bind reaches no namespace of Nano's (W8-IDMAP-14).
    if (kNanoRunsAsNano && !mounter_->prepareForNano(&err)) {
        log("no private staging point, so ext2/3/4 drives will not mount: " + err);
    }
    struct stat st;
    bool deferredRan = stat(P(kDeferredMarker).c_str(), &st) == 0;
    if (!deferredRan) {   // rcD has not run this boot (above)
        // Before rcD can run D20sound (core/AudioRoute.h, kKeyVolumeRestore).
        if (multiVolume_ || !store_->get(kKeyVolumeRestore).empty()) {
            store_->set(kKeyVolumeRestore, multiVolume_ ? kRestoreOwn : "");
        }
        store_->set(kKeyDeferredDone, "0");
        store_->set(kKeyDrivesScanned, "0");
    }
    pid_t padd = readPidFile(P("/run/thimsy/padd.pid"));
    // Only when the pid is still padd's ("S01padd" too: its child before the exec). A pid file left
    // by one that died can name another process, and taking that for padd leaves the pad dead.
    bool paddAlive = padd > 1 && alive(padd) && cmdline(padd).find("padd") != std::string::npos;
    if (paddAlive) paddPid_ = padd;
    runSup(sup_.start(monoNow(), deferredRan, paddAlive));
    if (paddAlive) {
        paddPidfd_ = pidfdOpen(padd);
        if (paddPidfd_ >= 0) addFd(paddPidfd_, kTagPaddPidfd);
        log("thimsy-padd runs as " + std::to_string(padd));
    }

    std::string uerr;
    if (opts_.fakeHw) {
        makeDirs(P("/run/fake-hw"));
        uevents_ = openUeventFifo(P("/run/fake-hw/uevent"), &uerr);
        udevSink_ = openTextSink(P("/run/fake-hw/udev"));
    } else {
        uevents_ = openNetlink(&uerr);
        std::string serr;
        udevSink_ = openUdevSink(&serr);
        if (!udevSink_) log("running programs hear of no new input device: " + serr);
    }
    if (uevents_) {
        // The session's own subsystems and the modules' (io/Netlink.h): the rest are dropped unread.
        SubsystemFilter filter(modules_.subsystems());
        filter.add("block");
        filter.add("input");
        for (const std::string& sub : nodeSubsystems()) filter.add(sub);   // the node policy's adds
        uevents_->setFilter(filter);
        addFd(uevents_->fd(), kTagUevent);
        applyNodePolicy();   // a node added between the first walk and the socket
    } else {
        log("no uevents: " + uerr);
    }
    updateInputNodes(/*settle=*/true);
    for (const InputNode& n : inputNodes(sysfs_)) {
        repeater_.present("input/" + n.event, sysfs_.readUevent("/sys/class/input/" + n.event + "/device/uevent"));
    }
    checkNanoJail();   // an eMMC that appeared between Nano's start and the uevent socket

    // The volumes file exists from the start, so Nano can read it at once.
    int64_t serial = 0;
    if (parseInt64(store_->get(kKeyVolumesSerial), &serial) && serial > 0) volumesSerial_ = static_cast<uint64_t>(serial);
    // The config folder is one Nano's user can make names in: the list counts only as a regular
    // file there. A FIFO is not waited on (a plain open held the session's start for good) and a
    // link is not followed (io/RunPaths.h). No file is the usual case and says nothing.
    std::string kept, why;
    struct stat keptSt;
    if (readRegularIn(P(kKeepReadOnlyDir), kKeepReadOnlyName, kKeepReadOnlyMax, &kept, &why)) {
        vols_.setKeptReadOnly(parseKeptReadOnly(kept));
    } else if (lstat(P(kKeepReadOnlyFile).c_str(), &keptSt) == 0) {
        log("keep-read-only not read: " + why);
    }
    adoptMounts();
    publishVolumes();

    if (store_->get(kKeyFirstFrame) == "1") runSup(sup_.firstFrame(monoNow()));
    if (deferredRan) {
        volumeAfterRestore(/*deferredOver=*/false);   // D20sound's word came while no session ran
        // A respawned session: D10cards' coldplug has happened already, so look for drives here.
        log("deferred services ran before this session; scanning drives");
        coldplug();
        struct stat markSt;
        if (stat(P(kDeferredDoneMark).c_str(), &markSt) == 0 || store_->get(kKeyDeferredDone) == "1") {
            // rcD finished before this session (its breadcrumb is there), or an earlier session
            // already said so: it reaped rcD, or rcD could not be started at all and nothing was
            // coming. The scan above is this session's own, and any announcement still queued
            // is read before the key says the list holds it.
            drainUevents();
            setDeferredDone();
        } else {
            // The marker says an earlier session started rcD, not that it finished: on a first
            // boot D60firstboot may not have made the games drive yet, and this scan cannot see
            // a drive that does not exist. The key stays "0" and tick watches for rcD's
            // breadcrumb, then reads the waiting uevents before setting it, as reap does.
            store_->set(kKeyDeferredDone, "0");
            store_->set(kKeyDrivesScanned, "0");
            drivesAnnounced();   // this scan is one
            deferredWatchAt_ = monoNow() + 250;
            // The give-up is Nano's: 300 s after deferred-start's stamp (seconds since boot,
            // CLOCK_BOOTTIME as Nano reads it), not 300 s after this respawn, which could hold
            // the key long past Nano's own seeding. Clamped to [0, 300 s]; no stamp (or one that
            // does not parse), no clock to count from: the respawn's own 300 s, so the watch
            // still ends (core/DeferredWatch.h).
            std::string stamp;
            if (!readFile(P(kDeferredStartMark), &stamp)) stamp.clear();
            const Ms boot = bootNow();
            deferredGiveUpBoot_ = boot + deferredGiveUpInMs(stamp, static_cast<double>(boot) / 1000.0);
            log("deferred services may still be running; waiting for rcD to finish");
        }
    }
    if (opts_.fakeHw) {
        std::string replay;
        if (readFile(P("/run/fake-hw/uevent.replay"), &replay)) {
            std::vector<Uevent> evs;
            parseTextUevents(&replay, &evs, true);
            for (const Uevent& ev : evs) handleUevent(ev);
        }
    }
    kmsg("started");
    return true;
}

void Session::runSup(const std::vector<SupAction>& acts) {
    for (const SupAction& a : acts) {
        Ms now = monoNow();
        switch (a.kind) {
            case SupKind::SpawnNano: {
                // The Nano before this one crashed with a launch queued: this one hands it over and exits
                // (core/LaunchAgain.h). Once, and any other note is stale.
                const PendingLaunch again = launchAgain_.stands(bootNow()) ? launchAgain_ : PendingLaunch();
                launchAgain_ = PendingLaunch();
                homeAsked_ = false;
                if (again.pid <= 0) unlink(P(kPendingLaunchJson).c_str());
                // Nano starts only with no game of its own running (the supervisor holds it until
                // the game ends), so an app_launched left at 1 (a crash, an earlier session) is stale.
                // With a launch to hand over it is not: the keys stay as after a clean exit.
                if (gamePid() == 0 && again.pid <= 0) clearAppState("before Nano starts");
                clearNanoState("before Nano starts");   // left by a Nano an earlier session had
                // Each Nano sets it to 1 at its own first frame (once per process): from 0, the
                // change is seen, and the supervisor knows when this Nano was first on screen.
                if (again.pid <= 0) store_->set(kKeyFirstFrame, "0");
                SpawnSpec s;
                s.argv = {tool(opts_.nanoPath)};
                // The GPU pack's environment (the games Nano starts inherit it), the card
                // /etc/alsa/conf.d/10-thimsy-default.conf's "default" mixes on (the built-in
                // card, or the HDMI card by External Display > Audio Output), and the modules'
                // contributions.
                s.env = nanoEnvironment();
                if (again.pid > 0) s.env.push_back(std::string(kLaunchAgainVar) + "=" + std::to_string(again.pid));
                s.logFile = P(std::string(kLogDir) + "/nano/nano.log");
                s.logMustExist = giveNanoLog("nano.log");   // root never makes it in nano's folder
                std::vector<std::string> plan = jailPlan();
                // A namespace of its own even with no eMMC, so /sys/class/typec is hidden
                // (NanoJail.h), unless "/" could not be made shared (jailDirsFor).
                const std::vector<std::string> dirs =
                    opts_.fakeHw ? jailDirMasks() : jailDirsFor(rootShared_, !plan.empty());
                if (opts_.fakeHw) {
                    std::string text, dirText;
                    for (const std::string& p : plan) text += p + "\n";
                    for (const std::string& d : dirs) dirText += d + "\n";
                    // jail.dirs first: the E2E waits for jail.plan, then reads both.
                    writeFileAtomic(P(std::string(kStateDir) + "/jail.dirs"), dirText, {0644, false});
                    writeFileAtomic(P(std::string(kStateDir) + "/jail.plan"), text, {0644, false});
                } else {
                    // The jail as root, then Nano's user (io/Privileges.h); either failing stops the
                    // start (the child exits 126, and the supervisor's back-off applies).
                    const bool asNano = kNanoRunsAsNano;
                    UserCreds creds = nanoCredsLogged("Nano");
                    std::string corePattern;
                    if (readFile(P("/proc/sys/kernel/core_pattern"), &corePattern)) {
                        const std::string core = nanoCoreFile(s.argv[0]);
                        dropOtherCores(P(kNanoCoreDir), core.substr(core.rfind('/') + 1));
                        struct statvfs disk;
                        struct stat old;
                        long long room = 0;
                        if (statvfs(P(kStorageDir).c_str(), &disk) == 0)
                            room = static_cast<long long>(disk.f_bavail) * static_cast<long long>(disk.f_frsize);
                        if (stat(P(core).c_str(), &old) == 0) room += old.st_blocks * 512LL;
                        creds.limits.coreBytes = nanoCoreBytes(corePattern, room);
                    }
                    s.preExec = [plan, dirs, asNano, creds](std::string* err) {
                        return applyJail(plan, dirs, err) && (!asNano || dropToUser(creds, err));
                    };
                }
                pid_t pid = spawnChild(s, Role::Nano);
                nanoJail_ = plan;
                jailRestartPending_ = false;
                if (pid > 0) {
                    writeFileAtomic(P("/run/thimsy/nano.pid"), std::to_string(pid) + "\n", {0644, false});
                    // The child skips a directory that does not exist (ENOENT), so count those that do.
                    size_t hidden = 0;
                    struct stat dst;
                    for (const std::string& d : dirs) {
                        if (stat(P(d).c_str(), &dst) == 0 && S_ISDIR(dst.st_mode)) hidden++;
                    }
                    kmsg("nano started (" + std::to_string(pid) + ", " + std::to_string(plan.size()) +
                         " eMMC nodes masked, " + std::to_string(hidden) + " directories hidden)");
                }
                runSup(sup_.nanoStarted(now, pid));
                break;
            }
            case SupKind::SpawnPadd: {
                SpawnSpec s;
                s.argv = {tool(opts_.paddPath)};
                s.logFile = P(std::string(kLogDir) + "/padd.log");
                pid_t pid = spawnChild(s, Role::Padd);
                if (pid > 0) {
                    paddPid_ = pid;
                    writeFileAtomic(P("/run/thimsy/padd.pid"), std::to_string(pid) + "\n", {0644, false});
                    log("thimsy-padd started (" + std::to_string(pid) + ")");
                }
                runSup(sup_.paddStarted(now, pid));
                break;
            }
            case SupKind::SpawnScrape: {
                SpawnSpec s;
                s.argv = {tool(opts_.scrapePath)};
                s.logFile = P(std::string(kLogDir) + "/scrape.log");
                s.nice = 10;
                s.oomScoreAdj = 800;
                s.ioprioIdle = true;
                // The same user as Nano (nonroot_nano_plan.md 4.2), without Nano's real-time limits.
                if (kNanoRunsAsNano && !opts_.fakeHw) {
                    UserCreds creds = nanoCredsLogged("the scraper");
                    creds.limits = UserLimits{};
                    s.preExec = [creds](std::string* err) { return dropToUser(creds, err); };
                }
                Env env;
                for (const std::string& kv : nanoHomeEnvironment(opts_.root)) env.setEntry(kv);
                addProxyEnvironment(env);   // its libcurl reads the proxy variables (CU-W40-D15-1)
                s.env = env.entries();
                pid_t pid = spawnChild(s, Role::Scrape);
                if (pid > 0) log("scraper started (" + std::to_string(pid) + ")");
                store_->set(kKeyScrapeSvc, pid > 0 ? "running" : "stopped");
                sup_.scrapeStarted(pid);
                break;
            }
            case SupKind::RunDeferred: {
                writeFileAtomic(P(kDeferredMarker), "1\n", {0644, false});
                SpawnSpec s;
                s.argv = {P("/etc/init.d/rcD"), "start"};
                s.logFile = P(std::string(kLogDir) + "/deferred.log");
                if (spawnChild(s, Role::Deferred) <= 0) {
                    // No rcD will finish: nothing is coming to announce the drives, so a reader
                    // waiting for the first scan must not wait for a reap that never comes.
                    setDeferredDone();
                }
                kmsg("deferred services starting");
                break;
            }
            case SupKind::SignalGroup:
                if (a.pid > 1) {
                    log("signal " + std::to_string(a.sig) + " to group " + std::to_string(a.pid));
                    kill(-a.pid, a.sig);
                }
                break;
            case SupKind::WatchGame: {
                if (gamePidfd_ >= 0) {
                    delFd(gamePidfd_);
                    close(gamePidfd_);
                    gamePidfd_ = -1;
                }
                gamePollPid_ = 0;
                gamePollAt_ = kNever;
                gameWatchPid_ = a.pid;
                log("Nano left game " + std::to_string(a.pid) + " running; it starts again when the game ends");
                gamePidfd_ = pidfdOpen(a.pid);
                if (gamePidfd_ >= 0) {
                    addFd(gamePidfd_, kTagGamePidfd);
                } else if (alive(a.pid)) {
                    gamePollPid_ = a.pid;
                    gamePollAt_ = now + 1000;
                } else {
                    gameEnded(now);
                }
                break;
            }
            case SupKind::BeginLaunch:
                launchAgain_ = PendingLaunch();
                log("Nano has gone: the launch starts");
                modules_.launchReady();
                break;
        }
    }
}

void Session::publishVolumes() {
    std::string err;
    if (!writeFileAtomic(P(kVolumesJson), vols_.toText(), {0644, false}, &err)) {
        log("cannot write volumes.json: " + err);
        return;
    }
    ++volumesSerial_;
    store_->set(kKeyVolumesSerial, std::to_string(volumesSerial_));
}

// Whether the device must be neither checked nor mounted now. A USB card reader stays the same device
// when its card is changed, so a mount of the card before, detached with a game's file still open,
// would be repaired under its feet, or be handed out again as the new card's. Asked again for half a
// second when it is held: a mount just detached takes a moment to end.
bool Session::deviceHeld(const std::string& dev) {
    const auto stuck = stuckChecks_.find(dev);
    if (stuck != stuckChecks_.end()) {
        if (!childEnded(stuck->second)) return true;
        stuckChecks_.erase(stuck);
    }
    for (int i = 0; i < 25; ++i) {
        if (deviceHold(P("/dev/" + dev)) != DeviceHold::Held) return false;
        usleep(20000);
    }
    return true;
}

// The kernel's NTFS driver is a module and is loaded for the first such drive: the kernel cannot load one
// itself here (STATIC_USERMODEHELPER). Only this one name, whatever a drive holds. In the mount's child.
bool Session::loadNtfs(std::string* err) {
    std::string known;
    if (readFile(P("/proc/filesystems"), &known) && known.find("\tntfs\n") != std::string::npos) return true;
    SpawnSpec s;
    s.argv = {tool("modprobe"), "ntfs"};
    s.env = childEnv();
    s.logFile = P(std::string(kLogDir) + "/session-tools.log");
    std::string why;
    const int rc = runWait(s, 10000, &why);
    if (rc == 0) return true;
    *err = "the NTFS driver did not load (" + (why.empty() ? "modprobe " + std::to_string(rc) : why) + ")";
    return false;
}

// Why an NTFS volume mounted there takes no writes. The driver says it in the kernel's log only.
ReadOnlyWhy Session::whyReadOnly(const std::string& mountPoint) const {
    return windowsHibernated(P(mountPoint)) ? ReadOnlyWhy::Hibernated : ReadOnlyWhy::Unclean;
}

// An NTFS drive is mounted by a child. The driver reads and fills the volume's whole journal (64 MB, more on
// some) before mount(2) returns, whenever Windows had the drive last, and nobody can stop it meanwhile: in
// the session itself a slow or damaged drive would hold up the Power key and every hotkey for as long.
bool Session::startNtfsMount(const VolAction& a, std::string* err) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) {
        *err = std::string("pipe: ") + strerror(errno);
        return false;
    }
    SpawnSpec s;
    s.argv = {"thimsy-ntfs-mount"};   // never executed: preExec does the work and ends the child
    s.logFile = P(std::string(kLogDir) + "/session-tools.log");
    const int out = ends[1];
    s.preExec = [this, a, out](std::string*) -> bool {
        dup2(out, 1);
        closeInherited();
        _exit(ntfsMountChild(a));
    };
    const pid_t pid = spawnChild(s, Role::NtfsMount, a.job);
    close(ends[1]);
    if (pid <= 0) {
        close(ends[0]);
        *err = "the mount could not be started";
        return false;
    }
    ntfsMounts_.emplace(a.job, NtfsMount{a, ends[0]});
    return true;
}

// The child: 0 when the drive is mounted. What it writes is why the drive is read-only, or why it is not
// mounted. The session's log and descriptors are closed here.
int Session::ntfsMountChild(const VolAction& a) {
    const std::string mp = P(a.mountPoint);
    std::string say, mountinfo;
    const bool ok = loadNtfs(&say) && mounter_->mount(P("/dev/" + a.dev), mp, a.fs, a.options, &say);
    if (ok) {
        say.clear();
        if (readFile(P("/proc/self/mountinfo"), &mountinfo) &&
            superblockReadOnlyAt(parseMountInfo(mountinfo), a.mountPoint)) {
            say = toString(whyReadOnly(a.mountPoint));
        }
        // The driver counts the free space after the mount, and whoever asks for it waits until it has: not
        // Nano's menu.
        struct statvfs room;
        const int r = statvfs(mp.c_str(), &room);
        (void)r;
    }
    const ssize_t n = write(1, say.data(), std::min<size_t>(say.size(), 1000));
    (void)n;
    return ok ? 0 : 1;
}

// Whether a child still mounts at this place: the drive was pulled and is back, or a clone of it is in.
bool Session::ntfsMountUnderWay(const std::string& mountPoint) const {
    for (const auto& m : ntfsMounts_) {
        if (m.second.action.mountPoint == mountPoint) return true;
    }
    return false;
}

void Session::ntfsMountEnded(int job, int status) {
    const auto it = ntfsMounts_.find(job);
    if (it == ntfsMounts_.end()) return;
    const VolAction a = it->second.action;
    char buf[1024];
    const ssize_t n = read(it->second.answer, buf, sizeof buf);
    std::string say(buf, n > 0 ? static_cast<size_t>(n) : 0);
    close(it->second.answer);
    ntfsMounts_.erase(it);
    const bool ok = exitCodeOf(status) == 0;
    std::string err;
    if (!WIFEXITED(status)) {   // killed (no memory left): perhaps with the mount already made
        mounter_->unmount(P(a.mountPoint), /*lazy=*/true, &err);
        err.clear();
    }
    if (!vols_.mountAwaited(a.dev, job)) {
        // Pulled meanwhile, or changed for another card.
        if (ok) mounter_->unmount(P(a.mountPoint), /*lazy=*/true, &err);
        log("the mount of " + a.dev + " at " + a.mountPoint + " came too late: " +
            (!ok ? "it failed anyway" : err.empty() ? "undone" : "undoing it failed: " + err));
        std::vector<VolAction> next;
        next.swap(ntfsWaiting_);
        for (const VolAction& w : next) {
            if (vols_.mountAwaited(w.dev, w.job)) runVol({w});
        }
        return;
    }
    ReadOnlyWhy why = ReadOnlyWhy::None;
    for (ReadOnlyWhy w : {ReadOnlyWhy::Unclean, ReadOnlyWhy::Hibernated}) {
        if (ok && say == toString(w)) why = w;
    }
    if (why != ReadOnlyWhy::None) log(a.dev + " is read-only: " + say);
    if (!ok) err = say.empty() ? "the mount ended without a word" : say;
    mountDone(a, ok, err, Ownership::None, why);
}

void Session::mountDone(const VolAction& a, bool ok, std::string err, Ownership own, ReadOnlyWhy why) {
    if (ok) {
        std::string link = P(std::string(kMediaRwDir) + "/" + a.id);
        unlink(link.c_str());
        if (symlink(a.mountPoint.c_str(), link.c_str()) != 0) log("link " + link + ": " + strerror(errno));
        log("mounted " + a.dev + " at " + a.mountPoint + " (" + a.options + ")");
        modules_.coverDrive(a.mountPoint, true);   // the programs that run have got the drive without covers
    } else {
        if (err.empty()) err = "cannot make " + a.mountPoint;
        log("mounting " + a.dev + " failed: " + err);
    }
    runVol(vols_.onMountDone(a.dev, ok, err, own, why));
}

void Session::runVol(const std::vector<VolAction>& acts) {
    for (const VolAction& a : acts) {
        switch (a.kind) {
            case VolActKind::Fsck: {
                if (deviceHeld(a.dev)) {
                    log("not checking " + a.dev + ": " + kStillHeldText);
                    runVol(vols_.onFsckDone(a.job, kDriveStillHeld));
                    break;
                }
                std::string node = P("/dev/" + a.dev);
                SpawnSpec s;
                if (a.fs == "exfat") {
                    s.argv = {tool("fsck.exfat"), "-p", node};
                } else if (a.fs == "vfat") {
                    s.argv = {tool("fsck.fat"), "-a", node};
                } else {
                    s.argv = {tool("e2fsck"), "-p", node};
                }
                s.logFile = P(std::string(kLogDir) + "/fsck.log");
                pid_t pid = spawnChild(s, Role::Fsck, a.job);
                log("checking " + a.dev + " (" + a.fs + ", " + a.id + ")");
                if (pid > 0) {
                    fsckPids_[a.job] = pid;
                    std::string pf = P(std::string(kFsckDir) + "/" + a.dev + ".pid");
                    writeFileAtomic(pf, std::to_string(pid) + "\n", {0644, false});
                    fsckPidFiles_[a.job] = pf;
                } else {
                    runVol(vols_.onFsckDone(a.job, kCheckKilled));
                }
                break;
            }
            case VolActKind::KillFsck: {
                auto it = fsckPids_.find(a.job);
                if (it != fsckPids_.end()) {
                    log("stopping the check of " + a.dev);
                    if (!stopCheck(it->second)) stuckChecks_[a.dev] = it->second;
                    fsckPids_.erase(it);
                    auto pf = fsckPidFiles_.find(a.job);
                    if (pf != fsckPidFiles_.end()) {
                        unlink(pf->second.c_str());
                        fsckPidFiles_.erase(pf);
                    }
                }
                break;
            }
            case VolActKind::Mount: {
                if (a.fs == "ntfs" && ntfsMountUnderWay(a.mountPoint)) {
                    log("mounting " + a.dev + " waits for an earlier mount at " + a.mountPoint);
                    ntfsWaiting_.push_back(a);
                    break;
                }
                std::string mp = P(a.mountPoint);
                std::string err;
                const bool held = deviceHeld(a.dev);
                bool ok = !held && makeDirs(mp);
                if (ok && !opts_.fakeHw && !setImmutable(mp, &err)) log("immutable flag on " + a.mountPoint + ": " + err);
                err.clear();
                Ownership own = Ownership::None;
                if (ok && a.forNano) {
                    NanoMountResult res;
                    ok = mounter_->mountForNano(P("/dev/" + a.dev), mp, a.fs, a.options, &res, &err);
                    if (ok) {
                        own = ownershipFor(res.access);
                        log(a.dev + "'s top folder is " + std::to_string(res.ownerUid) + ":" +
                            std::to_string(res.ownerGid) + ", mounted for nano " + toString(res.access) +
                            (res.idmapError.empty() ? "" : " (no idmapped mount: " + res.idmapError + ")"));
                    }
                } else if (ok && a.fs == "ntfs") {
                    if (startNtfsMount(a, &err)) break;   // ntfsMountEnded goes on with it
                    ok = false;
                } else {
                    ok = ok && mounter_->mount(P("/dev/" + a.dev), mp, a.fs, a.options, &err);
                }
                if (held) err = kStillHeldText;
                mountDone(a, ok, err, own, ReadOnlyWhy::None);
                break;
            }
            case VolActKind::TakeOwnership: {
                std::string err;
                bool stillMounted = true;
                modules_.coverDrive(a.mountPoint, false);
                bool ok = mounter_->takeOwnership(P("/dev/" + a.dev), P(a.mountPoint), a.fs, a.options, &stillMounted,
                                                  &err);
                if (stillMounted) modules_.coverDrive(a.mountPoint, true);
                if (!stillMounted) unlink(P(std::string(kMediaRwDir) + "/" + a.id).c_str());
                // A superblock gone read-only (ext4 errors) refuses the writable mount: an error to
                // report, not a decision to ask for again.
                std::string mountinfo;
                bool fsError = !ok && stillMounted && readFile(P("/proc/self/mountinfo"), &mountinfo) &&
                               superblockReadOnlyAt(parseMountInfo(mountinfo), a.mountPoint);
                log(ok ? "took " + a.mountPoint + "'s top folder for nano; mounted writable (" + a.options + ")"
                       : "taking " + a.mountPoint + "'s top folder failed: " + err +
                             (stillMounted ? "" : "; the drive is no longer mounted") +
                             (fsError ? "; its filesystem is read-only after an error" : ""));
                runVol(vols_.onTakeOwnershipDone(a.dev, ok, stillMounted, err, fsError));
                break;
            }
            case VolActKind::Unmount: {
                std::string err;
                // A cover on the drive keeps it in the programs' namespaces, whatever this unmount says.
                modules_.coverDrive(a.mountPoint, false);
                bool ok = mounter_->unmount(P(a.mountPoint), a.lazy, &err);
                if (!ok) modules_.coverDrive(a.mountPoint, true);
                if (ok || a.lazy) unlink(P(std::string(kMediaRwDir) + "/" + a.id).c_str());
                log(std::string(ok ? "unmounted " : "unmounting failed: ") + a.mountPoint + (a.lazy ? " (detached)" : "") +
                    (ok ? "" : ": " + err));
                runVol(vols_.onUnmountDone(a.dev, ok, err));
                break;
            }
        }
    }
    if (vols_.takeChanged()) publishVolumes();
}

void Session::handleBlock(const std::string& name, const Uevent* ev) {
    BlockDev d;
    if (!sysfs_.blockDev(name, &d)) {
        log("block device " + name + " has no sysfs entry");
        return;
    }
    if (ev) {
        int64_t v = 0;
        if (d.partn == 0 && parseInt64(ev->get("PARTN"), &v)) d.partn = static_cast<int>(v);
        if (d.partName.empty()) d.partName = ev->get("PARTNAME");
        if (d.partUuid.empty()) d.partUuid = ev->get("PARTUUID");
    }
    if (d.partition) {
        PartTable t;
        std::string err;
        if (readPartTableFile(P("/dev/" + d.disk), sysfs_.logicalBlockSize(d.disk), &t, &err)) {
            d.table = t.scheme;
            d.whereListed = partitionIsWhereListed(t, d.partn, d.startSector, d.sizeBytes / 512,
                                                   sysfs_.logicalBlockSize(d.disk), d.partUuid);
            if (const PartEntry* e = t.entry(d.partn)) {
                d.partType = e->type;
                if (d.partName.empty()) d.partName = e->name;
            }
        } else {
            d.tableUnread = t.unread;
            log("the partition table of " + d.disk + " can't be read: " + err);
        }
    }
    Classification c = classify(d, boot_, vols_.config());
    if (c.disposition == Disposition::Drive) {
        probeFsFile(P("/dev/" + name), &d.fs);
        log("drive " + name + ": " + (d.fs.type.empty() ? std::string("no known filesystem") : d.fs.type + " " + d.fs.serial) +
            (d.fs.label.empty() ? "" : " \"" + d.fs.label + "\""));
    } else if (d.partition || !d.diskHasPartitions) {
        log("not a drive: " + name + ", " + c.reason);
    }
    runVol(vols_.onDevice(d, boot_));
}

void Session::handleUevent(const Uevent& ev) {
    if (ev.action == "add" && !ev.devname.empty()) {
        const std::vector<std::string>& subs = nodeSubsystems();
        if (!isEventNode(ev.devname) && std::find(subs.begin(), subs.end(), ev.subsystem) != subs.end()) {
            applyNodePolicyTo(ev.devname, false);
        }
    }
    if (ev.subsystem == "block") {
        std::string name = ev.devname.empty() ? baseName(ev.devpath) : baseName(ev.devname);
        if (ev.action == "remove") {
            log("removed " + name);
            runVol(vols_.onRemoved(name));
        } else if (ev.action == "add" || ev.action == "change") {
            checkNanoJail();
            handleBlock(name, &ev);
            if (ev.action == "change" && ev.devtype == "disk") {
                // The partition table may have changed: look at the disk's partitions again.
                for (const std::string& n : sysfs_.blockNames()) {
                    if (n != name && sysfs_.diskOf(n) == name) handleBlock(n, nullptr);
                }
            }
        }
    } else if (ev.subsystem == "input") {
        if (ev.action == "add" && InputRepeater::isEventNode(ev.devname)) {
            repeater_.added(ev, inputDeviceOf(ev.devpath));
        } else if (ev.action == "remove") {
            tellPrograms(repeater_.removed(ev));
        }
        updateInputNodes(false);
    }
    modules_.uevent(ev);   // the modules that declared its subsystem
}

int Session::gamePid() const {
    int64_t v = 0;
    if (!parseInt64(store_->get(kKeyGamePid), &v) || v <= 1 || v > INT32_MAX) return 0;
    pid_t pid = static_cast<pid_t>(v);
    if (!alive(pid)) return 0;
    // The owner check (OA-27, ROOT-ORDERS-1): the games' or the apps' user, and never the session,
    // padd or Nano. Under a test root the fake processes are the test's own user's.
    uid_t uid = 0;
    const std::vector<uid_t> gameUids =
        opts_.root.empty() ? std::vector<uid_t>{kGameUid, kAppUid} : std::vector<uid_t>{geteuid()};
    if (!processUid(pid, &uid) || !gamePidAllowed(pid, uid, gameUids, getpid(), paddPid_, sup_.nanoPid())) {
        return 0;
    }
    return pid;
}

// The game Nano left running has ended: its pid is no longer the game's (another process may get it
// next), so the key Nano wrote is cleared unless a later launch has changed it; then Nano comes back.
void Session::gameEnded(Ms now) {
    if (gameWatchPid_ > 0 && store_->get(kKeyGamePid) == std::to_string(gameWatchPid_)) store_->set(kKeyGamePid, "");
    gameWatchPid_ = 0;
    clearAppState("the game ended");
    runSup(sup_.gameExited(now));
}

// Nano has ended, and what it asked for has been read (reap), which takes the note away (handleRequest). A
// note that is still there after a crash: the next Nano asks (core/LaunchAgain.h). After any other end it goes.
void Session::notePendingLaunch(pid_t nano, bool crashed, bool wroteCore) {
    launchAgain_ = PendingLaunch();
    const std::string path = P(kPendingLaunchJson);
    std::string text;
    if (crashed && !homeAsked_ && readFile(path, &text)) launchAgain_ = pendingLaunchOf(text, nano, wroteCore);
    if (launchAgain_.pid > 0) {
        kmsg("nano had a launch queued: the next one hands it over");
    } else {
        unlink(path.c_str());
    }
}

// What Android's framework does when an app returns to the home: app_launched (and app_drawn) back
// to 0. A stale 1 makes the next Nano take a game to be in front of it: no idle sleep, no ES-DE card
// sweep or played-time tick, BIOS installs refused, the DSi ambiance muted.
void Session::clearAppState(const char* why) {
    for (const char* k : {kKeyAppLaunched, kKeyAppDrawn}) {
        const std::string v = store_->get(k);
        if (v.empty() || v == "0") continue;
        store_->set(k, "0");
        log(std::string(k) + " cleared (" + why + ")");
    }
}

// Nano's players run in its own process, and its way out (a launch, a crash) publishes nothing: the
// keys kept saying "playing" with a kind for the whole game, and a Bluetooth remote showed that.
// With no Nano process nothing it described is playing, so the state is what an idle Nano writes:
// stopped, kind none. The next Nano publishes its own at its first frame (its change gate starts
// empty in each process), so nothing it would write is held back by this.
// Nor is there a sleep loop of its own: sys.gammaos.nano.screenoff, which Nano sets for its own sleep
// at the home and clears at that sleep's end, would stay "1" when it died inside it, and padd then
// leaves every later docked sleep's wake to a loop that is not there (thimsy-padd's core/DockWake.h).
void Session::clearNanoState(const char* why) {
    struct Idle {
        const char* key;
        const char* value;
    };
    for (const Idle& i : {Idle{kKeyMediaState, "stopped"}, Idle{kKeyMediaKind, "none"},
                          Idle{padd::kNanoScreenOffKey, "0"}}) {
        const std::string v = store_->get(i.key);
        if (v.empty() || v == i.value) continue;
        store_->set(i.key, i.value);
        log(std::string(i.key) + " reset (" + why + ")");
    }
}

int Session::gamePgid() const {
    pid_t pid = gamePid();
    if (pid <= 0) return 0;
    pid_t pg = getpgid(pid);
    if (pg <= 0) pg = pid;
    if (pg <= 1 || pg == getpgrp() || pg == sup_.nanoPid()) return 0;  // never Nano's or our own group
    return pg;
}

void Session::onKeyEvents(const std::vector<KeyEvent>& events) {
    if (sleepAgain_) {
        // A wake kept dark has just ended and tick() sleeps again. Handled now, a press would be dropped as
        // that wake's own (KeyMachine::noteResumed); kept, it is what powerPressed looks for.
        heldKeys_.insert(heldKeys_.end(), events.begin(), events.end());
        return;
    }
    // Of the lid only where it ended counts: closed and opened behind a dark screen and read after the wake,
    // the closing would put the device to sleep with the lid open.
    const KeyEvent* lid = nullptr;
    for (const KeyEvent& ev : events) {
        if (ev.type == EV_SW && ev.code == SW_LID) lid = &ev;
    }
    for (const KeyEvent& ev : events) {
        if (ev.type == EV_SW && ev.code == SW_LID && &ev != lid) continue;
        KeyContext ctx;
        ctx.nanoRunning = sup_.nanoRunning();
        ctx.gameRunning = gamePgid() > 0;
        if (ev.type == EV_KEY) {
            // The long hold's watch sees every press and release (not the repeats).
            if (ev.code == KEY_POWER && (ev.value == 0 || ev.value == 1)) {
                powerWatch_.onKey(ev.value == 1, ev.time);
            }
            // Function + Volume (C-9b): read only for a volume key.
            if (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) {
                ctx.fnHeld = store_->get(kKeyPaddFn) == "1";
                ctx.nanoHandlesFn =
                    ctx.nanoRunning && (!ctx.gameRunning || store_->get(kKeyShowOverlay) == "1");
            }
        }
        onKeyActions(keys_.onEvent(ev, ctx));
    }
}

void Session::onKeyActions(const std::vector<KeyAction>& acts) {
    for (KeyAction a : acts) {
        log(std::string("key: ") + toString(a));
        switch (a) {
            case KeyAction::Sleep:
                // While dozing, Power wakes. Not the press that began the doze (Nano's own sleep
                // request for it can come first), and not with the lid closed. The sleep without a
                // suspend dropped that press itself (KeyMachine::noteScreenOff): each one wakes it.
                if (dozing_ && !keys_.lidClosed() &&
                    (holding_ || monoNow() - dozeAt_ >= keyConfig_.resumeIgnoreMs)) {
                    wakeFromDoze();
                } else {
                    // The lid closed over a doze: a wait that a closed lid ends (Module::lidClosed) is over.
                    if (dozing_ && keys_.lidClosed()) dozeReasonsChanged();
                    doSleep();
                }
                break;
            case KeyAction::SleepKey:
                // KEY_SLEEP (a button action's Sleep, CU-W40-D5-7): a sleep, never a wake.
                if (!dozing_) doSleep();
                break;
            case KeyAction::PowerLongPress: {
                // A device that seems not to wake gets a long press sooner or later: behind a dark screen it
                // wakes, and never asks Nano for a menu. The release then does nothing (KeyMachine).
                if (dozing_) {
                    if (!keys_.lidClosed()) wakeFromDoze();
                    break;
                }
                store_->set(kKeyPowerLong, std::to_string(++powerLongCount_));
                // Who should act on the count (parity plan item 5): the home Nano opens Quick
                // Menu > Power, the overlay over a game toggles the Quick Menu, and a game whose
                // overlay path is none has no Nano menu to show.
                const std::string overlayPath = store_->get("sys.thimsy.overlay.path");
                const char* who = sup_.nanoRunning() ? "home"
                                  : overlayPath.rfind("none", 0) == 0
                                      ? "nobody: overlay path none"
                                      : "overlay";
                log(std::string("key: power long press for ") + who);
                break;
            }
            // A suspended device hears no volume key, and neither does one that sleeps or dozes with the
            // kernel up: in a bag they get pressed, and the brightness chord would light the screen.
            case KeyAction::VolumeUp: if (volumeKeysCount()) stepVolume(+1); break;
            case KeyAction::VolumeDown: if (volumeKeysCount()) stepVolume(-1); break;
            case KeyAction::BrightnessUp: if (!dozing_) stepBrightnessKey(+1); break;
            case KeyAction::BrightnessDown: if (!dozing_) stepBrightnessKey(-1); break;
            case KeyAction::LidOpen:
                // Opening the lid wakes the screen, as on Android. After a suspend the kernel has
                // already woken the device; a doze keeps it up, so the session wakes it here, or the
                // screen would stay dark and the game stopped until the scrape ends.
                if (dozing_) wakeFromDoze();
                break;
        }
    }
}

// With the screen off the volume keys count only for music that is heard: in a doze at the home Nano's
// player goes on (as on Android, where they work with the screen off while music plays).
bool Session::volumeKeysCount() const {
    return !dozing_ || (!holding_ && store_->get(kKeyMediaState) == "playing");
}

void Session::stepVolume(int dir) {
    // The output may have changed since the last step (a key watch not yet seen, Multi-Volume
    // switched): the step is taken from that output's level.
    followVolumeOutput(false);
    volumeLevel_ = std::max(0, std::min(100, volumeLevel_ + dir * 5));
    writeHudStep(kKeyHudVolume, kKeyHudVolumeSteps, volumeLevel_);
    applyVolume();
    // Persisted once the keys rest (flushPersist): the file is fsynced, and a held key repeats.
    // 1 s, under Nano's 1.5 s volume bar: its next burst reads the mirror already written.
    persistVolumeAt_ = monoNow() + kPersistRestMs;
}

// One step for Nano's bar over a game (parity-08): the new level, then the kind's step count one
// higher. The count goes on from the key's value, so a session started again in the same boot
// (the run keys stay) never writes a count Nano has already seen.
void Session::writeHudStep(const char* levelKey, const char* stepsKey, int level) {
    store_->set(levelKey, std::to_string(level));
    int64_t steps = 0;
    if (!parseInt64(store_->get(stepsKey), &steps) || steps < 0 || steps >= INT32_MAX) steps = 0;
    store_->set(stepsKey, std::to_string(steps + 1));
}

// The volume request (DUAL-PANEL-b2, CU-DUAL-PANEL-6): the Control Center's volume slider sets a
// level, as a key steps it, on the output that plays now, without Nano's volume bar (the slider is
// its own). Persisted, and the mirror written, once the requests rest (flushPersist), as the keys'.
void Session::setVolumeLevel(int percent) {
    followVolumeOutput(false);
    volumeLevel_ = std::max(0, std::min(100, percent));
    applyVolume();
    persistVolumeAt_ = monoNow() + kPersistRestMs;
}

// The output that plays now (core/AudioRoute.h): the card the AudioCard module published and the
// headphone jack (EQ's Jack module publishes it while Multi-Volume is on).
VolumeOutput Session::volumeOutputNow() const {
    return volumeOutputFor(store_->get(kKeyAudioCard), audioCards_, store_->get(kKeyAudioHeadphones));
}

// AUDIO-BT: the output changed (the card, the jack, or Multi-Volume). The old output keeps a level not
// yet persisted; with Multi-Volume on the new one's own level comes back; and with apply the level is
// set at once when the new output has another mixer (a Bluetooth sink would otherwise play at
// bluealsa's starting volume) or another level. When only Multi-Volume was turned on or off, the level
// that plays stays and its new key takes it (volumeLevelStays): the next key steps from what is heard,
// and no older level comes back. Nothing happens while the output and its key stay
// the same, and no amixer runs while both the mixer and the level do (the speaker, the headphones
// and HDMI share the built-in card's control).
void Session::followVolumeOutput(bool apply) {
    const VolumeOutput out = volumeOutputNow();
    const std::string key = volumeKeyFor(out, multiVolume_);
    if (out == volumeOutput_ && key == volumeKey_) return;
    if (persistVolumeAt_ != kNever) {
        store_->set(volumeKey_, std::to_string(volumeLevel_));
        persistVolumeAt_ = kNever;
    }
    const std::string control = store_->get("ro.thimsy.audio.volume_control", "Master");
    const VolumeMixer mixerWas = volumeMixerFor(volumeOutput_, audioCards_, control);
    const VolumeMixer mixerNow = volumeMixerFor(out, audioCards_, control);
    const bool otherMixer = mixerWas.device != mixerNow.device || mixerWas.control != mixerNow.control;
    const int before = volumeLevel_;
    const bool newKey = key != volumeKey_;
    const bool stays = volumeLevelStays(volumeKey_, key, otherMixer);
    log(std::string("volume: output ") + volumeOutputName(volumeOutput_) + " -> " + volumeOutputName(out) +
        (newKey ? (stays ? ", level kept in " : ", level from ") + key : std::string()));
    volumeOutput_ = out;
    volumeKey_ = key;
    if (stays) {
        const std::string level = std::to_string(volumeLevel_);
        if (store_->get(key) != level) store_->set(key, level);
    } else if (newKey) {
        volumeLevel_ = volumeLevelFrom(store_->get(key), store_->get(kKeySharedVolume), volumeLevel_);
    }
    writeVolumeMirror();
    if (apply && (otherMixer || volumeLevel_ != before)) applyVolume();
}

// The level on the mixer of the output that plays now (core/AudioRoute.h, volumeMixerFor): the
// built-in card's control for the speaker, the headphones and HDMI (an HDMI card has no volume
// control, and the TV's own volume applies there: DECISIONS.md W38-audio-3), bluez-alsa's for a
// Bluetooth sink.
void Session::applyVolume() { setMixerLevel(volumeOutput_, volumeLevel_); }

void Session::setMixerLevel(VolumeOutput out, int level) {
    SpawnSpec s;
    const std::string control = store_->get("ro.thimsy.audio.volume_control", "Master");
    s.argv = amixerArgv(tool("amixer"), volumeMixerFor(out, audioCards_, control), level);
    s.logFile = P(std::string(kLogDir) + "/session-tools.log");
    s.newSession = false;
    spawnChild(s, Role::Tool);
}

// D20sound has left the built-in card's volume at its lowest (core/AudioRoute.h, kKeyVolumeRestore): the
// level of the output that plays now goes on it, once.
void Session::volumeAfterRestore(bool deferredOver) {
    if (!volumeDueAfterRestore(store_->get(kKeyVolumeRestore), deferredOver)) return;
    // A codec that came late brings its jack with it: the Jack module hears of the plug first.
    drainUevents();
    followVolumeOutput(false);
    store_->set(kKeyVolumeRestore, "");
    log(std::string("volume: the mixer is restored, setting the level for ") + volumeOutputName(volumeOutput_));
    if (volumeOutput_ != VolumeOutput::Bluetooth) {
        applyVolume();
        return;
    }
    // A Bluetooth sink plays already, on a mixer of its own: the built-in card gets the level of what
    // plays there once the sink goes.
    const VolumeOutput wired = volumeOutputFor("", audioCards_, store_->get(kKeyAudioHeadphones));
    const std::string key = volumeKeyFor(wired, multiVolume_);
    setMixerLevel(wired, volumeLevelFrom(store_->get(key), store_->get(kKeySharedVolume), volumeLevel_));
}

// Nano's volume bar reads the index and range Android's PhoneWindowManager publishes at each volume
// key (Y-2b): the session's level / 5 out of 20. Written at start and once the keys rest
// (flushPersist), only when they change: persist is fsynced, and a held key repeats.
void Session::writeVolumeMirror() {
    const VolumeMirror m = volumeMirrorOf(volumeLevel_);
    const std::string index = std::to_string(m.index);
    const std::string max = std::to_string(m.max);
    if (store_->get(kKeyNanoVolmax) != max) store_->set(kKeyNanoVolmax, max);
    if (store_->get(kKeyNanoVolume) != index) store_->set(kKeyNanoVolume, index);
}

// Function + Volume (C-9b): one step of Nano's brightness level (1-255), through the brightness
// verb, and the level kept in Nano's own record so its bar and its next start agree.
void Session::stepBrightnessKey(int dir) {
    int level = pendingBrightness_;   // a step not yet persisted is the latest
    int64_t v = 0;
    if (level < 0 && parseInt64(store_->get(kKeyNanoBrightness), &v) && v >= kBrightnessMin && v <= kBrightnessMax) {
        level = static_cast<int>(v);
    }
    if (level < 0) {
        const std::string bl = sysfs_.backlight();
        std::string rawText, maxText;
        int64_t raw = 0, max = 0;
        if (!bl.empty() && sysfs_.readLine(bl + "/brightness", &rawText) &&
            sysfs_.readLine(bl + "/max_brightness", &maxText) && parseInt64(rawText, &raw) && parseInt64(maxText, &max)) {
            level = brightnessLevelFromRaw(raw, max);
        }
    }
    if (level < 0) level = (kBrightnessMin + kBrightnessMax) / 2;
    // The press is a chord press whether or not the step below works (a runtime key, not fsynced).
    int64_t used = 0;
    if (!parseInt64(store_->get(kKeyPaddFnUsed), &used) || used < 0) used = 0;
    store_->set(kKeyPaddFnUsed, std::to_string(used + 1));
    const int next = session::stepBrightness(level, dir, brightnessStep_);
    const std::string result = setBrightness(brightnessPercent(next));
    if (result != "ok") {
        log("brightness key: " + result);
        return;
    }
    writeHudStep(kKeyHudBrightness, kKeyHudBrightnessSteps, next);   // parity-08: the bar over the game
    // Kept in Nano's record once the keys rest (flushPersist), as the volume is.
    pendingBrightness_ = next;
    persistBrightnessAt_ = monoNow() + kPersistRestMs;
}

// The persist writes the volume and brightness keys put off until the keys rest: those due at now,
// or all of them (a shutdown). Each is an fsynced replace of the persist file, so never per repeat.
void Session::flushPersist(Ms now, bool all) {
    if (all || now >= persistVolumeAt_) {
        if (persistVolumeAt_ != kNever) {
            store_->set(volumeKey_, std::to_string(volumeLevel_));
            writeVolumeMirror();
        }
        persistVolumeAt_ = kNever;
    }
    if (all || now >= persistBrightnessAt_) {
        if (pendingBrightness_ >= 0 && std::to_string(pendingBrightness_) != store_->get(kKeyNanoBrightness)) {
            store_->set(kKeyNanoBrightness, std::to_string(pendingBrightness_));
        }
        pendingBrightness_ = -1;
        persistBrightnessAt_ = kNever;
    }
}

// Every backlight gets the level, each scaled to its own max_brightness: a device with two panels
// has two, and nano-144 drives them together (NanoBacklight.h's nanoBacklightSet). The first that
// cannot be set is the answer's error; the others are still set.
std::string Session::setBrightness(int percent) {
    const std::vector<std::string> all = sysfs_.backlights();
    if (all.empty()) return "error:no backlight";
    std::string result = "ok", raws;
    for (const std::string& bl : all) {
        std::string maxText, err;
        int64_t max = 0;
        if (!sysfs_.readLine(bl + "/max_brightness", &maxText) || !parseInt64(maxText, &max) || max <= 0) {
            if (result == "ok") result = "error:no max_brightness";
            continue;
        }
        const int64_t raw = percent == 0 ? 0 : std::max<int64_t>(1, (max * percent + 50) / 100);
        if (!sysfs_.write(bl + "/brightness", std::to_string(raw), &err)) {
            if (result == "ok") result = "error:" + err;
            continue;
        }
        raws += (raws.empty() ? "" : ", ") + std::to_string(raw);
    }
    if (!raws.empty()) log("brightness " + std::to_string(percent) + "% (" + raws + ")");
    return result;
}

// Every power-off and reboot the session runs (OA-17, CU-SESSION-POWER): the shutdown flag first,
// then the game closed through the "close game" hook point (closeGame_: the stage's ladder, waited
// for at most the launch's close_grace_ms and 4 s, STAGE-2; with no stage, the game's group, at most
// kGameCloseWaitMs), with every app parked behind the home closed by its own ladder beside it (Keep
// Running; at the home too, where no game is in front), and what a module has to finish waited for
// (beforeShutdown: an update's commit), then sync and BusyBox poweroff or reboot (init then runs rcK,
// which ends the device: kShutdownFile).
// Nothing is started again from the first step on.
void Session::power(Verb v, const std::string& why) {
    const char* what = v == Verb::Reboot ? "reboot" : "poweroff";
    if (sup_.shuttingDown()) return;
    shutdownAskedBoot_ = bootNow();
    sup_.shutdown();
    store_->set(kKeyShutdownRestart, v == Verb::Reboot ? "1" : "0");
    store_->set(kKeyShutdownStarted, "1");
    kmsg(std::string(what) + " requested" + (why == "requested" ? std::string() : " (" + why + ")"));
    shutdownVerb_ = v;
    const int pg = gamePgid();
    Ms wait = modules_.beforeShutdown();
    if (wait > 0) log(std::string("a module has something to finish before the ") + what);
    // A launch with no game in front counts too: apps parked behind the home save as they close, and
    // a stage between two games ends its launch.
    if ((pg > 0 || modules_.launchOpen()) && closeGame_) {
        log(pg > 0 ? "closing the game (group " + std::to_string(pg) + ") before the " + what
                   : std::string("closing the open launches before the ") + what);
        wait = std::max(wait, closeGame_(pg));
    }
    if (wait > 0) {
        const Ms now = monoNow();
        shutdownWaiting_ = true;
        shutdownWaitUntil_ = now + wait;
        shutdownPollAt_ = now + 100;
        return;
    }
    finishShutdown();
}

void Session::finishShutdown() {
    shutdownWaiting_ = false;
    shutdownWaitUntil_ = kNever;
    shutdownPollAt_ = kNever;
    const char* what = shutdownVerb_ == Verb::Reboot ? "reboot" : "poweroff";
    const Ms closed = bootNow();
    flushPersist(monoNow(), /*all=*/true);   // a level stepped in the last second is kept
    writeFileAtomic(P(kShutdownFile), shutdownLine(what, shutdownAskedBoot_ == kNever ? closed : shutdownAskedBoot_, closed), {0644, false});
    sync();   // the card first: a shutdown that stalls later has lost nothing written so far
    SpawnSpec s;
    s.argv = {tool(what)};
    s.logFile = P(std::string(kLogDir) + "/session-tools.log");
    shutdownToolPid_ = spawnChild(s, Role::Tool);
    if (shutdownToolPid_ <= 0) askInitToEnd("it did not start");
}

// BusyBox's poweroff and reboot only signal init. When the program could not (no memory for it, a
// card that stopped answering), the session sends init the same signal: nothing starts again after
// the shutdown's first step, so the device would stay up with a black screen.
void Session::askInitToEnd(const std::string& why) {
    const bool reboot = shutdownVerb_ == Verb::Reboot;
    kmsg(std::string(reboot ? "reboot" : "poweroff") + " failed (" + why + "): asking init itself");
    if (opts_.fakeHw || !opts_.root.empty()) return;
    if (kill(1, reboot ? SIGTERM : SIGUSR2) != 0) log(std::string("signal init: ") + strerror(errno));
}

// 12 s into a hold and no shutdown under way (OA-17): power off at once, without the game's wait.
void Session::forceShutdown() {
    if (!sup_.shuttingDown()) sup_.shutdown();
    store_->set(kKeyShutdownRestart, "0");
    store_->set(kKeyShutdownStarted, "1");
    kmsg("power held 12 s and no shutdown under way: powering off now");
    shutdownVerb_ = Verb::PowerOff;
    finishShutdown();
}

// A shutdown is under way: the session's (it stops restarting things from its first step), its flag,
// or Nano's (sys.gammaos.shutdown_started, set before Nano saves and closes a game).
bool Session::shutdownUnderway() {
    if (sup_.shuttingDown() || store_->get(kKeyShutdownStarted) == "1") return true;
    const std::string nano = store_->get(kKeyNanoShutdownStarted);
    return nano == "1" || nano == "true";
}

// The long Power hold (core/PowerWatch.h): only when its deadline is due, so nothing is read while
// the key is up.
void Session::runPowerWatch(Ms now) {
    if (now < powerWatch_.nextDeadline()) return;
    const KeyState physical = opts_.fakeHw ? KeyState::Unknown : powerKeyState(evdev_.fds());
    for (PowerStep st : powerWatch_.onTick(now, physical, shutdownUnderway())) {
        log(std::string("power hold: ") + toString(st));
        switch (st) {
            case PowerStep::Orderly:
                power(Verb::PowerOff, "power held 7 s");
                break;
            case PowerStep::Forced:
                forceShutdown();
                break;
            case PowerStep::Guard:
                if (opts_.fakeHw) {
                    log("power hold: an emergency power-off follows in 60 s if the shutdown has not ended");
                } else if (guardPid_ <= 0) {
                    guardPid_ = startShutdownGuard(powerWatch_.config().emergencyMs, false);
                    if (guardPid_ < 0) log("cannot fork the shutdown guard: the session's own deadline stays");
                }
                break;
            case PowerStep::Emergency:
                if (emergencyDone_) break;
                emergencyDone_ = true;
                kmsg("a shutdown under way for 60 s has not ended: emergency power-off");
                if (opts_.fakeHw) {
                    writeFileAtomic(P(kEmergencyMarker), "1\n", {0644, false});
                } else {
                    emergencyPowerOff(false);
                }
                break;
        }
    }
}

void Session::execStep(const Step& s) {
    switch (s.kind) {
        case StepKind::SetProp:
            // First: padd drops presses over the game from "sleeping" until a wake says woken.
            if (s.target == "sys.thimsy.power.state" && s.value == "sleeping") store_->set(kKeyGameWoken, "0");
            store_->set(s.target, s.value);
            break;
        case StepKind::SignalGroup:
            // The game is seen again and runs: presses count from here, not only from "awake", which waits
            // for Wi-Fi. In a wake kept dark (keepScreenOff) nobody sees it, and the device sleeps again.
            if (s.signal == SIGCONT && !keepDark_) store_->set(kKeyGameWoken, "1");
            kill(-s.pgid, s.signal);
            break;
        case StepKind::Script: {
            SpawnSpec sp;
            sp.argv = {P("/etc/init.d/deferred/" + s.target), s.value};
            sp.env = childEnv();
            sp.logFile = P(std::string(kLogDir) + "/deferred.log");
            std::string err;
            runWait(sp, 10000, &err);
            if (!err.empty()) log("  " + s.target + " " + s.value + ": " + err);
            break;
        }
        case StepKind::Hook: {
            SpawnSpec sp;
            sp.argv = {"sh", P("/usr/share/thimsy/family/" + family_ + "/hook"), s.value};
            sp.env = childEnv();
            sp.logFile = P(std::string(kLogDir) + "/session-tools.log");
            std::string err;
            runWait(sp, 5000, &err);
            if (!err.empty()) log("  hook " + s.value + ": " + err);
            break;
        }
        case StepKind::BacklightOff: {
            // The last wake was kept dark (keepScreenOff): the backlight is off already and
            // savedBrightness_ still holds the level the next real wake gives back.
            if (screenDark_) break;
            savedBrightness_.clear();
            for (const std::string& bl : sysfs_.backlights()) {   // both panels of a two-panel device
                std::string level;
                if (!sysfs_.readLine(bl + "/brightness", &level)) continue;
                sysfs_.write(bl + "/brightness", "0");
                // Already off (Nano blanked the panel before it asked for the sleep): nothing to
                // give back, and writing 0 at the wake could undo Nano's own relight.
                if (level != "0") savedBrightness_.emplace_back(bl, level);
            }
            break;
        }
        case StepKind::BacklightRestore: {
            if (keepDark_) {   // this wake stays dark (keepScreenOff); the level stays saved
                screenDark_ = true;
                sleepLog_.screen("kept dark");
                break;
            }
            for (const auto& saved : savedBrightness_) sysfs_.write(saved.first + "/brightness", saved.second);
            screenDark_ = false;
            sleepLog_.screen("");
            break;
        }
        case StepKind::Sync: sync(); break;
        case StepKind::Module: modules_.runSleepStep(s.hook); break;
        case StepKind::WriteSysfs: {
            std::string err;
            std::string value = s.value;
            if (s.target == kMemSleepFile && value == "deep" && !deepSleep_.arm(&err)) {
                log("  no note for the next start (" + err + "): s2idle, not deep");
                value = "s2idle";
            }
            if (!sysfs_.write(s.target, value, &err)) log("  " + s.target + ": " + err);
            if (s.target == kMemSleepFile) deepNow_ = value == "deep";
            break;
        }
        case StepKind::Suspend: suspend(s); break;
    }
}

// The write that suspends, again when the kernel refuses it (afterRefusal). The deep sleep's note stays
// through all of it: woke() takes it away.
void Session::suspend(const Step& s) {
    // A card that does not come back must not keep the screen dark: the wake's code, which may
    // never have run in this start, is read from it now, and given back once the screen is lit.
    if (!opts_.fakeHw && mlockall(MCL_CURRENT) != 0) log(std::string("  mlockall: ") + strerror(errno));
    const Ms firstAt = monoNow();
    for (int refused = 1;; ++refused) {
        std::string err;
        sleepLog_.beforeSuspend(s.value);
        const bool slept = sysfs_.write(s.target, s.value, &err);
        sleepLog_.resumed(err);
        if (slept) {
            const std::string why = wakeReason(sysfs_);
            if (!why.empty()) log("  woken by " + why);
            sleptDeep_ = deepNow_;
            return;
        }
        const std::string where = suspendFailure(sysfs_);
        log("  " + s.target + ": " + err + (where.empty() ? "" : ", " + where));
        const AfterRefusal next = afterRefusal(refused, monoNow() - firstAt, deepNow_);
        std::string up;
        for (Ms waited = 0;; waited += 100) {
            up = wantedUp();
            // The charger itself may have ended the suspend: PlugWake's step in the wake decides about
            // the screen.
            if (up.empty() && readSupplies(sysfs_).externalPower != powerAtSleep_) up = "the outside power changed";
            if (!up.empty() || next == AfterRefusal::GiveUp || waited >= kSuspendRetryMs) break;
            usleep(100 * 1000);
        }
        if (!up.empty() || next == AfterRefusal::GiveUp) {
            log("sleep: refused " + std::to_string(refused) + " time(s), " + (up.empty() ? "given up" : up) +
                "; the device stays up");
            gaveUp_ = up.empty();
            return;
        }
        if (next == AfterRefusal::TryS2idle) {
            deepNow_ = false;
            std::string e;
            if (!sysfs_.write(kMemSleepFile, "s2idle", &e)) log(std::string("  ") + kMemSleepFile + ": " + e);
        }
        log("sleep: refused; trying again" + std::string(next == AfterRefusal::TryS2idle ? " in s2idle" : ""));
    }
}

// Why this sleep is to end before the device suspends, "" when nothing asks for it. The screen went off
// first, so whoever wants the device back in the seconds until the suspend finds it dark, and presses
// Power: suspended all the same, it would need a second press. The press that asked for the sleep is
// from before it. Nano's home hears that press itself and asks for a wake.
std::string Session::wantedUp() {
    if (wakeWaits(store_->get(kKeyRequest), lastRequest_)) return "Nano woke meanwhile";
    // Sleeping again after a wake kept dark: the press may be from that wake, and a device that cannot tell
    // counts as one.
    if (screenDark_) return powerPressed() ? "Power was pressed while the screen was kept dark" : "";
    bool known = false;
    if (powerSinceSleep(&known)) return "Power was pressed";
    bool opened = false;   // and not closed again
    for (const KeyEvent& ev : heldKeys_) {
        if (ev.type == EV_SW && ev.code == SW_LID && ev.time >= sleepAt_) opened = ev.value == 0;
    }
    return opened ? "the lid was opened" : "";
}

SleepContext Session::sleepContext() {
    SleepContext ctx;
    ctx.gamePgid = gamePgid();
    pid_t wpa = readPidFile(P("/run/wpa_supplicant.pid"));
    ctx.wifiRunning = wpa > 1 && (opts_.fakeHw || alive(wpa));
    ctx.hasFamilyHook = !family_.empty() && sysfs_.exists("/usr/share/thimsy/family/" + family_ + "/hook");
    std::string hook;
    if (ctx.hasFamilyHook && sysfs_.readAll("/usr/share/thimsy/family/" + family_ + "/hook", &hook))
        ctx.hookSavesPower = perf::hookActions(hook).count("perf-powersave") > 0;
    ctx.hasBacklight = !sysfs_.backlight().empty();
    sysfs_.readLine(kMemSleepFile, &ctx.memSleepOffered);
    sysfs_.readLine("/sys/power/state", &ctx.stateOffered);
    ctx.preferredMemSleep =
        preferredMemSleep(memSleepPref_, devImage_ ? store_->get(kTestMemSleepKey) : std::string(), devImage_);
    if (!deepSleep_.allowed()) ctx.preferredMemSleep = withoutDeep(ctx.memSleepOffered, ctx.preferredMemSleep);
    ctx.moduleSteps = modules_.sleepSteps();
    return ctx;
}

// What keeps the device up with the screen off: the scraper, or a module's doze reason
// (core/Module.h). Empty when nothing does.
std::string Session::dozeHeldBy() {
    if (sup_.scrapeRunning()) return "the scraper runs";
    return modules_.dozeReason();
}

// A sleep (the power key, the lid, Nano's "sleep" request). While the scraper runs, or a module holds
// a doze, it dozes instead (SleepPlan.h): the screen goes off and the device stays up until nothing
// holds it (finishDoze) or Power wakes it (wakeFromDoze). A sleep asked for while dozing changes
// nothing.
void Session::doSleep() {
    if (sleeping_ || dozing_) return;
    if (sup_.shuttingDown()) return;   // the game's close is under way: suspended, it would wait for the wake
    SleepContext ctx = sleepContext();
    const std::string held = dozeHeldBy();
    if (!held.empty()) {
        DozePlan d = planDoze(ctx);
        dozing_ = true;
        dozeAt_ = monoNow();
        dozeWake_ = d.wake;
        if (modules_.dozeParksNano()) {
            parked_ = true;
            store_->set(kKeyPowerHeld, "1");   // first: Nano stops taking input and drawing
        }
        kmsg("doze");
        log("doze: " + held + "; the screen is off and the device sleeps when nothing holds it up");
        for (const Step& s : d.doze) {
            log("doze: " + describe(s));
            execStep(s);
        }
        return;
    }
    if (sleepsWithoutSuspend(ctx)) {
        holdScreenOff(planScreenOff(ctx));
        return;
    }
    runSleep(planSleep(ctx));
}

// The sleep of a device that must not suspend (SleepPlan.h): everything off and frozen, and the
// session in its loop, where Power, the lid and the modules wake it as they do a doze.
void Session::holdScreenOff(const SleepPlan& plan) {
    // As in runSleep: while the steps run, a module's wakeScreen must not put the wake between them.
    sleeping_ = true;
    dozeAt_ = monoNow();
    dozeWake_ = plan.wake;
    keys_.noteScreenOff(dozeAt_);
    store_->set(kKeyPowerHeld, "1");   // first: Nano stops taking input and drawing
    kmsg("sleep without a suspend");
    log("sleep: device.json power.mem_sleep is none: the screen is off and the kernel stays up");
    for (const Step& s : plan.sleep) {
        log("sleep: " + describe(s));
        execStep(s);
    }
    sleeping_ = false;
    dozing_ = true;
    holding_ = true;
}

// A session that ended with the screen off (a doze, or a sleep without a suspend) took the levels to
// give back with it: this one would find a dark panel, and no press would light it again. The key is
// a runtime one, so a fresh start never has it.
void Session::wakeAfterACrash() {
    if (store_->get("sys.thimsy.power.state") != "sleeping") return;
    int64_t level = 0;
    if (!parseInt64(store_->get(kKeyNanoBrightness), &level) || level < kBrightnessMin || level > kBrightnessMax)
        level = (kBrightnessMin + kBrightnessMax) / 2;
    store_->set(kKeyPowerHeld, "0");
    log("the session before this one ended with the screen off: waking");
    setBrightness(brightnessPercent(static_cast<int>(level)));
    const int pg = gamePgid();
    if (pg > 0) kill(-pg, SIGCONT);
    store_->set("sys.thimsy.power.state", "awake");
}

void Session::wakeFromDoze() {
    if (!dozing_) return;
    dozing_ = false;
    if (holding_) {
        // Its wake steps take longer than a doze's: a second, impatient tap is not a sleep.
        holding_ = false;
        keys_.noteResumed(monoNow());
        parked_ = true;   // holdScreenOff (and stayDark) set the key too
    }
    if (parked_) {
        parked_ = false;
        store_->set(kKeyPowerHeld, "0");   // Nano's home relights its own panel on it
    }
    for (const Step& s : dozeWake_) {
        log("wake: " + describe(s));
        execStep(s);
    }
    dozeWake_.clear();
    kmsg("awake");
}

// Nothing holds the doze any more (the scraper ended, a module's reason ended): the rest of the
// sleep.
void Session::finishDoze() {
    if (!dozing_) return;
    dozing_ = false;
    dozeWake_.clear();
    log("doze: nothing holds the device up any more; sleeping");
    const SleepContext ctx = sleepContext();
    if (sleepsWithoutSuspend(ctx)) {
        holdScreenOff(planScreenOffAfterDoze(ctx));
        return;
    }
    runSleep(planSleepAfterDoze(ctx));
}

// The scraper exited, or a module's doze reason changed (dozeReasonsChanged): finish the doze when
// nothing else holds it. From the loop only, once every module has heard what changed.
void Session::finishDozeIfFree() {
    if (!dozing_ || holding_ || sup_.shuttingDown()) return;
    const std::string held = dozeHeldBy();
    if (!held.empty()) {
        log("doze: still held (" + held + ")");
        return;
    }
    finishDoze();
}

void Session::runSleep(const SleepPlan& plan) {
    sleeping_ = true;
    sleepAgain_ = false;   // this is that sleep, whoever asked for it
    powerSeen_ = false;
    deepNow_ = sleptDeep_ = gaveUp_ = false;
    powerAtSleep_ = readSupplies(sysfs_).externalPower;
    if (!screenDark_) sleepAt_ = monoNow();   // sleeping again after a dark wake is the same sleep
    bool suspends = false;
    kmsg("sleep");
    for (const Step& s : plan.sleep) {
        if (s.kind == StepKind::Suspend) {
            const std::string up = wantedUp();
            if (!up.empty()) {
                log("sleep: " + up + "; no suspend");
                suspends = true;
                break;
            }
        }
        log("sleep: " + describe(s));
        execStep(s);
        if (s.kind == StepKind::Suspend) suspends = true;
    }
    if (gaveUp_) {
        stayDark(plan);
        return;
    }
    if (!suspends) log("sleep: the kernel offers no sleep state; waking at once");
    keys_.noteResumed(monoNow());
    powerWatch_.noteResumed(monoNow());
    for (const Step& s : plan.wake) {
        log("wake: " + describe(s));
        execStep(s);
    }
    // A doze that parked Nano and ended in this suspend: a lit wake lets it go.
    if (parked_ && !keepDark_) {
        parked_ = false;
        store_->set(kKeyPowerHeld, "0");
    }
    deepSleep_.woke(sleptDeep_);
    sleepLog_.screen("the device has no backlight");   // nothing when the backlight's step wrote it
    if (suspends && !opts_.fakeHw) {
        munlockall();
        mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);   // as main leaves it
    }
    kmsg("awake");
    sleeping_ = false;
    if (keepDark_) {   // a module kept this wake dark: the device sleeps again from the loop
        keepDark_ = false;
        sleepAgain_ = true;
    }
}

// Every try was refused and nobody has asked for the device: lit, it would stay so over a game until the
// battery is empty, maybe in a bag. All but the suspend is done, so it goes on as a sleep without one
// (holdScreenOff), which Power, the lid and a charger end.
void Session::stayDark(const SleepPlan& plan) {
    deepSleep_.woke(false);
    if (!opts_.fakeHw) {
        munlockall();
        mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);   // as main leaves it
    }
    const Ms now = monoNow();
    dozeAt_ = now;
    dozeWake_ = plan.wake;
    keys_.noteScreenOff(sleepAt_);     // a press since then wakes it
    powerWatch_.noteResumed(now);      // the tap's release is not read yet: no 7 s hold
    store_->set(kKeyPowerHeld, "1");
    log("sleep: the screen stays off, the kernel up");
    kmsg("sleep without a suspend");
    if (sleepContext().hookSavesPower) execStep(Step(StepKind::Hook, "", "perf-powersave"));
    sleeping_ = false;
    dozing_ = true;
    holding_ = true;
}

void Session::handleRequest(const Request& req, bool wantsAnswer) {
    Request r = req;
    r.wantsAnswer = wantsAnswer;
    const bool answer = wantsAnswer;
    std::string result = "ok";
    log(std::string("request: ") + (r.verb == Verb::Module ? r.name : std::string(toString(r.verb))) +
        (r.arg.empty() ? "" : " " + r.arg) + (r.seq.empty() ? "" : " (#" + r.seq + ")"));
    if (sup_.shuttingDown() && r.verb != Verb::PowerOff && r.verb != Verb::Reboot) {
        log("refused: a power-off or reboot is under way");
        if (answer) store_->set(kKeyDone, doneValue(r, "error:shutting down"));
        return;
    }
    switch (r.verb) {
        case Verb::Module:
            // Nano has asked for its launch, or says there is none: taken or refused, no other Nano asks again.
            // Not for launch:close:<n>, which comes before it asks.
            if (r.name == "launch" && (r.arg.empty() || r.arg == "failed")) unlink(P(kPendingLaunchJson).c_str());
            // A module's verb (core/Module.h): its answer, or "" when it answers later
            // (Context::answer, which writes the done key only for a request Nano is waiting on).
            result = modules_.request(r);
            if (result.empty()) return;
            break;
        case Verb::Sleep:
            if (answer) store_->set(kKeyDone, doneValue(r, "ok"));  // answered before the device sleeps
            doSleep();
            return;
        case Verb::PowerOff:
        case Verb::Reboot:
            if (answer) store_->set(kKeyDone, doneValue(r, "ok"));
            power(r.verb);
            return;
        case Verb::QuitGame: {
            int pg = gamePgid();
            if (pg <= 0) {
                result = "error:no game";
            } else {
                runSup(sup_.quitGame(monoNow(), pg));
            }
            break;
        }
        case Verb::Eject: {
            std::vector<VolAction> acts;
            std::string err;
            const Volume* before = vols_.byId(r.arg);
            // A module holding a mount of the drive (the Usb module's MTP slot) lets go first.
            const std::string held = before && before->state == VolState::Mounted ? modules_.releaseDrive(r.arg) : "";
            if (!held.empty()) {
                result = "error:" + held;
            } else if (!vols_.eject(r.arg, &acts, &err)) {
                result = "error:" + err;
            } else {
                runVol(acts);
                const auto v = vols_.volumes().find(acts.front().dev);   // the drive itself, not a clone of it
                if (v != vols_.volumes().end() && v->second.state != VolState::Ejected) {
                    result = "error:" + v->second.error;
                }
            }
            break;
        }
        case Verb::Scrape: runSup(sup_.scrapeRequested(monoNow())); break;
        case Verb::RestartNano:
            homeAsked_ = true;
            launchAgain_ = PendingLaunch();
            runSup(sup_.restartNano(monoNow()));
            break;
        case Verb::Brightness: result = setBrightness(std::stoi(r.arg)); break;
        case Verb::Volume: setVolumeLevel(std::stoi(r.arg)); break;
        case Verb::TakeOwnership: {
            std::vector<VolAction> acts;
            std::string err;
            const bool wasKept = vols_.keptReadOnly().count(r.arg) > 0;
            if (!vols_.takeOwnership(r.arg, &acts, &err)) {
                result = "error:" + err;
            } else {
                runVol(acts);
                const auto v = vols_.volumes().find(acts.front().dev);   // the drive itself, not a clone of it
                if (v == vols_.volumes().end()) {
                    result = "error:the drive went away";
                } else if (v->second.ownership != Ownership::Nano) {
                    result = "error:" + v->second.error;
                } else if (wasKept) {
                    saveKeptReadOnly();  // the earlier "keep read-only" is over
                }
            }
            break;
        }
        case Verb::KeepReadOnly: {
            std::string err;
            const bool wasKept = vols_.keptReadOnly().count(r.arg) > 0;
            if (!vols_.keepReadOnly(r.arg, &err)) {
                result = "error:" + err;
            } else if (!wasKept && !saveKeptReadOnly()) {
                result = "error:the choice could not be saved";   // kept until the session restarts
            }
            runVol({});   // publishes the drive's new ownership
            break;
        }
    }
    if (answer) {
        store_->set(kKeyDone, doneValue(r, result));
    } else if (result != "ok") {
        log("not done: " + result);
    }
}

// padd's own key (thimsy/padd_protocol.h's kPaddRequestKey). Its numbers are not Nano's, so RequestFilter
// never sees them, and nobody waits for an answer: the done key is left to Nano's.
void Session::takePaddRequests() {
    const std::string v = store_->get(kKeyPaddRequest);
    const std::string last = lastRequest(v);
    if (last == lastPaddRequest_) return;   // the same write seen twice
    const std::vector<std::string> asked = newRequests(v, lastPaddRequest_);
    lastPaddRequest_ = last;
    for (const std::string& one : asked) {
        Request r;
        std::string err;
        if (parseRequest(one, &r, &err, &modules_.verbs())) {
            handleRequest(r, false);
        } else {
            log("padd's bad request '" + one + "': " + err);
        }
    }
}

// One request of the key's.
void Session::takeRequest(const std::string& v) {
    Request r;
    std::string err;
    // Anything but a numbered request starts Nano's numbers again (core/Requests.h
    // RequestFilter), a value that is no request included.
    if (!parseRequest(v, &r, &err, &modules_.verbs())) {
        reqFilter_.forget();
        log("bad request '" + v + "': " + err);
        Request bad;
        size_t colon = v.find(':');
        if (colon != std::string::npos && colon > 0 && v.find_first_not_of("0123456789") == colon) {
            bad.seq = v.substr(0, colon);
            store_->set(kKeyDone, doneValue(bad, "error:" + err));
        }
        return;
    }
    if (!reqFilter_.accept(r)) return;
    handleRequest(r, true);
}

void Session::onPropChanged(const std::string& key) {
    if (key == kKeyFirstFrame) {
        if (store_->get(key) == "1") runSup(sup_.firstFrame(monoNow()));
    } else if (key == kKeyCardsSent) {
        if (store_->get(key) == "1") drivesAnnounced();
    } else if (key == kKeyRequest) {
        const std::string v = store_->get(key);
        const std::vector<std::string> asked = newRequests(v, lastRequest_);
        lastRequest_ = lastRequest(v);
        // Said before they are carried out: a sleep or a mount takes seconds, and what Nano asks
        // meanwhile is to wait behind nothing that was read.
        const std::string taken = takenValue(v);
        if (store_->get(kKeyTaken) != taken) store_->set(kKeyTaken, taken);
        if (v.empty()) reqFilter_.forget();
        for (const std::string& one : asked) takeRequest(one);
    } else if (key == kKeyPaddRequest) {
        takePaddRequests();
    } else if (key == kKeyPowerctl) {
        Request r;
        if (parsePowerctl(store_->get(key), &r)) handleRequest(r, false);
    } else if (key == kKeyScrapeRun) {
        if (!store_->get(key).empty()) runSup(sup_.scrapeRequested(monoNow()));
    } else if (key == kKeyAudioCard || key == kKeyAudioHeadphones) {
        followVolumeOutput(true);   // AUDIO-BT: the level of the output that plays now, on its mixer
    } else if (key == kKeyVolumeRestore) {
        volumeAfterRestore(/*deferredOver=*/false);
    } else if (key == kKeyBtAudio) {
        // AUDIO-BT: thimsy-btaudio writes "1" again when another sink takes the sound, a new one or the
        // one left when one of two goes. The card stays the same, and that sink's mixer has a level of
        // its own until this one is set on it.
        if (store_->get(key) == "1" && volumeOutputNow() == VolumeOutput::Bluetooth) {
            followVolumeOutput(false);
            applyVolume();
        }
    }
    // The modules watching it (a value change only; core/Module.h). The request, taken and done
    // keys are the session's own and are not offered.
    if (key != kKeyRequest && key != kKeyDone && key != kKeyTaken) modules_.keyChanged(key);
}

void Session::drainUevents() {
    if (!uevents_) return;
    std::vector<Uevent> list;
    if (!uevents_->read(&list)) log("reading uevents failed");
    if (const unsigned n = uevents_->takeOverflows()) {
        log("uevents were lost: the receive buffer overflowed " + std::to_string(n) + " time(s)");
    }
    for (const Uevent& ev : list) handleUevent(ev);
}

// The drives that were in at boot are all announced: with those uevents read, the list holds them. It is
// "the drives" for good only when the boot card's games drive is among them. On a first boot D60firstboot
// has yet to make it, and saying so before would have Nano look for games on a card that has none.
void Session::drivesAnnounced() {
    if (store_->get(kKeyDrivesScanned) == "1") return;
    drainUevents();
    for (const auto& kv : vols_.volumes()) {
        if (!kv.second.bootDisk) continue;
        log("the drives that were in are listed, the games drive among them");
        store_->set(kKeyDrivesScanned, "1");
        return;
    }
    log("no games drive on the boot card yet: the first drive scan ends with the deferred services");
}

void Session::setDeferredDone() {
    volumeAfterRestore(/*deferredOver=*/true);
    store_->set(kKeyDrivesScanned, "1");
    store_->set(kKeyDeferredDone, "1");
}

void Session::drainStore() {
    alignas(struct inotify_event) char buf[4096];
    std::set<std::string> keys;
    bool persist = false;   // the persist file was replaced
    bool inputList = false;   // padd's list of its devices was
    ssize_t len;
    while ((len = read(inofd_, buf, sizeof buf)) > 0) {
        for (char* p = buf; p < buf + len;) {
            struct inotify_event* e = reinterpret_cast<struct inotify_event*>(p);
            if (persistWd_ >= 0 && e->wd == persistWd_) {
                if (e->len && baseName(kPersistFile) == e->name) persist = true;
            } else if (inputWd_ >= 0 && e->wd == inputWd_) {
                if (e->len && std::string(thimsy::padd::kInputDevicesFile) == e->name) inputList = true;
            } else if (e->len && e->name[0] != '.') {
                keys.insert(e->name);
            }
            p += sizeof(struct inotify_event) + e->len;
        }
    }
    // First: padd writes its list before Nano goes on, so the players' devices a launch waited for are
    // the games' to open before the request of that launch is taken (CU-BATCH-NEXT3-1).
    if (inputList) updateInputNodes(false);
    // By name, so padd's requests before Nano's: a game's quit before what Nano starts next, a wake before
    // its next sleep.
    for (const std::string& k : keys) onPropChanged(k);
    if (persist) {
        // Multi-Volume may have been turned on or off. The level follows after the modules, so Jack has read
        // the jack, but by the switch as it was before them: one turned on while they ran is in the next pass,
        // after Jack has heard of it.
        const bool multi = androidBool(store_->get(kKeyMultiVolumeSwitch), false);
        modules_.persistChanged();
        multiVolume_ = multi;
        followVolumeOutput(true);
    }
}

// A program that broke, not one that was told to end.
static bool isFault(int sig) {
    return sig == SIGSEGV || sig == SIGABRT || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGSYS || sig == SIGTRAP;
}

void Session::reap() {
    for (;;) {
        siginfo_t si;
        memset(&si, 0, sizeof si);
        if (waitid(P_ALL, 0, &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid <= 0) return;
        // Nano asks for a launch and exits at once. This pass may have been called for another child, before
        // the loop heard of the request (a drive's check ended, and its mount ran while the player picked a
        // game): the exit alone would start Nano again at the next tick, and the launch would wait for a Nano
        // that stays. What Nano wrote before it exited is read first.
        if (si.si_pid == sup_.nanoPid()) drainStore();
        int st = 0;
        const pid_t pid = waitpid(si.si_pid, &st, WNOHANG);
        if (pid <= 0) continue;   // collected meanwhile
        auto it = children_.find(pid);
        if (it == children_.end()) {
            deepSleep_.reaped(pid);
            continue;
        }
        Child c = it->second;
        children_.erase(it);
        Ms now = monoNow();
        std::string how = WIFEXITED(st) ? "exit " + std::to_string(WEXITSTATUS(st))
                                        : "signal " + std::to_string(WIFSIGNALED(st) ? WTERMSIG(st) : 0);
        switch (c.role) {
            case Role::Nano: {
                if (pid != sup_.nanoPid()) break;
                unlink(P("/run/thimsy/nano.pid").c_str());
                int game = gamePid();
                if (game == pid) game = 0;
                kmsg("nano exited (" + how + ")" +
                     (WIFSIGNALED(st) && WCOREDUMP(st) ? std::string(", its memory is in ") + kNanoCoreDir : ""));
                clearNanoState("Nano exited");
                if (WIFSIGNALED(st) && game == 0 && isFault(WTERMSIG(st))) {
                    store_->set(kKeyNanoCrashes, std::to_string(atoi(store_->get(kKeyNanoCrashes).c_str()) + 1));
                }
                notePendingLaunch(pid, WIFSIGNALED(st) && game == 0, WIFSIGNALED(st) && WCOREDUMP(st));
                // Exit 0: its menu ended for a launch (thimsy-nano's kExitLaunchOver), not a crash.
                runSup(sup_.nanoExited(now, game, WIFEXITED(st) && WEXITSTATUS(st) == 0));
                break;
            }
            case Role::Padd:
                log("thimsy-padd exited (" + how + ")");
                if (pid == paddPid_) paddPid_ = 0;
                runSup(sup_.paddExited(now));
                break;
            case Role::Scrape:
                log("scraper exited (" + how + ")");
                store_->set(kKeyScrapeSvc, "stopped");
                sup_.scrapeExited();
                dozeReasonsChanged();   // a sleep was waiting for it (SleepPlan.h's doze)
                break;
            case Role::Fsck: {
                auto f = fsckPids_.find(c.job);
                if (f != fsckPids_.end() && f->second == pid) {
                    fsckPids_.erase(f);
                    auto pf = fsckPidFiles_.find(c.job);
                    if (pf != fsckPidFiles_.end()) {
                        unlink(pf->second.c_str());
                        fsckPidFiles_.erase(pf);
                    }
                }
                log("check " + std::to_string(c.job) + " finished (" + how + ")");
                runVol(vols_.onFsckDone(c.job, exitCodeOf(st)));
                break;
            }
            case Role::NtfsMount:
                ntfsMountEnded(c.job, st);
                break;
            case Role::Deferred:
                log("deferred services: rcD finished (" + how + ")");
                // The events rcD's scripts sent (D60firstboot's games drive above all) were
                // queued before rcD exited; read them before saying the scan is done, so the
                // key means the list already holds what they announced (kKeyDeferredDone).
                drainUevents();
                setDeferredDone();
                break;
            case Role::Tool:
                if (pid != shutdownToolPid_) break;
                shutdownToolPid_ = 0;
                if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) askInitToEnd(how);
                break;
            case Role::Module: {
                auto f = moduleExits_.find(pid);
                if (f == moduleExits_.end()) break;
                ExitFn fn = std::move(f->second);
                moduleExits_.erase(f);
                fn(pid, st);   // the host's wrapper logs what a module throws
                break;
            }
        }
    }
}

void Session::onSignal() {
    struct signalfd_siginfo si;
    bool child = false;
    while (read(sigfd_, &si, sizeof si) == static_cast<ssize_t>(sizeof si)) {
        if (si.ssi_signo == SIGCHLD) {
            child = true;
        } else {
            log("signal " + std::to_string(si.ssi_signo) + ": stopping");
            quit_ = true;
        }
    }
    if (child) reap();
}

void Session::tick() {
    Ms now = monoNow();
    if (deferredWatchAt_ != kNever && now >= deferredWatchAt_) {
        struct stat st;
        if (stat(P(kDeferredDoneMark).c_str(), &st) == 0) {
            deferredWatchAt_ = kNever;
            deferredGiveUpBoot_ = kNever;
            log("deferred services finished before this session; reading their announcements");
            drainUevents();   // D60firstboot's games drive among them, as in reap
            setDeferredDone();
        } else if (bootNow() >= deferredGiveUpBoot_) {
            deferredWatchAt_ = kNever;
            deferredGiveUpBoot_ = kNever;
            log("deferred services did not finish; not holding the first drive scan up");
            drainUevents();
            setDeferredDone();
        } else {
            deferredWatchAt_ = now + 250;
        }
    }
    if (now >= inputNodes_.nextDeadline()) updateInputNodes(false);
    KeyContext ctx;
    ctx.nanoRunning = sup_.nanoRunning();
    ctx.gameRunning = gamePgid() > 0;
    onKeyActions(keys_.onTick(now, ctx));
    runPowerWatch(now);
    runSup(sup_.onTick(now));
    if (shutdownWaiting_) {   // at each wake: the end of a game is one, so no poll is waited out
        if (gamePgid() <= 0 && !modules_.launchOpen() && !modules_.holdsShutdown()) {
            log("nothing is open any more: going on with the shutdown");
            finishShutdown();
        } else if (now >= shutdownWaitUntil_) {
            log("not everything ended in time: going on with the shutdown");
            finishShutdown();
        } else if (now >= shutdownPollAt_) {
            shutdownPollAt_ = now + 100;
        }
    }
    if (dozeCheck_) {
        dozeCheck_ = false;
        finishDozeIfFree();
    }
    if (sleepAgain_ && !sleeping_) {
        sleepAgain_ = false;
        log("sleeping again after a wake kept dark");
        doSleep();
        if (dozing_ && screenDark_) {
            // The dark wake said "awake" and this doze "sleeping". A press below, or read before the store's
            // changes are, says "awake" again, and the modules would hear no change: PlugWake would go on
            // checking an unplug the player has seen, and the LEDs would stay dark.
            modules_.keyChanged("sys.thimsy.power.state");
            // No press began this doze, so none is ignored: one from the dark wake lights the screen
            // here, and any later one through the loop.
            const Ms looked = monoNow();
            if (powerPressed()) {
                wakeScreen("Power, pressed while the screen was kept dark,");
            } else {
                dozeAt_ = looked - keyConfig_.resumeIgnoreMs;
                keys_.noteResumed(looked - keyConfig_.resumeIgnoreMs - 1);
            }
        }
    }
    flushPersist(now, /*all=*/false);
    if (gamePollPid_ > 0 && now >= gamePollAt_) {
        if (alive(gamePollPid_)) {
            gamePollAt_ = now + 1000;
        } else {
            gamePollPid_ = 0;
            gamePollAt_ = kNever;
            gameEnded(now);
        }
    }
    modules_.tick();   // the modules' timers that are due
}

int Session::loop() {
    while (!quit_) {
        tick();
        if (!heldKeys_.empty()) {
            std::vector<KeyEvent> held;
            held.swap(heldKeys_);
            onKeyEvents(held);
        }
        Ms now = monoNow();
        Ms deadline = earliest(earliest(keys_.nextDeadline(), sup_.nextDeadline()),
                               earliest(persistVolumeAt_, gamePollAt_));
        deadline = earliest(deadline, persistBrightnessAt_);
        deadline = earliest(deadline, deferredWatchAt_);
        deadline = earliest(deadline, inputNodes_.nextDeadline());
        deadline = earliest(deadline, modules_.nextDeadline());
        deadline = earliest(deadline, earliest(powerWatch_.nextDeadline(), shutdownPollAt_));
        if (sleepAgain_ || dozeCheck_ || !heldKeys_.empty()) deadline = now;
        int timeout = deadline == kNever ? 60000 : static_cast<int>(std::max<Ms>(0, std::min<Ms>(deadline - now, 60000)));
        struct epoll_event evs[16];
        int n = epoll_wait(epfd_, evs, 16, timeout);
        if (n < 0) {
            if (errno == EINTR) continue;
            log("epoll_wait: " + std::string(strerror(errno)));
            return 1;
        }
        for (int i = 0; i < n; ++i) {
            Tag t = static_cast<Tag>(evs[i].data.u64 >> 32);
            int fd = static_cast<int>(evs[i].data.u64 & 0xffffffffu);
            switch (t) {
                case kTagSignal: onSignal(); break;
                case kTagInotify: drainStore(); break;
                case kTagUevent:
                    drainUevents();
                    break;
                case kTagEvdev: {
                    std::vector<KeyEvent> list;
                    if (!evdev_.read(fd, monoNow(), &list)) {
                        log("input " + evdev_.nameOf(fd) + " went away");
                        delFd(fd);
                        evdevFds_.erase(fd);
                        evdev_.close(fd);
                        // A device back under the same node name was passed over while the old one
                        // was still open here.
                        registerEvdev();
                    }
                    onKeyEvents(list);
                    break;
                }
                case kTagPaddPidfd:
                    delFd(paddPidfd_);
                    close(paddPidfd_);
                    paddPidfd_ = -1;
                    paddPid_ = 0;
                    log("thimsy-padd (started by S01padd) exited");
                    runSup(sup_.paddExited(monoNow()));
                    break;
                case kTagGamePidfd:
                    delFd(gamePidfd_);
                    close(gamePidfd_);
                    gamePidfd_ = -1;
                    log("the game Nano left running ended");
                    gameEnded(monoNow());
                    break;
                case kTagModuleFd:
                    modules_.fdReady(fd);
                    break;
            }
        }
    }
    // Stopping: the modules stop what they started; Nano and the scraper get SIGTERM; Nano has 2 s.
    modules_.stop();
    sup_.shutdown();
    pid_t nano = sup_.nanoPid();
    for (const auto& kv : children_) {
        if (kv.second.role == Role::Nano || kv.second.role == Role::Scrape || kv.second.role == Role::Fsck ||
            kv.second.role == Role::NtfsMount) {
            kill(-kv.first, SIGTERM);
        }
    }
    int st = 0;
    if (nano > 0 && !waitChild(nano, kNanoEndMs, &st)) log("Nano did not end within 2 s");
    log("thimsy-session stopped");
    return 0;
}

}  // namespace

int runSession(const Options& opts) {
    Session s(opts);
    if (!s.init()) return 1;
    return s.loop();
}

}  // namespace session
}  // namespace thimsy
