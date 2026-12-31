// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The ports' folder (core/PortsFolder.h, io/PortsFolderIo.h, modules/PortsFolder.h): the drive, the steps of the
// move with a fake system and with each one failing, when the module does what, and the folders and mounts
// themselves. What needs root is skipped without.
#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/LaunchViews.h"
#include "core/PortsFolder.h"
#include "io/LaunchViews.h"
#include "io/PortsFolderIo.h"
#include "modules/Battery.h"
#include "modules/PortsFolder.h"
#include "modules/Syncthing.h"
#include "session_sys_fake.h"

namespace {

using namespace sessionsys_test;
using namespace thimsy::session::portsfolder;
using thimsy::session::kPortMasterDefinition;

using Lines = std::vector<std::string>;

Drive drive(const std::string& id, bool boot = false, bool writable = true) {
    Drive d;
    d.id = id;
    d.path = "/storage/" + id;
    d.fs = "exfat";
    d.bootDisk = boot;
    d.writable = writable;
    return d;
}

// The first 2048 bytes of an ext4 file system of 4 KiB blocks, as an older system made it.
std::string superblock(uint64_t bytes, uint32_t incompat = 0x2c2, uint32_t compat = 0x23c, uint32_t roCompat = 0x46b) {
    std::string s(2048, '\0');
    const auto put = [&s](size_t at, uint64_t v, int n) {
        for (int i = 0; i < n; ++i) s[1024 + at + static_cast<size_t>(i)] = static_cast<char>(v >> (8 * i));
    };
    put(0x04, (bytes / 4096) & 0xffffffff, 4);
    put(0x150, (bytes / 4096) >> 32, 4);
    put(0x18, 2, 4);
    put(0x2c, 77, 4);
    put(0x38, 0xef53, 2);
    put(0x5c, compat, 4);
    put(0x60, incompat, 4);
    put(0x64, roCompat, 4);
    for (size_t i = 0; i < 16; ++i) put(0x68 + i, 0xab, 1);
    return s;
}

// ---- The drive ----------------------------------------------------------------------------------

TEST(PortsFolderDrive, ReadsTheMountedDrives) {
    const auto d = parseDrives(
        R"({"version":1,"volumes":[
        {"id":"9602-C755","state":"mounted","path":"/storage/9602-C755","fs":"exfat","boot_disk":true,"read_only":false},
        {"id":"1111-2222","state":"ejected","path":"/storage/1111-2222","fs":"exfat","boot_disk":false,"read_only":false},
        {"id":"CCCC","state":"mounted","path":"/storage/CCCC","fs":"ntfs","boot_disk":false,"read_only":false},
        {"id":"DDDD","state":"mounted","path":"/storage/DDDD","fs":"ext4","boot_disk":false,"read_only":false},
        {"id":"EEEE","state":"mounted","path":"/mnt/EEEE","fs":"exfat","boot_disk":false,"read_only":false},
        {"id":"AAAA-BBBB","state":"mounted","path":"/storage/AAAA-BBBB","fs":"vfat","boot_disk":false,"read_only":true}]})");
    ASSERT_EQ(d.size(), 4u);
    EXPECT_EQ(d[0].path, "/storage/9602-C755");
    EXPECT_TRUE(d[0].bootDisk);
    EXPECT_TRUE(d[0].writable);
    EXPECT_FALSE(d[1].writable);   // NTFS
    EXPECT_TRUE(d[2].writable);
    EXPECT_FALSE(d[3].writable);   // read-only
    for (const char* bad : {"", "[1]", "{\"volumes\":[1]}", "{\"volumes\":1}"}) EXPECT_TRUE(parseDrives(bad).empty()) << bad;
}

TEST(PortsFolderDrive, WhoseFolderItIs) {
    const std::vector<Drive> both = {drive("A", true), drive("B")};
    Lines have;
    const auto pick = [&have](const std::vector<Drive>& drives, const std::string& emu, bool any = false) {
        const Drive* d = chooseDrive(
            drives, emu, [&have](const Drive& on) { return std::count(have.begin(), have.end(), on.id) > 0; }, any);
        return d ? d->id : std::string("-");
    };
    EXPECT_EQ(pick(both, ""), "A");             // the boot card
    EXPECT_EQ(pick(both, "B"), "B");            // or the one for the emulators' files
    EXPECT_EQ(pick(both, "B#0x1234"), "B");     // with its serial, as Nano writes it
    EXPECT_EQ(pick(both, "gone"), "-");         // which is out: not the other one for the time being
    EXPECT_EQ(pick(both, "gone", true), "A");   // but for PortMaster's own start
    EXPECT_EQ(pick({drive("B")}, ""), "-");     // a stick, and no games drive
    EXPECT_EQ(pick({drive("B")}, "", true), "B");
    have = {"B"};
    EXPECT_EQ(pick(both, ""), "B");             // the one that has ports, whichever it is
    EXPECT_EQ(pick(both, "A"), "B");
    EXPECT_EQ(pick(both, "gone"), "B");
    have = {"A", "B"};
    EXPECT_EQ(pick(both, ""), "A");
    EXPECT_EQ(pick(both, "B"), "B");
    EXPECT_EQ(pick(both, "gone"), "A");
    EXPECT_EQ(pick({drive("A", true, false)}, "", true), "-");   // read-only
    EXPECT_EQ(pick({}, "", true), "-");
}

// ---- The image of older systems -------------------------------------------------------------------

TEST(PortsFolderImage, TheSuperblock) {
    Ext4Super s;
    ASSERT_TRUE(parseExt4Super(superblock(5ull << 40), &s));
    EXPECT_EQ(s.bytes, 5ull << 40);
    EXPECT_EQ(s.uuid, "abababab-abab-abab-abab-abababababab");
    EXPECT_EQ(imageKey(s), s.uuid + ":77");
    EXPECT_TRUE(knownFeatures(s));
    EXPECT_FALSE(parseExt4Super("", &s));
    EXPECT_FALSE(parseExt4Super(std::string(2048, '\0'), &s));
    ASSERT_TRUE(parseExt4Super(superblock(1 << 30, 0x2c2 | 0x10000), &s));   // encrypt
    EXPECT_FALSE(knownFeatures(s));
    ASSERT_TRUE(parseExt4Super(superblock(1 << 30, 0x2c2 | 0x4), &s));       // not unmounted: its journal is replayed
    EXPECT_TRUE(knownFeatures(s));
}

