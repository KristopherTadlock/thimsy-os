// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Accel.h"

#include <math.h>
#include <stdlib.h>

#include <string>
#include <vector>

namespace thimsy {
namespace session {
namespace accel {

namespace {

bool parseDouble(const std::string& text, double* out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double v = strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !isfinite(v)) return false;
    *out = v;
    return true;
}

// A file's number; `def` when the file is not there, false when it is there and does not
// parse (a driver writing something else is not a scale of 1).
bool readNumber(const Sysfs& sysfs, const std::string& path, double def, double* out, bool* present) {
    std::string text;
    if (!sysfs.readLine(path, &text)) {
        *out = def;
        *present = false;
        return true;
    }
    *present = true;
    return parseDouble(text, out);
}

}  // namespace

bool parseConfig(const json::Value& device, Config* out, std::string* err) {
    const json::Value& a = device["sensors"]["accel"];
    if (!a.isObject()) {
        if (err) *err = "device.json has no sensors.accel block";
        return false;
    }
    Config c;
    if (!a["name"].isNull()) {
        c.name = a["name"].asString("");
        // An IIO name as the schema spells it: anything else (a path, a space) matches no
        // device's name file and would only leave Auto hidden with no reason in the log
        // beyond "not there yet".
        const bool nameOk = !c.name.empty() &&
            c.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                     "0123456789_.-") == std::string::npos;
        if (!nameOk) {
            if (err) *err = "sensors.accel.name is not an IIO device name";
            return false;
        }
    }
    const json::Value& m = a["mount_matrix"];
    if (!m.isNull()) {
        if (!m.isArray() || m.size() != 9) {
            if (err) *err = "sensors.accel.mount_matrix is not 9 numbers";
            return false;
        }
        // A signed permutation: each row and column one entry of 1 or -1, the rest 0. Any
        // other matrix would bend gravity into a turn the device is not in.
        const std::vector<json::Value>& e = m.elements();
        for (int i = 0; i < 9; i++) {
            if (!e[i].isNumber()) {
                if (err) *err = "sensors.accel.mount_matrix is not 9 numbers";
                return false;
            }
            c.mount[i] = e[i].asDouble();
            if (c.mount[i] != -1 && c.mount[i] != 0 && c.mount[i] != 1) {
                if (err) *err = "sensors.accel.mount_matrix entries are -1, 0 or 1";
                return false;
            }
        }
        for (int r = 0; r < 3; r++) {
            int row = 0, col = 0;
            for (int k = 0; k < 3; k++) {
                if (c.mount[r * 3 + k] != 0) row++;
                if (c.mount[k * 3 + r] != 0) col++;
            }
            if (row != 1 || col != 1) {
                if (err) *err = "sensors.accel.mount_matrix does not permute the axes";
                return false;
            }
        }
    }
    *out = c;
    return true;
}

std::string findDevice(const Sysfs& sysfs, const Config& cfg) {
    const std::string base = "/sys/bus/iio/devices";
    for (const std::string& e : sysfs.list(base)) {
        if (e.compare(0, 10, "iio:device") != 0) continue;   // triggers share the directory
        const std::string dir = base + "/" + e;
        if (!cfg.name.empty()) {
            std::string name;
            if (!sysfs.readLine(dir + "/name", &name) || name != cfg.name) continue;
        }
        bool channels = true;
        for (const char axis : {'x', 'y', 'z'}) {
            if (!sysfs.exists(dir + "/in_accel_" + axis + "_raw")) channels = false;
        }
        if (channels) return dir;
    }
    return {};
}

bool readSample(const Sysfs& sysfs, const std::string& dir, const Config& cfg, Sample* out) {
    double sharedScale = 1;
    bool sharedPresent = false;
    if (!readNumber(sysfs, dir + "/in_accel_scale", 1, &sharedScale, &sharedPresent)) return false;
    // A scale is a positive factor (the mount matrix carries the signs): zero or negative
    // would leave present reading 1 over a sensor that can never turn the home, or turn it
    // the wrong way.
    if (sharedPresent && !(sharedScale > 0)) return false;
    double v[3] = {0, 0, 0};
    int scaledAxes = 0;   // axes a scale file (shared or per-axis) scaled
    const char axes[3] = {'x', 'y', 'z'};
    for (int i = 0; i < 3; i++) {
        const std::string chan = dir + "/in_accel_" + axes[i];
        std::string text;
        int64_t raw = 0;
        if (!sysfs.readLine(chan + "_raw", &text) || !parseInt64(text, &raw)) return false;
        double scale = sharedScale, offset = 0;
        bool present = false;
        if (!readNumber(sysfs, chan + "_scale", sharedScale, &scale, &present)) return false;
        if (present && !(scale > 0)) return false;
        if (sharedPresent || present) scaledAxes++;
        if (!readNumber(sysfs, chan + "_offset", 0, &offset, &present)) return false;
        v[i] = (static_cast<double>(raw) + offset) * scale;
        if (!isfinite(v[i])) return false;
    }
    // Mixed units: some axes in m/s^2, others in raw counts. Neither the magnitude nor the
    // ratios mean anything then (x_scale 0.0096 alone reads Portrait's x as -9.8 beside a
    // raw y of 15, and the turn comes out Landscape), so the reading is refused, as a zero
    // or negative scale is: present stays 0 and Auto hidden rather than wrong.
    if (scaledAxes != 0 && scaledAxes != 3) return false;
    Sample s;
    s.x = cfg.mount[0] * v[0] + cfg.mount[1] * v[1] + cfg.mount[2] * v[2];
    s.y = cfg.mount[3] * v[0] + cfg.mount[4] * v[1] + cfg.mount[5] * v[2];
    s.z = cfg.mount[6] * v[0] + cfg.mount[7] * v[1] + cfg.mount[8] * v[2];
    s.scaled = scaledAxes == 3;
    *out = s;
    return true;
}

int turnForSample(const Sample& s, int currentTurn) {
    const double total = sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
    if (!(total > 0)) return -1;
    // A scaled reading at rest is gravity, 9.81 m/s^2; far from it the device is moving
    // (or the scale is not the IIO ABI's), and its direction is not the pose's.
    if (s.scaled && (total < 4.9 || total > 14.7)) return -1;
    const double inPlane = sqrt(s.x * s.x + s.y * s.y);
    if (inPlane < 0.5 * total) return -1;   // too flat: the last turn stands
    // The world's up in the device's frame (Accel.h): +y landscape, +x a quarter turn
    // anticlockwise (Portrait (reverse)), -y upside down, -x clockwise (Portrait).
    const double ax = fabs(s.x), ay = fabs(s.y);
    const int turn = ay >= ax ? (s.y >= 0 ? 0 : 180) : (s.x >= 0 ? 90 : 270);
    const double dominant = ay >= ax ? ay : ax;
    const double other = ay >= ax ? ax : ay;
    if (turn != currentTurn && dominant < 1.5 * other) return -1;   // near a diagonal
    return turn;
}

int parseTurn(const std::string& text) {
    if (text == "0") return 0;
    if (text == "90") return 90;
    if (text == "180") return 180;
    if (text == "270") return 270;
    return -1;
}

}  // namespace accel

