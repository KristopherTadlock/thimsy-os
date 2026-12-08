// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Fan.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace thimsy {
namespace session {
namespace fan {

const std::vector<Point>& defaultCool() {
    // Guess (Fan.h, Config): the fan starts early and is at full speed by 70 °C.
    static const std::vector<Point> kCurve = {{40, 30}, {50, 50}, {60, 75}, {70, 100}};
    return kCurve;
}

const std::vector<Point>& defaultAuto() {
    // Guess: quiet until 50 °C, full speed by 80 °C.
    static const std::vector<Point> kCurve = {{50, 0}, {60, 40}, {70, 70}, {80, 100}};
    return kCurve;
}

namespace {

bool isSysPath(const std::string& p) { return p.compare(0, 5, "/sys/") == 0; }

// The entry of dir whose `file` reads `want` (a hwmon's name, a thermal zone's type), or "".
std::string findByName(const Sysfs& sysfs, const std::string& dir, const std::string& file, const std::string& want) {
    for (const std::string& e : sysfs.list(dir)) {
        std::string v;
        if (sysfs.readLine(dir + "/" + e + "/" + file, &v) && v == want) return dir + "/" + e;
    }
    return {};
}

int clampInt(int64_t v, int lo, int hi) { return static_cast<int>(std::max<int64_t>(lo, std::min<int64_t>(hi, v))); }

// [[temp_c, percent], ...], temperatures rising, percents 0..100.
bool parseCurve(const json::Value& v, std::vector<Point>* out) {
    if (!v.isArray() || v.size() == 0) return false;
    std::vector<Point> pts;
    for (const json::Value& e : v.elements()) {
        if (!e.isArray() || e.size() != 2) return false;
        const std::vector<json::Value>& pair = e.elements();
        if (!pair[0].isInt() || !pair[1].isInt()) return false;
        const int64_t t = pair[0].asInt();
        const int64_t p = pair[1].asInt();
        if (t < 0 || t > 150 || p < 0 || p > 100) return false;
        if (!pts.empty() && t <= pts.back().tempC) return false;
        pts.push_back(Point{static_cast<int>(t), static_cast<int>(p)});
    }
    *out = pts;
    return true;
}

}  // namespace

bool parseConfig(const json::Value& device, const Sysfs& sysfs, Config* out, std::string* err) {
    const json::Value& f = device["fan"];
    if (!f.isObject()) {
        if (err) *err = "device.json has no fan block";
        return false;
    }
    Config c;
    const std::string hwmon = f["hwmon"].asString("");
    const std::string pwmName = f["pwm"].asString(hwmon.empty() ? "" : "pwm1");
    if (!hwmon.empty()) {
        const std::string base = findByName(sysfs, "/sys/class/hwmon", "name", hwmon);
        if (base.empty()) {
            if (err) *err = "no hwmon named " + hwmon;
            return false;
        }
        c.pwm = isSysPath(pwmName) ? pwmName : base + "/" + pwmName;
    } else {
        c.pwm = pwmName;
    }
    if (!isSysPath(c.pwm) || !sysfs.exists(c.pwm)) {
        if (err) *err = "the fan's PWM " + (c.pwm.empty() ? std::string("is not named") : c.pwm + " is not there");
        return false;
    }
    const std::string enable = f["pwm_enable"].asString("");
    if (!enable.empty()) {
        if (isSysPath(enable)) {
            c.enable = enable;
        } else {
            const size_t slash = c.pwm.rfind('/');
            c.enable = c.pwm.substr(0, slash + 1) + enable;
        }
    } else if (sysfs.exists(c.pwm + "_enable")) {
        c.enable = c.pwm + "_enable";
    }
    if (f["manual_enable"].isInt()) c.manualEnable = clampInt(f["manual_enable"].asInt(), 0, 9);
    if (f["auto_enable"].isInt()) c.autoEnable = clampInt(f["auto_enable"].asInt(), 0, 9);
    if (f["min"].isInt()) c.min = clampInt(f["min"].asInt(), 0, 255);
    if (f["max"].isInt()) c.max = clampInt(f["max"].asInt(), 1, 255);
    if (c.min > c.max) c.min = c.max;

    const std::string zone = f["thermal_zone"].asString("");
    if (!zone.empty()) {
        const std::string z = findByName(sysfs, "/sys/class/thermal", "type", zone);
        if (!z.empty()) c.sensor = z + "/temp";
    }
    if (c.sensor.empty()) c.sensor = f["sensor"].asString("");
    if (c.sensor.empty()) c.sensor = device["thermal"]["sensor"].asString("");   // the importer's

    for (const json::Member& m : f["curves"].members()) {
        std::vector<Point> pts;
        if (parseCurve(m.value, &pts)) c.curves[m.key] = pts;
        // A malformed curve is left out; the built-in one for the mode stands in (logged at start).
    }
    *out = c;
    return true;
}

int pwmForPercent(const Config& c, int percent) {
    if (percent <= 0) return 0;
    if (percent >= 100) return c.max;
    return c.min + ((c.max - c.min) * percent + 50) / 100;
}

int percentAt(const std::vector<Point>& curve, int milliC) {
    if (curve.empty()) return 100;
    if (milliC <= curve.front().tempC * 1000) return curve.front().percent;
    if (milliC >= curve.back().tempC * 1000) return curve.back().percent;
    for (size_t i = 1; i < curve.size(); ++i) {
        const Point& a = curve[i - 1];
        const Point& b = curve[i];
        if (milliC > b.tempC * 1000) continue;
        const int64_t span = static_cast<int64_t>(b.tempC - a.tempC) * 1000;
        const int64_t into = milliC - static_cast<int64_t>(a.tempC) * 1000;
        return a.percent + static_cast<int>((static_cast<int64_t>(b.percent - a.percent) * into) / span);
    }
    return curve.back().percent;
}

int loopPwm(const Config& c, const std::vector<Point>& curve, int milliC, int lastPwm) {
    const int now = pwmForPercent(c, percentAt(curve, milliC));
    if (lastPwm < 0 || now >= lastPwm) return now;
    // Falling: only as far as the curve 3 °C higher allows, so the fan does not hunt.
    return std::min(lastPwm, pwmForPercent(c, percentAt(curve, milliC + kHysteresisMilliC)));
}

}  // namespace fan

namespace {

constexpr int kTimerLoop = 1;

class FanModule : public Module {
 public:
    const char* name() const override { return "Fan"; }

