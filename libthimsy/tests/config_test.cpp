// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "thimsy/config.h"

#include <errno.h>
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/stat.h>

#include <atomic>
#include <map>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/watch.h"

using thimsy::ConfigStore;
using thimsy_test::ScratchDir;

namespace {

class StoreTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ASSERT_FALSE(dir.path().empty());
        roots.persistFile = dir / "config/thimsy/persist.props";
        roots.runDir = dir / "run/props";
        store = open();
        ASSERT_TRUE(store != nullptr);
    }
    void TearDown() override {
        thimsy::setAtomicWriteTestHook(nullptr);
        store.reset();
    }
    std::unique_ptr<ConfigStore> open() {
        std::string err;
        auto s = ConfigStore::open(roots, &err);
        EXPECT_TRUE(s != nullptr) << err;
        return s;
    }

    ScratchDir dir;
    ConfigStore::Roots roots;
    std::unique_ptr<ConfigStore> store;
};

void killSelf(const char*) { raise(SIGKILL); }

// Lets the watcher see a set's new file before the set goes on, as it does on a device while the set
// waits for the folder's fsync: the value is put in place, and the hook waits until the cache has it.
struct WatcherFirst {
    ConfigStore* store;
    thimsy::FakeWatcher* watcher;
    std::string dir, key, value;
    bool cached;
};
WatcherFirst* gWatcherFirst = nullptr;

