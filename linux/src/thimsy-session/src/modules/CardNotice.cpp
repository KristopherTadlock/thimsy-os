// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/CardNotice.h"

#include <string.h>

#include <algorithm>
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
        told_ = readTold(ctx, cardnotice::kToldFile);
        readOnlyTold_ = readTold(ctx, cardnotice::kReadOnlyToldFile);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override {
        ctx.setTimerIn(kLook, cardnotice::kStillMs);
    }

    void onTimer(Context& ctx, int) override {
        std::string text;
        json::Value doc;
        if (!readFile(ctx.path(usb::kVolumesJson), &text) || !json::parse(text, &doc)) return;
        if (!tellOfTables(ctx, doc)) tellOfReadOnlyDrives(ctx, doc);
    }

 private:
    using Told = std::set<std::string>;

    static Told readTold(Context& ctx, const char* file) {
        Told told;
        std::string text, line;
        if (!readFile(ctx.path(file), &text)) return told;
        std::istringstream lines(text);
        while (std::getline(lines, line)) told.insert(line);
        return told;
    }

    static void keepTold(Context& ctx, const char* file, const Told& told) {
        std::string kept, err;
        for (const std::string& t : told) kept += t + "\n";
        if (!writeFileAtomic(ctx.path(file), kept, AtomicWriteOptions{0644, false}, &err)) {
            ctx.log("cannot keep which drives were told of: " + err);
        }
    }

    // True when a notice was written.
    bool tellOfTables(Context& ctx, const json::Value& doc) {
        Told disks;
        std::string untold;
        for (const json::Value& d : doc["wrong_table"].elements()) {
            const std::string disk = d.asString();
            disks.insert(disk);
            if (!told_.count(disk)) untold += " " + disk;
        }
        if (disks == told_) return false;
        told_ = disks;
        keepTold(ctx, cardnotice::kToldFile, told_);
        if (disks.empty()) takeBack(ctx, cardnotice::kNotice);
        if (untold.empty()) return false;
        ctx.log("nothing on" + untold + " can be used: the partition table does not match");
        writeNanoNotice(ctx, cardnotice::kNotice, "", cardnotice::kShownMs);
        ctx.setTimerIn(kLook, cardnotice::kShownMs);
        return true;
    }

    void tellOfReadOnlyDrives(Context& ctx, const json::Value& doc) {
        Told drives;
        std::string untold;
        for (const json::Value& v : doc["volumes"].elements()) {
            const std::string why = v["read_only_why"].asString();
            if (v["state"].asString() != "mounted" || !noticeFor(why)) continue;
            const std::string drive = v["dev"].asString() + " " + why;
            drives.insert(drive);
            if (!readOnlyTold_.count(drive)) untold = why;
        }
        if (drives == readOnlyTold_) return;
        for (const char* why : {"unclean", "hibernated"}) {
            const auto has = [why](const Told& t) {
                return std::any_of(t.begin(), t.end(), [why](const std::string& d) {
                    return d.size() > strlen(why) && d.compare(d.size() - strlen(why), strlen(why), why) == 0;
                });
            };
            if (has(readOnlyTold_) && !has(drives)) takeBack(ctx, noticeFor(why));
        }
        readOnlyTold_ = drives;
        keepTold(ctx, cardnotice::kReadOnlyToldFile, readOnlyTold_);
        if (!untold.empty()) writeNanoNotice(ctx, noticeFor(untold), "", cardnotice::kShownMs);
    }

    static const char* noticeFor(const std::string& why) {
        if (why == "unclean") return cardnotice::kUncleanNotice;
        if (why == "hibernated") return cardnotice::kHibernatedNotice;
        return nullptr;
    }

    // Every card told of is out, or shows a drive after all. A notice that a Nano has shown runs out by
    // itself, as the player may be reading it with the card in hand; one written since is not ours.
    static void takeBack(Context& ctx, const char* key) {
        const std::string current = ctx.store().get(kToastKey);
        const long long gen = nextToastGen(current) - 1;
        if (current != std::to_string(gen) || ctx.store().get(cardnotice::kShownKey) == current) return;
        std::string text;
        if (!readFile(ctx.path(std::string(kPromptDir) + "/toast.json"), &text)) return;
        if (text != noticeJson(gen, key, "", cardnotice::kShownMs)) return;
        ctx.store().set(kToastKey, current + "|hide");
    }

    Told told_, readOnlyTold_;
};

}  // namespace

std::unique_ptr<Module> makeCardNoticeModule() { return std::unique_ptr<Module>(new CardNoticeModule()); }

}  // namespace session
}  // namespace thimsy
