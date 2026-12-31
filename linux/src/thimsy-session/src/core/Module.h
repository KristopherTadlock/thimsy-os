// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Session modules: how a session feature joins thimsy-session without editing Session.cpp
// (linux/docs/session.md, "Modules"; DECISIONS.md CU-REG-SESSION). A module is one file pair,
// src/modules/<Name>.h and .cpp, that defines
//
//     std::unique_ptr<Module> make<Name>Module();
//
// in namespace thimsy::session. The build finds src/modules/*.cpp by wildcard (the Makefile and
// CMakeLists.txt write the list into modules.inc; src/modules/ModuleList.cpp turns it into
// makeModules()), so adding a module adds files and edits nothing else. Its tests are
// tests/<name>_test.cpp, found the same way.
//
// A module declares what it wants (Declarations) once, before it starts:
//   - request verbs, by prefix ("perf:", "launch", "reboot:safe"): requests the built-in verbs refuse
//     go to the module whose prefix matches (core/Requests.h, VerbTable);
//   - uevent subsystems ("drm", "power_supply", "extcon", "udc" ...): the netlink filter lets them
//     through (io/Netlink.h) and the host hands them to the modules that asked;
//   - store keys to watch: a key, or a prefix ending in '.' or '*'. persist.* keys are seen through
//     an inotify watch on the persist file's directory, which the session adds only when a module
//     watches one; other keys through the run directory the session watches anyway. A module hears
//     of a value change (not of a write of the same value, unless a module asked for the next
//     write with Context::hearNextWrite); a removed key reads "";
//   - sleep steps, before the suspend or after the wake, at a rank (core/SleepPlan.h).
// At run time a module can also set timers (deadlines the session's epoll loop waits for: nothing
// runs per frame, and a module without a timer adds no wake-up), contribute to Nano's environment
// and to a game's environment, and hold a doze (a sleep then turns the screen off and waits, as for
// the scraper: W37-screen-3 generalised). Two more, added by SESSION-LAUNCH (DECISIONS.md
// CU-SESSION-LAUNCH-2): a module can have the session's loop watch a file descriptor of its own
// (onFdReady), and one module at a time can hold Nano for a launch it starts itself (Nano is not
// started again when it exits; onLaunchReady says it has gone, launchEnded lets it come back).
//
// Every call into a module happens on the session's one thread, from the epoll loop, so a module
// must not block: a step that waits (a sleep step, a tool it runs) keeps it under a second and says
// so. A module that throws is logged and keeps running; a module whose start() fails or throws is
// left out until the session starts again. Modules run in name order (the generated list is sorted),
// which is also the order of their environment contributions: a later module's value for a name
// replaces an earlier one's.
//
// Pure (the host only calls the Services interface), so tests/module_host_test.cpp drives a fake
// module with a fake clock and a temporary store.
#pragma once

#include <sys/types.h>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "core/Types.h"
#include "io/Proc.h"
#include "io/Sysfs.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/kms.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

// ---- Environment -------------------------------------------------------------------------------

// A shell variable name: [A-Za-z_][A-Za-z0-9_]*.
bool isEnvName(std::string_view name);

// NAME=VALUE entries for a program's environment, in the order names were first set.
class Env {
 public:
    // False (nothing changes) for a bad name or a value with a NUL or a newline. Replaces an
    // existing value in place.
    bool set(const std::string& name, const std::string& value);
    // For list variables (LD_PRELOAD, PATH): value after the current one, joined by sep, or the
    // value alone when the variable is unset or empty.
    bool append(const std::string& name, const std::string& value, char sep = ':');
    // value before the current one, joined by sep.
    bool prepend(const std::string& name, const std::string& value, char sep = ':');
    void unset(const std::string& name);
    bool has(const std::string& name) const;
    std::string get(const std::string& name) const;   // "" when unset
    // A "NAME=VALUE" string (gpu.json's form, GpuEnv.h); false when malformed.
    bool setEntry(const std::string& entry);
    std::vector<std::string> entries() const;
    size_t size() const { return vars_.size(); }

 private:
    std::vector<std::pair<std::string, std::string>> vars_;
};

