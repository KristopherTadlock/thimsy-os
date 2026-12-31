// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The io layer's parts that need no root: sysfs reads over a fake tree, input capabilities, the
// fake key FIFOs, the text uevent format, mount option splitting, and spawning.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/Evdev.h"
#include "io/Mounter.h"
#include "io/Netlink.h"
#include "io/Proc.h"
#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

class Tree {
 public:
    Tree() {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-session-test-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data())) root_ = buf.data();
    }
    ~Tree() {
        if (!root_.empty()) removeTree(root_);
    }
    const std::string& root() const { return root_; }
    void file(const std::string& rel, const std::string& text) {
        std::string p = root_ + rel;
        makeDirs(p.substr(0, p.rfind('/')));
        writeFileAtomic(p, text, {0644, false});
    }
    void link(const std::string& rel, const std::string& target) {
        std::string p = root_ + rel;
        makeDirs(p.substr(0, p.rfind('/')));
        EXPECT_EQ(symlink(target.c_str(), p.c_str()), 0);
    }
    // A disk the way sysfs shows it: /sys/devices/<parent>/block/<disk>/<parts>, class links, and
    // the device's type file when given.
    void disk(const std::string& parent, const std::string& disk, const std::string& type,
              const std::vector<std::pair<int, std::string>>& parts) {
        std::string dir = "/sys/devices/" + parent + "/block/" + disk;
        file(dir + "/dev", "179:0\n");
        file(dir + "/size", "62333952\n");
        file(dir + "/ro", "0\n");
        file(dir + "/uevent", "MAJOR=179\nMINOR=0\nDEVNAME=" + disk + "\nDEVTYPE=disk\n");
        if (!type.empty()) {
            file("/sys/devices/" + parent + "/type", type + "\n");
            link(dir + "/device", "../..");
        }
        link("/sys/class/block/" + disk, root_ + dir);
        for (const auto& p : parts) {
            std::string name = disk + (isdigit(static_cast<unsigned char>(disk.back())) ? "p" : "") + std::to_string(p.first);
            std::string pd = dir + "/" + name;
            file(pd + "/dev", "179:" + std::to_string(p.first) + "\n");
            file(pd + "/partition", std::to_string(p.first) + "\n");
            file(pd + "/start", std::to_string(2048 * p.first) + "\n");
            file(pd + "/size", "2048000\n");
            file(pd + "/ro", "0\n");
            file(pd + "/uevent", "DEVNAME=" + name + "\nDEVTYPE=partition\nPARTN=" + std::to_string(p.first) +
                                     "\nPARTNAME=" + p.second + "\nPARTUUID=1a2b3c4d-0" +
                                     std::to_string(p.first % 10) + "\n");
            link("/sys/class/block/" + name, root_ + pd);
        }
    }

 private:
    std::string root_;
};

}  // namespace

TEST(Sysfs, BlockDevicesAsTheKernelShowsThem) {
    Tree t;
    t.disk("platform/fe2b0000.mmc/mmc_host/mmc0/mmc0:0001", "mmcblk0", "MMC", {{1, "boot"}, {17, "userdata"}});
    t.disk("platform/fe2c0000.mmc/mmc_host/mmc1/mmc1:aaaa", "mmcblk1", "SD", {{4, "data"}, {5, "games"}});
    t.disk("platform/usb/1-1/1-1:1.0/host0/target0:0:0/0:0:0:0", "sda", "", {});
    Sysfs s(t.root());
    std::vector<std::string> names = s.blockNames();
    ASSERT_EQ(names.size(), 7u);
    EXPECT_EQ(s.diskOf("mmcblk1p5"), "mmcblk1");
    EXPECT_EQ(s.diskOf("mmcblk1"), "mmcblk1");
    EXPECT_TRUE(s.isEmmc("mmcblk0"));
    EXPECT_FALSE(s.isEmmc("mmcblk1"));
    EXPECT_EQ(s.emmcDisks(), std::vector<std::string>{"mmcblk0"});

    BlockDev d;
    ASSERT_TRUE(s.blockDev("mmcblk1p5", &d));
    EXPECT_TRUE(d.partition);
    EXPECT_EQ(d.disk, "mmcblk1");
    EXPECT_EQ(d.partn, 5);
    EXPECT_EQ(d.partName, "games");
    EXPECT_EQ(d.partUuid, "1a2b3c4d-05");
    EXPECT_EQ(d.sizeBytes, 2048000ull * 512);
    EXPECT_EQ(d.startSector, 2048u * 5);
    EXPECT_FALSE(d.emmc);
    EXPECT_EQ(d.kind, "sd");
    ASSERT_TRUE(s.blockDev("mmcblk0p17", &d));
    EXPECT_TRUE(d.emmc);
    ASSERT_TRUE(s.blockDev("mmcblk1", &d));
    EXPECT_TRUE(d.diskHasPartitions);
    ASSERT_TRUE(s.blockDev("sda", &d));
    EXPECT_FALSE(d.diskHasPartitions);
    EXPECT_EQ(d.partUuid, "");   // no such key
    EXPECT_EQ(d.kind, "usb");
    EXPECT_FALSE(s.blockDev("nope", &d));
}