    void declare(Declarations& d) override {
        d.watch(fan::kModeKey).sleepStep(SleepPhase::PostWake, sleeprank::kWakeFamilyHook + 20, "fan");
    }

    bool start(Context& ctx) override {
        std::string err;
        if (!fan::parseConfig(ctx.device(), ctx.sysfs(), &cfg_, &err)) {
            ctx.log("no fan to drive: " + err);
            return true;   // nothing to do here; Fan Speed is hidden (Cap::Fan)
        }
        have_ = true;
        if (cfg_.sensor.empty()) ctx.log("the fan block names no temperature: cool runs the fan at max");
        mode_ = ctx.store().get(fan::kModeKey);
        apply(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key != fan::kModeKey || !have_) return;
        mode_ = value;
        apply(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerLoop && looping_) tick(ctx);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override {
        if (!have_ || phase != SleepPhase::PostWake || id != "fan") return;
        manualSet_ = false;   // write again: the driver may have lost its state in the suspend
        apply(ctx);
    }

 private:
    void apply(Context& ctx) {
        ctx.cancelTimer(kTimerLoop);
        looping_ = false;
        last_ = -1;   // a new mode writes its value once, whatever the PWM held
        const std::string m = mode_ == "off" || mode_ == "max" || mode_ == "cool" ? mode_ : std::string("auto");
        if (m != applied_) ctx.log("Fan Speed " + m);
        applied_ = m;
        if (m == "off" || m == "max") {
            manual(ctx);
            set(ctx, m == "off" ? 0 : cfg_.max);
            return;
        }
        if (m == "auto" && !cfg_.curves.count("auto") && cfg_.autoEnable >= 0 && !cfg_.enable.empty()) {
            // The kernel's own control (its thermal zone's trip points drive the fan).
            write(ctx, cfg_.enable, std::to_string(cfg_.autoEnable));
            manualSet_ = false;
            return;
        }
        auto it = cfg_.curves.find(m);
        curve_ = it != cfg_.curves.end() ? it->second : (m == "cool" ? fan::defaultCool() : fan::defaultAuto());
        manual(ctx);
        looping_ = true;
        tick(ctx);
    }

    void tick(Context& ctx) {
        std::string text;
        int64_t milli = 0;
        if (!cfg_.sensor.empty() && ctx.sysfs().readLine(cfg_.sensor, &text) && parseInt64(text, &milli)) {
            sensorFailed_ = false;
            set(ctx, fan::loopPwm(cfg_, curve_, static_cast<int>(milli), last_));
        } else {
            if (!sensorFailed_) ctx.log("cannot read the temperature (" + cfg_.sensor + "): the fan runs at max");
            sensorFailed_ = true;
            set(ctx, cfg_.max);
        }
        ctx.setTimerIn(kTimerLoop, fan::kIntervalMs);
    }

    void manual(Context& ctx) {
        if (cfg_.enable.empty() || manualSet_) return;
        if (write(ctx, cfg_.enable, std::to_string(cfg_.manualEnable))) manualSet_ = true;
    }

    void set(Context& ctx, int pwm) {
        if (pwm == last_) return;
        if (write(ctx, cfg_.pwm, std::to_string(pwm))) last_ = pwm;
    }

    bool write(Context& ctx, const std::string& path, const std::string& value) {
        std::string err;
        if (ctx.sysfs().write(path, value, &err)) return true;
        ctx.log("cannot write " + path + ": " + err);
        return false;
    }

    fan::Config cfg_;
    bool have_ = false;
    std::string mode_;
    std::string applied_;
    std::vector<fan::Point> curve_;
    bool looping_ = false;
    bool manualSet_ = false;
    bool sensorFailed_ = false;
    int last_ = -1;
};

}  // namespace

std::unique_ptr<Module> makeFanModule() { return std::unique_ptr<Module>(new FanModule()); }

}  // namespace session
}  // namespace thimsy
