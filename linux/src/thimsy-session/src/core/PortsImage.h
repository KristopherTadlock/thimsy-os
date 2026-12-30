// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PortMaster's file system (OA-55 Q22; docs/linux/DECISIONS.md CU-PORTS-IMAGE; linux/docs/session.md, "The
// ports' image file"): an ext4 image file on the drive that holds the games,
//
//   <drive>/Thimsy/PortMaster.img    mounted at /storage/ports
//
// because exFAT and FAT keep neither the links nor the execute bits ports need, and the data partition,
// where /storage/ports is a plain folder otherwise, has 128 MiB. That is less than kFolderNeeds, so without a
// card to put the image on PortMaster does not start (NoRoom), and the folder serves only what is in it already.
//
// How the image is laid out. exFAT allocates gigabytes at once (fallocate marks clusters, it writes
// nothing), but it keeps one "valid length" for a file: the first write past it writes zeros over the
// whole gap before it, with the file locked. An ext4 file system made the usual way writes at its end and
// in its middle (backup superblocks, the journal, folders spread over the groups), which would write the
// whole image once. So this one is filled from the front:
//   - one flex group for the whole image (-G), so every inode and folder is at the front and the block
//     allocator, which starts at the inode's flex group, goes up from there;
//   - no backup superblocks (sparse_super2 with none) and the journal beside the other metadata
//     (packed_meta_blocks);
//   - mounted with mb_optimize_scan=0 (the allocator then takes the next group, not any fitting one).
// It is made as a sparse file in memory, and only its blocks that hold something are written to the card.
// sparse_super2 cannot grow while it is mounted, so the image grows before PortMaster starts, never while
// it runs.
//
// This file has the rules and the order of the steps, through PortsIo; io/PortsImageIo.h is the device's,
// and modules/PortsImage.h says when they run.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {
namespace portsimage {

constexpr const char* kPortsDir = "/storage/ports";
constexpr const char* kDataDir = "/storage";
constexpr const char* kImageDir = "Thimsy";                       // on the drive
constexpr const char* kImageName = "Thimsy/PortMaster.img";       // on the drive
constexpr const char* kNewImageName = "Thimsy/PortMaster.img.new";   // until it is complete
// The old plain folder once everything in it is in the image, with the image's UUID after it, until it is
// removed. It gets this name in one step, so a folder that is used again (a start without the card) is a new
// one, which no later removal takes.
constexpr const char* kOldPorts = "/storage/.ports-moved-";
// The images this device made or has checked in full, one UUID a line (nano's config folder, which no
// launch sees).
constexpr const char* kKnownImages = "/storage/.config/thimsy/ports-images";
// The image's superblock while resize2fs runs. That writes it in pieces, and the image has no backup of it: one
// cut between two pieces no e2fsck opens again.
constexpr const char* kSavedHead = "/storage/.config/thimsy/ports-image-head";
// Root's own (mode 0700): the new file system before it is written out, and the image while it is filled.
constexpr const char* kWorkDir = "/run/thimsy-ports";
constexpr const char* kLabel = "ThimsyPorts";

constexpr uint64_t kMiB = 1024ull * 1024;
constexpr uint64_t kGiB = 1024ull * kMiB;
// The free room PortMaster starts with where the card has it. Allocating it costs nothing on exFAT, and
// PortMaster does not look for room before an install.
constexpr uint64_t kWantFree = 4 * kGiB;
// FAT writes zeros over everything a file is given (about a minute for each GB on a card), and holds no
// file of 4 GB.
constexpr uint64_t kWantFreeFat = 1 * kGiB;
constexpr uint64_t kMaxFileFat = 4 * kGiB - 64 * kMiB;
// Never more than this share of what the card and the image have free together: the games come first.
constexpr uint64_t kShare = 4;
// PortMaster (60 MB), its pictures (95 MB) and a few small ports.
constexpr uint64_t kMinImage = 512 * kMiB;
constexpr uint64_t kLeaveOnCard = 256 * kMiB;
// The image made after a start, before anybody asked for ports (Goal::Ahead): small, for the many who never
// use them (CU-PROGRAMS-12). PortMaster's first start grows it. During the setup wizard it gets a start's own
// size at once (Job::setup, CU-PM-READY-15).
constexpr uint64_t kAheadImage = 640 * kMiB;
constexpr uint64_t kStep = 64 * kMiB;       // sizes are multiples of it
constexpr uint64_t kMinGrow = 256 * kMiB;   // growing by less is not worth the check it needs
// What the plain folder needs for PortMaster to start there.
constexpr uint64_t kFolderNeeds = 160 * kMiB;

// ---- The drives ----------------------------------------------------------------------------------

struct Drive {
    std::string id;
    std::string path;   // /storage/<id>
    std::string fs;
    bool bootDisk = false;
    bool writable = false;
};
// The mounted drives of volumes.json.
std::vector<Drive> parseDrives(const std::string& volumesJson);
const Drive* driveById(const std::vector<Drive>& drives, const std::string& id);
// The drive whose image is used, or gets one: of those that have an image the one for the emulators'
// files (emuCard, its id, with "#" and its serial where Nano knows that), else the boot card's, else the
// first; without an image anywhere the same choice among all of them. nullptr when no writable drive is there.
const Drive* chooseDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                         const std::function<bool(const Drive&)>& hasImage, bool* has);
// The drive that gets an image ahead of time: only the one meant for it, the emulators' files' card, or the
// boot card without one. A stick that happens to be in, or the boot card while the other is out, waits for the
// user's own start. nullptr also when a drive has an image already.
const Drive* aheadDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                        const std::function<bool(const Drive&)>& hasImage);
std::string imageOn(const Drive& d);
// The drive's path of an image file's path ("" when it is not one).
std::string driveOfImage(const std::string& imagePath);

