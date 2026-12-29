// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/SleepNotice.h"

#include <string>

#include "modules/Battery.h"

namespace thimsy {
namespace session {
namespace {

using namespace sleepnotice;

constexpr int kLook = 1;

class SleepNoticeModule : public Module {
 public:
    const char* name() const override { return "SleepNotice"; }

    void declare(Declarations& d) override { d.watch(kShownKey); }

    bool start(Context& ctx) override {
        if (ctx.store().get(kDeepFailedKey) == "1") tell(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override { seen(ctx); }

    void onTimer(Context& ctx, int) override {
        if (seen(ctx)) return;
        if (!gen_.empty() && ctx.store().get(kToastKey) == gen_) {   // still there: no home has looked yet
            ctx.setTimerIn(kLook, kAgainMs);
        } else {
            tell(ctx);
        }
    }

 private:
    void tell(Context& ctx) {
        gen_ = writeNanoNotice(ctx, kNotice, "", kShownMs) ? ctx.store().get(kToastKey) : "";
        ctx.setTimerIn(kLook, kAgainMs);
    }

    bool seen(Context& ctx) {
        if (gen_.empty() || ctx.store().get(kShownKey) != gen_) return false;
        gen_.clear();
        ctx.cancelTimer(kLook);
        ctx.store().set(kDeepFailedKey, "told");
        return true;
    }

    std::string gen_;   // our banner's generation, "" when none waits to be shown
};

}  // namespace

std::unique_ptr<Module> makeSleepNoticeModule() { return std::unique_ptr<Module>(new SleepNoticeModule()); }

}  // namespace session
}  // namespace thimsy
