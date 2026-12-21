// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Accel: the IIO accelerometer reader behind Display > Screen Orientation's Auto (IIO-ACCEL;
// DECISIONS.md CU-IIO-ACCEL-1, amending CU-W40-D4-2). A device whose device.json has a
// sensors.accel block (linux/schema/device.d/sensors.schema.json; thimsy-prop derives
// ro.thimsy.device.accelerometer from it) gets:
//
//   sys.thimsy.accel.present  "1" while the declared IIO device is there and a sample reads,
//                             else "0". With the device flag it is Nano's Cap::Accelerometer, so
//                             Auto is offered only where this reader can turn the home.
//   sys.thimsy.accel.turn     the home's turn in degrees (0, 90, 180, 270, in the Screen
//                             Orientation row's sense: Landscape 0, Portrait (reverse) 90,
//                             Landscape (reverse) 180, Portrait 270), from the last stable
//                             reading; empty until one reads. Nano's Linux Display turns the
//                             home by it at each start while the row is Auto.
//
// While the row is Auto the module polls the sensor (kPollMs, as Jack polls its switch) and,
// when the stable turn no longer matches the turn Nano's home shows
// (sys.thimsy.display.home_turn, which the Display publishes) on the panel with no game
// running and the device awake, asks the session for restart-nano: the home's size is fixed
// when Nano starts (CU-W40-D4-2), so a new turn is a new Nano, as a fixed choice's change is.
// At any other row it does not poll: one sample at start seeds the turn, so choosing Auto (or
// Nano's next start) already knows it.
//
// The sensor is found by name under /sys/bus/iio/devices, never by its number (S04board's
// find_iio rule), and read through in_accel_{x,y,z}_raw with in_accel_scale (or a per-axis
// in_accel_<axis>_scale) and in_accel_<axis>_offset, the IIO ABI's processed value
// (raw + offset) * scale in m/s^2. device.json's mount_matrix maps the sensor's axes to the
// device's: x right and y up in the natural (landscape) pose, z out of the screen, where a
// resting accelerometer reads the world's up (landscape upright: +y; turned a quarter
// clockwise into portrait: -x). No device Thimsy's Linux build supports today declares one,
// so the matrix's identity default is a guess.
// TODO(Phase 0): on the first device with an accelerometer, fill sensors.accel (the IIO name
// and the mount matrix), and check each pose's turn against Android's Auto on the same unit.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"
#include "core/Types.h"
#include "io/Sysfs.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace accel {

constexpr const char* kOrientationKey = "persist.gammaos.nano.orientation";
constexpr const char* kPresentKey = "sys.thimsy.accel.present";
constexpr const char* kTurnKey = "sys.thimsy.accel.turn";
constexpr const char* kShownKey = "sys.thimsy.display.shown";            // Nano's Display
constexpr const char* kHomeTurnKey = "sys.thimsy.display.home_turn";     // Nano's Display
constexpr const char* kPowerStateKey = "sys.thimsy.power.state";         // the session
constexpr Ms kPollMs = 500;          // while the row is Auto (Jack's rate for a switch)
constexpr Ms kRediscoverMs = 5000;   // a declared sensor that has not probed yet
constexpr Ms kRestartCooldownMs = 5000;
constexpr int kStableReads = 3;      // consecutive readings of a new turn before it stands

struct Config {
    std::string name;        // the IIO device's name; "" takes the first with accel channels
    double mount[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};   // row-major, sensor axes to the device's
};

// device.json's sensors.accel block; false with *err when the device declares none, or the
// block is malformed (a mount_matrix that is not a signed permutation of the axes).
bool parseConfig(const json::Value& device, Config* out, std::string* err);

// The IIO device directory ("/sys/bus/iio/devices/iio:deviceN") for cfg, or "" when none
// matches: the name, when given, and in_accel_{x,y,z}_raw all there.
std::string findDevice(const Sysfs& sysfs, const Config& cfg);

// One reading in the device's frame (the mount matrix applied). `scaled`: every axis had a
// scale file (shared or per-axis), so the value is in m/s^2 and its magnitude means
// something; with no scale file at all the raw counts' ratios are all that is known. A
// reading where only some axes have a scale file mixes units and is refused (readSample
// returns false).
struct Sample {
    double x = 0, y = 0, z = 0;
    bool scaled = false;
};

// Reads dir's in_accel_* channels. False when a raw channel cannot be read or parsed, a
// scale/offset file that is there does not parse, a scale is not a positive factor, or
// only some axes have a scale file (mixed units).
bool readSample(const Sysfs& sysfs, const std::string& dir, const Config& cfg, Sample* out);

// The home's turn for a reading, or -1 for no decision: the device too flat (the in-plane
// part under half the whole), a scaled magnitude far from gravity (the device is being
// shaken, or the scale is not m/s^2), or the reading near a diagonal, where a turn other
// than `currentTurn` (-1: none yet) must win by half again to take over, so the home does
// not hunt between two turns at 45 degrees.
int turnForSample(const Sample& s, int currentTurn);

// A turn from a key's text ("0", "90", "180", "270"), or -1.
int parseTurn(const std::string& text);

// Consecutive readings of one new turn before it becomes the stable turn. A reading with no
// decision (-1) breaks the run and keeps the stable turn: flat on a table, the home stays
// as it was. seed() takes the first reading at once (the module's start, before Nano).
class StableTurn {
 public:
    int stable() const { return stable_; }
    void seed(int turn) {
        if (turn >= 0) stable_ = turn;
        candidate_ = -1;
        run_ = 0;
    }
    // True when this reading made a new turn stable.
    bool feed(int turn) {
        if (turn < 0 || turn == stable_) {
            candidate_ = -1;
            run_ = 0;
            return false;
        }
        if (turn != candidate_) {
            candidate_ = turn;
            run_ = 1;
        } else {
            run_++;
        }
        if (run_ < kStableReads) return false;
        stable_ = turn;
        candidate_ = -1;
        run_ = 0;
        return true;
    }

 private:
    int stable_ = -1;
    int candidate_ = -1;
    int run_ = 0;
};

}  // namespace accel

std::unique_ptr<Module> makeAccelModule();

}  // namespace session
}  // namespace thimsy
