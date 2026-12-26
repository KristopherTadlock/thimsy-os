/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The screen's colour as Android composes it (DISPLAY-2; FEATURE-GAPS D-3, S-2/nightlight,
// S-1/kms-colour, S-25h): Night Light, LiveDisplay's Colour Calibration, Saturation and Reading
// Mode, and DC Dimming Emulation's dim, as one colour matrix. Pure: no I/O, no Android or DRM
// header, so the Linux display (nano/platform/linux/display/Display.cpp) and the host unit test
// (test/unit/NanoDisplayColour_test.cpp) build it alike.
//
// Android's sources of each part (the numbers are the framework's, so the two builds tint alike):
// - Night Light: ColorDisplayService's NightDisplayTintController. A temperature T (kelvin) gives
//   each channel the gain a*T^2 + b*T + c, with the framework's
//   config_nightDisplayColorTemperatureCoefficients (core/res/res/values/config.xml), and the
//   slider's window is config_nightDisplayColorTemperatureMin/Max (2596 to 4082 K), 2850 K the
//   default. *(The Cube's framework-res is AOSP's here; TODO.md DISPLAY-2 lists the check.)*
// - Saturation: GlobalSaturationTintController (cmd color_display set-saturation): with s the
//   level / 100, every output channel is s * its input plus (1 - s) * (0.231 R + 0.715 G + 0.072 B).
// - Reading Mode: LiveDisplay's reading enhancement, without a hardware HAL the framework's
//   MATRIX_GRAYSCALE (Rec. 709 luma: 0.2126 R + 0.7152 G + 0.0722 B on every channel).
// - Colour Calibration: LiveDisplay's "R G B" adjustment, a gain per channel (Nano's rows keep
//   each as a percentage, 100 untouched).
// - DC Dimming Emulation: below the panel's PWM floor the backlight stays at the floor and the
//   rest of the dimming is done in the picture (dcDim below).
//
// The order is DisplayTransformManager's: its levels multiply in ascending order, so the matrix of
// the highest level meets the pixel first. Here: Reading Mode, then Saturation, then the per-channel
// gains (Colour Calibration, Night Light, the DC dim). The gains are diagonal, so their own order
// does not matter. A KMS CRTC applies its CTM before its GAMMA_LUT, the same order: the
// cross-channel part can go in the CTM and the gains in the gamma LUT (plan below).
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace android {
namespace nanocolour {

// --- The settings ---------------------------------------------------------------------------------

constexpr int kNightMinK = 2596;      // config_nightDisplayColorTemperatureMin
constexpr int kNightMaxK = 4082;      // config_nightDisplayColorTemperatureMax
constexpr int kNightDefaultK = 2850;  // config_nightDisplayColorTemperatureDefault (the row's default)

// config_nightDisplayColorTemperatureCoefficients: a, b and c for red, then green, then blue.
constexpr double kNightCoefficients[9] = {
    0.0, 0.0, 1.0,                                       // red: untouched
    -0.00000000962353339, 0.000153045476, 0.390782778,   // green
    -0.0000000189359041, 0.000302412211, -0.198650895,   // blue
};

// GlobalSaturationTintController's luminance weights, and MATRIX_GRAYSCALE's.
constexpr double kSaturationLuma[3] = {0.231, 0.715, 0.072};
constexpr double kGreyscaleLuma[3] = {0.2126, 0.7152, 0.0722};

// What the rows hold, read and clamped (Settings), plus the DC dim the platform works out.
struct Settings {
    bool nightLight = false;          // secure night_display_activated
    int nightK = kNightDefaultK;      // secure night_display_color_temperature
    int calR = 100, calG = 100, calB = 100;  // persist.gammaos.nano.display.cal_r/g/b, percent
    int saturation = 100;             // persist.gammaos.nano.display.saturation, 0 to 100
    bool reading = false;             // persist.gammaos.nano.display.reading
    double dim = 1.0;                 // DC Dimming Emulation's factor on the picture (dcDim), 0 to 1
};

// A whole number from a row's text, or `def` when it is not one (empty, letters, trailing text).
inline int parseInt(const std::string& text, int def) {
    size_t i = 0, n = text.size();
    while (i < n && (text[i] == ' ' || text[i] == '\t')) i++;
    while (n > i && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
    if (i == n) return def;
    bool neg = false;
    if (text[i] == '-' || text[i] == '+') {
        neg = text[i] == '-';
        i++;
    }
    if (i == n) return def;
    long long v = 0;
    for (; i < n; i++) {
        if (text[i] < '0' || text[i] > '9') return def;
        v = v * 10 + (text[i] - '0');
        if (v > 1000000000LL) return def;
    }
    return (int)(neg ? -v : v);
}

// A switch row's text: "1" or "true" is on, anything else off.
inline bool parseOn(const std::string& text) {
    std::string t;
    for (char c : text)
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') t += c;
    return t == "1" || t == "true";
}

inline int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// The settings from the rows' stored text ("" when a key is unset: the row's default), clamped to
// what the rows offer: the temperature to the Night Light window, the calibration and saturation to
// 0-100 (the calibration rows start at 20; a lower stored value is taken as it is).
inline Settings settingsFrom(const std::string& night, const std::string& nightK, const std::string& calR,
                             const std::string& calG, const std::string& calB, const std::string& saturation,
                             const std::string& reading) {
    Settings s;
    s.nightLight = parseOn(night);
    s.nightK = clampInt(parseInt(nightK, kNightDefaultK), kNightMinK, kNightMaxK);
    s.calR = clampInt(parseInt(calR, 100), 0, 100);
    s.calG = clampInt(parseInt(calG, 100), 0, 100);
    s.calB = clampInt(parseInt(calB, 100), 0, 100);
    s.saturation = clampInt(parseInt(saturation, 100), 0, 100);
    s.reading = parseOn(reading);
    return s;
}

// --- Matrices ----------------------------------------------------------------------------------

// Row-major: out[r] = sum over c of m[r][c] * in[c], as KMS's CTM reads its matrix.
struct Matrix3 {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};

struct Gains {
    double r = 1.0, g = 1.0, b = 1.0;
};

inline Matrix3 identity() { return Matrix3(); }

inline Matrix3 diagonal(const Gains& g) {
    Matrix3 m;
    m.m[0][0] = g.r;
    m.m[1][1] = g.g;
    m.m[2][2] = g.b;
    return m;
}

// a * b: b meets the pixel first.
inline Matrix3 multiply(const Matrix3& a, const Matrix3& b) {
    Matrix3 out;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            double v = 0;
            for (int k = 0; k < 3; k++) v += a.m[r][k] * b.m[k][c];
            out.m[r][c] = v;
        }
    return out;
}

inline bool isIdentity(const Matrix3& m, double eps = 1e-9) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            if (fabs(m.m[r][c] - (r == c ? 1.0 : 0.0)) > eps) return false;
    return true;
}

inline bool isIdentity(const Gains& g, double eps = 1e-9) {
    return fabs(g.r - 1.0) <= eps && fabs(g.g - 1.0) <= eps && fabs(g.b - 1.0) <= eps;
}

inline double clamp01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// Night Light's gains at `kelvin` (clamped to the window), each clamped to 0-1.
inline Gains nightGains(int kelvin) {
    const double t = (double)clampInt(kelvin, kNightMinK, kNightMaxK);
    const double t2 = t * t;
    const double* k = kNightCoefficients;
    Gains g;
    g.r = clamp01(k[0] * t2 + k[1] * t + k[2]);
    g.g = clamp01(k[3] * t2 + k[4] * t + k[5]);
    g.b = clamp01(k[6] * t2 + k[7] * t + k[8]);
    return g;
}

// GlobalSaturationTintController's matrix at `level` (0 to 100; 100 is the identity).
inline Matrix3 saturationMatrix(int level) {
    level = clampInt(level, 0, 100);
    Matrix3 m;
    if (level == 100) return m;
    const double s = level * 0.01;
    const double d = 1.0 - s;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) m.m[r][c] = kSaturationLuma[c] * d + (r == c ? s : 0.0);
    return m;
}

