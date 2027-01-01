// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Module.h"

#include <algorithm>
#include <exception>
#include <iterator>

namespace thimsy {
namespace session {

// ---- Env ---------------------------------------------------------------------------------------

bool isEnvName(std::string_view name) {
    if (name.empty()) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        const bool digit = c >= '0' && c <= '9';
        if (!alpha && !(digit && i > 0)) return false;
    }
    return true;
}

namespace {

bool goodValue(const std::string& v) {
    return v.find('\0') == std::string::npos && v.find('\n') == std::string::npos;
}

}  // namespace

bool Env::set(const std::string& name, const std::string& value) {
    if (!isEnvName(name) || !goodValue(value)) return false;
    for (auto& kv : vars_) {
        if (kv.first == name) {
            kv.second = value;
            return true;
        }
    }
    vars_.emplace_back(name, value);
    return true;
}

bool Env::append(const std::string& name, const std::string& value, char sep) {
    const std::string cur = get(name);
    return set(name, cur.empty() ? value : cur + sep + value);
}

bool Env::prepend(const std::string& name, const std::string& value, char sep) {
    const std::string cur = get(name);
    return set(name, cur.empty() ? value : value + sep + cur);
}

void Env::unset(const std::string& name) {
    vars_.erase(std::remove_if(vars_.begin(), vars_.end(),
                               [&](const std::pair<std::string, std::string>& kv) { return kv.first == name; }),
                vars_.end());
}

bool Env::has(const std::string& name) const {
    for (const auto& kv : vars_) {
        if (kv.first == name) return true;
    }
    return false;
}

std::string Env::get(const std::string& name) const {
    for (const auto& kv : vars_) {
        if (kv.first == name) return kv.second;
    }
    return {};
}

bool Env::setEntry(const std::string& entry) {
    const size_t eq = entry.find('=');
    if (eq == std::string::npos) return false;
    return set(entry.substr(0, eq), entry.substr(eq + 1));
}

std::vector<std::string> Env::entries() const {
    std::vector<std::string> out;
    out.reserve(vars_.size());
    for (const auto& kv : vars_) out.push_back(kv.first + "=" + kv.second);
    return out;
}

// ---- Watch patterns ----------------------------------------------------------------------------

bool keyPatternMatches(std::string_view pattern, std::string_view key) {
    if (pattern.empty()) return false;
    if (pattern.back() == '*') {
        pattern.remove_suffix(1);
        return key.size() >= pattern.size() && key.compare(0, pattern.size(), pattern) == 0;
    }
    if (pattern.back() == '.') return key.size() > pattern.size() && key.compare(0, pattern.size(), pattern) == 0;
    return key == pattern;
}

namespace {

bool isPrefixPattern(const std::string& p) { return !p.empty() && (p.back() == '.' || p.back() == '*'); }

std::string listPrefix(const std::string& p) { return p.back() == '*' ? p.substr(0, p.size() - 1) : p; }

// A pattern that can match a persist.* key: those are seen through the persist file, not the run
// directory.
bool isPersist(const std::string& p) {
    static const std::string kPersist = "persist.";
    if (p.compare(0, kPersist.size(), kPersist) == 0) return true;
    if (!isPrefixPattern(p)) return false;
    const std::string head = listPrefix(p);
    return kPersist.compare(0, head.size(), head) == 0;
}

}  // namespace

// ---- Context -----------------------------------------------------------------------------------

Services& Context::services() const { return *host_->services_; }
ConfigStore& Context::store() { return services().store(); }
Ms Context::now() const { return services().now(); }
const Sysfs& Context::sysfs() const { return services().sysfs(); }
bool Context::fakeHw() const { return services().fakeHw(); }
const json::Value& Context::device() const { return services().device(); }
const std::string& Context::family() const { return services().family(); }
std::string Context::tool(const std::string& nameOrPath) const { return services().tool(nameOrPath); }

pid_t Context::spawn(SpawnSpec spec, Services::ExitFn onExit) {
    ModuleHost* host = host_;
    const size_t index = index_;
    Services::ExitFn guarded;
    if (onExit) {
        guarded = [host, index, onExit](pid_t pid, int status) {
            host->call(index, "exit callback", [&] { onExit(pid, status); });
        };
    }
    return services().spawn(std::move(spec), std::move(guarded));
}

void Context::log(const std::string& msg) { services().log(name_ + ": " + msg); }
void Context::kmsg(const std::string& msg) { services().kmsg(name_ + ": " + msg); }
void Context::request(const std::string& body) { services().request(body); }
void Context::answer(const Request& r, const std::string& result) { services().answer(r, result); }
int Context::gamePgid() const { return services().gamePgid(); }
bool Context::nanoRunning() const { return services().nanoRunning(); }
bool Context::lidClosed() const { return services().lidClosed(); }
Env Context::gameEnvironment(const GameInfo& game) { return services().gameEnvironment(game); }
std::vector<std::string> Context::gpuEnvironment() const { return services().gpuEnvironment(); }

void Context::setTimer(int id, Ms at) {
    if (host_->stopped_) return;
    host_->timers_[std::make_pair(index_, id)] = at;
}

void Context::cancelTimer(int id) { host_->timers_.erase(std::make_pair(index_, id)); }

bool Context::timerSet(int id) const { return host_->timers_.count(std::make_pair(index_, id)) > 0; }

void Context::hearNextWrite(const std::string& key) { host_->seen_.erase(key); }

void Context::dozeReasonChanged() { services().dozeReasonsChanged(); }

bool Context::watchFd(int fd, int id, bool priorityOnly) {
    if (host_->stopped_ || fd < 0 || host_->fds_.count(fd)) return false;
    if (!services().watchFd(fd, priorityOnly)) return false;
    host_->fds_[fd] = std::make_pair(index_, id);
    return true;
}

void Context::unwatchFd(int fd) {
    auto it = host_->fds_.find(fd);
    if (it == host_->fds_.end() || it->second.first != index_) return;
    host_->fds_.erase(it);
    services().unwatchFd(fd);
}

bool Context::launchOpen() { return host_->launchOpen(); }

std::string Context::holdNanoForLaunch() {
    if (host_->stopped_) return "the session is stopping";
    if (host_->launchOwner_ != ModuleHost::kNoOwner && host_->launchOwner_ != index_) {
        return "another module holds Nano";
    }
    // Owner first: launchReady can come before this returns (Nano had already gone).
    host_->launchOwner_ = index_;
    const std::string why = services().holdNanoForLaunch();
    if (!why.empty() && host_->launchOwner_ == index_) host_->launchOwner_ = ModuleHost::kNoOwner;
    return why;
}

void Context::cancelLaunch() {
    if (host_->launchOwner_ != index_) return;
    host_->launchOwner_ = ModuleHost::kNoOwner;
    services().cancelLaunch();
}

bool Context::killNano() { return host_->launchOwner_ != index_ || services().killNano(); }

void Context::launchEnded() {
    if (host_->launchOwner_ != index_) return;
    host_->launchOwner_ = ModuleHost::kNoOwner;
    host_->endLaunch();
}

void Context::launchFollows() {
    if (host_->launchOwner_ != index_) return;
    host_->giveBackLaunch();
}

bool Context::launchFilesReady(const GameInfo& game) { return host_->launchFilesReady(game); }

void Context::prepareLaunchFiles(const GameInfo& game) {
    if (host_->launchOwner_ == index_) host_->prepareLaunchFiles(game);
}

void Context::launchFilesDone(const std::string& err) { host_->launchFilesDone(err); }

void Context::launchScreen(const std::string& output) {
    if (host_->launchOwner_ == index_) host_->launchScreen(output);
}

LaunchFds Context::launchFds(const GameInfo& game) {
    if (host_->launchOwner_ != index_) return {};
    return host_->launchFds(game);
}

void Context::launchJail(std::vector<std::string>* mask, std::vector<std::string>* dirs) {
    mask->clear();
    dirs->clear();
    services().launchJail(mask, dirs);
}

bool Context::giveNanoLog(const std::string& name) { return services().giveNanoLog(name); }
void Context::portRuns(bool on) { services().portRuns(on); }

std::string Context::programTrouble(const std::vector<std::string>& argv) { return host_->programTrouble(argv); }
std::string Context::mountPrograms(const std::vector<std::string>& argv, std::shared_ptr<ProgramMounts>* mounts) {
    return host_->mountPrograms(argv, mounts);
}
std::string Context::programsDone(std::shared_ptr<ProgramMounts> mounts) { return host_->programsDone(mounts); }
void Context::coverDrive(const std::string& drive, bool on) { host_->coverDrive(drive, on); }

void Context::wakeScreen(const std::string& why) { services().wakeScreen(name_ + ": " + why); }
void Context::keepScreenOff(const std::string& why) { services().keepScreenOff(name_ + ": " + why); }
bool Context::screenKeptOff() const { return services().screenKeptOff(); }
bool Context::powerPressed() { return services().powerPressed(); }

// ---- ModuleHost --------------------------------------------------------------------------------

ModuleHost::ModuleHost(std::vector<std::unique_ptr<Module>> modules) {
    for (std::unique_ptr<Module>& m : modules) {
        if (!m) continue;
        Entry e;
        e.name = m->name() ? m->name() : "";
        e.module = std::move(m);
        entries_.push_back(std::move(e));
    }
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const Entry& a, const Entry& b) { return a.name < b.name; });
}

