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

    bool start(Context& ctx) override {
        std::string mounts;
        if (!ctx.sysfs().readAll("/proc/mounts", &mounts)) return true;
        if (factoryreset::mountType(mounts, "/storage") != "tmpfs") return true;
        ctx.log("/storage is a tmpfs: nothing is kept this boot");
        // With Nano's first frame there, an earlier session of this boot has written it already.
        if (ctx.store().get(volatilestorage::kFirstFrameKey) != "1") {
            writeNanoNotice(ctx, volatilestorage::kNotice, "", volatilestorage::kShownMs);
        }
        return true;
    }
};

}  // namespace

std::unique_ptr<Module> makeVolatileStorageModule() {
    return std::unique_ptr<Module>(new VolatileStorageModule());
}

}  // namespace session
}  // namespace thimsy