// ---- Root's steps ---------------------------------------------------------------------------------

struct FakeIo : MoveIo {
    Lines calls;
    std::map<std::string, int> fails;   // by the call's start
    std::string head = superblock(1 << 30);
    uint64_t size = 1 << 30;
    Kind what = Kind::File;
    std::vector<int> checks = {0};      // e2fsck's answers
    bool lostFound = false;

    int call(const std::string& c) {
        calls.push_back(c);
        for (const auto& f : fails) {
            if (c.compare(0, f.first.size(), f.first) == 0) return f.second;
        }
        return 0;
    }
    Kind kind(const std::string&) override { return what; }
    bool readHead(const std::string&, std::string* h, uint64_t* s) override {
        *h = head;
        *s = size;
        return what == Kind::File;
    }
    int run(const std::vector<std::string>& argv) override {
        std::string line;
        for (const std::string& a : argv) line += (line.empty() ? "" : " ") + a;
        call(line);
        const int r = checks.empty() ? 0 : checks.front();
        if (!checks.empty()) checks.erase(checks.begin());
        return r;
    }
    int mountImage(const std::string& image) override { return call("mount " + image); }
    int mountPlain() override { return call("mount plain"); }
    int unmount(const std::string& at) override { return call("umount " + at); }
    bool hasContents(const std::string& path) override {
        call("look " + path);
        return lostFound;
    }
    int emptyFolder(const std::string& path) override { return call("empty " + path); }
    int removeFile(const std::string& path) override { return call("rm " + path); }
    void removeLeftovers() override { call("leftovers"); }
    void syncAll() override { call("sync"); }
    void log(const std::string&) override {}
};
const std::string kImg = "/storage/A/Thimsy/PortMaster.img";

TEST(PortsFolderSteps, TheImageIsCheckedAndShown) {
    FakeIo io;
    EXPECT_EQ(openSource(io, Source::Image, drive("A")), Result::Done);
    EXPECT_EQ(io.calls, (Lines{"e2fsck -f -p " + kImg, "mount " + kImg}));
    FakeIo repaired;
    repaired.checks = {4, 1};
    EXPECT_EQ(openSource(repaired, Source::Image, drive("A")), Result::Done);
    EXPECT_EQ(repaired.calls, (Lines{"e2fsck -f -p " + kImg, "e2fsck -f -y " + kImg, "mount " + kImg}));
}

TEST(PortsFolderSteps, AnImageThatIsNotGoodIsLeftAlone) {
    for (int what = 0; what < 7; ++what) {
        FakeIo io;
        Result want = Result::Damaged;
        if (what == 0) io.what = Kind::Other;                       // a link
        if (what == 1) io.head = "";
        if (what == 2) io.size = 4096;                              // cut short
        if (what == 3) io.head = superblock(1 << 30, 0x102c2);
        if (what == 4) io.checks = {4, 12};
        if (what == 5) io.checks = {-1, -1};                        // no e2fsck
        if (what == 6) {
            io.fails = {{"mount", EINVAL}};
            want = Result::Failed;
        }
        EXPECT_EQ(openSource(io, Source::Image, drive("A")), want) << what;
        if (what < 4) {
            EXPECT_TRUE(io.calls.empty()) << what;
        }
        for (const std::string& c : io.calls) EXPECT_NE(c.substr(0, 3), "rm ") << what;
    }
}

TEST(PortsFolderSteps, TheSourceGoesOnlyWhenAllIsOver) {
    const std::string at = kImageAt;
    FakeIo io;
    EXPECT_EQ(closeSource(io, Source::Image, drive("A"), Result::Done), Result::Done);
    EXPECT_EQ(io.calls, (Lines{"look " + at + "/lost+found", "umount " + at, "rm " + kImg, "rm " + kImg + ".new",
                               "leftovers", "sync"}));
    FakeIo plain;
    EXPECT_EQ(closeSource(plain, Source::Plain, drive("A"), Result::Done), Result::Done);
    EXPECT_EQ(plain.calls, (Lines{std::string("empty ") + kPlainAt, std::string("umount ") + kPlainAt, "sync"}));
    for (Source s : {Source::Image, Source::Plain}) {
        for (Result r : {Result::NoRoom, Result::Kept, Result::Failed}) {
            FakeIo left;
            EXPECT_EQ(closeSource(left, s, drive("A"), r), r);
            EXPECT_EQ(left.calls, (Lines{std::string("umount ") + mountedAt(s)}));
        }
    }
    // What e2fsck saved of a damaged image has no name any more: only the image has it.
    FakeIo lost;
    lost.lostFound = true;
    EXPECT_EQ(closeSource(lost, Source::Image, drive("A"), Result::Done), Result::Kept);
    EXPECT_EQ(lost.calls.back(), "umount " + at);
    // Still mounted, or not deleted: said, and the next start does it.
    for (const char* fails : {"umount", "rm "}) {
        FakeIo bad;
        bad.fails = {{fails, EIO}};
        EXPECT_EQ(closeSource(bad, Source::Image, drive("A"), Result::Done), Result::Failed) << fails;
        EXPECT_EQ(std::count(bad.calls.begin(), bad.calls.end(), "leftovers"), 0) << fails;
    }
}

TEST(PortsFolderSteps, TheProgramsAnswers) {
    EXPECT_EQ(resultFrom(0), Result::Done);
    EXPECT_EQ(resultFrom(11), Result::NoRoom);
    EXPECT_EQ(resultFrom(12), Result::Damaged);
    EXPECT_EQ(resultFrom(13), Result::Kept);
    for (int code : {1, 2, 14, 126, 127, 137, -1}) EXPECT_EQ(resultFrom(code), Result::Failed) << code;
}

// ---- When the module does what -------------------------------------------------------------------

struct FakeSystem : PortsSystem {
    struct State {
        std::string bound;                 // whose folder is at /storage/ports
        bool current = true;
        Lines binds, images, scripts;      // drives: what was bound, and which has what
        bool plain = false, folder = true;
        int bindError = 0, unbindError = 0;
        int detached = 0, synced = 0;
        bool failStart = false, stops = true;
        Lines jobs;                        // "open image A", with " quiet" when it gives way
        std::function<void(Result)> done;
        std::vector<pid_t> stopped, raised, lowered;
        pid_t nextPid = 40;

