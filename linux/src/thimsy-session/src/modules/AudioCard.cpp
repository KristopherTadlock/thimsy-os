// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/AudioCard.h"

#include <string>
#include <string_view>

#include "core/AudioRoute.h"
#include "io/Sysfs.h"
#include "thimsy/config.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {
namespace {

constexpr int kSettleTimer = 1;
// A connector's change and a sound card's registration each come as a burst of uevents (the card,
// its controls, its PCMs): the card is chosen again once the burst is over.
constexpr Ms kSettleMs = 300;

class AudioCardModule : public Module {
 public:
    const char* name() const override { return "AudioCard"; }

    void declare(Declarations& d) override {
        d.watch(kKeyDisplayAudio)
            .watch(kKeyDisplayDocked)
            .watch(kKeyAudioRouteMode)
            .uevents("drm")
            .uevents("sound");
    }

    bool start(Context& ctx) override {
        cards_ = audioCardsFromDevice(ctx.device());
        publish(ctx, "the session started");
        ctx.log(std::string("route mode ") + routeModeName(modeFor(ctx, "aarch64")) + " for aarch64 programs, " +
                routeModeName(modeFor(ctx, "armhf")) + " for armhf ones");
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == kKeyAudioRouteMode) {
            // Read at each Nano start and each launch (the environment): a running program keeps its mode.
            ctx.log("route mode '" + value + "' asked: from Nano's next start and the next launch");
            return;
        }
        publish(ctx, key + " changed");
    }

    void onUevent(Context& ctx, const Uevent&) override { ctx.setTimerIn(kSettleTimer, kSettleMs); }

    void onTimer(Context& ctx, int id) override {
        if (id == kSettleTimer) publish(ctx, "a drm or sound uevent");
    }

    // Nano's ALSA_CARD stays Session.cpp's (the same rule, read at the same moment); this adds the mode.
    void nanoEnvironment(Context& ctx, Env& env) override {
        publish(ctx, "Nano starts");
        env.set(kEnvAudioRoute, routeModeName(modeFor(ctx, "aarch64")));
    }

    // Chosen again at the launch, so the game gets the card of this moment (AUD-NEXT).
    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override {
        const AudioRoute r = publish(ctx, "a game starts");
        env.set("ALSA_CARD", r.card);
        env.set(kEnvAudioRoute, routeModeName(modeFor(ctx, game.abi)));
    }

 private:
    // What the rule needs, read now: the key, the dock, the HDMI connectors and the HDMI card.
    AudioFacts facts(Context& ctx) const {
        AudioFacts f;
        f.value = ctx.store().get(kKeyDisplayAudio);
        f.docked = ctx.store().get(kKeyDisplayDocked) == "1";
        const Sysfs& fs = ctx.sysfs();
        for (const std::string& n : fs.list("/sys/class/drm")) {
            std::string status;
            if (isHdmiConnector(n) && fs.readLine("/sys/class/drm/" + n + "/status", &status) &&
                connectorConnected(status)) {
                f.hdmiConnected = true;
                break;
            }
        }
        if (!cards_.hdmi.empty()) {
            const std::string dir = "/proc/asound/card" + cards_.hdmi;
            f.hdmiCardFound = fs.exists(dir);
            if (f.hdmiCardFound) fs.readLine(dir + "/id", &f.hdmiCardId);
        }
        return f;
    }

    // Chooses the card and writes sys.thimsy.audio.card when it differs from the key's value.
    AudioRoute publish(Context& ctx, const std::string& trigger) {
        const AudioRoute r = chooseAudioRoute(cards_, facts(ctx));
        if (ctx.store().get(kKeyAudioCard) != r.card) {
            if (ctx.store().set(kKeyAudioCard, r.card)) {
                ctx.log("card " + r.card + " (" + r.why + "), after " + trigger);
            } else {
                ctx.log("cannot write " + std::string(kKeyAudioCard) + "=" + r.card);
            }
            if (!routableCard(r.card)) {
                // 20-route.conf has a dmix key for cards 0 to 7 only: "default" fails on another.
                ctx.log("card " + r.card + " is past card " + std::to_string(kMaxRouteCard) +
                        ", which /etc/alsa/conf.d/20-route.conf serves: no sound");
            }
        }
        return r;
    }

    RouteMode modeFor(Context& ctx, std::string_view abi) const {
        const RouteMode wanted = routeModeFrom(ctx.store().get(kKeyAudioRouteMode));
        return effectiveRouteMode(wanted, ctx.sysfs().exists(routePluginFor(abi)));
    }

    AudioCards cards_;
};

}  // namespace

std::unique_ptr<Module> makeAudioCardModule() { return std::unique_ptr<Module>(new AudioCardModule()); }

}  // namespace session
}  // namespace thimsy
