// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Session modules (core/Module.h): a fake module driven through ModuleHost with a fake clock, a
// temporary config store and a fake Services: its verb (now and answered later), a uevent of the
// subsystem it declared, key watches on a run key and on persist.* keys, timers, its sleep steps in
// the sleep plan, a doze reason, and its environment contributions. Also the pieces the host builds
// on: the module verb table, the uevent subsystem filter and Env.
#include <dirent.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/Module.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "gtest/gtest.h"
#include "io/Netlink.h"
#include "io/Sysfs.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-module-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

// The session's side, faked: a real store in a temporary directory, a clock the test moves, and
// records of what the modules asked for.
class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
        json::parse("{\"fan\": {\"pwm\": \"/sys/class/hwmon/hwmon0/pwm1\"}}", &device_);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        const pid_t pid = nextPid++;
        spawned.push_back(spec);
        exits[pid] = onExit;
        return pid;
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request& r, const std::string& result) override {
        answers.push_back(doneValue(r, result));
    }
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override { ++dozeChanges; }
    Env gameEnvironment(const GameInfo& game) override {
        Env env;
        env.set("GALLIUM_DRIVER", "softpipe");
        if (host) host->gameEnvironment(game, env);
        return env;
    }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 10000;
    ModuleHost* host = nullptr;
    pid_t nextPid = 500;
    std::vector<SpawnSpec> spawned;
    std::map<pid_t, ExitFn> exits;
    std::vector<std::string> logs;
    std::vector<std::string> requests;
    std::vector<std::string> answers;
    int dozeChanges = 0;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "h700";
};

// What the fake module saw.
struct Seen {
    bool started = false;
    bool stopped = false;
    std::vector<std::string> requests;   // name + "|" + arg
    std::vector<std::string> uevents;    // action + " " + subsystem
    std::vector<std::string> keys;       // key + "=" + value
    std::vector<Ms> timers;              // the clock at each timer
    std::vector<std::string> steps;      // "pre:<id>" or "post:<id>"
    std::vector<std::string> exits;      // "<pid>:<status>"
    Request later;                       // the request it answers later
    std::string fanPwm;                  // device.json, read at start
    std::string doze;                    // its doze reason
};

class Probe : public Module {
 public:
    explicit Probe(Seen* seen) : seen_(seen) {}
    const char* name() const override { return "Probe"; }
    void declare(Declarations& d) override {
        d.verb("probe:")
            .verb("probe-later")
            .uevents("power_supply")
            .watch("sys.test.mode")
            .watch("persist.test.")
            .sleepStep(SleepPhase::PreSuspend, sleeprank::kBacklight, "pre")
            .sleepStep(SleepPhase::PostWake, sleeprank::kWakeBacklight + 50, "post")
            .sleepStep(SleepPhase::PreSuspend, 5000, "last");
    }
    bool start(Context& ctx) override {
        seen_->started = true;
        seen_->fanPwm = ctx.device()["fan"]["pwm"].asString("");
        ctx.setTimerIn(1, 1000);
        return true;
    }
    void stop(Context&) override { seen_->stopped = true; }
    std::string onRequest(Context& ctx, const Request& r) override {
        seen_->requests.push_back(r.name + "|" + r.arg);
        if (r.name == "probe-later") {
            seen_->later = r;
            return "";
        }
        if (r.arg == "fail") return "error:asked to fail";
        if (r.arg == "sleep") ctx.request("sleep");
        if (r.arg == "again") ctx.hearNextWrite("sys.test.mode");
        if (r.arg == "run") {
            SpawnSpec s;
            s.argv = {ctx.tool("probe-tool")};
            ctx.spawn(s, [this](pid_t pid, int st) {
                seen_->exits.push_back(std::to_string(pid) + ":" + std::to_string(st));
            });
        }
        return "ok";
    }
    void onUevent(Context& ctx, const Uevent& ev) override {
        seen_->uevents.push_back(ev.action + " " + ev.subsystem);
        // A request it took with "" is answered once something happens, as a real one would be.
        if (!seen_->later.name.empty()) {
            ctx.answer(seen_->later, "ok");
            seen_->later = Request();
        }
    }
    void onKeyChanged(Context&, const std::string& key, const std::string& value) override {
        seen_->keys.push_back(key + "=" + value);
    }
    void onTimer(Context& ctx, int id) override {
        if (id != 1) return;
        seen_->timers.push_back(ctx.now());
        if (seen_->timers.size() < 3) ctx.setTimerIn(1, 1000);
    }
    void nanoEnvironment(Context&, Env& env) override {
        env.set("PROBE", "1");
        env.set("ALSA_CARD", "9");
    }
    void gameEnvironment(Context&, const GameInfo& game, Env& env) override {
        if (game.hook == "off") return;
        env.append("LD_PRELOAD", game.abi == "armhf" ? "/usr/lib32/probe.so" : "/usr/lib/probe.so");
    }
    void onSleepStep(Context&, SleepPhase phase, const std::string& id) override {
        seen_->steps.push_back(std::string(phase == SleepPhase::PreSuspend ? "pre:" : "post:") + id);
    }
    std::string dozeReason(Context&) override { return seen_->doze; }

