// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Perf.h"

#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace perf {

bool validMode(const std::string& mode) { return mode == "stock" || mode == "max" || mode == "powersave"; }

std::string actionFor(const State& s) {
    if (s.fixed) return "fixedperf-on";
    if (s.saver) return "perf-powersave";
    if (s.starting && (s.mode == "stock" || !validMode(s.mode))) return "perf-max";
    return "perf-" + (validMode(s.mode) ? s.mode : std::string("stock"));
}

std::set<std::string> hookActions(const std::string& hookText) {
    static const std::string kTag = "# thimsy-hook-actions:";
    std::set<std::string> out;
    size_t pos = 0;
    for (int n = 0; n < 64 && pos < hookText.size(); ++n) {
        size_t end = hookText.find('\n', pos);
        if (end == std::string::npos) end = hookText.size();
        const std::string line = hookText.substr(pos, end - pos);
        pos = end + 1;
        if (line.compare(0, kTag.size(), kTag) != 0) continue;
        size_t i = kTag.size();
        while (i < line.size()) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            size_t j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
            if (j > i) out.insert(line.substr(i, j - i));
            i = j;
        }
        break;
    }
    return out;
}

bool chargerOnline(const Sysfs& sysfs) {
    static const std::string kDir = "/sys/class/power_supply";
    for (const std::string& name : sysfs.list(kDir)) {
        std::string type;
        std::string online;
        if (!sysfs.readLine(kDir + "/" + name + "/type", &type) || type == "Battery") continue;
        if (sysfs.readLine(kDir + "/" + name + "/online", &online) && online == "1") return true;
    }
    return false;
}

}  // namespace perf

namespace {

using perf::State;

constexpr int kStartOverTimer = 1;     // the boot: Nano's menu never showed
constexpr int kProgramStartTimer = 2;  // a launched program whose first frame nobody reported
constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";

class PerfModule : public Module {
 public:
    const char* name() const override { return "Perf"; }

    void declare(Declarations& d) override {
        d.verb("perf:")
            .uevents("power_supply")
            .watch(perf::kSaverKey)
            .watch(perf::kMenuShownKey)
            .watch(perf::kFirstFrameKey)
            .watch(perf::kGamePidKey)
            .watch(perf::kGameDrawnKey)
            // Just after the hook's sleep-post: the clocks the user chose come back with the screen.
            .sleepStep(SleepPhase::PostWake, sleeprank::kWakeFamilyHook + 10, "reapply");
    }

    bool start(Context& ctx) override {
        const std::string& family = ctx.family();
        if (!family.empty()) hook_ = "/usr/share/thimsy/family/" + family + "/hook";
        std::string text;
        if (!hook_.empty() && ctx.sysfs().readAll(hook_, &text)) {
            actions_ = perf::hookActions(text);
        } else {
            ctx.log("no family hook" + (family.empty() ? std::string() : " for " + family) +
                    ": the performance modes do nothing here");
            hook_.clear();
        }
        if (!hook_.empty() && actions_.count("perf-max") == 0) {
            ctx.log("the family hook lists no perf-<mode> actions: Performance Mode stays hidden (Cap::CpuProfiles)");
        }

        ConfigStore& st = ctx.store();
        // A respawned session keeps the state it published; a fresh boot starts from Nano's key.
        std::string mode = st.get(perf::kModeKey);
        if (!perf::validMode(mode)) mode = st.get(perf::kUserModeKey);
        state_.mode = perf::validMode(mode) ? mode : "stock";
        state_.fixed = st.get(perf::kFixedKey) == "1";
        state_.saver = st.get(perf::kSaverKey) == "1";
        charger_ = perf::chargerOnline(ctx.sysfs());
        if (state_.saver && charger_) refuseSaver(ctx, "a charger is connected");
        publish(ctx);
        if (st.get(perf::kMenuShownKey) == "1") {
            apply(ctx);   // a session started again after the start was over
        } else {
            starting_ = true;
            ctx.log("mode " + state_.mode + "; " + perf::actionFor(state_) + " applies once the menu shows");
            // Nano ran already when a session started again: its time counts from now.
            if (!st.get(perf::kFirstFrameKey).empty()) ctx.setTimerIn(kStartOverTimer, perf::kStartOverMs);
        }
        return true;
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        const std::string& arg = r.arg;
        if (perf::validMode(arg)) {
            state_.mode = arg;
            publish(ctx);
            ctx.log("mode " + arg);
            if (hook_.empty()) return "error:no family hook";   // the mode is kept all the same
            if (!apply(ctx)) return "error:the family hook has no " + perf::actionFor(state_);
            return "ok";
        }
        if (arg == "fixed-on" || arg == "fixed-off") {
            if (hook_.empty()) return "error:no family hook";
            setFixed(ctx, arg == "fixed-on");
            return "ok";
        }
        return "error:unknown performance mode '" + arg + "'";
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == perf::kMenuShownKey) {
            if (starting_ && value == "1") apply(ctx);
            return;
        }
        if (key == perf::kFirstFrameKey) {
            // The session writes 0 as it starts Nano: the longest the full clock may last.
            if (starting_ && !ctx.timerSet(kStartOverTimer)) ctx.setTimerIn(kStartOverTimer, perf::kStartOverMs);
            return;
        }
        if (key == perf::kGamePidKey) {
            // Nano's menu over a game asks for the fixed mode and goes with the game when Close Game ends
            // it, before it could let the mode go (CU-ARCD-SLEEP-9).
            if (value.empty() && state_.fixed) {
                ctx.log("the program ended: the fixed mode ends");
                setFixed(ctx, false);
            }
            setStarting(ctx, !value.empty() && ctx.store().get(perf::kGameDrawnKey).empty());
            return;
        }
        if (key == perf::kGameDrawnKey) {
            if (!value.empty()) setStarting(ctx, false);
            return;
        }
        if (key != perf::kSaverKey) return;
        const bool on = value == "1";
        if (on == state_.saver) return;
        if (on && charger_) {
            refuseSaver(ctx, "a charger is connected");
            return;
        }
        state_.saver = on;
        ctx.log(std::string("Battery Saver ") + (on ? "on" : "off"));
        publish(ctx);
        apply(ctx);
    }

