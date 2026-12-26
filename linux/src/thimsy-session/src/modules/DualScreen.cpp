// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/DualScreen.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "core/DisplayRoute.h"
#include "core/DualScreen.h"
#include "core/Module.h"
#include "io/Sysfs.h"
#include "modules/DisplayRoute.h"
#include "modules/ShaderPreload.h"
#include "thimsy/json.h"
#include "thimsy/kms.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

namespace {

enum Timer { kTimerSettle = 1, kTimerMainTrial = 2 };

constexpr const char* kGamePidKey = "sys.thimsy.game.pid";

// One lease's objects for both panels of a Dual-Stack game (CU-DUAL-PANEL-8): the first set's, then
// the second's.
std::vector<uint32_t> stackedObjects(const std::vector<kms::LeaseSet>& sets) {
    std::vector<uint32_t> out;
    for (const kms::LeaseSet& s : sets) {
        const std::vector<uint32_t> o = s.objects();
        out.insert(out.end(), o.begin(), o.end());
    }
    return out;
}

// A hotplug's settle time when device.json gives none (DisplayRoute's, core/DisplayRoute.h).
constexpr int kMaxSettleMs = 10000;

// Nano draws on two screens: at the home (DUAL-1b2, CU-DUAL-9) and in the overlay over a game, on
// the second screen's lease (DUAL-1b3, CU-DUAL-12). With it on, Cap::DualScreen follows the card and
// device.json (CU-DUAL-6, CU-DUAL-13).
constexpr bool kNanoTwoScreens = true;

class DualScreenModule : public Module {
 public:
    explicit DualScreenModule(DualScreenIo io) : io_(std::move(io)) {}

    const char* name() const override { return "DualScreen"; }

    void declare(Declarations& d) override {
        d.verb("dual-main:").uevents("drm");
        d.watch(kKeyDisplayMode);
        d.watch(kKeyDisplayMain);
        d.watch(kKeyDisplayPanelMain);
        d.watch(kKeyDisplayConnected);   // a plug DisplayRoute found by polling: no uevent came for it
        d.watch(kGamePidKey);   // a kept app that comes back asks for no descriptors (launchFds)
    }

    bool start(Context& ctx) override {
        listed_ = listedOutputs(ctx, /*logLeftOut=*/false);   // DisplayRoute logs the ones left out
        const json::Value& outs = ctx.device()["outputs"];
        if (outs["settle_ms"].isInt()) {
            const int64_t v = outs["settle_ms"].asInt();
            settleMs_ = static_cast<int>(v < 0 ? 0 : v > kMaxSettleMs ? kMaxSettleMs : v);
        }
        const json::Value& count = ctx.device()["panels"]["count"];
        if (count.isInt() && count.asInt() >= 1 && count.asInt() <= 2) panels_ = static_cast<int>(count.asInt());
        // A respawned session's leases went with the session that made them (its descriptor closed,
        // so the kernel took them back); its probe still holds for this card.
        ctx.store().set(kKeyDisplayLeased, "");
        const std::string known = ctx.store().get(kKeyDisplayLeases);
        if (!ctx.nanoRunning()) {
            probe(ctx);
        } else if (known != "1" && known != "0") {
            ctx.log("Nano holds the card: display leases are tried at the first launch");
        }
        evaluate(ctx, /*force=*/true);
        return true;
    }

    void stop(Context& ctx) override { release(ctx); }

    void onUevent(Context& ctx, const Uevent& ev) override {
        if (ev.get("HOTPLUG") == "1" || ev.action == "add" || ev.action == "remove") {
            ctx.setTimerIn(kTimerSettle, settleMs_);
        }
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override { evaluate(ctx, false); }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerSettle) evaluate(ctx, false);
        if (id == kTimerMainTrial && trialOpen_) {
            trialOpen_ = false;
            ctx.log("dual: Main Screen's trial was not kept: the monitor is the main screen again");
            evaluate(ctx, false);
        }
    }

