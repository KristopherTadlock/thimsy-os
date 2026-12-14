// A docked device asleep wakes on a controller's button (nano-144's DockWake: OWNER_DECISIONS_43
// fix-nanousb-6 and fix-review3-1; the owner's rule "when docked, any controller input or the power
// button wakes it"; docs/linux/controls.md Q9; docs/linux/DECISIONS.md CU-W40-D7-4). Header only and
// plain C++: build 44 gammapad's DockWake.h on its own, so thimsy-padd on Linux asks for the wake as
// gammapad asks for it on Android, and gammapad can take this header in place of its own (Android
// TODO.md, after the AOSP job). Held to the same cases (test/unit/NanoDockWake_test.cpp).
//
// The press that counts is gammapad's isPadPress (NanoRumbleRoute.h): a key going down or the d-pad
// hat pushed, never a stick. Nano's own sleep loop, which reads the buttons itself, uses
// usbguard::dockWakeInput (NanoUsbGuard.h).
#pragma once

#include <cstdint>

namespace android {
namespace dockwake {

// At most one wake request this often (gammapad's kDockWakeGapMs).
inline constexpr int64_t kGapMs = 2000;

// gammapad's DockWake: a press at nowMs, with the wake armed (Nano's sys.gammaos.nano.dockwake on
// Android; the session's sys.thimsy.dock.idle with a game in front on Linux). True when a wake should
// be asked for now: armed, and no request in the last kGapMs (a clock that went back counts as a gap).
class PressGap {
public:
    bool press(bool armed, int64_t nowMs) {
        if (!armed) return false;
        if (sent_ && nowMs >= lastMs_ && nowMs - lastMs_ < kGapMs) return false;
        sent_ = true;
        lastMs_ = nowMs;
        return true;
    }

private:
    bool sent_ = false;
    int64_t lastMs_ = 0;
};

}  // namespace dockwake
}  // namespace android