        void end(Result r) {
            const auto fn = std::move(done);
            done = nullptr;
            ASSERT_TRUE(static_cast<bool>(fn));
            fn(r);
        }
        // A whole move that ends so, with what root's last step takes away.
        void move(Result r = Result::Done) {
            const bool image = jobs.back().find("image") != std::string::npos;
            end(Result::Done);
            end(r);
            if (r == Result::Done && image) images.clear();
            end(r);
        }
    };
    explicit FakeSystem(State* s) : s_(s) {}
    static bool in(const Lines& l, const std::string& id) { return std::count(l.begin(), l.end(), id) > 0; }

    std::string boundDrive(const std::vector<Drive>&) override { return s_->bound; }
    bool isCurrent(const Drive& d) override { return s_->current && s_->bound == d.id; }
    int bind(const Drive& d) override {
        EXPECT_EQ(s_->bound, "") << "two mounts over each other";
        if (s_->bindError != 0) return s_->bindError;
        s_->binds.push_back(d.id);
        s_->bound = d.id;
        s_->current = true;
        return 0;
    }
    int unbind(int) override {
        if (s_->unbindError == 0) s_->bound.clear();
        return s_->unbindError;
    }
    int detach() override {
        s_->detached++;
        s_->bound.clear();
        return 0;
    }
    bool hasImage(const Drive& d) override { return in(s_->images, d.id); }
    bool hasScripts(const Drive& d) override { return in(s_->scripts, d.id); }
    bool plainHasContents() override { return s_->plain; }
    bool folderServes() override { return s_->folder; }
    pid_t job(const std::string& what, const SpawnSpec& spec, std::function<void(Result)> done) {
        s_->jobs.push_back(what + (spec.ioprioLast ? " quiet" : ""));
        if (s_->failStart) return -1;
        s_->done = std::move(done);
        return s_->nextPid++;
    }
    pid_t startOpen(Source s, const Drive& d, SpawnSpec spec, std::function<void(Result)> done) override {
        return job(std::string("open ") + moveName(s) + " " + d.id, spec, std::move(done));
    }
    pid_t startCopy(Source s, const Drive& d, SpawnSpec spec, std::function<void(Result)> done) override {
        return job(std::string("copy ") + moveName(s) + " " + d.id, spec, std::move(done));
    }
    pid_t startClose(Source s, const Drive& d, Result r, SpawnSpec spec, std::function<void(Result)> done) override {
        return job(std::string("close ") + moveName(s) + " " + d.id + " " + toString(r), spec, std::move(done));
    }
    pid_t startFiles(SpawnSpec spec, std::function<void(Result)> done) override { return job("files", spec, std::move(done)); }
    void setShare(pid_t pid, bool usual) override { (usual ? s_->raised : s_->lowered).push_back(pid); }
    bool stopJob(pid_t pid, int) override {
        s_->stopped.push_back(pid);
        return s_->stops;
    }
    void syncSoon() override { s_->synced++; }

 private:
    State* s_;
};

// The launch's side: holds Nano, asks for the files and notes what comes.
struct FakeLaunch : Module {
    struct State {
        Context* ctx = nullptr;
        std::string files;   // "" none yet, "ok", or why not
    };
    explicit FakeLaunch(State* s) : s_(s) {}
    const char* name() const override { return "Launch"; }
    bool start(Context& ctx) override {
        s_->ctx = &ctx;
        return true;
    }
    void onLaunchFiles(Context&, const std::string& err) override { s_->files = err.empty() ? "ok" : err; }
    State* s_;
};

struct LaunchServices : FakeServices {
    std::string holdNanoForLaunch() override { return ""; }
};

struct Rig {
    LaunchServices svc;
    FakeSystem::State sys;
    FakeLaunch::State launch;
    std::unique_ptr<ModuleHost> host;

    ~Rig() {
        if (host) host->stop();
    }
    void start() {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makePortsFolderModule(std::unique_ptr<PortsSystem>(new FakeSystem(&sys))));
        mods.push_back(std::unique_ptr<Module>(new FakeLaunch(&launch)));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(svc);
    }
    void drives(const Lines& ids) {
        std::string list;
        for (const std::string& id : ids) {
            list += std::string(list.empty() ? "" : ",") + "{\"id\":\"" + id + "\",\"state\":\"mounted\",\"path\":\"/storage/" +
                    id + "\",\"fs\":\"exfat\",\"boot_disk\":" + (id == "A" ? "true" : "false") + ",\"read_only\":false}";
        }
        svc.write(kVolumesFile, "{\"version\":1,\"volumes\":[" + list + "]}");
        key(kKeyVolumes, std::to_string(++serial));
    }
    void key(const std::string& k, const std::string& v) {
        svc.store().set(k, v);
        if (host) host->keyChanged(k);
    }
    static GameInfo game(const std::string& kind, const std::string& definition) {
        GameInfo g;
        g.kind = kind;
        g.definition = definition;
        return g;
    }
    // A launch as the Launch module starts it. True when it did not have to wait.
    bool start(const GameInfo& g) {
        launch.files.clear();
        EXPECT_EQ(launch.ctx->holdNanoForLaunch(), "");
        if (launch.ctx->launchFilesReady(g)) return true;
        launch.ctx->prepareLaunchFiles(g);
        return false;
    }
    void runs(const GameInfo& g) {
        EXPECT_EQ(launch.ctx->holdNanoForLaunch(), "");
        launch.ctx->launchFds(g);
    }
    void ends() { launch.ctx->launchEnded(); }
    void ask(const std::string& what) { key(kKeyPrepare, what); }   // as D61ports does
    std::string answer() { return svc.store().get(kKeyPrepared); }
    void parked(const std::string& definition) {
        svc.write("/run/thimsy/parked.json",
                  definition.empty() ? "[]" : "[{\"n\":2,\"definition\":\"" + definition + "\"}]");
    }
    // The Syncthing module's side: its daemon runs, and then has ended for the hold.
    void syncthingRuns() {
        svc.store().set(syncthing::kStateKey, "running");
        svc.store().set(syncthing::kHeldKey, "");
    }
    void syncthingHeld() { key(syncthing::kHeldKey, "1"); }
    std::string hold() { return svc.store().get(syncthing::kHoldKey); }
    void pass(Ms ms) {
        for (Ms t = 0; t < ms; t += kStillLookMs) {
            svc.clock += kStillLookMs;
            host->tick();
        }
    }
    std::string on() { return svc.store().get(kKeyDrive); }
    std::string notice() { return svc.read(std::string(thimsy::session::kPromptDir) + "/toast.json"); }
    int serial = 0;
};

