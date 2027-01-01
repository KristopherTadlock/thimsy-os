// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What a launch sees of the files (core/LaunchViews.h, io/LaunchViews.h; ROOT-ORDERS-2): the plan of
// each kind, the id maps, every kind of drive, what each failing step does, and the order the child
// mounts in. The system calls are fakes that record what they are asked.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/Accounts.h"
#include "gtest/gtest.h"
#include "io/LaunchViews.h"
#include "io/UsbIo.h"

using namespace thimsy::session;

namespace {

std::string flagText(unsigned long f) {
    std::string s;
    if (f & MS_RDONLY) s += " ro";
    if (f & MS_NOSUID) s += " nosuid";
    if (f & MS_NODEV) s += " nodev";
    if (f & MS_NOEXEC) s += " noexec";
    if (f & kMayExec) s += " exec";
    return s;
}

// One record for both fakes: what was called, what fails, which descriptors are open.
struct Trace {
    std::vector<std::string> calls;
    std::vector<std::pair<std::string, int>> failures;   // by the call's start
    std::set<int> open;
    int nextFd = 10;

    int record(const std::string& c) {
        calls.push_back(c);
        for (const auto& f : failures) {
            if (c.compare(0, f.first.size(), f.first) == 0) return f.second;
        }
        return 0;
    }
    int newFd(int* fd) {
        *fd = nextFd++;
        open.insert(*fd);
        return 0;
    }
    int count(const std::string& start) const {
        int n = 0;
        for (const std::string& c : calls) n += c.compare(0, start.size(), start) == 0;
        return n;
    }
    // Where a call starting so is, -1 for nowhere.
    int at(const std::string& start) const {
        for (size_t i = 0; i < calls.size(); ++i) {
            if (calls[i].compare(0, start.size(), start) == 0) return static_cast<int>(i);
        }
        return -1;
    }
};

class FakeMounts : public MountSys {
 public:
    explicit FakeMounts(Trace& t) : t(t) {}
    int mount(const std::string& src, const std::string& dir, const std::string& fs, unsigned long flags,
              const std::string&) override {
        return t.record("mount " + src + " " + dir + " " + fs + flagText(flags));
    }
    int umount(const std::string& dir, int) override { return t.record("umount " + dir); }
    int makeDir(const std::string& dir) override { return t.record("stage-dir " + dir); }
    int ownerOf(const std::string& path, unsigned* uid, unsigned* gid) override {
        if (int e = t.record("owner " + path)) return e;
        auto it = owners.find(path);
        *uid = it == owners.end() ? 1000 : it->second.first;
        *gid = it == owners.end() ? 1000 : it->second.second;
        return 0;
    }
    int isReadOnly(const std::string&, bool* ro) override {
        *ro = false;
        return 0;
    }
    int chown(const std::string& path, unsigned, unsigned) override { return t.record("chown " + path); }
    int startUsernsChild(pid_t* pid) override {
        *pid = 4242;
        return t.record("userns");
    }
    void endUsernsChild(pid_t) override {}
    int writeFile(const std::string& path, const std::string& text) override {
        return t.record("write " + path.substr(path.rfind('/') + 1) + " " + text);
    }
    int openRead(const std::string&, int* fd) override {
        if (int e = t.record("open-ns " + std::to_string(t.nextFd))) return e;
        return t.newFd(fd);
    }
    int openTree(const std::string&, int*) override { return ENOSYS; }
    int setIdmap(int, int, unsigned long) override { return ENOSYS; }
    int moveMount(int, const std::string&) override { return ENOSYS; }
    void closeFd(int fd) override { t.open.erase(fd); }

    std::map<std::string, std::pair<unsigned, unsigned>> owners;
    Trace& t;
};

class FakeViews : public ViewSys {
 public:
    explicit FakeViews(Trace& t) : t(t) {}
    int coverDrive(const std::string& path) override { return t.record("cover " + path); }
    int openFolder(const std::string& path, int* fd) override {
        if (int e = t.record("open " + path)) return e;
        if (missing.count(path)) return ENOENT;
        if (links.count(path)) return ENOTDIR;
        t.newFd(fd);
        names[*fd] = path;
        return 0;
    }
    int makeFolder(const std::string& path, unsigned uid, unsigned gid, mode_t mode) override {
        char m[8];
        snprintf(m, sizeof m, "%o", static_cast<unsigned>(mode));
        const int e = t.record("folder " + path + " " + std::to_string(uid) + ":" + std::to_string(gid) + " " + m);
        if (e == 0) missing.erase(path);
        return e;
    }
    int giveFolder(const std::string& path, unsigned uid, unsigned gid) override {
        return t.record("give " + path + " " + std::to_string(uid) + ":" + std::to_string(gid));
    }
    int cloneTree(int folder, bool withMounts, int* tree) override {
        if (int e = t.record("clone " + names[folder] + (withMounts ? " with mounts" : ""))) return e;
        t.newFd(tree);
        names[*tree] = names[folder];
        return 0;
    }
    int setTree(int tree, int ns, unsigned long flags, bool follow) override {
        return t.record("set " + names[tree] + " ns=" + std::to_string(ns) + flagText(flags) + (follow ? " follow" : ""));
    }
    int readLink(const std::string& path, std::string* target) override {
        if (int e = t.record("readlink " + path)) return e;
        if (zone.empty()) return ENOENT;
        *target = zone;
        return 0;
    }
    void closeFd(int fd) override { t.open.erase(fd); }
    int newNamespace() override { return t.record("namespace"); }
    int attach(int tree, const std::string& path) override { return t.record("attach " + names[tree] + " " + path); }
    int mountTmpfs(const std::string& path, unsigned long flags, const std::string&) override {
        return t.record("tmpfs " + path + flagText(flags));
    }
    int makeReadOnly(const std::string& path) override { return t.record("read-only " + path); }
    int makeDir(const std::string& path) override { return t.record("mkdir " + path); }
    int makeLink(const std::string& target, const std::string& path) override {
        return t.record("link " + path + " " + target);
    }
    int detach(const std::string& path) override { return t.record("detach " + path); }

    std::set<std::string> missing;
    std::set<std::string> links;   // a link or a file is under the name
    std::string zone = "/usr/share/zoneinfo/Europe/Oslo";
    std::map<int, std::string> names;
    Trace& t;
};

const char kStageRoot[] = "/run/thimsy/session/stage";
const char kDrive[] = "/storage/1234-ABCD";

MountInfo mountOf(const std::string& at, const std::string& options, const std::string& fs, const std::string& dev) {
    MountInfo m;
    m.mountPoint = at;
    m.mountOptions = options;
    m.fsType = fs;
    m.source = dev;
    m.superOptions = "rw";
    return m;
}

struct Bench {
    Trace t;
    FakeMounts mounts{t};
    FakeViews views{t};
    ViewNamespaces namespaces{mounts};
    std::vector<MountInfo> info = {mountOf(kStageRoot, "rw", "tmpfs", "tmpfs")};
    std::vector<std::string> log;
    std::string err;

