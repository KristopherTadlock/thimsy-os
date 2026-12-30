// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/PortsImage.h"

#include <errno.h>
#include <string.h>

#include <algorithm>

#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace portsimage {
namespace {

// ext4's superblock (fs/ext4/ext4.h struct ext4_super_block), at byte 1024.
constexpr size_t kSuperAt = 1024;
constexpr size_t kBlocksLo = 0x04;
constexpr size_t kFreeLo = 0x0c;
constexpr size_t kLogBlock = 0x18;
constexpr size_t kMagic = 0x38;
constexpr size_t kCompat = 0x5c;
constexpr size_t kIncompat = 0x60;
constexpr size_t kRoCompat = 0x64;
constexpr size_t kUuid = 0x68;
constexpr size_t kBlocksHi = 0x150;
constexpr size_t kFreeHi = 0x158;

constexpr uint32_t kFiletype = 0x0002;
constexpr uint32_t kRecover = 0x0004;
constexpr uint32_t kExtents = 0x0040;
constexpr uint32_t k64bit = 0x0080;
constexpr uint32_t kFlexBg = 0x0200;
// has_journal, ext_attr, resize_inode, dir_index, sparse_super2.
constexpr uint32_t kOurCompat = 0x0004 | 0x0008 | 0x0010 | 0x0020 | 0x0200;
// sparse_super, large_file, huge_file, dir_nlink, extra_isize, metadata_csum.
constexpr uint32_t kOurRoCompat = 0x0001 | 0x0002 | 0x0008 | 0x0020 | 0x0040 | 0x0400;

uint32_t le(std::string_view s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes; i-- > 0;) v = (v << 8) | static_cast<unsigned char>(s[kSuperAt + at + static_cast<size_t>(i)]);
    return v;
}

bool isFat(const std::string& fs) { return fs == "vfat"; }

uint64_t wantFree(const std::string& fs, uint64_t freeTogether) {
    return std::min(isFat(fs) ? kWantFreeFat : kWantFree, freeTogether / kShare);
}

uint64_t roundDown(uint64_t v) { return v / kStep * kStep; }

std::string stringAt(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f && f->isString() ? f->asString() : std::string();
}
bool trueAt(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f && f->isBool() && f->asBool();
}

// Set in e2fsck's status when it could not work on the file at all.
constexpr int kNotOpened = 8;
constexpr int kNotItsOwn = 126;   // from here on: it did not run, or a signal ended it

// e2fsck: 0 nothing wrong, 1 repaired, 2 repaired and "reboot" (only for a mounted root).
bool checkedWell(int status) { return status >= 0 && status <= 2; }

class Steps {
 public:
    Steps(PortsIo& io, const Job& job) : io_(io), job_(job), image_(imageOn(job.drive)) {}

    Result run() {
        if (job_.drive.id.empty()) return withoutImage();
        if (job_.mounted) return growMounted();
        const Kind k = io_.kind(image_);
        if (k == Kind::File) return useImage();
        if (k != Kind::None) {
            io_.log(image_ + " is not a file: left alone");
            return Result::Damaged;
        }
        // Made at the first start of a port or of PortMaster, when the user expects to wait: a port's saves
        // are on the card from its first game on (CU-CARD-FILES).
        if (job_.goal == Goal::Attach) return Result::Folder;
        if (job_.parked && io_.hasContents(kPortsDir)) {
            io_.log("a port or PortMaster still runs in the plain folder: it moves in at another start");
            return Result::Folder;
        }
        const Result made = make();
        if (job_.goal == Goal::Ahead) return made;
        // A port starts where it is, in the plain folder, unless that has moved in already.
        if (made != Result::Mounted && job_.goal == Goal::Port)
            return io_.kind(image_) == Kind::None ? Result::Folder : made;
        if (made == Result::NoRoom || made == Result::Failed) return folderServes(io_) ? Result::Folder : made;
        return made;
    }

 private:
    bool nobodyAsked() const { return job_.goal == Goal::Attach || job_.goal == Goal::Ahead; }

    Result withoutImage() const {
        if (job_.goal != Goal::Browser || folderServes(io_)) return Result::Folder;
        return Result::NoRoom;
    }