void watcherSeesItFirst(const char*) {
    thimsy::setAtomicWriteTestHook(nullptr);  // spit() writes the same way
    WatcherFirst& f = *gWatcherFirst;
    thimsy_test::spit(f.dir + "/" + f.key, f.value);
    f.watcher->push({f.dir, f.key, thimsy::Watcher::kWritten});
    for (int i = 0; i < 5000 && !f.cached; ++i) {
        f.cached = f.store->get(f.key) == f.value;
        if (!f.cached) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}  // namespace

TEST_F(StoreTest, GetAndSet) {
    EXPECT_EQ(store->get("sys.thimsy.a"), "");
    EXPECT_EQ(store->get("sys.thimsy.a", "dflt"), "dflt");
    EXPECT_TRUE(store->set("sys.thimsy.a", "1"));
    EXPECT_EQ(store->get("sys.thimsy.a", "dflt"), "1");
    EXPECT_TRUE(store->has("sys.thimsy.a"));
    EXPECT_EQ(thimsy_test::slurp(roots.runDir + "/sys.thimsy.a"), "1");
    EXPECT_TRUE(store->set("debug.x", "with spaces\nand a newline"));
    EXPECT_EQ(store->get("debug.x"), "with spaces\nand a newline");
}

TEST_F(StoreTest, EmptyValueIsUnset) {
    ASSERT_TRUE(store->set("sys.k", "v"));
    ASSERT_TRUE(store->set("persist.k", "v"));
    EXPECT_TRUE(store->set("sys.k", ""));
    EXPECT_TRUE(store->set("persist.k", ""));
    EXPECT_EQ(store->get("sys.k", "d"), "d");
    EXPECT_EQ(store->get("persist.k", "d"), "d");
    struct stat st;
    EXPECT_NE(stat((roots.runDir + "/sys.k").c_str(), &st), 0);
    EXPECT_EQ(thimsy_test::slurp(roots.persistFile).find("persist.k"), std::string::npos);
    EXPECT_TRUE(store->set("sys.never.set", ""));  // removing a missing key is fine
}

TEST_F(StoreTest, AndroidValueLimit) {
    const std::string ok(91, 'x'), tooLong(92, 'x');
    EXPECT_EQ(store->trySet("sys.limit", ok), ConfigStore::SetResult::Ok);
    EXPECT_EQ(store->trySet("sys.limit", tooLong), ConfigStore::SetResult::ValueTooLong);
    EXPECT_EQ(store->get("sys.limit"), ok);
    EXPECT_EQ(store->trySet("persist.limit", tooLong), ConfigStore::SetResult::ValueTooLong);
    EXPECT_EQ(store->trySet("persist.limit", ok), ConfigStore::SetResult::Ok);
    // ro.* is exempt, as on Android.
    const std::string longRo(300, 'r');
    EXPECT_EQ(store->trySet("ro.thimsy.long", longRo), ConfigStore::SetResult::Ok);
    EXPECT_EQ(store->get("ro.thimsy.long"), longRo);
    EXPECT_EQ(store->trySet("sys.nul", std::string("a\0b", 3)), ConfigStore::SetResult::InvalidValue);
}

TEST_F(StoreTest, KeyNames) {
    for (const char* bad : {"", ".a", "a.", "a..b", "a/b", "a b", "../x", "a\nb", "persist.é"}) {
        SCOPED_TRACE(bad);
        EXPECT_FALSE(thimsy::isValidKey(bad));
        EXPECT_EQ(store->trySet(bad, "1"), ConfigStore::SetResult::InvalidKey);
        EXPECT_EQ(store->get(bad, "d"), "d");
    }
    EXPECT_FALSE(thimsy::isValidKey(std::string(256, 'k')));
    EXPECT_TRUE(thimsy::isValidKey(std::string(255, 'k')));
    for (const char* good : {"a", "sys.a-b_c:d@e", "persist.gammaos.nano.x", "vendor.X9"}) {
        SCOPED_TRACE(good);
        EXPECT_TRUE(thimsy::isValidKey(good));
    }
}

TEST_F(StoreTest, ReadOnlyKeysAreSetOnceAndRefusedAfterBoot) {
    EXPECT_FALSE(store->readOnlySealed());
    EXPECT_TRUE(store->set("ro.thimsy.a", "1"));
    EXPECT_EQ(store->trySet("ro.thimsy.a", "2"), ConfigStore::SetResult::ReadOnly);
    EXPECT_EQ(store->get("ro.thimsy.a"), "1");
    EXPECT_TRUE(store->set("ro.thimsy.b", "2"));
    EXPECT_TRUE(store->sealReadOnly());
    EXPECT_TRUE(store->readOnlySealed());
    EXPECT_EQ(store->trySet("ro.thimsy.c", "3"), ConfigStore::SetResult::ReadOnly);
    EXPECT_EQ(store->trySet("ro.thimsy.a", ""), ConfigStore::SetResult::ReadOnly);
    EXPECT_EQ(store->get("ro.thimsy.c", "none"), "none");
    // Another process (here: another store) sees the seal and the values.
    auto other = open();
    ASSERT_TRUE(other != nullptr);
    EXPECT_TRUE(other->readOnlySealed());
    EXPECT_EQ(other->trySet("ro.thimsy.d", "4"), ConfigStore::SetResult::ReadOnly);
    EXPECT_EQ(other->get("ro.thimsy.b"), "2");
    EXPECT_EQ(other->list("ro.").size(), 2u);
}

// OA-27 (nonroot_nano_plan.md 4.2): runtime keys are group-writable for Nano, secret ones only
// group-readable; ro.* keys keep 0644 in the root-owned ro/.
TEST_F(StoreTest, RuntimeKeyModes) {
    EXPECT_EQ(thimsy::runKeyMode("sys.thimsy.game.pid"), 0660u);
    EXPECT_EQ(thimsy::runKeyMode("sys.thimsy.wifi.psk"), 0640u);
    const mode_t old = umask(022);
    EXPECT_TRUE(store->set("sys.thimsy.a", "1"));
    EXPECT_TRUE(store->set("sys.thimsy.token", "x"));
    EXPECT_TRUE(store->set("ro.thimsy.m", "1"));
    umask(old);
    struct stat st;
    ASSERT_EQ(stat((roots.runDir + "/sys.thimsy.a").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0660u);
    ASSERT_EQ(stat((roots.runDir + "/sys.thimsy.token").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0640u);
    ASSERT_EQ(stat((roots.runDir + "/ro/ro.thimsy.m").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0644u);
}

TEST_F(StoreTest, PersistRoundTripAndMode) {
    const mode_t old = umask(0);  // the file must be 0600 whatever the umask
    const std::string tricky = "line1\nline2\\x=y\r";
    EXPECT_TRUE(store->set("persist.thimsy.b", "2"));
    EXPECT_TRUE(store->set("persist.thimsy.a", tricky));
    EXPECT_TRUE(store->set("persist.thimsy.c", "3"));
    umask(old);
    struct stat st;
    ASSERT_EQ(stat(roots.persistFile.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    const std::string text = thimsy_test::slurp(roots.persistFile);
    const size_t a = text.find("persist.thimsy.a=line1\\nline2\\\\x=y\\r\n");
    const size_t b = text.find("persist.thimsy.b=2\n");
    const size_t c = text.find("persist.thimsy.c=3\n");
    EXPECT_NE(a, std::string::npos) << text;
    EXPECT_LT(a, b);  // sorted
    EXPECT_LT(b, c);
    store.reset();
    auto again = open();
    ASSERT_TRUE(again != nullptr);
    EXPECT_EQ(again->get("persist.thimsy.a"), tricky);
    EXPECT_EQ(again->get("persist.thimsy.b"), "2");
    EXPECT_EQ(again->list("persist.").size(), 3u);
}

TEST_F(StoreTest, PersistFileToleratesHandEdits) {
    thimsy_test::spit(roots.persistFile,
                      "# comment\n\npersist.ok=1\nno equals sign\nsys.not.persist=2\n..bad=3\npersist.empty=\n");
    auto s = open();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.ok"), "1");
    EXPECT_EQ(s->list().size(), 1u);
}

// Nano clears its Quick Resume keys at every launch and exit, mostly when they are clear already:
// that must not cost a new file and its fsyncs each time.
TEST_F(StoreTest, ASetThatChangesNothingLeavesThePersistFileAlone) {
    // No file yet, and nothing to remove from it: none is made.
    EXPECT_EQ(store->trySet("persist.gammaos.nano.qr_core", ""), ConfigStore::SetResult::Ok);
    struct stat before, after;
    EXPECT_NE(stat(roots.persistFile.c_str(), &before), 0);

    ASSERT_TRUE(store->set("persist.gammaos.nano.qr_prepared", "0"));
    // Held open, so its inode number cannot be given to a new file.
    const int held = ::open(roots.persistFile.c_str(), O_RDONLY | O_CLOEXEC);
    ASSERT_GE(held, 0);
    ASSERT_EQ(fstat(held, &before), 0);
    EXPECT_EQ(store->trySet("persist.gammaos.nano.qr_prepared", "0"), ConfigStore::SetResult::Ok);
    EXPECT_EQ(store->trySet("persist.gammaos.nano.qr_core", ""), ConfigStore::SetResult::Ok);
    ASSERT_EQ(stat(roots.persistFile.c_str(), &after), 0);
    EXPECT_EQ(after.st_ino, before.st_ino);
    EXPECT_EQ(store->get("persist.gammaos.nano.qr_prepared"), "0");

    // A change is still written, and so is a removal.
    EXPECT_EQ(store->trySet("persist.gammaos.nano.qr_prepared", "1"), ConfigStore::SetResult::Ok);
    ASSERT_EQ(stat(roots.persistFile.c_str(), &after), 0);
    EXPECT_NE(after.st_ino, before.st_ino);
    ::close(held);
    EXPECT_EQ(store->trySet("persist.gammaos.nano.qr_prepared", ""), ConfigStore::SetResult::Ok);
    auto fresh = open();
    ASSERT_TRUE(fresh != nullptr);
    EXPECT_FALSE(fresh->has("persist.gammaos.nano.qr_prepared"));
}

// Nano's home, which watches the store, sets a key to the value its overlay stored a moment ago,
// before the watcher told of it: there is nothing to write, but get() must not go on giving the old one.
TEST_F(StoreTest, ASetOfAValueAnotherProcessJustStoredIsSeenAtOnce) {
    ASSERT_TRUE(store->set("persist.gammaos.nano.quick_resume", "0"));
    int calls = 0;
    store->addObserver("persist.gammaos.nano.quick_resume", [&](std::string_view, std::string_view v) {
        EXPECT_EQ(v, "1");
        ++calls;
    });
    ASSERT_TRUE(store->startWatching(std::make_unique<thimsy::FakeWatcher>()));
    auto overlay = open();
    ASSERT_TRUE(overlay != nullptr);
    ASSERT_TRUE(overlay->set("persist.gammaos.nano.quick_resume", "1"));
    ASSERT_EQ(store->get("persist.gammaos.nano.quick_resume"), "0");  // no event has come
    EXPECT_EQ(store->trySet("persist.gammaos.nano.quick_resume", "1"), ConfigStore::SetResult::Ok);
    EXPECT_EQ(store->get("persist.gammaos.nano.quick_resume"), "1");
    EXPECT_EQ(calls, 1);
    store->stopWatching();
}

TEST_F(StoreTest, WriterKilledBeforeRenameLeavesTheOldFile) {
    ASSERT_TRUE(store->set("persist.crash", "old"));
    ASSERT_TRUE(store->set("sys.crash", "old"));
    for (const char* key : {"persist.crash", "sys.crash"}) {
        SCOPED_TRACE(key);
        const int status = thimsy_test::runInChild([&] {
            thimsy::setAtomicWriteTestHook(killSelf);
            auto s = ConfigStore::open(roots);
            if (!s) return 3;
            s->set(key, "new");
            return 4;  // not reached: the hook kills the child
        });
        ASSERT_TRUE(WIFSIGNALED(status));
        EXPECT_EQ(WTERMSIG(status), SIGKILL);
        auto fresh = open();
        ASSERT_TRUE(fresh != nullptr);
        EXPECT_EQ(fresh->get(key), "old");
    }
    // The killed persist writer left its temp file; the next writer clears it under the lock.
    const std::string configDir = dir / "config/thimsy";
    auto stray = [&] {
        int n = 0;
        for (const auto& name : thimsy_test::listDir(configDir)) n += name.rfind(".persist.props.tmp.", 0) == 0;
        return n;
    };
    EXPECT_EQ(stray(), 1);
    EXPECT_TRUE(store->set("persist.crash", "newer"));
    EXPECT_EQ(stray(), 0);
    EXPECT_EQ(store->get("persist.crash"), "newer");
}

// Review fix (round 2) for #58 (P1). The persist file and the run keys are in folders nano may
// write, and root reads them: a FIFO under the name holds nobody, and a link is not followed.
TEST_F(StoreTest, AFifoUnderThePersistFilesNameHoldsNobody) {
    ASSERT_TRUE(store->set("persist.thimsy.kept", "1"));
    store.reset();
    ASSERT_EQ(unlink(roots.persistFile.c_str()), 0);
    ASSERT_EQ(mkfifo(roots.persistFile.c_str(), 0600), 0);
    // In a child with an alarm: a blocking open of a FIFO nobody writes would never return.
    const int status = thimsy_test::runInChild([&] {
        alarm(20);
        auto s = ConfigStore::open(roots);
        if (!s) return 3;
        if (s->get("persist.thimsy.kept", "dflt") != "dflt") return 4;
        if (!s->list("persist.").empty()) return 5;
        // Not written over either: what was stored may only be out of reach.
        if (s->trySet("persist.thimsy.new", "2") != ConfigStore::SetResult::IoError) return 6;
        if (s->trySetDefaults({{"persist.thimsy.dflt", "3"}}, nullptr) != ConfigStore::SetResult::IoError) return 7;
        return 0;
    });
    EXPECT_TRUE(thimsy_test::exitedWith(status, 0)) << status;
    struct stat st;
    ASSERT_EQ(lstat(roots.persistFile.c_str(), &st), 0);
    EXPECT_TRUE(S_ISFIFO(st.st_mode));
}

TEST_F(StoreTest, ALinkUnderThePersistFilesNameIsNotFollowed) {
    const std::string elsewhere = dir / "elsewhere.props";
    thimsy_test::spit(elsewhere, "persist.thimsy.theirs=9\n");
    store.reset();
    unlink(roots.persistFile.c_str());
    ASSERT_EQ(symlink(elsewhere.c_str(), roots.persistFile.c_str()), 0);
    auto s = open();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.thimsy.theirs", "dflt"), "dflt");
    EXPECT_EQ(s->trySet("persist.thimsy.new", "2"), ConfigStore::SetResult::IoError);
    EXPECT_EQ(thimsy_test::slurp(elsewhere), "persist.thimsy.theirs=9\n");
}

// What CU-REVIEW-26 left (round 2, P1): root read the persist file whatever its size. One over
// kMaxPersistFileBytes is read like a link at the name: the defaults, and no write over it.
TEST_F(StoreTest, APersistFileOverItsLimitIsNotRead) {
    store.reset();
    std::string big = "persist.thimsy.theirs=9\n";
    big.resize(thimsy::kMaxPersistFileBytes + 1, '#');
    thimsy_test::spit(roots.persistFile, big);
    auto s = open();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.thimsy.theirs", "dflt"), "dflt");
    EXPECT_EQ(s->trySet("persist.thimsy.new", "2"), ConfigStore::SetResult::IoError);
    EXPECT_EQ(thimsy_test::slurp(roots.persistFile).size(), big.size());
    // At the limit it is read.
    s.reset();
    big.resize(thimsy::kMaxPersistFileBytes);
    thimsy_test::spit(roots.persistFile, big);
    s = open();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.thimsy.theirs", "dflt"), "9");
}

// A key's file is read up to kMaxKeyFileBytes, far over any value: the keyboard bridge's folder is
// one a game may write, and Nano reads its keys there.
TEST_F(StoreTest, ARunKeysFileOverItsLimitIsNoValue) {
    const std::string path = roots.runDir + "/sys.thimsy.big";
    thimsy_test::spit(path, std::string(thimsy::kMaxKeyFileBytes + 1, 'x'));
    EXPECT_EQ(store->get("sys.thimsy.big", "dflt"), "dflt");
    thimsy_test::spit(path, "small");
    EXPECT_EQ(store->get("sys.thimsy.big", "dflt"), "small");
}

TEST_F(StoreTest, AFifoOrALinkUnderARunKeysNameIsNoValue) {
    ASSERT_TRUE(store->set("sys.thimsy.real", "1"));
    ASSERT_EQ(mkfifo((roots.runDir + "/sys.thimsy.fifo").c_str(), 0660), 0);
    ASSERT_EQ(symlink((roots.runDir + "/sys.thimsy.real").c_str(), (roots.runDir + "/sys.thimsy.link").c_str()), 0);
    const int status = thimsy_test::runInChild([&] {
        alarm(20);
        auto s = ConfigStore::open(roots);
        if (!s) return 3;
        if (s->get("sys.thimsy.fifo", "dflt") != "dflt") return 4;
        if (s->get("sys.thimsy.link", "dflt") != "dflt") return 5;
        if (s->get("sys.thimsy.real") != "1") return 6;
        const auto all = s->list("sys.thimsy.");
        return all.size() == 1 && all.count("sys.thimsy.real") == 1 ? 0 : 7;
    });
    EXPECT_TRUE(thimsy_test::exitedWith(status, 0)) << status;
}

// Review fix (round 2) for #58 (M1). The lock is opened as it is when it is there: its owner and
// mode stay, and a link under its name is not followed, so nothing is made where it points.
TEST_F(StoreTest, ThePersistLockIsOpenedAsItIsAndNeverThroughALink) {
    const std::string lock = dir / "config/thimsy/persist.lock";
    const std::string victim = dir / "victim";
    ASSERT_EQ(symlink(victim.c_str(), lock.c_str()), 0);
    EXPECT_EQ(store->trySet("persist.thimsy.a", "1"), ConfigStore::SetResult::IoError);
    struct stat st;
    EXPECT_NE(lstat(victim.c_str(), &st), 0);   // not made through the link
    EXPECT_EQ(store->get("persist.thimsy.a", "dflt"), "dflt");
    ASSERT_EQ(unlink(lock.c_str()), 0);

    // A missing lock is made, 0600 as before; S00base makes the device's (root:nano 0660).
    EXPECT_EQ(store->trySet("persist.thimsy.a", "1"), ConfigStore::SetResult::Ok);
    ASSERT_EQ(lstat(lock.c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    const ino_t made = st.st_ino;

    // One that is there is used as it is: the same file, with the mode it had.
    ASSERT_EQ(chmod(lock.c_str(), 0660), 0);
    EXPECT_EQ(store->trySet("persist.thimsy.a", "2"), ConfigStore::SetResult::Ok);
    ASSERT_EQ(lstat(lock.c_str(), &st), 0);
    EXPECT_EQ(st.st_ino, made);
    EXPECT_EQ(st.st_mode & 0777, 0660u);
    EXPECT_EQ(store->get("persist.thimsy.a"), "2");
}

// The kernel rule behind M1, where it can be seen: as root, with fs.protected_regular at 2, in a
// sticky folder root:nano 1770 (the device's config folder), with a lock that is nano's. An
// O_CREAT open of that lock is refused there, root's too (may_create_in_sticky); the store opens
// it without O_CREAT. Skipped anywhere else: the sysctl is the machine's, and a test does not
// change it.
TEST_F(StoreTest, RootWritesThroughALockThatIsNanosInAStickyFolder) {
    std::string level;
    if (geteuid() != 0 || !thimsy::readFile("/proc/sys/fs/protected_regular", &level) || level.rfind("2", 0) != 0) {
        GTEST_SKIP();
    }
    const std::string folder = dir / "config/thimsy";
    const std::string lock = folder + "/persist.lock";
    ASSERT_EQ(chown(folder.c_str(), 0, 1000), 0);
    ASSERT_EQ(chmod(folder.c_str(), 01770), 0);
    thimsy_test::spit(lock, "");
    ASSERT_EQ(chown(lock.c_str(), 1000, 1000), 0);
    ASSERT_EQ(chmod(lock.c_str(), 0600), 0);
    errno = 0;
    EXPECT_LT(::open(lock.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600), 0);   // the kernel's rule
    EXPECT_EQ(errno, EACCES);
    EXPECT_EQ(store->trySet("persist.thimsy.a", "1"), ConfigStore::SetResult::Ok);
    EXPECT_EQ(store->get("persist.thimsy.a"), "1");
}

TEST_F(StoreTest, TwoProcessesWritingDifferentKeys) {
    constexpr int kKeys = 40;
    auto writer = [&](const char* tag) {
        return [this, tag] {
            auto s = ConfigStore::open(roots);
            if (!s) return 3;
            for (int i = 0; i < kKeys; ++i) {
                const std::string n = std::to_string(i);
                if (!s->set(std::string("persist.") + tag + "." + n, n)) return 4;
                if (!s->set(std::string("sys.") + tag + "." + n, n)) return 5;
            }
            return 0;
        };
    };
    fflush(stdout);
    fflush(stderr);
    const pid_t a = fork();
    if (a == 0) _exit(writer("a")());
    const pid_t b = fork();
    if (b == 0) _exit(writer("b")());
    int sa = -1, sb = -1;
    waitpid(a, &sa, 0);
    waitpid(b, &sb, 0);
    EXPECT_TRUE(thimsy_test::exitedWith(sa, 0)) << sa;
    EXPECT_TRUE(thimsy_test::exitedWith(sb, 0)) << sb;
    auto s = open();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->list("persist.a.").size(), static_cast<size_t>(kKeys));
    EXPECT_EQ(s->list("persist.b.").size(), static_cast<size_t>(kKeys));
    EXPECT_EQ(s->list("sys.").size(), static_cast<size_t>(2 * kKeys));
    EXPECT_EQ(s->get("persist.b.39"), "39");
}

TEST_F(StoreTest, SerialsAndWaitChange) {
    EXPECT_EQ(store->serial("sys.s"), 0u);
    ASSERT_TRUE(store->set("sys.s", "1"));
    const uint32_t s1 = store->serial("sys.s");
    EXPECT_GT(s1, 0u);
    ASSERT_TRUE(store->set("sys.s", "1"));  // same value: no change
    EXPECT_EQ(store->serial("sys.s"), s1);
    ASSERT_TRUE(store->set("sys.s", "2"));
    const uint32_t s2 = store->serial("sys.s");
    EXPECT_NE(s2, s1);
    EXPECT_FALSE(store->waitChange("sys.s", s2, 30));
    EXPECT_TRUE(store->waitChange("sys.s", s1, 0));  // already changed
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        store->set("sys.s", "3");
    });
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(store->waitChange("sys.s", s2, 5000));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(4));
    t.join();
    EXPECT_EQ(store->get("sys.s"), "3");
}

TEST_F(StoreTest, ReadThroughWithoutWatching) {
    auto other = open();
    ASSERT_TRUE(other != nullptr);
    const uint32_t before = other->serial("sys.rt");
    ASSERT_TRUE(store->set("sys.rt", "a"));
    ASSERT_TRUE(store->set("persist.rt", "b"));
    EXPECT_EQ(other->get("sys.rt"), "a");
    EXPECT_EQ(other->get("persist.rt"), "b");
    EXPECT_NE(other->serial("sys.rt"), before);
    // waitChange polls the file without the watcher.
    const uint32_t s = other->serial("sys.rt");
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        store->set("sys.rt", "c");
    });
    EXPECT_TRUE(other->waitChange("sys.rt", s, 5000));
    t.join();
    EXPECT_EQ(other->get("sys.rt"), "c");
}

TEST_F(StoreTest, ObserversRunAfterTheStoreAndNeverVeto) {
    std::vector<std::string> seen;
    std::mutex mu;
    store->addObserver("sys.obs.", [&](std::string_view k, std::string_view v) {
        // Called after the value is stored: the store already returns it.
        std::lock_guard<std::mutex> lock(mu);
        seen.push_back(std::string(k) + "=" + std::string(v) + (store->get(k) == v ? " stored" : " NOT stored"));
    });
    store->addObserver("sys.obs.a", [&](std::string_view, std::string_view) { throw std::runtime_error("veto?"); });
    int exact = 0, all = 0, star = 0;
    store->addObserver("sys.obs.a", [&](std::string_view, std::string_view) { ++exact; });
    const int allId = store->addObserver("", [&](std::string_view, std::string_view) { ++all; });
    store->addObserver("persist.obs*", [&](std::string_view, std::string_view) { ++star; });

    EXPECT_TRUE(store->set("sys.obs.a", "1"));  // the throwing observer can't refuse it
    EXPECT_EQ(store->get("sys.obs.a"), "1");
    EXPECT_TRUE(store->set("sys.obs.b", "2"));
    EXPECT_TRUE(store->set("sys.obs.b", "2"));  // unchanged: no call
    EXPECT_TRUE(store->set("sys.obs.b", ""));   // removed: called with ""
    EXPECT_TRUE(store->set("persist.obsx", "p"));
    EXPECT_TRUE(store->set("sys.other", "o"));
    store->removeObserver(allId);
    EXPECT_TRUE(store->set("sys.other", "o2"));

    std::lock_guard<std::mutex> lock(mu);
    ASSERT_EQ(seen.size(), 3u);
    EXPECT_EQ(seen[0], "sys.obs.a=1 stored");
    EXPECT_EQ(seen[1], "sys.obs.b=2 stored");
    EXPECT_EQ(seen[2], "sys.obs.b= stored");
    EXPECT_EQ(exact, 1);
    EXPECT_EQ(all, 5);
    EXPECT_EQ(star, 1);
}

TEST_F(StoreTest, WatcherSeamDeliversOtherWritersChanges) {
    auto fake = std::make_unique<thimsy::FakeWatcher>();
    thimsy::FakeWatcher* w = fake.get();
    std::mutex mu;
    std::vector<std::string> seen;
    store->addObserver("", [&](std::string_view k, std::string_view v) {
        std::lock_guard<std::mutex> lock(mu);
        seen.push_back(std::string(k) + "=" + std::string(v));
    });
    ASSERT_TRUE(store->startWatching(std::move(fake)));
    EXPECT_TRUE(store->watching());
    EXPECT_EQ(w->dirs().size(), 3u);

    // Another process's write: the file changes on disk, then the watcher reports it.
    uint32_t s = store->serial("sys.w");
    thimsy_test::spit(roots.runDir + "/sys.w", "x");
    EXPECT_EQ(store->get("sys.w"), "");  // the cache answers while watching
    w->push({roots.runDir, "sys.w", thimsy::Watcher::kWritten});
    EXPECT_TRUE(store->waitChange("sys.w", s, 5000));
    EXPECT_EQ(store->get("sys.w"), "x");

    s = store->serial("sys.w");
    unlink((roots.runDir + "/sys.w").c_str());
    w->push({roots.runDir, "sys.w", thimsy::Watcher::kRemoved});
    EXPECT_TRUE(store->waitChange("sys.w", s, 5000));
    EXPECT_EQ(store->get("sys.w", "gone"), "gone");

    s = store->serial("persist.w");
    auto other = open();
    ASSERT_TRUE(other->set("persist.w", "p"));
    w->push({roots.persistFile.substr(0, roots.persistFile.rfind('/')), "persist.props", thimsy::Watcher::kWritten});
    EXPECT_TRUE(store->waitChange("persist.w", s, 5000));
    EXPECT_EQ(store->get("persist.w"), "p");

    // Temp names and unknown dirs are ignored; an overflow rescans everything.
    w->push({roots.runDir, ".sys.w.tmp.1.2", thimsy::Watcher::kWritten});
    w->push({"/elsewhere", "sys.z", thimsy::Watcher::kWritten});
    thimsy_test::spit(roots.runDir + "/sys.z", "z");
    s = store->serial("sys.z");
    w->push({"", "", thimsy::Watcher::kOverflow});
    EXPECT_TRUE(store->waitChange("sys.z", s, 5000));
    store->stopWatching();
    EXPECT_FALSE(store->watching());

    std::lock_guard<std::mutex> lock(mu);
    const std::vector<std::string> want = {"sys.w=x", "sys.w=", "persist.w=p", "sys.z=z"};
    EXPECT_EQ(seen, want);
}

// A set is told of by the thread that made it, once, also when the watcher saw the file first.
TEST_F(StoreTest, ASetTheWatcherSawFirstIsToldOnceByItsOwnThread) {
    auto fake = std::make_unique<thimsy::FakeWatcher>();
    WatcherFirst first{store.get(), fake.get(), roots.runDir, "sys.own", "1", false};
    gWatcherFirst = &first;
    std::mutex mu;
    std::vector<std::string> seen;
    std::vector<std::thread::id> by;
    store->addObserver("", [&](std::string_view k, std::string_view v) {
        std::lock_guard<std::mutex> lock(mu);
        seen.push_back(std::string(k) + "=" + std::string(v));
        by.push_back(std::this_thread::get_id());
    });
    ASSERT_TRUE(store->startWatching(std::move(fake)));
    const uint32_t before = store->serial("sys.own");
    thimsy::setAtomicWriteTestHook(watcherSeesItFirst);
    EXPECT_TRUE(store->set("sys.own", "1"));
    EXPECT_TRUE(first.cached);
    EXPECT_EQ(store->serial("sys.own"), before + 1);
    // The next set is an ordinary one again.
    EXPECT_TRUE(store->set("sys.own", "2"));
    store->stopWatching();  // whatever the watcher's thread had to tell, it has told
    gWatcherFirst = nullptr;

    std::lock_guard<std::mutex> lock(mu);
    const std::vector<std::string> want = {"sys.own=1", "sys.own=2"};
    EXPECT_EQ(seen, want);
    for (const std::thread::id& id : by) EXPECT_TRUE(id == std::this_thread::get_id());
}

TEST_F(StoreTest, InotifySeesAnotherProcess) {
    // The child is forked before the watcher thread starts, then released through a pipe.
    int go[2];
    ASSERT_EQ(pipe(go), 0);
    fflush(stdout);
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) {
        close(go[1]);
        char c;
        if (read(go[0], &c, 1) != 1) _exit(2);
        auto s = ConfigStore::open(roots);
        if (!s) _exit(3);
        _exit(s->set("sys.thimsy.nano.first_frame", "1") && s->set("persist.gammaos.x", "y") ? 0 : 4);
    }
    close(go[0]);
    std::atomic<int> calls{0};
    store->addObserver("sys.thimsy.nano.", [&](std::string_view, std::string_view) { ++calls; });
    const uint32_t s1 = store->serial("sys.thimsy.nano.first_frame");
    const uint32_t s2 = store->serial("persist.gammaos.x");
    ASSERT_TRUE(store->startWatching());
    ASSERT_EQ(write(go[1], "g", 1), 1);
    close(go[1]);
    int status = -1;
    waitpid(pid, &status, 0);
    EXPECT_TRUE(thimsy_test::exitedWith(status, 0)) << status;
    EXPECT_TRUE(store->waitChange("sys.thimsy.nano.first_frame", s1, 5000));
    EXPECT_TRUE(store->waitChange("persist.gammaos.x", s2, 5000));
    EXPECT_EQ(store->get("sys.thimsy.nano.first_frame"), "1");
    EXPECT_EQ(store->get("persist.gammaos.x"), "y");
    // Waiters are woken before observers run, so give the observer a moment.
    for (int i = 0; i < 200 && calls.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(calls.load(), 1);
    store->stopWatching();
}

TEST_F(StoreTest, ListIsSortedAndFiltered) {
    store->set("sys.b", "2");
    store->set("sys.a", "1");
    store->set("persist.c", "3");
    store->set("ro.d", "4");
    const auto all = store->list();
    ASSERT_EQ(all.size(), 4u);
    EXPECT_EQ(all.begin()->first, "persist.c");
    EXPECT_EQ(store->list("sys.").size(), 2u);
    EXPECT_EQ(store->list("nothing.").size(), 0u);
}

// OA-35: the image's defaults are stored as a choice is, and never replace one.
TEST_F(StoreTest, DefaultsNeverReplaceAStoredValue) {
    ASSERT_TRUE(store->set("persist.thimsy.mine", "chosen"));
    std::vector<std::string> seen;
    store->addObserver("persist.", [&](std::string_view k, std::string_view v) {
        seen.push_back(std::string(k) + "=" + std::string(v));
    });
    std::vector<std::string> added;
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.mine", "default"},
                                     {"persist.thimsy.b", "2"},
                                     {"persist.thimsy.a", "1"},
                                     {"persist.thimsy.empty", ""}},
                                    &added),
              ConfigStore::SetResult::Ok);
    EXPECT_EQ(added, (std::vector<std::string>{"persist.thimsy.a", "persist.thimsy.b"}));
    EXPECT_EQ(seen, (std::vector<std::string>{"persist.thimsy.a=1", "persist.thimsy.b=2"}));
    EXPECT_EQ(store->get("persist.thimsy.mine"), "chosen");
    EXPECT_EQ(store->get("persist.thimsy.empty", "unset"), "unset");
    // In persist.props itself, so another process (Nano) reads them as values set() stored.
    const std::string text = thimsy_test::slurp(roots.persistFile);
    EXPECT_NE(text.find("persist.thimsy.a=1\n"), std::string::npos) << text;
    auto other = open();
    ASSERT_TRUE(other != nullptr);
    EXPECT_EQ(other->get("persist.thimsy.b"), "2");
    EXPECT_EQ(other->list("persist.").size(), 3u);

    // Every key has a value now: nothing changes and the file is not rewritten.
    struct stat before, after;
    ASSERT_EQ(stat(roots.persistFile.c_str(), &before), 0);
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.a", "9"}, {"persist.thimsy.mine", "9"}}, &added),
              ConfigStore::SetResult::Ok);
    EXPECT_TRUE(added.empty());
    EXPECT_EQ(store->trySetDefaults({}), ConfigStore::SetResult::Ok);
    ASSERT_EQ(stat(roots.persistFile.c_str(), &after), 0);
    EXPECT_EQ(after.st_ino, before.st_ino);
    EXPECT_EQ(store->get("persist.thimsy.a"), "1");
    EXPECT_EQ(seen.size(), 2u);
}