// Reading Mode's greyscale: every channel the Rec. 709 luma.
inline Matrix3 readingMatrix() {
    Matrix3 m;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) m.m[r][c] = kGreyscaleLuma[c];
    return m;
}

// The per-channel part: Colour Calibration, Night Light and the DC dim.
inline Gains channelGains(const Settings& s) {
    Gains g;
    g.r = s.calR * 0.01;
    g.g = s.calG * 0.01;
    g.b = s.calB * 0.01;
    if (s.nightLight) {
        const Gains n = nightGains(s.nightK);
        g.r *= n.r;
        g.g *= n.g;
        g.b *= n.b;
    }
    const double dim = clamp01(s.dim);
    g.r *= dim;
    g.g *= dim;
    g.b *= dim;
    return g;
}

// The cross-channel part: Saturation, with Reading Mode first.
inline Matrix3 crossMatrix(const Settings& s) {
    Matrix3 m = saturationMatrix(s.saturation);
    if (s.reading) m = multiply(m, readingMatrix());
    return m;
}

// The whole transform: the gains after the cross-channel part.
inline Matrix3 fullMatrix(const Settings& s) { return multiply(diagonal(channelGains(s)), crossMatrix(s)); }

// --- DC Dimming Emulation (S-25h) ----------------------------------------------------------------

// The gamma the picture's values are encoded with: the dim scales encoded values, so a light
// output of level / floor needs (level / floor)^(1 / kPictureGamma).
constexpr double kPictureGamma = 2.2;

struct DcDim {
    double backlight = 0;  // the backlight's level, a fraction of its maximum
    double factor = 1.0;   // the picture's dim (Settings::dim)
};