    Result useImage() {
        Ext4Super s;
        uint64_t size = 0;
        if (!readSuper(&s, &size)) return Result::Damaged;
        if (io_.inUse(image_)) {
            // Unmounted here and still mounted in some namespace: no program may touch the file.
            io_.log("the image is in use elsewhere: neither checked nor grown now");
            return mountIt(s.uuid);
        }
        const bool known = isKnown(s.uuid);
        if (!check(!known)) return nobodyAsked() ? Result::NeedsRepair : Result::Damaged;
        if (!known) remember(s.uuid);
        // The check has replayed the journal: the free count is right only now.
        if (job_.goal == Goal::Browser && readSuper(&s, &size)) grow(s, size);
        return mountIt(s.uuid);
    }

    // The mounted image has little room left. It grows only while no file in it is open: the unmount takes the
    // views of parked games along, but not one whose files are open there. Syncthing has ended (the module).
    Result growMounted() {
        const int e = io_.unmount(kPortsDir);
        if (e != 0) {
            io_.log(std::string("the image is in use and does not grow now: ") + strerror(e));
            return Result::Mounted;
        }
        return useImage();
    }

    bool readSuper(Ext4Super* s, uint64_t* size) {
        std::string head;
        if (!io_.readHead(image_, &head, size)) {
            io_.log(image_ + " cannot be read");
            return false;
        }
        if (!parseExt4Super(head, s)) {
            io_.log(image_ + " holds no ext4 file system");
            return false;
        }
        if (!knownFeatures(*s)) {
            io_.log(image_ + " has ext4 features Thimsy does not use: not mounted");
            return false;
        }
        if (s->bytes > *size) {
            io_.log(image_ + " is cut short: " + std::to_string(*size) + " of " + std::to_string(s->bytes) + " bytes");
            return false;
        }
        return true;
    }

    // Quick for an image unmounted as it should be; all of it for one this device has not seen, which a
    // computer or another program may have written.
    bool check(bool full) {
        std::vector<std::string> argv = {"e2fsck", "-p", image_};
        if (full) argv.insert(argv.begin() + 1, "-f");
        const int status = io_.run(argv);
        if (checkedWell(status)) return true;
        io_.log("e2fsck -p gave " + std::to_string(status));
        if (nobodyAsked()) return false;   // minutes maybe, and nobody asked for the ports
        // Nobody can answer its questions on a handheld, and unrepaired it is lost all the same.
        int repaired = io_.run({"e2fsck", "-f", "-y", image_});
        if (repaired > 0 && repaired < kNotItsOwn && (repaired & kNotOpened) != 0 && putSuperBack()) {
            repaired = io_.run({"e2fsck", "-f", "-y", image_});
        }
        if (checkedWell(repaired)) return true;
        io_.log("e2fsck -y gave " + std::to_string(repaired) + ": the image stays as it is, unused");
        return false;
    }

    // After a growth that was cut: the superblock from before it, if it is this image's.
    bool putSuperBack() {
        const std::string saved = io_.readText(kSavedHead);
        std::string head;
        uint64_t size = 0;
        Ext4Super was, now;
        if (!parseExt4Super(saved, &was) || !io_.readHead(image_, &head, &size) || !parseExt4Super(head, &now) ||
            was.uuid != now.uuid || was.bytes > size) {
            return false;
        }
        const int e = io_.writeSuper(image_, saved);
        io_.log(std::string("the superblock from before the growth is put back") + (e == 0 ? "" : ": ") +
                (e == 0 ? "" : strerror(e)));
        return e == 0;
    }

    void grow(const Ext4Super& s, uint64_t size) {
        // The file has more than its file system: the power went between the two steps below.
        const bool unfinished = size >= s.bytes + kStep;
        uint64_t to = 0;
        uint64_t cardFree = 0;
        if (!unfinished && io_.freeBytes(job_.drive.path, &cardFree)) {
            to = grownImageSize(job_.drive.fs, size, s.freeBytes, cardFree);
        }
        if (to == 0 && !unfinished) return;
        if (to != 0) {
            const int e = io_.allocate(image_, to);
            if (e != 0) {
                io_.log("the image does not grow to " + std::to_string(to / kMiB) + " MB: " + strerror(e));
                return;   // what it was given meanwhile the next start uses (unfinished)
            }
        }
        // resize2fs wants a full check first.
        if (!check(true)) return;
        std::string head;
        uint64_t now = 0;
        int e = io_.readHead(image_, &head, &now) ? io_.writeText(kSavedHead, head) : EIO;
        if (e != 0) {
            io_.log(std::string("the image does not grow, its superblock cannot be kept: ") + strerror(e));
            return;
        }
        const int status = io_.run({"resize2fs", image_});
        io_.log(status == 0 ? "the image grew to " + std::to_string((to != 0 ? to : size) / kMiB) + " MB"
                            : "resize2fs gave " + std::to_string(status));
        if (status == 0 || check(true)) io_.removeFile(kSavedHead);
    }