    static LaunchViewPlan plan(const std::string& kind, const std::string& def = "x", bool user = false) {
        LaunchViewPlan p;
        EXPECT_TRUE(planLaunchViews(kind, def, user, &p));
        return p;
    }
    std::shared_ptr<PreparedViews> prepare(const LaunchViewPlan& p) {
        ViewContext ctx{views, mounts, namespaces, info, kStageRoot,
                        [this](const std::string& m) { log.push_back(m); }};
        err.clear();
        return prepareLaunchViews(ctx, p, &err);
    }
    // The child's calls alone.
    bool apply(const PreparedViews& v, bool inNamespace = false) {
        t.calls.clear();
        err.clear();
        return applyLaunchViews(v, inNamespace, &err);
    }
};

const LaunchView* viewAt(const LaunchViewPlan& p, const std::string& path) {
    for (const LaunchView& v : p.views) {
        if (v.path == path) return &v;
    }
    return nullptr;
}

}  // namespace

// ---- The plan ----------------------------------------------------------------------------------

TEST(LaunchViewPlan, EveryKindOfGameIsTheGameUsersAndHasTheSameFolders) {
    for (const char* kind : {"retroarch", "standalone", "port"}) {
        LaunchViewPlan p;
        ASSERT_TRUE(planLaunchViews(kind, "x", false, &p)) << kind;
        EXPECT_EQ(p.uid, 1001u) << kind;
        EXPECT_EQ(p.gid, 1001u) << kind;
        for (const std::string& dir : emulatorConfigFolders()) {
            ASSERT_NE(viewAt(p, dir), nullptr) << dir;
            EXPECT_EQ(viewAt(p, dir)->access, ViewAccess::ReadWrite) << dir;
        }
        EXPECT_EQ(viewAt(p, "/storage/ports")->access, ViewAccess::ReadWrite);
        EXPECT_EQ(viewAt(p, "/storage/emulated/0")->access, ViewAccess::ReadWrite);
        EXPECT_EQ(viewAt(p, "/storage/.cache/thimsy")->access, ViewAccess::ReadOnly);
        EXPECT_EQ(viewAt(p, "/storage/.local/share/cog")->access, ViewAccess::Hidden);   // the browser's
        EXPECT_EQ(viewAt(p, "/storage/.cache/cog")->access, ViewAccess::Hidden);
        EXPECT_EQ(p.emulatorId, "");
    }
}

TEST(LaunchViewPlan, AnAppIsTheAppUsersAndKeepsTheBrowsersFolders) {
    const LaunchViewPlan p = Bench::plan("app");
    EXPECT_EQ(p.uid, 1002u);
    EXPECT_EQ(p.gid, 1002u);
    EXPECT_EQ(viewAt(p, "/storage/.local/share/cog"), nullptr);
    EXPECT_EQ(viewAt(p, "/storage/.cache/cog"), nullptr);
    EXPECT_EQ(viewAt(p, "/storage/.local/share")->access, ViewAccess::ReadWrite);
    EXPECT_EQ(viewAt(p, "/storage/.cache/thimsy-sharefs")->access, ViewAccess::Hidden);
}

TEST(LaunchViewPlan, AnUnknownKindHasNone) {
    LaunchViewPlan p;
    for (const char* kind : {"", "nano", "root", "Port"}) EXPECT_FALSE(planLaunchViews(kind, "x", false, &p)) << kind;
}

TEST(LaunchViewPlan, AParentComesBeforeItsChildrenAndTheConfigFolderIsNoView) {
    for (const char* kind : {"port", "app"}) {
        const LaunchViewPlan p = Bench::plan(kind);
        for (size_t i = 0; i < p.views.size(); ++i) {
            EXPECT_NE(p.views[i].path.compare(0, strlen(kConfigFolder), kConfigFolder), 0) << p.views[i].path;
            for (size_t j = 0; j < i; ++j) {
                EXPECT_NE(p.views[j].path.compare(0, p.views[i].path.size() + 1, p.views[i].path + "/"), 0)
                    << p.views[j].path << " before " << p.views[i].path;
            }
        }
    }
}

// Nano loads what is in its caches, so a game may read them and never write one.
TEST(LaunchViewPlan, NanosHomeIsStorageAndItsCacheIsReadOnlyToAGame) {
    EXPECT_EQ(nanoHomeEnvironment(""),
              (std::vector<std::string>{"HOME=/storage", "XDG_CACHE_HOME=/storage/.cache/thimsy"}));
    EXPECT_EQ(nanoHomeEnvironment("/r")[0], "HOME=/r/storage");
    LaunchViewPlan p;
    ASSERT_TRUE(planLaunchViews("retroarch", "retroarch", false, &p));
    bool seen = false;
    for (const LaunchView& v : p.views) {
        if (v.path != kNanoCacheFolder) continue;
        seen = true;
        EXPECT_TRUE(v.access == ViewAccess::ReadOnly);
    }
    EXPECT_TRUE(seen);
}

TEST(LaunchViewPlan, OnlyTheUsersOwnDefinitionOpensItsFolder) {
    EXPECT_EQ(Bench::plan("standalone", "mine", true).emulatorId, "mine");
    EXPECT_EQ(Bench::plan("standalone", "mine", false).emulatorId, "");
}

TEST(LaunchViewPlan, TheSettingsFolderAUsersDefinitionNames) {
    EXPECT_EQ(userEmulatorHome("/storage/.config/exampleds"), "/storage/.config/exampleds");   // the README's
    EXPECT_EQ(userEmulatorHome("/storage/.config/Example DS/"), "/storage/.config/Example DS");
    for (const char* other : {"", "/storage/.config", "/storage/.config/", "/storage/.config/thimsy",
                              "/storage/.config/thimsy/", "/storage/.config/thimsy/ssh", "/storage/.config/a/b",
                              "/storage/.config/.a", "/storage/.config/..", "/storage/.configs",
                              "/storage/.config/ppsspp",   // every launch has it
                              "/storage/.local/share/exampleds", "/storage/exampleds", "/etc"}) {
        EXPECT_EQ(userEmulatorHome(other), "") << other;
    }
}

TEST(LaunchViewPlan, SyncthingHasItsHomeAndRunsNothing) {
    const LaunchViewPlan p = planSyncthingViews();
    EXPECT_EQ(p.uid, 1004u);
    EXPECT_EQ(p.gid, 1004u);
    EXPECT_TRUE(p.noexec);
    EXPECT_EQ(p.home, "/storage/.config/thimsy/syncthing");
    EXPECT_EQ(viewAt(p, "/storage/emulated/0")->access, ViewAccess::ReadWrite);
    EXPECT_EQ(viewAt(p, "/storage/ports")->access, ViewAccess::ReadWrite);
    EXPECT_EQ(viewAt(p, "/storage/.local/share/cog")->access, ViewAccess::Hidden);
    EXPECT_EQ(viewAt(p, "/storage/.cache")->access, ViewAccess::Hidden);
    EXPECT_EQ(idMapText(viewUidMap(p, 1000)), "1000 1004 1\n");
    EXPECT_EQ(idMapText(viewGidMap(p, 1000)), "1000 1004 1\n1003 1003 1\n");
}

