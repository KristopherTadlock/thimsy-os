// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Where the ports are (docs/linux/DECISIONS.md CU-PORTS-FOLDERS; linux/docs/session.md, "The ports' folder"):
// ordinary folders on the drive that holds the games,
//
//   <drive>/ROMs/ports        Name.sh beside name/, gamelist.xml, PortMaster/, .home/
//
// mounted at /storage/ports, where ports and PortMaster look. Nothing is set aside for them, and what is deleted
// is free at once. Without a drive /storage/ports is a plain folder of the data partition, which is small: under
// kFolderNeeds PortMaster does not start.
//
// Older systems kept the ports in an ext4 image file, <drive>/Thimsy/PortMaster.img, since exFAT and FAT keep no
// links. What is in one, and what the plain folder has when a drive comes, moves into the folder: a step of root's
// that shows it (openSource), the copy, which run-port does as the ports' user (ports-files.py), and a step of
// root's that deletes the source once all of it is over (closeSource). Each can be cut and done again.
//
// This file has the rules and root's steps, through MoveIo; io/PortsFolderIo.h is the device's, and
// modules/PortsFolder.h says when they run.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {
namespace portsfolder {

constexpr const char* kPortsDir = "/storage/ports";
constexpr const char* kDataDir = "/storage";
constexpr const char* kImageDir = "Thimsy";                 // on the drive
constexpr const char* kImageName = "Thimsy/PortMaster.img";   // on the drive
// Root's own, passed through by the ports' user: what the copy reads is mounted in it.
constexpr const char* kWorkDir = "/run/thimsy-ports";
constexpr const char* kImageAt = "/run/thimsy-ports/image";
constexpr const char* kPlainAt = "/run/thimsy-ports/plain";
constexpr const char* kDataAt = "/run/thimsy-ports/data";
// What the plain folder needs for PortMaster to start there.
constexpr uint64_t kFolderNeeds = 160ull * 1024 * 1024;

// ---- The drives ----------------------------------------------------------------------------------

struct Drive {
    std::string id;
    std::string path;   // /storage/<id>
    std::string fs;
    bool bootDisk = false;
    bool writable = false;   // and never NTFS, which gets no ports
};
// The mounted drives of volumes.json.
std::vector<Drive> parseDrives(const std::string& volumesJson);
const Drive* driveById(const std::vector<Drive>& drives, const std::string& id);
// The drive whose folder is used. One that has ports goes before one that has none: a card that is chosen for the
// emulators' files later must not take the user's ports off the list. Among them the emulators' files' card
// (emuCard, its id, with "#" and its serial where Nano knows that), then the boot card, then the first. Without
// ports only the one meant for them counts, the first of these or the boot card when none is chosen, and not a
// stick that happens to be in, or the boot card while the other is out; with `any` those too. nullptr for the
// plain folder.
const Drive* chooseDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                         const std::function<bool(const Drive&)>& hasPorts, bool any);
std::string imageOn(const Drive& d);

// ---- The image of older systems ------------------------------------------------------------------

struct Ext4Super {
    std::string uuid;         // lower case, dashed
    uint64_t bytes = 0;
    uint32_t mountedAt = 0;   // for writing, the last time: neither a check nor a read-only mount changes it
    uint32_t compat = 0;
    uint32_t incompat = 0;
    uint32_t roCompat = 0;
};
// The first 2048 bytes of the image. False when it is no ext4 file system.
bool parseExt4Super(std::string_view head, Ext4Super* out);
// Only the features an image of ours has are mounted: the file is where a computer and a game can write,
// and the less of ext4 a strange one reaches, the better.
bool knownFeatures(const Ext4Super& s);
// Which state of the image this is, for the copy: it goes on where it was cut while this stays.
std::string imageKey(const Ext4Super& s);

// ---- The steps -----------------------------------------------------------------------------------

enum class Source {
    Image,   // <drive>/Thimsy/PortMaster.img
    Plain,   // the plain folder, under the drive's
};
const char* toString(Source s);
// ports-files.py's name for it, and where it is mounted for the copy.
const char* moveName(Source s);
const char* mountedAt(Source s);

// How a step ended; also its child's exit status (package/thimsy-portmaster/ports-files.py has the same).
enum class Result {
    Done = 0,
    NoRoom = 11,    // the drive has too little: nothing or a part is over, and the source stays
    Damaged = 12,   // the image cannot be repaired, or is no image of ours: left as it is
    Kept = 13,      // something in it cannot be moved: it stays
    Failed = 14,    // anything else, and a step that was ended
};
const char* toString(Result r);
Result resultFrom(int exitCode);

enum class Kind { None, File, Folder, Other };   // Other: a link among them

// The system calls and programs. An int result is 0 or an errno value.
class MoveIo {
 public:
    virtual ~MoveIo() = default;
    virtual Kind kind(const std::string& path) = 0;   // no link followed
    virtual bool readHead(const std::string& path, std::string* head, uint64_t* size) = 0;
    // A program's exit status, or -1.
    virtual int run(const std::vector<std::string>& argv) = 0;
    virtual int mountImage(const std::string& image) = 0;   // read-only, at kImageAt
    virtual int mountPlain() = 0;                           // the folder under the drive's, at kPlainAt
    virtual int unmount(const std::string& at) = 0;
    virtual bool hasContents(const std::string& path) = 0;
    virtual int emptyFolder(const std::string& path) = 0;   // no link followed, no other file system entered
    virtual int removeFile(const std::string& path) = 0;
    // What the making of images left on the data partition: a moved folder, its notes.
    virtual void removeLeftovers() = 0;
    virtual void syncAll() = 0;
    virtual void log(const std::string& line) = 0;
};

// Both may take minutes: the module runs them in a child.
Result openSource(MoveIo& io, Source source, const Drive& drive);
// moved: how the copy ended. The source is deleted only after Done.
Result closeSource(MoveIo& io, Source source, const Drive& drive, Result moved);

}  // namespace portsfolder
}  // namespace session
}  // namespace thimsy
