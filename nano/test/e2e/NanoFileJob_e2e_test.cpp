// The copy engine end to end on a scratch tree: folder copies and microSD moves (nanofilejob::run)
// and the File Explorer's copy / move / delete. `m gammaos_nano_filejob_tests`.

#include <gtest/gtest.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "NanoAppFiles.h"
#include "NanoFileJob.h"
#include "NanoScraper.h"   // isVolumeRoot
#include "NanoSharedFiles.h"   // privateRoots
#include "nano_test_fs.h"

using namespace android::nanofilejob;
using nanotest::TempDir;

namespace {

// Hooks for every run() here: a move's flush of every drive (Hooks::syncAll) is only counted. A
// global sync() on a build host can wait for good on a drive that never answers (a VM's 9P or FUSE
// mounts), and a process stuck in it cannot be killed.
int gSyncAlls = 0;
Hooks testHooks() {
  Hooks h;
  h.syncAll = [] { gSyncAlls++; };
  return h;
}

// For the explorer's move: another drive, where a rename does not go.
CopyIo otherDrive() {
  CopyIo io;
  io.rename = [](const std::string&, const std::string&) { return EXDEV; };
  return io;
}

ino_t inodeOf(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0 ? st.st_ino : 0; }

std::string realDir(const TempDir& t) {
  char buf[PATH_MAX];
  return realpath(t.path().c_str(), buf) ? std::string(buf) : t.path();
}

void mkdirs(const std::string& p) {
  for (size_t i = 1; i <= p.size(); i++)
    if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}

void put(const std::string& p, const std::string& text) {
  mkdirs(p.substr(0, p.find_last_of('/')));
  const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ASSERT_GE(fd, 0) << p;
  ASSERT_EQ((ssize_t)text.size(), write(fd, text.data(), text.size()));
  close(fd);
}

std::string get(const std::string& p) {
  std::string out;
  const int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return "<none>";
  char buf[4096];
  for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;) out.append(buf, (size_t)n);
  close(fd);
  return out;
}

bool exists(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0; }
bool isDir(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

// Files (not folders) anywhere under dir.
int countFiles(const std::string& dir) {
  int n = 0;
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      const std::string p = dir + "/" + e->d_name;
      n += isDir(p) ? countFiles(p) : 1;
    }
    closedir(d);
  }
  return n;
}

class FileJob : public ::testing::Test {
protected:
  void SetUp() override {
    root = realDir(tmp);
    src = root + "/internal/emu";
    card = root + "/card/emulator_config/emu";
    backup = root + "/internal/Nano Backup/emu";
    outside = root + "/system";
    put(src + "/a.sav", "AAAA");
    put(src + "/sub/b.sav", std::string(10000, 'b'));
    put(src + "/sub/deeper/c.cfg", "c=1\n");
    put(outside + "/b.sav", "system's own\n");
    put(outside + "/secret.conf", "psk=hunter2\n");
    mkdirs(root + "/card");
  }
  Pair movePair() const {
    Pair p{src, card};
    p.move = true;
    p.backup = backup;
    p.group = 7;
    return p;
  }
  TempDir tmp{"filejob"};
  std::string root, src, card, backup, outside;
};

}  // namespace

// The copy buffers were thread_local arrays: 384 KB in every thread of Nano's, and no thread with a
// small stack could start (the home's page lock ran before the menu on the RG ARC-D). What each thread
// is given for this program's thread_local variables stays small.
TEST(FileJobThreads, NoCopyBufferInEveryThread) {
  size_t block = 0;
  dl_iterate_phdr([](dl_phdr_info* info, size_t, void* out) {
    for (int i = 0; i < info->dlpi_phnum; i++)
      if (info->dlpi_phdr[i].p_type == PT_TLS) *static_cast<size_t*>(out) = info->dlpi_phdr[i].p_memsz;
    return 1;   // the first is the program itself
  }, &block);
  EXPECT_LT(block, 16u * 1024);
}

// ---- never overwrites ----

TEST_F(FileJob, CopyNeverOverwrites) {
  put(card + "/a.sav", "card's");
  const int syncs = gSyncAlls;
  const Result r = run({Pair{src, card}}, testHooks());
  EXPECT_EQ(syncs, gSyncAlls);   // a copy needs no flush of every drive
  EXPECT_EQ("card's", get(card + "/a.sav"));
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_EQ("c=1\n", get(card + "/sub/deeper/c.cfg"));
  EXPECT_EQ(3, r.counters.total);
  EXPECT_EQ(2, r.counters.hits);
  EXPECT_EQ(1, r.counters.skip);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_EQ("AAAA", get(src + "/a.sav"));   // a copy deletes nothing
  EXPECT_FALSE(exists(card + "/a.sav.nanocopy"));
}

TEST_F(FileJob, MoveKeepsTheCardsCopyAndBacksUpTheOriginal) {
  put(card + "/a.sav", "card's");
  int relocated = 0;
  Hooks h = testHooks();
  h.relocate = [&](int group) { EXPECT_EQ(7, group); relocated++; return true; };
  const int syncs = gSyncAlls;
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_EQ(1, relocated);
  EXPECT_EQ(syncs + 1, gSyncAlls);   // the move flushed the drives once, through the hook
  EXPECT_EQ("card's", get(card + "/a.sav"));
  EXPECT_EQ("AAAA", get(backup + "/a.sav"));
  ASSERT_EQ(1u, r.conflicts.size());
  EXPECT_EQ(backup + "/a.sav", r.conflicts[0].backup);
  EXPECT_EQ(card + "/a.sav", r.conflicts[0].dst);
  EXPECT_FALSE(r.conflicts[0].sameJob);
  EXPECT_EQ(6, r.conflicts[0].dstSize);
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(src));   // emptied and pruned
}

// hakuX's hard disk (hakuxhdd-2): a copy that keeps its source (relocate, not move) still has its
// group pointed at the copy once everything copied, and takes nothing from the source; one that
// fails is rolled back and the group is never pointed at it.
TEST_F(FileJob, ACopyThatKeepsItsSourceStillRelocatesItsGroup) {
  int relocated = 0;
  Hooks h = testHooks();
  h.relocate = [&](int group) {
    EXPECT_EQ(7, group);
    EXPECT_EQ("AAAA", get(card + "/a.sav"));   // the copy is whole before the program is pointed at it
    relocated++;
    return true;
  };
  Pair p{src, card};
  p.relocate = true;
  p.group = 7;
  const Result r = run({p}, h);
  EXPECT_EQ(1, relocated);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_EQ("AAAA", get(src + "/a.sav"));   // the source stays, nothing set aside or backed up
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_TRUE(r.conflicts.empty());
}

// An earlier try's copy (removeFirst) goes on the job's thread before the copy, whole, and never
// through a link: a link in its place is removed itself, not what it points at.
TEST_F(FileJob, AnEarlierTrysCopyIsRemovedFirst) {
  const std::string copy = root + "/internal/vita.nano-new";
  put(copy + "/stale/old.bin", "old");
  put(copy + "/a.sav", "an older a");
  Pair p{src, copy};
  p.relocate = true;
  p.group = 7;
  p.removeFirst = {copy, root + "/internal/linked.nano-new", root + "/internal/none.nano-new"};
  ASSERT_EQ(0, symlink(outside.c_str(), (root + "/internal/linked.nano-new").c_str()));
  const Result r = run({p}, testHooks());
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_EQ("AAAA", get(copy + "/a.sav"));   // copied again, not kept from the earlier try
  EXPECT_FALSE(exists(copy + "/stale"));
  EXPECT_FALSE(exists(root + "/internal/linked.nano-new"));
  EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
}

TEST_F(FileJob, ACopyThatKeepsItsSourceIsNotPointedAtWhenCancelled) {
  int relocated = 0;
  Hooks h = testHooks();
  h.cancelled = [] { return true; };
  h.relocate = [&](int) { relocated++; return true; };
  Pair p{src, card};
  p.relocate = true;
  p.group = 7;
  run({p}, h);
  EXPECT_EQ(0, relocated);
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_FALSE(exists(card + "/a.sav"));   // what it made is gone again
}

// The bytes the modal shows (Move Emulator Files' bar, and the slow card's notice): every file the
// job takes counts, the ones already there whole, and the count ends at the total.
TEST_F(FileJob, MoveCountsItsBytes) {
  put(card + "/a.sav", "card's");
  uint64_t last = 0;
  bool backwards = false;
  Hooks h = testHooks();
  h.relocate = [](int) { return true; };
  h.progress = [&](const Counters& c) {
    if (c.bytesDone < last) backwards = true;
    last = c.bytesDone;
    EXPECT_LE(c.bytesDone, c.bytesTotal);
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(4u + 10000u + 4u, r.counters.bytesTotal);   // a.sav (on the card already), b.sav, c.cfg
  EXPECT_EQ(r.counters.bytesTotal, r.counters.bytesDone);
  EXPECT_FALSE(backwards);
}

// A big file moves the count while it copies: a slow card is seen before its one file ends.
TEST_F(FileJob, ABigFilesBytesCountAsTheyAreWritten) {
  const size_t big = 4u << 20;   // 16 writes of 256 KB
  put(src + "/hdd.img", std::string(big, 'h'));
  const uint64_t total = 4u + 10000u + 4u + big;
  std::atomic<int> writes{0};
  bool partWay = false;
  Hooks h = testHooks();
  h.relocate = [](int) { return true; };
  h.io.write = [&](int fd, const void* b, size_t n) {
    if (n >= (256u << 10)) { writes++; usleep(40000); }   // a slow card: about 0.6 s for the big file
    return ::write(fd, b, n);
  };
  h.progress = [&](const Counters& c) {
    if (c.bytesTotal == total && c.bytesDone > 10008u && c.bytesDone < total) partWay = true;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_GE(writes.load(), 16);
  EXPECT_EQ(total, r.counters.bytesTotal);
  EXPECT_EQ(total, r.counters.bytesDone);
  EXPECT_TRUE(partWay);
}

TEST_F(FileJob, ReplaceOlderOnlyReplacesWithANewerFile) {
  put(card + "/a.sav", "old");
  struct timespec ts[2] = {{1000, 0}, {1000, 0}};
  utimensat(AT_FDCWD, (card + "/a.sav").c_str(), ts, 0);
  Pair p{src, card};
  p.replaceOlder = true;
  run({p}, testHooks());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
}

// A program's own twin of its folder, merged into the card's copy and the program pointed at it
// (ARMSX2's folder in Android/data on the card): the newest file wins, what it replaces is kept,
// nothing of the original is deleted.
TEST_F(FileJob, MergeNewestKeepsWhatItReplacesAndDeletesNothing) {
  put(card + "/a.sav", "old");
  struct timespec ts[2] = {{1000, 0}, {1000, 0}};
  utimensat(AT_FDCWD, (card + "/a.sav").c_str(), ts, 0);
  put(card + "/sub/b.sav", "card's newer");   // made now: newer than the original's
  struct timespec past[2] = {{500, 0}, {500, 0}};
  utimensat(AT_FDCWD, (src + "/sub/b.sav").c_str(), past, 0);
  put(card + "/only-on-card.txt", "x");
  Pair p{src, card};
  p.replaceOlder = true;
  p.saveReplaced = true;
  p.relocate = true;
  p.backup = backup;
  p.group = 7;
  int relocated = 0;
  Hooks h = testHooks();
  h.relocate = [&](int group) { EXPECT_EQ(7, group); relocated++; return true; };
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(1, relocated);
  EXPECT_TRUE(r.failedGroups.empty());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));                  // the newer original won
  EXPECT_EQ("old", get(backup + "/a.sav"));                 // and the file it replaced is kept
  EXPECT_EQ("card's newer", get(card + "/sub/b.sav"));      // the card's newer one stays
  EXPECT_FALSE(exists(backup + "/sub/b.sav"));
  EXPECT_EQ("c=1\n", get(card + "/sub/deeper/c.cfg"));      // one only the original had is copied
  EXPECT_EQ("x", get(card + "/only-on-card.txt"));          // one only the card had stays
  EXPECT_EQ("AAAA", get(src + "/a.sav"));                   // the originals are all still there
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_EQ("c=1\n", get(src + "/sub/deeper/c.cfg"));
}

TEST_F(FileJob, MergeNewestAnEarlierBackupIsKeptAndEqualAgesChangeNothing) {
  put(card + "/a.sav", "old");
  struct timespec ts[2] = {{1000, 0}, {1000, 0}};
  utimensat(AT_FDCWD, (card + "/a.sav").c_str(), ts, 0);
  put(backup + "/a.sav", "an earlier backup");
  Pair p{src, card};
  p.replaceOlder = true;
  p.saveReplaced = true;
  p.backup = backup;
  run({p}, testHooks());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_EQ("an earlier backup", get(backup + "/a.sav"));   // never overwritten
  EXPECT_EQ("old", get(backup + "/a.sav.nanosave1"));       // the replaced file is kept beside it
  // The same files again: nothing is newer, nothing replaced.
  struct timespec same[2] = {{2000, 0}, {2000, 0}};
  utimensat(AT_FDCWD, (src + "/a.sav").c_str(), same, 0);
  utimensat(AT_FDCWD, (card + "/a.sav").c_str(), same, 0);
  put(card + "/a.sav", "edited");
  utimensat(AT_FDCWD, (card + "/a.sav").c_str(), same, 0);
  const Result r = run({p}, testHooks());
  EXPECT_EQ("edited", get(card + "/a.sav"));
  EXPECT_EQ(0, r.counters.fail);
}

TEST_F(FileJob, MergeNewestStaysAsItWasWhenThePointingFails) {
  Pair p{src, card};
  p.replaceOlder = true;
  p.saveReplaced = true;
  p.relocate = true;
  p.backup = backup;
  p.group = 7;
  Hooks h = testHooks();
  h.relocate = [](int) { return false; };
  const Result r = run({p}, h);
  ASSERT_EQ(1u, r.failedGroups.size());
  EXPECT_EQ(0, countFiles(card));                            // what this job copied there is taken back
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
}

// ---- rolls back ----

TEST_F(FileJob, FailedMoveRollsBackWhatItCreated) {
  Hooks h = testHooks();
  std::atomic<int> writes{0};   // io's functions run on the copy threads
  h.io.write = [&](int fd, const void* b, size_t n) -> ssize_t {
    if (++writes == 2) { errno = EIO; return -1; }
    return write(fd, b, n);
  };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ(0, countFiles(root + "/card"));             // every file this job made there removed
  EXPECT_FALSE(exists(root + "/card/emulator_config"));  // and the folders it made
  EXPECT_EQ("AAAA", get(src + "/a.sav"));                // nothing deleted
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_EQ("c=1\n", get(src + "/sub/deeper/c.cfg"));
}

TEST_F(FileJob, CancelledMoveRollsBack) {
  put(card + "/keep.txt", "the card had this");
  Hooks h = testHooks();
  int files = 0;
  h.progress = [&](const Counters& c) { files = c.done; };
  h.cancelled = [&]() { return files >= 1; };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ("the card had this", get(card + "/keep.txt"));
  EXPECT_EQ(1, countFiles(root + "/card"));
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_EQ(3, countFiles(src));
}

// ---- links ----

TEST_F(FileJob, LinkInsideTheSourceFailsTheMove) {
  ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (src + "/sub/evil.conf").c_str()));
  const Result r = run({movePair()}, testHooks());
  EXPECT_FALSE(r.committed);
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
  EXPECT_FALSE(exists(card + "/sub/evil.conf"));
  EXPECT_EQ(0, countFiles(root + "/card"));
  EXPECT_EQ(4, countFiles(src));   // the three files and the link, all still there
}

TEST_F(FileJob, LinkInsideACopyIsSkipped) {
  ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (src + "/evil.conf").c_str()));
  const Result r = run({Pair{src, card}}, testHooks());
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_FALSE(exists(card + "/evil.conf"));
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
}

TEST_F(FileJob, SourceThatIsALinkIsNeverMoved) {
  const std::string link = root + "/internal/linked";
  ASSERT_EQ(0, symlink(outside.c_str(), link.c_str()));
  Pair p = movePair();
  p.src = link;
  const Result r = run({p}, testHooks());
  EXPECT_FALSE(r.committed);
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
  EXPECT_EQ("system's own\n", get(outside + "/b.sav"));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

TEST_F(FileJob, FolderSwappedForALinkBeforeDeletingDeletesNothingOutside) {
  // Between the copy and the deletes (while its program is pointed at the card) the app swaps
  // sub/ for a link to a system folder holding files of the same names and sizes, so only never
  // following a link keeps them.
  const std::string sys2 = root + "/system2";
  put(sys2 + "/b.sav", std::string(10000, 'z'));
  put(sys2 + "/deeper/c.cfg", "z=1\n");
  Hooks h = testHooks();
  h.relocate = [&](int) {
    rename((src + "/sub").c_str(), (root + "/internal/sub.aside").c_str());
    return symlink(sys2.c_str(), (src + "/sub").c_str()) == 0;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(std::string(10000, 'z'), get(sys2 + "/b.sav"));
  EXPECT_EQ("z=1\n", get(sys2 + "/deeper/c.cfg"));
  EXPECT_TRUE(isDir(sys2 + "/deeper"));
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(src + "/a.sav"));   // the rest went as it should
}

TEST_F(FileJob, SourceOutsideItsRootIsRefused) {
  Pair p = movePair();
  p.srcRoot = root + "/card";   // the emulator's allowed folder, which src is not in
  const Result r = run({p}, testHooks());
  EXPECT_FALSE(r.committed);
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ(3, countFiles(src));
  p.srcRoot = root + "/internal";
  const Result ok = run({p}, testHooks());
  EXPECT_TRUE(ok.committed);
  EXPECT_FALSE(exists(src + "/a.sav"));
}

// ---- deleting only what is on the card ----

TEST_F(FileJob, MissingDestinationAtDeleteKeepsTheSource) {
  Hooks h = testHooks();
  h.relocate = [&](int) { return unlink((card + "/sub/b.sav").c_str()) == 0; };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.incomplete);
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_FALSE(exists(src + "/a.sav"));
}