const GameInfo kPort = Rig::game("port", "portmaster");
const GameInfo kBrowser = Rig::game("app", kPortMasterDefinition);

TEST(PortsFolderModule, TheFolderIsThereAsSoonAsTheDriveIs) {
    Rig r;
    r.start();
    EXPECT_EQ(r.on(), "");
    r.drives({"A"});
    EXPECT_EQ(r.on(), "A");
    EXPECT_EQ(r.sys.binds, (Lines{"A"}));
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_TRUE(r.start(kPort));      // nothing to wait for
    EXPECT_TRUE(r.start(kBrowser));
    r.drives({"A"});
    EXPECT_EQ(r.sys.binds.size(), 1u);
    // It was there before the session.
    Rig late;
    late.drives({"A"});
    late.start();
    EXPECT_EQ(late.on(), "A");
}

TEST(PortsFolderModule, ASessionStartedAgainLeavesItMounted) {
    Rig r;
    r.sys.bound = "A";
    r.drives({"A"});
    r.start();
    EXPECT_EQ(r.on(), "A");
    EXPECT_TRUE(r.sys.binds.empty());
    EXPECT_EQ(r.sys.detached, 0);
}

TEST(PortsFolderModule, AFolderDeletedAndMadeAgainOverUsb) {
    Rig r;
    r.drives({"A"});
    r.start();
    r.sys.current = false;
    EXPECT_TRUE(r.start(kPort));
    EXPECT_EQ(r.sys.binds, (Lines{"A", "A"}));
    r.runs(kPort);
    r.sys.current = false;
    r.drives({"A"});                  // not under a port that runs
    EXPECT_EQ(r.sys.binds.size(), 2u);
    r.ends();
    EXPECT_EQ(r.sys.binds.size(), 3u);
}

TEST(PortsFolderModule, AnotherDriveHasThePorts) {
    Rig r;
    r.svc.store().set(kKeyEmuCard, "B");
    r.drives({"A"});
    r.start();
    EXPECT_EQ(r.on(), "");            // the emulators' card is not in yet
    r.drives({"A", "B"});
    EXPECT_EQ(r.on(), "B");
    // Ports come in on another one: it takes over, but not from under a port.
    Rig two;
    two.drives({"A"});
    two.start();
    two.parked("portmaster");
    two.sys.scripts = {"B"};
    two.drives({"A", "B"});
    EXPECT_EQ(two.on(), "A");
    two.parked("");
    two.sys.unbindError = EBUSY;      // only Syncthing's daemon has it: it goes, and starts again
    two.drives({"A", "B"});
    EXPECT_EQ(two.on(), "B");
    EXPECT_EQ(two.sys.detached, 1);
    two.drives({"A"});
    EXPECT_EQ(two.on(), "A");
}

TEST(PortsFolderModule, NoDrive) {
    Rig r;
    r.start();
    EXPECT_TRUE(r.start(kPort));
    EXPECT_TRUE(r.start(kBrowser));   // the device has room for it
    r.sys.folder = false;
    EXPECT_TRUE(r.start(kPort));
    EXPECT_FALSE(r.start(kBrowser));
    EXPECT_NE(r.launch.files.find("no room"), std::string::npos);
    EXPECT_NE(r.notice().find("ports_room"), std::string::npos) << r.notice();
    r.drives({"B"});                  // a stick no one chose, for PortMaster only
    EXPECT_EQ(r.on(), "");
    EXPECT_TRUE(r.start(kPort));
    EXPECT_EQ(r.on(), "");
    EXPECT_TRUE(r.start(kBrowser));
    EXPECT_EQ(r.on(), "B");
    r.drives({"B"});
    EXPECT_EQ(r.on(), "B");           // and it stays
    EXPECT_TRUE(r.start(Rig::game("retroarch", "retroarch")));
    // A drive whose folder cannot be used (a file in its place).
    Rig bad;
    bad.sys.bindError = ENOTDIR;
    bad.drives({"A"});
    bad.start();
    EXPECT_EQ(bad.on(), "");
    EXPECT_TRUE(bad.start(kPort));
}

TEST(PortsFolderModule, AParkedPortIsTold) {
    EXPECT_FALSE(portsParked(""));
    EXPECT_FALSE(portsParked("[]\n"));
    EXPECT_FALSE(portsParked(R"([{"n":1,"definition":"cog"}])"));
    EXPECT_TRUE(portsParked(R"([{"n":1,"definition":"cog"},{"n":2,"definition":"portmaster","closing":true}])"));
    EXPECT_TRUE(portsParked(R"([{"n":3,"definition":"portmaster-gui"}])"));
}

TEST(PortsFolderModule, SafelyRemove) {
    Rig r;
    r.drives({"A", "B"});
    r.start();
    EXPECT_EQ(r.host->releaseDrive("B"), "");
    EXPECT_EQ(r.on(), "A");
    r.runs(kPort);
    r.sys.unbindError = EBUSY;
    EXPECT_NE(r.host->releaseDrive("A").find("uses it"), std::string::npos);
    EXPECT_EQ(r.on(), "A");
    r.ends();
    r.parked("portmaster");
    EXPECT_NE(r.host->releaseDrive("A"), "");
    r.parked("");
    EXPECT_EQ(r.host->releaseDrive("A"), "");   // Syncthing's daemon
    EXPECT_EQ(r.on(), "");
    r.drives({"A", "B"});                        // being ejected: not taken again
    EXPECT_EQ(r.on(), "");
    r.pass(kAgainMs);                            // the eject failed after all
    EXPECT_EQ(r.on(), "A");
}

TEST(PortsFolderModule, ACardPulledOut) {
    Rig r;
    r.drives({"A"});
    r.start();
    r.runs(kPort);
    r.drives({});
    EXPECT_EQ(r.sys.detached, 1);
    EXPECT_EQ(r.on(), "");
    r.ends();
    r.drives({"A"});
    EXPECT_EQ(r.on(), "A");
}

