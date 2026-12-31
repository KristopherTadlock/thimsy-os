// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Programs.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "io/Idmap.h"
#include "io/Proc.h"
#include "io/ProgramFiles.h"
#include "io/ProgramMounts.h"
#include "modules/PortsFolder.h"
#include "modules/Update.h"
#include "thimsy/atomic_file.h"
#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {
namespace programs {
namespace {

constexpr int kTimerLook = 1;
constexpr int kModprobeWaitMs = 5000;

class ProgramsModule : public Module {
 public:
    explicit ProgramsModule(std::unique_ptr<ProgramSys> sys) : sys_(std::move(sys)) {}

    const char* name() const override { return "Programs"; }

    void declare(Declarations& d) override {
        d.verb(kVerb).watch(update::kMenuShownKey).watch(portsfolder::kKeyVolumes).watch(bootmarks::kDeferredDoneKey);
    }

    bool start(Context& ctx) override {
        std::string text, err;
        if (!ctx.sysfs().exists(kListFile)) return true;   // all programs are in the system
        if (!readFile(ctx.path(kListFile), &text) || !parseList(text, &list_, &err)) {
            // Its programs are named nowhere else, so none of them starts.
            ctx.kmsg(std::string(kListFile) + " cannot be used: " + (err.empty() ? "not readable" : err));
        }
        listed_ = true;
        if (!sys_ && !ctx.fakeHw()) {
            Context* c = &ctx;
            sys_ = makeRealProgramSys([c](const std::string& module) {
                SpawnSpec s;
                s.argv = {c->tool("modprobe"), module};
                return runWait(s, kModprobeWaitMs) == 0 ? 0 : ENOENT;
            });
        }
        if (!sys_) return true;
        sys_->unbind(ctx.path(kShaderFolder));   // an earlier session's, whose drive may have gone
        if (ctx.store().get(update::kMenuShownKey) == "1") menuShown(ctx);
        return true;
    }

    void stop(Context& ctx) override {
        if (getPid_ > 0) kill(-getPid_, SIGTERM);
        dropShaders(ctx);
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (!listed_) return;
        if (key == update::kMenuShownKey) {
            if (value == "1" && !menu_) menuShown(ctx);
            return;
        }
        if (menu_) look(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerLook && menu_) look(ctx);
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (!listed_) return r.arg == "look" ? "ok" : "error:the programs are part of this system";
        const size_t colon = r.arg.find(':');
        const std::string what = r.arg.substr(0, colon);
        const std::string group = colon == std::string::npos ? "" : r.arg.substr(colon + 1);
        if (r.arg == "look") {
            if (menu_) look(ctx);
            return "ok";
        }
        if (what == "remove") return removeGroupAsked(ctx, group);
        if (what == "get") return getAsked(ctx, group);
        return "error:programs takes look, remove:<group> or get:<group>";
    }

    std::string programTrouble(Context& ctx, const std::vector<std::string>& argv) override {
        if (!listed_) return "";
        if (needs(argv).empty()) return "";
        std::string why = looked_ ? troubleOf(look_, needs(argv)) : "";
        // The user may have copied the file back meanwhile, or this launch comes before the first look.
        if (!looked_ || !why.empty()) {
            if (menu_) {
                look(ctx);
            } else {
                look_ = seen(ctx);
                looked_ = true;
            }
            why = troubleOf(look_, needs(argv));
        }
        return why;
    }

    std::string mountPrograms(Context& ctx, const std::vector<std::string>& argv,
                              std::shared_ptr<ProgramMounts>* mounts) override {
        const std::string trouble = programTrouble(ctx, argv);
        if (!listed_ || !trouble.empty()) return trouble;
        const std::vector<Need> wanted = needs(argv);
        if (wanted.empty() || !sys_) return "";
        const Ms since = ctx.now();
        ProgramFailure f;
        std::shared_ptr<ProgramMounts> made = mount(ctx, wanted, &f);
        if (!made) {
            ctx.kmsg(f.id + " could not be mounted: " + f.detail);
            const Program* p = byId(list_, f.id);
            if (f.why == "damaged" && p) mark(ctx.path(look_.drive), *p);
            if (menu_) look(ctx);
            return programs::trouble(f.why, f.id);
        }
        std::string names;
        for (const ProgramMounts::One& o : made->all) names += " " + o.id;
        ctx.log("mounted in " + std::to_string(ctx.now() - since) + " ms:" + names);
        live_.push_back(made);
        *mounts = std::move(made);
        return "";
    }