TEST_F(FileJob, TruncatedDestinationAtDeleteKeepsTheSource) {
  Hooks h = testHooks();
  h.relocate = [&](int) { return truncate((card + "/sub/b.sav").c_str(), 100) == 0; };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
}

TEST_F(FileJob, FailedRelocationKeepsEverythingAndRemovesTheCopies) {
  Hooks h = testHooks();
  h.relocate = [&](int) { return false; };
  const Result r = run({movePair()}, h);
  ASSERT_EQ(1u, r.failedGroups.size());
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ(0, countFiles(card));
}

// ---- room ----

TEST_F(FileJob, SpaceCheckStopsBeforeAnythingIsCopied) {
  Hooks h = testHooks();
  bool stopped = false;
  h.statvfs = [](const char*, struct statvfs* v) {
    memset(v, 0, sizeof(*v));
    v->f_bsize = v->f_frsize = 4096;
    v->f_bavail = 100;   // 400 KB: less than the 8 MB kept free
    return 0;
  };
  h.stopPrograms = [&]() { stopped = true; return true; };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(1, r.counters.fail);
  EXPECT_NE(std::string::npos, r.counters.error.find("Not enough space")) << r.counters.error;
  EXPECT_FALSE(stopped);   // no program was closed for nothing
  EXPECT_EQ(0, countFiles(root + "/card"));
  EXPECT_EQ(3, countFiles(src));
}

TEST_F(FileJob, SpaceCheckPassesWithRoom) {
  Hooks h = testHooks();
  h.statvfs = [](const char*, struct statvfs* v) {
    memset(v, 0, sizeof(*v));
    v->f_bsize = v->f_frsize = 4096;
    v->f_bavail = 4096;   // 16 MB
    return 0;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0, r.counters.fail);
}

// ---- H5: a short copy never deletes the source ----

TEST_F(FileJob, ErrorAtFlushKeepsTheSource) {
  Hooks h = testHooks();
  int syncs = 0;
  h.io.syncfs = [&](int) { syncs++; errno = EIO; return -1; };   // the write error a card reports only on flush
  int relocated = 0;
  h.relocate = [&](int) { relocated++; return true; };
  const Result r = run({movePair()}, h);
  EXPECT_EQ(1, syncs);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(0, relocated);   // the program is never pointed at copies that may not be there
  EXPECT_GE(r.counters.fail, 1);
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

TEST_F(FileJob, FullDestinationStopsTheMove) {
  Hooks h = testHooks();
  h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
    if (n > 1000) {   // half of it, then the card is full
      const ssize_t w = write(fd, b, n / 2);
      (void)w;
      errno = ENOSPC;
      return -1;
    }
    return write(fd, b, n);
  };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_NE(std::string::npos, r.counters.error.find("full")) << r.counters.error;
  EXPECT_EQ(3, countFiles(src));
  EXPECT_FALSE(exists(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(card + "/sub/b.sav.nanocopy"));
}

TEST_F(FileJob, SilentShortWriteIsCaughtBySize) {
  Hooks h = testHooks();
  h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
    const ssize_t w = write(fd, b, n > 100 ? 100 : n);   // claims all of it
    return w < 0 ? w : (ssize_t)n;
  };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_FALSE(exists(card + "/sub/b.sav"));
}

// ---- folders ----

TEST_F(FileJob, MoveKeepsEmptyFolders) {
  mkdirs(src + "/states/empty");
  mkdirs(src + "/cheats");
  const Result r = run({movePair()}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(isDir(card + "/states/empty"));
  EXPECT_TRUE(isDir(card + "/cheats"));
  EXPECT_FALSE(exists(src));
}

TEST_F(FileJob, SkipDirsAndMergedStay) {
  put(src + "/bios/scph.bin", "bios");
  Pair p = movePair();
  p.skipDirs = {"bios"};
  p.merged = {"sub/deeper/c.cfg"};
  const Result r = run({p}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(exists(card + "/bios"));
  EXPECT_EQ("bios", get(src + "/bios/scph.bin"));
  EXPECT_FALSE(exists(card + "/sub/deeper/c.cfg"));
  EXPECT_FALSE(exists(src + "/sub/deeper/c.cfg"));   // its data is in another file of the job
}

// ---- File Explorer ----

TEST_F(FileJob, ExplorerMoveSkipsSpecialFilesAndKeepsThem) {
  ASSERT_EQ(0, mkfifo((src + "/sub/pipe").c_str(), 0644));
  const CopyIo io = otherDrive();
  ASSERT_TRUE(treeMove(src, root + "/moved", &io));
  EXPECT_EQ("AAAA", get(root + "/moved/a.sav"));
  EXPECT_FALSE(exists(root + "/moved/sub/pipe"));
  struct stat st;
  ASSERT_EQ(0, lstat((src + "/sub/pipe").c_str(), &st));   // not copied, so not deleted
  EXPECT_TRUE(S_ISFIFO(st.st_mode));
  EXPECT_FALSE(exists(src + "/a.sav"));
}

TEST_F(FileJob, ExplorerMoveKeepsTheSourceWhenTheFlushFails) {
  for (CopyIo io : {CopyIo(), otherDrive()}) {   // moved by its name: it takes the old one again
    io.syncfs = [](int) { errno = EIO; return -1; };
    EXPECT_FALSE(treeMove(src, root + "/moved", &io));
    EXPECT_EQ(3, countFiles(src));
    EXPECT_FALSE(exists(root + "/moved"));
  }
}

// 20 GB of games to another folder of the card: no second copy of them, and nothing left out.
TEST_F(FileJob, ExplorerMoveOnOneDriveCopiesNothing) {
  ASSERT_EQ(0, mkfifo((src + "/sub/pipe").c_str(), 0644));
  const ino_t folder = inodeOf(src), file = inodeOf(src + "/sub/b.sav");
  std::atomic<uint64_t> copied{0};
  int syncs = 0;
  CopyIo io;
  io.copied = &copied;
  io.syncfs = [&](int) { syncs++; return 0; };
  ASSERT_TRUE(treeMove(src, root + "/moved", &io));
  EXPECT_FALSE(exists(src));
  EXPECT_EQ(folder, inodeOf(root + "/moved"));
  EXPECT_EQ(file, inodeOf(root + "/moved/sub/b.sav"));
  EXPECT_TRUE(exists(root + "/moved/sub/pipe"));
  EXPECT_EQ(0u, copied.load());
  EXPECT_EQ(1, syncs);
}

// A drive without renameat2's RENAME_NOREPLACE: the name is looked at first.
TEST_F(FileJob, ARenameNeverReplacesOnADriveThatCannotPromiseIt) {
  put(root + "/there", "mine");
  bool unsupported = true;
  EXPECT_EQ(EEXIST, renameNoReplace(src + "/a.sav", root + "/there", &unsupported));
  EXPECT_EQ("mine", get(root + "/there"));
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_EQ(0, renameNoReplace(src + "/a.sav", root + "/free", &unsupported));
  EXPECT_EQ("AAAA", get(root + "/free"));
}

// A drive that cannot rename at all, or not from there: copied, as before. A server that keeps the two folders
// on different disks only refuses (FTP's 550 is EACCES, WebDAV's 405 EPERM and 502 EIO).
TEST_F(FileJob, ExplorerMoveCopiesWhereARenameDoesNotGo) {
  int n = 0;
  for (const int err : {EXDEV, ENOSYS, EOPNOTSUPP, EACCES, EPERM, EIO}) {
    CopyIo io;
    io.rename = [err](const std::string&, const std::string&) { return err; };
    const std::string to = root + "/moved" + std::to_string(n++);
    ASSERT_TRUE(treeMove(src, to, &io)) << err;
    EXPECT_FALSE(exists(src)) << err;
    EXPECT_EQ(3, countFiles(to)) << err;
    ASSERT_EQ(0, rename(to.c_str(), src.c_str()));
  }
}

// The server did it but its answer was lost, or somebody else took the name: what is there is not touched.
TEST_F(FileJob, ExplorerMoveCopiesNothingWhenARenameMayHaveBeenDone) {
  CopyIo io;
  io.rename = [](const std::string& from, const std::string& to) { return rename(from.c_str(), to.c_str()) == 0 ? EIO : errno; };
  EXPECT_FALSE(treeMove(src, root + "/moved", &io));
  EXPECT_FALSE(exists(src));
  EXPECT_EQ(3, countFiles(root + "/moved"));
  io.rename = [&](const std::string&, const std::string& to) { put(to + "/theirs", "x"); return EACCES; };
  EXPECT_FALSE(treeMove(root + "/moved", root + "/taken", &io));
  EXPECT_EQ(3, countFiles(root + "/moved"));
  EXPECT_EQ(1, countFiles(root + "/taken"));
}

// What is moved is a link to a folder on another drive: the drive to flush is the one the link is on.
TEST_F(FileJob, ExplorerMoveFlushesTheFoldersOwnDrive) {
  ASSERT_EQ(0, symlink(outside.c_str(), (root + "/lnk").c_str()));
  mkdirs(root + "/to");
  for (CopyIo io : {CopyIo(), otherDrive()}) {
    ino_t flushed = 0;
    io.syncfs = [&](int fd) { struct stat st; if (fstat(fd, &st) == 0) flushed = st.st_ino; return 0; };
    ASSERT_TRUE(treeMove(root + "/lnk", root + "/to/lnk", &io));
    EXPECT_EQ(inodeOf(root + "/to"), flushed);
    ASSERT_EQ(0, rename((root + "/to/lnk").c_str(), (root + "/lnk").c_str()));
  }
}

// A link on a card that leads to a folder of Nano's own.
TEST_F(FileJob, ExplorerNeverPastesThroughALinkIntoAPrivatePlace) {
  mkdirs(root + "/private");
  ASSERT_EQ(0, symlink((root + "/private").c_str(), (root + "/lnk").c_str()));
  const auto before = nanoshared::privateRoots();
  nanoshared::privateRoots().push_back(root + "/private");
  mkdirs(root + "/empty");
  EXPECT_FALSE(treeMove(src, root + "/lnk/emu"));
  EXPECT_FALSE(treeCopy(src, root + "/lnk/emu"));
  EXPECT_FALSE(treeCopy(root + "/empty", root + "/lnk/empty"));   // no file in it to be refused
  nanoshared::privateRoots() = before;
  EXPECT_EQ(3, countFiles(src));
  EXPECT_FALSE(exists(root + "/private/emu"));
  EXPECT_FALSE(exists(root + "/private/empty"));
}

// From /data/local/tmp to internal storage: renamed, a file keeps the group and label it has, and no app reads it.
TEST_F(FileJob, ExplorerMoveToAFolderOfAnotherGroupCopies) {
  mkdirs(root + "/shared");
  struct stat st;
  ASSERT_EQ(0, stat((root + "/shared").c_str(), &st));
  // Root may give it to any group, a user to the groups it is in.
  std::vector<gid_t> groups(geteuid() == 0 ? 0 : (size_t)std::max(0, getgroups(0, nullptr)));
  if (!groups.empty()) groups.resize((size_t)std::max(0, getgroups((int)groups.size(), groups.data())));
  if (geteuid() == 0) groups.push_back(st.st_gid + 1);
  bool given = false;
  for (const gid_t g : groups)
    given = given || (g != st.st_gid && chown((root + "/shared").c_str(), (uid_t)-1, g) == 0);
  if (!given) GTEST_SKIP() << "needs a second group (or root)";
  const ino_t was = inodeOf(src + "/a.sav");
  ASSERT_TRUE(treeMove(src + "/a.sav", root + "/shared/a.sav"));
  EXPECT_NE(was, inodeOf(root + "/shared/a.sav"));
  EXPECT_EQ("AAAA", get(root + "/shared/a.sav"));
  EXPECT_FALSE(exists(src + "/a.sav"));
}

TEST_F(FileJob, ExplorerDeleteStopsWhenCancelled) {
  std::atomic<bool> stop{true};
  CopyIo io;
  io.stop = &stop;
  const bool ok = treeRemove(src, &io);
  const int err = errno;
  EXPECT_FALSE(ok);
  EXPECT_EQ(ECANCELED, err);
  EXPECT_EQ(3, countFiles(src));
  stop = false;
  EXPECT_TRUE(treeRemove(src, &io));
  EXPECT_FALSE(exists(src));
}

// The progress window's numbers: all of it is counted first, and reached at the end. A link counts nothing.
TEST_F(FileJob, ExplorerCountsWhatItCopiesAndDeletes) {
  ASSERT_EQ(0, symlink(outside.c_str(), (src + "/sub/sys").c_str()));
  std::atomic<uint64_t> total{0}, done{0};
  uint64_t totalAtFirstWrite = 0;
  CopyIo io = otherDrive();
  io.total = &total;
  io.copied = &done;
  io.write = [&](int fd, const void* buf, size_t n) { if (!totalAtFirstWrite) totalAtFirstWrite = total; return write(fd, buf, n); };
  ASSERT_TRUE(treeCopy(src, root + "/copied", &io));
  EXPECT_EQ(10008u, totalAtFirstWrite);
  EXPECT_EQ(10008u, done.load());
  done = 0;
  ASSERT_TRUE(treeMove(src, root + "/moved", &io));
  EXPECT_EQ(10008u, done.load());   // what the move deletes is not counted again
  total = done = 0;
  ASSERT_TRUE(treeRemove(root + "/moved", &io));
  EXPECT_EQ(10008u, total.load());
  EXPECT_EQ(10008u, done.load());
  EXPECT_EQ(2, countFiles(outside));
}

// Many small files: no flush per file (each one flushes a card's cache), one per drive before the deletes.
TEST_F(FileJob, ManyFilesAreFlushedOncePerDrive) {
  for (int i = 0; i < 300; i++) put(src + "/media/" + std::to_string(i) + ".png", "img" + std::to_string(i));
  Hooks h = testHooks();
  std::atomic<int> fsyncs{0};
  int syncs = 0;
  h.io.fsync = [&](int fd) { fsyncs++; return fsync(fd); };
  h.io.syncfs = [&](int fd) { syncs++; return syncfs(fd); };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0, fsyncs);
  EXPECT_EQ(1, syncs);
  EXPECT_EQ(303, countFiles(card));
  EXPECT_FALSE(exists(src));

  CopyIo io = otherDrive();
  int feFsyncs = 0, feSyncs = 0;
  io.fsync = [&](int fd) { feFsyncs++; return fsync(fd); };
  io.syncfs = [&](int fd) { feSyncs++; return syncfs(fd); };
  ASSERT_TRUE(treeMove(card, root + "/moved", &io));
  EXPECT_EQ(0, feFsyncs);
  EXPECT_EQ(1, feSyncs);
  EXPECT_EQ(303, countFiles(root + "/moved"));
}

TEST_F(FileJob, BackupToAnotherDriveIsFlushedBeforeTheOriginalGoes) {
  // A copy (not a rename) to the backup: flushed by itself, as the original goes right after.
  struct stat a, b;
  if (stat("/dev/shm", &b) != 0 || stat(root.c_str(), &a) != 0 || a.st_dev == b.st_dev)
    GTEST_SKIP() << "needs /dev/shm on another filesystem";
  char tmpl[] = "/dev/shm/nano_filejob_bak_XXXXXX";
  ASSERT_NE(nullptr, mkdtemp(tmpl));
  const std::string bak = tmpl;
  put(card + "/a.sav", "card's");
  Hooks h = testHooks();
  int fsyncs = 0;
  h.io.fsync = [&](int) { fsyncs++; errno = EIO; return -1; };
  Pair p = movePair();
  p.backup = bak + "/emu";
  const Result r = run({p}, h);
  EXPECT_EQ(1, fsyncs);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ("AAAA", get(src + "/a.sav"));   // the backup failed: nothing deleted
  EXPECT_EQ(3, countFiles(src));
  EXPECT_FALSE(exists(bak + "/emu/a.sav"));
  // The same move with a drive that flushes: the original is in the backup, whole, and gone from its folder.
  const Result ok = run({p}, testHooks());
  EXPECT_TRUE(ok.committed);
  EXPECT_FALSE(ok.incomplete);
  EXPECT_EQ(1u, ok.conflicts.size());
  EXPECT_EQ("AAAA", get(bak + "/emu/a.sav"));
  EXPECT_EQ("card's", get(card + "/a.sav"));
  EXPECT_FALSE(exists(src));
  unlink((bak + "/emu/a.sav").c_str());
  rmdir((bak + "/emu").c_str());
  rmdir(bak.c_str());
}

// The audit's case: a file-size limit standing in for a full card. The old copy (stdio, close
// unchecked) reported success with 1000 of 3000 bytes, and a Move then deleted the source.
TEST_F(FileJob, ExplorerMoveKeepsTheSourceWhenTheDriveFills) {
  put(root + "/src.sav", std::string(3000, 'x'));
  const pid_t pid = fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    signal(SIGXFSZ, SIG_IGN);
    struct rlimit rl = {1000, 1000};
    setrlimit(RLIMIT_FSIZE, &rl);
    const CopyIo io = otherDrive();
    _exit(treeMove(root + "/src.sav", root + "/dst.sav", &io) ? 1 : 0);
  }
  int status = 0;
  ASSERT_EQ(pid, waitpid(pid, &status, 0));
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(0, WEXITSTATUS(status));   // reported as failed
  EXPECT_EQ(std::string(3000, 'x'), get(root + "/src.sav"));
  EXPECT_FALSE(exists(root + "/dst.sav"));
}