TEST(PortsFolderModule, AfterAPortItsFilesAreWrittenOut) {
    Rig r;
    r.drives({"A"});
    r.start();
    r.runs(kPort);
    r.ends();
    EXPECT_EQ(r.sys.synced, 1);
}

TEST(PortsFolderModule, FakeHardwareHasNone) {
    LaunchServices svc;
    std::vector<std::unique_ptr<Module>> mods;
    mods.push_back(makePortsFolderModule());
    ModuleHost host(std::move(mods));
    host.start(svc);
    EXPECT_TRUE(host.launchFilesReady(kBrowser));
    EXPECT_EQ(host.releaseDrive("A"), "");
    EXPECT_TRUE(svc.spawned.empty());
    host.stop();
}

// ---- The move ----

TEST(PortsFolderMove, OneAfterTheOther) {
    Rig r;
    r.sys.images = {"A"};
    r.sys.plain = true;
    r.drives({"A"});
    r.start();
    EXPECT_TRUE(r.sys.jobs.empty());           // not before D61ports asks: Nano comes first
    r.ask("move");
    EXPECT_EQ(r.sys.jobs, (Lines{"open image A quiet"}));
    r.sys.move();
    EXPECT_EQ(r.sys.jobs, (Lines{"open image A quiet", "copy image A quiet", "close image A done quiet", "open device A quiet"}));
    EXPECT_EQ(r.answer(), "");
    r.sys.move();
    EXPECT_EQ(r.answer(), "move:yes");
    EXPECT_EQ(r.sys.jobs.size(), 6u);
    r.ask("files");
    EXPECT_EQ(r.sys.jobs.back(), "files quiet");
    r.sys.end(Result::Done);
    EXPECT_EQ(r.answer(), "files:yes");
    EXPECT_TRUE(r.start(kPort));
    EXPECT_TRUE(r.start(kBrowser));
    EXPECT_EQ(r.sys.jobs.size(), 7u);
}

TEST(PortsFolderMove, NothingToMove) {
    Rig r;
    r.drives({"A"});
    r.start();
    r.ask("move");
    EXPECT_EQ(r.answer(), "move:none");
    Rig none;                                  // the plain folder is where it stays
    none.sys.plain = true;
    none.start();
    none.ask("move");
    EXPECT_EQ(none.answer(), "move:none");
    none.ask("files");
    EXPECT_EQ(none.sys.jobs, (Lines{"files quiet"}));
    Rig small;
    small.sys.folder = false;
    small.start();
    small.ask("files");
    EXPECT_EQ(small.answer(), "files:none");
}

TEST(PortsFolderMove, WhatCannotBeMovedStays) {
    for (Result bad : {Result::NoRoom, Result::Kept, Result::Failed}) {
        Rig r;
        r.sys.images = {"A"};
        r.drives({"A"});
        r.start();
        r.ask("move");
        r.sys.move(bad);
        EXPECT_EQ(r.answer(), "move:left");
        EXPECT_EQ(r.sys.jobs.back(), std::string("close image A ") + toString(bad) + " quiet");
        EXPECT_EQ(r.notice().find("ports_room") != std::string::npos, bad == Result::NoRoom);
        r.drives({"A"});
        EXPECT_TRUE(r.start(kPort));           // not again and again: the next start does it
        EXPECT_EQ(r.sys.jobs.size(), 3u);
        r.drives({});
        r.drives({"A"});                       // or the drive's next time
        EXPECT_EQ(r.sys.jobs.size(), 4u);
        r.sys.move();
        EXPECT_EQ(r.sys.jobs.size(), 6u);
    }
    // Not even opened: nothing is copied.
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    r.sys.end(Result::Damaged);
    EXPECT_EQ(r.answer(), "move:left");
    EXPECT_NE(r.notice().find("ports_damaged"), std::string::npos);
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    // A child that could not be forked.
    Rig fork;
    fork.sys.images = {"A"};
    fork.sys.failStart = true;
    fork.drives({"A"});
    fork.start();
    fork.ask("move");
    EXPECT_EQ(fork.answer(), "move:left");
}

TEST(PortsFolderMove, ALaunchWaitsForIt) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    EXPECT_FALSE(r.start(kPort));
    EXPECT_EQ(r.sys.raised, (std::vector<pid_t>{40}));      // it no longer gives way
    r.svc.clock += kShareAgainMs;
    r.host->tick();
    EXPECT_EQ(r.sys.raised.size(), 2u);
    r.sys.move();
    EXPECT_EQ(r.sys.jobs.back(), "close image A done");
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.answer(), "move:yes");
    // Before D61ports asked, the launch starts it itself.
    Rig early;
    early.sys.plain = true;
    early.drives({"A"});
    early.start();
    EXPECT_FALSE(early.start(kBrowser));
    EXPECT_EQ(early.sys.jobs, (Lines{"open device A"}));
    early.sys.move(Result::NoRoom);
    EXPECT_EQ(early.launch.files, "ok");                    // it starts all the same
    EXPECT_NE(early.notice().find("ports_room"), std::string::npos);
    early.runs(kBrowser);
    early.ask("move");
    EXPECT_EQ(early.answer(), "move:left");
    // And it waits for the files that are being prepared.
    Rig files;
    files.drives({"A"});
    files.start();
    files.ask("files");
    EXPECT_FALSE(files.start(kPort));
    EXPECT_EQ(files.sys.raised.size(), 1u);
    files.sys.end(Result::Failed);
    EXPECT_EQ(files.launch.files, "ok");                    // its own start prepares what is missing
    EXPECT_EQ(files.answer(), "files:none");
}

TEST(PortsFolderMove, NotUnderAPort) {
    Rig r;
    r.sys.plain = true;
    r.start();
    r.runs(kPort);                             // from the plain folder
    r.ask("move");
    r.drives({"A"});
    EXPECT_EQ(r.on(), "");
    EXPECT_TRUE(r.sys.jobs.empty());
    r.ends();
    EXPECT_EQ(r.on(), "A");
    EXPECT_EQ(r.sys.jobs, (Lines{"open device A quiet"}));
}

