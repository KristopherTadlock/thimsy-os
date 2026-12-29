// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Jack.h"

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "core/AudioRoute.h"   // androidBool, the one copy of Android's boolean rule
#include "core/InputNodes.h"
#include "io/Evdev.h"
#include "io/Sysfs.h"
#include "thimsy/config.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {
namespace jack {

namespace {

std::string_view trimView(std::string_view v) {
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.front() == '\r')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.remove_suffix(1);
    return v;
}

// Calls f(line) for each line of text.
template <class F>
void eachLine(std::string_view text, F&& f) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        f(trimView(text.substr(pos, nl - pos)));
        pos = nl + 1;
    }
}

}  // namespace

JackState extconJack(std::string_view stateText) {
    bool jack = false, in = false;
    eachLine(stateText, [&](std::string_view line) {
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return;
        const std::string_view name = trimView(line.substr(0, eq));
        const std::string_view value = trimView(line.substr(eq + 1));
        if (name == "HEADPHONE") {
            jack = true;
            if (value == "1") in = true;
        } else if (name == "MICROPHONE" && value == "1") {
            in = true;
        }
    });
    if (!jack) return JackState::None;
    return in ? JackState::In : JackState::Out;
}

bool parseFakeSwitches(std::string_view text, bool* headphone, bool* microphone) {
    bool named = false;
    eachLine(text, [&](std::string_view line) {
        const size_t sp = line.find(' ');
        if (sp == std::string_view::npos) return;
        const std::string_view name = line.substr(0, sp);
        const std::string_view value = trimView(line.substr(sp + 1));
        const bool on = value == "1";
        if (name == "SW_HEADPHONE_INSERT" || name == "5:2") {
            *headphone = on;
            named = true;
        } else if (name == "SW_MICROPHONE_INSERT" || name == "5:4") {
            *microphone = on;
            named = true;
        }
    });
    return named;
}

bool jackNeeded(std::string_view eqEnable, std::string_view speakerOnly, std::string_view force,
                std::string_view multiVolume) {
    const bool eqReads = androidBool(eqEnable, false) && !androidBool(force, false) && androidBool(speakerOnly, true);
    return eqReads || androidBool(multiVolume, false);
}

const char* eqPluginFor(std::string_view abi) { return abi == "armhf" ? kEqPlugin32 : kEqPlugin64; }

}  // namespace jack

namespace {

using jack::JackState;

constexpr int kPollTimer = 1;
constexpr int kFirstTimer = 2;

class JackModule : public Module {
 public:
    const char* name() const override { return "Jack"; }

    void declare(Declarations& d) override {
        d.uevents("extcon")
            .uevents("input")
            .watch(jack::kKeyEqEnable)
            .watch(jack::kKeyEqSpeakerOnly)
            .watch(jack::kKeyEqForce)
            .watch(jack::kKeyMultiVolume);
    }

    // The modules start before Nano, and the look at every input node takes a while (BOOT-1S 1.5: about 25 ms on
    // an ARC-D) for a key nothing reads before there is sound: the loop's first round does it, with Nano running.
    bool start(Context& ctx) override {
        ctx.setTimerIn(kFirstTimer, 0);
        return true;
    }

    void stop(Context& ctx) override {
        ctx.cancelTimer(kFirstTimer);
        ctx.cancelTimer(kPollTimer);
    }

    void onUevent(Context& ctx, const Uevent& ev) override {
        if (ctx.timerSet(kFirstTimer)) return;   // the first look sees it
        if (ev.subsystem == "input") {
            // A node added or removed (a headset's own input device, a pad): look again.
            if (ev.action == "change") return;
            const size_t before = switches_.size();
            scanSwitches(ctx);
            if (switches_.size() != before) ctx.log(sources());
        } else {
            // An extcon change: its STATE is in the file now. The set of extcon devices is fixed
            // at boot, but a late driver may add one.
            scanExtcon(ctx);
        }
        publish(ctx, "an " + ev.subsystem + " uevent");
        schedule(ctx);
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override {
        const bool was = polling_;
        schedule(ctx);
        // A reader just started needing it: bring the key up to date at once.
        if (polling_ && !was) publish(ctx, "a reader needs it");
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kFirstTimer) {
            scanExtcon(ctx);
            scanSwitches(ctx);
            ctx.log(sources());
            publish(ctx, "the session started");
            schedule(ctx);
            return;
        }
        if (id != kPollTimer) return;
        publish(ctx, "the poll");
        schedule(ctx);
    }

    void nanoEnvironment(Context& ctx, Env& env) override { env.set(jack::kEnvAudioEq, endFor(ctx, "aarch64")); }

    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override {
        env.set(jack::kEnvAudioEq, endFor(ctx, game.abi));
    }

 private:
    void scanExtcon(Context& ctx) {
        extcon_.clear();
        const Sysfs& fs = ctx.sysfs();
        for (const std::string& n : fs.list("/sys/class/extcon")) {
            std::string state;
            if (fs.readAll("/sys/class/extcon/" + n + "/state", &state) &&
                jack::extconJack(state) != JackState::None) {
                extcon_.push_back(n);
            }
        }
    }