    std::string programsDone(Context& ctx, std::shared_ptr<ProgramMounts> mounts) override {
        if (!mounts || !sys_) return "";
        std::string why;
        for (const ProgramMounts::One& o : mounts->all) {
            if (!sys_->badBlock(o.device)) continue;
            ctx.kmsg(o.file + " is damaged: the kernel found a block that is not the program's");
            const Program* p = byId(list_, o.id);
            if (p) mark(mounts->drive, *p);
            if (why.empty()) why = programs::trouble(toString(FileState::Damaged), o.id);
        }
        if (!why.empty() && menu_) look(ctx);
        return why;
    }

    std::string releaseDrive(Context& ctx, const std::string& id) override {
        if (!sys_ || look_.drive.empty() || look_.drive.substr(look_.drive.rfind('/') + 1) != id) return "";
        if (!liveIds().empty()) return kInUse;
        dropShaders(ctx);
        waitForLoops(ctx);
        ctx.setTimerIn(kTimerLook, kLookAgainMs);   // if the drive stays after all
        return "";
    }

    std::string dozeReason(Context& ctx) override {
        const bool copying = getPid_ > 0 || (listed_ && ctx.sysfs().exists(kFirstBootLock));
        return copying ? "programs are being copied to the card" : "";
    }

 private:
    std::vector<Need> needs(const std::vector<std::string>& argv) const {
        return needed(list_, argv, [this](const std::string& id) {
            const auto it = look_.programs.find(id);
            return it != look_.programs.end() && it->second == FileState::Ok;
        });
    }

    // The games drive as it is now. Names and sizes only.
    Look seen(Context& ctx) {
        std::string text;
        const bool working = ctx.sysfs().exists(kFirstBootLock);
        drive_ = GamesDrive();
        if (readFile(ctx.path(portsfolder::kVolumesFile), &text)) drive_ = gamesDriveOf(text);
        if (firstStart_ && !working) ctx.dozeReasonChanged();
        firstStart_ = working;
        // It may end without a new drive, long after the session has stopped waiting for the services.
        if (working && menu_) ctx.setTimerIn(kTimerLook, kFirstBootPollMs);
        Look l;
        if (!drive_.path.empty()) {
            l.drive = drive_.path;
            l.programs = lookAt(ctx.path(drive_.path), list_, &damaged_);
            l.state = stateOf(l.programs);
            return l;
        }
        const bool done = ctx.store().get(bootmarks::kDeferredDoneKey) == "1";
        l.state = drive_.checking || working || !done ? DriveState::Preparing : DriveState::NoDrive;
        return l;
    }

    void menuShown(Context& ctx) {
        menu_ = true;
        if (!ctx.fakeHw()) removeLeftDevices(kDevicePrefix);
        look(ctx);
    }

    void look(Context& ctx) {
        noteShaders(ctx);
        const Look now = seen(ctx);
        const bool changed = !written_ || !(now == look_);
        look_ = now;
        looked_ = true;
        if (changed) {
            ctx.log(std::string("the programs: ") + toString(now.state) +
                    (now.drive.empty() ? "" : " on " + now.drive) + whatIsWrong(now));
            publish(ctx);
        }
        if (look_.drive.empty() || !isOk(kShaders)) dropShaders(ctx);
        if (look_.drive.empty()) {
            treeFor_.clear();
            return;
        }
        makeFolders(ctx);
        mountShaders(ctx);
    }

    static std::string whatIsWrong(const Look& l) {
        if (l.state != DriveState::Ready) return "";
        std::string out;
        for (const auto& kv : l.programs) {
            if (kv.second != FileState::Ok) out += ", " + kv.first + " " + toString(kv.second);
        }
        return out;
    }

    bool isOk(const std::string& id) const {
        const auto it = look_.programs.find(id);
        return it != look_.programs.end() && it->second == FileState::Ok;
    }

