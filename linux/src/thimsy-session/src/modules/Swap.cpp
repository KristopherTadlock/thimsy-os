// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Swap.h"

#include <signal.h>
#include <stdlib.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>

#include "NanoSwapPlan.h"
#include "core/SwapCover.h"
#include "core/UsbGadget.h"
#include "io/Proc.h"
#include "modules/Update.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

namespace plan = android::swapplan;

namespace swapfile {

bool parseResult(const std::string& line, Result* out) {
    std::istringstream in(line);
    std::string word;
    if (!(in >> word) || (word != "ok" && word != "error")) return false;
    Result r;
    r.ok = word == "ok";
    while (in >> word) {
        const size_t eq = word.find('=');
        if (eq == std::string::npos) return false;
        const std::string key = word.substr(0, eq), value = word.substr(eq + 1);
        if (key == "why") {   // the rest of the line
            std::string rest;
            std::getline(in, rest);
            r.why = value + rest;
            break;
        }
        if (key == "state") r.state = value;
        const int64_t n = strtoll(value.c_str(), nullptr, 10);
        if (key == "backing") r.backing = n == 1;
        if (key == "size") r.size = n;
        if (key == "file") r.file = n;
        if (key == "used") r.used = n;
        if (key == "stored") r.stored = n;
        if (key == "mem") r.mem = n;
        if (key == "wrote") r.wrote = n;
    }
    if (r.state.empty()) return false;
    *out = r;
    return true;
}

}  // namespace swapfile

namespace {

using namespace swapfile;

constexpr int kLook = 1;                 // the timer
constexpr const char* kLog = "/run/thimsy/log/swap.log";
constexpr const char* kSwappiness = "/proc/sys/vm/swappiness";
constexpr Ms kHomeCheckMs = 60 * 1000;   // how often a file that is there is asked about at home
constexpr Ms kRestMs = 60 * 1000;        // after a run that had nothing to do
constexpr Ms kAfterErrorMs = 5 * 60 * 1000;
constexpr const char* kStepRest = "swap-rest";
constexpr const char* kStepOn = "swap-on";

int64_t meminfo(const std::string& text, const std::string& name) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, name.size() + 1, name + ":") == 0) {
            return strtoll(line.c_str() + name.size() + 1, nullptr, 10) * 1024;
        }
    }
    return -1;
}

class SwapModule : public Module {
 public:
    explicit SwapModule(SwapHooks hooks) : hooks_(std::move(hooks)) {}

    const char* name() const override { return "Swap"; }

    void declare(Declarations& d) override {
        d.watch(kSettingKey)
            .watch(kTestKey)
            .watch(kReadyKey)
            .watch(update::kStateKey)
            .watch(usb::kVolumesSerialKey)
            .sleepStep(SleepPhase::PreSuspend, kSleepRank, kStepRest)
            .sleepStep(SleepPhase::PostWake, sleeprank::kWakePowerState - 1, kStepOn);
    }

    bool start(Context& ctx) override {
        if (ctx.store().get(kReadyKey) == "1") begin(ctx);   // this session follows another
        return true;
    }