 private:
    Seen* seen_;
};

// Sorts before Probe; its claims on "sleep" and "probe:" are refused; it throws on a uevent.
class Alpha : public Module {
 public:
    const char* name() const override { return "Alpha"; }
    void declare(Declarations& d) override {
        d.verb("sleep").verb("probe:").verb("eject:x").verb("alpha").uevents("power_supply").uevents("drm");
    }
    void onUevent(Context&, const Uevent&) override { throw std::runtime_error("boom"); }
    void nanoEnvironment(Context&, Env& env) override { env.set("PROBE", "0"); }
    std::string onRequest(Context&, const Request&) override { return "ok"; }
};

// Its start fails: it is left out.
class Broken : public Module {
 public:
    const char* name() const override { return "Broken"; }
    void declare(Declarations& d) override { d.verb("broken").uevents("extcon").watch("persist.broken.key"); }
    bool start(Context& ctx) override {
        ctx.setTimerIn(7, 10);
        return false;
    }
    void onUevent(Context&, const Uevent&) override { ADD_FAILURE() << "a module that did not start got a uevent"; }
};

// Tells of its start, its stop and its timers in a list it shares with others of its kind. The test
// sets its timers through ctx.
class Teller : public Module {
 public:
    Teller(const char* name, std::vector<std::string>* told, bool starts = true)
        : name_(name), told_(told), starts_(starts) {}
    const char* name() const override { return name_; }
    bool start(Context& c) override {
        ctx = &c;
        told_->push_back(std::string("start ") + name_);
        return starts_;
    }
    void stop(Context&) override { told_->push_back(std::string("stop ") + name_); }
    void onTimer(Context&, int id) override { told_->push_back(std::string(name_) + " " + std::to_string(id)); }

    Context* ctx = nullptr;

 private:
    const char* name_;
    std::vector<std::string>* told_;
    bool starts_;
};

Uevent event(const std::string& action, const std::string& subsystem) {
    Uevent ev;
    ev.action = action;
    ev.subsystem = subsystem;
    ev.devpath = "/devices/fake/x";
    return ev;
}

class ModuleHostTest : public testing::Test {
 protected:
    void SetUp() override {
        std::vector<std::unique_ptr<Module>> mods;
        mods.emplace_back(new Probe(&seen));
        mods.emplace_back(new Broken());
        mods.emplace_back(new Alpha());
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        services.store().set("sys.test.mode", "a");
        services.store().set("persist.test.one", "1");
        host->start(services);
    }
    void TearDown() override { host->stop(); }

    Request parse(const std::string& value) {
        Request r;
        std::string err;
        EXPECT_TRUE(parseRequest(value, &r, &err, &host->verbs())) << value << ": " << err;
        return r;
    }