TEST(Sysfs, PartitionsNestedInTheDiskDirectory) {
    // The layout G2e's shell tests use: no links, partitions inside the disk's class directory.
    Tree t;
    t.file("/sys/class/block/mmcblk1/dev", "179:0\n");
    t.file("/sys/class/block/mmcblk1/mmcblk1p5/partition", "5\n");
    t.file("/sys/class/block/mmcblk1p5/partition", "5\n");
    Sysfs s(t.root());
    EXPECT_EQ(s.diskOf("mmcblk1p5"), "mmcblk1");
}

TEST(Sysfs, FilesAndBacklight) {
    Tree t;
    t.file("/sys/class/backlight/backlight/brightness", "120\n");
    t.file("/sys/class/backlight/backlight/max_brightness", "255\n");
    Sysfs s(t.root());
    EXPECT_EQ(s.backlight(), "/sys/class/backlight/backlight");
    EXPECT_EQ(s.backlights(), std::vector<std::string>({"/sys/class/backlight/backlight"}));
    // A second panel's (the RG DS's "backlight1"): every one, by name.
    t.file("/sys/class/backlight/backlight1/brightness", "40\n");
    EXPECT_EQ(s.backlights(),
              std::vector<std::string>({"/sys/class/backlight/backlight", "/sys/class/backlight/backlight1"}));
    EXPECT_EQ(s.backlight(), "/sys/class/backlight/backlight");
    EXPECT_TRUE(Sysfs(t.root() + "/none").backlights().empty());
    ASSERT_TRUE(s.write("/sys/class/backlight/backlight/brightness", "7"));
    std::string v;
    ASSERT_TRUE(s.readLine("/sys/class/backlight/backlight/brightness", &v));
    EXPECT_EQ(v, "7");
    EXPECT_FALSE(s.write("/sys/nope/file", "1"));
    int64_t n = 0;
    EXPECT_TRUE(parseInt64("-42", &n));
    EXPECT_EQ(n, -42);
    EXPECT_FALSE(parseInt64("4x", &n));
}

TEST(Evdev, CapabilityBitmaps) {
    // A gpio-keys power button: KEY_POWER (116) in the lowest word.
    EXPECT_TRUE(capabilityHas("10000000000000 0", KEY_POWER));
    EXPECT_FALSE(capabilityHas("10000000000000 0", KEY_VOLUMEUP));
    EXPECT_TRUE(capabilityHas("1", SW_LID));
    EXPECT_FALSE(capabilityHas("", SW_LID));
    // BTN_SOUTH (0x130 = 304) is in the fifth 64-bit word from the end.
    EXPECT_TRUE(capabilityHas("1000000000000 0 0 0 0", BTN_SOUTH));
    EXPECT_FALSE(capabilityHas("10000 0 0 0 0", BTN_SOUTH));
}