    Result make() {
        const std::string dir = job_.drive.path + "/" + kImageDir;
        const std::string part = job_.drive.path + "/" + kNewImageName;
        const std::string skeleton = std::string(kWorkDir) + "/new.img";
        const std::string filled = std::string(kWorkDir) + "/image";
        io_.removeFile(part);   // one that was cut short
        uint64_t cardFree = 0;
        if (!io_.freeBytes(job_.drive.path, &cardFree)) return failed("the drive's free room cannot be read", 0);
        const uint64_t size = job_.goal == Goal::Ahead ? aheadImageSize(job_.drive.fs, cardFree, job_.setup)
                                                       : newImageSize(job_.drive.fs, cardFree);
        if (size == 0) {
            io_.log("no room for an image: " + std::to_string(cardFree / kMiB) + " MB free on " + job_.drive.path);
            return Result::NoRoom;
        }
        int e = io_.makeFolder(dir, true);
        if (e != 0) return failed(dir, e);
        e = io_.makeFolder(kWorkDir, false);
        if (e != 0) return failed(kWorkDir, e);

        const Result r = fill(part, skeleton, filled, size);
        io_.removeFile(skeleton);
        if (r != Result::Mounted) {
            io_.removeFile(part);
            return r;
        }
        return mountIt(uuid_);
    }

    // The new image, with what the plain folder has, under its own name. Until that rename the plain folder
    // is the ports' and is whole; after it the image is, and the folder is set aside in one step.
    Result fill(const std::string& part, const std::string& skeleton, const std::string& filled, uint64_t size) {
        int e = io_.allocate(part, size);
        if (e == ENOSPC || e == EFBIG) return Result::NoRoom;
        if (e != 0) return failed(part, e);
        e = io_.makeSparse(skeleton, size);
        if (e != 0) return failed(skeleton, e);
        const int status = io_.run(mke2fsArgs(skeleton));
        if (status != 0) return failed("mke2fs gave " + std::to_string(status), 0);
        e = io_.writeBlocks(skeleton, part);
        if (e != 0) return failed("writing " + part, e);
        std::string head;
        uint64_t have = 0;
        Ext4Super s;
        if (!io_.readHead(part, &head, &have) || !parseExt4Super(head, &s)) return failed(part + " reads back wrong", 0);
        uuid_ = s.uuid;
        const bool move = io_.hasContents(kPortsDir);
        if (move) {
            e = io_.makeFolder(filled, false);
            if (e == 0) e = io_.mountImage(part, filled);
            if (e != 0) return failed("mounting the new image", e);
            io_.log("moving what is in " + std::string(kPortsDir) + " into the image");
            e = io_.copyContents(kPortsDir, filled);
            if (e == 0) e = io_.syncAt(filled);
            const int u = io_.unmount(filled);
            if (e == 0) e = u;
            if (e != 0) return failed("copying the ports", e);
        }
        e = io_.syncAt(part);
        if (e == 0) e = io_.rename(part, image_);
        if (e == 0) e = io_.syncAt(job_.drive.path);
        if (e != 0) return failed(image_, e);
        remember(uuid_);
        if (move) {
            // A cut just before this leaves both, and the folder under the image: room lost, no file.
            e = io_.rename(kPortsDir, kOldPorts + uuid_);
            if (e != 0) io_.log(std::string("the old folder stays, under the image: ") + strerror(e));
        }
        io_.log("made " + image_ + ", " + std::to_string(size / kMiB) + " MB");
        return Result::Mounted;
    }

    Result mountIt(const std::string& uuid) {
        if (io_.hasContents(kPortsDir)) {
            io_.log(std::string(kPortsDir) + " has files of its own, which the image covers while it is mounted");
        }
        int e = io_.makeFolder(kPortsDir, true);
        if (e == 0) e = io_.mountImage(image_, kPortsDir);
        if (e != 0) {
            io_.log("mounting " + image_ + ": " + strerror(e));
            return Result::Failed;
        }
        e = io_.giveToNano(kPortsDir);
        if (e != 0) io_.log(std::string("its top folder keeps its owner: ") + strerror(e));
        // What this image has taken over goes from the data partition, now that the image is there.
        const std::string old = kOldPorts + uuid;
        if (io_.kind(old) == Kind::Folder) {
            e = io_.removeFolder(old);
            if (e != 0) io_.log(old + " is not removed yet: " + strerror(e));
        }
        return Result::Mounted;
    }