    void publish(Context& ctx) {
        AtomicWriteOptions opts;
        opts.durable = false;   // the run directory is tmpfs
        std::string err;
        written_ = writeFileAtomic(ctx.path(kLookFile), lookJson(look_), opts, &err);
        if (!written_) {
            ctx.log(std::string(kLookFile) + " not written: " + err);
            return;
        }
        const long rev = atol(ctx.store().get(kKeyRev).c_str());
        ctx.store().set(kKeyRev, std::to_string(rev + 1));
    }

    // ---- Mounts ----

    std::shared_ptr<ProgramMounts> mount(Context& ctx, const std::vector<Need>& wanted, ProgramFailure* f) {
        auto made = session::mountPrograms(sys_, ctx.path(look_.drive), wanted, kDevicePrefix, &next_, f,
                                           [&ctx](const std::string& line) { ctx.log(line); });
        if (made) {
            for (const ProgramMounts::One& o : made->all) loops_[o.loop] = o.file;
        }
        return made;
    }

    // Of the launches that are still there, parked ones too.
    std::set<std::string> liveIds() {
        std::set<std::string> ids;
        for (auto it = live_.begin(); it != live_.end();) {
            const std::shared_ptr<ProgramMounts> m = it->lock();
            if (!m) {
                it = live_.erase(it);
                continue;
            }
            for (const ProgramMounts::One& o : m->all) ids.insert(o.id);
            ++it;
        }
        return ids;
    }

    void mark(const std::string& at, const Program& p) {
        FileMark m;
        if (markOf(at, p, &m)) damaged_[p.file] = m;
    }

    void waitForLoops(Context& ctx) {
        for (int waited = 0; !loops_.empty(); waited += 20) {
            for (auto it = loops_.begin(); it != loops_.end();) {
                it = sys_->loopHas(it->first, it->second) ? std::next(it) : loops_.erase(it);
            }
            if (loops_.empty()) return;
            if (waited >= kReleaseWaitMs) {
                ctx.log("a loop device of a program is still in use");
                return;
            }
            usleep(20 * 1000);
        }
    }

    // ---- The shaders, for Nano ----

    void mountShaders(Context& ctx) {
        const Program* p = byId(list_, kShaders);
        if (!sys_ || shaders_ || !p || !isOk(kShaders)) return;
        ProgramFailure f;
        std::shared_ptr<ProgramMounts> made = mount(ctx, {Need{p, true}}, &f);
        if (!made) {
            ctx.log("the shaders are not mounted: " + f.detail);
            if (f.why == "damaged") mark(ctx.path(look_.drive), *p);
            return;
        }
        const int e = sys_->bindFolder(made->all[0].mount, ctx.path(kPrivateStageDir) + "/shaders", kShaderFolder,
                                       ctx.path(kShaderFolder));
        made->dropMounts();
        if (e != 0) {
            ctx.log(std::string("the shaders are not mounted: ") + strerror(e));
            return;
        }
        shaders_ = std::move(made);
    }

    void dropShaders(Context& ctx) {
        if (!shaders_) return;
        sys_->unbind(ctx.path(kShaderFolder));
        shaders_.reset();
    }

    void noteShaders(Context& ctx) {
        if (!shaders_ || !sys_->badBlock(shaders_->all[0].device)) return;
        const Program* p = byId(list_, kShaders);
        if (p) mark(ctx.path(look_.drive), *p);
    }

    // ---- The folders ----

    void makeFolders(Context& ctx) {
        const std::string at = ctx.path(look_.drive);
        if (!drive_.writable || treeFor_ == look_.drive || treeIsThere(at)) return;
        treeFor_ = look_.drive;   // once: a drive that is full stays as it is until it comes again
        const int e = makeTree(at, ctx.path(kReadmeFile));
        ctx.log(e == 0 ? "made the folder Linux on " + look_.drive
                       : "the folder Linux on " + look_.drive + " is not complete: " + strerror(e));
        ctx.coverDrive(look_.drive, true);
    }

    // ---- Requests ----

