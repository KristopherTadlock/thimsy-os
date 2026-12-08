// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Swap.h"

#include <string>

#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace {

constexpr const char* kDeferredLog = "/run/thimsy/log/deferred.log";

class SwapModule : public Module {
 public:
    const char* name() const override { return "Swap"; }

    void declare(Declarations& d) override { d.watch(swapfile::kSizeKey); }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key != swapfile::kSizeKey) return;
        ctx.log("Virtual Memory " + (value.empty() ? std::string("0") : value) + " MB");
        if (running_) {
            again_ = true;   // D15swap reads the key when it runs: once more after this run
            return;
        }
        run(ctx);
    }

 private:
    void run(Context& ctx) {
        SpawnSpec s;
        s.argv = {ctx.path(swapfile::kScript), "start"};
        s.logFile = ctx.path(kDeferredLog);
        running_ = true;
        again_ = false;
        const pid_t pid = ctx.spawn(s, [this, &ctx](pid_t, int status) {
            running_ = false;
            const int code = exitCodeOf(status);
            const std::string state = ctx.store().get(swapfile::kStateKey);
            ctx.log("D15swap: " + (state.empty() ? std::string("no state") : state) +
                    (code != 0 ? " (exit " + std::to_string(code) + ")" : std::string()));
            if (again_) run(ctx);
        });
        if (pid < 0) {
            running_ = false;
            ctx.log("could not run D15swap");
        }
    }

    bool running_ = false;
    bool again_ = false;
};

}  // namespace

std::unique_ptr<Module> makeSwapModule() { return std::unique_ptr<Module>(new SwapModule()); }

}  // namespace session
}  // namespace thimsy