// The game a launch starts, for game-environment contributions. SESSION-LAUNCH's Launch module
// fills it from /run/thimsy/launch.json (overlay.md 4.2).
struct GameInfo {
    std::string definition;   // the emulator definition's id (NanoEmuDefs), e.g. "retroarch"
    std::string kind;         // retroarch, standalone, port or app
    std::string abi;          // the game program's ABI: "aarch64" or "armhf"; "" when unknown
    std::string hook;         // the definition's hook mode: "on" (also when it names none) or "off"
    std::string display;      // "kms" (v1) or "wayland"
    std::map<std::string, std::string> extra;   // launch.json's other string fields, by name
};

// A descriptor a module gives a launch's children (Module::launchFds; DUAL-1, CU-DUAL): the Launch
// module has the child inherit it as kLaunchFdNumber and sets kLaunchFdEnv to that number. The
// module keeps its own copy open until onLaunchEnded. DUAL-1's display leases are the one use: the
// game's lease, and the overlay's, which thimsy-stage passes on to the overlay it starts.
struct LaunchFd {
    enum class To { Game, Overlay };
    int fd = -1;
    To to = To::Game;
};
using LaunchFds = std::vector<LaunchFd>;
// The number the child gets it as, and the variable that says so: one per child, a DRM lease
// (libthimsy-plane's open() opens it in place of /dev/dri/card*): libthimsy's (thimsy/kms.h).
constexpr int kLaunchFdNumber = kms::kLeaseFdNumber;
constexpr const char* const kLaunchFdEnv = kms::kLeaseFdEnv;

// ---- What a module declares ----------------------------------------------------------------------

struct Declarations {
    struct SleepHook {
        SleepPhase phase;
        int rank;
        std::string id;
    };

    Declarations& verb(std::string prefix) {
        verbs.push_back(std::move(prefix));
        return *this;
    }
    Declarations& uevents(std::string subsystem) {
        subsystems.push_back(std::move(subsystem));
        return *this;
    }
    // A key, or a prefix ending in '.' or '*' (the '*' is dropped).
    Declarations& watch(std::string keyOrPrefix) {
        keys.push_back(std::move(keyOrPrefix));
        return *this;
    }
    // id names the step in the log and in onSleepStep.
    Declarations& sleepStep(SleepPhase phase, int rank, std::string id) {
        sleepSteps.push_back(SleepHook{phase, rank, std::move(id)});
        return *this;
    }

    std::vector<std::string> verbs;
    std::vector<std::string> subsystems;
    std::vector<std::string> keys;
    std::vector<SleepHook> sleepSteps;
};

// True when a watch pattern (a key, or a prefix ending in '.' or '*') covers key.
bool keyPatternMatches(std::string_view pattern, std::string_view key);

// ---- What the session gives the modules --------------------------------------------------------

// The session's side, implemented by Session.cpp (and by a fake in the tests).
class Services {
 public:
    using ExitFn = std::function<void(pid_t pid, int waitStatus)>;
    virtual ~Services() = default;

    virtual ConfigStore& store() = 0;
    // CLOCK_MONOTONIC in ms (Types.h); the tests' fake clock.
    virtual Ms now() const = 0;
    // Reads under the session's root (--root with --fake-hw): sysfs().path("/sys/...").
    virtual const Sysfs& sysfs() const = 0;
    virtual bool fakeHw() const = 0;
    // /usr/share/thimsy/device.json, parsed once at start (a null Value when missing).
    virtual const json::Value& device() const = 0;
    // The family (/run/thimsy/family, ro.thimsy.family); "" when unknown.
    virtual const std::string& family() const = 0;
    // A program's path: --tooldir's copy when there is one, else under the root.
    virtual std::string tool(const std::string& nameOrPath) const = 0;
    // Starts a program (io/Proc.h) with THIMSY_ROOT and THIMSY_TOOLDIR added as for every child;
    // onExit runs on the loop when the session reaps it. -1 when it could not start.
    virtual pid_t spawn(SpawnSpec spec, ExitFn onExit) = 0;
    virtual void log(const std::string& msg) = 0;
    virtual void kmsg(const std::string& msg) = 0;
    // Runs a request body as if Nano had sent it ("sleep", "poweroff", "brightness:40", a module
    // verb), unanswered. Bad bodies are logged.
    virtual void request(const std::string& body) = 0;
    // Answers a request a module took with "" (deferred): result is "ok" or "error:<why>".
    virtual void answer(const Request& r, const std::string& result) = 0;
    // The running game's process group (sys.thimsy.game.pid), 0 for none.
    virtual int gamePgid() const = 0;
    virtual bool nanoRunning() const = 0;
    // A module's doze reason ended (or began): the session ends a doze no one holds any more, from its
    // loop and not inside this call, so every module hears an event before the device suspends for it.
    virtual void dozeReasonsChanged() = 0;
    // The lid is closed (SW_LID): an explicit sleep, which no wait of a module's own holds up.
    virtual bool lidClosed() const { return false; }
    // The environment a game gets from the session: the GPU pack's environment, then every
    // module's gameEnvironment contribution. SESSION-LAUNCH adds overlay.md 4.2's own variables.
    virtual Env gameEnvironment(const GameInfo& game) = 0;
    // The GPU pack's environment alone (core/GpuEnv.h), for a program of Thimsy's own that draws with
    // GL: the stage passes it on to the overlay's Nano (CU-FIRST-BOOT-3).
    virtual std::vector<std::string> gpuEnvironment() const { return {}; }