TEST_F(FileJob, ExplorerMoveCopiesLinksAsLinks) {
  ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (src + "/link").c_str()));
  const CopyIo io = otherDrive();
  ASSERT_TRUE(treeMove(src, root + "/moved", &io));
  char buf[PATH_MAX] = {};
  ASSERT_GT(readlink((root + "/moved/link").c_str(), buf, sizeof(buf) - 1), 0);
  EXPECT_EQ(outside + "/secret.conf", std::string(buf));
  EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
}

TEST_F(FileJob, ExplorerCopyNeverOverwrites) {
  put(root + "/dst/a.sav", "mine");
  EXPECT_FALSE(copyFile(src + "/a.sav", root + "/dst/a.sav", COPY_EXCL_DIRECT));
  EXPECT_EQ("mine", get(root + "/dst/a.sav"));
}

TEST_F(FileJob, ExplorerDeleteNeverFollowsALink) {
  ASSERT_EQ(0, symlink(outside.c_str(), (src + "/sub/sys").c_str()));
  ASSERT_TRUE(treeRemove(src));
  EXPECT_FALSE(exists(src));
  EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
}

// A folder that may not be removed keeps what is in it. A linked folder on a network share is such a
// one when the server refuses to delete the link: what it points to is not the player's to lose.
TEST_F(FileJob, ExplorerDeleteLeavesAFolderItMayNotRemoveWhole) {
  if (geteuid() == 0) GTEST_SKIP() << "root may remove it";
  put(root + "/locked/games/a.rom", "rom");
  ASSERT_EQ(0, chmod((root + "/locked").c_str(), 0555));
  const bool gone = treeRemove(root + "/locked/games");
  chmod((root + "/locked").c_str(), 0755);
  EXPECT_FALSE(gone);
  EXPECT_EQ("rom", get(root + "/locked/games/a.rom"));
}

TEST_F(FileJob, RenameNeverReplaces) {
  put(root + "/x", "x");
  put(root + "/y", "y");
  EXPECT_EQ(EEXIST, renameNoReplace(root + "/x", root + "/y"));
  EXPECT_EQ("y", get(root + "/y"));
  EXPECT_EQ(0, renameNoReplace(root + "/x", root + "/z"));
  EXPECT_EQ("x", get(root + "/z"));
}

TEST_F(FileJob, OpenNoFollowRefusesALinkAnywhere) {
  ASSERT_EQ(0, symlink(outside.c_str(), (root + "/lnk").c_str()));
  EXPECT_LT(openNoFollow(root + "/lnk/secret.conf", O_RDONLY), 0);
  EXPECT_LT(openNoFollow(root + "/lnk", O_RDONLY), 0);
  const int fd = openNoFollow(outside + "/secret.conf", O_RDONLY);
  EXPECT_GE(fd, 0);
  if (fd >= 0) close(fd);
  EXPECT_LT(openNoFollow(outside + "/../system/secret.conf", O_RDONLY), 0);
}

// ---- several files at once ----

namespace {

// The path an open file was opened as.
std::string fdPath(int fd) {
  char buf[PATH_MAX];
  const ssize_t n = readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), buf, sizeof(buf) - 1);
  return n > 0 ? std::string(buf, (size_t)n) : std::string();
}

bool endsWith(const std::string& s, const std::string& tail) {
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// Every file under dir (relative path -> contents).
void listFiles(const std::string& dir, const std::string& rel, std::map<std::string, std::string>* out) {
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      const std::string p = dir + "/" + e->d_name, r = rel.empty() ? e->d_name : rel + "/" + e->d_name;
      if (isDir(p)) listFiles(p, r, out);
      else (*out)[r] = get(p);
    }
    closedir(d);
  }
}
std::map<std::string, std::string> listFiles(const std::string& dir) {
  std::map<std::string, std::string> out;
  listFiles(dir, std::string(), &out);
  return out;
}

std::string bigText(size_t n, char seed) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; i++) s[i] = (char)(seed + (i * 7919) % 251);
  return s;
}

// RetroArch's shaders in small: many small files over many folders, and a few big ones.
void putMany(const std::string& dir, int files) {
  for (int i = 0; i < files; i++)
    put(dir + "/shaders/set" + std::to_string(i % 23) + "/p" + std::to_string(i % 5) + "/s" + std::to_string(i) + ".slang",
        "shader " + std::to_string(i) + std::string((size_t)(i % 97), 'x'));
  put(dir + "/big/one.bin", bigText(3 << 20, 'a'));
  put(dir + "/big/two.bin", bigText((1 << 20) + 17, 'b'));
  put(dir + "/shaders/set0/huge.png", bigText(600 << 10, 'c'));
}

// A cancel asked for part way, held so the workers cannot finish the job before run() sees it:
// with several threads they can otherwise copy every file while the counting thread waits to run
// (under load they did, twice), and a cancel asked for at `cancelAt` done is only seen after the
// last file is counted. io.write holds every write past the first `holdAfter` until run() has
// polled the cancel, so at most those files and the ones in flight finish; the held writes then
// go through, so those files still land whole. A write past `holdAfter` + the thread count is a
// file started after the cancel was seen, in the window before run() sets its halt: it waits out
// a further two seconds, by when the halt is long set (the blocked workers free the CPU for the
// counting thread), so a descheduled counting thread cannot let the job run to the end either.
// The wait is the join's, and only in that window: usually no worker starts another file.
struct CancelGate {
  int cancelAt, holdAfter, threads;
  std::atomic<int> writes{0}, held{0};
  std::atomic<bool> wanted{false}, seen{false};
  std::atomic<int> heldPolls{0};   // cancelled() polls while writes are held, short of cancelAt
  std::atomic<bool> fallback{false};   // the deadlock guard below asked, not the count
  std::mutex mu;
  std::set<std::string> heldFiles;   // the .nanocopy paths held at the cancel, under mu

  void install(Hooks& h) {
    h.copyThreads = threads;
    h.progress = [this](const Counters& c) { if (c.done >= cancelAt) wanted = true; };
    h.cancelled = [this]() {
      // A held write can be an early file whose thread was descheduled before it: the count then
      // stalls short of cancelAt and the cancel is never asked for. run() polls about every
      // 100 ms while it waits on that file, so 20 such polls ask for the cancel instead of
      // waiting for good; holdAfter writes are already through by then, so the job is still
      // part way, never whole.
      if (!wanted && held > 0 && ++heldPolls >= 20) { fallback = true; wanted = true; }
      if (wanted) seen = true;   // the held writes may go on
      return wanted.load();
    };
    h.io.write = [this](int fd, const void* b, size_t n) -> ssize_t {
      const int ticket = ++writes;
      if (ticket > holdAfter) {
        held++;
        while (!seen) usleep(1000);
        // A file held at the cancel goes on whole, however many writes it has left; a file
        // started after it (its path was never held) waits the two seconds above. At most
        // `threads` files are held at once, so the first threads tickets past holdAfter are
        // theirs whatever their paths read as.
        bool startedAfter = ticket > holdAfter + threads;
        if (startedAfter) {
          std::lock_guard<std::mutex> lk(mu);
          startedAfter = heldFiles.insert(fdPath(fd)).second;
        } else {
          std::lock_guard<std::mutex> lk(mu);
          heldFiles.insert(fdPath(fd));
        }
        if (startedAfter)
          for (int i = 0; i < 2000; i++) usleep(1000);
        held--;
      }
      return ::write(fd, b, n);
    };
  }
};

}  // namespace

TEST_F(FileJob, ManySmallAndAFewBigFilesMoveWhole) {
  putMany(src, 1200);
  const auto before = listFiles(src);
  ASSERT_EQ(1206u, before.size());
  Hooks h = testHooks();
  h.copyThreads = 4;
  int lastDone = 0, total = -1;
  bool monotonic = true;
  h.progress = [&](const Counters& c) {
    if (c.done < lastDone || c.done > c.total || (total >= 0 && c.total != total)) monotonic = false;
    lastDone = c.done;
    total = c.total;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_TRUE(monotonic);
  EXPECT_EQ(1206, r.counters.total);
  EXPECT_EQ(1206, r.counters.done);
  EXPECT_EQ(1206, r.counters.hits);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_TRUE(listFiles(card) == before);   // every file, whole, and no .nanocopy left
  EXPECT_FALSE(exists(src));
}

// An interrupted copy's temporary files in the source: never copied (a copy of x.nanocopy and x's
// own temporary file are one file), and a move deletes them with the folder.
TEST_F(FileJob, LeftoverTempFilesInTheSourceAreJunk) {
  for (int i = 0; i < 24; i++) {
    put(src + "/s/f" + std::to_string(i), "file " + std::to_string(i));
    put(src + "/s/f" + std::to_string(i) + ".nanocopy", "partial");
  }
  put(src + "/a.sav.nanocopy", "AA");
  put(src + "/only/x.nanocopy", "partial");
  for (int threads : {1, 4, 8}) {
    TempDir t{"filejob_junk"};
    const std::string c = realDir(t) + "/card";
    Hooks h = testHooks();
    h.copyThreads = threads;
    const Result rc = run({Pair{src, c}}, h);
    EXPECT_EQ(27, rc.counters.total) << threads;
    EXPECT_EQ(0, rc.counters.fail) << threads;
    EXPECT_EQ("AAAA", get(c + "/a.sav")) << threads;
    EXPECT_EQ("file 5", get(c + "/s/f5")) << threads;
    for (const auto& f : listFiles(c)) EXPECT_FALSE(endsWith(f.first, ".nanocopy")) << threads << " " << f.first;
    EXPECT_TRUE(isDir(c + "/only")) << threads;
    EXPECT_EQ("partial", get(src + "/s/f5.nanocopy")) << threads;   // a copy deletes nothing
  }
  // The name test a check of a finished copy shares (sdTreeSame leaves out what run() never copies).
  EXPECT_TRUE(isTempName("a.sav.nanocopy"));
  EXPECT_FALSE(isTempName(".nanocopy"));
  EXPECT_FALSE(isTempName("a.nanocopy.sav"));
  for (int threads : {1, 4}) {
    TempDir t{"filejob_junk_move"};
    const std::string s = realDir(t) + "/emu", c = realDir(t) + "/card";
    for (const auto& f : listFiles(src)) put(s + "/" + f.first, f.second);
    Pair p{s, c};
    p.move = true;
    p.backup = realDir(t) + "/backup";
    Hooks h = testHooks();
    h.copyThreads = threads;
    const Result r = run({p}, h);
    EXPECT_TRUE(r.committed) << threads;
    EXPECT_FALSE(r.incomplete) << threads;
    EXPECT_EQ(0, r.counters.fail) << threads << " " << r.counters.error;
    EXPECT_EQ(27, r.counters.hits) << threads;
    for (const auto& f : listFiles(c)) EXPECT_FALSE(endsWith(f.first, ".nanocopy")) << threads << " " << f.first;
    EXPECT_EQ("file 23", get(c + "/s/f23")) << threads;
    EXPECT_TRUE(isDir(c + "/only")) << threads;
    EXPECT_FALSE(exists(s)) << threads;
  }
}

// Only a regular file ending exactly in ".nanocopy" is junk, and only a move that goes through
// deletes it.
TEST_F(FileJob, TempNamesAreJunkOnlyWhenTheMoveGoesThrough) {
  put(src + "/a.sav.nanocopy", "partial");
  {
    Hooks h = testHooks();
    h.relocate = [](int) { return false; };
    run({movePair()}, h);
    EXPECT_EQ("partial", get(src + "/a.sav.nanocopy"));
  }
  {
    Hooks h = testHooks();
    h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
      if (endsWith(fdPath(fd), "/c.cfg.nanocopy")) { errno = EIO; return -1; }
      return write(fd, b, n);
    };
    const Result r = run({movePair()}, h);
    EXPECT_FALSE(r.committed);
    EXPECT_EQ("partial", get(src + "/a.sav.nanocopy"));
  }
  {
    TempDir t{"filejob_junk_link"};
    const std::string s = realDir(t) + "/emu";
    put(s + "/a.sav", "AAAA");
    put(s + "/a.sav.nanocopy", "partial");
    ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (s + "/l.nanocopy").c_str()));
    Pair p{s, realDir(t) + "/card"};
    p.move = true;
    p.backup = realDir(t) + "/backup";
    const Result r = run({p}, testHooks());
    EXPECT_FALSE(r.committed);
    EXPECT_EQ("partial", get(s + "/a.sav.nanocopy"));
    EXPECT_EQ("psk=hunter2\n", get(outside + "/secret.conf"));
    struct stat st;
    EXPECT_EQ(0, lstat((s + "/l.nanocopy").c_str(), &st));
  }
  put(src + "/d.nanocopy/f", "in a folder");
  put(src + "/nanocopy", "1");
  put(src + "/.nanocopy", "2");
  put(src + "/x.nanocopy.bak", "3");
  put(src + "/x.NANOCOPY", "4");
  put(card + "/sub/b.sav.nanocopy", "the card's stale temporary file");
  const Result r = run({movePair()}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_EQ(0, r.counters.fail) << r.counters.error;
  EXPECT_EQ("in a folder", get(card + "/d.nanocopy/f"));
  EXPECT_EQ("1", get(card + "/nanocopy"));
  EXPECT_EQ("2", get(card + "/.nanocopy"));
  EXPECT_EQ("3", get(card + "/x.nanocopy.bak"));
  EXPECT_EQ("4", get(card + "/x.NANOCOPY"));
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(card + "/sub/b.sav.nanocopy"));
  EXPECT_FALSE(exists(card + "/a.sav.nanocopy"));
  EXPECT_FALSE(exists(src));
}

TEST_F(FileJob, CancelledPartWayMoveGivesEverythingBack) {
  putMany(src, 600);
  put(card + "/keep.txt", "the card had this");
  const auto before = listFiles(src);
  Hooks h = testHooks();
  CancelGate gate{50, 100, 4};   // the cancel at 50 done, held past 100 writes (CancelGate)
  gate.install(h);
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  // Writes are not files (the big ones write in chunks), so the gate's deadlock
  // guard can ask before 50 are done; only the count's own ask proves 50.
  if (!gate.fallback) { EXPECT_GE(r.counters.done, 50); }
  EXPECT_LT(r.counters.done, r.counters.total);
  EXPECT_TRUE(listFiles(src) == before);
  const auto left = listFiles(root + "/card");
  ASSERT_EQ(1u, left.size());
  EXPECT_EQ("the card had this", left.begin()->second);
}

// Cancelled part way, a copy keeps the files that finished whole and leaves no .nanocopy behind.
// The cancel is asked for at 100 done and held past 200 writes (CancelGate), so the 8 workers
// cannot finish all 606 files before run() polls it, however the threads are scheduled.
TEST_F(FileJob, CancelledPartWayCopyLeavesOnlyWholeFiles) {
  putMany(src, 600);
  const auto before = listFiles(src);
  Hooks h = testHooks();
  CancelGate gate{100, 200, 8};
  gate.install(h);
  const Result r = run({Pair{src, card}}, h);
  if (!gate.fallback) { EXPECT_GE(r.counters.done, 100); }   // as the move case above
  EXPECT_LT(r.counters.done, r.counters.total);
  EXPECT_EQ(0, r.counters.fail);
  const auto copied = listFiles(card);
  EXPECT_GE((int)copied.size(), r.counters.hits);   // every counted copy is there
  EXPECT_LT(copied.size(), before.size());
  for (const auto& f : copied) {
    ASSERT_TRUE(before.count(f.first)) << f.first;   // no .nanocopy
    EXPECT_TRUE(before.at(f.first) == f.second) << f.first;
  }
}

