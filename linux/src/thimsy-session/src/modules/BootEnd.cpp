// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/BootEnd.h"

#include <cstdlib>
#include <string>

namespace thimsy {
namespace session {
namespace bootend {

long majorFaults(const std::string& stat) {
    const size_t name = stat.rfind(')');
    if (name == std::string::npos) return -1;
    // After the name: state ppid pgrp session tty_nr tpgid flags minflt cminflt majflt ...
    size_t at = name + 1;
    std::string word;
    for (int n = 0; n < 10; ++n) {
        at = stat.find_first_not_of(' ', at);
        if (at == std::string::npos) return -1;
        size_t end = stat.find_first_of(" \n", at);
        if (end == std::string::npos) end = stat.size();
        word = stat.substr(at, end - at);
        at = end;
    }
    char* end = nullptr;
    const long faults = std::strtol(word.c_str(), &end, 10);
    return !word.empty() && *end == '\0' && faults >= 0 ? faults : -1;
}

}  // namespace bootend

namespace {

constexpr int kGiveUp = 1;

class BootEndModule : public Module {
 public:
    const char* name() const override { return "BootEnd"; }

    void declare(Declarations& d) override { d.watch(bootend::kMenuShownKey); }

    bool start(Context& ctx) override {
        over_ = ctx.store().get(bootend::kMenuShownKey) == "1";   // a session started again later on
        if (over_) {
            endQuickRcu(ctx);
        } else {
            ctx.setTimerIn(kGiveUp, bootend::kGiveUpMs);
        }
        return true;
    }

    void onTimer(Context& ctx, int) override { endQuickRcu(ctx); }

    void onKeyChanged(Context& ctx, const std::string&, const std::string& value) override {
        if (over_ || value != "1") return;
        over_ = true;
        ctx.cancelTimer(kGiveUp);
        endQuickRcu(ctx);
        std::string pid, stat;
        long faults = -1;
        if (ctx.sysfs().readLine(bootend::kNanoPid, &pid) && !pid.empty() &&
            ctx.sysfs().readLine("/proc/" + pid + "/stat", &stat)) {
            faults = bootend::majorFaults(stat);
        }
        ctx.log("the menu is on the screen" +
                (faults < 0 ? std::string() : "; Nano waited for the card " + std::to_string(faults) + " times"));
    }

 private:
    void endQuickRcu(Context& ctx) {
        std::string now, err;
        if (!ctx.sysfs().readLine(bootend::kRcuExpedited, &now) || now == "0") return;
        if (!ctx.sysfs().write(bootend::kRcuExpedited, "0", &err)) ctx.log("the quick RCU stays on: " + err);
    }

    bool over_ = false;
};

}  // namespace

std::unique_ptr<Module> makeBootEndModule() { return std::unique_ptr<Module>(new BootEndModule()); }

}  // namespace session
}  // namespace thimsy
