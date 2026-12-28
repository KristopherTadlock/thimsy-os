// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// SESSION-POWER's module tests (battery_test, plug_wake_test, sounds_test): one module driven through
// ModuleHost with a fake Services (a temporary root with a fake /sys/class/power_supply, a real
// config store in it, a clock the test moves) that records what the module asked of the session.
// Not a test program itself (the build makes one of each tests/*_test.cpp only).
#pragma once

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Module.h"
#include "core/SleepPlan.h"
#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

namespace power_test {

using namespace thimsy;
using namespace thimsy::session;

inline void removeTree(const std::string& path) {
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

inline std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-power-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

class FakeServices : public Services {
 public:
    explicit FakeServices(const std::string& deviceJson = "{}") : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
        json::parse(deviceJson, &device_);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    // A file under the root, its folders made.
    void write(const std::string& abs, const std::string& text) {
        const std::string p = root_ + abs;
        makeDirs(p.substr(0, p.rfind('/')));
        writeFileAtomic(p, text, AtomicWriteOptions{0644, false});
    }
    std::string read(const std::string& abs) const {
        std::string text;
        readFile(root_ + abs, &text);
        return text;
    }
    bool exists(const std::string& abs) const { return sysfs_.exists(abs); }

    // A power_supply entry: its type and its attributes.
    void supply(const std::string& name, const std::string& type, const std::map<std::string, std::string>& attrs) {
        write("/sys/class/power_supply/" + name + "/type", type + "\n");
        for (const auto& kv : attrs) write("/sys/class/power_supply/" + name + "/" + kv.first, kv.second + "\n");
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec spec, ExitFn) override {
        spawned.push_back(spec);
        return nextPid++;
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override { ++dozeChanges; }
    Env gameEnvironment(const GameInfo&) override { return Env(); }
    void wakeScreen(const std::string& why) override { wakes.push_back(why); }
    void keepScreenOff(const std::string& why) override {
        keptOff.push_back(why);
        dark = true;
    }
    bool screenKeptOff() const override { return dark; }
    bool powerPressed() override { return pressed; }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 100000;
    pid_t nextPid = 700;
    bool dark = false;
    bool pressed = false;   // Power, since the sleep began
    std::vector<SpawnSpec> spawned;
    std::vector<std::string> logs;
    std::vector<std::string> requests;
    std::vector<std::string> wakes;
    std::vector<std::string> keptOff;
    int dozeChanges = 0;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

// One module in a host (or several that hear the same events), started on the fake.
struct Rig {
    explicit Rig(std::unique_ptr<Module> m, const std::string& deviceJson = "{}") : services(deviceJson) {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(std::move(m));
        host.reset(new ModuleHost(std::move(mods)));
    }
    explicit Rig(std::vector<std::unique_ptr<Module>> mods) {
        host.reset(new ModuleHost(std::move(mods)));
    }
    void start() { host->start(services); }
    // The clock moved on by ms, and the timers due run.
    void advance(Ms ms) {
        const Ms until = services.clock + ms;
        for (;;) {
            const Ms d = host->nextDeadline();
            if (d == kNever || d > until) break;
            services.clock = d;
            host->tick();
        }
        services.clock = until;
    }
    void uevent() {
        Uevent ev;
        ev.action = "change";
        ev.subsystem = "power_supply";
        ev.devpath = "/devices/fake/power_supply/x";
        host->uevent(ev);
    }
    // The module's steps of one phase, in order.
    void sleepSteps(SleepPhase phase) {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.phase == phase) host->runSleepStep(s.hook);
        }
    }
    void setKey(const std::string& key, const std::string& value) {
        services.store().set(key, value);
        host->keyChanged(key);
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace power_test