ModuleHost::~ModuleHost() = default;

template <class F>
bool ModuleHost::call(size_t i, const char* what, F&& f) {
    if (i >= entries_.size() || !entries_[i].running) return false;
    try {
        f();
        return true;
    } catch (const std::exception& ex) {
        if (services_) services_->log(entries_[i].name + ": " + what + " threw: " + ex.what());
    } catch (...) {
        if (services_) services_->log(entries_[i].name + ": " + what + " threw");
    }
    return false;
}

void ModuleHost::start(Services& services) {
    services_ = &services;
    stopped_ = false;
    std::set<std::string> names;
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (e.name.empty() || !names.insert(e.name).second) {
            services.log("module '" + e.name + "' left out: " +
                         (e.name.empty() ? "it has no name" : "a second module has that name"));
            continue;
        }
        e.ctx.reset(new Context(this, i, e.name));
        e.running = true;
        if (!call(i, "declare", [&] { e.module->declare(e.decl); })) {
            e.running = false;
            services.log(e.name + ": left out (its declarations failed)");
            continue;
        }
        for (const std::string& v : e.decl.verbs) {
            std::string err;
            if (!verbs_.add(v, static_cast<int>(i), &err)) services.log(e.name + ": verb refused: " + err);
        }
        for (const Declarations::SleepHook& h : e.decl.sleepSteps) {
            hooks_.push_back(Hook{i, h.phase, h.rank, h.id});
        }
        // The values the module starts from: its first onKeyChanged is a real change.
        for (const std::string& p : e.decl.keys) {
            if (p.empty()) continue;
            if (isPrefixPattern(p)) {
                for (const auto& kv : services.store().list(listPrefix(p))) seen_[kv.first] = kv.second;
            } else {
                seen_[p] = services.store().get(p);
            }
        }
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (!e.running) continue;
        bool ok = false;
        if (!call(i, "start", [&] { ok = e.module->start(*e.ctx); }) || !ok) {
            e.running = false;
            services.log(e.name + ": not started");
            for (auto it = timers_.begin(); it != timers_.end();) {
                it = it->first.first == i ? timers_.erase(it) : std::next(it);
            }
            continue;
        }
        services.log(e.name + ": started");
    }
}