TEST_F(FileJob, OneFailingFileKeepsEveryOriginal) {
  putMany(src, 800);
  put(src + "/shaders/set7/bad.slang", "unlucky");
  const auto before = listFiles(src);
  for (int threads : {1, 4, 8}) {
    Hooks h = testHooks();
    h.copyThreads = threads;
    h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
      if (endsWith(fdPath(fd), "/bad.slang.nanocopy")) { errno = EIO; return -1; }
      return write(fd, b, n);
    };
    int relocated = 0;
    h.relocate = [&](int) { relocated++; return true; };
    const Result r = run({movePair()}, h);
    EXPECT_FALSE(r.committed) << threads;
    EXPECT_EQ(0, relocated) << threads;
    EXPECT_EQ(1, r.counters.fail) << threads;
    EXPECT_EQ(r.counters.total, r.counters.done) << threads;
    EXPECT_EQ(r.counters.total - 1, r.counters.hits) << threads;
    EXPECT_EQ("Some files could not be copied.", r.counters.error) << threads;
    EXPECT_TRUE(listFiles(src) == before) << threads;
    EXPECT_EQ(0, countFiles(root + "/card")) << threads;
    EXPECT_FALSE(exists(root + "/card/emulator_config")) << threads;
  }
}

TEST_F(FileJob, FullDestinationStopsAtTheSameFileAtAnyThreadCount) {
  putMany(src, 500);
  const auto before = listFiles(src);
  Counters first;
  for (int threads : {1, 2, 4, 8, 8, 8}) {
    Hooks h = testHooks();
    h.copyThreads = threads;
    h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
      if (endsWith(fdPath(fd), "/s250.slang.nanocopy")) { errno = ENOSPC; return -1; }
      return write(fd, b, n);
    };
    const Result r = run({movePair()}, h);
    EXPECT_FALSE(r.committed);
    EXPECT_NE(std::string::npos, r.counters.error.find("full")) << r.counters.error;
    EXPECT_LT(r.counters.done, r.counters.total);
    EXPECT_EQ(1, r.counters.fail);
    EXPECT_TRUE(listFiles(src) == before) << threads;
    EXPECT_EQ(0, countFiles(root + "/card")) << threads;
    if (threads == 1) { first = r.counters; continue; }
    EXPECT_EQ(first.done, r.counters.done) << threads;
    EXPECT_EQ(first.hits, r.counters.hits) << threads;
    EXPECT_EQ(first.skip, r.counters.skip) << threads;
  }
}

// A mixed job (kept, merged, failing, and two pairs writing one file) ends the same at every
// thread count.
TEST(FileJobThreads, ResultsAreTheSameAtAnyThreadCount) {
  auto shader = [](int k) {
    return "shaders/set" + std::to_string(k % 23) + "/p" + std::to_string(k % 5) + "/s" + std::to_string(k) + ".slang";
  };
  std::map<std::string, std::string> firstFiles;
  Counters first;
  for (int threads : {1, 2, 4, 8, 8, 8}) {
    TempDir t{"filejob_threads"};   // the same tree, made the same way, each round
    const std::string root = realDir(t), src = root + "/internal/emu", other = root + "/internal/other",
                      card = root + "/card/emu";
    putMany(src, 400);
    put(src + "/shaders/set3/bad.slang", "unlucky");
    for (int i = 0; i < 60; i++) put(other + "/" + shader(i * 5), "other's");
    for (int i = 0; i < 40; i++) put(card + "/" + shader(i * 23 + 1), "card's");
    Pair a{src, card};
    a.merged = {shader(2)};
    Pair b{other, card};
    Hooks h = testHooks();
    h.copyThreads = threads;
    h.io.write = [](int fd, const void* buf, size_t n) -> ssize_t {
      if (endsWith(fdPath(fd), "/bad.slang.nanocopy")) { errno = EIO; return -1; }
      return write(fd, buf, n);
    };
    const Result r = run({a, b}, h);
    const auto files = listFiles(card);
    if (threads == 1) {
      first = r.counters;
      firstFiles = files;
      EXPECT_EQ(1, first.fail);
      EXPECT_EQ("Some files could not be copied.", first.error);
      EXPECT_GE(first.skip, 60 + 18);   // every file of b (a's came first), and the card's
      EXPECT_EQ("card's", get(card + "/" + shader(24)));
      EXPECT_EQ("shader 10", get(card + "/" + shader(10)).substr(0, 9));
      EXPECT_FALSE(exists(card + "/" + shader(2)));
      EXPECT_FALSE(exists(card + "/shaders/set3/bad.slang"));
      continue;
    }
    EXPECT_EQ(first.total, r.counters.total) << threads;
    EXPECT_EQ(first.done, r.counters.done) << threads;
    EXPECT_EQ(first.hits, r.counters.hits) << threads;
    EXPECT_EQ(first.skip, r.counters.skip) << threads;
    EXPECT_EQ(first.fail, r.counters.fail) << threads;
    EXPECT_EQ(first.error, r.counters.error) << threads;
    EXPECT_TRUE(firstFiles == files) << threads;
  }
}

// Two moved folders into one (SeedlessDS's backup/ and savestates/): a name both have is copied once,
// from the first, and the second's goes to the backup unless it is the same file.
TEST(FileJobThreads, TwoMovesIntoOneFolderAtAnyThreadCount) {
  for (int threads : {1, 4, 8}) {
    TempDir t{"filejob_twomoves"};
    const std::string root = realDir(t), a = root + "/user/backup", b = root + "/user/savestates",
                      card = root + "/card/seedlessds", bak = root + "/Nano Backup/seedlessds";
    for (int i = 0; i < 120; i++) put(a + "/g" + std::to_string(i) + ".dsv", "save " + std::to_string(i));
    for (int i = 0; i < 120; i++) put(b + "/g" + std::to_string(i) + "_0.dss", "state " + std::to_string(i));
    put(a + "/clash.dsv", "a's");
    put(b + "/clash.dsv", "b's");
    put(a + "/same.dsv", "one");
    put(b + "/same.dsv", "one");
    std::vector<Pair> pairs;
    for (const std::string& s : {a, b}) {
      Pair p{s, card};
      p.move = true;
      p.backup = bak;
      p.group = 13;
      pairs.push_back(p);
    }
    Hooks h = testHooks();
    h.copyThreads = threads;
    const Result r = run(pairs, h);
    EXPECT_TRUE(r.committed) << threads;
    EXPECT_FALSE(r.incomplete) << threads;
    EXPECT_EQ(0, r.counters.fail) << threads;
    EXPECT_EQ(244, r.counters.total) << threads;
    EXPECT_EQ(243, r.counters.hits) << threads;
    EXPECT_EQ(1, r.counters.skip) << threads;
    EXPECT_EQ("a's", get(card + "/clash.dsv")) << threads;
    EXPECT_EQ("one", get(card + "/same.dsv")) << threads;
    EXPECT_EQ("save 7", get(card + "/g7.dsv")) << threads;
    EXPECT_EQ("state 7", get(card + "/g7_0.dss")) << threads;
    ASSERT_EQ(1u, r.conflicts.size()) << threads;
    EXPECT_EQ(bak + "/clash.dsv", r.conflicts[0].backup) << threads;
    EXPECT_TRUE(r.conflicts[0].sameJob) << threads;
    EXPECT_EQ("b's", get(bak + "/clash.dsv")) << threads;
    EXPECT_EQ(242, countFiles(card)) << threads;
    EXPECT_FALSE(exists(a)) << threads;
    EXPECT_FALSE(exists(b)) << threads;
  }
}

// ---- Move Emulator Files: one emulator that cannot move leaves the others to move (groupsApart) ----

namespace {

// A file of `size` bytes that takes no room (a hole): a game too big to copy, were it copied.
void putSparse(const std::string& p, off_t size) {
  mkdirs(p.substr(0, p.find_last_of('/')));
  const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ASSERT_GE(fd, 0) << p;
  ASSERT_EQ(0, ftruncate(fd, size));
  close(fd);
}

// A drive with `freeBytes` free, in 4 KB clusters.
std::function<int(const char*, struct statvfs*)> freeSpace(uint64_t freeBytes) {
  return [freeBytes](const char*, struct statvfs* v) {
    memset(v, 0, sizeof(*v));
    v->f_bsize = v->f_frsize = 4096;
    v->f_bavail = freeBytes / 4096;
    return 0;
  };
}

// Every file under dir: its size and time.
std::map<std::string, std::pair<off_t, time_t>> treeOf(const std::string& dir) {
  std::map<std::string, std::pair<off_t, time_t>> out;
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      const std::string p = dir + "/" + e->d_name;
      struct stat st;
      if (lstat(p.c_str(), &st) != 0) continue;
      if (S_ISDIR(st.st_mode)) {
        for (const auto& kv : treeOf(p)) out[kv.first] = kv.second;
      } else {
        out[p] = {st.st_size, st.st_mtime};
      }
    }
    closedir(d);
  }
  return out;
}

class EmuMove : public FileJob {
protected:
  void SetUp() override {
    FileJob::SetUp();
    big = root + "/internal/big";
    small = root + "/internal/small";
    put(big + "/state.sav", std::string(4 << 20, 's'));   // 4 MB
    put(small + "/a.sav", "AAAA");
    put(small + "/sub/b.cfg", "b=1\n");
  }
  Pair emuPair(const std::string& from, const std::string& name, int group) const {
    Pair p{from, root + "/card/emulator_config/" + name};
    p.move = true;
    p.backup = root + "/internal/Nano Backup/emulator_config/" + name;
    p.group = group;
    return p;
  }
  std::string big, small;
};

}  // namespace

TEST_F(EmuMove, NoRoomForOneEmulatorMovesTheOthers) {
  // 8 MB kept free and 1 MB more: the 4 MB emulator does not fit, the small one does.
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(9ull << 20);
  std::vector<int> relocated;
  h.relocate = [&](int g) { relocated.push_back(g); return true; };
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(std::vector<int>{2}, relocated);   // only the one that moved is pointed at the card
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_EQ("b=1\n", get(root + "/card/emulator_config/small/sub/b.cfg"));
  EXPECT_FALSE(exists(small));
  EXPECT_EQ(std::string(4 << 20, 's'), get(big + "/state.sav"));   // left as it was
  EXPECT_FALSE(exists(root + "/card/emulator_config/big"));
  EXPECT_EQ(std::vector<int>{1}, r.failedGroups);
  ASSERT_EQ(1u, r.problems.size());
  EXPECT_EQ(1, r.problems[0].group);
  EXPECT_EQ(kGroupNoRoom, r.problems[0].why);
  EXPECT_GE(r.problems[0].need, 4ull << 20);   // what it needs, and what is left of the 9 MB
  EXPECT_LT(r.problems[0].need, 5ull << 20);
  EXPECT_EQ(1ull << 20, r.problems[0].avail);
  EXPECT_TRUE(r.conflicts.empty());
  EXPECT_FALSE(r.allGroupsOut);
}

TEST_F(EmuMove, TheNextEmulatorStillGetsTheRoomOneLeft) {
  // In the job's order: the first fits, the second does not, the third fits in what is left.
  put(big + "2/state.sav", std::string(4 << 20, 't'));
  put(root + "/internal/third/x.sav", std::string(512 << 10, 'x'));
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(13ull << 20);   // 8 MB kept, 5 MB for the files
  const Result r = run({emuPair(big, "big", 1), emuPair(big + "2", "big2", 2), emuPair(small, "small", 3),
                        emuPair(root + "/internal/third", "third", 4)},
                       h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(std::vector<int>{2}, r.failedGroups);
  EXPECT_EQ(std::string(4 << 20, 's'), get(root + "/card/emulator_config/big/state.sav"));
  EXPECT_EQ(std::string(4 << 20, 't'), get(big + "2/state.sav"));
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_EQ(std::string(512 << 10, 'x'), get(root + "/card/emulator_config/third/x.sav"));
}

TEST_F(EmuMove, WithoutGroupsApartNoRoomStillStopsEverything) {
  Hooks h = testHooks();
  h.statvfs = freeSpace(9ull << 20);
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_NE(std::string::npos, r.counters.error.find("Not enough space")) << r.counters.error;
  EXPECT_TRUE(r.problems.empty());
  EXPECT_EQ("AAAA", get(small + "/a.sav"));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

TEST_F(EmuMove, NoRoomForAnyLeavesEverythingAsItWas) {
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(100 * 4096);   // less than the 8 MB kept free
  bool stopped = false;
  h.stopPrograms = [&]() { stopped = true; return true; };
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_FALSE(stopped);
  EXPECT_EQ(2u, r.problems.size());
  EXPECT_EQ((std::vector<int>{1, 2}), r.failedGroups);
  EXPECT_TRUE(r.allGroupsOut);   // the summary says none could move
  EXPECT_GE(r.counters.fail, 2);
  EXPECT_EQ(0, countFiles(root + "/card"));
  EXPECT_EQ(3, countFiles(root + "/internal/small") + countFiles(big));
}

TEST_F(EmuMove, AnUnreadableEmulatorFolderLeavesTheOthersToMove) {
  ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (big + "/link").c_str()));   // a move takes nothing through one
  Hooks h = testHooks();
  h.groupsApart = true;
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  ASSERT_EQ(1u, r.problems.size());
  EXPECT_EQ(kGroupUnreadable, r.problems[0].why);
  EXPECT_EQ(1, r.problems[0].group);
  EXPECT_TRUE(exists(big + "/state.sav"));
  EXPECT_TRUE(exists(big + "/link"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/big"));
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(small));
}

TEST_F(EmuMove, AFileThatDoesNotCopyLeavesOnlyItsEmulator) {
  // The card has a file where the emulator's folder would go: nothing of it can be copied there.
  put(root + "/card/emulator_config/big", "not a folder");
  Hooks h = testHooks();
  h.groupsApart = true;
  std::vector<int> relocated;
  h.relocate = [&](int g) { relocated.push_back(g); return true; };
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(std::vector<int>{2}, relocated);
  ASSERT_EQ(1u, r.problems.size());
  EXPECT_EQ(kGroupCopyFailed, r.problems[0].why);
  EXPECT_EQ(std::string(4 << 20, 's'), get(big + "/state.sav"));
  EXPECT_EQ("not a folder", get(root + "/card/emulator_config/big"));
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(small));
  EXPECT_EQ("", r.counters.error);   // the problem names it; no other error
}

TEST_F(EmuMove, AnEmulatorThatCannotBePointedAtTheCardKeepsItsFiles) {
  Hooks h = testHooks();
  h.groupsApart = true;
  h.relocate = [&](int g) { return g != 1; };
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  ASSERT_EQ(1u, r.problems.size());
  EXPECT_EQ(kGroupNotSet, r.problems[0].why);
  EXPECT_TRUE(exists(big + "/state.sav"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/big/state.sav"));   // its copy goes
  EXPECT_FALSE(exists(root + "/card/emulator_config/big"));
  EXPECT_FALSE(exists(small));
}

TEST_F(EmuMove, GamesAreLeftOutAndNotCounted) {
  // Games beside an emulator's files: left where they are, and the room check counts only the rest.
  putSparse(small + "/Game (USA).cci", 2ll << 30);
  putSparse(small + "/sub/Other.3DS", 1ll << 30);
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(9ull << 20);
  Pair p = emuPair(small, "small", 2);
  p.skipExts = {"cci", "3ds"};
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.problems.empty());
  EXPECT_EQ(2, r.counters.total);
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/small/Game (USA).cci"));
  EXPECT_TRUE(exists(small + "/Game (USA).cci"));   // the games stay, so do their folders
  EXPECT_TRUE(exists(small + "/sub/Other.3DS"));
  EXPECT_FALSE(exists(small + "/a.sav"));
}

// ARMSX2 given the PS2 games' folder as its data folder: the games stay where Nano lists them, and its memory
// cards move, one named .bin and a save file of that name in a card kept as a folder among them.
TEST_F(EmuMove, Ps2GamesStayAndMemoryCardsMove) {
  const std::string from = root + "/internal/ROMs/ps2", to = root + "/card/emulator_config/armsx2";
  for (const char* game : {"/Disc Game.iso", "/CD Game.BIN", "/CD Game.cue", "/Old.mdf", "/Packed.gz"}) put(from + game, "GAME");
  put(from + "/PCSX2-Android.ini", "[Folders]\n");
  put(from + "/memcards/Mcd001.ps2", "CARD1");
  put(from + "/memcards/Mcd002.bin", "CARD2");
  put(from + "/memcards/Folder.ps2/BASLUS-20000/data.bin", "SAVE");
  put(from + "/sstates/game.p2s", "STATE");
  Pair p = emuPair(from, "armsx2", 7);
  p.skipExts = android::sdGameExts("armsx2");
  p.skipTopExts = android::sdTopGameExts("armsx2");
  Hooks h = testHooks();
  h.groupsApart = true;
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.problems.empty());
  EXPECT_EQ(5, r.counters.total);
  EXPECT_EQ("CARD1", get(to + "/memcards/Mcd001.ps2"));
  EXPECT_EQ("CARD2", get(to + "/memcards/Mcd002.bin"));
  EXPECT_EQ("SAVE", get(to + "/memcards/Folder.ps2/BASLUS-20000/data.bin"));
  EXPECT_EQ("STATE", get(to + "/sstates/game.p2s"));
  EXPECT_FALSE(exists(from + "/memcards"));
  for (const char* game : {"/Disc Game.iso", "/CD Game.BIN", "/CD Game.cue", "/Old.mdf", "/Packed.gz"}) {
    EXPECT_TRUE(exists(from + game)) << game;
    EXPECT_FALSE(exists(to + game)) << game;
  }
}

