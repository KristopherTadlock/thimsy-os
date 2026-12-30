// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PortsImage: when the ports' image file is mounted, made, grown and let go (OA-55 Q22; core/PortsImage.h
// has the image and the steps, linux/docs/session.md the whole).
//
//   - After Nano's first frame, and when a drive comes: the image a drive has is mounted at /storage/ports,
//     so Nano's home lists the ports. Nothing is made then, and nothing that takes long is repaired.
//   - When D61ports asks (kKeyPrepare), after the deferred services: what a first port would wait for is done
//     ahead, at the lowest priority (CU-PM-READY-8). "image": a small image on the drive meant for it, if no
//     drive has one. "files": run-port prepares PortMaster's control folder and the ports' home, as the user and
//     with the folders of a launched port. A launch that needs the ports meanwhile waits for the job, raised;
//     an eject and a power-off end it, since every step can be done again. While the setup wizard is up
//     (kKeySetup) the work has the usual priority, and the image its full size (CU-PM-READY-15).
//   - Before PortMaster or a port starts: the image is made, if no drive has one (what the plain folder has
//     moves in), and mounted, if it is not yet; for PortMaster it also grows. Where it cannot be made, a port
//     starts in the plain folder, and the next port does not try again. The launch waits, with Nano's "Starting..." picture on
//     the screen (Module::launchFilesReady). A launch that cannot start says why on Nano's home.
//   - While a job moves the plain folder into an image, or grows the image, Syncthing's daemon does not run
//     (modules/Syncthing.h, kHoldKey): the job starts once the Syncthing module says so.
//   - Before a drive is ejected: it is unmounted, or the eject is refused while something uses it. A drive
//     that is pulled out takes it away at once.
//   - Power off: init's rcK unmounts everything under /storage in reverse order, the image before its
//     drive; the session waits for a job that still runs. A sleep needs nothing: the session's sync covers
//     every file system, and the drives stay mounted.
//   - Publishes sys.thimsy.ports.image: the id of the drive whose image is mounted, "" for the plain folder.
//
// The jobs run in one child at a time (they may take minutes); a lock file keeps a session that was started
// again from running a second one beside it.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "core/PortsImage.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace portsimage {

constexpr const char* kKeyImage = "sys.thimsy.ports.image";
// D61ports' question, "image" or "files", and the answer: "image:yes" once an image is mounted, "files:yes" once
// they are ready, ":none" when there will be none now.
constexpr const char* kKeyPrepare = "sys.thimsy.ports.prepare";
constexpr const char* kKeyPrepared = "sys.thimsy.ports.prepared";
constexpr const char* kAskImage = "image";
constexpr const char* kAskFiles = "files";
constexpr const char* kRunPort = "/usr/share/thimsy/portmaster/run-port";   // --prepare: all but the port
constexpr const char* kKeyVolumes = "sys.thimsy.volumes.serial";
constexpr const char* kKeyFirstFrame = "sys.thimsy.nano.first_frame";
constexpr const char* kKeyEmuCard = "persist.gammaos.nano.emu_sd_card";   // Nano's: the emulators' files' card
constexpr const char* kKeySetup = "sys.gammaos.nano.setup_active";   // Nano's: "1" while the setup wizard is up
constexpr const char* kKeyShutdown = "sys.thimsy.shutdown_started";
constexpr const char* kVolumesFile = "/run/thimsy/volumes.json";
constexpr const char* kLogFile = "/run/thimsy/log/ports.log";
constexpr const char* kLockFile = "/run/thimsy-ports.lock";
// PortMaster's own definition (mods/emulators/portmaster-gui.json).
constexpr const char* kBrowserDefinition = "portmaster-gui";
constexpr const char* kPortDefinition = "portmaster";   // the ports' (mods/emulators/portmaster.json)
// The launch_failed notice's arguments, which Nano turns into its text (nano/NanoMenuPrompt.cpp).
constexpr const char* kNoticeRoom = "ports_room";
constexpr const char* kNoticeDamaged = "ports_damaged";

constexpr Ms kJobLimitMs = 15 * 60 * 1000;   // a card that hangs
constexpr Ms kCloseWaitMs = 15000;           // a power-off waits so long for a job
constexpr Ms kAttachAgainMs = 3000;          // after an eject that did not happen
constexpr Ms kStillLookMs = 250;              // while Syncthing's daemon ends
constexpr Ms kStillWaitMs = 12000;           // its module kills it after 10 s
constexpr Ms kShareAgainMs = 200;            // PortsSystem::setShare, until the job ends
constexpr int kStopWaitMs = 150;             // the same, for a quiet job an eject ends
constexpr int kEjectWaitMs = 800;            // the session's thread waits: under a second

// What the module does to the system; the tests have their own.
class PortsSystem {
 public:
    virtual ~PortsSystem() = default;
    // The image file mounted at /storage/ports, "" for none.
    virtual std::string mountedImage() = 0;
    virtual bool hasImage(const Drive& d) = 0;
    // The mounted image is nearly full and its drive has room.
    virtual bool shouldGrow(const Drive& d) = 0;
    virtual bool folderServes() = 0;
    // Starts a job in a child; done runs on the loop once it has ended. -1 when it could not start.
    virtual pid_t startJob(const Job& job, std::function<void(Result)> done) = 0;
    // Goal::Files, in a child: Mounted when they are ready. -1 when it could not start.
    virtual pid_t startFiles(bool setup, std::function<void(Result)> done) = 0;
    // A quiet job's share of the processor and the disk: the usual one once a launch waits for it, the lowest
    // again when setup has ended. Asked again until the job ends: one that has just started has no session of
    // its own yet, or lowers itself after the first time.
    virtual void setShare(pid_t pid, bool usual) = 0;
    virtual void cancelJob(pid_t pid) = 0;
    // Ends a quiet job at once, with what it was making on the drive at drivePath ("" for nothing), so that the
    // drive can go. False when it has not ended after waitMs. `done` comes later all the same.
    virtual bool stopJob(pid_t pid, const std::string& drivePath, int waitMs) = 0;
    // What a job that did not end well was making on the drive at drivePath: an image that is not whole.
    virtual void dropHalfImage(const std::string& drivePath) = 0;
    virtual int unmount(int waitMs) = 0;   // 0 or an errno value
    virtual int detach() = 0;
    // What the image still has in memory goes to the card, in a child.
    virtual void syncSoon() = 0;
};

// What a launch needs: true with *goal for a port and for PortMaster.
bool needsPorts(const GameInfo& game, Goal* goal);
// How a job gives way: until a launch waits for it (PortsSystem::setShare), and not at all for one's own, or
// during setup, where nothing else needs the device.
void giveWay(Goal goal, bool setup, SpawnSpec* spec);
// Whether a port or PortMaster is in parked.json (the Launch module's), one that still closes included.
bool portsParked(const std::string& parkedJson);

}  // namespace portsimage

// The device's; with fake hardware the module does nothing. A test gives its own system.
std::unique_ptr<Module> makePortsImageModule();
std::unique_ptr<Module> makePortsImageModule(std::unique_ptr<portsimage::PortsSystem> system);

}  // namespace session
}  // namespace thimsy