void ModuleHost::stop() {
    if (stopped_) return;
    stopped_ = true;
    timers_.clear();
    for (size_t n = entries_.size(); n-- > 0;) {
        Entry& e = entries_[n];
        if (!e.running) continue;
        call(n, "stop", [&] { e.module->stop(*e.ctx); });
        e.running = false;
    }
    timers_.clear();
    // Descriptors a module left watched: out of the loop (the module owns and closes them).
    for (const auto& f : fds_) {
        if (services_) services_->unwatchFd(f.first);
    }
    fds_.clear();
    launchOwner_ = kNoOwner;
}

std::vector<std::string> ModuleHost::names() const {
    std::vector<std::string> out;
    for (const Entry& e : entries_) {
        if (e.running) out.push_back(e.name);
    }
    return out;
}

std::set<std::string> ModuleHost::subsystems() const {
    std::set<std::string> out;
    for (const Entry& e : entries_) {
        if (!e.running) continue;
        for (const std::string& s : e.decl.subsystems) {
            if (!s.empty()) out.insert(s);
        }
    }
    return out;
}

bool ModuleHost::watchesPersistKeys() const {
    for (const Entry& e : entries_) {
        if (!e.running) continue;
        for (const std::string& p : e.decl.keys) {
            if (isPersist(p)) return true;
        }
    }
    return false;
}