// `level`: the backlight level asked for, a fraction of its maximum (0 is off). `floor`: the
// lowest level at which the panel's PWM does not flicker (0 to 1). At or above the floor, or off,
// the backlight is the level and the picture untouched. Below it the backlight stays at the floor
// and the picture is dimmed so the light it gives is what the level would give.
inline DcDim dcDim(double level, double floor) {
    DcDim d;
    d.backlight = level;
    if (level <= 0 || floor <= 0 || level >= floor) return d;
    if (floor > 1) floor = 1;
    d.backlight = floor;
    d.factor = pow(level / floor, 1.0 / kPictureGamma);
    return d;
}

// --- KMS -----------------------------------------------------------------------------------------

// A value in DRM's S31.32 sign-magnitude form (drm_color_ctm: bit 63 the sign, then 31 integer and
// 32 fraction bits; not two's complement).
inline uint64_t toS3132(double v) {
    const bool neg = v < 0;
    double a = neg ? -v : v;
    const double maxMagnitude = 2147483647.0;  // 31 integer bits
    if (a > maxMagnitude) a = maxMagnitude;
    uint64_t mag = (uint64_t)llround(a * 4294967296.0);
    if (mag > 0x7fffffffffffffffULL) mag = 0x7fffffffffffffffULL;
    return neg && mag != 0 ? (mag | 0x8000000000000000ULL) : mag;
}

inline double fromS3132(uint64_t v) {
    const double mag = (double)(v & 0x7fffffffffffffffULL) / 4294967296.0;
    return (v & 0x8000000000000000ULL) ? -mag : mag;
}

// drm_color_ctm's nine values, row-major.
inline void toCtm(const Matrix3& m, uint64_t out[9]) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) out[r * 3 + c] = toS3132(m.m[r][c]);
}

// One entry of a GAMMA_LUT, laid out as drm_color_lut (16 bits per channel, then a reserved word).
struct LutEntry {
    uint16_t red = 0, green = 0, blue = 0, reserved = 0;
};

// A GAMMA_LUT of `size` entries that multiplies each channel by its gain: entry i of a channel is
// round(i / (size - 1) * gain * 0xffff). A size under 2 gives an empty table.
inline std::vector<LutEntry> gainLut(size_t size, const Gains& g) {
    std::vector<LutEntry> lut;
    if (size < 2) return lut;
    lut.resize(size);
    const double last = (double)(size - 1);
    auto at = [](double x) {
        const double v = clamp01(x) * 65535.0;
        return (uint16_t)lround(v);
    };
    for (size_t i = 0; i < size; i++) {
        const double x = (double)i / last;
        lut[i].red = at(x * g.r);
        lut[i].green = at(x * g.g);
        lut[i].blue = at(x * g.b);
    }
    return lut;
}

// What a CRTC offers: a CTM property, and a GAMMA_LUT of how many entries (0 when it has none).
struct CrtcColour {
    bool hasCtm = false;
    uint32_t lutSize = 0;
};

// What to set on one CRTC. A part that is the identity is cleared (the property's blob 0), so a
// game's or an earlier client's matrix never stays behind.
struct Plan {
    bool touchCtm = false;      // the CRTC has a CTM: set it (ctm) or clear it (ctmIdentity)
    Matrix3 ctm;
    bool ctmIdentity = true;
    bool touchLut = false;      // the CRTC has a GAMMA_LUT: set it (lutGains) or clear it
    Gains lutGains;
    bool lutIdentity = true;
    bool crossDropped = false;  // a cross-channel part (Saturation, Reading Mode) this CRTC cannot show
};

// The CRTC's share of `s`. With a CTM and a gamma LUT: the cross-channel part in the CTM and the
// gains in the LUT, in the order the CRTC applies them; this keeps the CTM a plain mix of the
// channels and gives the gains, the DC dim's deep dims included, the LUT's full 16 bits. With a CTM
// alone: everything in the CTM. With a LUT alone: the gains (crossDropped tells what is lost; the
// Linux display offers Saturation and Reading Mode only where the CRTC has a CTM, CU-DISPLAY-2-2).
// With neither: nothing to set.
inline Plan planFor(const Settings& s, const CrtcColour& crtc) {
    Plan p;
    const Gains gains = channelGains(s);
    const Matrix3 cross = crossMatrix(s);
    const bool lut = crtc.lutSize >= 2;
    if (crtc.hasCtm) {
        p.touchCtm = true;
        p.ctm = lut ? cross : multiply(diagonal(gains), cross);
        p.ctmIdentity = isIdentity(p.ctm);
    } else {
        p.crossDropped = !isIdentity(cross);
    }
    if (lut) {
        p.touchLut = true;
        p.lutGains = gains;
        p.lutIdentity = isIdentity(gains);
    }
    return p;
}

}  // namespace nanocolour
}  // namespace android
