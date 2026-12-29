// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Battery.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

const char kPromptDir[] = "/storage/.config/thimsy/data/system/nano_prompt";
const char kToastKey[] = "sys.gammaos.prompt.toast";

namespace {

constexpr const char* kSupplyDir = "/sys/class/power_supply";

std::string trimmed(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool readNumber(const Sysfs& sysfs, const std::string& abs, int64_t* out) {
    std::string t;
    return sysfs.readLine(abs, &t) && parseInt64(trimmed(t), out);
}

bool saysCharging(const SupplyState& s) { return s.status == "Charging" || s.status == "Full"; }

int clampPercent(int64_t v) { return static_cast<int>(std::max<int64_t>(0, std::min<int64_t>(100, v))); }

// A JSON string literal for text the session made (keys and numbers), escaped all the same.
std::string jsonString(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            char buf[8];
            snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(u));
            out += buf;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

}  // namespace

SupplyState readSupplies(const Sysfs& sysfs) {
    SupplyState s;
    bool chargerTold = false;
    for (const std::string& name : sysfs.list(kSupplyDir)) {
        const std::string dir = std::string(kSupplyDir) + "/" + name;
        std::string type, scope;
        sysfs.readLine(dir + "/type", &type);
        type = trimmed(type);
        // A pad's or a mouse's own battery (hid-playstation, hid-nintendo, Bluetooth HID) says
        // scope Device: neither the console's battery nor its charger.
        if (sysfs.readLine(dir + "/scope", &scope) && trimmed(scope) == "Device") continue;
        int64_t v = 0;
        if (type == "Battery") {
            if (readNumber(sysfs, dir + "/present", &v) && v == 0) continue;
            if (s.batteryFound) continue;   // the first by name
            s.batteryFound = true;
            s.battery = name;
            int64_t now = 0, full = 0;
            if (readNumber(sysfs, dir + "/capacity", &v)) {
                s.percent = clampPercent(v);
            } else if (readNumber(sysfs, dir + "/charge_now", &now) && readNumber(sysfs, dir + "/charge_full", &full) &&
                       full > 0) {
                s.percent = clampPercent(now * 100 / full);
            } else if (readNumber(sysfs, dir + "/energy_now", &now) && readNumber(sysfs, dir + "/energy_full", &full) &&
                       full > 0) {
                s.percent = clampPercent(now * 100 / full);
            }
            std::string status;
            if (sysfs.readLine(dir + "/status", &status)) s.status = trimmed(status);
            if (readNumber(sysfs, dir + "/voltage_now", &v) && v >= 0) s.voltageUv = v;
        } else if (!type.empty()) {
            s.chargers.push_back(name);
            // online is 1, or 2 for a USB PD source on some drivers.
            if (readNumber(sysfs, dir + "/online", &v)) {
                chargerTold = true;
                if (v != 0) s.externalPower = true;
            }
        }
    }
    // The battery's word only where no charger gives one: RK817's driver tells of a pulled charger
    // first and reads the battery's new status after it, and no second event follows.
    if (!chargerTold && saysCharging(s)) s.externalPower = true;
    return s;
}

int BatteryWarner::update(int level, bool plugged) {
    if (level < 0) return 0;
    if (plugged) {
        warned_ = 1000;
        return 0;
    }
    const int t = level <= rules_.criticalPercent ? rules_.criticalPercent
                  : level <= rules_.lowPercent    ? rules_.lowPercent
                                                  : 0;
    if (t <= 0) {
        if (level >= rules_.lowPercent + rules_.rearmAbove) warned_ = 1000;
        return 0;
    }
    if (t >= warned_) return 0;
    warned_ = t;
    return t;
}

bool batteryEmpty(const SupplyState& s, int shutdownMv) {
    if (!s.batteryFound) return false;
    if (s.externalPower && s.status != "Discharging") return false;
    if (s.percent == 0) return true;
    return shutdownMv > 0 && s.voltageUv >= 0 && s.voltageUv < static_cast<long long>(shutdownMv) * 1000;
}

std::string noticeJson(long long gen, const std::string& key, const std::string& arg, Ms durationMs) {
    durationMs = std::max<Ms>(500, std::min<Ms>(10000, durationMs));   // what Nano accepts
    return "{\"v\":1,\"gen\":" + std::to_string(gen) + ",\"kind\":\"notice\",\"key\":" + jsonString(key) +
           ",\"arg\":" + jsonString(arg) + ",\"duration_ms\":" + std::to_string(durationMs) + "}";
}

std::string toastJson(long long gen, const std::string& text, Ms durationMs) {
    durationMs = std::max<Ms>(500, std::min<Ms>(10000, durationMs));
    return "{\"v\":1,\"gen\":" + std::to_string(gen) + ",\"kind\":\"toast\",\"text\":" + jsonString(text) +
           ",\"duration_ms\":" + std::to_string(durationMs) + "}";
}

long long nextToastGen(const std::string& current) {
    long long gen = 0;
    size_t i = 0;
    while (i < current.size() && current[i] >= '0' && current[i] <= '9' && gen < 1000000000000LL) {
        gen = gen * 10 + (current[i] - '0');
        ++i;
    }
    return gen + 1;
}

namespace {

// Writes TEXT into the file that is there, over what it holds: that takes no new room, so it works on a
// full disk. Nothing reads toast.json between two generations, so no reader sees half of it.
bool writeInPlace(const std::string& path, const std::string& text) {
    const int fd = open(path.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = pwrite(fd, text.data(), text.size(), 0) == static_cast<ssize_t>(text.size()) &&
                    ftruncate(fd, static_cast<off_t>(text.size())) == 0;
    return close(fd) == 0 && ok;
}

// toast.json holding what JSON makes of the next generation, then its number in the key. WHAT names it in
// the log.
template <typename Json>
bool writeBanner(Context& ctx, const std::string& what, const Json& json) {
    const long long gen = nextToastGen(ctx.store().get(kToastKey));
    const std::string dir = ctx.path(kPromptDir);
    std::string err;
    // Nano reads it (as root today, as nano once OA-27 lands): readable by everyone, on the data
    // partition, not fsynced (a notice lost in a power cut is nothing to keep).
    // On a full disk the new file has no room (root's reserve is only on newer cards, CU-DATA-ROOM-4):
    // then the last banner's file takes the text.
    const std::string file = dir + "/toast.json", text = json(gen);
    if (!makeDirs(dir, 0755) || (!writeFileAtomic(file, text, AtomicWriteOptions{0644, false}, &err) &&
                                 !writeInPlace(file, text))) {
        ctx.log("cannot write the " + what + ": " + (err.empty() ? "cannot make " + dir : err));
        return false;
    }
    ctx.store().set(kToastKey, std::to_string(gen));
    ctx.log(what + " (banner " + std::to_string(gen) + ")");
    return true;
}

}  // namespace

bool writeNanoNotice(Context& ctx, const std::string& key, const std::string& arg, Ms durationMs) {
    return writeBanner(ctx, "notice " + key + (arg.empty() ? "" : " " + arg),
                       [&](long long gen) { return noticeJson(gen, key, arg, durationMs); });
}

bool writeNanoToast(Context& ctx, const std::string& text, Ms durationMs) {
    return writeBanner(ctx, "toast \"" + text + "\"",
                       [&](long long gen) { return toastJson(gen, text, durationMs); });
}

namespace {

enum Timer { kTimerPoll = 1, kTimerConfirm, kTimerShutdown };

class BatteryModule : public Module {
 public:
    const char* name() const override { return "Battery"; }