std::string ModuleHost::request(const Request& r) {
    if (r.module < 0 || static_cast<size_t>(r.module) >= entries_.size()) return "error:no module for " + r.name;
    const size_t i = static_cast<size_t>(r.module);
    Entry& e = entries_[i];
    if (!e.running) return "error:" + e.name + " is not running";
    std::string result = "error:" + e.name + " failed";
    call(i, "request", [&] { result = e.module->onRequest(*e.ctx, r); });
    return result;
}

void ModuleHost::uevent(const Uevent& ev) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (!e.running) continue;
        const std::vector<std::string>& subs = e.decl.subsystems;
        if (std::find(subs.begin(), subs.end(), ev.subsystem) == subs.end()) continue;
        call(i, "uevent", [&] { e.module->onUevent(*e.ctx, ev); });
    }
}

bool ModuleHost::watched(const std::string& key) const {
    for (const Entry& e : entries_) {
        if (!e.running) continue;
        for (const std::string& p : e.decl.keys) {
            if (keyPatternMatches(p, key)) return true;
        }
    }
    return false;
}

void ModuleHost::check(const std::string& key, const std::string& value) {
    auto it = seen_.find(key);
    if (it != seen_.end() && it->second == value) return;
    if (it == seen_.end() && value.empty()) return;   // never seen, still unset
    seen_[key] = value;
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (!e.running) continue;
        bool wants = false;
        for (const std::string& p : e.decl.keys) wants = wants || keyPatternMatches(p, key);
        if (wants) call(i, "key watch", [&] { e.module->onKeyChanged(*e.ctx, key, value); });
    }
}

void ModuleHost::keyChanged(const std::string& key) {
    if (!services_ || stopped_ || !watched(key)) return;
    check(key, services_->store().get(key));
}

void ModuleHost::persistChanged() {
    if (!services_ || stopped_) return;
    std::set<std::string> exact;
    std::set<std::string> prefixes;
    for (const Entry& e : entries_) {
        if (!e.running) continue;
        for (const std::string& p : e.decl.keys) {
            if (!isPersist(p)) continue;
            (isPrefixPattern(p) ? prefixes : exact).insert(p);
        }
    }
    std::map<std::string, std::string> now;
    for (const std::string& k : exact) now[k] = services_->store().get(k);
    for (const std::string& p : prefixes) {
        for (const auto& kv : services_->store().list(listPrefix(p))) {
            if (keyPatternMatches(p, kv.first)) now[kv.first] = kv.second;
        }
        // A key removed since it was seen reads "".
        for (const auto& kv : seen_) {
            if (keyPatternMatches(p, kv.first) && !now.count(kv.first)) now[kv.first] = "";
        }
    }
    for (const auto& kv : now) check(kv.first, kv.second);
}

void ModuleHost::tick() {
    if (!services_ || timers_.empty()) return;
    const Ms now = services_->now();
    std::vector<std::pair<Ms, std::pair<size_t, int>>> due;
    for (const auto& t : timers_) {
        if (t.second <= now) due.emplace_back(t.second, t.first);
    }
    std::sort(due.begin(), due.end());
    for (const auto& d : due) {
        auto it = timers_.find(d.second);
        if (it == timers_.end() || it->second != d.first) continue;   // moved or cancelled meanwhile
        timers_.erase(it);
        const size_t i = d.second.first;
        const int id = d.second.second;
        call(i, "timer", [&] { entries_[i].module->onTimer(*entries_[i].ctx, id); });
    }
}

Ms ModuleHost::nextDeadline() const {
    Ms at = kNever;
    for (const auto& t : timers_) at = earliest(at, t.second);
    return at;
}