// The owner's card (test 42): Azahar's user folder is the card's 3DS games folder, 134 GB of games,
// on a card with 68 GB free. Nothing of it is copied: it is on the card already. Azahar on internal
// storage with its games in its folder: only its own folders move, and only they are counted.
TEST_F(EmuMove, AzaharsFolderOnTheCardIsLeftThere) {
  const std::string cube = "00000000-0000-0000-0000-000000000001";
  std::string uri;
  const std::string prefs = "<map><string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/" +
                            cube + "%3ARoms%2FNintendo%203DS</string></map>";
  const std::string from = android::azaharDir(prefs, &uri);
  EXPECT_EQ("/storage/" + cube + "/Roms/Nintendo 3DS", from);
  EXPECT_EQ(android::kSdLeftOnCard, android::sdCardPlace(from, "/storage/" + cube));
  EXPECT_EQ(android::kSdLeftOnCard, android::sdCardPlace(uri, "/mnt/media_rw/" + cube));
  // The same card in a fake root: 5 GB of games beside Azahar's own folders, 68 GB free.
  const std::string sd = root + "/mnt/media_rw/" + cube, games = sd + "/Roms/Nintendo 3DS";
  putSparse(games + "/Pokemon X.cci", 3ll << 30);
  putSparse(games + "/Zelda.3ds", 2ll << 30);
  put(games + "/config/config.ini", "[Core]\n");
  put(games + "/sdmc/Nintendo 3DS/save.bin", "SAVE");
  const auto before = treeOf(games);
  ASSERT_EQ(4u, before.size());
  // What emuMoveStart makes of it: Azahar has no pair (sdCardPlace), the other emulators move.
  std::vector<Pair> pairs;
  if (android::sdCardPlace(games, sd, root) == android::kSdElsewhere)
    for (const auto& part : android::azaharMoveParts(games, sd + "/emulator_config/azahar")) {
      Pair p{part.first, part.second};
      p.move = true;
      p.group = 11;
      pairs.push_back(p);
    }
  EXPECT_TRUE(pairs.empty());
  Pair other{small, sd + "/emulator_config/small"};
  other.move = true;
  other.group = 2;
  pairs.push_back(other);
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(73037512704ull);
  std::vector<int> relocated;
  h.relocate = [&](int g) { relocated.push_back(g); return true; };
  const Result r = run(pairs, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.problems.empty());
  EXPECT_EQ(2, r.counters.total);   // only the other emulator's files
  EXPECT_EQ(std::vector<int>{2}, relocated);
  EXPECT_EQ("AAAA", get(sd + "/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(sd + "/emulator_config/azahar"));
  EXPECT_EQ(before, treeOf(games));   // the games and Azahar's files, as they were
}

TEST_F(EmuMove, AzaharMovesOnlyItsOwnFolders) {
  const std::string from = root + "/internal/3DS";
  putSparse(from + "/Zelda.3ds", 2ll << 30);            // games at the top
  putSparse(from + "/Games/Mario.cia", 1ll << 30);      // and in a folder of their own
  put(from + "/Config/config.ini", "[Core]\n");         // any case: a card is FAT
  put(from + "/sdmc/Nintendo 3DS/save.bin", "SAVE");
  put(from + "/sdmc/3ds/Homebrew.3dsx", "3DSX");       // homebrew: moves with sdmc
  put(from + "/nand/data/sys.bin", "NAND");
  put(from + "/states/Zelda.cst", "STATE");
  put(from + "/cache/shader.bin", "CACHE");              // made again: stays
  put(from + "/log/azahar_log.txt", "LOG");
  const std::string to = root + "/card/emulator_config/azahar";
  std::vector<Pair> pairs;
  for (const auto& part : android::azaharMoveParts(from, to)) {
    Pair p{part.first, part.second};
    p.move = true;
    p.backup = root + "/internal/Nano Backup/emulator_config/azahar" + part.second.substr(part.second.find_last_of('/'));
    p.group = 11;
    p.skipExts = android::sdGameExts("azahar");
    pairs.push_back(p);
  }
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(9ull << 20);   // far less than the games
  int relocated = 0;
  h.relocate = [&](int) { relocated++; return true; };
  const Result r = run(pairs, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.problems.empty());
  EXPECT_EQ(1, relocated);
  EXPECT_EQ(5, r.counters.total);
  EXPECT_EQ("[Core]\n", get(to + "/config/config.ini"));
  EXPECT_EQ("SAVE", get(to + "/sdmc/Nintendo 3DS/save.bin"));
  EXPECT_EQ("3DSX", get(to + "/sdmc/3ds/Homebrew.3dsx"));
  EXPECT_EQ("NAND", get(to + "/nand/data/sys.bin"));
  EXPECT_EQ("STATE", get(to + "/states/Zelda.cst"));
  EXPECT_FALSE(exists(to + "/Zelda.3ds"));
  EXPECT_FALSE(exists(to + "/Games"));
  EXPECT_FALSE(exists(to + "/cache"));
  EXPECT_TRUE(exists(from + "/Zelda.3ds"));
  EXPECT_TRUE(exists(from + "/Games/Mario.cia"));
  EXPECT_TRUE(exists(from + "/cache/shader.bin"));
  EXPECT_FALSE(exists(from + "/Config"));
  EXPECT_FALSE(exists(from + "/sdmc"));
}

TEST_F(EmuMove, TheCardFillingUpPartWayKeepsWhatDidNotCopy) {
  // One file at a time: the first emulator copies, the second's write finds the card full, the third
  // never starts. The first moves; the other two keep every file where it was.
  put(root + "/internal/third/t.sav", "TTTT");
  Hooks h = testHooks();
  h.groupsApart = true;
  h.copyThreads = 1;
  h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
    char link[64], path[PATH_MAX] = {};
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (readlink(link, path, sizeof(path) - 1) > 0 && strstr(path, "/emulator_config/big/")) {
      errno = ENOSPC;
      return -1;
    }
    return ::write(fd, b, n);
  };
  std::vector<int> relocated;
  h.relocate = [&](int g) { relocated.push_back(g); return true; };
  const Result r = run({emuPair(small, "small", 1), emuPair(big, "big", 2), emuPair(root + "/internal/third", "third", 3)},
                       h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.allGroupsOut);
  EXPECT_EQ(std::vector<int>{1}, relocated);
  EXPECT_EQ((std::vector<int>{2, 3}), r.failedGroups);
  // Both were left because the card filled up (one hit ENOSPC, one never started), not for a bad file.
  ASSERT_EQ(2u, r.problems.size());
  for (const auto& p : r.problems) EXPECT_EQ(kGroupCardFull, p.why) << p.group;
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(small));
  EXPECT_EQ(std::string(4 << 20, 's'), get(big + "/state.sav"));
  EXPECT_EQ("TTTT", get(root + "/internal/third/t.sav"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/big/state.sav"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/third"));
}

TEST_F(EmuMove, AFileThatFailsIsNotTakenForAFullCard) {
  // One file at a time: the first emulator's file fails with an I/O error (the copy goes on), the
  // second's finds the card full and the third never starts. Only the second and third were left
  // because the card filled up.
  put(root + "/internal/third/t.sav", "TTTT");
  Hooks h = testHooks();
  h.groupsApart = true;
  h.copyThreads = 1;
  h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
    char link[64], path[PATH_MAX] = {};
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (readlink(link, path, sizeof(path) - 1) > 0) {
      if (strstr(path, "/emulator_config/small/")) { errno = EIO; return -1; }
      if (strstr(path, "/emulator_config/big/")) { errno = ENOSPC; return -1; }
    }
    return ::write(fd, b, n);
  };
  const Result r = run({emuPair(small, "small", 1), emuPair(big, "big", 2), emuPair(root + "/internal/third", "third", 3)},
                       h);
  EXPECT_FALSE(r.committed);
  EXPECT_TRUE(r.allGroupsOut);
  ASSERT_EQ(3u, r.problems.size());
  std::map<int, int> why;
  for (const auto& p : r.problems) why[p.group] = p.why;
  EXPECT_EQ(kGroupCopyFailed, why[1]);
  EXPECT_EQ(kGroupCardFull, why[2]);
  EXPECT_EQ(kGroupCardFull, why[3]);
  EXPECT_EQ("AAAA", get(small + "/a.sav"));
  EXPECT_EQ(std::string(4 << 20, 's'), get(big + "/state.sav"));
  EXPECT_EQ("TTTT", get(root + "/internal/third/t.sav"));
}

TEST_F(EmuMove, NoEmulatorThatCopiesLeavesEverythingAsItWas) {
  put(root + "/card/emulator_config/big", "not a folder");
  put(root + "/card/emulator_config/small", "not a folder");
  Hooks h = testHooks();
  h.groupsApart = true;
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_TRUE(r.allGroupsOut);
  EXPECT_EQ(2u, r.problems.size());
  EXPECT_EQ(std::string(4 << 20, 's'), get(big + "/state.sav"));
  EXPECT_EQ("AAAA", get(small + "/a.sav"));
}

TEST_F(EmuMove, AMissingFolderIsNamedAsMissing) {
  // A chosen folder that is not there (its drive is out): that emulator is left, the others move.
  Hooks h = testHooks();
  h.groupsApart = true;
  Pair gone = emuPair(root + "/usb/RetroArch", "retroarch", 0);
  gone.required = true;
  const Result r = run({gone, emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  ASSERT_EQ(1u, r.problems.size());
  EXPECT_EQ(0, r.problems[0].group);
  EXPECT_EQ(kGroupMissing, r.problems[0].why);
  EXPECT_EQ("AAAA", get(root + "/card/emulator_config/small/a.sav"));
  EXPECT_FALSE(exists(root + "/card/emulator_config/retroarch"));
}

TEST_F(EmuMove, AnEmulatorLeftOutMakesNoFoldersOnTheCard) {
  mkdirs(big + "/empty");
  Hooks h = testHooks();
  h.groupsApart = true;
  h.statvfs = freeSpace(9ull << 20);   // no room for the 4 MB one
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(exists(root + "/card/emulator_config/big"));
  EXPECT_TRUE(isDir(big + "/empty"));
}

// ---- what the menus' own jobs add: a merge that fails, an overwrite, links, merged files, room kept ----

// A merge of the newest files that ends badly after it replaced a file: what it added to the card goes,
// the newer file does not (the card would be left with neither), and the one it replaced is in the backup.
TEST_F(FileJob, AFailedMergeNeverTakesAwayAFileItReplaced) {
  for (const bool pointing : {true, false}) {   // the program is not pointed at it; a later file does not copy
    put(card + "/a.sav", "old");
    struct timespec ts[2] = {{1000, 0}, {1000, 0}};
    utimensat(AT_FDCWD, (card + "/a.sav").c_str(), ts, 0);
    Pair p{src, card};
    p.replaceOlder = true;
    p.saveReplaced = true;
    p.relocate = true;
    p.backup = backup + (pointing ? "1" : "2");
    p.group = 7;
    Hooks h = testHooks();
    h.relocate = [&](int) { return !pointing; };
    if (!pointing)
      h.io.write = [](int fd, const void* b, size_t n) -> ssize_t {
        if (endsWith(fdPath(fd), "/c.cfg.nanocopy")) { errno = EIO; return -1; }
        return write(fd, b, n);
      };
    const Result r = run({p}, h);
    EXPECT_EQ(pointing, r.committed);
    EXPECT_EQ(pointing ? 1u : 0u, r.failedGroups.size());
    EXPECT_EQ(1, r.counters.fail) << pointing;
    EXPECT_EQ("AAAA", get(card + "/a.sav")) << pointing;
    EXPECT_EQ("old", get(p.backup + "/a.sav")) << pointing;
    EXPECT_EQ(1, countFiles(card)) << pointing;   // the ones it added are gone
    EXPECT_EQ("AAAA", get(src + "/a.sav")) << pointing;
    EXPECT_EQ(3, countFiles(src)) << pointing;
  }
}

// The clash prompt's Overwrite: one file over the card's, its source gone only once the card has it.
TEST_F(FileJob, AnOverwriteThatFailsKeepsBothFiles) {
  put(card + "/a.sav", "card's");
  Pair p{src + "/a.sav", card + "/a.sav"};
  p.move = true;
  p.overwrite = true;
  Hooks h = testHooks();
  h.io.write = [](int, const void*, size_t) -> ssize_t { errno = EIO; return -1; };
  const Result bad = run({p}, h);
  EXPECT_FALSE(bad.committed);
  EXPECT_EQ(1, bad.counters.fail);
  EXPECT_EQ("card's", get(card + "/a.sav"));
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  const Result ok = run({p}, testHooks());
  EXPECT_TRUE(ok.committed);
  EXPECT_EQ(0, ok.counters.fail);
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_FALSE(exists(src + "/a.sav"));
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));   // the rest of its folder stays
}