    // SESSION-LAUNCH (core/Supervisor.h, "launch"). Each has a default so a Services that does not
    // offer them (a test's fake) still builds.
    // Holds Nano for a launch: "" when held (ModuleHost::launchReady follows, at once when Nano has
    // already gone), else why not (a launch runs, Nano left a game running, shutting down).
    virtual std::string holdNanoForLaunch() { return "launches are not supported here"; }
    // The held launch will not start after all (before launchReady).
    virtual void cancelLaunch() {}
    // The Nano held for a launch does not exit: SIGKILL, and launchReady follows as after any exit. False
    // while the kernel writes its core file, which ends by itself: ask again later.
    virtual bool killNano() { return true; }
    // The launch launchReady started has ended (its cgroup is empty): Nano is started again.
    virtual void launchEnded() {}
    // Adds fd to the session's epoll loop (readable, hang-up, error); ModuleHost::fdReady follows.
    // priorityOnly: priority data instead of readable. A PSI trigger's descriptor always polls
    // readable, and only priority data says that it fired.
    virtual bool watchFd(int /*fd*/, bool /*priorityOnly*/ = false) { return false; }
    virtual void unwatchFd(int /*fd*/) {}
    // The eMMC jail (core/NanoJail.h, decision I40) for a launch's stage and game, as Nano gets it:
    // the nodes to mask and the directories to hide. Both empty for no jail (fake hardware, or no
    // shared "/" and no eMMC: jailDirsFor).
    virtual void launchJail(std::vector<std::string>* /*mask*/, std::vector<std::string>* /*dirs*/) {}
    // A log in Nano's own folder (/run/thimsy/log/nano/<name>) that root opens for a child it
    // starts (the direct path's game.log): made again as the folder owner's just before the spawn
    // (io/RunPaths.h giveFileIn), since Nano's user may remove any name there. True when the
    // folder is that owner's: the spawn then sets SpawnSpec::logMustExist, so root never makes the
    // file itself. False (the default, a test's fake) leaves the plain open.
    virtual bool giveNanoLog(const std::string& /*name*/) { return false; }
    // A port's launch lives, parked ones included, or none does: while one does, a virtual input
    // device padd did not make is taken for the port's own (core/InputNodes.h).
    virtual void portRuns(bool /*on*/) {}

    // The screen after a sleep (SESSION-POWER's PlugWake, DECISIONS.md CU-SESSION-POWER-9). Not pure
    // virtual, so a test's fake need not have them:
    // - wakeScreen: a doze ends with the screen on, as the power key ends it; nothing otherwise.
    // - keepScreenOff: called from a PostWake step ranked below sleeprank::kWakeBacklight, this wake
    //   leaves the backlight off (its level kept for the next wake), and once the wake's steps are
    //   done the device sleeps again: a doze while something holds one, else a suspend. Nothing at
    //   other times.
    // - screenKeptOff: true from keepScreenOff until the backlight is lit again.
    virtual void wakeScreen(const std::string& /*why*/) {}
    virtual void keepScreenOff(const std::string& /*why*/) {}
    virtual bool screenKeptOff() const { return false; }
    // - powerPressed: Power was pressed since this sleep turned the screen off, also when nobody has
    //   handled the press yet; true as well when that cannot be told. Such a wake is never kept dark.
    virtual bool powerPressed() { return true; }
};

