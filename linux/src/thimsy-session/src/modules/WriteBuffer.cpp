// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/WriteBuffer.h"

#include <string>

#include "NanoWriteBufferCap.h"

namespace thimsy {
namespace session {
namespace writebuffer {

namespace wb = android::writebuf;

Plan planFor(const std::string& request, int64_t was) {
    Plan p;
    int64_t cap = -1;
    if (!wb::parseCap(request.c_str(), &cap)) {
        p.why = "not a size";
        return p;
    }
    if (!wb::capOk(cap)) {
        p.why = "outside " + std::to_string(wb::kMinCap) + ".." + std::to_string(wb::kMaxCap);
        return p;
    }
    const std::string capText = std::to_string(cap);
    const std::string bgText = std::to_string(wb::backgroundFor(cap));
    if (wb::backgroundFirst(cap, was)) {
        p.firstPath = wb::kDirtyBackgroundBytes;
        p.firstValue = bgText;
        p.secondPath = wb::kDirtyBytes;
        p.secondValue = capText;
    } else {
        p.firstPath = wb::kDirtyBytes;
        p.firstValue = capText;
        p.secondPath = wb::kDirtyBackgroundBytes;
        p.secondValue = bgText;
    }
    return p;
}

}  // namespace writebuffer

namespace {

namespace wb = android::writebuf;

class WriteBufferModule : public Module {
 public:
    const char* name() const override { return "WriteBuffer"; }

    void declare(Declarations& d) override { d.watch(wb::kCapRequestKey); }

    // A request standing when the session (re)starts: applied again (the run directory outlives a
    // respawn; the files may have been set since).
    bool start(Context& ctx) override {
        apply(ctx, ctx.store().get(wb::kCapRequestKey));
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == wb::kCapRequestKey) apply(ctx, value);
    }

 private:
    void apply(Context& ctx, const std::string& value) {
        if (value.empty()) return;   // nothing asked yet
        std::string cur;
        int64_t was = -1;
        if (!ctx.sysfs().readLine(wb::kDirtyBytes, &cur) || !wb::parseCap(cur.c_str(), &was)) was = -1;
        const writebuffer::Plan plan = writebuffer::planFor(value, was);
        if (!plan.ok()) {
            ctx.log("write buffer: refused \"" + value + "\" (" + plan.why + ")");
            return;
        }
        std::string err;
        if (!ctx.sysfs().write(plan.firstPath, plan.firstValue, &err) ||
            !ctx.sysfs().write(plan.secondPath, plan.secondValue, &err)) {
            ctx.store().set(wb::kCapAppliedKey, std::string(wb::kCapError) + value);
            // Once per kind of failure: Nano asks again at each look while it fails.
            if (err != lastError_) ctx.log("write buffer: cannot set " + value + " bytes: " + err);
            lastError_ = err;
            // Nano's retry writes the same size again: a key watch alone would never tell of it.
            ctx.hearNextWrite(wb::kCapRequestKey);
            return;
        }
        lastError_.clear();
        ctx.store().set(wb::kCapAppliedKey, value);
    }

    std::string lastError_;
};

}  // namespace

std::unique_ptr<Module> makeWriteBufferModule() { return std::unique_ptr<Module>(new WriteBufferModule()); }

}  // namespace session
}  // namespace thimsy