// A link of the same size in the copy's place holds nothing of the file.
TEST_F(FileJob, ACopySwappedForALinkAtDeleteKeepsTheSource) {
  const std::string target = outside + "/b.sav", text(target.size(), 'q');
  put(src + "/q.sav", text);
  Hooks h = testHooks();
  h.relocate = [&](int) {
    return unlink((card + "/q.sav").c_str()) == 0 && symlink(target.c_str(), (card + "/q.sav").c_str()) == 0;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ(text, get(src + "/q.sav"));
  EXPECT_FALSE(exists(src + "/a.sav"));   // the rest went as it should
}

// ES-DE's lists: merged's data waits in another folder of the job (mergedInto). While it still does, the
// original is the only file in its place and stays.
TEST_F(FileJob, AMergedOriginalStaysWhileItsDataWaits) {
  const std::string stage = root + "/internal/stage";
  put(stage + "/sub/deeper/c.cfg", "c=1\nd=2\n");
  Pair p = movePair();
  p.merged = {"sub/deeper/c.cfg"};
  p.mergedInto = {root + "/internal/none", stage};
  const Result waits = run({p}, testHooks());
  EXPECT_TRUE(waits.committed);
  EXPECT_TRUE(waits.incomplete);
  EXPECT_EQ("c=1\n", get(src + "/sub/deeper/c.cfg"));
  EXPECT_FALSE(exists(src + "/a.sav"));
  ASSERT_EQ(0, unlink((stage + "/sub/deeper/c.cfg").c_str()));   // it has gone to the card
  const Result r = run({p}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_FALSE(exists(src));
}

// A folder its program has no setting for (linkTo): a link to the card takes its place, and its files are
// on the card or in the backup.
TEST_F(FileJob, ALinkToTheCardTakesTheFoldersPlace) {
  put(card + "/a.sav", "card's");
  Pair p = movePair();
  p.linkTo = card;
  std::vector<std::string> labelled;
  Hooks h = testHooks();
  h.restorecon = [&](const std::string& path) { labelled.push_back(path); };
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_EQ(0, r.counters.fail);
  char buf[PATH_MAX] = {};
  ASSERT_GT(readlink(src.c_str(), buf, sizeof(buf) - 1), 0);
  EXPECT_EQ(card, std::string(buf));
  EXPECT_EQ(std::vector<std::string>{src}, labelled);
  EXPECT_EQ("card's", get(src + "/a.sav"));   // through the link
  EXPECT_EQ(std::string(10000, 'b'), get(src + "/sub/b.sav"));
  EXPECT_EQ("AAAA", get(backup + "/a.sav"));
  EXPECT_FALSE(exists(src + ".nanomove"));
}

TEST_F(FileJob, OneLinkThatFailsPutsTheGroupsFoldersBack) {
  const std::string two = root + "/internal/two";
  put(two + "/t.sav", "TT");
  put(root + "/card/not-a-folder", "x");
  Pair p = movePair(), q{two, root + "/card/emulator_config/two"};
  p.linkTo = card;
  q.move = true;
  q.group = p.group;
  q.linkTo = root + "/card/not-a-folder";
  const Result r = run({p, q}, testHooks());
  EXPECT_EQ(std::vector<int>{7}, r.failedGroups);
  EXPECT_TRUE(isDir(src));   // the folder itself, not the link that had taken its place
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ("TT", get(two + "/t.sav"));
  EXPECT_FALSE(exists(src + ".nanomove"));
  EXPECT_EQ(1, countFiles(root + "/card"));   // only the file that was there
}

// Internal storage keeps the room the system needs (Pair::spare), more than the usual 8 MB.
TEST_F(FileJob, TheRoomTheSystemNeedsIsKept) {
  Hooks h = testHooks();
  h.statvfs = freeSpace(100ull << 20);
  Pair p = movePair();
  p.spare = 200ull << 20;
  const Result none = run({p}, h);
  EXPECT_FALSE(none.committed);
  EXPECT_NE(std::string::npos, none.counters.error.find("Not enough space")) << none.counters.error;
  EXPECT_EQ(3, countFiles(src));
  p.spare = 50ull << 20;
  EXPECT_TRUE(run({p}, h).committed);
}

// The File Explorer's Copy: everything as it was, the source untouched; onto a folder that has the
// files, a copy or a move replaces none and takes nothing away.
TEST_F(FileJob, ExplorerCopyAndMoveNeverReplaceAFile) {
  ASSERT_EQ(0, chmod((src + "/a.sav").c_str(), 0750));
  ASSERT_EQ(0, symlink((outside + "/secret.conf").c_str(), (src + "/link").c_str()));
  const auto before = listFiles(src);
  ASSERT_TRUE(treeCopy(src, root + "/copied"));
  EXPECT_TRUE(listFiles(src) == before);
  EXPECT_TRUE(listFiles(root + "/copied") == before);
  struct stat st;
  ASSERT_EQ(0, lstat((root + "/copied/a.sav").c_str(), &st));
  EXPECT_EQ(0750, (int)(st.st_mode & 07777));
  put(root + "/copied/a.sav", "mine");
  EXPECT_FALSE(treeCopy(src, root + "/copied"));
  EXPECT_FALSE(treeMove(src, root + "/copied"));
  const CopyIo io = otherDrive();
  EXPECT_FALSE(treeMove(src, root + "/copied", &io));
  EXPECT_EQ("mine", get(root + "/copied/a.sav"));
  EXPECT_EQ(4, countFiles(root + "/copied"));   // and what was there is not taken for its own copy
  EXPECT_TRUE(listFiles(src) == before);
}

// The card is full part way: what was copied goes again, but not a folder that was there, nor what it holds.
TEST_F(FileJob, ExplorerCopyThatFailsLeavesNothingBehind) {
  const auto before = listFiles(src);
  CopyIo io = otherDrive();
  uint64_t room = 0;
  io.write = [&](int fd, const void* buf, size_t n) -> ssize_t {
    if (n > room) { errno = ENOSPC; return -1; }
    room -= n;
    return write(fd, buf, n);
  };
  for (const uint64_t bytes : {0u, 5u, 9000u, 10003u}) {   // the files are 4, 4 and 10000 bytes
    room = bytes;
    EXPECT_FALSE(treeCopy(src, root + "/to", &io)) << bytes;
    EXPECT_FALSE(exists(root + "/to")) << bytes;
    room = bytes;
    EXPECT_FALSE(treeMove(src, root + "/to", &io)) << bytes;
    EXPECT_FALSE(exists(root + "/to")) << bytes;
    EXPECT_TRUE(listFiles(src) == before) << bytes;
  }
  put(root + "/to/mine", "mine");
  room = 9000;
  EXPECT_FALSE(treeCopy(src, root + "/to", &io));
  EXPECT_EQ(1, countFiles(root + "/to"));
  EXPECT_EQ("mine", get(root + "/to/mine"));
}

// One file the card cannot take (a name with a colon, one over 4 GB): a copy brings the rest and says that it is
// not all, a move changes nothing.
TEST_F(FileJob, ExplorerCopyGoesOnAfterAFileThatDoesNotCopy) {
  const auto before = listFiles(src);
  std::atomic<bool> kept{false};
  CopyIo io = otherDrive();
  io.kept = &kept;
  io.write = [&](int fd, const void* buf, size_t n) -> ssize_t {
    if (n > 100) { errno = EFBIG; return -1; }   // b.sav
    return write(fd, buf, n);
  };
  const bool ok = treeCopy(src, root + "/to", &io);
  const int err = errno;
  EXPECT_FALSE(ok);
  EXPECT_NE(ECANCELED, err);
  EXPECT_TRUE(kept.load());
  EXPECT_EQ("AAAA", get(root + "/to/a.sav"));
  EXPECT_EQ("c=1\n", get(root + "/to/sub/deeper/c.cfg"));
  EXPECT_FALSE(exists(root + "/to/sub/b.sav"));
  kept = false;
  EXPECT_FALSE(treeMove(src, root + "/moved", &io));
  EXPECT_FALSE(kept.load());
  EXPECT_FALSE(exists(root + "/moved"));
  EXPECT_FALSE(treeCopy(src + "/sub/b.sav", root + "/b.sav", &io));   // that file alone: nothing arrived
  EXPECT_FALSE(kept.load());
  io.write = [](int, const void*, size_t) -> ssize_t { errno = EIO; return -1; };
  EXPECT_FALSE(treeCopy(src, root + "/none", &io));   // nor of these: no empty folders are left
  EXPECT_FALSE(kept.load());
  EXPECT_FALSE(exists(root + "/none"));
  EXPECT_TRUE(listFiles(src) == before);
}

// Files on a server go one by one, and Cancel comes too late for a move whose copy is whole: each one that goes
// shows that it gets on, and one that cannot go is not a failed move whose new folder may be deleted.
TEST_F(FileJob, ExplorerMoveSaysWhenItsCopyIsWhole) {
  std::atomic<bool> kept{false}, stop{false};
  int before = 0, after = 0;
  CopyIo io = otherDrive();
  io.kept = &kept;
  io.stop = &stop;
  io.alive = [&]() { (kept ? after : before)++; stop = kept.load(); };
  io.syncfs = [&](int) { EXPECT_FALSE(kept.load()); put(src + "/a.sav", "longer now"); return 0; };
  EXPECT_FALSE(treeMove(src, root + "/moved", &io));   // a.sav changed meanwhile: it stays
  EXPECT_TRUE(kept.load());
  EXPECT_EQ(9, before);   // the 3 folders and 3 files, and a part of each file
  EXPECT_EQ(4, after);    // 2 files and 2 folders
  EXPECT_EQ("longer now", get(src + "/a.sav"));
  EXPECT_EQ(3, countFiles(root + "/moved"));
}

// Taking back and deleting show that they get on too.
TEST_F(FileJob, ExplorerUndoAndDeleteShowThatTheyGetOn) {
  std::atomic<bool> stop{false};
  int back = 0;
  CopyIo io;
  io.stop = &stop;
  io.alive = [&]() { if (stop) back++; };
  io.syncfs = [&](int) { stop = true; return 0; };
  EXPECT_FALSE(treeCopy(src, root + "/to", &io));
  EXPECT_FALSE(exists(root + "/to"));
  EXPECT_EQ(6, back);
  stop = false;
  int gone = 0;
  io.alive = [&]() { gone++; };
  EXPECT_TRUE(treeRemove(src, &io));
  EXPECT_GE(gone, 3);
}

// Cancel in the middle of a file, and while the card takes in what was written.
TEST_F(FileJob, ExplorerCancelLeavesEverythingAsItWas) {
  const auto before = listFiles(src);
  for (const bool move : {false, true}) {
    for (const bool flushing : {false, true}) {
      std::atomic<bool> stop{false};
      CopyIo io = otherDrive();
      io.stop = &stop;
      io.write = [&](int fd, const void* buf, size_t n) { if (!flushing && n > 100) stop = true; return write(fd, buf, n); };
      io.syncfs = [&](int) { stop = true; return 0; };
      const bool ok = move ? treeMove(src, root + "/to", &io) : treeCopy(src, root + "/to", &io);
      const int err = errno;
      EXPECT_FALSE(ok) << move << flushing;
      EXPECT_EQ(ECANCELED, err) << move << flushing;
      EXPECT_FALSE(exists(root + "/to")) << move << flushing;
      EXPECT_TRUE(listFiles(src) == before) << move << flushing;
    }
  }
}

// ---- the review of the engine: what a move must never call done, mix or lose ----

namespace {

void setMtime(const std::string& p, time_t t) {
  struct timespec ts[2] = {{t, 0}, {t, 0}};
  ASSERT_EQ(0, utimensat(AT_FDCWD, p.c_str(), ts, 0)) << p;
}

}  // namespace

// A bring-back whose earlier copy cannot be removed (here a link in its path): the old files would be
// taken for new copies, and the emulator pointed at old and new ones mixed.
TEST_F(FileJob, AnEarlierTrysCopyThatStaysIsNeverPointedAt) {
  const std::string real = root + "/internal/real", copy = root + "/internal/via/vita.nano-new";
  put(real + "/vita.nano-new/a.sav", "an older a");
  ASSERT_EQ(0, symlink(real.c_str(), (root + "/internal/via").c_str()));
  Pair p{src, copy};
  p.relocate = true;
  p.group = 7;
  p.removeFirst = {copy};
  for (const bool apart : {false, true}) {
    int relocated = 0;
    Hooks h = testHooks();
    h.groupsApart = apart;
    h.relocate = [&](int) { relocated++; return true; };
    const Result r = run({p}, h);
    EXPECT_FALSE(r.committed) << apart;
    EXPECT_EQ(0, relocated) << apart;
    EXPECT_GE(r.counters.fail, 1) << apart;
    EXPECT_EQ("an older a", get(real + "/vita.nano-new/a.sav")) << apart;
    EXPECT_EQ(1, countFiles(real)) << apart;
    EXPECT_EQ(3, countFiles(src)) << apart;
  }
}

// The card pulled out right after the last file: nothing is pointed at it.
TEST_F(FileJob, ACardGoneBeforeTheFlushFailsTheMove) {
  int relocated = 0;
  Hooks h = testHooks();
  h.progress = [&](const Counters& c) {
    if (c.total > 0 && c.done == c.total) (void)rename((root + "/card").c_str(), (root + "/card.out").c_str());
  };
  h.relocate = [&](int) { relocated++; return true; };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(0, relocated);
  EXPECT_EQ(1, r.counters.fail);
  EXPECT_EQ(3, countFiles(src));
}

TEST_F(FileJob, ACancelDuringTheFlushGivesEverythingBack) {
  bool asked = false;
  Hooks h = testHooks();
  h.io.syncfs = [&](int) { asked = true; return 0; };
  h.cancelled = [&]() { return asked; };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

// ES-DE's media folder is switched to the copy: one its drive did not take is not a copy.
TEST_F(FileJob, ACopyItsDriveRefusesAtTheFlushFails) {
  Hooks h = testHooks();
  h.io.syncfs = [](int) { errno = EIO; return -1; };
  const Result r = run({Pair{src, card}}, h);
  EXPECT_EQ(1, r.counters.fail);
  EXPECT_EQ(3, countFiles(src));
}

// What a power cut can leave of an earlier copy: an empty file. It is not the card's own to be kept.
TEST_F(FileJob, AnEmptyFileOnTheCardIsNotKeptOverTheOriginal) {
  put(card + "/a.sav", "");
  const Result r = run({movePair()}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_TRUE(r.conflicts.empty());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_FALSE(exists(src));
}

// An original written again after it was copied, to the same size: its copy is the old one.
TEST_F(FileJob, AnOriginalChangedSinceItsCopyStays) {
  setMtime(src + "/a.sav", 1000);
  Hooks h = testHooks();
  h.relocate = [&](int) {
    put(src + "/a.sav", "BBBB");
    setMtime(src + "/a.sav", 2000);
    return true;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ("BBBB", get(src + "/a.sav"));
  EXPECT_FALSE(exists(src + "/sub"));   // the rest went as it should
}

// The card's file an original clashed with has gone meanwhile: the original is the only one left.
TEST_F(FileJob, AClashWhoseCardFileIsGoneStaysWhereItIs) {
  put(card + "/a.sav", "card's");
  Hooks h = testHooks();
  h.relocate = [&](int) { return unlink((card + "/a.sav").c_str()) == 0; };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.incomplete);
  EXPECT_TRUE(r.conflicts.empty());
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_FALSE(exists(backup + "/a.sav"));
  EXPECT_FALSE(exists(src + "/sub"));
}

// Files that should have gone and did not are counted and named: an original, and a failed move's copy.
TEST_F(FileJob, AnOriginalThatCannotBeDeletedIsSaid) {
  setMtime(src + "/a.sav", 1000);
  Hooks h = testHooks();
  h.relocate = [&](int) {   // a folder with something in it where the file was
    unlink((src + "/a.sav").c_str());
    put(src + "/a.sav/x", "x");
    setMtime(src + "/a.sav", 1000);
    return true;
  };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);   // its copy is on the card
  EXPECT_EQ(1, r.counters.fail);
  EXPECT_NE(std::string::npos, r.counters.error.find("a.sav could not be deleted")) << r.counters.error;
  EXPECT_EQ("x", get(src + "/a.sav/x"));
}

TEST_F(FileJob, AFailedMovesCopyThatStaysIsCounted) {
  Hooks h = testHooks();
  h.relocate = [&](int) {
    unlink((card + "/a.sav").c_str());
    put(card + "/a.sav/x", "x");
    return false;
  };
  const Result r = run({movePair()}, h);
  EXPECT_EQ(2, r.counters.fail);   // the program that was not pointed at the card, and the copy still there
  EXPECT_EQ(3, countFiles(src));
}

// "Nothing was deleted" is so: a backup that stops part way leaves every folder too.
TEST_F(FileJob, ABackupThatStopsPartWayDeletesNothing) {
  const std::string one = root + "/internal/one", cardOne = root + "/card/emulator_config/one";
  put(one + "/deep/f.sav", "ones");
  put(cardOne + "/deep/f.sav", "card's one");
  put(card + "/a.sav", "card's");
  put(root + "/blocked", "not a folder");
  Pair p{one, cardOne}, q = movePair();
  p.move = true;
  p.backup = root + "/internal/Nano Backup/one";
  p.group = 7;
  q.backup = root + "/blocked/emu";
  const Result r = run({p, q}, testHooks());
  EXPECT_TRUE(r.incomplete);
  EXPECT_NE(std::string::npos, r.counters.error.find("Nothing was deleted")) << r.counters.error;
  EXPECT_EQ(3, countFiles(src));
  EXPECT_TRUE(isDir(one + "/deep"));
  EXPECT_EQ("ones", get(p.backup + "/deep/f.sav"));
}

// Two names a card sees as one (here one file under two names): a clash within the move, whose backup is
// the only copy of a different file, so no choice about the card's files may delete it.
TEST_F(FileJob, AClashOfTwoNamesACardSeesAsOneIsWithinTheMove) {
  const std::string dir = root + "/internal/covers", to = root + "/card/covers";
  put(dir + "/1/Cover.png", "the first");
  put(dir + "/2/m.png", "m");
  put(dir + "/3/cover.png", "another picture");
  std::vector<Pair> pairs;
  for (const char* f : {"1/Cover.png", "2/m.png", "3/cover.png"}) {
    Pair p{dir + "/" + f, to + std::string(f).substr(1)};
    p.move = true;
    p.backup = root + "/internal/Nano Backup" + std::string(f).substr(1);
    pairs.push_back(p);
  }
  Hooks h = testHooks();
  h.copyThreads = 1;   // in order: the card "has" cover.png once Cover.png is there
  h.io.write = [&](int fd, const void* b, size_t n) -> ssize_t {
    if (endsWith(fdPath(fd), "/m.png.nanocopy")) { EXPECT_EQ(0, link((to + "/Cover.png").c_str(), (to + "/cover.png").c_str())); }
    return write(fd, b, n);
  };
  const Result r = run(pairs, h);
  EXPECT_TRUE(r.committed);
  ASSERT_EQ(1u, r.conflicts.size());
  EXPECT_TRUE(r.conflicts[0].sameJob);
  EXPECT_EQ("another picture", get(r.conflicts[0].backup));
  EXPECT_EQ("the first", get(to + "/Cover.png"));
}

// The clash prompt's Overwrite with two backups of one card file: one goes there, the other stays.
TEST_F(FileJob, TwoOverwritesOfOneFileLoseNeither) {
  put(card + "/g.png", "card's");
  put(backup + "/g.png", "AAAA");
  put(backup + "/g (2).png", "BBBB");   // the same size: a look at the sizes would let it be deleted
  std::vector<Pair> pairs;
  for (const char* f : {"/g.png", "/g (2).png"}) {
    Pair p{backup + f, card + "/g.png"};
    p.move = true;
    p.overwrite = true;
    pairs.push_back(p);
  }
  const Result r = run(pairs, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ("AAAA", get(card + "/g.png"));
  EXPECT_FALSE(exists(backup + "/g.png"));
  EXPECT_EQ("BBBB", get(backup + "/g (2).png"));
}

// ---- its links ----

// A link whose folder is not there is found before the program's own settings change.
TEST_F(FileJob, ALinkWithNoFolderToGoToChangesNoSettings) {
  put(root + "/card/not-a-folder", "x");
  Pair p = movePair();
  p.linkTo = root + "/card/not-a-folder";
  int relocated = 0;
  Hooks h = testHooks();
  h.relocate = [&](int) { relocated++; return true; };
  const Result r = run({p}, h);
  EXPECT_EQ(0, relocated);
  EXPECT_EQ(std::vector<int>{7}, r.failedGroups);
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ(1, countFiles(root + "/card"));
}

// The second link fails once the first is made (its original is not a folder): the first goes back.
TEST_F(FileJob, ALinkThatFailsAfterAnotherPutsThatOneBack) {
  const std::string two = root + "/internal/two.sav";
  put(two, "TT");
  Pair p = movePair(), q{two, root + "/card/emulator_config/two.sav"};
  p.linkTo = card;
  q.move = true;
  q.group = p.group;
  q.linkTo = root + "/card/emulator_config";
  const Result r = run({p, q}, testHooks());
  EXPECT_EQ(std::vector<int>{7}, r.failedGroups);
  EXPECT_TRUE(isDir(src));
  EXPECT_EQ(3, countFiles(src));
  EXPECT_EQ("TT", get(two));
  EXPECT_FALSE(exists(src + ".nanomove"));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

// ---- its room ----

// A pair that leaves the card's file alone does not hide the one that writes it.
TEST_F(FileJob, TheRoomForAnOverwriteCountsAfterAClash) {
  put(card + "/a.sav", "card's");
  putSparse(root + "/internal/new/a.sav", 20 << 20);
  Pair stays{src + "/a.sav", card + "/a.sav"}, over{root + "/internal/new/a.sav", card + "/a.sav"};
  stays.move = over.move = over.overwrite = true;
  Hooks h = testHooks();
  h.statvfs = freeSpace(9ull << 20);
  const Result r = run({stays, over}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_NE(std::string::npos, r.counters.error.find("Not enough space")) << r.counters.error;
  EXPECT_EQ("card's", get(card + "/a.sav"));
}

// Four overwrites at once hold four new files beside four old ones: 4 MB more, 4 MB meanwhile, 8 MB kept.
TEST_F(FileJob, TheRoomForOverwritesCountsTheOnesCopiedAtOnce) {
  std::vector<Pair> pairs;
  for (int i = 0; i < 4; i++) {
    const std::string f = "/" + std::to_string(i) + ".state";
    putSparse(root + "/internal/new" + f, 2 << 20);
    putSparse(card + f, 1 << 20);
    Pair p{root + "/internal/new" + f, card + f};
    p.move = p.overwrite = true;
    pairs.push_back(p);
  }
  Hooks h = testHooks();
  h.statvfs = freeSpace(15ull << 20);
  EXPECT_NE(std::string::npos, run(pairs, h).counters.error.find("Not enough space"));
  h.statvfs = freeSpace(16ull << 20);
  EXPECT_TRUE(run(pairs, h).committed);
}

// The files a merge replaces are copied to the backup: that takes room too.
TEST_F(FileJob, TheRoomForWhatAMergeKeepsIsCounted) {
  putSparse(card + "/a.sav", 20 << 20);
  setMtime(card + "/a.sav", 1000);
  Pair p{src, card};
  p.replaceOlder = p.saveReplaced = p.relocate = true;
  p.backup = backup;
  p.group = 7;
  Hooks h = testHooks();
  h.statvfs = freeSpace(9ull << 20);
  const Result r = run({p}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_NE(std::string::npos, r.counters.error.find("Not enough space")) << r.counters.error;
  EXPECT_FALSE(exists(backup));
}

// ---- its groups ----

TEST_F(EmuMove, NoEmulatorPointedAtTheCardIsNoMove) {
  Hooks h = testHooks();
  h.groupsApart = true;
  h.relocate = [](int) { return false; };
  const Result r = run({emuPair(big, "big", 1), emuPair(small, "small", 2)}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_TRUE(r.allGroupsOut);
  EXPECT_EQ(2u, r.problems.size());
  EXPECT_EQ(0, countFiles(root + "/card"));
  EXPECT_EQ(3, countFiles(small) + countFiles(big));
}

// Two drives in one move (emulators to the card, others back to internal storage): the card filling up, or
// failing when it is flushed, leaves only the emulators that go there.
TEST_F(EmuMove, AFailingCardDoesNotStopWhatGoesToAnotherDrive) {
  struct stat a, b;
  if (stat("/dev/shm", &b) != 0 || stat(root.c_str(), &a) != 0 || a.st_dev == b.st_dev)
    GTEST_SKIP() << "needs /dev/shm on another filesystem";
  char tmpl[] = "/dev/shm/nano_filejob_back_XXXXXX";
  ASSERT_NE(nullptr, mkdtemp(tmpl));
  const std::string other = tmpl;
  const dev_t cardDev = a.st_dev;
  for (const bool full : {true, false}) {
    Hooks h = testHooks();
    h.groupsApart = true;
    h.copyThreads = 1;
    if (full)
      h.io.write = [](int fd, const void* p, size_t n) -> ssize_t {
        if (fdPath(fd).find("/emulator_config/small/") != std::string::npos) { errno = ENOSPC; return -1; }
        return ::write(fd, p, n);
      };
    else
      h.io.syncfs = [cardDev](int fd) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_dev == cardDev) { errno = EIO; return -1; }
        return 0;
      };
    std::vector<int> relocated;
    h.relocate = [&](int g) { relocated.push_back(g); return true; };
    const std::string to = other + (full ? "/one" : "/two");
    Pair back{big, to};
    back.relocate = true;
    back.group = 2;
    const Result r = run({emuPair(small, "small", 1), back}, h);
    EXPECT_TRUE(r.committed) << full;
    EXPECT_EQ(std::vector<int>{2}, relocated) << full;
    ASSERT_EQ(1u, r.problems.size()) << full;
    EXPECT_EQ(1, r.problems[0].group) << full;
    EXPECT_EQ(full ? kGroupCardFull : kGroupCopyFailed, r.problems[0].why) << full;
    EXPECT_TRUE(exists(to + "/state.sav")) << full;
    EXPECT_EQ(2, countFiles(small)) << full;
    EXPECT_EQ(0, countFiles(root + "/card")) << full;
    unlink((to + "/state.sav").c_str());
    rmdir(to.c_str());
  }
  rmdir(other.c_str());
}

// ---- its files ----

// A name with no room for ".nanocopy" after it (255 bytes are the most a name can have).
TEST_F(FileJob, AVeryLongNameMoves) {
  const std::string name = std::string(246, 'n') + ".sav";
  put(src + "/" + name, "long");
  const Result r = run({movePair()}, testHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_EQ("long", get(card + "/" + name));
  EXPECT_EQ(4, countFiles(card));   // and no temporary file
  EXPECT_FALSE(exists(src));
}

TEST_F(FileJob, ExplorerNeverCopiesThroughALinkOrOntoAFile) {
  ASSERT_EQ(0, symlink(outside.c_str(), (root + "/lnk").c_str()));
  EXPECT_FALSE(treeCopy(src, root + "/lnk"));
  EXPECT_EQ(2, countFiles(outside));
  mkdirs(root + "/internal/empty");
  put(root + "/file", "x");
  EXPECT_FALSE(treeMove(root + "/internal/empty", root + "/file"));
  const CopyIo io = otherDrive();
  EXPECT_FALSE(treeMove(root + "/internal/empty", root + "/file", &io));
  EXPECT_TRUE(isDir(root + "/internal/empty"));
}

TEST_F(FileJob, ExplorerCopyIsNotDoneUntilItsDriveHasIt) {
  CopyIo io;
  io.syncfs = [](int) { errno = EIO; return -1; };
  EXPECT_FALSE(treeCopy(src, root + "/copied", &io));
  EXPECT_EQ(3, countFiles(src));
}

TEST_F(FileJob, ExplorerMoveKeepsAFileWhoseCopyIsGone) {
  CopyIo io = otherDrive();
  io.syncfs = [&](int) { return unlink((root + "/moved/a.sav").c_str()); };
  EXPECT_FALSE(treeMove(src, root + "/moved", &io));
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_FALSE(exists(src + "/sub"));
}

TEST_F(FileJob, ExplorerCopyOfASetuidProgramIsNotOne) {
  ASSERT_EQ(0, chmod((src + "/a.sav").c_str(), 04755));
  ASSERT_TRUE(treeCopy(src, root + "/copied"));
  struct stat st;
  ASSERT_EQ(0, lstat((root + "/copied/a.sav").c_str(), &st));
  EXPECT_EQ(0755, (int)(st.st_mode & 07777));
}

TEST(VolumeRoot, WhereACardOrAShareMountsIsNeverMade) {
  for (const char* p : {"/storage", "/storage/1234-ABCD", "/mnt/media_rw/1234-ABCD", "/mnt/shares", "/mnt/shares/nas"})
    EXPECT_TRUE(android::nanoscraper::isVolumeRoot(p)) << p;
  for (const char* p : {"/storage/1234-ABCD/ES-DE", "/mnt/shares/nas/ES-DE", "/mnt/shared", "/data/media/0", "/mnt"})
    EXPECT_FALSE(android::nanoscraper::isVolumeRoot(p)) << p;
}

// ---- a power cut during a move: the marker on the card (Mark) ----

namespace {

class CutMove : public EmuMove {
protected:
  Hooks markHooks(const std::string& id = "aaaa") const {
    Hooks h = testHooks();
    h.mark = {root + "/card", ".move", id};
    return h;
  }
  std::string marker(const std::string& id = "aaaa") const { return root + "/card/.move-" + id; }
  static int64_t timeOf(const std::string& p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0 ? (int64_t)st.st_mtime : -1;
  }
  static void setTime(const std::string& p, int64_t t) {
    struct timespec ts[2] = {};
    ts[0].tv_sec = ts[1].tv_sec = (time_t)t;
    ASSERT_EQ(0, utimensat(AT_FDCWD, p.c_str(), ts, 0)) << p;
  }
  // The device goes off once everything is copied, before it is flushed; atGroup: or later, while that
  // group's program is being pointed at the card (failGroup's could not be, before that).
  void cutMove(const std::vector<Pair>& pairs, int atGroup = -1, bool groupsApart = false, int failGroup = -1) const {
    const pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
      Hooks h = markHooks();
      h.groupsApart = groupsApart;
      int syncs = 0;
      if (atGroup < 0) {
        h.io.syncfs = [&syncs](int) -> int {
          if (syncs++ == 0) return 0;   // the marker's own
          _exit(0);
        };
      }
      h.relocate = [atGroup, failGroup](int g) -> bool {
        if (g != atGroup) return g != failGroup;
        _exit(0);
      };
      run(pairs, h);
      _exit(1);
    }
    int status = 0;
    ASSERT_EQ(pid, waitpid(pid, &status, 0));
    ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    ASSERT_TRUE(exists(marker()));
  }
  // The move that was cut short began at t, by this device's clock: its marker and these copies say so.
  void setBegan(int64_t t, const std::vector<std::string>& copies) const {
    std::string text = get(marker());
    const std::string was = std::to_string(timeOf(marker())), now = std::to_string(t);
    ASSERT_NE(std::string::npos, text.find("time " + was + "\n"));
    for (size_t p = 0; (p = text.find(was, p)) != std::string::npos; p += now.size()) text.replace(p, was.size(), now);
    put(marker(), text);
    setTime(marker(), t);
    for (const auto& c : copies) setTime(c, t);
  }
  // What the card kept of a copy that was not flushed: other contents under the copy's own time.
  static void tear(const std::string& p, const std::string& what = "\x01\x02") {
    const int64_t t = timeOf(p);
    ASSERT_GE(t, 0) << p;
    put(p, what);
    setTime(p, t);
  }
};

}  // namespace

TEST_F(CutMove, TheMarkerIsThereFromTheFirstCopyToTheLastFlush) {
  Hooks h = markHooks();
  std::atomic<int> without{0}, writes{0};
  h.io.write = [&](int fd, const void* b, size_t n) -> ssize_t {
    writes++;
    if (!exists(marker())) without++;
    return write(fd, b, n);
  };
  bool atRelocate = false, atSync = false;
  h.relocate = [&](int) { atRelocate = exists(marker()); return true; };
  h.syncAll = [&] { atSync = exists(marker()) && exists(src + "/a.sav"); };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.earlierCut);
  EXPECT_GE(writes, 3);
  EXPECT_EQ(0, without);
  EXPECT_TRUE(atRelocate);
  EXPECT_TRUE(atSync);
  EXPECT_FALSE(exists(marker()));
  EXPECT_FALSE(exists(src));
  EXPECT_EQ(3, countFiles(root + "/card"));
}

TEST_F(CutMove, ATornCopyIsReplacedByItsOriginal) {
  cutMove({movePair()});
  tear(card + "/a.sav");
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.earlierCut);
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(src));
  EXPECT_FALSE(exists(marker()));
}

// The card was used since, here or in another device: what was saved there has its own time.
TEST_F(CutMove, ASaveMadeOnTheCardSinceIsKept) {
  cutMove({movePair()});
  put(card + "/a.sav", "played on");
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.earlierCut);   // so first setup keeps the backup
  EXPECT_EQ("played on", get(card + "/a.sav"));
  EXPECT_EQ(1u, r.conflicts.size());
  EXPECT_EQ("AAAA", get(backup + "/a.sav"));
  EXPECT_FALSE(exists(marker()));
}

// Another device's marker decides nothing about this device's files, and stays for that device.
TEST_F(CutMove, AMarkerOfAnotherDeviceMakesNoOriginalWin) {
  cutMove({movePair()});
  tear(card + "/a.sav");
  const Result r = run({movePair()}, markHooks("bbbb"));
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.earlierCut);
  EXPECT_EQ("\x01\x02", get(card + "/a.sav"));
  EXPECT_EQ("AAAA", get(backup + "/a.sav"));
  EXPECT_TRUE(exists(marker()));
  EXPECT_FALSE(exists(marker("bbbb")));
}

// A FAT card's times are local: another time zone moves them all alike.
TEST_F(CutMove, ACardReadInAnotherTimeZoneIsStillKnown) {
  cutMove({movePair()});
  tear(card + "/a.sav");
  for (const std::string& p : {marker(), card + "/a.sav", card + "/sub/b.sav", card + "/sub/deeper/c.cfg"}) setTime(p, timeOf(p) + 5400);
  const Result r = run({movePair()}, markHooks());
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
}

TEST_F(CutMove, AMarkerWithAnUnknownTimeMakesNoOriginalWin) {
  cutMove({movePair()});
  tear(card + "/a.sav");
  setTime(marker(), timeOf(marker()) + 7);
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.earlierCut);
  EXPECT_EQ(1u, r.conflicts.size());
  EXPECT_EQ("AAAA", get(backup + "/a.sav"));
}