TEST(PortsFolderMove, TheSetupWizard) {
    Rig r;
    r.svc.store().set(kKeySetup, "1");
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    EXPECT_EQ(r.sys.jobs, (Lines{"open image A"}));         // nothing else runs, and the page waits for it
    r.key(kKeySetup, "0");
    EXPECT_EQ(r.sys.lowered, (std::vector<pid_t>{40}));     // the user is at the home
    r.sys.end(Result::Done);
    EXPECT_EQ(r.sys.jobs.back(), "copy image A quiet");
}

TEST(PortsFolderMove, AnEjectEndsIt) {
    for (int at = 0; at < 3; ++at) {
        Rig r;
        r.sys.images = {"A"};
        r.drives({"A"});
        r.start();
        r.ask("move");
        for (int i = 0; i < at; ++i) r.sys.end(Result::Done);
        const size_t jobs = r.sys.jobs.size();
        EXPECT_EQ(r.host->releaseDrive("A"), "") << at;
        EXPECT_EQ(r.sys.stopped.size(), 1u);
        EXPECT_EQ(r.answer(), "move:left");
        EXPECT_EQ(r.hold(), "");
        r.sys.end(Result::Failed);                          // the child's end comes later
        EXPECT_EQ(r.sys.jobs.size(), jobs) << at;           // no step after it
        r.drives({});
        r.drives({"A"});
        EXPECT_EQ(r.sys.jobs.back(), "open image A quiet");
        EXPECT_EQ(r.sys.jobs.size(), jobs + 1);
    }
    Rig stuck;                                              // a card that hangs, and a launch that waits
    stuck.sys.images = {"A"};
    stuck.drives({"A"});
    stuck.start();
    stuck.ask("move");
    stuck.sys.stops = false;
    EXPECT_NE(stuck.host->releaseDrive("A"), "");
    stuck.sys.stops = true;
    EXPECT_FALSE(stuck.start(kPort));
    EXPECT_NE(stuck.host->releaseDrive("A"), "");
    EXPECT_EQ(stuck.on(), "A");
}

TEST(PortsFolderMove, ACardPulledOut) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    EXPECT_FALSE(r.start(kPort));
    r.drives({});
    EXPECT_EQ(r.sys.stopped.size(), 1u);
    EXPECT_EQ(r.launch.files, "");
    r.sys.end(Result::Failed);
    EXPECT_EQ(r.launch.files, "ok");
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    EXPECT_EQ(r.answer(), "move:none");        // no drive, nothing to move
}

TEST(PortsFolderMove, PowerOff) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    r.key(kKeyShutdown, "1");
    EXPECT_EQ(r.sys.stopped.size(), 1u);       // its mounts would keep the card from being unmounted
    EXPECT_FALSE(r.host->launchOpen());        // and nothing is waited for
    r.sys.end(Result::Done);
    EXPECT_EQ(r.sys.jobs.size(), 1u);
}

TEST(PortsFolderMove, AStepThatHangs) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    r.svc.clock += kStepLimitMs;
    r.host->tick();
    EXPECT_EQ(r.sys.stopped.size(), 1u);
    r.sys.end(Result::Failed);
    EXPECT_EQ(r.answer(), "move:left");
}

TEST(PortsFolderMove, ALaunchCalledOff) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.ask("move");
    EXPECT_FALSE(r.start(kPort));
    r.ends();
    r.sys.move();
    EXPECT_EQ(r.launch.files, "");             // nobody waits any more
    EXPECT_EQ(r.answer(), "move:yes");
}

TEST(PortsFolderMove, ASessionStartedAgainGoesOn) {
    Rig r;
    r.sys.images = {"A"};
    r.sys.bound = "A";
    r.drives({"A"});
    r.svc.store().set(kKeyPrepare, "move");
    r.svc.store().set(syncthing::kHoldKey, "1");
    r.start();
    EXPECT_EQ(r.sys.jobs, (Lines{"open image A quiet"}));
    Rig answered;
    answered.drives({"A"});
    answered.svc.store().set(kKeyPrepare, "files");
    answered.svc.store().set(kKeyPrepared, "files:none");
    answered.svc.store().set(syncthing::kHoldKey, "1");
    answered.start();
    EXPECT_TRUE(answered.sys.jobs.empty());
    EXPECT_EQ(answered.hold(), "");
    answered.sys.images = {"A"};               // later drives still move by themselves
    answered.drives({});
    answered.drives({"A"});
    EXPECT_EQ(answered.sys.jobs.size(), 1u);
}

// ---- Syncthing's daemon ends first ----

TEST(PortsFolderSyncthing, ItsDaemonEndsBeforeTheMove) {
    Rig r;
    r.sys.images = {"A"};
    r.sys.plain = true;
    r.drives({"A"});
    r.start();
    r.syncthingRuns();
    r.ask("move");
    EXPECT_EQ(r.hold(), "1");
    r.pass(1000);
    EXPECT_TRUE(r.sys.jobs.empty());
    r.syncthingHeld();
    EXPECT_EQ(r.sys.jobs.size(), 1u);
    r.sys.move();
    EXPECT_EQ(r.hold(), "1");                  // one more to come
    r.sys.move();
    EXPECT_EQ(r.hold(), "");
    r.syncthingRuns();
    r.ask("files");                            // whole files, one by one: it may run
    EXPECT_EQ(r.sys.jobs.back(), "files quiet");
    EXPECT_EQ(r.hold(), "");
}

TEST(PortsFolderSyncthing, ADaemonThatDoesNotEnd) {
    Rig r;
    r.sys.images = {"A"};
    r.drives({"A"});
    r.start();
    r.syncthingRuns();
    r.ask("move");
    EXPECT_FALSE(r.start(kPort));
    r.pass(kStillWaitMs);
    EXPECT_TRUE(r.sys.jobs.empty());
    EXPECT_EQ(r.launch.files, "ok");           // the port starts, without what is in the image
    EXPECT_EQ(r.answer(), "move:left");
    EXPECT_EQ(r.hold(), "");
    // An eject while it ends.
    Rig eject;
    eject.sys.images = {"A"};
    eject.drives({"A"});
    eject.start();
    eject.syncthingRuns();
    eject.ask("move");
    EXPECT_EQ(eject.host->releaseDrive("A"), "");
    EXPECT_EQ(eject.hold(), "");
    eject.syncthingHeld();
    EXPECT_TRUE(eject.sys.jobs.empty());
}

// ---- The folders themselves ----------------------------------------------------------------------

