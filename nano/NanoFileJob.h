/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The copy engine behind folder copies and the microSD moves (NanoMenu::fileCopyThreadFunc), and
// the File Explorer's copy, move and delete. No Android UI code: the menu's side (progress, cancel,
// closing programs, pointing them at the copy) comes in through Hooks, so host tests can run it.
#pragma once

#include <stdint.h>
#include <sys/statvfs.h>
#include <sys/types.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace android {
namespace nanofilejob {

// One folder (or file) of a job, copied to dst; files already at the destination are kept.
// replaceOlder: a newer source replaces the file. required: the source holds the user's current
// files (a chosen folder), so its absence (a card that is out) fails the copy instead of skipping.
// move: after a clean copy (and the group's relocation) the sources that copied are deleted and the
// ones already at the destination go to backup (the conflict prompt then offers to overwrite the
// destination's copy with them). An empty file at the destination is not kept over one that is not: a
// power cut can leave one of an earlier copy. merged: files under src not copied (another file of the job holds
// what they had) and deleted with the rest. overwrite: replace what is at the destination (of two such
// sources for one file the first is taken, the other stays where it is).
struct Pair {
    std::string src, dst;
    bool replaceOlder = false;
    bool required = false;
    bool move = false;
    bool relocate = false;               // a copy that keeps its source, whose group is still pointed at the copy (relocate) once all copied
    bool overwrite = false;
    std::string backup;
    std::vector<std::string> merged;
    std::vector<std::string> mergedInto; // where merged's data waits (same relative paths): an original goes once that has
    std::vector<std::string> skipDirs;   // folders under src left out (another pair moves them)
    std::vector<std::string> skipExts;   // files under src left out by extension, any case, no dot (games)
    std::vector<std::string> skipTopExts;   // more of them, for the files of src itself, not of its folders
    int group = -1;
    std::string linkTo;                  // a move: a link to here replaces src (its program has no setting for it)
    // (relocate, above, also serves a program's own twin of a folder merged in with replaceOlder: the
    // originals stay where they are and the group's program is pointed at the copy.)
    // With replaceOlder, not a move: a destination file a newer source replaces goes to backup first
    // (the same relative path; one already there is kept), and is left alone if that fails.
    bool saveReplaced = false;
    std::string srcRoot;                 // set: src must really be inside this folder (sdSourceRoot) when the job runs
    uint64_t spare = 0;                  // free bytes the destination's drive must keep after the copy (0: the usual 8 MB); internal storage, which the system itself needs
    // An earlier try's leftovers (its copy, which a power cut can leave at many GB), removed on the
    // job's thread before anything is counted, never through a link anywhere in their path: the
    // planning runs on the render thread, which must not wait for that. One that cannot be removed
    // fails the pair as a source that cannot be read: its old files would pass for new copies.
    std::vector<std::string> removeFirst;
    bool flush = false;                  // each file is flushed before it takes its name: a few small ones, over the only copy of what they replace
};

// sameJob: the card's copy came from this move. dstSize: the card's copy's size when it was kept,
// checked again before the internal copy is deleted.
struct Conflict { std::string backup, dst; bool sameJob = false; int64_t dstSize = -1; };

// What the modal shows. bytesTotal: the files to copy; bytesDone: what was written of them so far, with
// the ones not copied (already there, merged or failed) counted whole once counted, so it reaches
// bytesTotal at the end. A big file moves bytesDone while it copies.
struct Counters {
    int total = 0, done = 0, hits = 0, skip = 0, fail = 0;
    std::string error, status;
    uint64_t bytesTotal = 0, bytesDone = 0;
};

// Stand-ins for the system calls a file copy makes, for tests (the real ones when empty).
struct CopyIo {
    std::function<ssize_t(int fd, const void* buf, size_t n)> write;
    std::function<int(int fd)> fsync;
    std::function<int(int fd)> syncfs;
    // A destination that refused renameat2(RENAME_NOREPLACE) once: the fallback from then on.
    mutable bool noReplaceUnsupported = false;
    // Set: copyFd adds the bytes it writes, as it writes them (run() sets it for its copy threads).
    std::atomic<uint64_t>* copied = nullptr;
    // Set: copyFd stops part way once it is true (ECANCELED, nothing left behind), and so do treeCopy,
    // treeMove and treeRemove.
    const std::atomic<bool>* stop = nullptr;
    // Set: treeCopy, treeMove and treeRemove put here first how many bytes `copied` goes up to (treeRemove
    // adds what it deletes there). Not for a move by a rename.
    std::atomic<uint64_t>* total = nullptr;
    // Called after each part copyFd writes and each entry treeCopy, treeMove and treeRemove copy, delete or
    // take back: the drive still answers.
    std::function<void()> alive;
    // Set: becomes true once treeMove's copy is whole (only originals go from then on), and when treeCopy
    // fails but leaves what it copied.
    std::atomic<bool>* kept = nullptr;
    // treeMove's rename: 0 or the errno.
    std::function<int(const std::string& from, const std::string& to)> rename;
    // Not 0: the modification time copyFd gives the copy (a move with a marker, Mark).
    int64_t stamp = 0;
};

// A move's marker: a file on its card from before the first copy until the programs use them, so the
// next try knows that a power cut (or a card pulled out) ended this one, and which of the card's files
// are its copies, perhaps torn. Every copy it writes to the card gets one modification time, which no
// file it could meet there has; the marker holds that time and the folders. The next try lets an
// original win only over a file in such a folder that still has exactly that time: whatever a program
// saved since, on this device or another, has another one and is kept as ever. Before a program is
// pointed at its folder, once the copies are flushed, the marker says so of that folder: cut short from then
// on, only an emulator's original written since wins there, and the card's copy is kept. Once the program's
// settings are flushed too, the next change of the marker takes the folder out: the card's files are the
// program's own. A copy flushed by itself (Pair::flush) is whole and keeps its own
// time. id: this device's; a marker with another id (the card was in another device) changes nothing but
// Result::earlierCut.
struct Mark {
    std::string root;   // the card; "" (or no id): no marker
    std::string name;   // the file's, without the id; one per kind of move
    std::string id;
};

// Files run() copies at once. Small files cost mostly their opens, creates and closes, which overlap;
// a big file streams on one thread.
constexpr int kCopyThreads = 4;

// Called on run()'s thread, except rawPath and io's functions: those may be called from several copy
// threads at once.
struct Hooks {
    std::function<bool()> cancelled;
    std::function<void(const Counters&)> progress;                        // after every change
    std::function<int(const char* path, struct statvfs* out)> statvfs;
    std::function<bool()> stopPrograms;                                  // before copying; true: they were, look again
    std::function<void()> committed;                                     // past the copy: no cancelling it now
    std::function<bool(int group)> relocate;                             // point a group's program at the copy
    // A copy relocate changes (a settings file that now names the new folders): another size than its
    // original's does not mean it is not whole.
    std::function<bool(int group, const std::string& dst)> rewrites;
    std::function<void(const std::string& path)> restorecon;             // a link just made
    std::function<std::string(const std::string&)> rawPath;              // a path by its backing mount
    // A move past its relocations flushes every drive (the programs' settings and links just changed):
    // sync() when empty. The host tests set it, as a global sync() there can wait on a drive that
    // never answers (a build VM's 9P or FUSE mounts) and leave the test unkillable.
    std::function<void()> syncAll;
    CopyIo io;
    int copyThreads = 0;                                                 // 0: kCopyThreads
    // A move of several programs' files (Move Emulator Files): a group that cannot move (no room for
    // it, a folder that cannot be read, a file that does not copy) is left as it is, and the others
    // move; so do the ones on another drive than one that filled up. Else one such problem stops the
    // whole job.
    bool groupsApart = false;
    Mark mark;
};

// Why a group was left as it was. need and avail: the room it needed on its drive, and what was free.
// kGroupMissing: a required source (Pair::required) is not there. kGroupCardFull: the room check
// passed, but the destination filled up during the copy before all of the group's files were copied
// (a file that failed with ENOSPC, or one never started after that).
enum GroupWhy { kGroupNoRoom = 1, kGroupUnreadable, kGroupCopyFailed, kGroupNotSet, kGroupMissing, kGroupCardFull };
struct GroupProblem { int group = -1; int why = 0; uint64_t need = 0, avail = 0; };

struct Result {
    Counters counters;
    std::vector<Conflict> conflicts;
    std::vector<int> failedGroups;   // groups kept as they were: their relocation failed, or (groupsApart) problems
    std::vector<GroupProblem> problems;   // each of failedGroups once, in the order they failed
    bool committed = false;          // a move past its copy (groupsApart: and a program was pointed at its files)
    bool allGroupsOut = false;       // groupsApart: every group was left as it was (problems says why)
    // A move that left originals which are not safely at the destination or in the backup. (One that is,
    // but could not be deleted, only counts in counters.fail, named in counters.error.)
    bool incomplete = false;
    // The card had a marker (Hooks::mark) when the job began: a move to it was cut short, by this device
    // or another, so a file of its own that an original clashed with may be torn. The backup is kept.
    bool earlierCut = false;
    // Copies of such a move that an original written since replaced: they are in the backup (Pair::backup).
    size_t keptCut = 0;
};

Result run(std::vector<Pair> pairs, const Hooks& hooks);

// For a move's planning, which looks at the card's files itself: whether one is a copy that a move of this
// device left when it was cut short, not written since. It may be torn, and an original wins over it.
std::function<bool(const std::string& path)> cutCopies(const Mark& mark);
// Whether a move of this device to the card was cut short and is not made good yet: what is in its folders
// there may be half of it, or torn.
bool cutShort(const Mark& mark);

std::string sizeText(uint64_t bytes);   // "133.69 GB", "5.0 MB", "12 KB"

// ---- files ----
enum CopyMode {
    COPY_NEW = 0,       // through dst.nanocopy (a hash for a very long name), renamed only where nothing is (EEXIST otherwise)
    COPY_REPLACE,       // through dst.nanocopy, renamed over what is there
    COPY_EXCL_DIRECT,   // dst itself, made new (O_EXCL), with the source's mode (never setuid or setgid)
    COPY_FSYNC = 0x100, // flag: flushed before it counts (else the caller syncs its filesystem, syncDir)
};
// Copies an open regular file. Every write and the close are checked, and the copy must hold exactly
// the bytes the source had: anything short is removed. A file over 256 MB, or one with COPY_FSYNC, is
// also flushed. errno on failure (ENOSPC: the destination filled up).
bool copyFd(int in, const std::string& dst, int flags, const CopyIo* io = nullptr);
bool copyFile(const std::string& src, const std::string& dst, int flags, const CopyIo* io = nullptr);   // a link fails
// copyFd's temporary name (<name>.nanocopy): a regular file with it is never copied by run() (the copy
// of an interrupted copy), so a check that a copy is complete leaves it out too.
bool isTempName(const char* name);
// Opens a path whose every part is a real folder: a link anywhere fails (ELOOP / ENOTDIR).
int openNoFollow(const std::string& path, int flags);
bool unlinkNoFollow(const std::string& path, int flags);
// 0, or the errno (EEXIST: one is there). *unsupported: the filesystem has no RENAME_NOREPLACE (set
// once it refuses it; the check-then-rename fallback is used directly while set).
int renameNoReplace(const std::string& from, const std::string& to, bool* unsupported = nullptr);
// Flushes the filesystem holding a folder (or a file's folder): 0, or the errno of a write that failed.
int syncDir(const std::string& path, const CopyIo* io = nullptr);
std::string realParent(const std::string& p);   // its folder with links resolved, and its own name

// ---- File Explorer ----
// Stopped (CopyIo::stop), these return false with errno ECANCELED, and only then with that one.
// A copy of a file, folder or link (links copied as links; sockets, FIFOs and devices left out), flushed
// to its drive before it counts as done. An entry the drive cannot take or that cannot be read (a link on a
// card, a file too big for it) is left out and the rest copied: false, with CopyIo::kept. One that is
// stopped, finds the drive full, cannot be flushed or copied no file at all takes away what it made.
bool treeCopy(const std::string& src, const std::string& dst, const CopyIo* io = nullptr);
// On one drive a rename, never over what is there. Else, or when the drive refuses that, a copy that is
// taken away again if anything of it fails; then what was copied is deleted from src (never through a link;
// what was left out, or has no whole copy there any more or was written again meanwhile, stays). Once the copy is whole it is not stopped any more.
bool treeMove(const std::string& src, const std::string& dst, const CopyIo* io = nullptr);
// Never through a link. Stopped, what is gone by then stays gone.
bool treeRemove(const std::string& p, const CopyIo* io = nullptr);
// name in the folder dfd and everything under it, removed by descriptor (never through a link): for
// a folder an app owns, which could put a link in the place of one of its parts meanwhile.
bool treeRemoveAt(int dfd, const char* name);

}  // namespace nanofilejob
}  // namespace android