    void declare(Declarations& d) override {
        d.uevents("power_supply");
        // After the wake, before Nano hears it is awake: a level that fell while asleep warns at once.
        d.sleepStep(SleepPhase::PostWake, 850, "read");
    }

    bool start(Context& ctx) override {
        const json::Value& mv = ctx.device()["power"]["shutdown_mv"];
        if (mv.isInt() && mv.asInt() > 0) rules_.shutdownMv = static_cast<int>(mv.asInt());
        warner_ = BatteryWarner(rules_);
        evaluate(ctx);
        ctx.setTimerIn(kTimerPoll, rules_.pollMs);
        return true;
    }

    void onUevent(Context& ctx, const Uevent&) override { evaluate(ctx); }

    void onSleepStep(Context& ctx, SleepPhase, const std::string&) override { evaluate(ctx); }

    void onTimer(Context& ctx, int id) override {
        switch (id) {
            case kTimerPoll:
                evaluate(ctx);
                ctx.setTimerIn(kTimerPoll, rules_.pollMs);
                break;
            case kTimerConfirm: {
                if (state_ != State::Confirming) break;
                const SupplyState s = readCarefully(ctx);
                if (stopForPower(ctx, s)) {
                    evaluate(ctx);
                    break;
                }
                if (stopForLevel(ctx, s)) break;
                state_ = State::ShuttingDown;
                ctx.kmsg("battery empty (" + describe(s) + "): powering off in " +
                         std::to_string(rules_.shutdownDelayMs / 1000) + " s");
                writeNanoNotice(ctx, "battery_low", std::to_string(std::max(0, s.percent)));
                ctx.setTimerIn(kTimerShutdown, rules_.shutdownDelayMs);
                break;
            }
            case kTimerShutdown: {
                if (state_ != State::ShuttingDown) break;
                const SupplyState s = readCarefully(ctx);
                if (stopForPower(ctx, s)) {
                    evaluate(ctx);
                    break;
                }
                // Power tapped during the notice: the gauge may have been put right in that sleep.
                if (stopForLevel(ctx, s)) break;
                state_ = State::Done;
                ctx.request("poweroff");   // the orderly one: the game is closed first (Session.cpp)
                break;
            }
            default:
                break;
        }
    }