TEST_F(StoreTest, DefaultsAreAllOrNothing) {
    std::vector<std::string> added = {"stale"};
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.ok", "1"}, {"sys.thimsy.x", "1"}}, &added),
              ConfigStore::SetResult::InvalidKey);
    EXPECT_TRUE(added.empty());
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.ok", "1"}, {"ro.thimsy.x", "1"}}),
              ConfigStore::SetResult::InvalidKey);
    EXPECT_EQ(store->trySetDefaults({{"persist..bad", "1"}}), ConfigStore::SetResult::InvalidKey);
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.ok", "1"}, {"persist.thimsy.long", std::string(92, 'x')}}),
              ConfigStore::SetResult::ValueTooLong);
    EXPECT_EQ(store->trySetDefaults({{"persist.thimsy.nul", std::string("a\0b", 3)}}),
              ConfigStore::SetResult::InvalidValue);
    EXPECT_EQ(store->get("persist.thimsy.ok", "none"), "none");
    EXPECT_EQ(store->get("ro.thimsy.x", "none"), "none");
    struct stat st;
    EXPECT_NE(stat(roots.persistFile.c_str(), &st), 0);  // nothing was written
}

TEST(Secrets, KeysThatLookSecretAreRedacted) {
    for (const char* k : {"persist.gammaos.scraper.ssdevid", "persist.gammaos.scraper.ssdevpw",
                          "persist.gammaos.scraper.sspassword", "persist.thimsy.share.smb_pw",
                          "persist.thimsy.wifi.psk", "persist.x.api_TOKEN", "sys.x.Secret",
                          "persist.x.apikey", "persist.x.credentials", "persist.gammaos.scraper.sspass",
                          "persist.gammaos.scraper.tgdbkey", "persist.gammaos.share.0.pass",
                          "persist.gammaos.nano.iptv.url", "persist.gammaos.nano.radio.url"}) {
        SCOPED_TRACE(k);
        EXPECT_TRUE(thimsy::isSecretKey(k));
        EXPECT_EQ(thimsy::redactValue(k, "hunter2"), "<redacted>");
        EXPECT_EQ(thimsy::redactValue(k, ""), "");
    }
    for (const char* k : {"persist.gammaos.volume", "sys.thimsy.nano.first_frame", "ro.product.model",
                          "persist.gammaos.scraper.user_lang", "persist.gammaos.nano.iptv",
                          "persist.gammaos.nano.radio"}) {
        SCOPED_TRACE(k);
        EXPECT_FALSE(thimsy::isSecretKey(k));
        EXPECT_EQ(thimsy::redactValue(k, "v"), "v");
    }
}