    // Main Screen (DUAL-2, CU-DUAL-14): nano-144's gammaos-main, answered as system_server does.
    std::string onRequest(Context& ctx, const Request& r) override {
        const MainCommand c = parseMainCommand(r.arg);
        MainAnswer a = answerMainCommand(c, published_.active, trialOpen_, ctx.gamePgid() > 0,
                                         ctx.store().get(kKeyDisplayMain));
        if (!a.persist.empty() && !ctx.store().set(kKeyDisplayMain, a.persist)) {
            // The storage is full: the stored choice stands, so the player is not told it changed.
            ctx.log("dual: the main screen could not be saved as " + a.persist);
            a.persist.clear();
            a.answer = "error:save";
        }
        if (a.trialEnds) {
            trialOpen_ = false;
            ctx.cancelTimer(kTimerMainTrial);
        }
        if (a.trialStarts) {
            trialOpen_ = true;
            ctx.setTimerIn(kTimerMainTrial, kMainTrialSeconds * 1000);
        }
        ctx.log("dual: Main Screen " + r.arg + ": " + a.answer +
                (a.trialStarts ? " (the built-in screen on trial)" : a.persist.empty() ? "" : " (kept as " + a.persist + ")"));
        evaluate(ctx, false);
        return a.answer;
    }

    void launchFds(Context& ctx, const GameInfo& game, LaunchFds& fds) override {
        release(ctx);   // nothing should be out; a launch that ended unseen leaves nothing behind
        const std::string known = ctx.store().get(kKeyDisplayLeases);
        if (known != "1" && known != "0") probe(ctx);   // Nano has let go of the card now
        // A Main Screen trial still open is not kept (CU-DUAL-14): Nano, which asks Keep This Main
        // Screen?, has gone for the launch, so nothing can answer it; and the game holds the main
        // screen's lease until the launch ends, so the trial's timer must not change the main screen
        // under it. The monitor is the main screen again before the leases are planned.
        endTrialForLaunch(ctx);
        launched_ = held_ = false;   // a launch that ended unseen holds nothing
        const DualArrangement a = evaluate(ctx, false);
        launched_ = held_ = true;    // the game's until onLaunchEnded, whatever is plugged in
        atLaunch_ = a;
        mainPanel_ = a.mainNow == kMainPanel ? a.mainOutput : std::string();
        // Dual Screen's two screens, else a two-panel device's (CU-DUAL-PANEL-5).
        const bool panels = !a.active && panelsPublished_.active;
        if (!a.active && !panels) return;
        const std::string mainOutput = panels ? panelsPublished_.mainOutput : a.mainOutput;
        const std::string secondOutput = panels ? panelsPublished_.secondOutput : a.secondOutput;
        if (game.display != "kms") {
            ctx.log("dual: " + game.definition + " is a " + game.display + " game: no leases, one screen");
            return;
        }
        if (game.hook != "on") {
            // Its own open() of the card would find the session master: it runs as on one screen.
            ctx.log("dual: " + game.definition + " takes no plane hook: no leases, one screen");
            return;
        }
        // The same for a launch whose hook will not run: safe mode (no preload, THIMSY_HOOK=none for
        // a linked copy), or no hook copy installed for the game's ABI. ShaderPreload decides that
        // for the game's environment; its rule is asked here, so the two cannot disagree.
        const shaderpreload::Plan hook = hookPlan(ctx, game);
        if (!hook.runs) {
            ctx.log("dual: " + game.definition + " runs without the plane hook (" + hook.why +
                    "): no leases, one screen");
            return;
        }
        // Dual-Stack Display (DUAL-PANEL-c, CU-DUAL-PANEL-8): Nano's launch.json marks a game on its
        // list; on two panels it gets one lease of both, the overlay none (no Control Center, as
        // nano-144's controlCenterActive leaves a dual-stack app alone).
        const bool stacked = panels && extraField(game, kLaunchDualStack) == "1";
        std::string err;
        if (!takeCard(ctx, &err)) {
            ctx.log("dual: no leases for this launch: " + err);
            return;
        }
        kms::Card card;
        std::vector<kms::LeaseSet> sets;
        if (!kms::readCard(card_, io_.ioctl, &card, &err) ||
            !kms::planLeases(card, {mainOutput, secondOutput}, &sets, &err)) {
            ctx.log("dual: no leases for this launch: " + err);
            release(ctx);
            return;
        }
        if (stacked) {
            Lease l;
            l.fd = kms::createLease(card_, io_.ioctl, stackedObjects(sets), &l.lessee, &err);
            if (l.fd < 0) {
                ctx.log("dual: no lease for this Dual-Stack game: " + err);
                release(ctx);
                return;
            }
            l.connector = sets[0].connector;
            leases_.push_back(l);
            below_ = sets[1].connector;
            ctx.store().set(kKeyDisplayLeased, l.connector + "+" + below_);
            ctx.log("dual: leased " + l.connector + " and " + below_ + " to " + game.definition +
                    " (Dual-Stack Display: " + l.connector + " on top)");
            mainNow_.clear();
            fds.push_back({l.fd, LaunchFd::To::Game});
            return;
        }
        for (const kms::LeaseSet& s : sets) {
            Lease l;
            l.fd = kms::createLease(card_, io_.ioctl, s.objects(), &l.lessee, &err);
            if (l.fd < 0) {
                ctx.log("dual: no leases for this launch: " + s.connector + ": " + err);
                release(ctx);
                return;
            }
            l.connector = s.connector;
            leases_.push_back(l);
        }
        ctx.store().set(kKeyDisplayLeased, leases_[0].connector + " " + leases_[1].connector);
        ctx.log("dual: leased " + leases_[0].connector + " to the game, " + leases_[1].connector + " to the overlay");
        mainNow_ = panels ? std::string() : a.mainNow;   // the game's panel by its connector
        fds.push_back({leases_[0].fd, LaunchFd::To::Game});
        fds.push_back({leases_[1].fd, LaunchFd::To::Overlay});
    }