 private:
    enum class State { None, Confirming, ShuttingDown, Done };

    // No warning and no power-off while the battery itself says that it charges, whatever the charger
    // says: after an unplug that status is seconds old at most, and the 60 s read finds it gone.
    static SupplyState readCarefully(Context& ctx) {
        SupplyState s = readSupplies(ctx.sysfs());
        if (saysCharging(s)) s.externalPower = true;
        return s;
    }

    static std::string describe(const SupplyState& s) {
        std::string d = s.battery + " " + (s.percent >= 0 ? std::to_string(s.percent) + "%" : std::string("?%"));
        if (s.voltageUv >= 0) d += ", " + std::to_string(s.voltageUv / 1000) + " mV";
        if (!s.status.empty()) d += ", " + s.status;
        return d;
    }

    // Outside power that came since the last read, or that charges the battery now, stops an empty
    // shutdown under way; true when it did. A charger that was there all along and is too weak does not.
    bool stopForPower(Context& ctx, const SupplyState& s) {
        const bool came = s.externalPower && !onPower_;
        onPower_ = s.externalPower;
        if (!s.externalPower || (!came && batteryEmpty(s, rules_.shutdownMv))) return false;
        if (state_ != State::Confirming && state_ != State::ShuttingDown) return false;
        ctx.cancelTimer(kTimerConfirm);
        ctx.cancelTimer(kTimerShutdown);
        state_ = State::None;
        ctx.log("outside power came: no power-off");
        return true;
    }

    // A battery that no longer reads empty stops it too; true when it did. Read as empty again later,
    // it gets the whole confirmation again.
    bool stopForLevel(Context& ctx, const SupplyState& s) {
        if (batteryEmpty(s, rules_.shutdownMv)) return false;
        state_ = State::None;
        ctx.log("the battery is not empty after all (" + describe(s) + ")");
        return true;
    }

    void evaluate(Context& ctx) {
        const SupplyState s = readCarefully(ctx);
        if (!s.batteryFound) return;   // mains only, or no battery driver: nothing to warn about
        const int t = warner_.update(s.percent, s.externalPower);
        if (t > 0) {
            ctx.log("battery at " + std::to_string(s.percent) + "%: the " + std::to_string(t) + " % warning");
            writeNanoNotice(ctx, "battery_low", std::to_string(s.percent));
        }
        stopForPower(ctx, s);
        if (state_ == State::None && batteryEmpty(s, rules_.shutdownMv)) {
            state_ = State::Confirming;
            ctx.log("the battery reads empty (" + describe(s) + "): reading it again in " +
                    std::to_string(rules_.emptyConfirmMs / 1000) + " s");
            ctx.setTimerIn(kTimerConfirm, rules_.emptyConfirmMs);
        }
    }

    BatteryRules rules_;
    BatteryWarner warner_;
    State state_ = State::None;
    bool onPower_ = false;   // outside power at the last read
};

}  // namespace

std::unique_ptr<Module> makeBatteryModule() { return std::unique_ptr<Module>(new BatteryModule()); }

}  // namespace session
}  // namespace thimsy