TEST(Evdev, FakeNodesCarryTextEvents) {
    Tree t;
    t.file("/sys/class/input/event0/device/name", "rk805 pwrkey\n");
    t.file("/sys/class/input/event0/device/capabilities/key", "10000000000000 0\n");
    t.file("/sys/class/input/event1/device/name", "Thimsy Gamepad\n");
    t.file("/sys/class/input/event1/device/capabilities/key", "7fff000000000000 0 0 0 0\n");
    t.file("/sys/class/input/event2/device/name", "Goodix Capacitive TouchScreen\n");
    t.file("/sys/class/input/event2/device/capabilities/key", "400 0 0 0 0 0\n");
    t.file("/sys/class/input/event3/device/name", "gpio-keys-control\n");
    t.file("/sys/class/input/event3/device/capabilities/key", "ffff000000000000 0 0 1c000000000000 0\n");
    makeDirs(t.root() + "/dev/input");
    for (const char* n : {"event0", "event1", "event2", "event3"}) {
        ASSERT_EQ(mkfifo((t.root() + "/dev/input/" + n).c_str(), 0600), 0);
    }
    Sysfs s(t.root());
    Evdev ev(s, true);
    EXPECT_TRUE(ev.scan());
    // The power key only: not touch, not the pad's source, and not the Thimsy pad (padd's; the
    // session's quit combo there went with STAGE-2, W40-D1).
    ASSERT_EQ(ev.fds().size(), 1u);
    EXPECT_FALSE(ev.scan());

    int w = open((t.root() + "/dev/input/event0").c_str(), O_WRONLY | O_NONBLOCK);
    ASSERT_GE(w, 0);
    std::string text = "KEY_POWER 1 0\nKEY_POWER 0 3100\nbogus line\nKEY_VOLUMEUP 1\n";
    ASSERT_EQ(write(w, text.data(), text.size()), static_cast<ssize_t>(text.size()));
    close(w);
    std::vector<KeyEvent> out;
    int powerFd = -1;
    for (int fd : ev.fds()) {
        if (ev.nameOf(fd).find("pwrkey") != std::string::npos) powerFd = fd;
    }
    ASSERT_GE(powerFd, 0);
    EXPECT_TRUE(ev.hasPower(powerFd));
    ASSERT_TRUE(ev.read(powerFd, 50000, &out));
    ASSERT_EQ(out.size(), 3u);
    EXPECT_EQ(out[0].code, KEY_POWER);
    EXPECT_EQ(out[0].value, 1);
    EXPECT_EQ(out[0].time, 50000);
    EXPECT_EQ(out[1].time, 53100);
    EXPECT_EQ(out[2].code, KEY_VOLUMEUP);
    EXPECT_EQ(out[2].time, 50000);

    unlink((t.root() + "/dev/input/event0").c_str());
    EXPECT_TRUE(ev.scan());
    EXPECT_TRUE(ev.fds().empty());
}

TEST(Evdev, ADeviceThatMayNotBeReadIsNotOpened) {
    // A port's device with a power key (core/InputNodes.h): not opened, dropped if it becomes one,
    // and Thimsy Keys beside it stays.
    Tree t;
    for (const char* n : {"event0", "event1"}) {
        t.file(std::string("/sys/class/input/") + n + "/device/name", "keys\n");
        t.file(std::string("/sys/class/input/") + n + "/device/capabilities/key", "10000000000000 0\n");
    }
    makeDirs(t.root() + "/dev/input");
    for (const char* n : {"event0", "event1"}) {
        ASSERT_EQ(mkfifo((t.root() + "/dev/input/" + n).c_str(), 0600), 0);
    }
    Sysfs s(t.root());
    Evdev ev(s, true);
    std::string refused = "event1";
    ev.setReadable([&refused](const std::string& node) { return node != refused; });
    EXPECT_TRUE(ev.scan());
    ASSERT_EQ(ev.fds().size(), 1u);
    refused = "";
    EXPECT_TRUE(ev.scan());
    EXPECT_EQ(ev.fds().size(), 2u);
    refused = "event0";
    EXPECT_TRUE(ev.scan());
    EXPECT_EQ(ev.fds().size(), 1u);
}

TEST(Netlink, TextUevents) {
    std::string buf =
        "add@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5\nACTION=add\nSUBSYSTEM=block\nDEVNAME=mmcblk1p5\n"
        "DEVTYPE=partition\nPARTN=5\nPARTNAME=games\n\n"
        "change@/devices/x\nSUBSYSTEM=block\n\n"
        "garbage without header\n\n"
        "remove@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5\nSUBSYSTEM=block\nDEVNAME=mmcblk1p5";
    std::vector<Uevent> out;
    parseTextUevents(&buf, &out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].action, "add");
    EXPECT_EQ(out[0].devname, "mmcblk1p5");
    EXPECT_EQ(out[0].get("PARTNAME"), "games");
    EXPECT_EQ(out[1].action, "change");
    EXPECT_FALSE(buf.empty());  // the unfinished remove waits for its blank line
    parseTextUevents(&buf, &out, true);
    ASSERT_EQ(out.size(), 3u);
    EXPECT_EQ(out[2].action, "remove");
    EXPECT_TRUE(buf.empty());
}