TEST_F(CutMove, ACancelledMoveLeavesNoMarkerOfItsOwn) {
  putMany(src, 600);
  const auto before = listFiles(src);
  Hooks h = markHooks();
  CancelGate gate{50, 100, 4};
  gate.install(h);
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_TRUE(listFiles(src) == before);
  EXPECT_EQ(0, countFiles(root + "/card"));
}

// Cancelled after a cut: what the cut left is still known the next time.
TEST_F(CutMove, ACancelKeepsTheEarlierMarker) {
  cutMove({movePair()});
  tear(card + "/sub/b.sav");
  Hooks h = markHooks();
  bool flushed = false;
  h.io.syncfs = [&](int) { flushed = flushed || get(card + "/sub/b.sav").size() == 10000; return 0; };
  h.cancelled = [&]() { return flushed; };   // asked for once all is copied
  EXPECT_FALSE(run({movePair()}, h).committed);
  EXPECT_TRUE(exists(marker()));
  EXPECT_EQ(3, countFiles(src));
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ(std::string(10000, 'b'), get(card + "/sub/b.sav"));
  EXPECT_FALSE(exists(marker()));
}

// A card that takes no more: the copies may come back when it is read again, so the marker stays.
TEST_F(CutMove, ACardThatFailsKeepsTheMarker) {
  Hooks h = markHooks();
  int syncs = 0;
  h.io.syncfs = [&](int) {   // the marker still goes on, nothing after it
    if (syncs++ == 0) return 0;
    errno = EIO;
    return -1;
  };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(3, countFiles(src));
  EXPECT_TRUE(exists(marker()));
}

TEST_F(CutMove, WithoutAMarkerNothingIsCopied) {
  Hooks h = markHooks();
  h.io.syncfs = [](int) { errno = EIO; return -1; };
  int writes = 0;
  h.io.write = [&](int fd, const void* b, size_t n) -> ssize_t { writes++; return write(fd, b, n); };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(1, r.counters.fail);
  EXPECT_EQ(0, writes);
  EXPECT_EQ(3, countFiles(src));
  EXPECT_FALSE(exists(root + "/card/emulator_config"));
}

// Two emulators were being moved; only one is this time. The other's copies are still known.
TEST_F(CutMove, TheMarkerKeepsWhatALaterMoveLeavesOut) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  const std::string one = root + "/card/emulator_config/one", two = root + "/card/emulator_config/two";
  cutMove(both);
  tear(one + "/a.sav");
  tear(two + "/a.sav");
  Hooks h = markHooks();
  h.groupsApart = true;
  EXPECT_TRUE(run({both[0]}, h).committed);
  EXPECT_EQ("AAAA", get(one + "/a.sav"));
  EXPECT_TRUE(exists(marker()));
  // The first one's files are the card's own now: a new original with their name does not win.
  put(src + "/a.sav", "fresh default");
  Hooks h2 = markHooks();
  h2.groupsApart = true;
  const Result r = run(both, h2);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ("AAAA", get(one + "/a.sav"));
  EXPECT_EQ("AAAA", get(two + "/a.sav"));
  ASSERT_EQ(1u, r.conflicts.size());
  EXPECT_EQ("fresh default", get(r.conflicts[0].backup));
  EXPECT_FALSE(exists(marker()));
}

