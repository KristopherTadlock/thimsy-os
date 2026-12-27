// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/DisplayRoute.h"

#include <memory>
#include <string>
#include <vector>

#include "core/AudioRoute.h"
#include "core/DisplayRoute.h"
#include "core/DualScreen.h"  // kKeyDisplayMainNow, isPanelConnectorName
#include "core/Module.h"
#include "io/Sysfs.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

namespace {

enum Timer { kTimerSettle = 1, kTimerPoll = 2 };

constexpr const char* kGamePidKey = "sys.thimsy.game.pid";
constexpr int kMaxSettleMs = 10000;
constexpr int kMinPollMs = 1000;

// A connector name as device.json may give it: letters, digits and '-', as the kernel names them.
bool validConnectorName(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

}  // namespace

std::vector<DisplayOutputSpec> listedOutputs(Context& ctx, bool logLeftOut) {
    std::vector<DisplayOutputSpec> listed;
    for (const json::Value& o : ctx.device()["outputs"]["external"].elements()) {
        DisplayOutputSpec spec;
        spec.connector = o["connector"].asString();
        spec.kind = o["kind"].asString("hdmi");
        if (!validConnectorName(spec.connector)) {
            if (logLeftOut) {
                ctx.log("device.json outputs.external: a connector name \"" + spec.connector + "\" left out");
            }
            continue;
        }
        listed.push_back(spec);
    }
    return listed;
}

std::map<std::string, bool> connectedConnectors(const Sysfs& sysfs) {
    std::map<std::string, bool> connected;
    for (const std::string& entry : sysfs.list("/sys/class/drm")) {
        const std::string name = drmConnectorOfEntry(entry);
        if (name.empty()) continue;
        std::string status;
        const bool on = sysfs.readLine("/sys/class/drm/" + entry + "/status", &status) && connectorConnected(status);
        bool& slot = connected[name];   // two cards with one name: connected if either is
        slot = slot || on;
    }
    return connected;
}

namespace {

class DisplayRouteModule : public Module {
 public:
    const char* name() const override { return "DisplayRoute"; }

    void declare(Declarations& d) override {
        d.uevents("drm");
        d.watch(kKeyDisplayMode);
        d.watch(kKeyDisplayPanelNotice);
        d.watch(kKeyDisplayMainNow);   // Dual Screen's main screen (core/DualScreen.h)
        d.watch(kGamePidKey);
    }

    bool start(Context& ctx) override {
        const json::Value& outs = ctx.device()["outputs"];
        listed_ = listedOutputs(ctx, /*logLeftOut=*/true);
        if (outs["settle_ms"].isInt()) {
            const int64_t v = outs["settle_ms"].asInt();
            settleMs_ = static_cast<int>(v < 0 ? 0 : v > kMaxSettleMs ? kMaxSettleMs : v);
        }
        if (outs["poll_ms"].isInt() && outs["poll_ms"].asInt() > 0) {
            const int64_t v = outs["poll_ms"].asInt();
            pollMs_ = static_cast<int>(v < kMinPollMs ? kMinPollMs : v > 60000 ? 60000 : v);
        }
        std::string list;
        for (const DisplayOutputSpec& o : listed_) list += (list.empty() ? "" : ", ") + o.connector;
        ctx.log(listed_.empty() ? std::string("no output in device.json: Nano stays on the panel")
                                : "outputs " + list + " (settle " + std::to_string(settleMs_) + " ms" +
                                      (pollMs_ > 0 ? ", poll " + std::to_string(pollMs_) + " ms)" : ")"));
        // What a respawned session finds published stays while a game runs (evaluate holds it).
        published_.docked = ctx.store().get(kKeyDisplayDocked) == "1";
        const std::string out = ctx.store().get(kKeyDisplayOutput);
        published_.output = out.empty() ? std::string(kDisplayPanel) : out;
        evaluate(ctx, /*force=*/true);
        if (pollMs_ > 0) ctx.setTimerIn(kTimerPoll, pollMs_);
        return true;
    }

    void onUevent(Context& ctx, const Uevent& ev) override {
        // A connector's state changed (HOTPLUG=1 on the card), or a connector came or went (DP MST,
        // a USB-C dock). The settle timer moves with each one, so a bouncing plug is read once.
        if (ev.get("HOTPLUG") == "1" || ev.action == "add" || ev.action == "remove") {
            ctx.setTimerIn(kTimerSettle, settleMs_);
        }
    }

    // Each Nano the session starts: the route first, so the Nano after a game reads the output the
    // game's end calls for (the session clears sys.thimsy.game.pid and spawns Nano at once, before
    // the key's change reaches onKeyChanged), and the session's sound card, chosen after this, reads
    // the new .docked (CU-DISP-OUT-6, -10).
    void nanoEnvironment(Context& ctx, Env&) override { evaluate(ctx, false); }