TEST(Mounter, OptionsSplitIntoFlagsAndData) {
    unsigned long flags = 0;
    std::string data;
    splitMountOptions("utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush", &flags, &data);
    EXPECT_EQ(flags, static_cast<unsigned long>(MS_DIRSYNC | MS_NOATIME | MS_NODEV | MS_NOSUID | MS_NOEXEC));
    EXPECT_EQ(data, "utf8,shortname=mixed,flush");
    splitMountOptions("ro,rw,dirsync", &flags, &data);
    EXPECT_EQ(flags, static_cast<unsigned long>(MS_RDONLY | MS_DIRSYNC));
    EXPECT_EQ(data, "");
    // A flag of mount(2) and no word for the file system, which would refuse the drive for it.
    splitMountOptions("noatime,nosymfollow", &flags, &data);
    EXPECT_EQ(flags, static_cast<unsigned long>(MS_NOATIME) | 256ul);
    EXPECT_EQ(data, "");
}

// Which class: mq-deadline tells only those apart.
TEST(Proc, DiskPriorities) {
    const auto classOf = [](bool idle, bool last) {
        SpawnSpec s;
        s.argv = {"true"};
        s.ioprioIdle = idle;
        s.ioprioLast = last;
        s.preExec = [](std::string*) -> bool { _exit(static_cast<int>(syscall(SYS_ioprio_get, 1, 0)) >> 13); };
        return runWait(s, 5000);
    };
    EXPECT_EQ(classOf(true, false), 2);
    EXPECT_EQ(classOf(false, true), 3);
    EXPECT_NE(classOf(false, false), 3);
}

TEST(Proc, SpawnWaitAndPidFiles) {
    Tree t;
    SpawnSpec s;
    s.argv = {"sh", "-c", "echo \"$THIMSY_X\"; exit 3"};
    s.env = {"THIMSY_X=hello"};
    s.logFile = t.root() + "/out.log";
    EXPECT_EQ(runWait(s, 5000), 3);
    std::string text;
    ASSERT_TRUE(readFile(t.root() + "/out.log", &text));
    EXPECT_EQ(text, "hello\n");
    // The child gets the log and /dev/null on 0-2 only: no stray copies above 2 (cxx-correctness-3).
    SpawnSpec fds;
    fds.argv = {"sh", "-c", "for f in /proc/$$/fd/*; do n=${f##*/}; [ \"$n\" -gt 2 ] && readlink \"$f\"; done; true"};
    fds.logFile = t.root() + "/fds.log";
    EXPECT_EQ(runWait(fds, 5000), 0);
    ASSERT_TRUE(readFile(t.root() + "/fds.log", &text));
    EXPECT_EQ(text.find("fds.log"), std::string::npos) << text;
    EXPECT_EQ(text.find("/dev/null"), std::string::npos) << text;
    SpawnSpec missing;
    missing.argv = {t.root() + "/no-such-program"};
    EXPECT_EQ(runWait(missing, 5000), 127);
    SpawnSpec refused;
    refused.argv = {"true"};
    refused.preExec = [](std::string* err) {
        *err = "no";
        return false;
    };
    EXPECT_EQ(runWait(refused, 5000), 126);
    SpawnSpec slow;
    slow.argv = {"sleep", "10"};
    EXPECT_EQ(runWait(slow, 100), 128 + 9);

    t.file("/p.pid", "1234\n");
    EXPECT_EQ(readPidFile(t.root() + "/p.pid"), 1234);
    EXPECT_EQ(readPidFile(t.root() + "/none.pid"), 0);
    EXPECT_TRUE(alive(getpid()));
    EXPECT_FALSE(alive(0));
    EXPECT_NE(cmdline(getpid()).find("io_test"), std::string::npos);
    uid_t uid = 12345;
    EXPECT_TRUE(processUid(getpid(), &uid));
    EXPECT_EQ(uid, getuid());
    EXPECT_FALSE(processUid(0, &uid));
}

// The kernel shares a core between sessions before it looks at nice (thimsy/session_weight.h).
TEST(Proc, ANicedChildsSessionIsNicedToo) {
    Tree t;
    const std::string file = "/proc/self/autogroup";
    const auto after = [&](const SpawnSpec& s) {
        t.file(file, "-");
        EXPECT_EQ(runWait(s, 5000), 0);
        std::string text;
        EXPECT_TRUE(readFile(t.root() + file, &text));
        return text;
    };
    SpawnSpec s;
    s.argv = {"sh", "-c", "test -s \"$W\""};   // it is there before the program runs
    s.env = {"W=" + t.root() + file};
    s.procRoot = t.root();
    EXPECT_EQ(after(s), "-");   // not niced: the usual share, and no write
    s.nice = 10;
    EXPECT_EQ(after(s), "10");
    s.sessionNice = 19;
    EXPECT_EQ(after(s), "19");
    s.newSession = false;       // its parent's session, which is not its to change
    EXPECT_EQ(after(s), "-");
    // Before preExec, which drops the rights that spare it the kernel's limit of one write in 100 ms.
    s.newSession = true;
    const std::string path = t.root() + file;
    s.preExec = [path](std::string* err) {
        std::string text;
        *err = "not yet";
        return readFile(path, &text) && text == "19";
    };
    EXPECT_EQ(after(s), "19");
    s.preExec = nullptr;
    s.procRoot = t.root() + "/none";   // a kernel without it: the program runs all the same
    EXPECT_EQ(after(s), "-");
}

