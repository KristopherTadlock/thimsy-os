// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The first process of programs_guest.py's test machine (user-mode Linux): programs mounted from their files on
// an exFAT drive by the session's own code (io/ProgramMounts.h, io/DriveCovers.h) and a real kernel's loop
// device, dm-verity, EROFS and overlay. One line for each check, PASS or FAIL.
//
// The same file is also the program inside the packed images: started as /usr/bin/prog it says what it sees.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/Programs.h"
#include "io/DeviceMapper.h"
#include "io/DriveCovers.h"
#include "io/LaunchViews.h"
#include "io/ProgramFiles.h"
#include "io/ProgramMounts.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

constexpr const char* kDrive = "/storage/1234-ABCD";
constexpr const char* kDisk = "/dev/ubda";
int gFailed = 0;

void check(bool ok, const std::string& what) {
    printf("%s %s%s\n", ok ? "PASS" : "FAIL", what.c_str(), ok ? "" : (std::string(" (") + strerror(errno) + ")").c_str());
    fflush(stdout);
    gFailed += !ok;
}

double seconds() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

std::string text(const std::string& path) {
    std::string t;
    readFile(path, &t);
    return t;
}

bool there(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

int cannotWrite(const std::string& path) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return errno;
    close(fd);
    return 0;
}

// ---- As the program ----

// Its exit status has a bit for each thing that is not as it has to be.
int program(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "hold") {   // hold [FILE]: runs until its stdin ends, with a file open
        const int fd = argc > 2 ? open(argv[2], O_RDONLY) : -1;
        if (argc > 2 && fd < 0) return 9;
        char c;
        if (write(1, "r", 1) != 1) return 8;
        while (read(0, &c, 1) > 0) {
        }
        // Still whole, also when the session that mounted it has died.
        return text("/usr/share/prog/data").size() == 3000000 ? 0 : 7;
    }
    if (mode == "read") return text("/usr/share/prog/data").size() == 3000000 ? 0 : 5;
    int bad = 0;
    bad |= text("/usr/share/prog/data").size() == 3000000 ? 0 : 1;
    bad |= text("/usr/share/system/there") == "system\n" ? 0 : 2;                     // the system's own stay
    bad |= text("/usr/share/more/data").size() == 5000 ? 0 : 4;                       // a second program's
    bad |= cannotWrite("/usr/share/prog/data") == EROFS && cannotWrite("/opt/x") == EROFS ? 0 : 8;
    bad |= !there(std::string(kDrive) + "/Linux/opt") && cannotWrite(std::string(kDrive) + "/Linux/x") == EROFS ? 0 : 16;
    struct stat st;
    const std::string image = std::string(kDrive) + "/Thimsy/PortMaster.img";
    bad |= stat(image.c_str(), &st) == 0 && st.st_size == 0 && cannotWrite(image) != 0 ? 0 : 32;
    bad |= text(std::string(kDrive) + "/ROMs/game") == "game\n" && cannotWrite(std::string(kDrive) + "/ROMs/save") == 0 ? 0 : 64;
    return bad;
}

// ---- As a session ----

struct Child {
    pid_t pid = -1;
    int in = -1;    // its stdin
    int out = -1;   // it wrote a byte once it runs
    int wait() {
        if (in >= 0) close(in);
        if (out >= 0) close(out);
        in = out = -1;
        int st = 0;
        waitpid(pid, &st, 0);
        return WIFEXITED(st) ? WEXITSTATUS(st) : 1000 + WTERMSIG(st);
    }
};

// A launch's child: its namespace, the covers, the programs, then the program, not as root.
Child start(const std::shared_ptr<ProgramMounts>& m, const std::vector<std::string>& args) {
    int in[2], out[2];
    Child c;
    if (pipe2(in, O_CLOEXEC) != 0 || pipe2(out, O_CLOEXEC) != 0) return c;
    c.pid = fork();
    if (c.pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        std::string err;
        const int covered = unshare(CLONE_NEWNS) == 0 && mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) == 0
                                ? coverDrive(kDrive)
                                : errno;
        if (covered != 0 || (m && !applyPrograms(*m, &err)) || setgid(1000) != 0 || setuid(1000) != 0) {
            fprintf(stderr, "     the child: covers %d, %s\n", covered, err.c_str());
            _exit(200);
        }
        std::vector<char*> argv = {const_cast<char*>("/usr/bin/prog")};
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        _exit(201);
    }
    close(in[0]);
    close(out[1]);
    c.in = in[1];
    c.out = out[0];
    if (m) m->dropMounts();
    if (!args.empty() && args[0] == "hold") {
        struct pollfd p = {c.out, POLLIN, 0};
        poll(&p, 1, 20000);
    }
    return c;
}