TEST(LaunchViewMaps, NanosFilesAreTheLaunchsAndRootsAreNobodys) {
    EXPECT_EQ(idMapText(viewUidMap(Bench::plan("port"), 1000)), "1000 1001 1\n");
    EXPECT_EQ(idMapText(viewGidMap(Bench::plan("port"), 1000)), "1000 1001 1\n1003 1003 1\n");
    EXPECT_EQ(idMapText(viewUidMap(Bench::plan("app"), 1000)), "1000 1002 1\n");
    EXPECT_EQ(idMapText(viewGidMap(Bench::plan("app"), 1000)), "1000 1002 1\n1003 1003 1\n");
    // A drive whose group is library's number already: one line for it, as the kernel refuses two.
    EXPECT_EQ(idMapText(viewGidMap(Bench::plan("app"), 1003)), "1003 1002 1\n1000 1000 1\n");
}

TEST(LaunchViewDrives, TheMountsDirectlyUnderStorage) {
    const std::vector<LaunchDrive> d = launchDrives({
        mountOf("/storage", "rw", "ext4", "/dev/mmcblk1p4"),
        mountOf("/storage/emulated/0", "rw", "ext4", "/dev/mmcblk1p4"),
        mountOf("/storage/.config", "rw", "ext4", "/dev/mmcblk1p4"),
        mountOf("/storage/a", "rw,nosuid", "vfat", "/dev/sda1"),
        mountOf("/storage/b", "ro,nosuid", "exfat", "/dev/sdb1"),
        mountOf("/storage/c", "rw,idmapped", "ext4", "/dev/sdc1"),
        mountOf("/storage/d", "rw", "tmpfs", "tmpfs"),
        mountOf("/storage/e", "rw", "vfat", "/dev/sdd1"),
        mountOf("/storage/e", "rw", "ext2", "/dev/sde1"),   // the topmost counts
        mountOf("/mnt/shares/nas", "rw", "cifs", "//nas/roms"),
    }, Bench::plan("port"));
    ASSERT_EQ(d.size(), 4u);
    EXPECT_EQ(d[0].fs, "vfat");
    EXPECT_FALSE(d[0].readOnly || d[0].mapped);
    EXPECT_TRUE(d[1].readOnly);
    EXPECT_TRUE(d[2].mapped);
    EXPECT_EQ(d[3].device, "/dev/sde1");
}

TEST(LaunchViewDrives, ThePortsFolderOfADriveIsTheSharedFolderNotADrive) {
    // Its programs must run, so it has the folder's view and not a drive's, which is noexec.
    const std::vector<MountInfo> mounts = {mountOf("/storage/ports", "rw,nosuid,nodev,noexec", "vfat", "/dev/sda1"),
                                           mountOf("/storage/a", "rw,nosuid", "vfat", "/dev/sda1")};
    for (const char* kind : {"port", "app"}) {
        const std::vector<LaunchDrive> d = launchDrives(mounts, Bench::plan(kind));
        ASSERT_EQ(d.size(), 1u) << kind;
        EXPECT_EQ(d[0].path, "/storage/a");
    }
}

TEST(LaunchViewZone, OnlyACleanZonePathElseUtc) {
    EXPECT_EQ(launchZoneTarget("/usr/share/zoneinfo/America/Port-au-Prince"),
              "/usr/share/zoneinfo/America/Port-au-Prince");
    EXPECT_EQ(launchZoneTarget("/usr/share/zoneinfo/Etc/GMT+8"), "/usr/share/zoneinfo/Etc/GMT+8");
    for (const char* bad : {"", "/usr/share/zoneinfo/", "/etc/shadow", "/usr/share/zoneinfo/../../etc/shadow",
                            "/usr/share/zoneinfo/a//b", "/usr/share/zoneinfo/a/", "Europe/Oslo"}) {
        EXPECT_EQ(launchZoneTarget(bad), kZoneUtc) << bad;
    }
}

// ---- Before the fork ---------------------------------------------------------------------------

TEST(LaunchViewPrepare, EachFolderIsMadeNanosAndMapped) {
    Bench b;
    auto v = b.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr) << b.err;
    EXPECT_GE(b.t.at("folder /storage/ports 1000:1000 755"), 0);
    EXPECT_GE(b.t.at("folder /storage/.cache/cog 1000:1000 700"), 0);
    EXPECT_GE(b.t.at("set /storage/ports ns=10 nosuid nodev"), 0);
    EXPECT_GE(b.t.at("set /storage/.cache/thimsy ns=10 ro nosuid nodev"), 0);
    EXPECT_EQ(b.t.count("clone /storage/.cache/cog"), 0);   // hidden: nothing of it is opened
    EXPECT_EQ(b.t.count("clone /storage/.config/thimsy"), 0);
    EXPECT_EQ(v->zone, "/usr/share/zoneinfo/Europe/Oslo");
    // Ports are programs on /storage: no noexec there.
    const std::string ports = b.t.calls[static_cast<size_t>(b.t.at("set /storage/ports"))];
    EXPECT_EQ(ports.find("noexec"), std::string::npos) << ports;
}

TEST(LaunchViewPrepare, TheTmpFolderIsTheUsersOwn) {
    Bench b;
    ASSERT_NE(b.prepare(Bench::plan("port")), nullptr) << b.err;
    EXPECT_GE(b.t.at("folder /run/thimsy-tmp 0:0 711"), 0);
    EXPECT_GE(b.t.at("folder /run/thimsy-tmp/1001 1001:1001 700"), 0);
    EXPECT_GE(b.t.at("folder /run/thimsy-tmp/1001/dbus 0:0 755"), 0);
    EXPECT_GE(b.t.at("set /run/thimsy-tmp/1001 ns=-1 nosuid nodev"), 0);   // its ids are its own already
    ASSERT_NE(b.prepare(Bench::plan("app")), nullptr) << b.err;
    EXPECT_GE(b.t.at("folder /run/thimsy-tmp/1002 1002:1002 700"), 0);
}

TEST(LaunchViewPrepare, AnImageWithNoBusHasNoBusFolder) {
    Bench b;
    b.views.missing.insert(kBusIdFolder);
    auto v = b.prepare(Bench::plan("app"));
    ASSERT_NE(v, nullptr) << b.err;
    EXPECT_EQ(v->busIdFd, -1);
    EXPECT_EQ(b.t.count("folder /run/thimsy-tmp/1002/dbus"), 0);
}

TEST(LaunchViewPrepare, AUsersNamespaceIsMadeOnce) {
    Bench b;
    ASSERT_NE(b.prepare(Bench::plan("port")), nullptr);
    ASSERT_NE(b.prepare(Bench::plan("retroarch")), nullptr);
    EXPECT_EQ(b.t.count("userns"), 1);
    ASSERT_NE(b.prepare(Bench::plan("app")), nullptr);
    EXPECT_EQ(b.t.count("userns"), 2);
    EXPECT_EQ(b.t.open.size(), 2u);   // the two namespaces; every view went with its launch
}

