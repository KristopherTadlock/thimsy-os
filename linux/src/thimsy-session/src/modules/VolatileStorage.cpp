// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/VolatileStorage.h"

#include <string>

#include "modules/Battery.h"
#include "modules/FactoryReset.h"

namespace thimsy {
namespace session {
namespace {

class VolatileStorageModule : public Module {
 public:
    const char* name() const override { return "VolatileStorage"; }

    void declare(Declarations& d) override { d.watch(volatilestorage::kFirstFrameKey); }

    bool start(Context& ctx) override {
        std::string mounts;
        if (!ctx.sysfs().readAll("/proc/mounts", &mounts)) return true;
        if (factoryreset::mountType(mounts, "/storage") != "tmpfs") return true;
        ctx.log("/storage is a tmpfs: nothing is kept this boot");
        // A session that starts again after Nano's first frame has said it already.
        due_ = ctx.store().get(volatilestorage::kFirstFrameKey) != "1";
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (!due_ || key != volatilestorage::kFirstFrameKey || value != "1") return;
        due_ = false;
        ctx.setTimerIn(0, volatilestorage::kDelayMs);
    }

    void onTimer(Context& ctx, int /*id*/) override {
        writeNanoNotice(ctx, volatilestorage::kNotice, "", volatilestorage::kShownMs);
    }

 private:
    bool due_ = false;
};

}  // namespace

std::unique_ptr<Module> makeVolatileStorageModule() {
    return std::unique_ptr<Module>(new VolatileStorageModule());
}

}  // namespace session
}  // namespace thimsy