    void stop(Context&) override { endJob(); }   // rcK takes everything away

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == kReadyKey) {
            if (value == "1" && !ready_) begin(ctx);
            return;
        }
        if (key == kSettingKey) ctx.log(std::string("Virtual Memory ") + (plan::settingOn(value.c_str()) ? "Automatic" : "Off"));
        waitUntil_ = 0;
        if (key == usb::kVolumesSerialKey) readDrive(ctx);
        if (ready_) look(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kLook) look(ctx);
    }

    // A game starts or comes back: reading everything back can wait.
    void onLaunchScreen(Context& ctx, const std::string&) override {
        if (job_ == "fold" || job_ == "release") endJob();
        if (ready_ && !asleep_) ctx.setTimerIn(kLook, 0);
    }
    void onLaunchEnded(Context& ctx) override {
        homeSince_ = ctx.now();
    }

    void onSleepStep(Context& ctx, SleepPhase, const std::string& id) override {
        if (id == kStepOn) {
            asleep_ = false;
            if (ready_) ctx.setTimerIn(kLook, 1000);
            return;
        }
        // Never a swapoff here: a sleep takes what is in use along.
        asleep_ = true;
        ctx.cancelTimer(kLook);
        if (pid_ <= 0) return;
        endJob();
        int status = 0;
        if (!hooks_.wait(pid_, kSleepWaitMs, &status)) {
            ctx.log("thimsy-swap " + job_ + " has not ended before the sleep");
            return;
        }
        if (status != -1) jobEnded(ctx, status);   // collected here, so not by the session
    }

    std::string releaseDrive(Context& ctx, const std::string& id) override {
        const std::string path = pathOf(ctx, id);
        // Also the drive that has the file and can no longer take one (it went read-only).
        if (!ready_ || path.empty() || (path != drive_ && !(file_ > 0 && path == placed_))) return "";
        // Also without a file: a cover that stays would keep the USB slot, and so the drive, in use.
        // What a game has there cannot be read back in a hurry, and it may need all the memory there is.
        if (file_ > 0 && ctx.launchOpen()) return kEjectRefused;
        if (pid_ > 0) {
            endJob();
            int status = 0;
            if (!hooks_.wait(pid_, kSleepWaitMs, &status)) return kEjectRefused;
            if (status != -1) jobEnded(ctx, status);
        }
        SpawnSpec s = specFor(ctx, {"release"});
        const int code = hooks_.run(s, kReleaseWaitMs);
        Result r;
        const bool said = lastResult(ctx, &r);
        unsure_ = !said;
        if (code != 0 || !said || !r.ok) {
            ctx.log("the drive cannot be let go: " + (said ? r.why : "exit " + std::to_string(code)));
            if (said) take(ctx, r);
            return kEjectRefused;
        }
        placed_.clear();
        letGo_ = path;   // not taken again while the eject is under way
        letGoUntil_ = ctx.now() + kRestMs;
        take(ctx, r);
        return "";
    }

 private:
    void begin(Context& ctx) {
        ready_ = true;
        homeSince_ = ctx.now();
        readDrive(ctx);
        run(ctx, "status", {});
        ctx.setTimerIn(kLook, 1000);   // also when that says nothing
    }

    std::string volumes(Context& ctx) const {
        std::string text;
        readFile(ctx.path(usb::kVolumesJson), &text);
        return text;
    }

    void readDrive(Context& ctx) {
        drive_ = swapDriveOf(volumes(ctx));
        if (drive_ != placed_ && file_ <= 0) placed_.clear();   // it has gone, or another is there now
        if (drive_ != tidied_) tidied_.clear();
    }

    std::string pathOf(Context& ctx, const std::string& id) const {
        json::Value doc;
        if (!json::parse(volumes(ctx), &doc)) return "";
        for (const json::Value& v : doc["volumes"].elements()) {
            if (v["id"].asString() == id) return v["path"].asString();
        }
        return "";
    }

    bool cardAllowed(Context& ctx) const {
        return plan::settingOn(ctx.store().get(kSettingKey).c_str()) &&
               (ctx.sysfs().exists(kMarker) || ctx.store().get(kTestKey) == "1");
    }

    // thimsy-update is writing the old and the new system on the same drive.
    static bool updateRuns(Context& ctx) {
        const std::string s = ctx.store().get(update::kStateKey);
        return s == "checking" || s == "writing" || s == "verifying";
    }

    // ---- The looks ----

    void look(Context& ctx) {
        if (!ready_ || asleep_) return;
        std::string text;
        const int64_t avail = readFile(ctx.path("/proc/meminfo"), &text) ? meminfo(text, "MemAvailable") : -1;
        const int64_t area = plan::areaBytes(meminfo(text, "MemTotal"));
        if (avail < 0 || area <= 0) return;
        const int64_t awake = ctx.now() / 1000;
        ages_.look(awake, bootSeconds(ctx, awake));
        setSwappiness(ctx, plan::swappinessFor(avail, area, swappiness_));
        const bool open = ctx.launchOpen();
        if (open) homeSince_ = ctx.now();
        lowLooks_ = plan::levelOf(avail, area) > 0 ? lowLooks_ + 1 : 0;
        if (pid_ <= 0) decide(ctx, avail, area, open);
        ctx.setTimerIn(kLook, plan::lookMs(open, avail, area));
    }

    void decide(Context& ctx, int64_t avail, int64_t area, bool open) {
        if (unsure_ || down_) {
            // A job ended half way: how do things stand, and compressed memory comes back if it went.
            if (ctx.now() >= waitUntil_) run(ctx, unsure_ ? "status" : "start", {});
            return;
        }
        if (updateRuns(ctx)) {
            // It needs the room, and the restart after it ends the file anyway. What a game has there stays.
            if (file_ > 0 && !open && ctx.now() >= waitUntil_) run(ctx, "release", {});
            return;
        }
        const bool letGo = drive_ == letGo_ && ctx.now() < letGoUntil_;
        if (!backing_ || size_ <= 0 || !cardAllowed(ctx)) {
            // Off: the file goes as soon as what is in it fits, which is when no game needs the memory.
            if (ctx.now() < waitUntil_ || (file_ > 0 && open)) return;
            if (!placed_.empty() || file_ > 0) {
                run(ctx, "release", {});
            } else if (!drive_.empty() && !letGo && tidied_ != drive_) {
                // A power cut may have left a file from when the card was used: "place" deletes it.
                tidied_ = drive_;
                if (ctx.sysfs().exists(swapFolderOf(drive_))) run(ctx, "place", {drive_});
            }
            return;
        }
        if (drive_.empty() || letGo || (!placed_.empty() && placed_ != drive_)) return;
        if (placed_.empty()) {
            if (ctx.now() >= waitUntil_) run(ctx, "place", {drive_});
            return;
        }
        int64_t total = 0, free = 0;
        const bool known = hooks_.space(ctx.path(placed_), &total, &free);
        const bool isShort = known && plan::driveShort(free, total);
        const int level = plan::levelOf(avail, area);
        if (isShort && file_ > 0 && ctx.now() >= trimAfter_) {
            trimAfter_ = ctx.now() + kHomeCheckMs;
            run(ctx, "trim", {"short"});
            return;
        }
        const bool pressing = level >= 3;
        if (known && !isShort && (level >= 2 || (level == 1 && lowLooks_ >= 2)) && (pressing || ctx.now() >= waitUntil_)) {
            write(ctx, area);
            return;
        }
        if (open || file_ <= 0 || ctx.now() - homeSince_ < plan::kFoldHomeMs || ctx.now() < homeCheck_) return;
        homeCheck_ = ctx.now() + kHomeCheckMs;
        if (plan::foldWanted(stored_, avail, used_ / plan::kPage, file_, area, isShort) && ctx.now() >= foldAfter_) {
            foldAfter_ = ctx.now() + plan::kFoldAgainMs;
            run(ctx, "fold", {});
        } else {
            // Told how much is in use; an empty file goes with it.
            run(ctx, "trim", {});
        }
    }

    void write(Context& ctx, int64_t area) {
        const int64_t awake = ctx.now() / 1000, boot = bootSeconds(ctx, awake);
        std::string ages;
        for (int64_t age : plan::kAges) ages += (ages.empty() ? "" : ",") + std::to_string(ages_.kernelAge(age, awake, boot));
        const int64_t budget = budget_.left(awake, area, false), urgent = budget_.left(awake, area, true);
        if (urgent <= 0) return;
        run(ctx, "write", {std::to_string(budget), std::to_string(urgent), ages});
    }

    // /proc/uptime counts the time asleep, ctx.now() does not.
    static int64_t bootSeconds(Context& ctx, int64_t awake) {
        std::string text;
        if (!readFile(ctx.path("/proc/uptime"), &text)) return awake;
        return std::max<int64_t>(awake, strtoll(text.c_str(), nullptr, 10));
    }

    void setSwappiness(Context& ctx, int value) {
        if (value == swappiness_) return;
        FILE* f = fopen(ctx.path(kSwappiness).c_str(), "we");
        if (!f) return;
        const bool ok = fprintf(f, "%d\n", value) > 0;
        if (fclose(f) == 0 && ok) swappiness_ = value;
    }

    // ---- The jobs ----

    SpawnSpec specFor(Context& ctx, const std::vector<std::string>& args) const {
        SpawnSpec s;
        s.argv = {ctx.tool(kTool)};
        s.argv.insert(s.argv.end(), args.begin(), args.end());
        s.logFile = ctx.path(kLog);
        return s;
    }

    void run(Context& ctx, const std::string& verb, const std::vector<std::string>& args) {
        std::vector<std::string> all{verb};
        all.insert(all.end(), args.begin(), args.end());
        job_ = verb;
        ended_ = false;
        wanted_ = verb == "place" ? args[0] : "";
        pid_ = ctx.spawn(specFor(ctx, all), [this, &ctx](pid_t, int status) { jobEnded(ctx, status); });
        if (pid_ <= 0) {
            pid_ = 0;
            waitUntil_ = ctx.now() + kAfterErrorMs;
            ctx.log("thimsy-swap could not be started");
        }
    }

    void endJob() {
        if (pid_ <= 0) return;
        ended_ = true;
        hooks_.signal(pid_, SIGTERM);
    }

    bool lastResult(Context& ctx, Result* r) const {
        std::string line;
        return readFile(ctx.path(kResult), &line) && parseResult(line, r);
    }

    void jobEnded(Context& ctx, int status) {
        if (pid_ <= 0) return;
        pid_ = 0;
        const std::string verb = std::exchange(job_, "");
        Result r;
        if (exitCodeOf(status) < 0 || !lastResult(ctx, &r)) {
            ctx.log("thimsy-swap " + verb + " ended without a result (" + std::to_string(exitCodeOf(status)) + ")");
            unsure_ = true;
            waitUntil_ = verb == "status" ? ctx.now() + kAfterErrorMs : 0;
            return;
        }
        unsure_ = false;
        budget_.add(ctx.now() / 1000, r.wrote);
        if (!r.ok && ended_) {   // as it was told to; no failure, and the next job need not wait
            waitUntil_ = 0;
            take(ctx, r);
            return;
        }
        if (!r.ok) {
            // Said once for each reason: compressed memory goes on, and it is tried again later.
            if (r.why != lastWhy_) ctx.log("thimsy-swap " + verb + ": " + r.why);
            lastWhy_ = r.why;
            take(ctx, r);
            waitUntil_ = down_ && verb != "start" ? 0 : ctx.now() + kAfterErrorMs;
            put(ctx, kStateKey, "error:" + r.why);
            return;
        }
        lastWhy_.clear();
        if (verb == "place") placed_ = wanted_ == drive_ ? drive_ : "";
        if (verb == "release") placed_.clear();
        // Nothing was old enough, the hour's writing is done, or the drive is full: not at every look.
        waitUntil_ = verb == "write" && !r.why.empty() ? ctx.now() + kRestMs : 0;
        if (verb == "status" && r.state != "off") {
            if (!r.backing) ctx.log("compressed memory without a card" + (r.why.empty() ? "" : ": " + r.why));
        }
        take(ctx, r);
        if (!asleep_) ctx.setTimerIn(kLook, verb == "write" ? 1000 : 0);
    }

    void take(Context& ctx, const Result& r) {
        down_ = r.state == "off";
        backing_ = r.backing;
        size_ = r.size;
        if (r.file != file_) {
            ctx.log("the swap file has " + std::to_string(r.file / plan::kMiB) + " MB, " +
                    std::to_string(r.used / plan::kMiB) + " MB of them in use");
        }
        file_ = r.file;
        used_ = r.used;
        stored_ = r.stored;
        put(ctx, kStateKey, r.state);
        put(ctx, kInUseKey, std::to_string(file_ / plan::kMiB));
    }

    static void put(Context& ctx, const char* key, const std::string& value) {
        if (ctx.store().get(key) != value) ctx.store().set(key, value);
    }

    const SwapHooks hooks_;
    bool ready_ = false, asleep_ = false;
    bool backing_ = false;
    bool down_ = false;       // the swap area is not in use, though it was
    bool unsure_ = false;     // a job ended without a word
    bool ended_ = false;      // the running job was told to end
    int64_t size_ = 0, file_ = 0, used_ = 0, stored_ = 0;
    std::string drive_;       // the one that may hold the file; "" for none
    std::string placed_;      // the one that has the folder
    std::string letGo_;       // being ejected, until letGoUntil_
    std::string tidied_;      // looked at for a left file, with the card not in use
    std::string wanted_;      // the running "place" job's
    pid_t pid_ = 0;
    std::string job_;
    int swappiness_ = -1;
    int lowLooks_ = 0;
    Ms letGoUntil_ = 0, waitUntil_ = 0, trimAfter_ = 0, homeCheck_ = 0, foldAfter_ = 0, homeSince_ = 0;
    std::string lastWhy_;
    plan::AgeClock ages_;
    plan::HourBudget budget_;
};

}  // namespace

std::unique_ptr<Module> makeSwapModule(SwapHooks hooks) {
    return std::unique_ptr<Module>(new SwapModule(std::move(hooks)));
}
std::unique_ptr<Module> makeSwapModule() {
    SwapHooks h;
    h.signal = [](pid_t pid, int sig) { kill(pid, sig); };
    h.wait = waitChild;
    h.run = [](const SpawnSpec& spec, int ms) { return runWait(spec, ms); };
    h.space = [](const std::string& path, int64_t* total, int64_t* free) {
        struct statvfs v;
        if (statvfs(path.c_str(), &v) != 0) return false;
        *total = static_cast<int64_t>(v.f_blocks) * static_cast<int64_t>(v.f_frsize);
        *free = static_cast<int64_t>(v.f_bavail) * static_cast<int64_t>(v.f_frsize);
        return true;
    };
    return makeSwapModule(std::move(h));
}

}  // namespace session
}  // namespace thimsy
