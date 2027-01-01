// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The session's side for SESSION-SYS's module tests (perf_test, factory_reset_test, clock_test,
// swap_test, fan_test, safe_mode_test): a fake Services over a temporary root (its sysfs, its config
// store, the device.json a test gives), a clock the test moves, and records of what the modules
// started, asked for and answered. A Rig runs one module through a real ModuleHost, as the session
// does. Header-only: each test program includes it (the Makefile and CMake add -I tests).
#pragma once

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/Module.h"
#include "core/Requests.h"
#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

namespace sessionsys_test {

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
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-session-sys-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

// A wait status for a child that exited with code (WEXITSTATUS's encoding).
inline int exitStatus(int code) { return (code & 0xff) << 8; }

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return !realHw; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        if (failSpawn) return -1;
        const pid_t pid = nextPid++;
        spawned.push_back(spec);
        pids.push_back(pid);
        exits[pid] = onExit;
        return pid;
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request& r, const std::string& result) override { answers.push_back(doneValue(r, result)); }
    int gamePgid() const override { return gamePgidValue; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override { ++dozeChanges; }
    bool lidClosed() const override { return lidIsClosed; }
    Env gameEnvironment(const GameInfo&) override { return Env(); }
    bool watchFd(int fd, bool /*priorityOnly*/) override {
        watched.insert(fd);
        return true;
    }
    void unwatchFd(int fd) override { watched.erase(fd); }

    // --- the test's side ---
    const std::string& root() const { return root_; }
    void setFamily(const std::string& f) { family_ = f; }
    bool setDevice(const std::string& jsonText) { return json::parse(jsonText, &device_); }
    // Writes root + abs, making its directories.
    bool write(const std::string& abs, const std::string& text) {
        const std::string path = root_ + abs;
        makeDirs(path.substr(0, path.rfind('/')));
        AtomicWriteOptions o;
        o.durable = false;
        return writeFileAtomic(path, text, o);
    }
    std::string read(const std::string& abs) const {
        std::string out;
        readFile(root_ + abs, &out);
        return out;
    }
    bool exists(const std::string& abs) const { return sysfs_.exists(abs); }
    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }
    // argv[1..] of every spawn, joined by spaces, for short comparisons ("<hook> perf-max" -> "perf-max").
    std::vector<std::string> spawnedArgs(size_t from = 1) const {
        std::vector<std::string> out;
        for (const SpawnSpec& s : spawned) {
            std::string a;
            for (size_t i = from; i < s.argv.size(); ++i) a += (a.empty() ? "" : " ") + s.argv[i];
            out.push_back(a);
        }
        return out;
    }
    // The child started n-th (0 first) exits with code; false when it is unknown or done.
    bool finish(size_t n, int code) {
        if (n >= pids.size()) return false;
        auto it = exits.find(pids[n]);
        if (it == exits.end()) return false;
        ExitFn fn = std::move(it->second);
        exits.erase(it);
        if (fn) fn(pids[n], exitStatus(code));
        return true;
    }

    Ms clock = 10000;
    int dozeChanges = 0;     // how often a module said its doze reason changed
    bool lidIsClosed = false;
    bool failSpawn = false;
    int gamePgidValue = 0;   // a game's process group while one runs
    pid_t nextPid = 700;
    std::vector<SpawnSpec> spawned;
    std::vector<pid_t> pids;
    std::set<int> watched;   // the descriptors a module watches
    bool realHw = false;     // a module may then open its own kernel sockets
    std::map<pid_t, ExitFn> exits;
    std::vector<std::string> logs;
    std::vector<std::string> requests;
    std::vector<std::string> answers;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_;
};

// One module through a ModuleHost.
struct Rig {
    FakeServices svc;
    std::unique_ptr<ModuleHost> host;

    void start(std::unique_ptr<Module> m) {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(std::move(m));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(svc);
    }
    ~Rig() {
        if (host) host->stop();
    }
    bool running(const std::string& name) const {
        for (const std::string& n : host->names()) {
            if (n == name) return true;
        }
        return false;
    }
    // A request body as Nano would send it ("7:perf:max"); the module's answer, "" when it answers
    // later, or "parse:<error>" when no verb takes it.
    std::string ask(const std::string& body) {
        Request r;
        std::string err;
        if (!parseRequest(body, &r, &err, &host->verbs())) return "parse:" + err;
        if (r.verb != Verb::Module) return "builtin:" + std::string(toString(r.verb));
        return host->request(r);
    }
    // Sets a key and tells the host, as the session's watches would.
    void setKey(const std::string& key, const std::string& value) {
        svc.store().set(key, value);
        if (key.compare(0, 8, "persist.") == 0) {
            host->persistChanged();
        } else {
            host->keyChanged(key);
        }
    }
    // Moves the clock and runs the timers that came due.
    void advance(Ms ms) {
        svc.clock += ms;
        host->tick();
    }
    // Runs the module's post-wake steps (as after a suspend).
    void wake() {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.phase == SleepPhase::PostWake) host->runSleepStep(s.hook);
        }
    }
};

}  // namespace sessionsys_test