struct Real : ::testing::Test {
    Real() : dir(tempDir()) {}
    ~Real() override { removeTree(dir); }
    std::string p(const std::string& name) const { return dir + "/" + name; }
    void folder(const std::string& name) {
        ASSERT_EQ(mkdir(p(name).c_str(), 0755), 0) << name;
        ASSERT_EQ(geteuid() == 0 ? lchown(p(name).c_str(), 1000, 1000) : 0, 0) << name;   // nano's, as on a drive
    }
    void file(const std::string& name) {
        const int fd = open(p(name).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0755);
        ASSERT_GE(fd, 0) << name;
        close(fd);
    }
    // Which folder openPortsFolder finds: its name under the drive, "" for none.
    std::string finds(bool make) {
        const int fd = openPortsFolder(p("d"), make);
        if (fd < 0) return "";
        std::string found = "?";
        for (const char* name : {"d/ROMs/ports", "d/ports"}) {
            if (isFolder(fd, p(name))) found = name + 2;
        }
        close(fd);
        return found;
    }
    std::string dir;
};

TEST_F(Real, TheFolderOnADrive) {
    folder("d");
    EXPECT_EQ(finds(false), "");
    EXPECT_NE(access(p("d/ROMs").c_str(), F_OK), 0);        // only looked at
    folder("d/ports");
    EXPECT_EQ(finds(false), "");                            // an empty one is no other system's
    file("d/ports/Game.sh");
    EXPECT_EQ(finds(false), "ports");
    EXPECT_TRUE(hasScripts(p("d")));
    EXPECT_EQ(finds(true), "ports");
    folder("d/ROMs");
    EXPECT_EQ(finds(true), "ports");
    folder("d/ROMs/ports");
    EXPECT_EQ(finds(false), "ports");                       // the user's empty folder does not hide them
    EXPECT_TRUE(hasScripts(p("d")));
    ASSERT_EQ(unlink(p("d/ports/Game.sh").c_str()), 0);
    EXPECT_EQ(finds(false), "ROMs/ports");
    EXPECT_FALSE(hasScripts(p("d")));
    file("d/ROMs/ports/.hidden.sh");
    file("d/ROMs/ports/.sh");
    file("d/ROMs/ports/readme.txt");
    EXPECT_FALSE(hasScripts(p("d")));
    file("d/ROMs/ports/A.sh");
    EXPECT_TRUE(hasScripts(p("d")));
    file("d/ports/Game.sh");
    EXPECT_EQ(finds(false), "ROMs/ports");
}

TEST_F(Real, TheFolderIsMade) {
    folder("d");
    EXPECT_EQ(finds(true), "ROMs/ports");
    struct stat st;
    ASSERT_EQ(stat(p("d/ROMs/ports").c_str(), &st), 0);
    if (geteuid() == 0) {
        EXPECT_EQ(st.st_uid, 1000u);
        EXPECT_EQ(geteuid(), 0u);
    }
}

TEST_F(Real, NoLinkIsFollowedAndNoFileReplaced) {
    folder("outside");
    folder("outside/ports");
    file("outside/ports/Game.sh");
    folder("d");
    ASSERT_EQ(symlink(p("outside").c_str(), p("d/ROMs").c_str()), 0);
    EXPECT_EQ(finds(true), "");
    EXPECT_FALSE(hasScripts(p("d")));
    ASSERT_EQ(unlink(p("d/ROMs").c_str()), 0);
    folder("d/ROMs");
    ASSERT_EQ(symlink(p("outside/ports").c_str(), p("d/ROMs/ports").c_str()), 0);
    EXPECT_EQ(finds(true), "");
    ASSERT_EQ(unlink(p("d/ROMs/ports").c_str()), 0);
    file("d/ROMs/ports");
    EXPECT_EQ(finds(true), "");
    EXPECT_EQ(access(p("d/ROMs/ports").c_str(), F_OK), 0);
}

TEST_F(Real, AFolderMadeAgainIsAnother) {
    folder("d");
    folder("e");
    const int fd = openPortsFolder(p("d"), true);
    ASSERT_GE(fd, 0);
    EXPECT_TRUE(isFolder(fd, p("d/ROMs/ports")));
    EXPECT_FALSE(isFolder(fd, p("e")));
    EXPECT_FALSE(isFolder(fd, p("none")));
    close(fd);
}

TEST_F(Real, EmptyingFollowsNoLink) {
    folder("d");
    folder("d/a");
    file("d/a/f");
    file("d/.hidden");
    folder("outside");
    file("outside/f");
    ASSERT_EQ(symlink(p("outside").c_str(), p("d/a/link").c_str()), 0);
    EXPECT_TRUE(hasContents(p("d")));
    EXPECT_EQ(emptyFolder(p("d")), 0);
    EXPECT_FALSE(hasContents(p("d")));
    EXPECT_EQ(access(p("outside/f").c_str(), F_OK), 0);
    ASSERT_EQ(symlink(p("outside").c_str(), p("link").c_str()), 0);
    EXPECT_NE(emptyFolder(p("link")), 0);
    EXPECT_FALSE(hasContents(p("none")));
}

// What needs root and mounts, in a namespace of its own: the test's result is the child's.
using Check = std::function<void(bool, int)>;
void inNamespace(const std::function<void(const Check&)>& test) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const Check check = [](bool ok, int code) {
            if (!ok) {
                fprintf(stderr, "step %d: %s\n", code, strerror(errno));
                _exit(code);
            }
        };
        check(unshare(CLONE_NEWNS) == 0 && mount("", "/", nullptr, MS_REC | MS_PRIVATE, nullptr) == 0, 1);
        test(check);
        _exit(0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_EQ(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0);
}