class ModuleHost;
class ProgramMounts;   // io/ProgramMounts.h

// One module's handle on the session. The host makes one per module; it stays valid while the
// session runs.
class Context {
 public:
    const std::string& module() const { return name_; }

    ConfigStore& store();
    Ms now() const;
    const Sysfs& sysfs() const;
    // root + abs, for files the module opens itself.
    std::string path(const std::string& abs) const { return sysfs().path(abs); }
    bool fakeHw() const;
    const json::Value& device() const;
    const std::string& family() const;
    std::string tool(const std::string& nameOrPath) const;
    pid_t spawn(SpawnSpec spec, Services::ExitFn onExit = nullptr);
    // The session's log, as "<Module>: msg".
    void log(const std::string& msg);
    void kmsg(const std::string& msg);
    void request(const std::string& body);
    void answer(const Request& r, const std::string& result);
    int gamePgid() const;
    bool nanoRunning() const;
    bool lidClosed() const;
    Env gameEnvironment(const GameInfo& game);
    std::vector<std::string> gpuEnvironment() const;

    // Timers: onTimer(id) once the clock reaches at. Setting an id again moves it.
    void setTimer(int id, Ms at);
    void setTimerIn(int id, Ms delay) { setTimer(id, now() + delay); }
    void cancelTimer(int id);
    bool timerSet(int id) const;

    // A watched key's next write is told to its modules even if it writes the value the key has
    // now (once; a key watch otherwise tells of a change of value only). For a request the module
    // could not carry out, which its writer repeats by writing the same value again.
    void hearNextWrite(const std::string& key);

    // Call when dozeReason() changes, so the session can end a doze nobody holds.
    void dozeReasonChanged();

    // A file descriptor of the module's, watched by the session's loop: onFdReady(fd, id) while it
    // is readable or hung up (level-triggered: read it, or unwatch it), or with priorityOnly while it
    // has priority data or is hung up (a PSI trigger). Unwatch before closing it.
    bool watchFd(int fd, int id, bool priorityOnly = false);
    void unwatchFd(int fd);

    // Launches (Services::holdNanoForLaunch): this module holds Nano; onLaunchReady once Nano has
    // gone. "" when held, else why not. Then cancelLaunch (it will not start after all) or, after
    // onLaunchReady, launchEnded (Nano comes back). One module holds Nano at a time.
    std::string holdNanoForLaunch();
    // Whether any module has a launch open (Module::launchOpen): running, parked or being cleaned up.
    bool launchOpen();
    void cancelLaunch();
    bool killNano();   // Services::killNano, for the Nano this module holds
    void launchEnded();
    // The launch has ended (or parked) and this module starts another at once: what the modules gave it
    // goes back (Module::onLaunchEnded), but Nano stays held. Then launchFds for the next one.
    void launchFollows();
    // The files a launch needs (Module::launchFilesReady, below), for the module that holds Nano:
    // whether every module has them ready; the ones that do not get them ready, and onLaunchFiles comes
    // once that is done, maybe before prepareLaunchFiles returns.
    bool launchFilesReady(const GameInfo& game);
    void prepareLaunchFiles(const GameInfo& game);
    // From the module that was asked: done, or why the launch cannot start.
    void launchFilesDone(const std::string& err);
    // For the module that holds Nano: the screen the game about to start or come back is for, told to
    // every module (Module::onLaunchScreen) before launchFds and before the game has a pid.
    void launchScreen(const std::string& output);
    // For the module that holds Nano, once onLaunchReady came: what the modules give this launch's
    // children (Module::launchFds), in module order.
    LaunchFds launchFds(const GameInfo& game);
    // The jail a launch's children get (Services::launchJail); both cleared first.
    void launchJail(std::vector<std::string>* mask, std::vector<std::string>* dirs);
    // A log in Nano's own folder, given before a spawn opens it (Services::giveNanoLog).
    bool giveNanoLog(const std::string& name);
    // Services::portRuns: before a port's first process, and once its last is gone.
    void portRuns(bool on);

    // The programs on the games drive (Module::programTrouble, mountPrograms, programsDone).
    std::string programTrouble(const std::vector<std::string>& argv);
    std::string mountPrograms(const std::vector<std::string>& argv, std::shared_ptr<ProgramMounts>* mounts);
    std::string programsDone(std::shared_ptr<ProgramMounts> mounts);
    // Module::coverDrive on every running module.
    void coverDrive(const std::string& drive, bool on);

