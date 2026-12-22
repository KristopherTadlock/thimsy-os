// The axes gammapad's virtual pad sends the right stick on, for the calibration wizard (Gamepad
// Settings > Calibrate): gammapad applies persist.gammaos.gamepad.cal_axisN by the code the axis goes
// out on, so the right stick's calibration must be saved under that code. Every identity but the Xbox
// 360 layout (device_pid 0x02fd) has a real Xbox Wireless Controller's axes: the right stick on
// ABS_Z/ABS_RZ and no ABS_RX/ABS_RY at all (gammapad PadAxes.h, padaxes53). The wizard used to save it
// to ABS_RX/ABS_RY whatever the identity, so the right stick's calibration never took effect.
// No Android calls: Android's Nano and the Linux build (nanoplat) can share it.
#pragma once

#include <linux/input.h>

#include <cstdlib>
#include <string>

namespace nanopadaxes {

struct StickAxes {
    int x, y;
};

// DEVICE_PID: persist.gammaos.gamepad.device_pid as set ("0x0b13", "2835", empty for the default).
inline int devicePid(const std::string& prop) {
    if (prop.empty()) return 0x0b13;
    char* end = nullptr;
    const long n = std::strtol(prop.c_str(), &end, 0);
    return end && *end == '\0' ? static_cast<int>(n) : 0x0b13;
}

inline StickAxes rightStickAxes(int devicePid) {
    if (devicePid == 0x02fd) return {ABS_RX, ABS_RY};
    return {ABS_Z, ABS_RZ};
}

// The wizard's dead zone starts at 0%: gammapad already gives the built-in sticks a 5% round dead zone
// around where they rest (PadAxes.h kRestDeadzone), and the wizard measures the stick after it. It
// used to start at 8%, which on top of that left about 13% of the stick's throw doing nothing.
constexpr int kCalibDeadzoneDefault = 0;

// A side of a stick's range as the wizard saves it: at least kCalibMinTravel from the centre (a quarter
// of full travel; a stick turned in full circles goes well past it), else the default. A stick barely
// moved, or moved one way only, would otherwise give full travel from a small movement.
constexpr int kCalibMinTravel = 8192;
constexpr int kCalibDefaultTravel = 25000;
inline void calibRange(int center, int* min, int* max) {
    if (center - *min < kCalibMinTravel) *min = center - kCalibDefaultTravel;
    if (*max - center < kCalibMinTravel) *max = center + kCalibDefaultTravel;
}

}  // namespace nanopadaxes
