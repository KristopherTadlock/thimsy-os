// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PortsFolder: which drive's ports are at /storage/ports, and the move of older ones there (core/PortsFolder.h
// has the place and root's steps, linux/docs/session.md the whole; CU-PORTS-FOLDERS).
//
//   - When a drive comes, at once: the folder of the drive meant for the ports is mounted at /storage/ports, so
//     Nano lists them. Looked at again at every launch that needs it, since the folder may have been deleted and
//     made again over USB. It changes to another drive only while no port runs or is parked.
//   - Programs run from it only in the view of a port and of PortMaster (core/LaunchViews.h, ViewExec).
//   - When D61ports asks (kKeyPrepare), after the deferred services. "move": what an older system's image on the
//     drive has, and what the plain folder has, moves into the drive's folder, one after the other. "files":
//     run-port prepares PortMaster's control folder and the ports' home, as the user and with the folders of a
//     launched port, so that no first start waits (CU-PM-READY-8, -14). Both at the lowest priority but while the
//     setup wizard is up (kKeySetup). A drive that comes later gets its move by itself.
//   - A port and PortMaster wait for a move that is under way, raised, and for one that was not tried since the
//     start, with Nano's "Starting..." picture on the screen (Module::launchFilesReady). Where it cannot be done
//     they start all the same, and the home says why afterwards. Only PortMaster without a drive and without room
//     on the device does not start.
//   - During a move Syncthing's daemon does not run (modules/Syncthing.h, kHoldKey): it must not take a port that
//     is half there for the user's.
//   - Before a drive is ejected its folder is unmounted, or the eject refused while a port or PortMaster uses it.
//     That is needed: the drive's own unmount would go through with the port's files open. A quiet job ends for
//     an eject and a power-off, since every step can be done again. A drive that is pulled out takes it away.
//   - Publishes sys.thimsy.ports.drive: the id of the drive, "" for the plain folder.
//
// The jobs run in one child at a time; a lock file keeps a session that was started again from running a second
// one beside it.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "core/PortsFolder.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace portsfolder {

constexpr const char* kKeyDrive = "sys.thimsy.ports.drive";
// D61ports' question, "move" or "files", and the answer. "move:yes" when everything is over, "move:none" when there
// was nothing, "move:left" when something stays where it was. "files:yes" once they are ready, "files:none" when
// there will be none now.
constexpr const char* kKeyPrepare = "sys.thimsy.ports.prepare";
constexpr const char* kKeyPrepared = "sys.thimsy.ports.prepared";
constexpr const char* kAskMove = "move";
constexpr const char* kAskFiles = "files";
constexpr const char* kRunPort = "/usr/share/thimsy/portmaster/run-port";   // --prepare, --move
constexpr const char* kKeyVolumes = "sys.thimsy.volumes.serial";
constexpr const char* kKeyEmuCard = "persist.gammaos.nano.emu_sd_card";   // Nano's: the emulators' files' card
constexpr const char* kKeySetup = "sys.gammaos.nano.setup_active";   // Nano's: "1" while the setup wizard is up
constexpr const char* kKeyShutdown = "sys.thimsy.shutdown_started";
constexpr const char* kVolumesFile = "/run/thimsy/volumes.json";
constexpr const char* kLogFile = "/run/thimsy/log/ports.log";
constexpr const char* kLockFile = "/run/thimsy-ports.lock";
constexpr const char* kPortDefinition = "portmaster";   // the ports' (mods/emulators/portmaster.json)
// The launch_failed notice's arguments, which Nano turns into its text (nano/NanoPrompt.h).
constexpr const char* kNoticeRoom = "ports_room";
constexpr const char* kNoticeDamaged = "ports_damaged";

constexpr Ms kStepLimitMs = 15 * 60 * 1000;   // a card that hangs
constexpr Ms kMoveLimitMs = 60 * 60 * 1000;   // the copy: gigabytes, from and to the same card
constexpr Ms kAgainMs = 3000;                 // after an eject that did not happen
constexpr Ms kStillLookMs = 250;              // while Syncthing's daemon ends
constexpr Ms kStillWaitMs = 12000;            // its module kills it after 10 s
constexpr Ms kShareAgainMs = 200;             // PortsSystem::setShare, until the job ends
constexpr int kStopWaitMs = 150;              // the session's thread waits for a job an eject ends
constexpr int kEjectWaitMs = 800;             // the same, for the unmount

// What the module does to the system; the tests have their own.
class PortsSystem {
 public:
    virtual ~PortsSystem() = default;
    // The drive whose folder is mounted at /storage/ports, "" for the plain folder. A mount that is none of
    // theirs (its folder was deleted, its drive has gone) is taken away.
    virtual std::string boundDrive(const std::vector<Drive>& drives) = 0;
    // The folder at /storage/ports is the one the drive has now.
    virtual bool isCurrent(const Drive& d) = 0;
    // Mounts the drive's folder there, made when it is missing. 0 or an errno value.
    virtual int bind(const Drive& d) = 0;
    virtual int unbind(int waitMs) = 0;
    virtual int detach() = 0;
    virtual bool hasImage(const Drive& d) = 0;
    virtual bool hasScripts(const Drive& d) = 0;
    // The plain folder has something in it, also while a drive's is mounted over it.
    virtual bool plainHasContents() = 0;
    // PortMaster can start in the plain folder: it is there already, or there is room for it.
    virtual bool folderServes() = 0;
    // Each starts a child; done runs on the loop once it has ended. -1 when it could not start.
    virtual pid_t startOpen(Source source, const Drive& d, SpawnSpec spec, std::function<void(Result)> done) = 0;
    virtual pid_t startCopy(Source source, const Drive& d, SpawnSpec spec, std::function<void(Result)> done) = 0;
    virtual pid_t startClose(Source source, const Drive& d, Result moved, SpawnSpec spec,
                             std::function<void(Result)> done) = 0;
    virtual pid_t startFiles(SpawnSpec spec, std::function<void(Result)> done) = 0;
    // A job's share of the processor and the disk: the usual one once a launch waits for it, the lowest again
    // when setup has ended. Asked again until the job ends: one that has just started has no session of its own
    // yet, or lowers itself after the first time.
    virtual void setShare(pid_t pid, bool usual) = 0;
    // Ends a job at once, with what it has mounted, so that the drive can go. False when it has not ended after
    // waitMs. `done` comes later all the same.
    virtual bool stopJob(pid_t pid, int waitMs) = 0;
    // What the drive still has in memory goes to it, in a child.
    virtual void syncSoon() = 0;
};

// A port (true) or PortMaster (true, *browser).
bool needsPorts(const GameInfo& game, bool* browser);
// Whether a port or PortMaster is in parked.json (the Launch module's), one that still closes included.
bool portsParked(const std::string& parkedJson);
// How a job gives way to everything else: not at all during setup, or when a launch waits for it.
void giveWay(SpawnSpec* spec);

}  // namespace portsfolder

// The device's; with fake hardware the module does nothing. A test gives its own system.
std::unique_ptr<Module> makePortsFolderModule();
std::unique_ptr<Module> makePortsFolderModule(std::unique_ptr<portsfolder::PortsSystem> system);

}  // namespace session
}  // namespace thimsy