    // The screen after a sleep (Services::wakeScreen, keepScreenOff, screenKeptOff, powerPressed).
    void wakeScreen(const std::string& why);
    void keepScreenOff(const std::string& why);
    bool screenKeptOff() const;
    bool powerPressed();

 private:
    friend class ModuleHost;
    Context(ModuleHost* host, size_t index, std::string name)
        : host_(host), index_(index), name_(std::move(name)) {}
    Services& services() const;

    ModuleHost* host_;
    size_t index_;
    std::string name_;
};

// ---- A module ----------------------------------------------------------------------------------

class Module {
 public:
    virtual ~Module() = default;

    // Its name: the file pair's name ("Perf" for src/modules/Perf.cpp). Unique.
    virtual const char* name() const = 0;

    // What it wants (above). Called once, before start.
    virtual void declare(Declarations&) {}
    // Reads its state, starts what it runs. False: the module is left out (logged). The host then takes
    // back its timers and nothing else, so it fails before it watches a descriptor or holds Nano.
    virtual bool start(Context&) { return true; }
    // The session is stopping (SIGTERM): stop what it started. Called in reverse name order.
    virtual void stop(Context&) {}

    // A request for one of its verbs (Request::name, Request::arg). Returns "ok", "error:<why>",
    // or "" to answer later with Context::answer.
    virtual std::string onRequest(Context&, const Request&) { return "error:not handled"; }
    // A uevent of a subsystem it declared.
    virtual void onUevent(Context&, const Uevent&) {}
    // A watched key's value changed ("" when removed).
    virtual void onKeyChanged(Context&, const std::string& /*key*/, const std::string& /*value*/) {}
    // A timer it set came due.
    virtual void onTimer(Context&, int /*id*/) {}
    // A descriptor it watches (Context::watchFd) is readable or hung up.
    virtual void onFdReady(Context&, int /*fd*/, int /*id*/) {}
    // Nano, which it held for a launch (Context::holdNanoForLaunch), has gone: the card is free.
    virtual void onLaunchReady(Context&) {}
    // Whether the files this launch needs are there (the ports are in their folder). False: the launch
    // waits, Nano's "Starting..." picture stays, and prepareLaunchFiles follows, which ends with
    // Context::launchFilesDone. Quick, and changes nothing: it is asked for a launch that may not come.
    // One module at a time is asked to prepare.
    virtual bool launchFilesReady(Context&, const GameInfo&) { return true; }
    virtual void prepareLaunchFiles(Context& ctx, const GameInfo&) { ctx.launchFilesDone(""); }
    // For the module that holds Nano: the files are ready, or why they cannot be (the module that says so
    // has told the user already).
    virtual void onLaunchFiles(Context&, const std::string& /*err*/) {}
    // A game is about to start, or a kept one to come back, on this screen: launch.json's "output", a
    // connector's name, or "" for the built-in one. Nano wrote it before it exited, so the screens may
    // have changed since. The game's pid follows, or onLaunchEnded when it does not start.
    virtual void onLaunchScreen(Context&, const std::string& /*output*/) {}
    // Descriptors for the launch's children (LaunchFd), asked for by the module that holds Nano once
    // the card is free and before it starts any child. The module keeps them open until
    // onLaunchEnded. At most one per child kind across the modules: a second is not passed on.
    virtual void launchFds(Context&, const GameInfo&, LaunchFds&) {}
    // The launch that held Nano has ended (Context::launchEnded, Context::launchFollows), on every
    // running module, before Nano or the next launch starts: what a module took for the launch goes
    // back (DUAL-1: the leases are revoked and the card's master dropped). Not when the session stops
    // during a launch: a module gives it back in its stop() then.
    virtual void onLaunchEnded(Context&) {}
    // The session closes the running game before a power-off or reboot (Session::power, OA-17). When
    // this module takes the close over, it returns how long the session should wait for the game to
    // end: the Launch module sends it to the launch's thimsy-stage, whose close ladder lets the game
    // save (QUIT or SIGTERM, then SIGTERM, then cgroup.kill; STAGE-2, W40-D1). `now`: Close Game's
    // cgroup.kill at once, with no save. *running is set when the game in front is closed this way;
    // left false (the default), the session signals its group itself (Supervisor::quitGame), also
    // beside a wait returned for launches parked behind the home.
    virtual Ms closeGame(Context&, bool /*now*/, bool* /*running*/) { return 0; }
    // A launch of this module's is still open: running, parked, or not yet cleaned up after. A
    // power-off or reboot closes it (closeGame) and goes on once none is, or the wait is over.
    virtual bool launchOpen(Context&) { return false; }

