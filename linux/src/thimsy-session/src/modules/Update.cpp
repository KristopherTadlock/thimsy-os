// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Update.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/LateDrivers.h"
#include "io/Proc.h"
#include "io/RunPaths.h"
#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {

namespace update {

bool acceptablePath(const std::string& path) {
    static const std::string kRoot = "/storage/";
    const std::string suffix = kSuffix;
    if (path.size() <= kRoot.size() + suffix.size() || path.compare(0, kRoot.size(), kRoot) != 0) return false;
    if (path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    if (path.find('\n') != std::string::npos || path.find('\0') != std::string::npos) return false;
    std::istringstream parts(path.substr(1));
    std::string part;
    while (std::getline(parts, part, '/')) {
        if (part.empty() || part == "." || part == "..") return false;
    }
    return true;
}

bool trialBoot(const std::string& cmdline) {
    std::istringstream in(cmdline);
    std::string word;
    while (in >> word) {
        if (word == "thimsy.slot=next") return true;
    }
    return false;
}

}  // namespace update

namespace {

// /proc/cmdline: the kernel's own file.
std::string readSmall(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && out.size() < 65536) out.append(buf, n);
    fclose(f);
    return out;
}

// The first line of /run/thimsy/update/source, the file Nano's Linux Updater leaves in its own
// folder. Nano's user can put anything under that name, and the session reads it as root: a link
// is not followed and a FIFO not waited on (io/RunPaths.h), so neither another file's text nor a
// held loop comes of it. "" when it cannot be read; *why says so for the log.
std::string preparedSource(Context& ctx, std::string* why) {
    const std::string path = ctx.path(update::kPreparedSource);
    const size_t slash = path.rfind('/');
    std::string text;
    if (!readRegularIn(path.substr(0, slash), path.substr(slash + 1), update::kPreparedSourceMax, &text, why)) {
        return std::string();
    }
    return text.substr(0, text.find('\n'));
}

class UpdateModule : public Module {
 public:
    const char* name() const override { return "Update"; }

    void declare(Declarations& d) override {
        d.verb(update::kVerb).watch(update::kMenuShownKey).watch(update::kNanoCrashesKey).watch(update::kVolumesKey);
    }

    bool start(Context& ctx) override {
        trial_ = update::trialBoot(readSmall(ctx.path("/proc/cmdline")));
        crashes_ = atoi(ctx.store().get(update::kNanoCrashesKey).c_str());
        // A session that starts again after the menu showed still settles or commits once.
        if (ctx.store().get(update::kMenuShownKey) == "1") bootStep(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == update::kMenuShownKey && value == "1") bootStep(ctx);
        if (key == update::kVolumesKey) {
            drivesChanged_ = true;
            clearFiles(ctx);
        }
        if (key == update::kNanoCrashesKey && trial_ && !keeping_) nanoCrashed(ctx, atoi(value.c_str()));
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kQuietTimer) commit(ctx);
        if (id == kRestartTimer) {
            restartDue_ = false;
            ctx.dozeReasonChanged();
        }
        if (id != kMarksTimer) return;
        if (!servicesDone(ctx)) {
            if (++looks_ == 60) ctx.log("this boot is an update's trial and its services have not finished yet: it is not kept");
            ctx.setTimerIn(kMarksTimer, update::kMarksPollMs);
            return;
        }
        ctx.log("this boot is an update's trial: the services have started, it is kept in 10 s");
        ctx.setTimerIn(kQuietTimer, update::kQuietMs);
    }

    // A clean switch-off once the services have started keeps the update too: a user who only looks at
    // the new system for a moment did see it work. One before that, or after a crash
    // of the menu, costs a try.
    Ms beforeShutdown(Context& ctx) override {
        if (trialOpen_ && crashes_ == 0 && servicesDone(ctx)) commit(ctx);
        return bootPid_ > 0 ? update::kCommitWaitMs : 0;
    }
    bool holdsShutdown(Context&) override { return bootPid_ > 0; }