int devices() {
    std::vector<std::string> names;
    return DeviceMapper().list(&names) == 0 ? static_cast<int>(names.size()) : -1;
}

int loops() {
    int n = 0;
    for (int i = 0; i < 16; ++i) n += there("/sys/block/loop" + std::to_string(i) + "/loop/backing_file");
    return n;
}

bool nothingLeft() {
    for (int i = 0; i < 100; ++i) {
        if (devices() == 0 && loops() == 0) return true;
        usleep(20000);
    }
    printf("     %d devices, %d loop devices\n", devices(), loops());
    return false;
}

// Whether nobody has the drive mounted any more, in any namespace: the kernel's own word.
bool driveIsFree() {
    const int fd = open(kDisk, O_RDWR | O_EXCL);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

bool mountDrive() { return mount(kDisk, kDrive, "exfat", MS_NOSUID | MS_NODEV, "uid=1000,gid=1000") == 0; }

bool copy(const std::string& from, const std::string& to) {
    makeDirs(to.substr(0, to.rfind('/')));
    AtomicWriteOptions o;
    o.durable = false;
    return writeFileAtomic(to, text(from), o);
}

void flip(const std::string& path, off_t at) {
    const int fd = open(path.c_str(), O_RDWR);
    char c = 0;
    if (pread(fd, &c, 1, at) != 1) errno = EIO;
    c = static_cast<char>(c ^ 0x55);
    if (pwrite(fd, &c, 1, at) != 1) errno = EIO;
    fsync(fd);
    close(fd);
}

int run(const std::vector<std::string>& args) {
    const pid_t pid = fork();
    if (pid == 0) {
        std::vector<char*> argv;
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        _exit(201);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1000 + WTERMSIG(st);
}

void tests() {
    makeDirs(kDrive);
    check(mountDrive(), "the drive is mounted");
    programs::List list;
    std::string err;
    check(programs::parseList(text(programs::kListFile), &list, &err), "the list is read " + err);
    if (list.empty()) return;
    for (const programs::Program& p : list) {
        check(copy("/files/" + p.file, std::string(kDrive) + "/Linux/opt/" + p.folder + "/" + p.file), "a file of " + p.id);
    }
    AtomicWriteOptions quick;
    quick.durable = false;
    makeDirs(std::string(kDrive) + "/ROMs");
    makeDirs(std::string(kDrive) + "/Thimsy");
    writeFileAtomic(std::string(kDrive) + "/ROMs/game", "game\n", quick);
    writeFileAtomic(std::string(kDrive) + "/Thimsy/PortMaster.img", std::string(4096, 'I'), quick);

    const std::shared_ptr<ProgramSys> sys = makeRealProgramSys(nullptr);
    unsigned next = 1;
    ProgramFailure f;
    const auto all = [](const std::string&) { return true; };
    const std::vector<programs::Need> needs = programs::needed(list, {"/usr/bin/prog", "/usr/lib/libretro/more.so"}, all);
    auto mounted = [&]() {
        auto m = mountPrograms(sys, kDrive, needs, kDevicePrefix, &next, &f,
                               [](const std::string& s) { printf("     %s\n", s.c_str()); });
        if (!m) printf("     %s %s %s\n", f.id.c_str(), f.why.c_str(), f.detail.c_str());
        return m;
    };

    const double t0 = seconds();
    std::shared_ptr<ProgramMounts> m = mounted();
    printf("     mounted %zu programs in %.1f ms\n", needs.size(), (seconds() - t0) * 1000);
    check(m != nullptr, "the programs are mounted");
    if (!m) return;
    Child c = start(m, {"all"});
    int st = c.wait();
    check(st == 0, "the program sees what it has to, and nothing else (" + std::to_string(st) + ")");
    check(!there("/usr/bin/prog") && there(std::string(kDrive) + "/Linux/opt"), "the session's own folders are as they were");
    check(!sys->badBlock(m->all[0].device), "no block is wrong");
    m.reset();
    check(nothingLeft(), "no device is left once the launch has ended");

    // The session dies while the program runs: the program goes on, and the kernel tidies up after it.
    int pipefd[2];
    check(pipe2(pipefd, O_CLOEXEC) == 0, "a pipe");
    int hold[2];
    check(pipe(hold) == 0, "another");
    const pid_t session = fork();
    if (session == 0) {
        std::shared_ptr<ProgramMounts> mine = mounted();
        const pid_t game = fork();
        if (game == 0) {
            dup2(hold[0], 0);
            dup2(open("/dev/null", O_WRONLY), 1);
            close(hold[1]);
            std::string why;
            if (unshare(CLONE_NEWNS) != 0 || mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) != 0 ||
                !mine || !applyPrograms(*mine, &why)) {
                _exit(200);
            }
            execl("/usr/bin/prog", "/usr/bin/prog", "hold", nullptr);
            _exit(201);
        }
        if (mine) mine->dropMounts();
        usleep(300000);
        if (write(pipefd[1], &game, sizeof game) != sizeof game) _exit(1);
        pause();
    }
    close(hold[0]);
    pid_t game = 0;
    check(read(pipefd[0], &game, sizeof game) == sizeof game, "a session with a program running");
    kill(session, SIGKILL);
    waitpid(session, nullptr, 0);
    check(kill(game, 0) == 0 && devices() > 0, "its program outlives it");
    removeLeftDevices(kDevicePrefix);   // as the next session does at its start
    close(hold[1]);
    int gameStatus = 0;
    check(waitpid(game, &gameStatus, 0) == game && WIFEXITED(gameStatus) && WEXITSTATUS(gameStatus) == 0,
          "and still reads its files at the end");
    check(nothingLeft(), "and nothing is left then");

    // Safely Remove beside a launch that only has the covers on the drive.
    c = start(nullptr, {"hold"});
    c.wait();   // /usr/bin/prog is not there without its program: only the start is tried
    m = mounted();
    check(m != nullptr, "mounted again");
    makeDirs("/storage/other");
    check(umount(kDrive) != 0 && errno == EBUSY, "the drive stays while a program of it is mounted");
    m.reset();
    check(nothingLeft(), "nothing left");
    const pid_t other = fork();
    if (other == 0) {   // a launch whose program is the system's own
        if (unshare(CLONE_NEWNS) != 0 || mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) != 0 || coverDrive(kDrive) != 0) _exit(1);
        pause();
    }
    usleep(300000);
    check(there("/proc/" + std::to_string(other) + "/ns/mnt"), "a launch with covers");
    check(!there("/proc/" + std::to_string(other) + "/root" + kDrive + "/Linux/opt"), "it has them");
    coverDriveOf({getpid(), other}, kDrive, false);
    check(there("/proc/" + std::to_string(other) + "/root" + kDrive + "/Linux/opt"), "they go before the drive does");
    check(there(std::string(kDrive) + "/Linux/opt"), "the session's own drive is as it was");
    coverDriveOf({other}, kDrive, true);
    check(!there("/proc/" + std::to_string(other) + "/root" + kDrive + "/Linux/opt"), "and come back when it stays");
    coverDriveOf({other}, kDrive, false);
    check(umount(kDrive) == 0, "the drive is unmounted");
    check(driveIsFree(), "and free for real, with the launch still there");
    kill(other, SIGKILL);
    waitpid(other, nullptr, 0);
    check(mountDrive(), "the drive is mounted again");

    // The shaders, over a folder of the system's.
    std::vector<programs::Need> shaders = {programs::Need{programs::byId(list, "shaders"), true}};
    m = mountPrograms(sys, kDrive, shaders, kDevicePrefix, &next, &f, [](const std::string&) {});
    check(m != nullptr, "the shaders are mounted");
    if (m) {
        makeDirs("/run/stage");
        check(mount("tmpfs", "/run/stage", "tmpfs", 0, nullptr) == 0 && mount(nullptr, "/run/stage", nullptr, MS_PRIVATE, nullptr) == 0,
              "the private stage");
        errno = sys->bindFolder(m->all[0].mount, "/run/stage/shaders", "/usr/share/retroarch/shaders", "/usr/share/retroarch/shaders");
        check(errno == 0, "the shaders' folder");
        m->dropMounts();
        check(text("/usr/share/retroarch/shaders/a.glslp") == "shader\n", "a shader is read where it always was");
        check(cannotWrite("/usr/share/retroarch/shaders/b") == EROFS, "and cannot be changed");
        sys->unbind("/usr/share/retroarch/shaders");
        m.reset();
        check(!there("/usr/share/retroarch/shaders/a.glslp") && nothingLeft(), "and they go");
    }

    // The tool.
    writeFileAtomic("/run/thimsy/volumes.json",
                    std::string("{\"volumes\":[{\"id\":\"1234-ABCD\",\"state\":\"mounted\",\"path\":\"") + kDrive +
                        "\",\"boot_disk\":true}]}",
                    quick);
    check(run({"/usr/libexec/thimsy/program", "run", "prog", "--", "/usr/bin/prog", "read"}) == 0, "the tool runs a command");
    check(run({"/usr/libexec/thimsy/program", "run", "prog", "--", "/usr/bin/none"}) == 127, "with its exit status");
    check(run({"/usr/libexec/thimsy/program", "run", "nothing", "--", "/usr/bin/prog"}) == 125, "125 for no such program");
    check(nothingLeft(), "and leaves nothing");

    // A block that is not the list's: in what is read later, and in what the mount reads.
    const programs::Program& prog = *programs::byId(list, "prog");
    const std::string file = std::string(kDrive) + "/Linux/opt/" + prog.folder + "/" + prog.file;
    std::string spoil;
    check(readFile("/usr/share/system/spoil", &spoil), "where to spoil it");   // programs_guest.py found it
    const off_t middle = static_cast<off_t>(strtoll(spoil.c_str(), nullptr, 10));
    flip(file, middle);
    m = mounted();
    check(m != nullptr, "a file with a wrong block in it is mounted");
    if (m) {
        c = start(m, {"read"});
        st = c.wait();
        check(st != 0, "its program cannot read it (" + std::to_string(st) + ")");
        check(sys->badBlock(m->all[0].device), "and the session is told");
        m.reset();
    }
    flip(file, middle);
    flip(file, 1024 + 40);   // the superblock
    m = mounted();
    check(m == nullptr && f.why == "damaged" && f.id == "prog", "a file that cannot be mounted is damaged");
    flip(file, 1024 + 40);
    m = mounted();
    check(m != nullptr, "whole again, it is mounted");
    m.reset();
    check(nothingLeft(), "nothing is left");

    // Cut short, then deleted.
    programs::Marks marks;
    check(truncate(file.c_str(), static_cast<off_t>(prog.size) - 4096) == 0, "a file is cut short");
    check(programs::lookAt(kDrive, list, &marks)["prog"] == programs::FileState::Damaged, "a short file is seen at a look");
    check(mounted() == nullptr && f.why == "damaged", "and not mounted");
    unlink(file.c_str());
    check(mounted() == nullptr && f.why == "missing", "one that is not there is missing");
    check(run({"/usr/libexec/thimsy/program", "run", "prog", "--", "/usr/bin/prog"}) == 125, "125 from the tool then");
    check(umount(kDrive) == 0 && driveIsFree() && nothingLeft(), "the drive goes at the end");
}

}  // namespace

int main(int argc, char** argv) {
    if (getpid() != 1) return program(argc, argv);
    mount("proc", "/proc", "proc", 0, nullptr);
    mount("sysfs", "/sys", "sysfs", 0, nullptr);
    mount("devtmpfs", "/dev", "devtmpfs", 0, nullptr);
    for (const char* d : {"/run", "/storage", "/tmp"}) mount("tmpfs", d, "tmpfs", 0, nullptr);
    mount(nullptr, "/", nullptr, MS_REC | MS_SHARED, nullptr);   // S00base
    makeDirs("/run/thimsy");
    const int console = open("/dev/console", O_RDWR);
    if (console >= 0) {
        dup2(console, 0);
        dup2(console, 1);
        dup2(console, 2);
    }
    tests();
    printf("GUEST-DONE %d failed\n", gFailed);
    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return 0;
}