    // A power-off or reboot begins (Session::power), before the game is closed: how long at most the
    // shutdown may wait for something this module has to finish first, 0 for nothing. It goes on as
    // soon as holdsShutdown is false for every module. Not asked by the 12 s hold's forced power-off.
    virtual Ms beforeShutdown(Context&) { return 0; }
    virtual bool holdsShutdown(Context&) { return false; }

    // The session is about to eject a mounted drive (`eject:<id>`, its id in volumes.json): a module
    // that holds a mount of it lets go first, so the eject leaves nothing of the drive mounted. ""
    // lets the eject go on; anything else is why it cannot, and the eject answers error:<that>
    // with the drive left as it was. The Usb module detaches the drive's MTP slot here (W40-D8d).
    virtual std::string releaseDrive(Context&, const std::string& /*id*/) { return ""; }

    // ---- Programs that are files on the games drive (linux/docs/programs.md; the Programs module) ----
    // Why this command's programs cannot run, as programs::trouble writes it; "" when they can, and for a
    // command that is in the system. Quick: it goes by the last look at the drive.
    virtual std::string programTrouble(Context&, const std::vector<std::string>& /*argv*/) { return ""; }
    // Mounts them for a child that is about to start. "" with *mounts, which stays null when there is nothing
    // to mount; else why not, as above.
    virtual std::string mountPrograms(Context&, const std::vector<std::string>& /*argv*/,
                                      std::shared_ptr<ProgramMounts>* /*mounts*/) {
        return "";
    }
    // No process of that launch is left. A program that turned out damaged while it ran is said as above.
    virtual std::string programsDone(Context&, std::shared_ptr<ProgramMounts>) { return ""; }
    // The covers over what of the system's is on the drive at this path (io/DriveCovers.h), in the mount
    // namespaces of the module's own children: on once the drive is mounted, off before the session
    // unmounts it, on again when it stays.
    virtual void coverDrive(Context&, const std::string& /*drive*/, bool /*on*/) {}

    // Adds to the environment of each Nano the session starts (after the GPU pack's environment;
    // the session's ALSA_CARD is set after the modules, unless a contribution set one).
    virtual void nanoEnvironment(Context&, Env&) {}
    // Adds to the environment of a game (Services::gameEnvironment).
    virtual void gameEnvironment(Context&, const GameInfo&, Env&) {}

    // One of its declared sleep steps runs. Keep it short: the device waits.
    virtual void onSleepStep(Context&, SleepPhase, const std::string& /*id*/) {}
    // Non-empty while a sleep should be a doze instead (the screen off, the device up), e.g. "an MTP
    // copy runs". Read when a sleep is asked for and while dozing (after dozeReasonChanged).
    virtual std::string dozeReason(Context&) { return {}; }
    // Read with it when a doze begins: true where the doze is a sleep to the player, so Nano takes
    // no input and draws nothing (sys.thimsy.power.held), as in a sleep without a suspend.
    virtual bool dozeParksNano(Context&) { return false; }
};

// Every module the build found (src/modules/*.cpp through the generated modules.inc), by name.
std::vector<std::unique_ptr<Module>> makeModules();

// ---- The host ----------------------------------------------------------------------------------

// Holds the modules and routes the session's events to them. Session.cpp owns one.
class ModuleHost {
 public:
    ModuleHost() = default;
    explicit ModuleHost(std::vector<std::unique_ptr<Module>> modules);
    ~ModuleHost();
    ModuleHost(const ModuleHost&) = delete;
    ModuleHost& operator=(const ModuleHost&) = delete;

    // Sorts the modules by name (a second module of one name is left out), reads their
    // declarations, claims their verbs (a refused verb is logged; the module still runs), notes the
    // current value of every watched key, then starts each.
    void start(Services& services);
    // Stops the running modules, in reverse order. Their timers go.
    void stop();

