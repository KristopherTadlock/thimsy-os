// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/SleepNotice.h"

#include "modules/Battery.h"

namespace thimsy {
namespace session {
namespace {

class SleepNoticeModule : public Module {
 public:
    const char* name() const override { return "SleepNotice"; }

    bool start(Context& ctx) override {
        if (ctx.store().get(sleepnotice::kDeepFailedKey) == "1" &&
            writeNanoNotice(ctx, sleepnotice::kNotice, "", sleepnotice::kShownMs))
            ctx.store().set(sleepnotice::kDeepFailedKey, "told");
        return true;
    }
};

}  // namespace

std::unique_ptr<Module> makeSleepNoticeModule() { return std::unique_ptr<Module>(new SleepNoticeModule()); }

}  // namespace session
}  // namespace thimsy
