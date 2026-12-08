// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The RGB LEDs' colours (LedEffects.h).
#include "core/LedEffects.h"

#include <errno.h>
#include <stdlib.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>

namespace thimsy {
namespace session {
namespace leds {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) --e;
    return std::string(s.substr(b, e - b));
}

// A whole decimal number in [lo, hi] (clamped); def when unset or not a number. Android's rows store
// sliders with a scale of 0 as whole numbers; a decimal point is read up to it ("255.0" is 255).
int intOf(const std::string& text, int def, int lo, int hi) {
    const std::string t = trim(text);
    if (t.empty()) return def;
    errno = 0;
    char* end = nullptr;
    const double v = strtod(t.c_str(), &end);
    if (errno != 0 || end == t.c_str() || *end != '\0' || !std::isfinite(v)) return def;
    if (v <= lo) return lo;
    if (v >= hi) return hi;
    return static_cast<int>(std::lround(v));
}

// "1" or "true" (any case) is true, "0" or "false" false; anything else, unset included, is def.
bool boolOf(const std::string& text, bool def) {
    std::string t = trim(text);
    for (char& c : t) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (t == "1" || t == "true") return true;
    if (t == "0" || t == "false") return false;
    return def;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

uint8_t clampByte(double v) {
    if (!(v > 0.0)) return 0;
    if (v >= 255.0) return 255;
    return static_cast<uint8_t>(std::lround(v));
}

// t's place in a cycle of period ms, 0 to just under 1 (t may be negative).
double phaseOf(Ms t, Ms period) {
    if (period <= 0) return 0.0;
    Ms r = t % period;
    if (r < 0) r += period;
    return static_cast<double>(r) / static_cast<double>(period);
}

bool isRightSide(const Settings& s, const Layout& layout, int zone) {
    return s.split && layout.hasSides() && zone >= 0 && zone < static_cast<int>(layout.zoneNames.size()) &&
           layout.zoneNames[static_cast<size_t>(zone)] == "right";
}

}  // namespace

std::string effectSupportedKey(int n) {
    // Written out, not joined at run time, so the settings inventory (tools/nano-tree prefs scan)
    // sees each key; "" outside 1 to 5.
    static constexpr const char* kKeys[] = {
        "persist.gammaos.rgb.effect1.supported", "persist.gammaos.rgb.effect2.supported",
        "persist.gammaos.rgb.effect3.supported", "persist.gammaos.rgb.effect4.supported",
        "persist.gammaos.rgb.effect5.supported",
    };
    if (n < 1 || n > 5) return {};
    return kKeys[n - 1];
}

// ---- Colours -----------------------------------------------------------------------------------

bool parseHex(std::string_view text, Rgb* out) {
    std::string t = trim(text);
    if (!t.empty() && t[0] == '#') t.erase(0, 1);
    if (t.size() != 6) return false;
    int v[6];
    for (size_t i = 0; i < 6; ++i) {
        v[i] = hexDigit(t[i]);
        if (v[i] < 0) return false;
    }
    out->r = static_cast<uint8_t>(v[0] * 16 + v[1]);
    out->g = static_cast<uint8_t>(v[2] * 16 + v[3]);
    out->b = static_cast<uint8_t>(v[4] * 16 + v[5]);
    return true;
}

std::string toHex(const Rgb& c) {
    static const char kDigits[] = "0123456789ABCDEF";
    std::string s = "#";
    for (uint8_t v : {c.r, c.g, c.b}) {
        s += kDigits[v >> 4];
        s += kDigits[v & 0x0F];
    }
    return s;
}

Rgb hsv(double hueDeg, double sat, double val) {
    double h = std::fmod(hueDeg, 360.0);
    if (h < 0) h += 360.0;
    sat = std::min(1.0, std::max(0.0, sat));
    val = std::min(1.0, std::max(0.0, val));
    const double c = val * sat;
    const double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = val - c;
    double r = 0, g = 0, b = 0;
    if (h < 60) {
        r = c, g = x;
    } else if (h < 120) {
        r = x, g = c;
    } else if (h < 180) {
        g = c, b = x;
    } else if (h < 240) {
        g = x, b = c;
    } else if (h < 300) {
        r = x, b = c;
    } else {
        r = c, b = x;
    }
    Rgb out;
    out.r = clampByte((r + m) * 255.0);
    out.g = clampByte((g + m) * 255.0);
    out.b = clampByte((b + m) * 255.0);
    return out;
}

Rgb scaled(const Rgb& c, double f) {
    if (!(f > 0.0)) return Rgb();
    Rgb out;
    out.r = clampByte(c.r * f);
    out.g = clampByte(c.g * f);
    out.b = clampByte(c.b * f);
    return out;
}

// ---- The settings ------------------------------------------------------------------------------

Settings readSettings(const Getter& get) {
    Settings s;
    s.enabled = boolOf(get(kKeyEnable), true);
    s.controlOff = trim(get(kKeyControl)) == "off";
    const std::string effect = trim(get(kKeyEffect));
    if (effect.empty() || effect == "follow") {
        s.mode = Mode::Follow;
    } else if (effect == "none") {
        s.mode = Mode::Solid;
    } else if (effect == "off") {
        s.mode = Mode::Off;
    } else if (effect.size() == 1 && effect[0] >= '1' && effect[0] <= '0' + kEffectCount) {
        s.mode = Mode::Effect;
        s.effect = effect[0] - '0';
    } else {
        // What Nano's Effect row shows for a value it does not know (Follow Screen).
        s.mode = Mode::Follow;
    }
    s.speed = intOf(get(kKeySpeed), 10, 0, 255);
    s.ledBrightness = intOf(get(kKeyLedBrightness), 255, 0, 255);
    s.minLed = intOf(get(kKeyMinLed), 3, 0, 255);
    s.scaleWithBrightness = boolOf(get(kKeyScale), true);
    s.panelBrightness = intOf(get(kKeyPanelBrightness), 128, 1, 255);
    s.split = boolOf(get(kKeySplit), false);
    s.colorSplit = boolOf(get(kKeyColorSplit), false);
    Rgb c;
    if (parseHex(get(kKeyPrimaryCustom), &c) || parseHex(get(kKeyPrimary), &c)) {
        s.primary = c;
    } else {
        s.primary = kDefaultColour;
    }
    s.haveLeft = parseHex(get(kKeyLeft), &s.left);
    s.haveRight = parseHex(get(kKeyRight), &s.right);
    s.fade = boolOf(get(kKeyFade), true);
    s.fadeFps = intOf(get(kKeyFadeFps), 60, 10, 240);
    s.followFps = intOf(get(kKeyFollowFps), 6, 1, 60);
    s.startSelectLed = boolOf(get(kKeyStartSelectLed), false);
    return s;
}

bool lit(const Settings& s) {
    return s.enabled && !s.controlOff && s.mode != Mode::Off;
}

bool animated(const Settings& s) {
    return lit(s) && s.mode == Mode::Effect && s.effect >= 1 && s.effect <= kEffectCount;
}

// ---- The LEDs ----------------------------------------------------------------------------------

int Layout::total() const {
    int n = 0;
    for (int c : zoneCounts) n += std::max(0, c);
    return n;
}

int Layout::zoneOf(int led) const {
    if (led < 0) return -1;
    int start = 0;
    for (size_t z = 0; z < zoneCounts.size(); ++z) {
        const int n = std::max(0, zoneCounts[z]);
        if (led < start + n) return static_cast<int>(z);
        start += n;
    }
    return -1;
}

int Layout::zone(const std::string& name) const {
    for (size_t z = 0; z < zoneNames.size(); ++z) {
        if (zoneNames[z] == name) return static_cast<int>(z);
    }
    return -1;
}

Frame blank(const Layout& layout) {
    return Frame(static_cast<size_t>(layout.total()));
}

unsigned effectsSupported(const Layout& layout) {
    const int n = layout.total();
    if (n <= 0) return 0;
    unsigned bits = (1u << 1) | (1u << 2) | (1u << 5);
    if (n >= 2) bits |= (1u << 3) | (1u << 4);
    return bits;
}

Rgb zoneColour(const Settings& s, const Layout& layout, int zone) {
    if (s.split && s.colorSplit && zone >= 0 && zone < static_cast<int>(layout.zoneNames.size())) {
        const std::string& name = layout.zoneNames[static_cast<size_t>(zone)];
        if (name == "left") return s.haveLeft ? s.left : s.primary;
        if (name == "right") return s.haveRight ? s.right : s.primary;
    }
    return s.primary;
}

Rgb applyBrightness(const Rgb& c, const Settings& s) {
    if (c.black() || s.ledBrightness <= 0) return Rgb();
    double gain = s.ledBrightness / 255.0;
    if (s.scaleWithBrightness) gain *= s.panelBrightness / 255.0;
    Rgb out = scaled(c, gain);
    if (s.scaleWithBrightness && s.minLed > 0) {
        // The floor never lifts a colour above what the master level alone gives it.
        const int ceiling = static_cast<int>(std::lround(c.max() * (s.ledBrightness / 255.0)));
        const int floorLevel = std::min(s.minLed, ceiling);
        if (out.max() < floorLevel) out = scaled(c, static_cast<double>(floorLevel) / c.max());
    }
    return out;
}

// ---- Follow Screen -----------------------------------------------------------------------------

FollowColours parseFollow(std::string_view value) {
    FollowColours f;
    const std::string t = trim(value);
    if (t.empty()) return f;
    const size_t comma = t.find(',');
    if (comma == std::string::npos) {
        if (!parseHex(t, &f.all)) return f;
        f.left = f.right = f.all;
        f.have = true;
        return f;
    }
    if (t.find(',', comma + 1) != std::string::npos) return f;
    if (!parseHex(std::string_view(t).substr(0, comma), &f.left) ||
        !parseHex(std::string_view(t).substr(comma + 1), &f.right)) {
        return f;
    }
    f.all.r = static_cast<uint8_t>((f.left.r + f.right.r + 1) / 2);
    f.all.g = static_cast<uint8_t>((f.left.g + f.right.g + 1) / 2);
    f.all.b = static_cast<uint8_t>((f.left.b + f.right.b + 1) / 2);
    f.sides = true;
    f.have = true;
    return f;
}

Frame steadyFrame(const Settings& s, const Layout& layout, const FollowColours& follow) {
    Frame f = blank(layout);
    if (!lit(s)) return f;
    switch (s.mode) {
        case Mode::Off:
            return f;
        case Mode::Effect:
            return effectFrame(s, layout, 0);
        case Mode::Solid:
            for (size_t i = 0; i < f.size(); ++i) {
                f[i] = applyBrightness(zoneColour(s, layout, layout.zoneOf(static_cast<int>(i))), s);
            }
            return f;
        case Mode::Follow: {
            if (!follow.have) return f;
            const bool sides = s.split && follow.sides && layout.hasSides();
            for (size_t i = 0; i < f.size(); ++i) {
                Rgb c = follow.all;
                if (sides) {
                    const int z = layout.zoneOf(static_cast<int>(i));
                    const std::string& name = layout.zoneNames[static_cast<size_t>(z)];
                    if (name == "left") c = follow.left;
                    if (name == "right") c = follow.right;
                }
                f[i] = c;
            }
            return f;
        }
    }
    return f;
}

// ---- The effects -------------------------------------------------------------------------------

Ms effectPeriodMs(int speed) {
    speed = std::min(255, std::max(0, speed));
    return kSlowestPeriodMs * kSpeedKnee / (kSpeedKnee + speed);
}

Frame effectFrame(const Settings& s, const Layout& layout, Ms t) {
    Frame f = blank(layout);
    if (!animated(s) || f.empty()) return f;
    const int n = static_cast<int>(f.size());
    const Ms period = effectPeriodMs(s.speed);
    const double phase = phaseOf(t, period);
    switch (s.effect) {
        case 1: {   // Breathe
            const double level = 0.5 - 0.5 * std::cos(2.0 * kPi * phase);
            for (int i = 0; i < n; ++i) {
                f[static_cast<size_t>(i)] = scaled(applyBrightness(zoneColour(s, layout, layout.zoneOf(i)), s), level);
            }
            break;
        }
        case 2: {   // Rainbow
            for (int i = 0; i < n; ++i) {
                const double hue = 360.0 * phase + (isRightSide(s, layout, layout.zoneOf(i)) ? 180.0 : 0.0);
                f[static_cast<size_t>(i)] = applyBrightness(hsv(hue, 1.0, 1.0), s);
            }
            break;
        }
        case 3: {   // Rainbow Wave
            for (int i = 0; i < n; ++i) {
                const double hue = 360.0 * (phase + static_cast<double>(i) / n);
                f[static_cast<size_t>(i)] = applyBrightness(hsv(hue, 1.0, 1.0), s);
            }
            break;
        }
        case 4: {   // Chase
            const int on = std::min(n - 1, static_cast<int>(phase * n));
            f[static_cast<size_t>(on)] = applyBrightness(zoneColour(s, layout, layout.zoneOf(on)), s);
            break;
        }
        case 5: {   // Blink
            const Ms quarter = std::max<Ms>(2, period / 4);
            const bool on = phaseOf(t, quarter) < 0.5;
            if (on) {
                for (int i = 0; i < n; ++i) {
                    f[static_cast<size_t>(i)] = applyBrightness(zoneColour(s, layout, layout.zoneOf(i)), s);
                }
            }
            break;
        }
        default:
            break;
    }
    return f;
}

Ms fadeStepMs(const Settings& s) {
    const int fps = std::max(1, s.fadeFps);
    return std::max<Ms>(kTickMs, 1000 / fps);
}

Ms fadeLengthMs(const Settings& s) {
    if (!s.fade) return 0;
    if (s.mode == Mode::Follow) return 1000 / std::max(1, s.followFps);
    return kSolidFadeMs;
}

void Fade::start(const Frame& from, const Frame& to, Ms now, Ms length) {
    to_ = to;
    if (length <= 0 || from.size() != to.size() || from == to) {
        active_ = false;
        return;
    }
    from_ = from;
    start_ = now;
    length_ = length;
    active_ = true;
}

Frame Fade::at(Ms now) const {
    if (!active(now) || length_ <= 0) return to_;
    double p = static_cast<double>(now - start_) / static_cast<double>(length_);
    p = std::min(1.0, std::max(0.0, p));
    Frame out(to_.size());
    for (size_t i = 0; i < out.size(); ++i) {
        const Rgb& a = from_[i];
        const Rgb& b = to_[i];
        out[i].r = clampByte(a.r + (b.r - a.r) * p);
        out[i].g = clampByte(a.g + (b.g - a.g) * p);
        out[i].b = clampByte(a.b + (b.b - a.b) * p);
    }
    return out;
}

// ---- Start + Select ------------------------------------------------------------------------------

bool flashOn(Ms t) {
    if (t < 0) return false;
    if (t < kFlashOnMs) return true;
    if (t < kFlashOnMs + kFlashGapMs) return false;
    return t < kFlashTotalMs;
}

Frame flashFrame(const Layout& layout) {
    Frame f = blank(layout);
    for (Rgb& c : f) c = Rgb{255, 255, 255};
    return f;
}

}  // namespace leds
}  // namespace session
}  // namespace thimsy