void ModuleHost::nanoEnvironment(Env& env) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        call(i, "Nano's environment", [&] { entries_[i].module->nanoEnvironment(*entries_[i].ctx, env); });
    }
}

void ModuleHost::gameEnvironment(const GameInfo& game, Env& env) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        call(i, "game environment", [&] { entries_[i].module->gameEnvironment(*entries_[i].ctx, game, env); });
    }
}

void ModuleHost::fdReady(int fd) {
    auto it = fds_.find(fd);
    if (it == fds_.end()) return;   // unwatched (and maybe closed) earlier in the same batch
    const size_t i = it->second.first;
    const int id = it->second.second;
    if (!entries_[i].running) return;
    call(i, "descriptor", [&] { entries_[i].module->onFdReady(*entries_[i].ctx, fd, id); });
}

Ms ModuleHost::closeGame(bool now, bool* running) {
    bool taken = false;
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!entries_[i].running) continue;
        Ms wait = 0;
        call(i, "close game", [&] { wait = entries_[i].module->closeGame(*entries_[i].ctx, now, &taken); });
        if (running) *running = taken;
        if (wait > 0) return wait;
    }
    return 0;
}

bool ModuleHost::launchOpen() {
    bool open = false;
    for (size_t i = 0; i < entries_.size() && !open; ++i) {
        if (!entries_[i].running) continue;
        call(i, "open launch", [&] { open = entries_[i].module->launchOpen(*entries_[i].ctx); });
    }
    return open;
}

Ms ModuleHost::beforeShutdown() {
    Ms wait = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!entries_[i].running) continue;
        call(i, "before a shutdown",
             [&] { wait = std::max(wait, entries_[i].module->beforeShutdown(*entries_[i].ctx)); });
    }
    return wait;
}

bool ModuleHost::holdsShutdown() {
    bool holds = false;
    for (size_t i = 0; i < entries_.size() && !holds; ++i) {
        if (!entries_[i].running) continue;
        call(i, "holds a shutdown", [&] { holds = entries_[i].module->holdsShutdown(*entries_[i].ctx); });
    }
    return holds;
}

std::string ModuleHost::releaseDrive(const std::string& id) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!entries_[i].running) continue;
        std::string why;
        call(i, "release drive", [&] { why = entries_[i].module->releaseDrive(*entries_[i].ctx, id); });
        if (!why.empty()) return why;
    }
    return "";
}

std::string ModuleHost::programTrouble(const std::vector<std::string>& argv) {
    std::string why;
    for (size_t i = 0; i < entries_.size() && why.empty(); ++i) {
        call(i, "programs", [&] { why = entries_[i].module->programTrouble(*entries_[i].ctx, argv); });
    }
    return why;
}

std::string ModuleHost::mountPrograms(const std::vector<std::string>& argv, std::shared_ptr<ProgramMounts>* mounts) {
    std::string why;
    for (size_t i = 0; i < entries_.size() && why.empty() && !*mounts; ++i) {
        call(i, "mounting programs",
             [&] { why = entries_[i].module->mountPrograms(*entries_[i].ctx, argv, mounts); });
    }
    return why;
}

std::string ModuleHost::programsDone(const std::shared_ptr<ProgramMounts>& mounts) {
    std::string why;
    for (size_t i = 0; i < entries_.size() && why.empty(); ++i) {
        call(i, "programs done", [&] { why = entries_[i].module->programsDone(*entries_[i].ctx, mounts); });
    }
    return why;
}

void ModuleHost::coverDrive(const std::string& drive, bool on) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        call(i, "covers", [&] { entries_[i].module->coverDrive(*entries_[i].ctx, drive, on); });
    }
}

void ModuleHost::launchReady() {
    const size_t i = launchOwner_;
    if (i == kNoOwner || i >= entries_.size()) {
        // Nobody holds Nano any more: let it come back.
        endLaunch();
        return;
    }
    if (!call(i, "launch", [&] { entries_[i].module->onLaunchReady(*entries_[i].ctx); })) {
        // The module is gone or threw before it took the launch over: Nano must not stay held.
        if (launchOwner_ == i) {
            launchOwner_ = kNoOwner;
            endLaunch();
        }
    }
}

