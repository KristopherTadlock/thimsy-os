// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The system keys (IMPLEMENTATION F.1, plan 5.2): the power key, the volume keys, the lid switch and
// nothing else. Pure: events and "now" come in, actions go out; time is the events' own
// CLOCK_MONOTONIC stamps and the loop's clock.
//
//   power  short press (released before longPressMs): sleep.
//          long press (held for longPressMs): goes to Nano when Nano or a game is in front (at the
//          home its power menu; over a game the overlay's Quick Menu, toggled); nothing when
//          neither is. The action fires when the time is reached, while the key is
//          still held; the release then does nothing. Longer holds are PowerWatch's (OA-17, 7 s
//          orderly shutdown, core/PowerWatch.h), which replaced the immediate power-off at 3 s
//          with Nano not running (FlipBase's pwrkeyd idea) in SESSION-POWER.
//          After a resume, power events stamped within resumeIgnoreMs of it are dropped, and a
//          release whose press was not seen is ignored: the press that woke the device must not
//          put it back to sleep.
//   volume a press or autorepeat of KEY_VOLUMEUP/DOWN is one step. With the function button held
//          (padd's sys.thimsy.padd.fn, KeyContext::fnHeld) it is a brightness step instead (C-9b,
//          OA-69 Q14), or nothing when Nano's own menu is in front and steps the brightness itself
//          (KeyContext::nanoHandlesFn): never a volume step.
//   sleep  a press of KEY_SLEEP is SleepKey: a sleep, never a wake (Android's KEYCODE_SLEEP).
//   bright a press or autorepeat of KEY_BRIGHTNESSUP/DOWN is a brightness step, Nano's menu in front
//          or not (Nano reads no brightness keys). These two come from a button action's key on
//          padd's Thimsy Keys (CU-W40-D5-7) or a keyboard that has them.
//   lid    SW_LID closing is a sleep. Opening is LidOpen: after a suspend the kernel has already
//          woken the device, so the session acts on it only while it dozes (the scraper keeps the
//          device up, so nothing else would light the screen).
//
// The MODE + Start quit combo on the Thimsy Gamepad is gone (STAGE-2, W40-D1; OA-69 Q3): thimsy-padd's
// 3 s hold of the function button runs the profile's quit, the stage's close (PADD-ROUTER).
//
// The brightness chord's step and the volume mirror (Nano's shared bar, Y-2b) are small pure rules
// kept here with the keys that use them.
#pragma once

#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {

struct KeyEvent {
    int type = 0;
    int code = 0;
    int value = 0;  // 0 release, 1 press, 2 autorepeat; for EV_SW 1 closed, 0 open
    Ms time = 0;
};

enum class KeyAction {
    Sleep,
    PowerLongPress,  // Nano or a game is in front: a long press for Nano (power menu / Quick Menu)
    VolumeUp,
    VolumeDown,
    BrightnessUp,    // function + Volume Up (C-9b), or KEY_BRIGHTNESSUP
    BrightnessDown,  // function + Volume Down, or KEY_BRIGHTNESSDOWN
    SleepKey,        // KEY_SLEEP: a sleep, never a wake
    LidOpen,  // SW_LID went from closed to open
};

const char* toString(KeyAction a);

struct KeyConfig {
    // PhoneWindowManager's power long press on Android (AOSP's config_globalActionsKeyTimeout,
    // about 0.5 s; nano-144 does not change it): the session owns the power key on Linux as
    // PhoneWindowManager does on a standard Android home, so the hold is Android's, at the home
    // and over a game alike. The grabbing home's 1.5 s hold is its own, not
    // this one's (parity plan item 5, DECISIONS.md CU-POWERHOLD-1).
    Ms longPressMs = 500;
    Ms resumeIgnoreMs = 1000;
};

struct KeyContext {
    bool nanoRunning = false;
    bool gameRunning = false;
    // The function button is held (padd's sys.thimsy.padd.fn is "1"): the volume keys step the
    // brightness. Read only for volume key events.
    bool fnHeld = false;
    // Nano's own menu is in front (Nano runs, and no game does or the Quick Menu is shown over one):
    // Nano reads the volume keys too and steps the brightness itself on function + Volume, as on
    // Android, so the session does nothing with that chord.
    bool nanoHandlesFn = false;
};

class KeyMachine {
 public:
    explicit KeyMachine(KeyConfig config = {});

    std::vector<KeyAction> onEvent(const KeyEvent& ev, const KeyContext& ctx);
    std::vector<KeyAction> onTick(Ms now, const KeyContext& ctx);
    Ms nextDeadline() const;

    // The device has just resumed at `now` (the write to /sys/power/state returned).
    void noteResumed(Ms now);
    // The screen went off at `now` for a sleep without a suspend (SleepPlan.h). A press from before
    // it asked for that sleep: its release, or its long press, does not wake the device. Any later
    // press is a new one.
    void noteScreenOff(Ms now);

    bool lidClosed() const { return lidClosed_; }
    bool powerHeld() const { return powerDown_; }

 private:
    // The long press's action, if any (Nano or a game in front: Nano's power menu / Quick Menu).
    void longAction(const KeyContext& ctx, std::vector<KeyAction>* out) const;
    void volumeKey(int dir, const KeyContext& ctx, std::vector<KeyAction>* out) const;

    KeyConfig config_;
    bool powerDown_ = false;
    bool longFired_ = false;
    Ms pressAt_ = 0;
    Ms resumedAt_ = -1;
    Ms screenOffAt_ = -1;
    bool lidClosed_ = false;
};

// ---- Function + Volume: brightness (C-9b) ------------------------------------------------------

// Nano's brightness level is 1-255 (persist.gammaos.nano.brightness, the record both Nano and the
// session keep); Android's brightness keys step it by 26, about a tenth (NanoMenu::adjustBrightness).
constexpr int kBrightnessMin = 1;
constexpr int kBrightnessMax = 255;
constexpr int kAndroidBrightnessStep = 26;

// The step for device.json's power.brightness_steps (the number of steps from the lowest to the
// highest level): 255 / steps rounded, at least 1. 0 or less (not given): Android's step.
int brightnessStepFor(int steps);
// level moved one step up (dir > 0) or down, kept to 1-255. A level out of range is clamped first.
int stepBrightness(int level, int dir, int step);
// The brightness verb's percentage for a level: rounded, at least 1 (the chord never turns the
// backlight off).
int brightnessPercent(int level);
// A level from the backlight's raw value and its max_brightness, as Nano scales them; -1 when max
// is not positive.
int brightnessLevelFromRaw(long long raw, long long max);

// ---- The volume mirror (Y-2b) -----------------------------------------------------------------

// Nano's volume bar reads the index and range Android's PhoneWindowManager publishes
// (persist.gammaos.nano.volume and persist.gammaos.nano.volmax). The session's level is 0-100 in
// steps of 5, so the index is level / 5 out of 20.
constexpr int kVolumeMirrorMax = 20;
struct VolumeMirror {
    int index = 0;
    int max = kVolumeMirrorMax;
};
VolumeMirror volumeMirrorOf(int level);

}  // namespace session
}  // namespace thimsy