    bool isGroup(const std::string& group) const {
        return std::any_of(list_.begin(), list_.end(), [&](const Program& p) { return p.group == group; });
    }

    std::string removeGroupAsked(Context& ctx, const std::string& group) {
        if (!isGroup(group)) return "error:no program " + group;
        look(ctx);
        if (look_.drive.empty()) return "error:nodrive";
        if (getPid_ > 0 || updateRuns(ctx)) return "error:busy";
        for (const std::string& id : liveIds()) {
            const Program* p = byId(list_, id);
            if (p && p->group == group) return "error:busy";
        }
        if (shaders_ && byId(list_, kShaders)->group == group) dropShaders(ctx);
        const int e = removeGroup(ctx.path(look_.drive), list_, group);
        ctx.log(e == 0 ? "removed " + group : "removing " + group + ": " + strerror(e));
        look(ctx);
        return e == 0 ? "ok" : std::string("error:") + strerror(e);
    }

    static bool updateRuns(Context& ctx) {
        const std::string s = ctx.store().get(update::kStateKey);
        return s == "checking" || s == "writing" || s == "verifying";
    }

    std::string getAsked(Context& ctx, const std::string& group) {
        if (group != "*" && !isGroup(group)) return "error:no program " + group;
        if (getPid_ > 0) return "error:busy";   // the one that runs goes on writing the state
        if (updateRuns(ctx)) {
            ctx.store().set(kKeyState, "failed:busy");
            return "error:busy";
        }
        std::string why;
        const std::string path = update::sourceNamedIn(ctx, kSourceFile, &why);
        if (!why.empty()) ctx.log("no update file is named: " + why);
        struct stat st;
        if (!update::acceptablePath(path) || stat(ctx.path(path).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            ctx.store().set(kKeyState, "failed:nofile");
            return "error:not an update file under /storage";
        }
        ctx.store().set(kKeyState, "copying:0");
        SpawnSpec s;
        s.argv = {ctx.tool(update::kTool), "programs", ctx.path(path), group};
        s.logFile = ctx.path(update::kLog);
        Context* c = &ctx;
        const pid_t pid = ctx.spawn(s, [this, c](pid_t, int status) { got(*c, exitCodeOf(status)); });
        if (pid < 0) {
            ctx.store().set(kKeyState, "failed:io");
            return "error:could not start thimsy-update";
        }
        getPid_ = pid;
        ctx.dozeReasonChanged();
        ctx.log("getting " + (group == "*" ? "every program" : group) + " back from " + path);
        return "ok";
    }

    void got(Context& ctx, int code) {
        getPid_ = 0;
        ctx.dozeReasonChanged();
        look(ctx);   // before the state says it is over: who waits for that reads the list then
        const std::string state = ctx.store().get(kKeyState);
        if (code != 0 && state.compare(0, 7, "failed:") != 0) ctx.store().set(kKeyState, "failed:io");
        ctx.log("thimsy-update programs exited " + std::to_string(code) + " (" + ctx.store().get(kKeyState) + ")");
    }

    std::shared_ptr<ProgramSys> sys_;   // null on fake hardware: launches run without mounts there
    bool listed_ = false;
    List list_;
    bool menu_ = false;
    bool looked_ = false;
    bool written_ = false;
    Look look_;
    GamesDrive drive_;
    bool firstStart_ = false;           // D60firstboot was at work at the last look
    Marks damaged_;
    unsigned next_ = 1;
    std::vector<std::weak_ptr<ProgramMounts>> live_;
    std::map<std::string, std::string> loops_;   // node -> the file it was last given; maybe not free yet
    std::shared_ptr<ProgramMounts> shaders_;
    std::string treeFor_;               // the drive whose folders were tried
    pid_t getPid_ = 0;
};

}  // namespace
}  // namespace programs

std::unique_ptr<Module> makeProgramsModule() {
    return std::unique_ptr<Module>(new programs::ProgramsModule(nullptr));
}

std::unique_ptr<Module> makeProgramsModuleWith(std::unique_ptr<ProgramSys> sys) {
    return std::unique_ptr<Module>(new programs::ProgramsModule(std::move(sys)));
}

}  // namespace session
}  // namespace thimsy