TEST(Proc, TheSessionOfAChildThatRuns) {
    Tree t;
    SpawnSpec s;
    s.argv = {"sleep", "60"};
    s.nice = 10;
    s.procRoot = t.root();
    const pid_t pid = spawn(s);
    ASSERT_GT(pid, 0);
    for (int i = 0; i < 500 && getsid(pid) != pid; ++i) usleep(10000);
    const std::string file = "/proc/" + std::to_string(pid) + "/autogroup";
    EXPECT_FALSE(setSessionNice(pid, 19, t.root()));   // no such file
    t.file(file, "");
    EXPECT_TRUE(setSessionNice(pid, 19, t.root()));
    std::string text;
    ASSERT_TRUE(readFile(t.root() + file, &text));
    EXPECT_EQ(text, "19");
    kill(pid, SIGKILL);
    int st = 0;
    ASSERT_TRUE(waitChild(pid, 5000, &st));
    EXPECT_FALSE(setSessionNice(pid, 0, t.root()));    // it has gone
    EXPECT_FALSE(setSessionNice(0, 0, t.root()));
    // One that is still in this program's session: a write would change this program's own share.
    s.newSession = false;
    s.nice = 0;
    const pid_t inOurs = spawn(s);
    ASSERT_GT(inOurs, 0);
    t.file("/proc/" + std::to_string(inOurs) + "/autogroup", "");
    EXPECT_FALSE(setSessionNice(inOurs, 19, t.root()));
    kill(inOurs, SIGKILL);
    ASSERT_TRUE(waitChild(inOurs, 5000, &st));
}

// A child that does not end (stuck in a driver after a bad resume) is given up on, not waited for:
// runWait's own last wait, after its SIGKILL, is this one.
TEST(Proc, AChildThatDoesNotEndIsLeftToTheReaper) {
    SpawnSpec s;
    s.argv = {"sleep", "60"};
    const pid_t pid = spawn(s);
    ASSERT_GT(pid, 0);
    int st = 0;
    EXPECT_FALSE(waitChild(pid, 50, &st));
    EXPECT_TRUE(alive(pid));
    kill(pid, SIGKILL);
    ASSERT_TRUE(waitChild(pid, 5000, &st));   // still ours to collect
    EXPECT_TRUE(WIFSIGNALED(st));
    EXPECT_TRUE(waitChild(pid, 5000, &st));   // gone: no wait at all
    EXPECT_EQ(st, -1);
}

