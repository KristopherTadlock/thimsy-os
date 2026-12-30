// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// For the tests of programs on the games drive (programs_test, programs_module_test, launch_test): a list with
// four programs, their files in a folder, and the kernel's side as a fake that records what it is asked and
// knows which devices, mounts and descriptors are left.
#pragma once

#include <errno.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/Programs.h"
#include "io/ProgramMounts.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"

namespace programs_test {

using namespace thimsy;
using namespace thimsy::session;

inline std::string entry(const std::string& id, const std::string& kind, const std::string& group,
                         const std::string& folder, const std::string& hash, const std::string& provides,
                         const std::string& with = "") {
    return "{\"id\":\"" + id + "\",\"kind\":\"" + kind + "\",\"group\":\"" + group + "\",\"name\":\"" + id +
           "\",\"version\":\"1\",\"folder\":\"" + folder + "\",\"file\":\"" + id + "-" + hash +
           ".img\",\"size\":12288,\"sha256\":\"\",\"data_blocks\":2,\"root\":\"" + std::string(64, 'a') +
           "\",\"provides\":[" + provides + "],\"with\":[" + with + "]}";
}

constexpr const char* kPpssppFile = "Linux/opt/ppsspp/ppsspp-111111111111.img";
constexpr const char* kRetroarchFile = "Linux/opt/retroarch/retroarch-222222222222.img";
constexpr const char* kCoreFile = "Linux/opt/retroarch/cores/core-fceumm-333333333333.img";
constexpr const char* kCore2File = "Linux/opt/retroarch/cores/core-gambatte-444444444444.img";
constexpr const char* kShadersFile = "Linux/opt/retroarch/retroarch-shaders-555555555555.img";

inline std::string listText() {
    return "{\"format\":1,\"programs\":[" +
           entry("ppsspp", "program", "ppsspp", "ppsspp", "111111111111", "\"/usr/bin/PPSSPPSDL\"") + "," +
           entry("retroarch", "program", "retroarch", "retroarch", "222222222222", "\"/usr/bin/retroarch\"") + "," +
           entry("core-fceumm", "core", "retroarch-cores", "retroarch/cores", "333333333333",
                 "\"/usr/lib/libretro/fceumm_libretro.so\"") + "," +
           entry("core-gambatte", "core", "retroarch-cores", "retroarch/cores", "444444444444",
                 "\"/usr/lib/libretro/gambatte_libretro.so\"") + "," +
           entry("retroarch-shaders", "data", "retroarch", "retroarch", "555555555555", "") + "]}";
}

inline bool writeAt(const std::string& path, const std::string& text) {
    makeDirs(path.substr(0, path.rfind('/')));
    AtomicWriteOptions o;
    o.durable = false;
    return writeFileAtomic(path, text, o);
}

// Every listed file on the drive at `drive`, of the size the list says.
inline void fillDrive(const std::string& drive) {
    for (const char* f : {kPpssppFile, kRetroarchFile, kCoreFile, kCore2File, kShadersFile}) {
        writeAt(drive + "/" + f, std::string(12288, 'x'));
    }
}

// What is left of the kernel's things outlives the ProgramSys, so a test can ask at the end.
struct Kernel {
    std::vector<std::string> calls;
    std::vector<std::pair<std::string, int>> failures;   // by the call's start; negative: once
    std::map<int, std::string> open;                     // descriptor -> what it is
    std::set<std::string> devices;                       // that nobody has asked to go
    std::set<std::string> bad;                           // devices that met a wrong block
    std::map<std::string, std::string> loopFiles;        // node -> the file it has now
    bool verity = true;                                  // the module is loaded
    int nextFd = 100;

    int record(const std::string& c) {
        calls.push_back(c);
        for (auto it = failures.begin(); it != failures.end(); ++it) {
            if (c.compare(0, it->first.size(), it->first) != 0) continue;
            const int e = it->second;
            if (e < 0) failures.erase(it);
            return e < 0 ? -e : e;
        }
        return 0;
    }
    int give(const std::string& what, int* fd) {
        *fd = nextFd++;
        open[*fd] = what;
        return 0;
    }
    int count(const std::string& start) const {
        int n = 0;
        for (const std::string& c : calls) n += c.compare(0, start.size(), start) == 0;
        return n;
    }
    int at(const std::string& start) const {
        for (size_t i = 0; i < calls.size(); ++i) {
            if (calls[i].compare(0, start.size(), start) == 0) return static_cast<int>(i);
        }
        return -1;
    }
    bool nothingLeft() const { return open.empty() && devices.empty(); }
};

class FakeProgramSys : public ProgramSys {
 public:
    explicit FakeProgramSys(Kernel& k) : k(k) {}

    int openFile(const std::string& drive, const std::string& path, int* fd, uint64_t* size) override {
        if (int e = k.record("file " + path)) return e;
        struct stat st;
        if (stat((drive + "/" + path).c_str(), &st) != 0) return errno;
        *size = static_cast<uint64_t>(st.st_size);
        return k.give("file", fd);
    }
    int attachLoop(int, const std::string&, int* fd, std::string* node) override {
        if (int e = k.record("loop")) return e;
        *node = "/dev/loop" + std::to_string(loops_++);
        return k.give("loop", fd);
    }
    int createDevice(const std::string& name) override {
        if (int e = k.record("create " + name)) return e;
        k.devices.insert(name);
        return 0;
    }
    int loadTable(const std::string& name, const DmTarget& t) override {
        if (int e = k.record("table " + name + " " + t.type + " " + t.params)) return e;
        return k.verity ? 0 : EINVAL;
    }
    int resumeDevice(const std::string& name) override { return k.record("resume " + name); }
    int openDevice(const std::string& name, int* fd, std::string* node) override {
        if (int e = k.record("open " + name)) return e;
        *node = "/dev/dm-" + name.substr(name.rfind('-') + 1);
        return k.give("device", fd);
    }
    int mountImage(const std::string& node, int* fd) override {
        if (int e = k.record("mount " + node)) return e;
        return k.give("mount", fd);
    }
    int removeDevice(const std::string& name) override {
        const int e = k.record("remove " + name);
        k.devices.erase(name);
        return e;
    }
    bool badBlock(const std::string& name) override { return k.bad.count(name) > 0; }
    int loadVerity() override {
        if (int e = k.record("modprobe dm_verity")) return e;
        k.verity = true;
        return 0;
    }
    int bindFolder(int, const std::string&, const std::string& folder, const std::string&) override {
        return k.record("bind " + folder);
    }
    void unbind(const std::string&) override { k.record("unbind"); }
    bool loopHas(const std::string& node, const std::string& file) override {
        k.record("loop has " + node);
        const auto it = k.loopFiles.find(node);
        return it != k.loopFiles.end() && it->second.find("/" + file) != std::string::npos;
    }
    void closeFd(int fd) override { k.open.erase(fd); }

    int mountTmpfs(const std::string& at, unsigned long, const std::string& options) override {
        return k.record("tmpfs " + at + " " + options);
    }
    int makeDir(const std::string& at) override { return k.record("mkdir " + at); }
    int attach(int, const std::string& at) override { return k.record("attach " + at); }
    int makeReadOnly(const std::string& at) override { return k.record("ro " + at); }
    int overlay(const std::string& lower, const std::string& at) override {
        return k.record("overlay " + lower + " " + at);
    }

    Kernel& k;

 private:
    int loops_ = 0;
};

}  // namespace programs_test
