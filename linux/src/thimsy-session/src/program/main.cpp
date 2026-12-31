// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// /usr/libexec/thimsy/program run <id> -- COMMAND...
//
// Runs a command of the system's own with a program from the games drive in place (linux/docs/programs.md
// 4.4): the mounts of a launch, in a mount namespace of its own, then the command, whose exit status is this
// one's. Root only. 125: the program is not there or could not be mounted. On a system without the list its
// programs are in it, and the command runs as it is.
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "core/Programs.h"
#include "io/Proc.h"
#include "io/ProgramFiles.h"
#include "io/ProgramMounts.h"
#include "modules/PortsFolder.h"
#include "thimsy/atomic_file.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

constexpr int kNotThere = 125, kUsage = 2;

int say(int status, const std::string& what) {
    fprintf(stderr, "program: %s\n", what.c_str());
    return status;
}

int execute(char** command) {
    execvp(command[0], command);
    return say(errno == ENOENT ? 127 : 126, std::string(command[0]) + ": " + strerror(errno));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5 || std::string(argv[1]) != "run" || std::string(argv[3]) != "--") {
        return say(kUsage, "usage: program run <id> -- COMMAND...");
    }
    const std::string id = argv[2];
    char** command = argv + 4;
    std::string text, err;
    if (access(programs::kListFile, F_OK) != 0) return execute(command);
    if (geteuid() != 0) return say(kNotThere, "only root can mount a program");

    programs::List list;
    if (!readFile(programs::kListFile, &text) || !programs::parseList(text, &list, &err)) {
        return say(kNotThere, std::string(programs::kListFile) + ": " + (err.empty() ? "not readable" : err));
    }
    const programs::Program* p = programs::byId(list, id);
    if (!p) return say(kNotThere, "no program " + id);
    text.clear();
    readFile(portsfolder::kVolumesFile, &text);
    const programs::GamesDrive drive = programs::gamesDriveOf(text);
    if (drive.path.empty()) return say(kNotThere, "the games drive is not there");

    programs::Marks none;
    const auto files = programs::lookAt(drive.path, list, &none);
    const auto there = [&files](const std::string& what) {
        const auto it = files.find(what);
        return it != files.end() && it->second == programs::FileState::Ok;
    };
    std::vector<programs::Need> needs = {programs::Need{p, true}};
    for (const std::string& w : p->with) {
        const programs::Program* more = programs::byId(list, w);
        if (more && there(w)) needs.push_back(programs::Need{more, false});
    }
    const std::shared_ptr<ProgramSys> sys = makeRealProgramSys([](const std::string& module) {
        SpawnSpec s;
        s.argv = {"modprobe", module};
        return runWait(s, 5000) == 0 ? 0 : ENOENT;
    });
    // Names of its own: the session may be mounting for a launch at this moment.
    const std::string prefix = std::string(kDevicePrefix) + "t" + std::to_string(getpid()) + "-";
    unsigned next = 1;
    ProgramFailure f;
    const std::shared_ptr<ProgramMounts> mounts =
        mountPrograms(sys, drive.path, needs, prefix, &next, &f, [](const std::string& line) { say(0, line); });
    if (!mounts) return say(kNotThere, f.id + ": " + f.why + ": " + f.detail);
    if (unshare(CLONE_NEWNS) != 0 || mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) != 0) {
        return say(kNotThere, std::string("a mount namespace: ") + strerror(errno));
    }
    if (!applyPrograms(*mounts, &err)) return say(kNotThere, err);
    // Every descriptor of the mounts is close-on-exec: the namespace holds them, and ends with the command.
    return execute(command);
}