// ---- Sizes ---------------------------------------------------------------------------------------

// A new image's size on a drive with cardFree bytes free; 0: no room for one.
uint64_t newImageSize(const std::string& fs, uint64_t cardFree);
// The same for one made ahead of time: kAheadImage, or 0 on FAT, which writes zeros over all of it, and where
// a start would not give it that much either (under 2.5 GB free). setup: newImageSize under the same rules.
uint64_t aheadImageSize(const std::string& fs, uint64_t cardFree, bool setup);
// What an image of `size` bytes with imageFree free should grow to; 0: it stays as it is.
uint64_t grownImageSize(const std::string& fs, uint64_t size, uint64_t imageFree, uint64_t cardFree);

// ---- The file system in the image ----------------------------------------------------------------

struct Ext4Super {
    std::string uuid;   // lower case, dashed
    uint64_t bytes = 0;
    uint64_t freeBytes = 0;
    uint32_t compat = 0;
    uint32_t incompat = 0;
    uint32_t roCompat = 0;
};
// The first 2048 bytes of the image. False when it is no ext4 file system.
bool parseExt4Super(std::string_view head, Ext4Super* out);
// Only the features an image of ours has are mounted: the file is where a computer and a game can write,
// and the less of ext4 a strange one reaches, the better.
bool knownFeatures(const Ext4Super& s);
std::vector<std::string> mke2fsArgs(const std::string& file);
// mount(2)'s data, for a kernel that knows mb_optimize_scan (5.16) or not.
std::string mountData(bool optimizeScan);

// ---- The steps -----------------------------------------------------------------------------------