    // The modules that run, by name.
    std::vector<std::string> names() const;
    const VerbTable& verbs() const { return verbs_; }
    // Every subsystem a running module declared.
    std::set<std::string> subsystems() const;
    // True when a running module watches a persist.* key or prefix.
    bool watchesPersistKeys() const;

    // A Verb::Module request: the owner's answer, "" when it answers later.
    std::string request(const Request& r);
    void uevent(const Uevent& ev);
    // A key's file in the run directory changed (any key; unwatched ones cost a lookup).
    void keyChanged(const std::string& key);
    // The persist file changed: every watched persist.* key is compared with its last value.
    void persistChanged();
    // Runs the timers that are due at services.now().
    void tick();
    // The earliest timer, or kNever.
    Ms nextDeadline() const;

    void nanoEnvironment(Env& env);
    void gameEnvironment(const GameInfo& game, Env& env);

    // A watched descriptor is ready: its module's onFdReady. An fd nobody watches is ignored.
    void fdReady(int fd);
    // Supervisor's BeginLaunch: the holding module's onLaunchReady.
    void launchReady();
    // Module::launchFilesReady on every running module, and prepareLaunchFiles on the first that says no
    // (launchFilesDone with nothing left to do when none does).
    bool launchFilesReady(const GameInfo& game);
    void prepareLaunchFiles(const GameInfo& game);
    void launchFilesDone(const std::string& err);
    // Module::onLaunchScreen on each running module, in order.
    void launchScreen(const std::string& output);
    // Module::launchFds on each running module, in order.
    LaunchFds launchFds(const GameInfo& game);
    // Module::closeGame on each running module in turn, until one takes it: its wait, or 0.
    Ms closeGame(bool now, bool* running = nullptr);
    // Module::launchOpen of any running module.
    bool launchOpen();
    // Module::beforeShutdown on every running module: the longest wait. holdsShutdown of any.
    Ms beforeShutdown();
    bool holdsShutdown();
    // Module::releaseDrive on each running module in turn: the first refusal, or "".
    std::string releaseDrive(const std::string& id);
    // Module::programTrouble, mountPrograms and programsDone on each running module: the first that says more
    // than "".
    std::string programTrouble(const std::vector<std::string>& argv);
    std::string mountPrograms(const std::vector<std::string>& argv, std::shared_ptr<ProgramMounts>* mounts);
    std::string programsDone(const std::shared_ptr<ProgramMounts>& mounts);
    // Module::coverDrive on every running module.
    void coverDrive(const std::string& drive, bool on);

    // The running modules' sleep steps (SleepContext::moduleSteps).
    std::vector<ModuleStep> sleepSteps() const;
    // StepKind::Module: runs ModuleStep::hook.
    void runSleepStep(int hook);
    // "<Module>: <reason>" for the first module holding a doze, or "".
    std::string dozeReason();
    bool dozeParksNano();

 private:
    friend class Context;
    struct Entry {
        std::unique_ptr<Module> module;
        std::string name;
        Declarations decl;
        bool running = false;
        std::unique_ptr<Context> ctx;
    };
    struct Hook {
        size_t entry;
        SleepPhase phase;
        int rank;
        std::string id;
    };

    // Module::onLaunchEnded on each running module, then the session's launchEnded (Nano back).
    void endLaunch();
    void giveBackLaunch();   // the first half alone (Context::launchFollows)
    // Runs f() for a running module, logging what it throws. False when it is not running or threw.
    template <class F>
    bool call(size_t i, const char* what, F&& f);
    // Compares a watched key's value with the last one seen, and tells the modules that watch it.
    void check(const std::string& key, const std::string& value);
    bool watched(const std::string& key) const;

    Services* services_ = nullptr;
    std::vector<Entry> entries_;
    std::vector<Hook> hooks_;
    VerbTable verbs_;                                // owner: the index in entries_
    std::map<std::pair<size_t, int>, Ms> timers_;    // (entry, id) -> when
    std::map<std::string, std::string> seen_;        // watched key -> its last value
    std::map<int, std::pair<size_t, int>> fds_;      // watched fd -> (entry, id)
    static constexpr size_t kNoOwner = static_cast<size_t>(-1);
    size_t launchOwner_ = kNoOwner;                  // the module holding Nano for a launch
    bool stopped_ = false;
};

}  // namespace session
}  // namespace thimsy