TEST(LaunchViewPrepare, AFailedStepRefusesTheLaunchAndLeavesNothingOpen) {
    for (const char* step : {"userns", "write uid_map", "write gid_map", "open-ns", "folder /storage/ports",
                             "open /storage/ports", "clone /storage/ports", "set /storage/ports",
                             "open /storage/.config/thimsy", "folder /run/thimsy-tmp 0:0",
                             "folder /run/thimsy-tmp/1001 ", "clone /run/thimsy-tmp/1001", "clone /tmp/dbus"}) {
        Bench b;
        b.t.failures = {{step, EPERM}};
        EXPECT_EQ(b.prepare(Bench::plan("port")), nullptr) << step;
        EXPECT_NE(b.err.find(strerror(EPERM)), std::string::npos) << step << ": " << b.err;
        for (int fd : b.t.open) EXPECT_EQ(fd, 10) << step;   // at most the kept namespace
    }
}

TEST(LaunchViewPrepare, TheUsersDefinitionGetsItsFolderAndNoOther) {
    Bench b;
    auto v = b.prepare(Bench::plan("standalone", "mine", true));
    ASSERT_NE(v, nullptr) << b.err;
    EXPECT_EQ(v->emulatorId, "mine");
    EXPECT_GE(b.t.at("set /storage/.config/thimsy/emulators/mine ns=10 nosuid nodev"), 0);

    // A definition of the user's for a program of the image has no folder: nothing to open.
    Bench none;
    none.views.missing.insert("/storage/.config/thimsy/emulators/mine");
    auto w = none.prepare(Bench::plan("standalone", "mine", true));
    ASSERT_NE(w, nullptr) << none.err;
    EXPECT_EQ(w->emulatorId, "");

    // A link in its place is refused (ELOOP, or ENOTDIR with O_DIRECTORY).
    Bench link;
    link.t.failures = {{"open /storage/.config/thimsy/emulators/mine", ENOTDIR}};
    EXPECT_EQ(link.prepare(Bench::plan("standalone", "mine", true)), nullptr);
}

// mods/emulators/README.md's sample keeps its settings and saves in /storage/.config/exampleds, which only
// root can make.
TEST(LaunchViewPrepare, AUsersEmulatorCanWriteItsSettingsFolder) {
    const std::string home = "/storage/.config/exampleds";
    LaunchViewPlan plan = Bench::plan("standalone", "exampleds", true);
    plan.emulatorHome = home;

    Bench first;   // before its first game there is none
    first.views.missing.insert(home);
    auto v = first.prepare(plan);
    ASSERT_NE(v, nullptr) << first.err;
    EXPECT_EQ(first.t.count("folder " + home + " 1000:1000 755"), 1);
    EXPECT_GE(first.t.at("set " + home + " ns=10 nosuid nodev"), 0);
    ASSERT_TRUE(first.apply(*v)) << first.err;
    EXPECT_GE(first.t.at("attach " + home + " " + home), 0);

    Bench later;
    ASSERT_NE(later.prepare(plan), nullptr) << later.err;
    EXPECT_EQ(later.t.count("folder " + home), 0);
    EXPECT_EQ(later.t.count("set " + home + " ns=10"), 1);
    EXPECT_EQ(later.t.count("give "), 0);   // nano's already: nothing is walked at every game
    EXPECT_TRUE(later.log.empty());

    Bench full;   // nowhere to save: said before the game, not after it
    full.views.missing.insert(home);
    full.t.failures = {{"folder " + home, ENOSPC}};
    EXPECT_EQ(full.prepare(plan), nullptr);
    EXPECT_NE(full.err.find(home), std::string::npos) << full.err;
}

// Made over SSH it is root's; the user may have tried chown game:game or chown nano (which leaves the group) since:
// the view would let nobody write there.
TEST(LaunchViewPrepare, ASettingsFolderThatIsNotNanosIsGivenToNano) {
    const std::string home = "/storage/.config/exampleds";
    LaunchViewPlan plan = Bench::plan("standalone", "exampleds", true);
    plan.emulatorHome = home;
    for (const auto& owner : std::vector<std::pair<unsigned, unsigned>>{{0u, 0u}, {1001u, 1001u}, {1000u, 0u}}) {
        Bench b;
        b.mounts.owners[home] = owner;
        auto v = b.prepare(plan);
        ASSERT_NE(v, nullptr) << b.err;
        EXPECT_EQ(b.t.count("give " + home + " 1000:1000"), 1) << owner.first << ":" << owner.second;
        ASSERT_EQ(b.log.size(), 1u);
        EXPECT_NE(b.log[0].find(home), std::string::npos) << b.log[0];
        ASSERT_TRUE(b.apply(*v)) << b.err;
        EXPECT_EQ(b.t.count("attach " + home), 1);
    }

    Bench bad;   // it keeps the plain mount, where a folder open to all can still be written, and is named
    bad.mounts.owners[home] = {0u, 0u};
    bad.t.failures = {{"give " + home, EIO}};
    auto v = bad.prepare(plan);
    ASSERT_NE(v, nullptr) << bad.err;
    ASSERT_EQ(bad.log.size(), 1u);
    EXPECT_NE(bad.log[0].find("chown -R nano:nano " + home), std::string::npos) << bad.log[0];
    ASSERT_TRUE(bad.apply(*v)) << bad.err;
    EXPECT_EQ(bad.t.count("attach " + home), 0);
    v.reset();
    EXPECT_EQ(bad.t.open.size(), 1u);   // the kept namespace
}