    bool isKnown(const std::string& uuid) {
        return ("\n" + io_.readText(kKnownImages) + "\n").find("\n" + uuid + "\n") != std::string::npos;
    }

    void remember(const std::string& uuid) {
        if (isKnown(uuid)) return;
        std::string text = io_.readText(kKnownImages);
        if (!text.empty() && text.back() != '\n') text += '\n';
        const int e = io_.writeText(kKnownImages, text + uuid + "\n");
        if (e != 0) io_.log(std::string(kKnownImages) + ": " + strerror(e));   // it is checked in full again
    }

    Result failed(const std::string& what, int e) {
        io_.log(e == 0 ? what : what + ": " + strerror(e));
        return e == ENOSPC ? Result::NoRoom : Result::Failed;
    }

    PortsIo& io_;
    const Job& job_;
    const std::string image_;
    std::string uuid_;
};

}  // namespace

std::vector<Drive> parseDrives(const std::string& volumesJson) {
    std::vector<Drive> out;
    json::Value root;
    if (!json::parse(volumesJson, &root)) return out;
    const json::Value* list = root.isArray() ? &root : root.find("volumes");
    if (!list || !list->isArray()) return out;
    for (const json::Value& v : list->elements()) {
        if (stringAt(v, "state") != "mounted") continue;
        Drive d;
        d.id = stringAt(v, "id");
        d.path = stringAt(v, "path");
        d.fs = stringAt(v, "fs");
        d.bootDisk = trueAt(v, "boot_disk");
        d.writable = !trueAt(v, "read_only");
        if (!d.id.empty() && !d.path.empty()) out.push_back(d);
    }
    return out;
}

const Drive* driveById(const std::vector<Drive>& drives, const std::string& id) {
    for (const Drive& d : drives) {
        if (d.id == id) return &d;
    }
    return nullptr;
}

const Drive* chooseDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                         const std::function<bool(const Drive&)>& hasImage, bool* has) {
    const std::string emuId = emuCard.substr(0, emuCard.find('#'));
    const auto best = [&](bool withImage) -> const Drive* {
        const Drive* pick = nullptr;
        int score = -1;
        for (const Drive& d : drives) {
            if (!d.writable || (withImage && !hasImage(d))) continue;
            const int s = !emuId.empty() && d.id == emuId ? 2 : d.bootDisk ? 1 : 0;
            if (s > score) {
                pick = &d;
                score = s;
            }
        }
        return pick;
    };
    const Drive* d = best(true);
    *has = d != nullptr;
    return d ? d : best(false);
}

const Drive* aheadDrive(const std::vector<Drive>& drives, const std::string& emuCard,
                        const std::function<bool(const Drive&)>& hasImage) {
    bool has = false;
    const Drive* d = chooseDrive(drives, emuCard, hasImage, &has);
    if (!d || has) return nullptr;
    return (emuCard.empty() ? d->bootDisk : d->id == emuCard.substr(0, emuCard.find('#'))) ? d : nullptr;
}

std::string imageOn(const Drive& d) { return d.path + "/" + kImageName; }

std::string driveOfImage(const std::string& imagePath) {
    const std::string tail = std::string("/") + kImageName;
    if (imagePath.size() <= tail.size() || imagePath.compare(imagePath.size() - tail.size(), tail.size(), tail) != 0) {
        return "";
    }
    return imagePath.substr(0, imagePath.size() - tail.size());
}

uint64_t newImageSize(const std::string& fs, uint64_t cardFree) {
    if (cardFree < kMinImage + kLeaveOnCard) return 0;
    return std::max(kMinImage, roundDown(wantFree(fs, cardFree)));
}

uint64_t aheadImageSize(const std::string& fs, uint64_t cardFree, bool setup) {
    const uint64_t full = newImageSize(fs, cardFree);
    if (isFat(fs) || full < kAheadImage) return 0;
    return setup ? full : kAheadImage;
}

