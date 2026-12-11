// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Force feedback on the virtual pad, turned into commands for the device's vibrator node
// (pwm-vibrator, pm8xxx-vibrator: memless FF_RUMBLE input devices named by pad.rumble.source).
// Pure: time is passed in.
//
// The pad advertises FF_RUMBLE and FF_GAIN. Every uploaded effect keeps its own timing (delay,
// length, repeat count, as the kernel's ff-memless plays them); the magnitudes of the effects
// active at a moment are summed per motor, clamped and scaled by the gain, and each change of the
// sum is one command. A command carries how long it may run unattended (until the soonest end of
// an active effect, 0 for "until the next command"), so the motor stops by itself if padd dies.
//
// Gamepad Settings > Vibration's PWM Enable and PWM Intensity (persist.gammaos.gamepad.pwm_enable and
// pwm_intensity; controls.md P-42, 11.8) act on the built-in motor only, as gammapad's do on Android
// (its README: "Enable the built-in motor (the PWM vibration bridge and the direct path)"): the daemon
// passes each command for the motor, or for the device the Vibration Device names, through
// motorCommand, on top of the game's FF_GAIN. A merged pad's own rumble is not changed.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace padd {

struct RumbleEffect {
    int id = -1;
    uint16_t strong = 0;
    uint16_t weak = 0;
    uint32_t lengthMs = 0;  // 0: until stopped
    uint32_t delayMs = 0;
};

struct VibCommand {
    bool on = false;
    uint16_t strong = 0;
    uint16_t weak = 0;
    uint32_t durationMs = 0;  // when on; 0: until the next command
    bool operator==(const VibCommand& o) const {
        return on == o.on && strong == o.strong && weak == o.weak && durationMs == o.durationMs;
    }
};

// PWM Enable and PWM Intensity.
struct MotorLevel {
    bool enabled = true;   // pwm_enable: 1 unless set to 0
    int intensity = 255;   // pwm_intensity: 0..255
    bool operator==(const MotorLevel& o) const { return enabled == o.enabled && intensity == o.intensity; }
    bool operator!=(const MotorLevel& o) const { return !(*this == o); }
};

// The level as the store has it; get(key) gives a key's value, "" when unset. Read as gammapad's
// GetIntProperty reads them: a value that is not a number is the default (on, 255).
MotorLevel motorLevelFrom(const std::function<std::string(const std::string&)>& get);

// A command for the built-in motor at that level: off when PWM Enable is off, both motors scaled by
// intensity / 255 (on top of FF_GAIN, which the command already carries) otherwise; a command scaled
// to nothing is off.
VibCommand motorCommand(const VibCommand& c, const MotorLevel& level);

// After the settings are read again: whether what plays now (Rumble::current) is sent again, through
// motorCommand at the new level. True when PWM Enable or Intensity changed and the motor plays (now
// is on) or the last command sent to it left it on (lastSentOn), so a level change mid-rumble shows at
// once, a level of 0 stops the motor and a level back from 0 starts it again. The daemon and the
// replay both ask it.
bool resendOnLevelChange(const MotorLevel& before, const MotorLevel& after, const VibCommand& now, bool lastSentOn);

class Rumble {
 public:
    explicit Rumble(int maxEffects = 16) : maxEffects_(maxEffects) {}

    // A new effect or an update of one (same id); an update keeps it playing. 0, or -EINVAL for
    // an id outside 0..maxEffects-1.
    int upload(const RumbleEffect& e, int64_t nowNs, std::vector<VibCommand>* out);
    // Stops and forgets the effect. 0, or -EINVAL for an unknown id.
    int erase(int id, int64_t nowNs, std::vector<VibCommand>* out);
    // count > 0 plays the effect count times; 0 stops it. Unknown ids are ignored.
    void play(int id, int count, int64_t nowNs, std::vector<VibCommand>* out);
    // FF_GAIN: 0..0xffff, applied to every effect.
    void setGain(uint16_t gain, int64_t nowNs, std::vector<VibCommand>* out);
    // Moves time on: ends and starts effects whose time has come.
    void tick(int64_t nowNs, std::vector<VibCommand>* out);
    // The next time the output can change by itself; -1 when nothing is pending.
    int64_t nextDeadlineNs() const;
    // Stops everything (shutdown); effects stay uploaded. Intercept stops nothing (CU-W40-D17-1).
    void stopAll(int64_t nowNs, std::vector<VibCommand>* out);
    // The command playing now, with what is left of its time (off when nothing plays or it ran out):
    // sent again when the motor's level changes mid-rumble.
    VibCommand current(int64_t nowNs) const;

    int maxEffects() const { return maxEffects_; }

 private:
    struct Slot {
        RumbleEffect effect;
        bool playing = false;
        int64_t startNs = 0;
        int count = 0;
    };
    // Whether slot s is active at t, and when its current state ends (-1: never).
    bool activeAt(const Slot& s, int64_t t, int64_t* changeNs) const;
    void update(int64_t nowNs, std::vector<VibCommand>* out);

    int maxEffects_;
    std::map<int, Slot> slots_;
    uint16_t gain_ = 0xffff;
    int64_t now_ = 0;
    VibCommand last_;
    int64_t lastExpiryNs_ = -1;  // when last_ runs out by itself; -1: never
};

}  // namespace padd