// What a job has to reach.
enum class Goal {
    Attach,    // a drive came: its image is mounted when that is quick; nothing is made or repaired
    Ahead,     // after a start, D61ports asked: made too, small but in setup, while nobody waits; nothing is repaired
    // PortMaster's control folder and the ports' home as a port's start leaves them. run-port does it, in what a
    // launched port sees (modules/PortsImage.cpp), not runJob.
    Files,
    Port,      // a port starts: also made; where it cannot be, the port starts in the plain folder
    Browser,   // PortMaster starts: also made, and grown when it is nearly full
};
const char* toString(Goal g);
// Nobody asked for it on the screen: it gives way to everything, a power-off and an eject do not wait for it,
// and when it fails, the start that needs it tries again.
inline bool isQuiet(Goal g) { return g == Goal::Ahead || g == Goal::Files; }

// How a job ended; also its child's exit status.
enum class Result {
    Mounted = 0,
    Folder = 10,       // no image, and the plain folder serves
    NoRoom = 11,       // neither has room
    Damaged = 12,      // the image cannot be repaired, or is no image of ours: left as it is
    NeedsRepair = 13,  // Attach, Ahead: left to the next start
    Failed = 14,       // the image could not be made or mounted
};
const char* toString(Result r);
Result resultFrom(int exitCode);

enum class Kind { None, File, Folder, Other };   // Other: a link among them

// The system calls and programs. An int result is 0 or an errno value.
class PortsIo {
 public:
    virtual ~PortsIo() = default;
    virtual Kind kind(const std::string& path) = 0;   // no link followed
    virtual bool freeBytes(const std::string& path, uint64_t* free) = 0;
    virtual bool readHead(const std::string& path, std::string* head, uint64_t* size) = 0;
    // The superblock of a head readHead gave, back in its place.
    virtual int writeSuper(const std::string& path, const std::string& head) = 0;
    // Made when missing: nano's (0755), or root's own (0700).
    virtual int makeFolder(const std::string& path, bool nanos) = 0;
    // The file at path (made when missing, no link followed) has this size and the room for it.
    virtual int allocate(const std::string& path, uint64_t size) = 0;
    virtual int makeSparse(const std::string& path, uint64_t size) = 0;
    // Writes the blocks of `from` that hold something into `to`, at their places.
    virtual int writeBlocks(const std::string& from, const std::string& to) = 0;
    // A program's exit status, or -1.
    virtual int run(const std::vector<std::string>& argv) = 0;
    // A file system that is still mounted somewhere is mounted here too, never a second time beside itself.
    virtual int mountImage(const std::string& image, const std::string& at) = 0;
    // A loop device has the file: its file system is mounted, if only in a launch's namespace.
    virtual bool inUse(const std::string& image) = 0;
    virtual int unmount(const std::string& at) = 0;
    // The top folder of a mounted image: nano's, 0755.
    virtual int giveToNano(const std::string& path) = 0;
    virtual int rename(const std::string& from, const std::string& to) = 0;
    virtual int removeFile(const std::string& path) = 0;
    // The folder and everything in it. No other file system is entered.
    virtual int removeFolder(const std::string& path) = 0;
    virtual bool hasContents(const std::string& path) = 0;
    virtual int copyContents(const std::string& from, const std::string& to) = 0;
    virtual int syncAt(const std::string& path) = 0;   // the file system path is on
    virtual std::string readText(const std::string& path) = 0;
    virtual int writeText(const std::string& path, const std::string& text) = 0;   // durable
    virtual void log(const std::string& line) = 0;
};

struct Job {
    Goal goal = Goal::Attach;
    Drive drive;            // id "" for none
    bool mounted = false;   // the drive's image is mounted now, and is to grow (Goal::Browser)
    // A port or PortMaster is parked behind the home. In the plain folder it goes on writing there, so what
    // is there does not move.
    bool parked = false;
    bool setup = false;     // Goal::Ahead while the setup wizard is up: the image gets its full size
};

// Carries a job out. It may take minutes: the module runs it in a child.
Result runJob(PortsIo& io, const Job& job);

// Whether PortMaster can start in the plain folder: it is there already, or there is room for it.
bool folderServes(PortsIo& io);

}  // namespace portsimage
}  // namespace session
}  // namespace thimsy