// The real walk. Only root can give files away, so the owners are looked at only then; the rest holds for
// anybody, who may give a file to themselves.
TEST(LaunchViewFolders, GivingAFolderFollowsNoLink) {
    char dir[] = "/tmp/launch_views_XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const std::string top = dir;
    const std::string home = top + "/home";
    const std::string outside = top + "/outside";
    auto touch = [](const std::string& path) {
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        ASSERT_GE(fd, 0) << path;
        close(fd);
    };
    ASSERT_EQ(mkdir(home.c_str(), 0755), 0);
    ASSERT_EQ(mkdir((home + "/saves").c_str(), 0755), 0);
    touch(home + "/saves/a.sav");
    touch(outside);
    ASSERT_EQ(symlink(outside.c_str(), (home + "/link").c_str()), 0);
    ASSERT_EQ(symlink("/nowhere/at/all", (home + "/dangling").c_str()), 0);
    ASSERT_EQ(symlink(home.c_str(), (top + "/other").c_str()), 0);
    ASSERT_EQ(link(outside.c_str(), (home + "/second-name").c_str()), 0);

    const bool root = geteuid() == 0;
    const unsigned uid = root ? 1000u : static_cast<unsigned>(geteuid());
    const unsigned gid = root ? 1000u : static_cast<unsigned>(getegid());
    EXPECT_EQ(realViewSys().giveFolder(home, uid, gid), 0);
    EXPECT_NE(realViewSys().giveFolder(top + "/other", uid, gid), 0);   // a link in the folder's place
    EXPECT_EQ(realViewSys().giveFolder(top + "/none", uid, gid), ENOENT);
    if (root) {
        for (const char* name : {"", "/saves", "/saves/a.sav", "/link", "/dangling"}) {
            struct stat st;
            ASSERT_EQ(lstat((home + name).c_str(), &st), 0) << name;
            EXPECT_EQ(st.st_uid, 1000u) << name;
            EXPECT_EQ(st.st_gid, 1000u) << name;
        }
        struct stat st;
        ASSERT_EQ(stat(outside.c_str(), &st), 0);
        EXPECT_EQ(st.st_uid, 0u);
    }

    for (const char* name : {"/home/saves/a.sav", "/home/link", "/home/dangling", "/home/second-name", "/outside",
                             "/other"}) {
        EXPECT_EQ(unlink((top + name).c_str()), 0) << name;
    }
    for (const char* name : {"/home/saves", "/home", ""}) EXPECT_EQ(rmdir((top + name).c_str()), 0) << name;
}

TEST(LaunchViewPrepare, AUsersLinkForItsSettingsFolderStays) {
    const std::string home = "/storage/.config/exampleds";
    LaunchViewPlan plan = Bench::plan("standalone", "exampleds", true);
    plan.emulatorHome = home;
    for (int e : {ENOTDIR, ELOOP}) {
        Bench b;
        b.t.failures = {{"open " + home, e}};
        auto v = b.prepare(plan);
        ASSERT_NE(v, nullptr) << b.err;
        EXPECT_EQ(b.t.count("folder " + home), 0);   // which would remove the link
        EXPECT_EQ(b.log.size(), 1u);
        ASSERT_TRUE(b.apply(*v)) << b.err;
        EXPECT_EQ(b.t.count("attach " + home), 0);
    }
}

TEST(LaunchViewPrepare, NoTimeZoneLinkIsUtc) {
    Bench b;
    b.views.zone.clear();
    auto v = b.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(v->zone, kZoneUtc);
}

// ---- Each kind of drive ------------------------------------------------------------------------

TEST(LaunchViewDrive, FatAndExfatAreMappedAsNanosFiles) {
    for (const char* fs : {"vfat", "exfat", "ntfs"}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw", fs, "/dev/sda1"));
        auto v = b.prepare(Bench::plan("port"));
        ASSERT_NE(v, nullptr);
        ASSERT_EQ(v->drives.size(), 1u) << fs;
        EXPECT_GE(b.t.at(std::string("set ") + kDrive + " ns=10 nosuid nodev noexec"), 0) << fs;
        EXPECT_EQ(b.t.count(std::string("owner ") + kDrive), 0) << fs;   // its owner is a mount option
        EXPECT_EQ(b.t.count("userns"), 1) << fs;
    }
}

// CU-PORTS-FOLDERS-3: the ports' folder runs programs for a port and for PortMaster only, and never by the drive's
// own path.
TEST(LaunchViewPorts, ProgramsRunForAPortAndForPortMasterOnly) {
    const std::vector<MountInfo> on = {mountOf(kStageRoot, "rw", "tmpfs", "tmpfs"),
                                       mountOf(kDrive, "rw,noexec", "exfat", "/dev/sda1"),
                                       mountOf("/storage/ports", "rw,noexec", "exfat", "/dev/sda1")};
    const std::vector<std::pair<std::string, std::string>> run = {{"port", "portmaster"}, {"app", "portmaster-gui"}};
    for (const auto& r : run) {
        Bench b;
        b.info = on;
        ASSERT_NE(b.prepare(Bench::plan(r.first, r.second)), nullptr) << b.err;
        EXPECT_EQ(b.t.count("set /storage/ports ns=10 nosuid nodev exec"), 1) << r.second;
        EXPECT_EQ(b.t.count(std::string("set ") + kDrive + " ns=10 nosuid nodev noexec follow"), 1) << r.second;
        EXPECT_EQ(b.t.count("set "), b.t.count("set ") - b.t.count("set /storage/emulated/0 ns=10 nosuid nodev exec"));
    }
    const std::vector<std::pair<std::string, std::string>> none = {
        {"retroarch", "retroarch"}, {"app", "cog"}, {"standalone", "portmaster"}};
    for (const auto& r : none) {
        Bench b;
        b.info = on;
        ASSERT_NE(b.prepare(Bench::plan(r.first, r.second)), nullptr) << b.err;
        EXPECT_EQ(b.t.count("set /storage/ports ns=10 nosuid nodev noexec"), 1) << r.second;
    }
    Bench sync;
    sync.info = on;
    ASSERT_NE(sync.prepare(planSyncthingViews()), nullptr) << sync.err;
    EXPECT_EQ(sync.t.count("set /storage/ports ns=10 nosuid nodev noexec"), 1);
}

// The kernel's marks: noexec goes only when it is asked for, and never beside MS_NOEXEC.
TEST(LaunchViewPorts, OnlyTheAskedMarkIsTakenOff) {
    constexpr uint64_t kNoexec = 8;   // MOUNT_ATTR_NOEXEC
    uint64_t set = 0, clear = 0;
    viewMarks(MS_NOSUID | MS_NODEV, &set, &clear);
    EXPECT_EQ((set | clear) & kNoexec, 0u);
    viewMarks(MS_NOSUID | MS_NODEV | kMayExec, &set, &clear);
    EXPECT_EQ(set & kNoexec, 0u);
    EXPECT_EQ(clear & kNoexec, kNoexec);
    EXPECT_EQ(set & 6u, 6u);          // nosuid and nodev stay
    EXPECT_EQ(clear & 6u, 0u);
    viewMarks(MS_NOEXEC | kMayExec, &set, &clear);
    EXPECT_EQ(set & kNoexec, kNoexec);
    EXPECT_EQ(clear & kNoexec, 0u);
}