bool ModuleHost::launchFilesReady(const GameInfo& game) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        bool ready = true;
        call(i, "launch files", [&] { ready = entries_[i].module->launchFilesReady(*entries_[i].ctx, game); });
        if (!ready) return false;
    }
    return true;
}

void ModuleHost::prepareLaunchFiles(const GameInfo& game) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        bool ready = true;
        call(i, "launch files", [&] { ready = entries_[i].module->launchFilesReady(*entries_[i].ctx, game); });
        if (ready) continue;
        // One that threw answers nothing: the launch goes on with the files as they are.
        if (call(i, "preparing launch files",
                 [&] { entries_[i].module->prepareLaunchFiles(*entries_[i].ctx, game); })) {
            return;
        }
    }
    launchFilesDone("");
}

void ModuleHost::launchFilesDone(const std::string& err) {
    const size_t i = launchOwner_;
    if (i == kNoOwner || i >= entries_.size()) return;   // the launch was called off meanwhile
    call(i, "launch files done", [&] { entries_[i].module->onLaunchFiles(*entries_[i].ctx, err); });
}

void ModuleHost::launchScreen(const std::string& output) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        call(i, "launch screen", [&] { entries_[i].module->onLaunchScreen(*entries_[i].ctx, output); });
    }
}

LaunchFds ModuleHost::launchFds(const GameInfo& game) {
    LaunchFds all;
    for (size_t i = 0; i < entries_.size(); ++i) {
        LaunchFds mine;
        call(i, "launch descriptors", [&] { entries_[i].module->launchFds(*entries_[i].ctx, game, mine); });
        for (const LaunchFd& f : mine) {
            if (f.fd < 0) continue;
            bool taken = false;
            for (const LaunchFd& g : all) taken = taken || g.to == f.to;
            if (taken) {
                if (services_) services_->log(entries_[i].name + ": a second launch descriptor for one child: not passed on");
                continue;
            }
            all.push_back(f);
        }
    }
    return all;
}

void ModuleHost::endLaunch() {
    giveBackLaunch();
    if (services_) services_->launchEnded();
}

void ModuleHost::giveBackLaunch() {
    // Every module, before Nano (or the next launch) starts: a module that took the card's master for the
    // launch (DUAL-1) gives it back first.
    for (size_t i = 0; i < entries_.size(); ++i) {
        call(i, "launch end", [&] { entries_[i].module->onLaunchEnded(*entries_[i].ctx); });
    }
}

std::vector<ModuleStep> ModuleHost::sleepSteps() const {
    std::vector<ModuleStep> out;
    for (size_t h = 0; h < hooks_.size(); ++h) {
        const Hook& k = hooks_[h];
        if (!entries_[k.entry].running) continue;
        ModuleStep s;
        s.phase = k.phase;
        s.rank = k.rank;
        s.hook = static_cast<int>(h);
        s.module = entries_[k.entry].name;
        s.id = k.id;
        out.push_back(s);
    }
    return out;
}

void ModuleHost::runSleepStep(int hook) {
    if (hook < 0 || static_cast<size_t>(hook) >= hooks_.size()) return;
    const Hook& k = hooks_[static_cast<size_t>(hook)];
    const size_t i = k.entry;
    const SleepPhase phase = k.phase;
    const std::string id = k.id;
    call(i, "sleep step", [&] { entries_[i].module->onSleepStep(*entries_[i].ctx, phase, id); });
}

std::string ModuleHost::dozeReason() {
    for (size_t i = 0; i < entries_.size(); ++i) {
        std::string why;
        call(i, "doze reason", [&] { why = entries_[i].module->dozeReason(*entries_[i].ctx); });
        if (!why.empty()) return entries_[i].name + ": " + why;
    }
    return {};
}

bool ModuleHost::dozeParksNano() {
    bool parks = false;
    for (size_t i = 0; i < entries_.size() && !parks; ++i) {
        call(i, "doze reason", [&] { parks = entries_[i].module->dozeParksNano(*entries_[i].ctx); });
    }
    return parks;
}

}  // namespace session
}  // namespace thimsy
