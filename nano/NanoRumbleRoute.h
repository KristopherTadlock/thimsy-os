// Where a game's rumble on player 1's pad goes when an external controller is merged into it
// (docs/linux/controls.md P-40, P-42; OA-76 Q1). Header only and plain C++: gammapad's rule from
// build 43 (its RumbleRoute.h, chooseRumbleRoute) on abstract pad ids instead of fds, so thimsy-padd
// on Linux routes Thimsy Gamepad's rumble as gammapad routes its virtual pad's, and gammapad can take
// this header in place of its own (Android TODO.md, after the AOSP job). Held to the same cases on
// both (test/unit/NanoRumbleRoute_test.cpp; padd's rumble route cases).
//
//  - An explicit Vibration Device (persist.gammaos.gamepad.ff_vibrate_device) wins: a merged pad of
//    that name that can rumble, else that device found by name elsewhere (the direct path: padd, the
//    built-in motor's node or an unmerged pad's node; gammapad, the device opened by name).
//  - Auto (no Vibration Device, the default, or one not found): the pad whose button was pressed
//    last. The built-in pad's rumble is the handheld's own motor. An external pad that can rumble
//    (FF_RUMBLE) gets it; one that can't gets none, and the handheld's motor stays off. Before any
//    press, and after the last pad pressed is unplugged, the built-in pad counts.
#pragma once

#include <string>
#include <vector>

namespace android {
namespace rumbleroute {

inline constexpr const char* kVibrationDeviceKey = "persist.gammaos.gamepad.ff_vibrate_device";

// A press that shows the player picked up a pad: a key going down or the d-pad hat pushed. Sticks
// and triggers don't count, so a resting pad's drift never takes the rumble from the one in use.
// type and code as evdev numbers (EV_KEY 1, EV_ABS 3, ABS_HAT0X 0x10, ABS_HAT0Y 0x11).
inline bool isPadPress(int type, int code, int value) {
    if (type == 1) return value == 1;
    if (type == 3) return (code == 0x10 || code == 0x11) && value != 0;
    return false;
}

struct Pad {
    int id = -1;
    std::string name;      // EVIOCGNAME
    bool builtIn = false;  // the handheld's own pad: its rumble is the handheld's motor
    bool hasFF = false;    // FF_RUMBLE
};

struct Route {
    enum Kind {
        kPad,      // pads[i] with this id: a merged external pad
        kDirect,   // the Vibration Device, found by name outside the merged pads
        kBuiltIn,  // the handheld's own motor
        kNone,     // nowhere: an external pad without rumble is in use
    };
    Kind kind = kBuiltIn;
    int id = -1;
};

// pads: player 1's pads (the built-in one, and the merged one if any). lastId: the pad pressed last
// (-1: none yet, or unplugged). vibrationDevice: the Vibration Device's name ("" = Auto).
// directResolved: that name was found among the other devices.
inline Route choose(const std::vector<Pad>& pads, int lastId, const std::string& vibrationDevice,
                    bool directResolved) {
    Route r;
    if (!vibrationDevice.empty()) {
        // A merged pad of that name, the one in use first (two pads can share a name).
        const Pad* named = nullptr;
        for (const auto& p : pads) {
            if (p.builtIn || !p.hasFF || p.name != vibrationDevice) continue;
            if (!named || p.id == lastId) named = &p;
        }
        if (named) {
            r.kind = Route::kPad;
            r.id = named->id;
            return r;
        }
        if (directResolved) {
            r.kind = Route::kDirect;
            return r;
        }
        // Not found (unplugged): as Auto.
    }
    const Pad* last = nullptr;
    for (const auto& p : pads) {
        if (p.id == lastId) last = &p;
    }
    if (!last || last->builtIn) {
        r.kind = Route::kBuiltIn;
    } else if (last->hasFF) {
        r.kind = Route::kPad;
        r.id = last->id;
    } else {
        r.kind = Route::kNone;
    }
    return r;
}

inline const char* routeName(Route::Kind kind) {
    switch (kind) {
        case Route::kPad: return "the merged pad";
        case Route::kDirect: return "the Vibration Device";
        case Route::kBuiltIn: return "the built-in motor";
        case Route::kNone: return "nowhere (the pad in use has no rumble)";
    }
    return "?";
}

}  // namespace rumbleroute
}  // namespace android