// The ports on an ext drive made on a computer, which the session mounted idmapped: the view is the folder of a
// second mount, as the drive's own is. One of nano's with another group gets a map with that.
TEST(LaunchViewPorts, OnAnExtDriveOfAnotherOwner) {
    Bench b;
    MountInfo ports = mountOf("/storage/ports", "rw,noexec,idmapped", "ext4", "/dev/sda1");
    ports.root = "/ROMs/ports";
    b.info.push_back(ports);
    b.mounts.owners[std::string(kStageRoot) + "/view-sda1"] = {1001u, 1001u};
    ASSERT_NE(b.prepare(Bench::plan("port")), nullptr) << b.err;
    EXPECT_EQ(b.t.count(std::string("mount /dev/sda1 ") + kStageRoot + "/view-sda1 ext4 nosuid nodev"), 1);
    EXPECT_EQ(b.t.count(std::string("clone ") + kStageRoot + "/view-sda1/ROMs/ports"), 1);
    EXPECT_EQ(b.t.count("clone /storage/ports"), 0);
    EXPECT_GE(b.t.at(std::string("umount ") + kStageRoot + "/view-sda1"), 0);
    Bench group;
    group.info.push_back(mountOf("/storage/ports", "rw,noexec", "ext4", "/dev/sda1"));
    group.mounts.owners["/storage/ports"] = {1000u, 100u};
    ASSERT_NE(group.prepare(Bench::plan("port")), nullptr) << group.err;
    EXPECT_EQ(group.t.count("userns"), 2);
    // No second mount: refused, or the port would run without its files.
    Bench bad;
    bad.info = b.info;
    bad.t.failures = {{"mount /dev/sda1", EIO}};
    EXPECT_EQ(bad.prepare(Bench::plan("port")), nullptr);
    EXPECT_NE(bad.err.find("/storage/ports"), std::string::npos) << bad.err;
}

// CU-POCKET-NATIVE-4: Pocket Native's translated games are libraries on the drive. Their folder alone runs
// programs, and only for the image's own definition.
TEST(LaunchViewPocketNative, ItsGamesFolderOfADriveRunsProgramsAndNothingElseOfItDoes) {
    const std::string games = std::string(kDrive) + "/" + kPocketNativeGames;
    for (const char* fs : {"exfat", "ext4"}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw,noexec", fs, "/dev/sda1"));
        const std::string config = std::string(kDrive) + "/emulator_config";
        b.views.missing = {config, config + "/pocket-native", games};
        auto v = b.prepare(Bench::plan("standalone", "pocket-native"));
        ASSERT_NE(v, nullptr) << b.err;
        ASSERT_EQ(v->drives.size(), 1u) << fs;
        ASSERT_EQ(v->execFolders.size(), 1u) << fs;
        EXPECT_EQ(v->execFolders[0].path, games);
        EXPECT_GE(b.t.at(std::string("set ") + kDrive + " ns=10 nosuid nodev noexec"), 0) << fs;
        EXPECT_EQ(b.t.count("set " + games + " ns=10 nosuid nodev exec"), 1) << fs;
        EXPECT_EQ(b.t.count("folder " + std::string(kDrive) + "/emulator_config "), 1) << fs;
        EXPECT_EQ(b.t.count("folder " + games + " "), 1) << fs;
        ASSERT_TRUE(b.apply(*v)) << b.err;
        EXPECT_LT(b.t.at(std::string("attach ") + kDrive + " " + kDrive), b.t.at("attach " + games + " " + games));
    }
}

// makeFolder removes what is not a folder: a link of the user's must never reach it.
TEST(LaunchViewPocketNative, ALinkOfTheUsersOnTheWayStaysAndNothingRunsFromTheDrive) {
    const std::string config = std::string(kDrive) + "/emulator_config";
    for (const std::string& at : {config, config + "/pocket-native", std::string(kDrive) + "/" + kPocketNativeGames}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw,noexec", "ext4", "/dev/sda1"));
        b.views.links = {at};
        auto v = b.prepare(Bench::plan("standalone", "pocket-native"));
        ASSERT_NE(v, nullptr) << b.err;
        EXPECT_EQ(b.t.count("folder " + at), 0) << at;
        EXPECT_TRUE(v->execFolders.empty()) << at;
        EXPECT_EQ(v->drives.size(), 1u) << at;
        ASSERT_FALSE(b.log.empty()) << at;
        EXPECT_NE(b.log.back().find(at), std::string::npos) << b.log.back();
    }
}

TEST(LaunchViewPocketNative, NoOtherLaunchAndNoReadOnlyDriveRunsIt) {
    EXPECT_EQ(Bench::plan("standalone", "pocket-native").driveExec, kPocketNativeGames);
    EXPECT_EQ(Bench::plan("standalone", "pocket-native", true).driveExec, "");   // a user's own of the name
    EXPECT_EQ(Bench::plan("standalone", "azahar").driveExec, "");
    EXPECT_EQ(Bench::plan("port", "portmaster").driveExec, "");
    Bench b;
    b.info.push_back(mountOf(kDrive, "ro,noexec", "exfat", "/dev/sda1"));
    auto v = b.prepare(Bench::plan("standalone", "pocket-native"));
    ASSERT_NE(v, nullptr) << b.err;
    EXPECT_TRUE(v->execFolders.empty());
}

TEST(LaunchViewDrive, AnExtDriveOfNanosUsesTheSameMap) {
    for (const char* fs : {"ext2", "ext3", "ext4"}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw", fs, "/dev/sda1"));
        auto v = b.prepare(Bench::plan("port"));
        ASSERT_NE(v, nullptr);
        EXPECT_EQ(v->drives.size(), 1u) << fs;
        EXPECT_EQ(b.t.count("userns"), 1) << fs;
        EXPECT_EQ(b.t.count("mount "), 0) << fs;
    }
}

TEST(LaunchViewDrive, AnExtDriveOfNanosWithAPcsGroupHasThatGroupInItsMap) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "rw", "ext4", "/dev/sda1"));
    b.mounts.owners[kDrive] = {1000, 100};
    auto v = b.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(v->drives.size(), 1u);
    // nano's own group too: a save folder Nano or File Transfer made on the drive is 1000:1000.
    EXPECT_EQ(b.t.count("write gid_map 100 1001 1\n1003 1003 1\n1000 1000 1\n"), 1);
    EXPECT_EQ(b.t.count(std::string("set ") + kDrive + " ns=10"), 0);
}

// `sudo chown 1000 /media/card` on a PC leaves the group root's.
TEST(LaunchViewDrive, AnExtDriveChownedToNanoAloneLetsAGameWriteWhatNanoMade) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "rw", "ext4", "/dev/sda1"));
    b.mounts.owners[kDrive] = {1000, 0};
    auto v = b.prepare(Bench::plan("standalone"));
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(v->drives.size(), 1u);
    EXPECT_EQ(b.t.count("write gid_map 0 1001 1\n1003 1003 1\n1000 1000 1\n"), 1);
}

TEST(LaunchViewDrive, AnExtDriveMadeElsewhereIsMountedAgainAndMapped) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "rw,nosuid,idmapped", "ext4", "/dev/sda1"));
    b.mounts.owners[std::string(kStageRoot) + "/view-sda1"] = {501, 20};
    auto v = b.prepare(Bench::plan("app"));
    ASSERT_NE(v, nullptr);
    ASSERT_EQ(v->drives.size(), 1u);
    EXPECT_EQ(v->drives[0].path, kDrive);
    const std::string at = std::string(kStageRoot) + "/view-sda1";
    EXPECT_GE(b.t.at("mount /dev/sda1 " + at + " ext4 nosuid nodev noexec"), 0);
    EXPECT_EQ(b.t.count("write uid_map 501 1002 1\n"), 1);
    EXPECT_EQ(b.t.count("write gid_map 20 1002 1\n1003 1003 1\n1000 1000 1\n"), 1);
    EXPECT_GT(b.t.at("umount " + at), b.t.at("set " + at));
}