    // The game's output, for the plane hook's output filter and colour (interpose.c): the main
    // screen it was leased; "panel" names the built-in panel. A Dual-Stack game's lease holds both
    // panels: THIMSY_OUTPUT names the top one and THIMSY_OUTPUT_BELOW the one under it, which the
    // hook stacks into one tall screen (CU-DUAL-PANEL-8).
    //
    // With no leases the game opens the whole card, where the monitor may come before the panel, and
    // RetroArch and SDL take the first connected output. Nano's launcher names the monitor when that
    // is the main screen; the panel is named here, by its connector, for a game without the hook. With
    // the hook it is not: the hook looks its colour up under "panel".
    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override {
        if (leases_.empty() && !mainPanel_.empty() && game.display == "kms" && !hookPlan(ctx, game).runs) {
            env.set("THIMSY_OUTPUT", mainPanel_);
            return;
        }
        if (leases_.size() == 1 && !below_.empty()) {
            env.set("THIMSY_OUTPUT", leases_[0].connector);
            env.set(kEnvOutputBelow, below_);
            return;
        }
        if (leases_.size() != 2) return;
        env.set("THIMSY_OUTPUT", mainNow_ == kMainPanel ? std::string(kDisplayPanel) : leases_[0].connector);
    }

    // Before Nano starts, which reads what is arranged now: a monitor that came during the game too.
    void onLaunchEnded(Context& ctx) override {
        release(ctx);
        launched_ = false;
        mainPanel_.clear();
        evaluate(ctx, false);
    }

 private:
    struct Lease {
        int fd = -1;
        uint32_t lessee = 0;
        std::string connector;
    };

    std::string cardPath(Context& ctx) const { return ctx.path(kDualCardPath); }

    // Whether the plane hook will run in this game: ShaderPreload's rule.
    static shaderpreload::Plan hookPlan(Context& ctx, const GameInfo& game) {
        const Sysfs& fs = ctx.sysfs();
        return shaderpreload::plan(game, ctx.store().get(shaderpreload::kKeySafeMode) == "1",
                                   [&fs](const std::string& path) { return fs.exists(path); });
    }

    static std::string extraField(const GameInfo& game, const char* name) {
        const auto it = game.extra.find(name);
        return it == game.extra.end() ? std::string() : it->second;
    }

