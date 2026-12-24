// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/CardNotice.h"

#include <set>
#include <sstream>
#include <string>

#include "core/UsbGadget.h"
#include "modules/Battery.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace {

constexpr int kLook = 1;

class CardNoticeModule : public Module {
 public:
    const char* name() const override { return "CardNotice"; }

    void declare(Declarations& d) override { d.watch(usb::kVolumesSerialKey); }

    bool start(Context& ctx) override {
        std::string text, disk;
        if (readFile(ctx.path(cardnotice::kToldFile), &text)) {
            std::istringstream lines(text);
            while (std::getline(lines, disk)) told_.insert(disk);
        }
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override {
        ctx.setTimerIn(kLook, cardnotice::kStillMs);
    }

    void onTimer(Context& ctx, int) override {
        std::string text;
        json::Value doc;
        if (!readFile(ctx.path(usb::kVolumesJson), &text) || !json::parse(text, &doc)) return;
        std::set<std::string> disks;
        std::string untold;
        for (const json::Value& d : doc["wrong_table"].elements()) {
            const std::string disk = d.asString();
            disks.insert(disk);
            if (!told_.count(disk)) untold += " " + disk;
        }
        if (disks == told_) return;
        told_ = disks;
        std::string kept, err;
        for (const std::string& d : told_) kept += d + "\n";
        if (!writeFileAtomic(ctx.path(cardnotice::kToldFile), kept, AtomicWriteOptions{0644, false}, &err)) {
            ctx.log("cannot keep which disks were told of: " + err);
        }
        if (untold.empty()) return;
        ctx.log("nothing on" + untold + " can be used: the partition table does not match");
        writeNanoNotice(ctx, cardnotice::kNotice, "", cardnotice::kShownMs);
    }

 private:
    std::set<std::string> told_;
};

}  // namespace

std::unique_ptr<Module> makeCardNoticeModule() { return std::unique_ptr<Module>(new CardNoticeModule()); }

}  // namespace session
}  // namespace thimsy