// The power goes while a program is pointed at its folder, whose copies are flushed. It uses the card then,
// and no later move has a file of its for the marker: a new file (the program was installed again) must
// not take the place of a save nobody has written since.
TEST_F(CutMove, OnceAProgramIsPointedAtTheCardNoNewFileWinsThere) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  const std::string one = root + "/card/emulator_config/one", two = root + "/card/emulator_config/two";
  cutMove(both, 2, true);
  Hooks h = markHooks();
  h.groupsApart = true;
  put(root + "/internal/other/x", "x");
  EXPECT_TRUE(run({emuPair(root + "/internal/other", "three", 3)}, h).committed);   // "one" has no pair: it uses the card
  put(src + "/a.sav", "blank");
  const Result r = run({both[0]}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ("AAAA", get(one + "/a.sav"));
  ASSERT_EQ(1u, r.conflicts.size());
  EXPECT_EQ("blank", get(r.conflicts[0].backup));
  EXPECT_EQ("AAAA", get(two + "/a.sav"));
}

// The same power cut, tried again at once: what clashes is kept, as the marker is still there.
TEST_F(CutMove, AClashAfterACutWhilePointingIsKnownAsOne) {
  cutMove({movePair()}, 7);
  ASSERT_TRUE(exists(marker()));
  put(src + "/a.sav", "played on");
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_TRUE(r.earlierCut);
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_EQ("played on", get(backup + "/a.sav"));
  EXPECT_FALSE(exists(marker()));
}

// The program not reached yet still uses its own folder: its newer save wins, and the copy is kept too.
TEST_F(CutMove, AProgramNotPointedYetKeepsItsNewerSave) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  const std::string two = root + "/card/emulator_config/two";
  cutMove(both, 1, true);
  put(small + "/a.sav", "played on");
  Hooks h = markHooks();
  h.groupsApart = true;
  const Result r = run({both[1]}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ("played on", get(two + "/a.sav"));
  EXPECT_EQ("AAAA", get(both[1].backup + "/a.sav"));
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ(1u, r.keptCut);   // said, as nothing asks about it
}

// An original as it was when the move was cut short: its torn copy is worth no backup.
TEST_F(CutMove, ATornCopyOfAnUnchangedOriginalIsNotKept) {
  for (const char* f : {"/a.sav", "/sub/b.cfg"}) setTime(small + f, 1600000000);
  const Pair p = emuPair(small, "two", 2);
  cutMove({p}, -1, true);
  tear(p.dst + "/a.sav");
  // It began just now, so that nothing was written to the originals since (in a test they are a moment old).
  setBegan((int64_t)time(nullptr), {p.dst + "/a.sav", p.dst + "/sub/b.cfg"});
  Hooks h = markHooks();
  h.groupsApart = true;
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0u, r.keptCut);
  EXPECT_EQ("AAAA", get(p.dst + "/a.sav"));
  EXPECT_FALSE(exists(p.backup));
}

// A save put back after the cut keeps its old date (the file is new all the same): the card may have the only
// copy of a later one.
TEST_F(CutMove, AnOldSavePutBackAfterTheCutKeepsTheCardsCopy) {
  const Pair p = emuPair(small, "two", 2);
  cutMove({p}, -1, true);
  put(small + "/a.sav", "an older save");
  setTime(small + "/a.sav", 1600000000);
  Hooks h = markHooks();
  h.groupsApart = true;
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(1u, r.keptCut);
  EXPECT_EQ("an older save", get(p.dst + "/a.sav"));
  EXPECT_EQ("AAAA", get(p.backup + "/a.sav"));
}

// A clock that was not set when the move began (its copies are from 2020), or that is behind that now, tells
// nothing about which file is newer: the card's copy is kept.
TEST_F(CutMove, WithAClockThatIsWrongTheCardsCopyIsKept) {
  const Pair p = emuPair(small, "two", 2);
  for (const int64_t began : {(int64_t)1577836800, (int64_t)time(nullptr) + 86400}) {
    put(small + "/a.sav", "AAAA");
    cutMove({p}, -1, true);
    tear(p.dst + "/a.sav", "played on");
    setBegan(began, {p.dst + "/a.sav"});
    Hooks h = markHooks();
    h.groupsApart = true;
    const Result r = run({p}, h);
    EXPECT_TRUE(r.committed) << began;
    EXPECT_EQ(1u, r.keptCut) << began;
    EXPECT_EQ("AAAA", get(p.dst + "/a.sav")) << began;
    EXPECT_EQ("played on", get(p.backup + "/a.sav")) << began;
    for (const char* dir : {"/card/emulator_config", "/internal/Nano Backup"}) EXPECT_TRUE(treeRemove(root + dir)) << began;
  }
}

// A program could not be pointed at the card, and the power goes before its copies are taken back (or the card
// takes no more). It still uses its own folder: a save made since wins at the next try.
TEST_F(CutMove, AProgramThatCouldNotBePointedKeepsItsNewerSave) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  const std::string one = root + "/card/emulator_config/one";
  cutMove(both, 2, true, 1);
  ASSERT_EQ("AAAA", get(one + "/a.sav"));
  put(src + "/a.sav", "played on");
  Hooks h = markHooks();
  h.groupsApart = true;
  const Result r = run(both, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ(1u, r.keptCut);
  EXPECT_EQ("played on", get(one + "/a.sav"));
  EXPECT_EQ("AAAA", get(both[0].backup + "/a.sav"));
  EXPECT_FALSE(exists(marker()));
}

// The same when the power goes while the program itself is pointed there: its settings may not say so yet.
TEST_F(CutMove, ACutWhilePointingLeavesTheNewerSaveInUse) {
  const Pair p = emuPair(small, "two", 2);
  cutMove({p}, 2, true);
  put(small + "/a.sav", "played on");
  Hooks h = markHooks();
  h.groupsApart = true;
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(1u, r.keptCut);
  EXPECT_EQ("played on", get(p.dst + "/a.sav"));
  EXPECT_EQ("AAAA", get(p.backup + "/a.sav"));
}

// Left as it was with the card still working: its copies go, and the marker with them.
TEST_F(CutMove, AProgramThatCouldNotBePointedLeavesNoMarker) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  Hooks h = markHooks();
  h.groupsApart = true;
  h.relocate = [](int g) { return g != 1; };
  const Result r = run(both, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(exists(root + "/card/emulator_config/one/a.sav"));
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_FALSE(exists(marker()));
}

// A program's settings are on their drive before the marker stops naming its folder.
TEST_F(CutMove, AProgramsSettingsAreFlushedBeforeTheNextOneIsPointed) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  Hooks h = markHooks();
  h.groupsApart = true;
  std::string steps;
  h.syncAll = [&] { steps += "f"; };
  h.relocate = [&](int g) {
    steps += std::to_string(g);
    const std::string text = get(marker());
    EXPECT_EQ(g == 1, text.find("emulator_config/one\n") != std::string::npos) << text;
    EXPECT_NE(std::string::npos, text.find("emulator_config/two\n")) << text;
    return true;
  };
  EXPECT_TRUE(run(both, h).committed);
  EXPECT_EQ("1f2ff", steps);   // and once at the end, as every move
}

// A card so full that the marker does not fit: files that are all there already need none.
TEST_F(CutMove, AFullCardThatHasEveryFileIsStillUsed) {
  const Pair p = emuPair(small, "two", 2);
  put(p.dst + "/a.sav", "card's");
  put(p.dst + "/sub/b.cfg", "card's");
  Hooks h = markHooks();
  h.groupsApart = true;
  int syncs = 0, relocated = 0;
  h.io.syncfs = [&](int) {   // the marker's own is the first
    if (syncs++ > 0) return 0;
    errno = ENOSPC;
    return -1;
  };
  h.relocate = [&](int) { relocated++; return true; };
  const Result r = run({p}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(1, relocated);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_EQ("card's", get(p.dst + "/a.sav"));
  EXPECT_EQ("AAAA", get(p.backup + "/a.sav"));
  EXPECT_FALSE(exists(marker()));
}

// The same with one file the card does not have: that needs the marker, and nothing is copied.
TEST_F(CutMove, AFullCardWithoutTheMarkerGetsNoCopy) {
  const Pair p = emuPair(small, "two", 2);
  put(p.dst + "/a.sav", "card's");
  Hooks h = markHooks();
  h.groupsApart = true;
  h.io.syncfs = [](int) { errno = ENOSPC; return -1; };
  int relocated = 0;
  h.relocate = [&](int) { relocated++; return true; };
  EXPECT_FALSE(run({p}, h).committed);
  EXPECT_EQ(0, relocated);
  EXPECT_FALSE(exists(p.dst + "/sub"));
  EXPECT_EQ(2, countFiles(small));
}

// An earlier marker that cannot be changed: the program it names is not pointed at the card, another one is.
TEST_F(CutMove, AFullCardWithAnEarlierMarkerStopsOnlyWhatItNames) {
  const std::vector<Pair> both = {emuPair(src, "one", 1), emuPair(small, "two", 2)};
  cutMove({both[0]}, -1, true);
  for (const char* f : {"/a.sav", "/sub/b.sav", "/sub/deeper/c.cfg"}) put(both[0].dst + f, "written since");
  for (const char* f : {"/a.sav", "/sub/b.cfg"}) put(both[1].dst + f, "card's");
  Hooks h = markHooks();
  h.groupsApart = true;
  int syncs = 0;
  h.io.syncfs = [&](int) {
    if (syncs++ > 0) return 0;
    errno = ENOSPC;
    return -1;
  };
  std::vector<int> relocated;
  h.relocate = [&](int g) { relocated.push_back(g); return true; };
  const Result r = run(both, h);
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(std::vector<int>{2}, relocated);
  EXPECT_EQ(std::vector<int>{1}, r.failedGroups);
  EXPECT_EQ("AAAA", get(src + "/a.sav"));
  EXPECT_TRUE(exists(marker()));
}

// What is on the card is half of this device's move until a later one is through.
TEST_F(CutMove, ACutMoveIsKnownUntilALaterOneIsThrough) {
  EXPECT_FALSE(cutShort(markHooks().mark));
  cutMove({movePair()});
  EXPECT_TRUE(cutShort(markHooks().mark));
  EXPECT_FALSE(cutShort(markHooks("bbbb").mark));   // another device's
  Hooks h = markHooks();
  h.io.write = [](int, const void*, size_t) -> ssize_t { errno = EIO; return -1; };   // the next one fails
  tear(card + "/a.sav");
  EXPECT_FALSE(run({movePair()}, h).committed);
  EXPECT_TRUE(cutShort(markHooks().mark));
  EXPECT_TRUE(run({movePair()}, markHooks()).committed);
  EXPECT_FALSE(cutShort(markHooks().mark));
}

// A card that takes no change of the marker: no program is pointed at it, and every original stays.
TEST_F(CutMove, AMarkerThatCannotBeChangedPointsNoProgramAtTheCard) {
  for (const bool apart : {false, true}) {
    Hooks h = markHooks();
    h.groupsApart = apart;
    int syncs = 0;
    h.io.syncfs = [&](int) {   // the marker and the copies go on, nothing after them
      if (syncs++ < 2) return 0;
      errno = EROFS;
      return -1;
    };
    int relocated = 0;
    h.relocate = [&](int) { relocated++; return true; };
    const Result r = run({movePair()}, h);
    EXPECT_FALSE(r.committed) << apart;
    EXPECT_EQ(0, relocated) << apart;
    EXPECT_EQ(3, countFiles(src)) << apart;
    EXPECT_FALSE(exists(card + "/a.sav")) << apart;
  }
}

// Two names that look alike to the job (not ASCII, of one length) are still two files.
TEST_F(CutMove, ATornCopyAmongNamesOfOneLengthIsReplaced) {
  const std::string zelda = "/\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80.srm", mario = "/\xE3\x83\x9E\xE3\x83\xAA\xE3\x82\xAA.srm";
  put(src + zelda, "zelda");
  put(src + mario, "mario");
  cutMove({movePair()});
  tear(card + zelda);
  tear(card + mario, "");
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0u, r.conflicts.size());
  EXPECT_EQ("zelda", get(card + zelda));
  EXPECT_EQ("mario", get(card + mario));
  EXPECT_FALSE(exists(src));
}

// Two files of the move for one place: after a cut the first one's copy is not the second one's to replace.
TEST_F(CutMove, TwoFilesForOnePlaceKeepTheFirst) {
  put(small + "/a.sav", "BBBB");
  Pair second{small, card};
  second.move = true;
  second.backup = root + "/internal/Nano Backup/small";
  second.group = 7;
  cutMove({movePair(), second});
  const Result r = run({movePair(), second}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_EQ("AAAA", get(card + "/a.sav"));
  EXPECT_EQ("BBBB", get(second.backup + "/a.sav"));
}

// What a move's planning may take for the card's own files (cutCopies): neither a copy of the move that was
// cut short, but the ones written since, and those flushed one by one over the card's.
TEST_F(CutMove, ThePlanningKnowsTheCopiesOfACutMove) {
  const std::string stage = root + "/internal/stage";
  put(card + "/merged.xml", "card's");
  put(stage + "/merged.xml", "card's and mine");
  Pair over{stage, card};
  over.move = over.overwrite = over.flush = true;
  over.group = 7;
  cutMove({movePair(), over});
  put(card + "/sub/b.sav", "written since");
  const auto cut = cutCopies(markHooks().mark);
  EXPECT_TRUE(cut(card + "/a.sav"));
  EXPECT_FALSE(cut(card + "/sub/b.sav"));
  EXPECT_FALSE(cut(card + "/merged.xml"));
  EXPECT_FALSE(cut(card + "/none"));
  EXPECT_FALSE(cut(src + "/a.sav"));
  EXPECT_FALSE(cutCopies(markHooks("bbbb").mark)(card + "/a.sav"));
  EXPECT_FALSE(cutCopies(Mark())(card + "/a.sav"));
}

TEST_F(CutMove, TheCopiesTimeIsNoOtherFilesTime) {
  const int64_t now = (int64_t)time(nullptr);
  std::set<int64_t> there;
  for (int i = 0; i < 40; i++) {   // the card's own files, one each second around the time it would take
    const std::string name = "/own" + std::to_string(i);
    put(src + name, "internal");
    put(card + name, "card's");
    setTime(card + name, now - 80 + i);
    there.insert(now - 80 + i);
  }
  const Result r = run({movePair()}, markHooks());
  EXPECT_TRUE(r.committed);
  EXPECT_EQ(0u, there.count(timeOf(card + "/a.sav")));
  EXPECT_EQ(timeOf(card + "/a.sav"), timeOf(card + "/sub/b.sav"));
  EXPECT_LT(timeOf(card + "/a.sav"), now);
}

// ---- a cancel does not wait for a big file ----

TEST_F(FileJob, ACancelStopsABigFilePartWay) {
  put(src + "/big.iso", std::string(16 << 20, 'i'));
  Hooks h = testHooks();
  h.copyThreads = 1;
  std::atomic<bool> bigStarted{false};
  std::atomic<int> bigWrites{0};
  h.cancelled = [&]() { return bigStarted.load(); };
  h.io.write = [&](int fd, const void* b, size_t n) -> ssize_t {
    if (endsWith(fdPath(fd), "/big.iso.nanocopy")) {   // 64 of them, 20 ms each: over a second in all
      bigStarted = true;
      bigWrites++;
      usleep(20000);
    }
    return write(fd, b, n);
  };
  const Result r = run({movePair()}, h);
  EXPECT_FALSE(r.committed);
  EXPECT_EQ(0, r.counters.fail);   // given up, not failed
  EXPECT_TRUE(r.counters.error.empty()) << r.counters.error;
  EXPECT_LT(bigWrites, 64);
  EXPECT_EQ(4, countFiles(src));
  EXPECT_EQ(0, countFiles(root + "/card"));
}

// ---- settings files that change with the move ----

TEST_F(FileJob, ASettingsFileRewrittenForTheCardIsNotAMissingCopy) {
  Hooks h = testHooks();
  h.relocate = [&](int) { put(card + "/sub/deeper/c.cfg", "c=/storage/card/emulator_config/emu\n"); return true; };
  h.rewrites = [&](int, const std::string& dst) { return dst == card + "/sub/deeper/c.cfg"; };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.committed);
  EXPECT_FALSE(r.incomplete);
  EXPECT_EQ(0, r.counters.fail);
  EXPECT_FALSE(exists(src));
}

TEST_F(FileJob, ASettingsFileThatIsEmptyOnTheCardKeepsItsOriginal) {
  Hooks h = testHooks();
  h.relocate = [&](int) { return truncate((card + "/sub/deeper/c.cfg").c_str(), 0) == 0; };
  h.rewrites = [&](int, const std::string& dst) { return dst == card + "/sub/deeper/c.cfg"; };
  const Result r = run({movePair()}, h);
  EXPECT_TRUE(r.incomplete);
  EXPECT_EQ("c=1\n", get(src + "/sub/deeper/c.cfg"));
}

TEST_F(FileJob, ExplorerMoveKeepsAFileWrittenAgainMeanwhile) {
  CopyIo io = otherDrive();
  io.syncfs = [&](int) {   // a save of the same size, some seconds after its copy
    put(src + "/a.sav", "BBBB");
    struct timespec ts[2] = {};
    ts[0].tv_sec = ts[1].tv_sec = time(nullptr) + 10;
    return utimensat(AT_FDCWD, (src + "/a.sav").c_str(), ts, 0);
  };
  EXPECT_FALSE(treeMove(src, root + "/moved", &io));
  EXPECT_EQ("BBBB", get(src + "/a.sav"));
  EXPECT_FALSE(exists(src + "/sub"));
}
