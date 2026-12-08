// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/SafeMode.h"

#include <string>

namespace thimsy {
namespace session {
namespace {

class SafeModeModule : public Module {
 public:
    const char* name() const override { return "SafeMode"; }

    void declare(Declarations& d) override { d.verb("reboot:safe"); }

    // Modules start before Nano, so Nano and every game of this boot see the key from the start.
    bool start(Context& ctx) override {
        ConfigStore& st = ctx.store();
        if (st.get(safemode::kNextKey) != "1") {
            if (st.get(safemode::kKey) == "1") ctx.log("safe mode (this boot)");   // a respawned session
            return true;
        }
        if (!st.set(safemode::kKey, "1")) {
            ctx.log("cannot write " + std::string(safemode::kKey) + ": this boot is not in safe mode");
            return true;
        }
        // Cleared after the run key is written: a failed clear repeats safe mode, never loses it.
        if (!st.set(safemode::kNextKey, "")) ctx.log("cannot clear " + std::string(safemode::kNextKey));
        ctx.log("safe mode for this boot: no plane hook, no user shaders, no user emulator definitions or ports");
        ctx.kmsg("safe mode");
        return true;
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (!r.arg.empty()) return "error:reboot:safe takes no argument";
        const ConfigStore::SetResult res = ctx.store().trySet(safemode::kNextKey, "1");
        if (res != ConfigStore::SetResult::Ok) {
            return std::string("error:cannot write ") + safemode::kNextKey + ": " + thimsy::toString(res);
        }
        ctx.log("rebooting into safe mode");
        ctx.request("reboot");
        return "ok";
    }
};

}  // namespace

std::unique_ptr<Module> makeSafeModeModule() { return std::unique_ptr<Module>(new SafeModeModule()); }

}  // namespace session
}  // namespace thimsy