    // Opens the card and takes its master. False with *err (and the card closed) when either fails;
    // *opened, when given, says whether the card itself could be opened.
    bool takeCard(Context& ctx, std::string* err, bool* opened = nullptr) {
        card_ = io_.open ? io_.open(cardPath(ctx)) : -1;
        if (opened) *opened = card_ >= 0;
        if (card_ < 0) {
            *err = std::string("cannot open ") + kDualCardPath + ": " + strerror(errno);
            return false;
        }
        if (!kms::setMaster(card_, io_.ioctl, err)) {
            const int e = errno;
            ::close(card_);
            card_ = -1;
            errno = e;
            return false;
        }
        return true;
    }

    // Revokes what is out, drops master and closes the card.
    void release(Context& ctx) {
        std::string err;
        for (Lease& l : leases_) {
            if (card_ >= 0 && !kms::revokeLease(card_, io_.ioctl, l.lessee, &err)) ctx.log("dual: " + err);
            if (l.fd >= 0) ::close(l.fd);
        }
        const bool had = !leases_.empty();
        leases_.clear();
        below_.clear();
        if (card_ >= 0 && had) {
            // What a program left turned, before Nano or the next launch lights the panel (kms.h).
            std::vector<uint32_t> planes;
            if (!kms::uprightPlanes(card_, io_.ioctl, &planes, &err)) ctx.log("dual: " + err);
            for (uint32_t id : planes) ctx.log("dual: plane " + std::to_string(id) + " was left turned: upright again");
        }
        if (card_ >= 0) {
            if (!kms::dropMaster(card_, io_.ioctl, &err)) ctx.log("dual: " + err);
            ::close(card_);
            card_ = -1;
        }
        if (had) {
            ctx.store().set(kKeyDisplayLeased, "");
            ctx.log("dual: the leases are revoked and the card given back");
        }
    }

    // Whether leases work here: one output leased and revoked. A card another holds (Nano, a boot
    // splash) is not an answer, and neither is a card that cannot be opened (its node not made yet
    // when the session starts early in the boot): tried again at the first launch. A "0" would
    // otherwise stand for the whole boot, since only an unset key is probed again.
    void probe(Context& ctx) {
        std::string err;
        bool opened = false;
        if (!takeCard(ctx, &err, &opened)) {
            if (!opened) {
                ctx.log("display leases not tried: " + err + "; tried again at the first launch");
                return;
            }
            if (err.find("SET_MASTER") != std::string::npos && errno == EBUSY) {
                ctx.log("display leases not tried: another holds the card");
                return;
            }
            publishProbe(ctx, false, err);
            return;
        }
        kms::Card card;
        std::vector<kms::LeaseSet> sets;
        bool ok = kms::readCard(card_, io_.ioctl, &card, &err);
        if (ok) {
            std::string first;
            for (const kms::Connector& c : card.connectors) {
                if (first.empty() || (c.connected && !card.connector(first)->connected)) first = c.name;
            }
            ok = !first.empty() && kms::planLeases(card, {first}, &sets, &err);
            if (first.empty()) err = "the card has no connector";
        }
        if (ok) {
            uint32_t lessee = 0;
            const int fd = kms::createLease(card_, io_.ioctl, sets[0].objects(), &lessee, &err);
            ok = fd >= 0;
            if (ok) {
                ok = kms::revokeLease(card_, io_.ioctl, lessee, &err);
                ::close(fd);
            }
        }
        release(ctx);
        publishProbe(ctx, ok, ok ? sets[0].connector + " leased and revoked" : err);
    }

    void publishProbe(Context& ctx, bool ok, const std::string& why) {
        ctx.store().set(kKeyDisplayLeases, ok ? "1" : "0");
        ctx.log(std::string("display leases ") + (ok ? "work here (" : "do not work here (") + why + ")");
    }

    // Nothing can answer Keep This Main Screen? any more: the trial is not kept.
    void endTrialForLaunch(Context& ctx) {
        if (!trialOpen_) return;
        trialOpen_ = false;
        ctx.cancelTimer(kTimerMainTrial);
        ctx.log("dual: Main Screen's trial was not kept before the launch: the monitor is the main screen again");
    }

