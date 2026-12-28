// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/KeyMachine.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <utility>

namespace thimsy {
namespace session {

const char* toString(KeyAction a) {
    switch (a) {
        case KeyAction::Sleep: return "sleep";
        case KeyAction::PowerLongPress: return "power-long-press";
        case KeyAction::VolumeUp: return "volume-up";
        case KeyAction::VolumeDown: return "volume-down";
        case KeyAction::BrightnessUp: return "brightness-up";
        case KeyAction::BrightnessDown: return "brightness-down";
        case KeyAction::SleepKey: return "sleep-key";
        case KeyAction::LidOpen: return "lid-open";
    }
    return "?";
}

KeyMachine::KeyMachine(KeyConfig config) : config_(std::move(config)) {}

void KeyMachine::longAction(const KeyContext& ctx, std::vector<KeyAction>* out) const {
    // With neither Nano nor a game in front the long press does nothing more: a hold of 7 s is
    // PowerWatch's orderly shutdown (OA-17), which replaced the power-off at 3 s. Over a game the
    // home Nano has exited for the launch and the overlay is the stage's child, so gameRunning is
    // what says Nano's overlay can answer (parity plan item 5).
    if (ctx.nanoRunning || ctx.gameRunning) out->push_back(KeyAction::PowerLongPress);
}

void KeyMachine::volumeKey(int dir, const KeyContext& ctx, std::vector<KeyAction>* out) const {
    if (ctx.fnHeld) {
        // The brightness chord. Nano's menu steps it itself (it reads the keys too); the volume
        // never moves while the function button is held.
        if (!ctx.nanoHandlesFn) out->push_back(dir > 0 ? KeyAction::BrightnessUp : KeyAction::BrightnessDown);
        return;
    }
    out->push_back(dir > 0 ? KeyAction::VolumeUp : KeyAction::VolumeDown);
}

std::vector<KeyAction> KeyMachine::onEvent(const KeyEvent& ev, const KeyContext& ctx) {
    std::vector<KeyAction> out;
    if (ev.type == EV_SW && ev.code == SW_LID) {
        bool closed = ev.value != 0;
        if (closed && !lidClosed_) out.push_back(KeyAction::Sleep);
        if (!closed && lidClosed_) out.push_back(KeyAction::LidOpen);
        lidClosed_ = closed;
        return out;
    }
    if (ev.type != EV_KEY) return out;

    switch (ev.code) {
        case KEY_POWER:
            if (ev.value == 1) {
                if (screenOffAt_ >= 0 && ev.time <= screenOffAt_) {
                    powerDown_ = false;   // read late: the press that asked for the sleep
                    return out;
                }
                if (resumedAt_ >= 0 && ev.time <= resumedAt_ + config_.resumeIgnoreMs) {
                    powerDown_ = false;  // the wake press: its release is ignored too
                    return out;
                }
                powerDown_ = true;
                longFired_ = false;
                pressAt_ = ev.time;
            } else if (ev.value == 0) {
                if (!powerDown_) return out;  // a release whose press was not seen
                powerDown_ = false;
                if (longFired_) return out;
                if (ev.time - pressAt_ >= config_.longPressMs) {
                    // The loop did not reach the deadline before the release arrived (a busy loop,
                    // or stamped events replayed at once): the press still was a long one.
                    longFired_ = true;
                    longAction(ctx, &out);
                } else {
                    out.push_back(KeyAction::Sleep);
                }
            }
            return out;
        case KEY_VOLUMEUP:
            if (ev.value == 1 || ev.value == 2) volumeKey(+1, ctx, &out);
            return out;
        case KEY_VOLUMEDOWN:
            if (ev.value == 1 || ev.value == 2) volumeKey(-1, ctx, &out);
            return out;
        case KEY_SLEEP:
            if (ev.value == 1) out.push_back(KeyAction::SleepKey);
            return out;
        case KEY_BRIGHTNESSUP:
            if (ev.value == 1 || ev.value == 2) out.push_back(KeyAction::BrightnessUp);
            return out;
        case KEY_BRIGHTNESSDOWN:
            if (ev.value == 1 || ev.value == 2) out.push_back(KeyAction::BrightnessDown);
            return out;
        default:
            return out;
    }
}

std::vector<KeyAction> KeyMachine::onTick(Ms now, const KeyContext& ctx) {
    std::vector<KeyAction> out;
    if (powerDown_ && !longFired_ && now >= pressAt_ + config_.longPressMs) {
        longFired_ = true;
        longAction(ctx, &out);
    }
    return out;
}

Ms KeyMachine::nextDeadline() const {
    if (powerDown_ && !longFired_) return pressAt_ + config_.longPressMs;
    return kNever;
}

void KeyMachine::noteResumed(Ms now) {
    resumedAt_ = now;
    powerDown_ = false;
    longFired_ = false;
}

void KeyMachine::noteScreenOff(Ms now) {
    screenOffAt_ = now;
    powerDown_ = false;
    longFired_ = false;
}

// ---- Function + Volume: brightness ---------------------------------------------------------------

int brightnessStepFor(int steps) {
    if (steps <= 0) return kAndroidBrightnessStep;
    const int range = kBrightnessMax - kBrightnessMin + 1;   // 255 levels
    return std::max(1, (range + steps / 2) / steps);
}

int stepBrightness(int level, int dir, int step) {
    level = std::max(kBrightnessMin, std::min(kBrightnessMax, level));
    if (step < 1) step = 1;
    const int next = dir > 0 ? level + step : dir < 0 ? level - step : level;
    return std::max(kBrightnessMin, std::min(kBrightnessMax, next));
}

int brightnessPercent(int level) {
    level = std::max(kBrightnessMin, std::min(kBrightnessMax, level));
    return std::max(1, (level * 100 + kBrightnessMax / 2) / kBrightnessMax);
}

int brightnessLevelFromRaw(long long raw, long long max) {
    if (max <= 0) return -1;
    raw = std::max(0LL, std::min(max, raw));
    const long long level = (raw * kBrightnessMax + max / 2) / max;
    return static_cast<int>(std::max<long long>(kBrightnessMin, std::min<long long>(kBrightnessMax, level)));
}

// ---- The volume mirror -----------------------------------------------------------------------------

VolumeMirror volumeMirrorOf(int level) {
    level = std::max(0, std::min(100, level));
    VolumeMirror m;
    m.index = (level + 2) / 5;   // 0-100 in steps of 5: exact; anything else to the nearest step
    if (m.index > m.max) m.index = m.max;
    return m;
}

}  // namespace session
}  // namespace thimsy
