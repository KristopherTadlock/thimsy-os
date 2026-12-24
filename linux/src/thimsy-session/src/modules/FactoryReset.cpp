// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/FactoryReset.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <sstream>
#include <string>

#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace factoryreset {

std::string mountType(const std::string& procMounts, const std::string& mountPoint) {
    std::istringstream in(procMounts);
    std::string line;
    std::string type;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string dev, mnt, fs;
        if (!(f >> dev >> mnt >> fs)) continue;
        if (mnt == mountPoint) type = fs;   // the last mount on a point is the one in use
    }
    return type;
}

bool writeFlag(const std::string& path, std::string* err) {
    AtomicWriteOptions opts;
    opts.mode = 0600;
    opts.durable = true;
    if (writeFileAtomic(path, kOrder, opts, err)) return true;
    std::string target = kOrder;
    target.pop_back();   // its newline
    ::unlink(path.c_str());   // an order still there: it is given again
    if (::symlink(target.c_str(), path.c_str()) != 0) {
        *err += std::string("; link: ") + strerror(errno);
        return false;
    }
    const int dir = ::open(path.substr(0, path.rfind('/')).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        (void)fsync(dir);   // as writeFileAtomic's: a failure only weakens the durability
        ::close(dir);
    }
    return true;
}

}  // namespace factoryreset

namespace {

class FactoryResetModule : public Module {
 public:
    const char* name() const override { return "FactoryReset"; }

    void declare(Declarations& d) override { d.verb("factory-reset"); }

    bool start(Context& ctx) override {
        // S00base removes the flag before the session starts, whatever became of the order; one still
        // here could not be removed, or the user asked and this session was started again before the
        // reboot. S00base decides at the next boot.
        if (ctx.sysfs().exists(factoryreset::kFlag)) {
            ctx.log(std::string(factoryreset::kFlag) + " is still there: S00base did not erase the settings");
            ctx.kmsg("factory reset still pending");
        }
        return true;
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (!r.arg.empty()) return "error:factory-reset takes no argument";
        std::string mounts;
        if (ctx.sysfs().readAll("/proc/mounts", &mounts)) {
            const std::string type = factoryreset::mountType(mounts, "/storage");
            if (type.empty() || type == "tmpfs") return "error:the data partition is not mounted";
        }
        std::string err;
        if (!factoryreset::writeFlag(ctx.path(factoryreset::kFlag), &err)) {
            ctx.log("cannot write " + std::string(factoryreset::kFlag) + ": " + err);
            return "error:" + err;
        }
        ctx.kmsg("factory reset requested: the settings are erased at the next boot");
        ctx.log("factory reset: flag written, rebooting");
        ctx.request("reboot");
        return "ok";
    }
};

}  // namespace

std::unique_ptr<Module> makeFactoryResetModule() { return std::unique_ptr<Module>(new FactoryResetModule()); }

}  // namespace session
}  // namespace thimsy
