// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Drives and volumes (IMPLEMENTATION F.1; plan 7.3; decisions I39, I40, I44). Pure: the loop
// describes each block device (sysfs, its partition table entry and its filesystem, read by the
// io layer) and runs the actions this returns.
//
// Which block devices are drives, per partition (classify()):
//   - never virtual devices (loop, ram, zram, dm, md, nbd, mtdblock, sr), an eMMC's hardware
//     partitions (mmcblkNbootM, mmcblkNrpmb), or anything on an eMMC (device/type MMC);
//   - never a whole disk that has partitions, nor anything under 1 MiB (extended-partition stubs);
//   - on a GPT disk, only the types Android's vold mounts: Microsoft basic data and Linux
//     filesystem data. So Linux reserved (the games entry D60firstboot is still making), Linux
//     home (a "data" partition, on any card), root and the rest are never mounted;
//   - on an MBR disk, not the types of a PC's own partitions: EFI system (a Ventoy or Rufus stick has
//     one beside its real partition), Windows recovery, swap, and members of an LVM or RAID set, whose
//     other disks a write here would leave behind;
//   - on the boot disk (from /run/thimsy/bootdisk, as S00base resolved it), only the partition
//     named "games" typed basic data; when its type can't be read, not even that;
//   - a partition named "info" of at most 2 MiB is never a drive, whether or not the table was
//     read: a never-booted Thimsy card's README stub (OA-33, W8-SMALL-10), basic data until its
//     first boot retypes it. A larger partition that happens to be named info is not a stub;
//   - when the disk's table can't be read, or has the partition somewhere else, with another length or
//     not at all, no partition of it. The kernel is started with `gpt`: on a card that was a GPT card
//     once and then got another system's MBR image, it finds the old GPT at the card's end and shows
//     the old partitions, which lie across the new ones. Mounting or repairing one would destroy what
//     is there now.
// A drive's id is its filesystem serial: FAT and exFAT "XXXX-XXXX" (upper case, as vold and blkid
// print it), ext4 its UUID (lower case, dashed). An all-zero serial is no id (plan 7.3). Drives
// with the same id are clones of one card and count as that card (OA-64 A54, replacing decision
// 17's refusal of both): one is used and the others are left unused ("duplicate") until it goes.
// The one used is the one attached first: a mounted drive (a mount a respawned session adopted
// included) keeps its place, then one being checked, else the earliest to arrive. At start the drives
// arrive in slot order (D10cards and coldplug() walk /sys/class/block by name: mmcblk1, mmcblk2,
// then sda...), so there the lower slot wins (decided by the coordinator, for owner audit). When
// the one used goes, or its check or mount fails, the next is used in its place. An ejected one
// keeps its place until it is taken out.
// A drive that was not cleanly unmounted is checked first (OA-13; vfat: fsck.fat -a, exFAT:
// fsck.exfat -p, each when a dirty flag is set; ext4: e2fsck -p, which looks itself), then mounted at
// /storage/<id>. Removing a mounted drive detaches its mount; "eject" unmounts it fully.
//
// ext2/3/4 drives that are not read-only are mounted for Nano (OA-29, io/Idmap.h): as they are
// when their top folder belongs to `nano` (1000), else through an idmapped mount that shows the
// owner as `nano`, else read-only with an ownership decision pending; the "take-ownership" request
// then chowns the top folder and mounts the drive writable (takeOwnership()), and "keep-read-only"
// records that the user declined (keepReadOnly(), which the session saves per drive id). A drive
// whose filesystem went read-only by itself (ext4 errors) is a filesystem error, not a decision.
//
// NTFS drives (CU-DRIVERS-4) are treated as exFAT ones: the same owner, mount rules and place in the lists.
// There is no repair program for NTFS here, so none is run. A volume Windows left unclean is mounted
// read-only, as is one the driver itself mounts so (Windows is hibernated on it), and volumes.json says
// which it is (ReadOnlyWhy). Never by force. The boot card's games drive is never NTFS: Thimsy makes it
// exFAT, and D60firstboot looks for no other of its own. Its mount reads and writes far more than the
// others' (the driver loads, and a journal of 64 MB is emptied after each use in Windows), so the session
// lets a child do it: the drive stays "checking" until the child says how it went (Mount's job).
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/Accounts.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {

// GPT partition type GUIDs, upper case.
extern const char kTypeBasicData[];
extern const char kTypeLinuxData[];
extern const char kTypeLinuxReserved[];
extern const char kTypeLinuxHome[];

struct FsInfo {
    std::string type;    // "vfat", "exfat", "ntfs", "ext4", "bitlocker" (locked); empty when nothing known was found
    std::string serial;  // vfat/exfat: "XXXX-XXXX"; ntfs: 16 hex digits, upper case; ext4: the UUID
    std::string label;
    bool dirty = false;  // a dirty flag is set (vfat, exfat); ntfs: not known to be left clean (io/Blkid.h)
};

struct BlockDev {
    std::string name;            // kernel name, e.g. "mmcblk1p5"
    std::string disk;            // the whole disk, e.g. "mmcblk1" (== name for a disk)
    bool partition = false;
    int partn = 0;               // the partition table entry, 1-based
    std::string partName;        // GPT name (PARTNAME)
    std::string partUuid;        // PARTUUID, whose form says which table the kernel took; empty when unknown
    std::string table;           // "gpt", "mbr" or "" when unread
    bool tableUnread = false;    // "" because the card could not be read, not because of what is on it
    std::string partType;        // GPT: type GUID upper case; MBR: two hex digits
    uint64_t startSector = 0;    // where the kernel has the partition, in 512-byte sectors; 0 when unknown
    bool whereListed = true;     // the table read has this partition, there and as long (io/Blkid.h)
    bool emmc = false;           // the disk's device/type is MMC
    bool diskHasPartitions = false;
    uint64_t sizeBytes = 0;
    bool readOnly = false;
    std::string kind;            // "sd", "usb", "virtio", "other"
    FsInfo fs;
};

struct BootDisk {
    std::string disk;  // empty when unknown
    bool emmc = false;
};

struct PolicyConfig {
    std::string gamesName = "games";
    std::string storageDir = "/storage";       // mount points: <storageDir>/<id>
    std::string mediaRwDir = "/mnt/media_rw";  // the advertised alias directory
    uint64_t minSizeBytes = 1024 * 1024;
    // Nano runs as `nano` (uid 1000, OA-27), so ext2/3/4 drives are mounted for it (mountsForNano,
    // OA-29). False while Nano runs as root: root needs no mapping, and could not create files
    // through one (uid 0 is not mapped in it), so the drives are mounted as they are.
    bool nanoRunsAsNano = true;
};

enum class Disposition { Ignore, Drive };
struct Classification {
    Disposition disposition = Disposition::Ignore;
    std::string reason;  // why it is ignored
    // Ignored because the card's own table does not have it, or is none: what the kernel shows is left
    // from an earlier use of the card. Never on the boot disk, nor while that is not known.
    bool wrongTable = false;
};

Classification classify(const BlockDev& dev, const BootDisk& boot, const PolicyConfig& cfg);

// The volume id for a filesystem, or empty (no filesystem, no serial, an all-zero serial).
std::string volumeIdFor(const FsInfo& fs);
// mount(8)-style options per plan 7.3. FAT and exFAT keep no owners, so their files are made to
// look owned by Nano's user (OA-27; nonroot_nano_plan.md 4.2) and open to group library, which games
// and apps are in too (ROOT-ORDERS-1): uid 1000, gid 1003, files and folders 0775 (fatOwnerOptions).
// A launch normally gets its own view of the card (core/LaunchViews.h); the group is what it writes
// with on a card put in while it runs. Nothing on the card changes, so Android sees the same card.
//
// NTFS gets the same owner and modes. errors=remount-ro: the driver's default, continue, writes to a volume
// marked dirty. windows_names and nocase: no name Windows cannot open, and no two that differ only in
// capitals, as on exFAT. nosymfollow as on ext4, since NTFS can hold links.
std::string mountOptions(const std::string& fsType, bool readOnly);
// "uid=1000,gid=1003,fmask=0002,dmask=0002".
std::string fatOwnerOptions();
// Whether a check runs before the mount.
bool fsckNeeded(const FsInfo& fs, bool readOnly);
// Whether the drive is mounted through the owner check (OA-29): ext2/3/4 (all probed as "ext4")
// that is not read-only.
bool mountsForNano(const std::string& fsType, bool readOnly);

// Why an NTFS drive that could be written is mounted read-only (volumes.json "read_only_why").
enum class ReadOnlyWhy {
    None,
    Unclean,      // its last computer was not done with it: Windows must look at it first
    Hibernated,   // Windows on it is hibernated (Fast Startup's "shut down" too)
};
const char* toString(ReadOnlyWhy w);

enum class VolState { Checking, Mounted, Ejected, CheckFailed, MountFailed, Unsupported, NoId, Duplicate };
const char* toString(VolState s);

// What onFsckDone takes when there is no exit status.
constexpr int kCheckKilled = -1;     // ended by a signal, or not started
constexpr int kDriveStillHeld = -2;  // not started: an earlier mount or check still has the device
// A drive's error then, and when its mount is refused for the same reason.
extern const char kStillHeldText[];

// How Nano may use a mounted ext2/3/4 drive (OA-29). None: another filesystem, or not mounted.
enum class Ownership {
    None,
    Nano,           // its top folder belongs to nano: as it was, or after take-ownership
    Idmapped,       // the owner shows as nano through an idmapped mount
    NeedsDecision,  // no idmapped mount: read-only for Nano until the user lets Thimsy take it
    Declined,       // as NeedsDecision, but the user said no: Nano does not ask again (take-ownership
                    // still works when the user asks for it)
    FsError,        // the superblock is read-only by itself (ext4 found errors): read-only for Nano
};
const char* toString(Ownership o);
// Whether these superblock options (mountinfo's last field) are of a filesystem that takes no writes:
// "ro", or "emergency_ro", which is all that ext4 shows from Linux 6.15 on when it stops writing after an
// error (errors=remount-ro): the superblock then still says "rw", in statvfs too.
bool superblockTakesNoWrites(const std::string& superOptions);
// The ownership of an ext4 mount a respawned session finds in /proc/self/mountinfo, from its type,
// its own options and its superblock's: a read-only superblock -> FsError (a drive mounted for Nano
// never has one on purpose); "idmapped" -> Idmapped; "ro" (that mount only) -> NeedsDecision; else
// Nano. Not ext4: None. A kept decline is applied later (VolumeManager).
Ownership ownershipOfMount(const std::string& fsType, const std::string& mountOptions,
                           const std::string& superOptions);
// Whether a comma-separated option list ("rw,nosuid,idmapped") holds opt.
bool hasMountOption(const std::string& options, const std::string& opt);

// One line of /proc/self/mountinfo (paths keep the kernel's octal escapes).
struct MountInfo {
    std::string root = "/";   // the folder of its file system that is mounted there
    std::string mountPoint;
    std::string mountOptions;  // this mount's: "rw" or "ro", then nosuid, nodev, idmapped and so on
    std::string fsType;
    std::string source;
    std::string superOptions;  // the superblock's: "rw" or "ro", then the filesystem's own
};
// The lines of /proc/self/mountinfo, in order; a malformed line is skipped.
std::vector<MountInfo> parseMountInfo(const std::string& text);
// Whether the topmost mount at mountPoint has a superblock that takes no writes (superblockTakesNoWrites;
// false if nothing is there).
bool superblockReadOnlyAt(const std::vector<MountInfo>& mounts, const std::string& mountPoint);

// The drives the user chose to keep read-only, as the session saves them (W8-IDMAP-15): one id per
// line. A line that is not shaped like a volume id (letters, digits and '-') is skipped.
std::set<std::string> parseKeptReadOnly(const std::string& text);
std::string keptReadOnlyText(const std::set<std::string>& ids);

struct Volume {
    std::string dev;
    std::string disk;
    int partn = 0;
    std::string id;
    std::string fs;
    std::string label;
    std::string kind;
    uint64_t sizeBytes = 0;
    bool bootDisk = false;
    bool readOnly = false;
    VolState state = VolState::Checking;
    std::string error;
    int fsckJob = 0;  // the running check, while Checking
    int mountJob = 0; // the mount under way, while Checking (ntfs)
    Ownership ownership = Ownership::None;  // while Mounted
    ReadOnlyWhy readOnlyWhy = ReadOnlyWhy::None;   // with readOnly, when that is not the device's own doing
};

enum class VolActKind { Fsck, KillFsck, Mount, Unmount, TakeOwnership };
struct VolAction {
    explicit VolAction(VolActKind k) : kind(k) {}
    VolActKind kind;
    std::string dev;         // kernel name
    std::string fs;
    std::string id;
    std::string mountPoint;  // <storageDir>/<id>
    std::string options;
    int job = 0;             // Fsck, KillFsck; Mount of an ntfs one
    bool lazy = false;       // Unmount: the device is gone, detach
    bool forNano = false;    // Mount: through the owner check (mountsForNano); TakeOwnership: true
};

class VolumeManager {
 public:
    explicit VolumeManager(PolicyConfig cfg = {});

    // A device appeared or changed ("add", "change"), already probed.
    std::vector<VolAction> onDevice(const BlockDev& dev, const BootDisk& boot);
    std::vector<VolAction> onRemoved(const std::string& dev);
    // exitCode: the check's exit status, kCheckKilled or kDriveStillHeld.
    std::vector<VolAction> onFsckDone(int job, int exitCode);
    // own: how the mount came out, for a Mount with forNano (else None). why: an NTFS mount came out
    // read-only, and for what the session found on it.
    std::vector<VolAction> onMountDone(const std::string& dev, bool ok, const std::string& err,
                                       Ownership own = Ownership::None, ReadOnlyWhy why = ReadOnlyWhy::None);
    // Whether the end of that Mount job is still waited for: not when its drive went away or came anew.
    bool mountAwaited(const std::string& dev, int job) const;
    std::vector<VolAction> onUnmountDone(const std::string& dev, bool ok, const std::string& err);
    // Unmounts a mounted drive by id. False (with *err) if there is no such mounted drive.
    bool eject(const std::string& id, std::vector<VolAction>* out, std::string* err);
    // The user agreed that Thimsy takes the drive's top folder (OA-29). False (with *err) if there
    // is no such mounted drive or it has no ownership decision pending (NeedsDecision or Declined).
    bool takeOwnership(const std::string& id, std::vector<VolAction>* out, std::string* err);
    // stillMounted: false when the drive lost its mount on the way. fsError: it failed because the
    // drive's superblock is read-only (the session read that from mountinfo).
    std::vector<VolAction> onTakeOwnershipDone(const std::string& dev, bool ok, bool stillMounted,
                                               const std::string& err, bool fsError = false);
    // The user declined that Thimsy takes the drive's top folder: it stays read-only and shows as
    // Declined, now and at every later mount of that id. False (with *err) if there is no such
    // mounted drive or it has no decision pending. The caller saves keptReadOnly().
    bool keepReadOnly(const std::string& id, std::string* err);
    // The ids the user declined for earlier (the session's saved list, at start), and now.
    void setKeptReadOnly(std::set<std::string> ids);
    const std::set<std::string>& keptReadOnly() const { return keptReadOnly_; }
    // A mount found at start (a respawned session): <storageDir>/<id> from <dev> is mounted, as own
    // says (read from its mount options). why as for onMountDone. An NTFS volume in use looks unclean to a
    // probe, so of one that is mounted only this counts.
    void adoptMounted(const std::string& dev, const std::string& id, Ownership own = Ownership::None,
                      ReadOnlyWhy why = ReadOnlyWhy::None);

    // The disks that show nothing because of their partition table: at least one partition is ignored for
    // it (Classification::wrongTable) and no partition is listed. One that is listed, in any state, has a
    // reason of its own (a failed check, an unknown filesystem), which this would hide. By name.
    std::vector<std::string> wrongTableDisks() const;

    // True once since the last call if what toJson() returns has changed.
    bool takeChanged();
    json::Value toJson() const;
    // What volumes.json holds: toJson() as text any JSON reader takes, whatever bytes a label has (an
    // ext4 label is cut at 16 bytes, which can be the middle of a letter).
    std::string toText() const;
    const std::map<std::string, Volume>& volumes() const { return vols_; }
    // The drive with this id; of clones the one used, never one that waits or failed beside it.
    const Volume* byId(const std::string& id) const;
    // The order a respawned session looks at the block devices in: those it found mounted
    // (adoptMounted) first, so that no clone of one is checked or mounted before it is known.
    std::vector<std::string> coldplugOrder(std::vector<std::string> names) const;
    const PolicyConfig& config() const { return cfg_; }

 private:
    std::vector<VolAction> start(Volume* v);  // check, then mount
    std::vector<VolAction> release(Volume* v, bool lazy);  // stop a check or unmount
    std::vector<VolAction> resolveDuplicates();
    std::string mountPointFor(const std::string& id) const;
    VolAction mountAction(const Volume& v) const;
    Ownership decided(const std::string& id, Ownership own) const;  // NeedsDecision -> Declined if kept

    // Bookkeeping per device that toJson() does not show.
    struct Extra {
        bool started = false;  // checked or mounted, or on the way (not waiting as a duplicate)
        bool mounted = false;  // mounted at its mount point
        bool dirty = false;    // the filesystem's dirty flag, at the last probe
        uint64_t seq = 0;      // arrival order (onDevice), for the clone rule (OA-64 A54)
    };

    PolicyConfig cfg_;
    std::map<std::string, Volume> vols_;  // by kernel name
    std::map<std::string, Extra> extra_;
    struct Adopted {
        std::string id;
        Ownership ownership = Ownership::None;
        ReadOnlyWhy why = ReadOnlyWhy::None;
    };
    std::map<std::string, Adopted> adopted_;  // by dev
    std::map<std::string, std::string> wrongTable_;   // partitions ignored for the table: dev -> disk
    std::vector<std::string> shownWrongTable_;        // wrongTableDisks() at the last takeChanged()
    std::set<std::string> keptReadOnly_;      // ids the user declined to let Thimsy take
    int nextJob_ = 1;
    uint64_t nextSeq_ = 1;
    bool changed_ = true;
};

}  // namespace session
}  // namespace thimsy