    std::string onRequest(Context& ctx, const Request& r) override {
        // The running apply keeps writing the state; a second request leaves it alone.
        if (applyPid_ > 0) return "error:an update is being written";
        // Every other refusal writes a reason Nano knows, so its progress screen says it at once
        // instead of waiting out its queued timeout (linux/docs/update.md, Reasons).
        std::string path = r.arg;
        if (path.empty()) path = ctx.store().get(update::kPackageKey);
        // A path from the request or the key is the asker's own text and is named in the answer.
        // One from the file is not: the answer goes to a key every user can read.
        bool fromFile = false;
        if (path.empty()) {
            fromFile = true;
            std::string why;
            path = preparedSource(ctx, &why);
            if (!why.empty()) ctx.log("update: no prepared source: " + why);
        }
        if (!update::acceptablePath(path)) {
            ctx.store().set(update::kStateKey, "failed:nofile");
            return "error:not an update file under /storage" + (fromFile ? std::string() : ": " + path);
        }
        struct stat st;
        if (stat(ctx.path(path).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            ctx.store().set(update::kStateKey, "failed:nofile");
            return "error:no file" + (fromFile ? std::string() : " " + path);
        }
        if (bootPid_ > 0) {
            ctx.store().set(update::kStateKey, "failed:busy");
            return "error:the last update is still being settled";
        }
        ctx.store().set(update::kStateKey, "checking");
        ctx.store().set(update::kProgressKey, "0");
        std::vector<std::string> args = {"apply", ctx.path(path)};
        if (ctx.store().get(update::kNoBackupKey) == "1") args.insert(args.begin() + 1, "--without-backup");
        ctx.store().set(update::kNoBackupKey, "");   // the answer was for this one
        const pid_t pid = run(ctx, args, [this](Context& c, int code) {
            applyPid_ = 0;
            c.dozeReasonChanged();
            const std::string state = c.store().get(update::kStateKey);
            if (code == 0 && state == "ready") {
                // Nano asks for the restart next. A doze that ended here would suspend before it can.
                restartDue_ = true;
                c.setTimerIn(kRestartTimer, update::kRestartWaitMs);
                c.log("update written; it is installed at the next start");
                return;
            }
            if (state.compare(0, 7, "failed:") != 0) c.store().set(update::kStateKey, "failed:crashed");
            c.log("thimsy-update apply exited " + std::to_string(code) + " (" + c.store().get(update::kStateKey) + ")");
        });
        if (pid < 0) {
            ctx.store().set(update::kStateKey, "failed:crashed");
            return "error:could not start thimsy-update";
        }
        applyPid_ = pid;
        restartDue_ = false;
        ctx.cancelTimer(kRestartTimer);
        ctx.dozeReasonChanged();
        ctx.log("writing the update " + path);
        return "ok";
    }

    std::string dozeReason(Context&) override {
        if (applyPid_ > 0) return "a system update is being written";
        if (restartDue_) return "a system update waits for the restart";
        return bootPid_ > 0 ? "a system update is being settled" : "";
    }

 private:
    static constexpr int kMarksTimer = 1;
    static constexpr int kQuietTimer = 2;
    static constexpr int kRestartTimer = 3;
    using Done = std::function<void(Context&, int code)>;

    pid_t run(Context& ctx, std::vector<std::string> args, Done done) {
        SpawnSpec s;
        s.argv.push_back(ctx.tool(update::kTool));
        for (std::string& a : args) s.argv.push_back(std::move(a));
        s.logFile = ctx.path(update::kLog);
        Context* c = &ctx;
        return ctx.spawn(s, [c, done](pid_t, int status) { done(*c, exitCodeOf(status)); });
    }

    // rcD has run its last script, and the drivers it left to the background have loaded. The marks
    // themselves, not the session's sys.thimsy.boot.deferred_done: that key is also set when rcD
    // could not start or did not end, so that nothing waits for it for ever.
    static bool servicesDone(Context& ctx) {
        const Sysfs& fs = ctx.sysfs();
        return fs.exists(std::string(bootmarks::kDir) + "/" + bootmarks::kDeferredDone) && !lateDriversPending(fs);
    }

    // Once per session, once the menu shows: settle, or begin a trial boot's wait for its commit.
    void bootStep(Context& ctx) {
        if (bootDone_) return;
        bootDone_ = true;
        if (trial_) {
            trialOpen_ = true;
            ctx.setTimerIn(kMarksTimer, 0);
            return;
        }
        runStep(ctx, "settle");
    }

    void nanoCrashed(Context& ctx, int crashes) {
        if (crashes <= crashes_) return;
        crashes_ = crashes;
        if (crashes == update::kCrashesMost) {
            ctx.log("this boot is an update's trial and the menu has crashed " + std::to_string(crashes) + " times: restarting");
            ctx.request("reboot");
            return;
        }
        if (!trialOpen_) return;
        ctx.log("this boot is an update's trial and the menu has crashed: the wait starts again");
        ctx.cancelTimer(kQuietTimer);
        ctx.setTimerIn(kMarksTimer, update::kMarksPollMs);
    }

    void commit(Context& ctx) {
        if (!trialOpen_) return;
        trialOpen_ = false;
        keeping_ = true;
        ctx.cancelTimer(kMarksTimer);
        ctx.cancelTimer(kQuietTimer);
        ctx.log("this boot is an update's trial: committing it");
        runStep(ctx, "commit");
    }

    // The last step left the update's files on the games drive, and the drives have changed since it began.
    void clearFiles(Context& ctx) {
        if (filesLeft_ && drivesChanged_ && bootPid_ == 0 && applyPid_ == 0) runStep(ctx, "settle");
    }

    void runStep(Context& ctx, const char* step) {
        filesLeft_ = drivesChanged_ = false;
        const pid_t pid = run(ctx, {step}, [this, step](Context& c, int code) {
            bootPid_ = 0;
            c.dozeReasonChanged();
            if (code == update::kFilesLeft) {
                filesLeft_ = true;
                clearFiles(c);
                return;
            }
            if (code != 0) c.log(std::string("thimsy-update ") + step + " exited " + std::to_string(code));
        });
        if (pid < 0) {
            ctx.log(std::string("could not start thimsy-update ") + step);
            return;
        }
        bootPid_ = pid;
        ctx.dozeReasonChanged();
    }

    bool trial_ = false;
    bool keeping_ = false;     // a trial's commit has begun
    int crashes_ = 0;          // of Nano, on this boot
    bool bootDone_ = false;
    int looks_ = 0;            // for the services' marks, without finding them
    bool trialOpen_ = false;   // a trial boot whose menu has shown and whose commit has not begun
    bool filesLeft_ = false;       // the update's files are still on the games drive
    bool drivesChanged_ = false;   // since the last step began
    bool restartDue_ = false;      // an update is written and Nano has not restarted the device yet
    pid_t applyPid_ = 0;
    pid_t bootPid_ = 0;
};

}  // namespace

std::unique_ptr<Module> makeUpdateModule() { return std::unique_ptr<Module>(new UpdateModule()); }

}  // namespace session
}  // namespace thimsy