TEST(LaunchViewDrive, AReadOnlyDriveStaysReadOnlyInItsSecondMount) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "ro,nosuid,idmapped", "ext4", "/dev/sda1"));
    ASSERT_NE(b.prepare(Bench::plan("port")), nullptr);
    EXPECT_GE(b.t.at(std::string("mount /dev/sda1 ") + kStageRoot + "/view-sda1 ext4 ro nosuid"), 0);
}

TEST(LaunchViewDrive, ADriveThatFailsKeepsItsMountAndTheGameStarts) {
    const std::string at = std::string(kStageRoot) + "/view-sda1";
    for (const std::string& step : {std::string("mount /dev/sda1"), "owner " + at, "open " + at, "clone " + at, "set " + at}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw,idmapped", "ext4", "/dev/sda1"));
        b.t.failures = {{step, EINVAL}};
        auto v = b.prepare(Bench::plan("port"));
        ASSERT_NE(v, nullptr) << step;
        EXPECT_TRUE(v->drives.empty()) << step;
        ASSERT_EQ(b.log.size(), 1u) << step;
        EXPECT_NE(b.log[0].find(kDrive), std::string::npos) << step;
        // The second mount never outlives the attempt.
        EXPECT_EQ(b.t.count("umount " + at), step == "mount /dev/sda1" ? 0 : 1) << step;
    }
    Bench fat;
    fat.info.push_back(mountOf(kDrive, "rw", "vfat", "/dev/sda1"));
    fat.t.failures = {{std::string("set ") + kDrive, EINVAL}};
    auto v = fat.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr);
    EXPECT_TRUE(v->drives.empty());
    EXPECT_EQ(fat.log.size(), 1u);
}

TEST(LaunchViewDrive, WithoutThePrivateStagingPointNoSecondMountIsMade) {
    Bench b;
    b.info = {mountOf(kDrive, "rw,idmapped", "ext4", "/dev/sda1")};
    auto v = b.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr);
    EXPECT_TRUE(v->drives.empty());
    EXPECT_EQ(b.t.count("mount "), 0);
}

TEST(LaunchViewPrepare, SyncthingsFoldersAreNoexecAndItsHomeMustOpen) {
    Bench b;
    auto v = b.prepare(planSyncthingViews());
    ASSERT_NE(v, nullptr) << b.err;
    for (const char* dir : {"/storage/ports", "/storage/emulated/0", "/storage/.config/thimsy/syncthing",
                            "/run/thimsy-tmp/1004"}) {
        const int at = b.t.at(std::string("set ") + dir);
        ASSERT_GE(at, 0) << dir;
        const std::string call = b.t.calls[static_cast<size_t>(at)];
        EXPECT_NE(call.find("noexec"), std::string::npos) << call;
    }
    Bench link;
    link.t.failures = {{"open /storage/.config/thimsy/syncthing", ENOTDIR}};
    EXPECT_EQ(link.prepare(planSyncthingViews()), nullptr);
}

// ---- In the child ------------------------------------------------------------------------------

// The cover over the swap file's folder: on the launch's copy too, and off it before an eject.
TEST(LaunchViewDrive, ADrivesCopyHasItsMountsAndFollowsThemAndNoOtherCopyDoes) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "rw,nosuid", "exfat", "/dev/mmcblk1p3"));
    ASSERT_TRUE(b.prepare(Bench::plan("retroarch")));
    int drives = 0;
    for (const std::string& c : b.t.calls) {
        const bool drive = c.find(kDrive) != std::string::npos;
        if (c.compare(0, 6, "clone ") == 0) {
            EXPECT_EQ(c.find(" with mounts") != std::string::npos, drive) << c;
        } else if (c.compare(0, 4, "set ") == 0) {
            EXPECT_EQ(c.find(" follow") != std::string::npos, drive) << c;
        }
        drives += drive ? 1 : 0;
    }
    EXPECT_GE(drives, 3);
}

TEST(LaunchViewBind, ASlotHasTheDrivesMountsAndFollowsThem) {
    Bench b;
    ASSERT_EQ(bindFollowing(b.views, kDrive, "/run/slot", MS_NOSUID | MS_RDONLY), 0);
    const std::string drive = kDrive;
    ASSERT_EQ(b.t.calls.size(), 4u);
    EXPECT_EQ(b.t.calls[1], "clone " + drive + " with mounts");
    EXPECT_EQ(b.t.calls[2].substr(0, 4 + drive.size() + 6), "set " + drive + " ns=-1");
    EXPECT_NE(b.t.calls[2].find(" follow"), std::string::npos);
    EXPECT_EQ(b.t.calls[3], "attach " + drive + " /run/slot");
    EXPECT_TRUE(b.t.open.empty());
}

// The slot of an ext4 card or an NTFS drive follows no link; a launch's copy does, its saves are links.
TEST(LaunchViewBind, ASlotFollowsNoLinkAndALaunchDoes) {
    const uint64_t noLinks = 0x00200000;   // MOUNT_ATTR_NOSYMFOLLOW
    uint64_t set = 0, clear = 0;
    viewMarks(usb::slotMountFlags(true), &set, &clear);
    EXPECT_EQ(set, noLinks | 0xF);         // read-only, nosuid, nodev, noexec
    EXPECT_EQ(clear, 0u);
    viewMarks(MS_NOSUID | MS_NODEV, &set, &clear);
    EXPECT_EQ(set, 0x6u);
    EXPECT_EQ(clear, noLinks);
}

TEST(LaunchViewBind, AFailedStepLeavesNothingOpen) {
    for (const char* at : {"open ", "clone ", "set ", "attach "}) {
        Bench b;
        b.t.failures.push_back({at, EPERM});
        EXPECT_NE(bindFollowing(b.views, kDrive, "/run/slot", 0), 0) << at;
        EXPECT_TRUE(b.t.open.empty()) << at;
    }
}

TEST(LaunchViewApply, TheOrder) {
    Bench b;
    b.info.push_back(mountOf(kDrive, "rw", "vfat", "/dev/sda1"));
    auto v = b.prepare(Bench::plan("standalone", "mine", true));
    ASSERT_NE(v, nullptr) << b.err;
    ASSERT_TRUE(b.apply(*v)) << b.err;
    const char* const order[] = {
        "namespace",
        "attach /storage/.config/retroarch /storage/.config/retroarch",
        "attach /storage/.local /storage/.local",
        "attach /storage/.local/share /storage/.local/share",
        "tmpfs /storage/.local/share/cog ro nosuid nodev noexec",
        "attach /storage/.cache /storage/.cache",
        "tmpfs /storage/.cache/cog ro nosuid nodev noexec",
        "attach /storage/.cache/thimsy /storage/.cache/thimsy",
        "attach /storage/emulated/0 /storage/emulated/0",
        "tmpfs /storage/.config/thimsy nosuid nodev noexec",
        "link /storage/.config/thimsy/localtime /usr/share/zoneinfo/Europe/Oslo",
        "link /storage/.config/thimsy/data/media/0 /storage/emulated/0",
        "attach /storage/.config/thimsy/emulators/mine /storage/.config/thimsy/emulators/mine",
        "read-only /storage/.config/thimsy",
        "attach /run/thimsy-tmp/1001 /tmp",
        "attach /tmp/dbus /tmp/dbus",
        "detach /storage/1234-ABCD",
        "attach /storage/1234-ABCD /storage/1234-ABCD",
    };
    int last = -1;
    for (const char* call : order) {
        const int at = b.t.at(call);
        EXPECT_GT(at, last) << call;
        last = at;
    }
}