namespace {

constexpr int kTimerPoll = 1;

class AccelModule : public Module {
 public:
    const char* name() const override { return "Accel"; }

    void declare(Declarations& d) override {
        d.watch(accel::kOrientationKey)
            .watch(accel::kShownKey)
            .watch(accel::kPowerStateKey)
            .uevents("iio")
            .sleepStep(SleepPhase::PostWake, 850, "accel");
    }

    bool start(Context& ctx) override {
        std::string err;
        if (!accel::parseConfig(ctx.device(), &cfg_, &err)) {
            ctx.log("no accelerometer to read: " + err);
            publish(ctx, false);
            return true;   // nothing to do here; Auto is hidden (Cap::Accelerometer)
        }
        declared_ = true;
        orientation_ = ctx.store().get(accel::kOrientationKey);
        discover(ctx, true);
        schedule(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (!declared_) return;
        if (key == accel::kOrientationKey) {
            orientation_ = value;
            if (orientation_ == "auto" && !dir_.empty()) poll(ctx);
            schedule(ctx);   // Auto starts the poll; a fixed row stops it
        }
        // Shown on the panel again, or awake again: the poll's next reading asks for the
        // restart, once Nano's Display has published the turn it shows. Nothing here, so a
        // take-back that already turns the home is not raced.
    }

    void onUevent(Context& ctx, const Uevent&) override {
        // A sensor that probes late, and one that goes away or is replaced under a fixed
        // row (where nothing polls, so present would otherwise stay 1 over a sensor that
        // is gone). The same device still there is nothing: no re-seed past the stability
        // run for a uevent that changed nothing.
        if (declared_ && accel::findDevice(ctx.sysfs(), cfg_) != dir_) {
            discover(ctx, false);
            schedule(ctx);
        }
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kTimerPoll || !declared_) return;
        if (dir_.empty()) {
            discover(ctx, false);
        } else if (orientation_ == "auto") {
            poll(ctx);
        }
        schedule(ctx);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override {
        // The device may have turned while it slept. The poll (Auto) reads it again once
        // the wake's steps are done; a fixed row needs nothing.
        if (declared_ && phase == SleepPhase::PostWake && id == "accel") schedule(ctx);
    }

 private:
    // Finds the sensor and seeds the turn from one reading. False: not there (yet), or a
    // reading that failed; present reads "0" either way, so Auto stays hidden until the
    // reader can turn the home.
    bool discover(Context& ctx, bool first) {
        dir_ = accel::findDevice(ctx.sysfs(), cfg_);
        accel::Sample s;
        if (dir_.empty() || !accel::readSample(ctx.sysfs(), dir_, cfg_, &s)) {
            if (first || present_) {
                ctx.log(dir_.empty() ? "no IIO accelerometer" +
                                           (cfg_.name.empty() ? std::string() : " named " + cfg_.name) +
                                           " yet: Auto stays hidden"
                                     : "cannot read " + dir_ + ": Auto stays hidden");
            }
            dir_.clear();
            failures_ = 0;
            publish(ctx, false);
            return false;
        }
        failures_ = 0;
        if (!present_) ctx.log("the accelerometer is " + dir_);
        publish(ctx, true);
        turn_.seed(accel::turnForSample(s, turn_.stable()));
        publishTurn(ctx);
        return true;
    }

    void poll(Context& ctx) {
        accel::Sample s;
        if (!accel::readSample(ctx.sysfs(), dir_, cfg_, &s)) {
            if (++failures_ >= accel::kStableReads) {
                ctx.log("cannot read " + dir_ + ": looking for the accelerometer again");
                dir_.clear();
                failures_ = 0;
                publish(ctx, false);
            }
            return;
        }
        failures_ = 0;
        if (turn_.feed(accel::turnForSample(s, turn_.stable()))) {
            publishTurn(ctx);
            ctx.log("the home's Auto turn is " + std::to_string(turn_.stable()) + " degrees");
        }
        maybeRestart(ctx);
    }

    // The home shows another turn than Auto's, on the panel, awake, with no game: a new
    // Nano turns it (Accel.h). The cooldown keeps a Nano that does not come back (or a
    // home_turn nobody updates) from being restarted in a loop.
    void maybeRestart(Context& ctx) {
        if (orientation_ != "auto" || turn_.stable() < 0) return;
        if (ctx.store().get(accel::kShownKey) != "panel") return;
        if (ctx.store().get(accel::kPowerStateKey) == "sleeping") return;
        if (ctx.gamePgid() != 0 || !ctx.nanoRunning()) return;
        const int shown = accel::parseTurn(ctx.store().get(accel::kHomeTurnKey));
        if (shown < 0 || shown == turn_.stable()) return;
        const Ms now = ctx.now();
        if (lastRestart_ >= 0 && now - lastRestart_ < accel::kRestartCooldownMs) return;
        lastRestart_ = now;
        ctx.log("Screen Orientation Auto turns the home " + std::to_string(turn_.stable()) +
                " degrees; starting Nano again");
        ctx.request("restart-nano");
    }

    void schedule(Context& ctx) {
        ctx.cancelTimer(kTimerPoll);
        if (!declared_) return;
        if (dir_.empty()) {
            ctx.setTimerIn(kTimerPoll, accel::kRediscoverMs);
        } else if (orientation_ == "auto") {
            ctx.setTimerIn(kTimerPoll, accel::kPollMs);
        }
    }

    void publish(Context& ctx, bool present) {
        present_ = present;
        ctx.store().set(accel::kPresentKey, present ? "1" : "0");
        if (!present) ctx.store().set(accel::kTurnKey, "");
    }

    void publishTurn(Context& ctx) {
        if (turn_.stable() >= 0) ctx.store().set(accel::kTurnKey, std::to_string(turn_.stable()));
    }

    accel::Config cfg_;
    bool declared_ = false;
    bool present_ = false;
    std::string dir_;
    std::string orientation_;
    accel::StableTurn turn_;
    int failures_ = 0;
    Ms lastRestart_ = -1;
};

}  // namespace

std::unique_ptr<Module> makeAccelModule() { return std::unique_ptr<Module>(new AccelModule()); }

}  // namespace session
}  // namespace thimsy