TEST(Escaping, RoundTrips) {
    for (const char* v : {"", "plain", "a\nb", "back\\slash", "\\n literal", "cr\r", "trailing\\"}) {
        SCOPED_TRACE(v);
        const std::string e = thimsy::escapeValue(v);
        EXPECT_EQ(e.find('\n'), std::string::npos);
        EXPECT_EQ(thimsy::unescapeValue(e), v);
    }
}

TEST(StoreOpen, RefusesEmptyRoots) {
    std::string err;
    EXPECT_TRUE(ConfigStore::open(ConfigStore::Roots{}, &err) == nullptr);
    EXPECT_FALSE(err.empty());
}

TEST(StoreOpen, DefaultRootsFollowTheEnvironment) {
    unsetenv("THIMSY_PERSIST_FILE");
    unsetenv("THIMSY_RUN_DIR");
    EXPECT_EQ(ConfigStore::defaultRoots().persistFile, "/storage/.config/thimsy/persist.props");
    EXPECT_EQ(ConfigStore::defaultRoots().runDir, "/run/thimsy/props");
    setenv("THIMSY_RUN_DIR", "/tmp/x", 1);
    EXPECT_EQ(ConfigStore::defaultRoots().runDir, "/tmp/x");
    unsetenv("THIMSY_RUN_DIR");
}