    // The rule's answer, or what the running game leaves of it (heldDualArrangement). f.main is read
    // again when a trial ends here.
    DualArrangement arrangementNow(Context& ctx, DualFacts* f, bool force) {
        DualArrangement now = chooseDualArrangement(*f);
        if (force || !(launched_ || ctx.gamePgid() > 0)) {
            held_ = waiting_ = false;
            return now;
        }
        if (!held_) {   // a kept app is back on the screen; launchFds has done this for a launch
            held_ = true;
            atLaunch_ = published_;
            if (trialOpen_) {
                endTrialForLaunch(ctx);
                f->main = ctx.store().get(kKeyDisplayMain);
                atLaunch_ = now = chooseDualArrangement(*f);
            }
        }
        const DualArrangement a = heldDualArrangement(now, atLaunch_, f->connected);
        const bool waits = a != now;
        if (waits && !waiting_) ctx.log("held while the game runs: " + now.why);
        waiting_ = waits;
        return a;
    }

    DualArrangement evaluate(Context& ctx, bool force) {
        DualFacts f;
        f.mode = ctx.store().get(kKeyDisplayMode);
        f.main = trialOpen_ ? std::string(kMainPanel) : ctx.store().get(kKeyDisplayMain);
        f.leasesWork = ctx.store().get(kKeyDisplayLeases) == "1";
        f.nanoTwoScreens = io_.nanoTwoScreens;
        f.listed = listed_;
        f.connected = connectedConnectors(ctx.sysfs());
        f.panels = panels_;
        f.mainPanel = ctx.store().get(kKeyDisplayPanelMain);
        const DualArrangement a = arrangementNow(ctx, &f, force);
        const PanelArrangement p = choosePanelArrangement(f, a.active);
        if (force || p != panelsPublished_) {
            if (panels_ > 1 && (p.active != panelsPublished_.active || force)) ctx.log(p.why);
            ctx.store().set(kKeyDisplayPanelSecond, p.active ? p.secondOutput : "");
            ctx.store().set(kKeyDisplayPanelsSplit, p.active ? "1" : "0");
            panelsPublished_ = p;
        }
        if (force || a != published_) {
            if (a.active != published_.active || a.mainOutput != published_.mainOutput || force) ctx.log(a.why);
            ctx.store().set(kKeyDisplayDual, a.cap ? "1" : "0");
            ctx.store().set(kKeyDisplayMainNow, a.mainNow);
            ctx.store().set(kKeyDisplaySecond, a.active ? a.secondOutput : "");
            ctx.store().set(kKeyDisplaySecondId, a.active ? "1" : "-1");
            published_ = a;
        }
        if (!a.active && trialOpen_) {   // unplugged or out of Dual Screen: nothing left to keep
            trialOpen_ = false;
            ctx.cancelTimer(kTimerMainTrial);
            ctx.log("dual: Main Screen's trial ended: the screens are no longer arranged");
        }
        return a;
    }

    DualScreenIo io_;
    std::vector<DisplayOutputSpec> listed_;
    int settleMs_ = kDisplaySettleMs;
    DualArrangement published_;
    PanelArrangement panelsPublished_;
    int panels_ = 1;   // device.json's panels.count
    int card_ = -1;
    std::vector<Lease> leases_;
    std::string below_;   // a Dual-Stack game's lower panel (its one lease holds both), else ""
    std::string mainNow_;
    std::string mainPanel_;   // the panel's connector while a launch has it as Dual Screen's main screen
    bool trialOpen_ = false;   // Main Screen's trial: the built-in screen is main until kept or its end
    bool launched_ = false;    // between launchFds and onLaunchEnded (the game has no pid at first)
    bool held_ = false;        // a game has the screen: atLaunch_ is what it started with
    bool waiting_ = false;     // the rule says something else since; for the log, once
    DualArrangement atLaunch_;
};

}  // namespace

std::unique_ptr<Module> makeDualScreenModuleWith(DualScreenIo io) {
    return std::unique_ptr<Module>(new DualScreenModule(std::move(io)));
}

std::unique_ptr<Module> makeDualScreenModule() {
    DualScreenIo io;
    io.open = [](const std::string& path) { return ::open(path.c_str(), O_RDWR | O_CLOEXEC); };
    io.ioctl = kms::sysIoctl;
    io.nanoTwoScreens = kNanoTwoScreens;
    return makeDualScreenModuleWith(std::move(io));
}

}  // namespace session
}  // namespace thimsy