TEST_F(Real, TheMounts) {
    if (geteuid() != 0) GTEST_SKIP() << "needs root";
    inNamespace([this](const Check& check) {
        for (const char* d : {"data", "scratch", "at", "drive"}) check(mkdir(p(d).c_str(), 0755) == 0, 2);
        check(mount("tmpfs", p("drive").c_str(), "tmpfs", 0, nullptr) == 0, 3);
        check(mkdir(p("data/ports").c_str(), 0755) == 0 && mkdir(p("data/ports/old").c_str(), 0755) == 0, 4);
        const int fd = openPortsFolder(p("drive"), true);
        check(fd >= 0 && bindFolder(fd, p("data/ports")) == 0, 5);
        check(isFolder(fd, p("data/ports")), 6);
        // No program runs from it, and no link is followed.
        std::string script = p("data/ports/x.sh");
        const int f = open(script.c_str(), O_WRONLY | O_CREAT, 0755);
        check(f >= 0 && write(f, "#!/bin/sh\n", 10) == 10 && close(f) == 0, 7);
        check(access(script.c_str(), X_OK) != 0, 8);
        // But from a launch's own view (CU-PORTS-FOLDERS-3), and only there.
        thimsy::session::ViewSys& sys = thimsy::session::realViewSys();
        int from = -1, tree = -1;
        check(mkdir(p("launch").c_str(), 0755) == 0 && sys.openFolder(p("data/ports"), &from) == 0, 30);
        check(sys.cloneTree(from, false, &tree) == 0, 31);
        check(sys.setTree(tree, -1, MS_NOSUID | MS_NODEV | thimsy::session::kMayExec, false) == 0, 32);
        check(sys.attach(tree, p("launch")) == 0 && system((p("launch") + "/x.sh").c_str()) == 0, 33);
        check(access(script.c_str(), X_OK) != 0 && detachFolder(p("launch")) == 0, 34);
        sys.closeFd(tree);
        sys.closeFd(from);
        check(symlink("x.sh", p("data/ports/link").c_str()) == 0 && open(p("data/ports/link").c_str(), O_RDONLY) < 0, 9);
        // The folder under it, and only that one.
        check(bindUnder(p("data"), "ports", p("scratch"), p("at")) == 0, 10);
        check(hasContents(p("at/")) && access(p("at/old").c_str(), F_OK) == 0 && access(p("at/x.sh").c_str(), F_OK) != 0, 11);
        check(!hasContents(p("scratch")), 12);
        check(emptyFolder(p("at")) == 0 && access(p("data/ports/x.sh").c_str(), F_OK) == 0, 13);
        check(unbindFolder(p("at"), 0) == 0, 14);
        // Deleted and made again: another folder.
        const int busy = open(script.c_str(), O_RDONLY);
        check(unlink(p("drive/ROMs/ports/link").c_str()) == 0 && unlink(p("drive/ROMs/ports/x.sh").c_str()) == 0 &&
                  rmdir(p("drive/ROMs/ports").c_str()) == 0, 15);
        const int again = openPortsFolder(p("drive"), true);
        check(again >= 0 && !isFolder(again, p("data/ports")), 16);
        check(unbindFolder(p("data/ports"), 60) == EBUSY, 17);
        check(detachFolder(p("data/ports")) == 0 && !hasContents(p("data/ports")), 18);
        check(unbindFolder(p("data/ports"), 0) == 0 && detachFolder(p("data/ports")) == 0, 19);
        check(busy >= 0, 20);
    });
}

// An older system's image and folder, at the device's own paths: only where there is a /storage, as in a chroot.
TEST_F(Real, WhatAnOlderSystemLeft) {
    struct stat st;
    if (geteuid() != 0 || access("/dev/loop-control", W_OK) != 0 || stat(kDataDir, &st) != 0) {
        GTEST_SKIP() << "needs root, a loop device and a /storage";
    }
    inNamespace([this](const Check& check) {
        const auto sh = [](const std::string& c) { return system(c.c_str()) == 0; };
        check(mount("tmpfs", kDataDir, "tmpfs", 0, nullptr) == 0, 2);
        check(sh("mkdir -p /storage/A/Thimsy /storage/ports/plain /storage/.ports-moved-1/x " + p("tree/game") +
                 " && echo save > " + p("tree/game/save") + " && ln -s /etc/passwd " + p("tree/link") +
                 " && chown -R 1000:1000 /storage/A && truncate -s 64M " + kImg + " && mke2fs -q -t ext4 -d " + p("tree") + " " + kImg), 3);
        const auto io = makeRealMoveIo([](const std::string& n) { return n; },
                                       [](const std::string& l) { fprintf(stderr, "%s\n", l.c_str()); }, "/dev/null");
        const Drive d = drive("A");
        const std::string at = kImageAt;
        const auto left = [&] { return sh("[ -d " + at + "/lost+found ] && rmdir " + at + "/lost+found 2>/dev/null"); };
        check(openSource(*io, Source::Image, d) == Result::Done, 4);
        check(access((at + "/game/save").c_str(), R_OK) == 0 && !left(), 5);              // read-only
        check(open((at + "/link").c_str(), O_RDONLY) < 0, 6);
        // Killed there, and begun again.
        check(openSource(*io, Source::Image, d) == Result::Done, 7);
        const int busy = open((at + "/game/save").c_str(), O_RDONLY);
        check(busy >= 0 && closeSource(*io, Source::Image, d, Result::Done) == Result::Failed, 8);
        check(access(kImg.c_str(), F_OK) == 0, 9);                                        // not deleted while in use
        close(busy);
        check(closeSource(*io, Source::Image, d, Result::NoRoom) == Result::NoRoom && access(kImg.c_str(), F_OK) == 0, 10);
        check(openSource(*io, Source::Image, d) == Result::Done, 11);
        check(closeSource(*io, Source::Image, d, Result::Done) == Result::Done, 12);
        check(access(kImg.c_str(), F_OK) != 0 && access("/storage/.ports-moved-1", F_OK) != 0, 13);
        check(!hasContents(kImageAt), 14);
        // The device's folder, under the drive's.
        const int fd = openPortsFolder("/storage/A", true);
        check(fd >= 0 && bindFolder(fd, kPortsDir) == 0 && mkdir("/storage/ports/new", 0755) == 0, 15);
        check(openSource(*io, Source::Plain, d) == Result::Done, 16);
        check(access((std::string(kPlainAt) + "/plain").c_str(), F_OK) == 0, 17);
        check(closeSource(*io, Source::Plain, d, Result::Done) == Result::Done, 18);
        check(access("/storage/ports/new", F_OK) == 0 && detachFolder(kPortsDir) == 0, 19);
        check(!hasContents(kPortsDir), 20);
        // Not an ext4 image.
        check(sh("mkdir -p /storage/A/Thimsy && truncate -s 1M " + kImg), 21);
        check(openSource(*io, Source::Image, d) == Result::Damaged && access(kImg.c_str(), F_OK) == 0, 22);
    });
}

}  // namespace