// CU-SHUTDOWN-12: the end of a child wakes the wait; it does not look again and again. A look every
// 5 ms would sleep about 60 times here.
TEST(Proc, AChildsEndIsNoticedWithoutLooking) {
    const int have = pidfdOpen(getpid());
    if (have < 0) GTEST_SKIP() << "no pidfd here";
    close(have);
    SpawnSpec s;
    s.argv = {"sleep", "0.3"};
    const pid_t pid = spawn(s);
    ASSERT_GT(pid, 0);
    struct rusage before, after;
    getrusage(RUSAGE_THREAD, &before);
    int st = -2;
    ASSERT_TRUE(waitChild(pid, 5000, &st));
    getrusage(RUSAGE_THREAD, &after);
    EXPECT_TRUE(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    EXPECT_LT(after.ru_nvcsw - before.ru_nvcsw, 20);
    // The limit holds for one that catches SIGTERM and stays, as a Nano that hangs.
    s.argv = {"sh", "-c", "trap '' TERM; exec sleep 60"};
    const pid_t stays = spawn(s);
    ASSERT_GT(stays, 0);
    usleep(300000);
    kill(-stays, SIGTERM);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    EXPECT_FALSE(waitChild(stays, 300, &st));
    clock_gettime(CLOCK_MONOTONIC, &b);
    EXPECT_GE((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000, 300);
    kill(-stays, SIGKILL);
    EXPECT_TRUE(waitChild(stays, -1, &st));   // no limit
    EXPECT_TRUE(WIFSIGNALED(st));
}

TEST(Proc, ATimeoutIsSaid) {
    SpawnSpec s;
    s.argv = {"sleep", "60"};
    std::string err;
    EXPECT_EQ(runWait(s, 50, &err), 128 + 9);
    EXPECT_EQ(err, "timed out");
}

TEST(Proc, TheLastLineOfALog) {
    Tree t;
    EXPECT_EQ(lastLogLine(t.root() + "/none"), "");
    t.file("/empty", "\n \n");
    EXPECT_EQ(lastLogLine(t.root() + "/empty"), "");
    t.file("/one", "only\n");
    EXPECT_EQ(lastLogLine(t.root() + "/one"), "only");
    t.file("/log", "[uMTPrd - Info] Version\n[uMTPrd - Error] mq_open error 22 (Invalid argument)\n\n");
    EXPECT_EQ(lastLogLine(t.root() + "/log"), "[uMTPrd - Error] mq_open error 22 (Invalid argument)");
    t.file("/long", std::string(10000, 'x') + "\nlast\tone\n");   // only the end is read
    EXPECT_EQ(lastLogLine(t.root() + "/long"), "last one");
    t.file("/wide", std::string(10000, 'x'));
    EXPECT_EQ(lastLogLine(t.root() + "/wide").size(), 300u);
}

// What one launch wrote to game.log, which many launches share.
TEST(Proc, LogSince) {
    Tree t;
    const std::string log = t.root() + "/log";
    EXPECT_EQ(logSize(log), 0);
    EXPECT_EQ(logSince(log, 0, 100), "");
    t.file("/log", "before\n");
    const off_t at = logSize(log);
    EXPECT_EQ(at, 7);
    EXPECT_EQ(logSince(log, at, 100), "");
    t.file("/log", "before\nafter\n");
    EXPECT_EQ(logSince(log, at, 100), "after\n");
    EXPECT_EQ(logSince(log, at, 3), "er\n");
    t.file("/log", "new\n");   // started anew meanwhile
    EXPECT_EQ(logSince(log, at, 100), "new\n");
    t.link("/linked", log);
    EXPECT_EQ(logSize(t.root() + "/linked"), 0);
    EXPECT_EQ(logSince(t.root() + "/linked", 0, 100), "");
}

// SpawnSpec::logMustExist (Nano's nano.log and the direct path's game.log, in nano's own folder):
// the child opens the log without O_CREAT, so a name removed after the session gave it is never
// made again by root. The output goes to /dev/null instead; a log that is there is appended to.
TEST(Proc, ALogThatMustExistIsNeverMade) {
    Tree t;
    SpawnSpec s;
    s.argv = {"sh", "-c", "echo out; echo err >&2"};
    s.logFile = t.root() + "/gone.log";
    s.logMustExist = true;
    EXPECT_EQ(runWait(s, 5000), 0);
    struct stat st;
    EXPECT_NE(lstat(s.logFile.c_str(), &st), 0);
    EXPECT_EQ(errno, ENOENT);
    t.file("/kept.log", "before\n");
    s.logFile = t.root() + "/kept.log";
    EXPECT_EQ(runWait(s, 5000), 0);
    std::string text;
    ASSERT_TRUE(readFile(s.logFile, &text));
    EXPECT_EQ(text, "before\nout\nerr\n");
    // Still never through a link: the output goes to /dev/null, the link's target is untouched
    // and a dangling link's target is not made.
    t.file("/victim", "root's\n");
    t.link("/linked.log", t.root() + "/victim");
    s.logFile = t.root() + "/linked.log";
    EXPECT_EQ(runWait(s, 5000), 0);
    ASSERT_TRUE(readFile(t.root() + "/victim", &text));
    EXPECT_EQ(text, "root's\n");
    t.link("/dangling.log", t.root() + "/made");
    s.logFile = t.root() + "/dangling.log";
    EXPECT_EQ(runWait(s, 5000), 0);
    EXPECT_NE(lstat((t.root() + "/made").c_str(), &st), 0);
    // Without the flag the log is made, as before (padd.log, scrape.log in root's own folder).
    s.logMustExist = false;
    s.logFile = t.root() + "/made.log";
    EXPECT_EQ(runWait(s, 5000), 0);
    ASSERT_TRUE(readFile(s.logFile, &text));
    EXPECT_EQ(text, "out\nerr\n");
}