    // A game starts or comes back, and has no pid yet. It runs on the screen launch.json names, which
    // Nano read before it exited: a monitor that came or went since is not this game's, and a route that
    // moved to it would send the game's sound to a TV that shows nothing.
    void onLaunchScreen(Context& ctx, const std::string& output) override {
        starting_ = true;
        const std::string mode = ctx.store().get(kKeyDisplayMode);
        if (dualArranged(mode, ctx.store().get(kKeyDisplayMainNow))) return;
        const bool panel = output.empty() || output == kDisplayPanel || isPanelConnectorName(output);
        DisplayRoute route;
        if (!panel) route.output = output;
        if (route.output == published_.output) return;
        route.docked = !panel && displayModeDocked(mode);
        ctx.log("the game starts on " + route.output + ", where it was asked for: Nano's output was " +
                published_.output);
        publishRoute(ctx, route, false);
    }

    // The launch is over, or its game never started. The next Nano's environment reads the route anew.
    void onLaunchEnded(Context&) override { starting_ = false; }

    // The panel asked for or given back (a dock notice), the mode, a game's start or end. A Nano at
    // its home follows a new .output itself, in place (CU-W40-D7-3): nothing is asked of it here.
    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override { evaluate(ctx, false); }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerSettle) {
            evaluate(ctx, false);
        } else if (id == kTimerPoll) {
            evaluate(ctx, false);
            ctx.setTimerIn(kTimerPoll, pollMs_);
        }
    }

 private:
    // Dual Screen has the screens: its module leases the game its main one, whatever launch.json names.
    static bool dualArranged(const std::string& mode, const std::string& mainNow) {
        return mode == "dual" && !mainNow.empty();
    }

    DisplayFacts read(Context& ctx) const {
        DisplayFacts f;
        f.mode = ctx.store().get(kKeyDisplayMode);
        f.listed = listed_;
        f.panelNotice = ctx.store().get(kKeyDisplayPanelNotice) == "1";
        f.dualMain = ctx.store().get(kKeyDisplayMainNow);
        f.connected = connectedConnectors(ctx.sysfs());
        return f;
    }

    void evaluate(Context& ctx, bool force) {
        const DisplayFacts facts = read(ctx);
        const DisplayRoute route = chooseDisplayRoute(facts);
        // The facts at once: STAGE-2's unplug ladder reads .hdmi during a game, and Nano's
        // ghost-on-wake rule reads .connected (SYNC54 slice 6) before the route itself moves.
        std::string connected;
        for (const std::string& name : route.connectedListed)
            connected += (connected.empty() ? "" : ",") + name;
        setKey(ctx, kKeyDisplayConnected, connected.empty() ? "-" : connected, force);
        setKey(ctx, kKeyDisplayHdmi, route.hdmi ? "1" : "0", force);
        setKey(ctx, kKeyDisplayExternal, route.external ? "1" : "0", force);
        const bool changed = route.docked != published_.docked || route.output != published_.output;
        const bool runs = ctx.gamePgid() > 0;
        if (runs) starting_ = false;   // from here its pid holds the route; between two games nothing does
        if (runs || (starting_ && !dualArranged(facts.mode, facts.dualMain))) {
            if (changed && !holding_) ctx.log("held while the game runs: " + route.why);
            holding_ = changed;
            if (force) publishRoute(ctx, published_, true);   // keys a respawned session found, kept
            return;
        }
        holding_ = false;
        if (changed || force) {
            if (changed) ctx.log(route.why + ": Nano's output is " + route.output);
            publishRoute(ctx, route, force);
        }
    }

    void publishRoute(Context& ctx, const DisplayRoute& route, bool force) {
        // The output first: a reader that sees .docked change finds the output already named.
        setKey(ctx, kKeyDisplayOutput, route.output, force);
        setKey(ctx, kKeyDisplayDocked, route.docked ? "1" : "0", force);
        published_.docked = route.docked;
        published_.output = route.output;
    }

    static void setKey(Context& ctx, const char* key, const std::string& value, bool force) {
        if (!force && ctx.store().get(key) == value) return;
        if (!ctx.store().set(key, value)) ctx.log(std::string("could not set ") + key);
    }

    std::vector<DisplayOutputSpec> listed_;
    int settleMs_ = kDisplaySettleMs;
    int pollMs_ = 0;
    DisplayRoute published_;   // .docked and .output as published
    bool holding_ = false;     // a route waits for the game to end
    bool starting_ = false;    // a game is on its way (onLaunchScreen) and has no pid yet
};

}  // namespace

std::unique_ptr<Module> makeDisplayRouteModule() { return std::unique_ptr<Module>(new DisplayRouteModule); }

}  // namespace session
}  // namespace thimsy