    void scanSwitches(Context& ctx) {
        switches_.clear();
        const Sysfs& fs = ctx.sysfs();
        for (const std::string& n : fs.list("/sys/class/input")) {
            // A jack is hardware: a switch a port made for itself is none (core/InputNodes.h).
            if (n.compare(0, 5, "event") != 0 || inputNode(fs, n).isVirtual) continue;
            std::string sw;
            if (!fs.readLine("/sys/class/input/" + n + "/device/capabilities/sw", &sw)) continue;
            if (capabilityHas(sw, SW_HEADPHONE_INSERT) || capabilityHas(sw, SW_MICROPHONE_INSERT)) {
                switches_.push_back(n);
            }
        }
    }

    std::string sources() const {
        if (extcon_.empty() && switches_.empty()) {
            return std::string("no headphone jack found: ") + jack::kKeyHeadphones + " stays 0";
        }
        std::string s = "headphone jack from";
        for (const std::string& n : extcon_) s += " extcon " + n;
        for (const std::string& n : switches_) s += " input " + n + " (switch, polled while needed)";
        return s;
    }

    // A switch node's two jack switches. False when it cannot be read.
    bool readSwitch(Context& ctx, const std::string& node, bool* headphone, bool* microphone) const {
        const std::string path = ctx.path("/dev/input/" + node);
        if (ctx.fakeHw()) {
            // A plain file of switch lines; never a FIFO (the key E2E's nodes), which would block.
            struct stat st;
            if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
            std::string text;
            if (!ctx.sysfs().readAll("/dev/input/" + node, &text)) return false;
            return jack::parseFakeSwitches(text, headphone, microphone);
        }
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return false;
        constexpr size_t kLongBits = sizeof(unsigned long) * 8;
        unsigned long bits[(SW_CNT + kLongBits - 1) / kLongBits] = {};
        const int r = ioctl(fd, EVIOCGSW(sizeof(bits)), bits);
        ::close(fd);
        if (r < 0) return false;
        auto bit = [&](int b) { return ((bits[b / kLongBits] >> (b % kLongBits)) & 1ul) != 0; };
        *headphone = bit(SW_HEADPHONE_INSERT);
        *microphone = bit(SW_MICROPHONE_INSERT);
        return true;
    }

    // In when any source says so; Out when one was read and none says so; None when none was read.
    JackState read(Context& ctx, std::string* from) const {
        JackState st = JackState::None;
        const Sysfs& fs = ctx.sysfs();
        for (const std::string& n : extcon_) {
            std::string text;
            if (!fs.readAll("/sys/class/extcon/" + n + "/state", &text)) continue;
            const JackState s = jack::extconJack(text);
            if (s == JackState::In) {
                *from = "extcon " + n;
                return s;
            }
            if (s == JackState::Out) st = s;
        }
        for (const std::string& n : switches_) {
            bool hp = false, mic = false;
            if (!readSwitch(ctx, n, &hp, &mic)) continue;
            if (hp || mic) {
                *from = "input " + n;
                return JackState::In;
            }
            st = JackState::Out;
        }
        return st;
    }

    void publish(Context& ctx, const std::string& trigger) {
        std::string from;
        const JackState st = read(ctx, &from);
        const std::string value = st == JackState::In ? "1" : "0";
        if (ctx.store().get(jack::kKeyHeadphones) == value) return;
        if (!ctx.store().set(jack::kKeyHeadphones, value)) {
            ctx.log(std::string("cannot write ") + jack::kKeyHeadphones);
            return;
        }
        ctx.log(st == JackState::In ? "headphones in (" + from + "), after " + trigger
                                    : "headphones out, after " + trigger);
    }

    // Polls the switch nodes while a reader needs the key, and only then.
    void schedule(Context& ctx) {
        ConfigStore& s = ctx.store();
        const bool needed = jack::jackNeeded(s.get(jack::kKeyEqEnable), s.get(jack::kKeyEqSpeakerOnly),
                                             s.get(jack::kKeyEqForce), s.get(jack::kKeyMultiVolume));
        polling_ = needed && !switches_.empty();
        if (!polling_) {
            ctx.cancelTimer(kPollTimer);
        } else if (!ctx.timerSet(kPollTimer)) {
            ctx.setTimerIn(kPollTimer, jack::kJackPollMs);
        }
    }

    const char* endFor(Context& ctx, std::string_view abi) const {
        return ctx.sysfs().exists(jack::eqPluginFor(abi)) ? jack::kEqEndPlugin : jack::kEqEndPlain;
    }

    std::vector<std::string> extcon_;     // extcon devices with a HEADPHONE= line
    std::vector<std::string> switches_;   // input nodes with a jack switch ("event5")
    bool polling_ = false;
};

}  // namespace

std::unique_ptr<Module> makeJackModule() { return std::unique_ptr<Module>(new JackModule()); }

}  // namespace session
}  // namespace thimsy