// The ports of a drive are a mount of their own at /storage/ports: the view takes its place, so the drive is not
// in use in the launch after an unmount in the session's namespace took what lay at that place.
TEST(LaunchViewApply, AFolderThatIsAMountGoesBeforeItsView) {
    Bench plain;
    auto v = plain.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr) << plain.err;
    ASSERT_TRUE(plain.apply(*v)) << plain.err;
    EXPECT_EQ(plain.t.at("detach /storage/ports"), -1);
    Bench b;
    b.info.push_back(mountOf("/storage/ports", "rw,noexec", "exfat", "/dev/sda1"));
    auto image = b.prepare(Bench::plan("port"));
    ASSERT_NE(image, nullptr) << b.err;
    ASSERT_TRUE(b.apply(*image)) << b.err;
    EXPECT_GE(b.t.at("detach /storage/ports"), 0);
    EXPECT_GT(b.t.at("attach /storage/ports /storage/ports"), b.t.at("detach /storage/ports"));
    Bench bad;
    bad.info = b.info;
    auto refused = bad.prepare(Bench::plan("port"));
    ASSERT_NE(refused, nullptr) << bad.err;
    bad.t.failures = {{"detach /storage/ports", EPERM}};
    EXPECT_FALSE(bad.apply(*refused));
    // The card was pulled since the view was made: the launch goes on without the ports.
    Bench pulled;
    pulled.info = b.info;
    auto without = pulled.prepare(Bench::plan("retroarch"));
    ASSERT_NE(without, nullptr) << pulled.err;
    pulled.t.failures = {{"detach /storage/ports", EINVAL}};
    EXPECT_TRUE(pulled.apply(*without)) << pulled.err;
    EXPECT_EQ(pulled.t.at("attach /storage/ports /storage/ports"), -1);
}

TEST(LaunchViewApply, SyncthingsHomeIsShownThroughTheCover) {
    Bench b;
    auto v = b.prepare(planSyncthingViews());
    ASSERT_NE(v, nullptr) << b.err;
    ASSERT_TRUE(b.apply(*v, true)) << b.err;
    const int cover = b.t.at("tmpfs /storage/.config/thimsy nosuid nodev noexec");
    const int home = b.t.at("attach /storage/.config/thimsy/syncthing /storage/.config/thimsy/syncthing");
    const int closed = b.t.at("read-only /storage/.config/thimsy");
    EXPECT_GE(cover, 0);
    EXPECT_GT(home, cover);
    EXPECT_GT(closed, home);
    EXPECT_GE(b.t.at("attach /run/thimsy-tmp/1004 /tmp"), 0);
}

TEST(LaunchViewApply, TheJailsNamespaceIsUsedWhenThereIsOne) {
    Bench b;
    auto v = b.prepare(Bench::plan("port"));
    ASSERT_NE(v, nullptr);
    ASSERT_TRUE(b.apply(*v, true));
    EXPECT_EQ(b.t.count("namespace"), 0);
}

TEST(LaunchViewApply, AnEjectedDriveStaysEjected) {
    for (int e : {EINVAL, ENOENT}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw", "vfat", "/dev/sda1"));
        auto v = b.prepare(Bench::plan("port"));
        ASSERT_NE(v, nullptr);
        b.t.failures = {{"detach", e}};
        EXPECT_TRUE(b.apply(*v)) << b.err;
        EXPECT_EQ(b.t.count(std::string("attach ") + kDrive), 0);
    }
}

// What of the system's is on a drive is hidden from every program (CU-PROGRAMS), last: over the drive as the
// launch has it. Also on a drive that could not be mapped.
TEST(LaunchViewApply, TheSystemsFilesOnEachDriveAreCovered) {
    for (int mapFails : {0, EPERM}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw", "vfat", "/dev/sda1"));
        b.info.push_back(mountOf("/storage/AAAA-BBBB", "ro", "exfat", "/dev/sdb1"));
        if (mapFails) b.t.failures = {{"idmap", mapFails}};
        LaunchViewPlan p = Bench::plan("standalone");
        auto plain = b.prepare(p);
        ASSERT_NE(plain, nullptr);
        ASSERT_TRUE(b.apply(*plain)) << b.err;
        EXPECT_EQ(b.t.count("cover"), 0);   // a system without the list
        p.coverSystem = true;
        auto v = b.prepare(p);
        ASSERT_NE(v, nullptr);
        ASSERT_TRUE(b.apply(*v)) << b.err;
        EXPECT_EQ(b.t.count("cover"), 2);
        const int cover = b.t.at(std::string("cover ") + kDrive);
        ASSERT_GE(cover, 0);
        EXPECT_GT(cover, b.t.at(std::string("attach ") + kDrive));
        // A cover that fails would show the programs to the game: it does not start.
        b.t.failures = {{std::string("cover ") + kDrive, ENOMEM}};
        EXPECT_FALSE(b.apply(*v));
        EXPECT_NE(b.err.find(kDrive), std::string::npos) << b.err;
    }
}

TEST(LaunchViewApply, AnyFailedStepKeepsTheProgramFromStarting) {
    for (const char* step : {"namespace", "attach /storage/ports", "tmpfs /storage/.cache/cog",
                             "tmpfs /storage/.config/thimsy", "link /storage/.config/thimsy/localtime",
                             "mkdir /storage/.config/thimsy/data", "link /storage/.config/thimsy/data/media/0",
                             "mkdir /storage/.config/thimsy/emulators",
                             "attach /storage/.config/thimsy/emulators/mine", "read-only /storage/.config/thimsy",
                             "attach /run/thimsy-tmp/1001", "attach /tmp/dbus", "detach /storage/1234-ABCD",
                             "attach /storage/1234-ABCD"}) {
        Bench b;
        b.info.push_back(mountOf(kDrive, "rw", "vfat", "/dev/sda1"));
        auto v = b.prepare(Bench::plan("standalone", "mine", true));
        ASSERT_NE(v, nullptr) << b.err;
        b.t.failures = {{step, EPERM}};
        EXPECT_FALSE(b.apply(*v)) << step;
        EXPECT_NE(b.err.find(strerror(EPERM)), std::string::npos) << step;
        EXPECT_EQ(b.t.at(step), static_cast<int>(b.t.calls.size()) - 1) << step;   // nothing after it
    }
}
