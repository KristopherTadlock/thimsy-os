// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-swap: compressed memory and the swap file on the games drive (DECISIONS.md CU-MEMORY). One
// command, one line of result, and it ends. D15swap starts the area, thimsy-session's Swap module asks
// for the rest and rcK ends it. SwapStack.h has how it works.
//
//   start               compressed memory, with a card behind it that has no file yet
//   place DRIVE         the drive that may hold the file: its folder, covered
//   write BUDGET URGENT AGE,AGE,...   old pages to the card (bytes; the kernel's ages in seconds)
//   trim [short]        the file cut to what is in use; "short": because the drive is nearly full
//   fold                everything back into memory, the file gone, a new key
//   release             the same, and the drive let go
//   off                 everything gone, for the shutdown
//   status              how things stand
//
// Exit 0 with "ok ...", 1 with "error ... why=...", 2 for a wrong command line.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sstream>
#include <string>

#include "NanoSwapPlan.h"
#include "swap/SwapStack.h"

namespace {

constexpr int64_t kLockWaitMs = 15000;

int usage() {
    fprintf(stderr, "usage: thimsy-swap start | place DRIVE | write BUDGET URGENT AGES | trim [short] | fold |"
                    " release | off | status\n");
    return 2;
}

bool number(const char* s, int64_t* out) {
    char* end = nullptr;
    errno = 0;
    *out = strtoll(s, &end, 10);
    return errno == 0 && end != s && *end == 0 && *out >= 0;
}

// The line for thimsy-session, which reads it when the program has ended.
void keep(const std::string& line) {
    const std::string to = std::string(thimsy::swap::kRunDir) + "/result", part = to + ".new";
    const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const bool ok = write(fd, line.data(), line.size()) == static_cast<ssize_t>(line.size());
    if (close(fd) == 0 && ok) rename(part.c_str(), to.c_str());
}

int failed(const char* what) {
    printf("error state=unknown why=%s: %s\n", what, strerror(errno));
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace thimsy::swap;
    const std::string verb = argc > 1 ? argv[1] : "";
    WriteOrder order;
    bool known = argc == 2 && (verb == "start" || verb == "trim" || verb == "fold" || verb == "release" ||
                               verb == "off" || verb == "status");
    known = known || (argc == 3 && verb == "place" && argv[2][0] == '/');
    known = known || (argc == 3 && verb == "trim" && strcmp(argv[2], "short") == 0);
    if (argc == 5 && verb == "write") {
        known = number(argv[2], &order.budget) && number(argv[3], &order.urgent);
        std::istringstream in(argv[4]);
        std::string part;
        while (known && std::getline(in, part, ',')) {
            int64_t age = 0;
            known = number(part.c_str(), &age);
            order.ages.push_back(age);
        }
        known = known && order.ages.size() == android::swapplan::kAgeCount;
    }
    if (!known) return usage();
    if (geteuid() != 0) {
        errno = EPERM;
        return failed("thimsy-swap");
    }

    umask(077);
    if (mkdir(kRunDir, 0700) != 0 && errno != EEXIST) return failed(kRunDir);
    const int lock = open((std::string(kRunDir) + "/lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return failed("the lock");
    std::unique_ptr<SwapSys> sys = makeRealSwapSys();
    const int64_t until = sys->nowMs() + kLockWaitMs;
    while (flock(lock, LOCK_EX | LOCK_NB) != 0) {
        if (errno != EWOULDBLOCK || sys->stopped() || sys->nowMs() >= until) return failed("the lock");
        sys->sleepMs(50);
    }
    unlink((std::string(kRunDir) + "/result").c_str());   // never an earlier run's for this one's
    // It makes memory for others, so it must not wait for any itself.
    mlockall(MCL_CURRENT | MCL_FUTURE);
    sys->write("/proc/self/oom_score_adj", "-1000");

    SwapStack stack(*sys);
    const bool ok = verb == "start"     ? stack.start()
                    : verb == "place"   ? stack.place(argv[2])
                    : verb == "write"   ? stack.writeOld(order)
                    : verb == "trim"    ? stack.trim(argc == 3)
                    : verb == "fold"    ? stack.fold()
                    : verb == "release" ? stack.release()
                    : verb == "off"     ? stack.off()
                                        : stack.status();
    const std::string line = stack.result(ok) + "\n";
    keep(line);
    fputs(line.c_str(), stdout);
    return ok ? 0 : 1;
}