    void setFixed(Context& ctx, bool on) {
        state_.fixed = on;
        publish(ctx);
        queue(ctx, on ? "fixedperf-on" : "fixedperf-off");
        if (!on) apply(ctx);   // the kept mode (or the saver) again
    }

    void onUevent(Context& ctx, const Uevent&) override {
        // Re-read every supply: one event names one supply, and a battery's own events say nothing
        // about the charger. power_supply events come every few seconds at most.
        const bool online = perf::chargerOnline(ctx.sysfs());
        if (online && !charger_ && state_.saver) {
            charger_ = true;
            refuseSaver(ctx, "a charger came online");
            publish(ctx);
            apply(ctx);
            return;
        }
        charger_ = online;
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kProgramStartTimer) {
            setStarting(ctx, false);
            return;
        }
        if (id != kStartOverTimer || !starting_) return;
        ctx.log("no menu " + std::to_string(perf::kStartOverMs / 1000) + " s after Nano started: the full clock ends");
        apply(ctx);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override {
        if (phase == SleepPhase::PostWake && id == "reapply") apply(ctx);
    }

 private:
    // A program starts, or it has drawn, ended or taken too long. The hook runs only when that changes
    // the action: not in max, powersave, Battery Saver or the fixed mode.
    void setStarting(Context& ctx, bool on) {
        if (on && actions_.count("perf-max") == 0) return;
        if (on) ctx.setTimerIn(kProgramStartTimer, perf::kStartBoostMs);
        if (on == state_.starting) return;
        if (!on) ctx.cancelTimer(kProgramStartTimer);
        const std::string before = perf::actionFor(state_);
        state_.starting = on;
        if (perf::actionFor(state_) == before) return;
        publish(ctx);
        apply(ctx);
    }

    // Battery Saver off, as Android's PowerManagerService does while powered. The key's change comes
    // back through the watch and finds the state already off.
    void refuseSaver(Context& ctx, const std::string& why) {
        state_.saver = false;
        ctx.log("Battery Saver off: " + why + " (as on Android)");
        if (!ctx.store().set(perf::kSaverKey, "0")) ctx.log("could not write " + std::string(perf::kSaverKey));
    }

    bool offers(const std::string& action) const {
        if (hook_.empty()) return false;
        // fixedperf-on/off predate the actions line (G9-13): every hook that has a fixed mode runs them.
        if (action == "fixedperf-on" || action == "fixedperf-off") return true;
        return actions_.count(action) > 0;
    }

    void publish(Context& ctx) {
        ConfigStore& st = ctx.store();
        const std::string action = perf::actionFor(state_);
        st.set(perf::kModeKey, state_.mode);
        st.set(perf::kActionKey, offers(action) ? action : std::string());
        st.set(perf::kFixedKey, state_.fixed ? "1" : "");
    }

    // Runs the action the state calls for. False when the hook does not offer it.
    bool apply(Context& ctx) {
        starting_ = false;
        ctx.cancelTimer(kStartOverTimer);
        const std::string action = perf::actionFor(state_);
        if (!offers(action)) {
            if (!hook_.empty()) ctx.log("the family hook has no " + action);
            return false;
        }
        queue(ctx, action);
        return true;
    }

    static bool isProfile(const std::string& a) { return a.compare(0, 5, "perf-") == 0 || a == "fixedperf-on"; }

    void queue(Context& ctx, const std::string& action) {
        if (running_) {
            if (!pending_.empty() && pending_.back() == action) return;
            // Only the newest profile matters: one still waiting is replaced.
            if (!pending_.empty() && isProfile(pending_.back()) && isProfile(action)) {
                pending_.back() = action;
                return;
            }
            pending_.push_back(action);
            return;
        }
        run(ctx, action);
    }

    void run(Context& ctx, const std::string& action) {
        SpawnSpec s;
        s.argv = {"sh", ctx.path(hook_), action};
        s.logFile = ctx.path(kToolsLog);
        running_ = true;
        const pid_t pid = ctx.spawn(s, [this, &ctx, action](pid_t, int status) {
            const int code = exitCodeOf(status);
            if (code != 0) ctx.log("hook " + action + " exited " + std::to_string(code));
            next(ctx);
        });
        if (pid < 0) {
            ctx.log("could not run the hook's " + action);
            next(ctx);
            return;
        }
        ctx.log("hook " + action);
    }

    void next(Context& ctx) {
        running_ = false;
        if (pending_.empty()) return;
        const std::string a = pending_.front();
        pending_.pop_front();
        run(ctx, a);
    }

    std::string hook_;                 // the family hook's path; "" when there is none
    std::set<std::string> actions_;    // what its actions line lists
    State state_;
    bool starting_ = false;            // the hook's boot clocks hold: nothing has been applied yet
    bool charger_ = false;
    bool running_ = false;
    std::deque<std::string> pending_;
};

}  // namespace

std::unique_ptr<Module> makePerfModule() { return std::unique_ptr<Module>(new PerfModule()); }

}  // namespace session
}  // namespace thimsy