    FakeServices services;
    Seen seen;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// ---- The pieces --------------------------------------------------------------------------------

TEST(VerbTable, ClaimsAndMatches) {
    VerbTable t;
    std::string err;
    EXPECT_TRUE(t.add("perf:", 0));
    EXPECT_TRUE(t.add("launch", 1));
    EXPECT_TRUE(t.add("reboot:safe", 2));
    EXPECT_TRUE(t.add("perf:fixed-", 3));
    EXPECT_FALSE(t.add("perf:", 4, &err));   // claimed
    EXPECT_NE(err.find("claimed"), std::string::npos);
    EXPECT_FALSE(t.add("sleep", 4));          // a built-in's bare name
    EXPECT_FALSE(t.add("eject:x", 4));        // a built-in that takes an argument
    EXPECT_FALSE(t.add("brightness:", 4));
    EXPECT_FALSE(t.add("17:x", 4));           // reads as a sequence number
    EXPECT_FALSE(t.add("a b", 4));
    EXPECT_FALSE(t.add(":x", 4));
    EXPECT_FALSE(t.add("", 4));

    std::string name, arg;
    EXPECT_EQ(t.match("perf:max", &name, &arg), 0);
    EXPECT_EQ(name, "perf:");
    EXPECT_EQ(arg, "max");
    EXPECT_EQ(t.match("perf:fixed-on", &name, &arg), 3);   // the longest prefix
    EXPECT_EQ(arg, "on");
    EXPECT_EQ(t.match("launch", &name, &arg), 1);
    EXPECT_EQ(arg, "");
    EXPECT_EQ(t.match("launch:now", &name, &arg), 1);
    EXPECT_EQ(arg, "now");
    EXPECT_EQ(t.match("launcher", &name, &arg), -1);
    EXPECT_EQ(t.match("reboot:safe", &name, &arg), 2);
    EXPECT_EQ(t.match("reboot:safely", &name, &arg), -1);
    EXPECT_EQ(t.match("perf", &name, &arg), -1);
}

TEST(VerbTable, BuiltInsWinAndModuleRequestsParse) {
    VerbTable t;
    ASSERT_TRUE(t.add("reboot:safe", 0));
    ASSERT_TRUE(t.add("perf:", 1));
    Request r;
    std::string err;
    ASSERT_TRUE(parseRequest("reboot", &r, &err, &t));
    EXPECT_EQ(r.verb, Verb::Reboot);
    ASSERT_TRUE(parseRequest("12:reboot:safe", &r, &err, &t));
    EXPECT_EQ(r.verb, Verb::Module);
    EXPECT_EQ(r.module, 0);
    EXPECT_EQ(r.seq, "12");
    EXPECT_EQ(r.name, "reboot:safe");
    EXPECT_EQ(r.arg, "");
    ASSERT_TRUE(parseRequest("perf:max", &r, &err, &t));
    EXPECT_EQ(r.module, 1);
    EXPECT_EQ(doneValue(r, "ok"), "perf:ok");   // unnumbered: the prefix without its ':'
    // Without the table the built-in errors stay as they were.
    EXPECT_FALSE(parseRequest("reboot:safe", &r, &err));
    EXPECT_NE(err.find("takes no argument"), std::string::npos);
    EXPECT_FALSE(parseRequest("dance", &r, &err, &t));
    EXPECT_NE(err.find("unknown"), std::string::npos);
    EXPECT_FALSE(parseRequest(std::string("perf:m\x01x"), &r, &err, &t));   // control bytes
    EXPECT_STREQ(toString(Verb::Module), "module");
}

TEST(SubsystemFilter, DropsWhatNobodyWants) {
    SubsystemFilter all;
    EXPECT_TRUE(all.wants("anything"));
    SubsystemFilter f({"block", "input"});
    f.add("power_supply");
    EXPECT_TRUE(f.wants("block"));
    EXPECT_TRUE(f.wants("power_supply"));
    EXPECT_FALSE(f.wants("drm"));
    EXPECT_FALSE(f.wants(""));

    const std::string msg = std::string("change@/devices/platform/axp/power_supply/battery") + '\0' +
                            "ACTION=change" + '\0' + "DEVPATH=/devices/platform/axp/power_supply/battery" +
                            '\0' + "SUBSYSTEM=power_supply" + '\0' + "POWER_SUPPLY_CAPACITY=55" + '\0';
    EXPECT_EQ(std::string(rawSubsystem(msg.data(), msg.size())), "power_supply");
    const std::string none = std::string("add@/devices/x") + '\0' + "ACTION=add" + '\0';
    EXPECT_EQ(std::string(rawSubsystem(none.data(), none.size())), "");
    // A value that only contains the key is not the key.
    const std::string tricky =
        std::string("add@/devices/x") + '\0' + "X=SUBSYSTEM=drm" + '\0' + "SUBSYSTEM=block";
    EXPECT_EQ(std::string(rawSubsystem(tricky.data(), tricky.size())), "block");
}

TEST(Env, SetAppendAndEntries) {
    Env e;
    EXPECT_TRUE(e.setEntry("GALLIUM_DRIVER=softpipe"));
    EXPECT_TRUE(e.set("ALSA_CARD", "1"));
    EXPECT_TRUE(e.set("ALSA_CARD", "0"));   // replaced in place
    EXPECT_TRUE(e.append("LD_PRELOAD", "/a.so"));
    EXPECT_TRUE(e.append("LD_PRELOAD", "/b.so"));
    EXPECT_TRUE(e.prepend("LD_PRELOAD", "/first.so"));
    EXPECT_FALSE(e.set("1BAD", "x"));
    EXPECT_FALSE(e.set("A-B", "x"));
    EXPECT_FALSE(e.set("NL", "a\nb"));
    EXPECT_FALSE(e.setEntry("NOEQUALS"));
    EXPECT_EQ(e.entries(), (std::vector<std::string>{"GALLIUM_DRIVER=softpipe", "ALSA_CARD=0",
                                                     "LD_PRELOAD=/first.so:/a.so:/b.so"}));
    e.unset("ALSA_CARD");
    EXPECT_FALSE(e.has("ALSA_CARD"));
    EXPECT_EQ(e.get("ALSA_CARD"), "");
    EXPECT_TRUE(isEnvName("_X1"));
    EXPECT_FALSE(isEnvName(""));
    EXPECT_TRUE(e.setEntry("OPTS=a=1,b=2"));   // the name ends at the first '='
    EXPECT_EQ(e.get("OPTS"), "a=1,b=2");
}

TEST(KeyPatterns, KeysAndPrefixes) {
    EXPECT_TRUE(keyPatternMatches("sys.thimsy.dock.idle", "sys.thimsy.dock.idle"));
    EXPECT_FALSE(keyPatternMatches("sys.thimsy.dock.idle", "sys.thimsy.dock.idle2"));
    EXPECT_TRUE(keyPatternMatches("persist.test.", "persist.test.one"));
    EXPECT_FALSE(keyPatternMatches("persist.test.", "persist.test."));
    EXPECT_FALSE(keyPatternMatches("persist.test.", "persist.testx"));
    EXPECT_TRUE(keyPatternMatches("persist.sys.gammaeq*", "persist.sys.gammaeq_band1"));
    EXPECT_FALSE(keyPatternMatches("", "x"));
}

TEST(SleepPlanModules, StepsGoInByRank) {
    SleepContext c;
    c.gamePgid = 1234;
    c.hasBacklight = true;
    c.hasFamilyHook = true;
    c.stateOffered = "freeze mem";
    const SleepPlan plain = planSleep(c);
    ModuleStep a;
    a.phase = SleepPhase::PreSuspend;
    a.rank = sleeprank::kBacklight;   // after the backlight, before the game stops
    a.hook = 0;
    a.module = "Probe";
    a.id = "pre";
    ModuleStep b = a;
    b.rank = 5000;   // clamped: just before the suspend
    b.hook = 1;
    b.id = "last";
    ModuleStep early = a;
    early.rank = -10;   // before everything
    early.hook = 2;
    early.id = "first";
    ModuleStep w = a;
    w.phase = SleepPhase::PostWake;
    w.rank = 2000;   // clamped: just before power.state=awake
    w.hook = 3;
    w.id = "post";
    c.moduleSteps = {b, a, early, w};
    const SleepPlan p = planSleep(c);
    ASSERT_EQ(p.sleep.size(), plain.sleep.size() + 3);
    EXPECT_EQ(describe(p.sleep[0]), "module Probe first");
    EXPECT_EQ(describe(p.sleep[1]), "set sys.thimsy.power.state=sleeping");
    EXPECT_EQ(describe(p.sleep[2]), "backlight off");
    EXPECT_EQ(describe(p.sleep[3]), "module Probe pre");
    EXPECT_EQ(describe(p.sleep[4]), "signal group 1234 STOP");
    EXPECT_EQ(describe(p.sleep[5]), "sync");
    EXPECT_EQ(p.sleep[p.sleep.size() - 2].hook, 1);
    EXPECT_EQ(p.sleep.back().kind, StepKind::Suspend);
    ASSERT_EQ(p.wake.size(), plain.wake.size() + 1);
    EXPECT_EQ(describe(p.wake[p.wake.size() - 2]), "module Probe post");
    EXPECT_EQ(describe(p.wake.back()), "set sys.thimsy.power.state=awake");

    // The doze runs no module step; the sleep after it runs them all.
    const DozePlan d = planDoze(c);
    for (const Step& s : d.doze) EXPECT_NE(s.kind, StepKind::Module);
    for (const Step& s : d.wake) EXPECT_NE(s.kind, StepKind::Module);
    const SleepPlan after = planSleepAfterDoze(c);
    int modules = 0;
    for (const Step& s : after.sleep) modules += s.kind == StepKind::Module ? 1 : 0;
    EXPECT_EQ(modules, 3);
}

// ---- The host ----------------------------------------------------------------------------------

TEST_F(ModuleHostTest, StartsInNameOrderAndLeavesOutAFailedStart) {
    EXPECT_TRUE(seen.started);
    EXPECT_EQ(seen.fanPwm, "/sys/class/hwmon/hwmon0/pwm1");
    EXPECT_EQ(host->names(), (std::vector<std::string>{"Alpha", "Probe"}));
    EXPECT_TRUE(services.logged("Broken: not started"));
    EXPECT_TRUE(services.logged("Alpha: verb refused: verb 'sleep' is a built-in"));
    EXPECT_TRUE(services.logged("Probe: verb refused: verb 'probe:' is claimed already"));
    EXPECT_TRUE(services.logged("Alpha: verb refused: verb 'eject:x' belongs to the built-in eject"));
    // Alpha sorts first, so it holds "probe:"; Probe keeps "probe-later".
    EXPECT_EQ(host->subsystems(), (std::set<std::string>{"drm", "power_supply"}));   // not Broken's extcon
    EXPECT_TRUE(host->watchesPersistKeys());
    // Broken's timer went with it.
    services.clock += 20;
    host->tick();
    EXPECT_EQ(host->nextDeadline(), 11000);
    host->stop();
    EXPECT_TRUE(seen.stopped);
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(ModuleHostTest, VerbsNowAndLater) {
    Request r = parse("4:alpha:x");
    EXPECT_EQ(host->request(r), "ok");
    r = parse("5:probe-later:abc");
    EXPECT_EQ(r.name, "probe-later");
    EXPECT_EQ(host->request(r), "");   // answered later
    ASSERT_EQ(seen.requests.size(), 1u);
    EXPECT_EQ(seen.requests[0], "probe-later|abc");
    EXPECT_TRUE(services.answers.empty());
    // The module answers through its context when its work is done (here: the next uevent); the
    // fake records what the session would write into sys.thimsy.session.done.
    host->uevent(event("change", "power_supply"));
    EXPECT_EQ(services.answers, (std::vector<std::string>{"5:ok"}));
}

TEST_F(ModuleHostTest, ARequestForAModuleThatDidNotStartIsAnError) {
    Request r = parse("6:broken");
    EXPECT_EQ(host->request(r), "error:Broken is not running");
}

TEST_F(ModuleHostTest, UeventsGoToTheModulesThatDeclaredThem) {
    host->uevent(event("change", "power_supply"));
    host->uevent(event("change", "block"));
    host->uevent(event("add", "extcon"));   // only Broken asked, and it did not start
    EXPECT_EQ(seen.uevents, (std::vector<std::string>{"change power_supply"}));
    // Alpha threw on the same event: logged, and both keep running.
    EXPECT_TRUE(services.logged("Alpha: uevent threw: boom"));
    EXPECT_EQ(host->names().size(), 2u);
}

TEST_F(ModuleHostTest, KeyWatchesSeeChangesOnly) {
    host->keyChanged("sys.test.mode");   // still "a", the value at start
    EXPECT_TRUE(seen.keys.empty());
    services.store().set("sys.test.mode", "b");
    host->keyChanged("sys.test.mode");
    host->keyChanged("sys.test.mode");   // the same value again
    services.store().set("sys.other", "1");
    host->keyChanged("sys.other");       // nobody watches it
    services.store().set("sys.test.mode", "");
    host->keyChanged("sys.test.mode");   // removed
    EXPECT_EQ(seen.keys, (std::vector<std::string>{"sys.test.mode=b", "sys.test.mode="}));
}

TEST_F(ModuleHostTest, AModuleCanAskToHearAKeysNextWriteWhateverItsValue) {
    services.store().set("sys.test.mode", "b");
    host->keyChanged("sys.test.mode");
    Request again;   // to Probe by its index (Alpha holds "probe:")
    again.verb = Verb::Module;
    again.module = parse("probe-later").module;
    again.name = "probe:";
    again.arg = "again";
    ASSERT_EQ(host->request(again), "ok");
    host->keyChanged("sys.test.mode");   // written again with the same value: told once
    host->keyChanged("sys.test.mode");   // and after that a same-value write is no news again
    EXPECT_EQ(seen.keys, (std::vector<std::string>{"sys.test.mode=b", "sys.test.mode=b"}));
}

TEST_F(ModuleHostTest, PersistKeysThroughThePersistFile) {
    host->persistChanged();   // nothing changed since the start
    EXPECT_TRUE(seen.keys.empty());
    services.store().set("persist.test.two", "2");
    services.store().set("persist.test.one", "11");
    services.store().set("persist.other", "x");
    host->persistChanged();
    EXPECT_EQ(seen.keys, (std::vector<std::string>{"persist.test.one=11", "persist.test.two=2"}));
    seen.keys.clear();
    services.store().set("persist.test.one", "");
    host->persistChanged();
    EXPECT_EQ(seen.keys, (std::vector<std::string>{"persist.test.one="}));
}

TEST_F(ModuleHostTest, TimersRunOnTheFakeClock) {
    EXPECT_EQ(host->nextDeadline(), 11000);
    services.clock = 10999;
    host->tick();
    EXPECT_TRUE(seen.timers.empty());
    services.clock = 11000;
    host->tick();
    services.clock = 12500;   // late: it runs once, then sets the next from now
    host->tick();
    EXPECT_EQ(host->nextDeadline(), 13500);
    services.clock = 13500;
    host->tick();
    EXPECT_EQ(seen.timers, (std::vector<Ms>{11000, 12500, 13500}));
    EXPECT_EQ(host->nextDeadline(), kNever);   // it stops after three
}

TEST_F(ModuleHostTest, SleepStepsAndTheDozeReason) {
    SleepContext c;
    c.hasBacklight = true;
    c.stateOffered = "mem";
    c.moduleSteps = host->sleepSteps();
    ASSERT_EQ(c.moduleSteps.size(), 3u);
    const SleepPlan p = planSleep(c);
    for (const Step& s : p.sleep) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    for (const Step& s : p.wake) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    EXPECT_EQ(seen.steps, (std::vector<std::string>{"pre:pre", "pre:last", "post:post"}));
    std::vector<std::string> order;
    for (const Step& s : p.sleep) order.push_back(describe(s));
    EXPECT_EQ(order, (std::vector<std::string>{"set sys.thimsy.power.state=sleeping", "backlight off",
                                               "module Probe pre", "sync", "module Probe last",
                                               "suspend /sys/power/state mem"}));

    EXPECT_EQ(host->dozeReason(), "");
    seen.doze = "an MTP copy runs";
    EXPECT_EQ(host->dozeReason(), "Probe: an MTP copy runs");
    seen.doze.clear();
    EXPECT_EQ(host->dozeReason(), "");
}

TEST_F(ModuleHostTest, EnvironmentContributionsInNameOrder) {
    Env nano;
    nano.set("GALLIUM_DRIVER", "softpipe");
    nano.set("ALSA_CARD", "1");   // the session's own choice, which a module may replace
    host->nanoEnvironment(nano);
    // Alpha (first) says PROBE=0, Probe (later) replaces it.
    EXPECT_EQ(nano.entries(),
              (std::vector<std::string>{"GALLIUM_DRIVER=softpipe", "ALSA_CARD=9", "PROBE=1"}));

    GameInfo g;
    g.definition = "retroarch";
    g.kind = "retroarch";
    g.abi = "aarch64";
    g.hook = "on";
    Env game = services.gameEnvironment(g);
    EXPECT_EQ(game.get("LD_PRELOAD"), "/usr/lib/probe.so");
    EXPECT_EQ(game.get("GALLIUM_DRIVER"), "softpipe");
    g.abi = "armhf";
    EXPECT_EQ(services.gameEnvironment(g).get("LD_PRELOAD"), "/usr/lib32/probe.so");
    g.hook = "off";
    EXPECT_FALSE(services.gameEnvironment(g).has("LD_PRELOAD"));
}

TEST_F(ModuleHostTest, ChildrenAndRequestsGoThroughTheSession) {
    // Probe's verb (Alpha holds "probe:", so this goes to Probe by its index): one run runs a tool,
    // one asks the session to sleep.
    Request run;
    run.verb = Verb::Module;
    run.module = parse("probe-later").module;
    run.name = "probe:";
    run.arg = "run";
    EXPECT_EQ(host->request(run), "ok");
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(services.spawned[0].argv, (std::vector<std::string>{"/tools/probe-tool"}));
    ASSERT_EQ(services.exits.size(), 1u);
    services.exits.begin()->second(services.exits.begin()->first, 0);
    EXPECT_EQ(seen.exits, (std::vector<std::string>{"500:0"}));

    run.arg = "sleep";
    EXPECT_EQ(host->request(run), "ok");
    EXPECT_EQ(services.requests, (std::vector<std::string>{"sleep"}));
    run.arg = "fail";
    EXPECT_EQ(host->request(run), "error:asked to fail");
}

TEST_F(ModuleHostTest, NothingRunsAfterStop) {
    host->stop();
    host->uevent(event("change", "power_supply"));
    services.store().set("sys.test.mode", "z");
    host->keyChanged("sys.test.mode");
    services.clock += 5000;
    host->tick();
    EXPECT_TRUE(seen.uevents.empty());
    EXPECT_TRUE(seen.keys.empty());
    EXPECT_TRUE(seen.timers.empty());
    EXPECT_EQ(host->dozeReason(), "");
}

TEST(ModuleHost, StopsInReverseOrderPastAFailedStart) {
    // Launch counts on it: it ends the game before DualScreen takes back the game's screens. A start
    // that fails is an everyday case: Leds on each device without RGB LEDs.
    FakeServices services;
    std::vector<std::string> told;
    std::vector<std::unique_ptr<Module>> mods;
    mods.emplace_back(new Teller("C", &told));
    mods.emplace_back(new Teller("B", &told, /*starts=*/false));
    mods.emplace_back(new Teller("A", &told));
    ModuleHost host(std::move(mods));
    host.start(services);
    EXPECT_EQ(told, (std::vector<std::string>{"start A", "start B", "start C"}));
    told.clear();
    host.stop();
    host.stop();   // once only
    EXPECT_EQ(told, (std::vector<std::string>{"stop C", "stop A"}));
}

TEST(ModuleHost, ATimerSetAgainMovesAndTheEarliestIsNext) {
    // Launch, Shares and Syncthing have several timers at once; AudioCard and DualScreen set theirs
    // again at each uevent, to act once the events have settled.
    FakeServices services;   // its clock starts at 10000
    std::vector<std::string> told;
    std::vector<std::unique_ptr<Module>> mods;
    Teller* a = new Teller("A", &told);
    mods.emplace_back(a);
    Teller* b = new Teller("B", &told);
    mods.emplace_back(b);
    ModuleHost host(std::move(mods));
    host.start(services);
    told.clear();
    a->ctx->setTimer(1, 11000);
    a->ctx->setTimer(2, 10500);
    b->ctx->setTimer(1, 10800);
    EXPECT_EQ(host.nextDeadline(), 10500);
    a->ctx->setTimer(2, 12000);   // moved before it fired
    a->ctx->cancelTimer(1);
    EXPECT_EQ(host.nextDeadline(), 10800);
    services.clock = 10799;
    host.tick();
    EXPECT_TRUE(told.empty());
    services.clock = 12000;   // both are due: by their time, not by their module's name
    host.tick();
    EXPECT_EQ(told, (std::vector<std::string>{"B 1", "A 2"}));
    EXPECT_EQ(host.nextDeadline(), kNever);
}

TEST(ModuleList, TheBuildsListIsSortedAndNamed) {
    // makeModules() is whatever src/modules/ holds; each module names itself after its file, and
    // the list comes sorted.
    std::vector<std::unique_ptr<Module>> mods = makeModules();
    std::string last;
    for (const std::unique_ptr<Module>& m : mods) {
        ASSERT_TRUE(m != nullptr);
        ASSERT_TRUE(m->name() != nullptr);
        const std::string n = m->name();
        EXPECT_FALSE(n.empty());
        EXPECT_LT(last, n);
        last = n;
    }
}