uint64_t grownImageSize(const std::string& fs, uint64_t size, uint64_t imageFree, uint64_t cardFree) {
    const uint64_t want = wantFree(fs, imageFree + cardFree);
    // With three quarters of it free it is left alone: most starts of PortMaster then change nothing.
    if (imageFree >= want / 4 * 3 || cardFree <= kLeaveOnCard) return 0;
    uint64_t to = size + std::min(want - imageFree, cardFree - kLeaveOnCard);
    if (isFat(fs)) to = std::min(to, kMaxFileFat);
    to = roundDown(to);
    return to >= size + kMinGrow ? to : 0;
}

bool parseExt4Super(std::string_view head, Ext4Super* out) {
    if (head.size() < kSuperAt + 1024 || le(head, kMagic, 2) != 0xef53) return false;
    const uint32_t logBlock = le(head, kLogBlock, 4);
    if (logBlock > 6) return false;
    Ext4Super s;
    s.compat = le(head, kCompat, 4);
    s.incompat = le(head, kIncompat, 4);
    s.roCompat = le(head, kRoCompat, 4);
    uint64_t blocks = le(head, kBlocksLo, 4);
    uint64_t freeBlocks = le(head, kFreeLo, 4);
    if (s.incompat & k64bit) {
        blocks |= static_cast<uint64_t>(le(head, kBlocksHi, 4)) << 32;
        freeBlocks |= static_cast<uint64_t>(le(head, kFreeHi, 4)) << 32;
    }
    if (blocks == 0 || blocks >> 44 != 0 || freeBlocks > blocks) return false;
    s.bytes = blocks << (10 + logBlock);
    s.freeBytes = freeBlocks << (10 + logBlock);
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.uuid += '-';
        const unsigned b = le(head, kUuid + i, 1);
        s.uuid += hex[b >> 4];
        s.uuid += hex[b & 15];
    }
    *out = s;
    return true;
}

bool knownFeatures(const Ext4Super& s) {
    return (s.compat & ~kOurCompat) == 0 && (s.roCompat & ~kOurRoCompat) == 0 &&
           (s.incompat & ~(kFiletype | kRecover | kExtents | k64bit | kFlexBg)) == 0;
}

std::vector<std::string> mke2fsArgs(const std::string& file) {
    return {"mke2fs", "-q", "-F", "-t", "ext4", "-b", "4096", "-I", "256", "-i", "16384", "-m", "0", "-J", "size=16",
            "-G", "4096", "-L", kLabel,
            // Named one by one, so /etc/mke2fs.conf of another e2fsprogs adds nothing knownFeatures refuses.
            "-O",
            "none,has_journal,ext_attr,resize_inode,dir_index,filetype,extent,64bit,flex_bg,sparse_super,sparse_super2,"
            "large_file,huge_file,dir_nlink,extra_isize,metadata_csum",
            "-E",
            "packed_meta_blocks=1,num_backup_sb=0,lazy_itable_init=1,lazy_journal_init=1,nodiscard,root_owner=1000:1000",
            file};
}

std::string mountData(bool optimizeScan) {
    // noinit_itable: the inode tables are zeros already, as the rest of the file is.
    return std::string("errors=remount-ro,noinit_itable") + (optimizeScan ? ",mb_optimize_scan=0" : "");
}

const char* toString(Goal g) {
    switch (g) {
        case Goal::Attach: return "attach";
        case Goal::Ahead: return "ahead";
        case Goal::Files: return "files";
        case Goal::Port: return "port";
        case Goal::Browser: return "browser";
    }
    return "?";
}

const char* toString(Result r) {
    switch (r) {
        case Result::Mounted: return "mounted";
        case Result::Folder: return "the plain folder";
        case Result::NoRoom: return "no room";
        case Result::Damaged: return "damaged";
        case Result::NeedsRepair: return "needs a repair";
        case Result::Failed: return "failed";
    }
    return "?";
}

Result resultFrom(int exitCode) {
    for (Result r : {Result::Mounted, Result::Folder, Result::NoRoom, Result::Damaged, Result::NeedsRepair}) {
        if (static_cast<int>(r) == exitCode) return r;
    }
    return Result::Failed;
}

Result runJob(PortsIo& io, const Job& job) { return Steps(io, job).run(); }

bool folderServes(PortsIo& io) {
    if (io.kind(std::string(kPortsDir) + "/PortMaster/PortMaster.sh") == Kind::File) return true;
    uint64_t free = 0;
    return io.freeBytes(kDataDir, &free) && free >= kFolderNeeds;
}

}  // namespace portsimage
}  // namespace session
}  // namespace thimsy
