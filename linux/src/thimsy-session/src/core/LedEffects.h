// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The RGB LEDs' colours (RGB-LED; FEATURE-GAPS S-30a; DECISIONS.md CU-RGB-LED): what each LED shows
// for the rgb.* settings, written fresh from their documented behaviour (I5: nothing from Nano or
// from Android's GammaRGB daemon). Pure: no clock, no files. modules/Leds.h reads the keys, owns the
// timer and writes the frames to the hardware.
//
// The settings are Android's keys, read as Nano's rows read them (an unset key reads the row's
// default, nano/NanoMenuPS3Menu.cpp's bindings):
//   persist.gammaos.rgb.enable              "0" turns the LEDs off (unset: on)
//   persist.gammargb.control                "off" turns them off (unset: on)
//   persist.gammaos.rgb.effect              "follow" (unset), "none" (Solid Colour) or "1" to "5"
//   persist.gammaos.rgb.effect_speed        0-255, the effects' speed (unset 10)
//   persist.gammaos.rgb.led_brightness      0-255, the master level (unset 255)
//   persist.gammaos.rgb.scale_with_brightness "1" (unset): the level follows the screen's
//   persist.gammaos.rgb.min_led_brightness  0-255, the floor while it follows the screen (unset 3)
//   persist.gammaos.nano.brightness         1-255, the screen's level Nano sets (unset 128)
//   persist.gammaos.rgb.split               "1": the left and right zones are apart
//   persist.gammaos.rgb.color_split         "1" (with split): Left Colour and Right Colour
//   persist.gammaos.primary.rgb_hex_custom  LED Colour (Solid Colour and the effects' colour);
//   persist.gammaos.primary.rgb_hex         its mirror, read when the first is unset or no colour
//   persist.gammaos.rgb.left_hex_custom, right_hex_custom
//   persist.gammaos.rgb.fade.enable, fade.fps   colour changes fade (unset: on, 60)
//   persist.gammaos.rgb.fps                 the Follow Screen sample rate (unset 6): one sample
//                                           period is the length of a Follow fade, as on Android
//   persist.gammaos.startselectled          "1": Start + Select flashes the LEDs
// Follow Screen shows the colour the sampler publishes (sys.thimsy.leds.follow, RGB-FOLLOW): already
// boosted and dimmed by the sampler, as Android's sampler publishes it (NanoMenuRgbFollow.cpp
// applies the brightness before it writes primary.rgb_hex), so it is shown as it comes. Its rule is
// not applyBrightness's: with scale_with_brightness on it applies the screen's level and leaves
// led_brightness out, with it off led_brightness alone (nano/GammaRgbProcess.h, on both builds).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {
namespace leds {

// ---- The keys ----------------------------------------------------------------------------------

constexpr const char* kKeyEnable = "persist.gammaos.rgb.enable";
constexpr const char* kKeyControl = "persist.gammargb.control";
constexpr const char* kKeyEffect = "persist.gammaos.rgb.effect";
constexpr const char* kKeySpeed = "persist.gammaos.rgb.effect_speed";
constexpr const char* kKeyLedBrightness = "persist.gammaos.rgb.led_brightness";
constexpr const char* kKeyMinLed = "persist.gammaos.rgb.min_led_brightness";
constexpr const char* kKeyScale = "persist.gammaos.rgb.scale_with_brightness";
constexpr const char* kKeySplit = "persist.gammaos.rgb.split";
constexpr const char* kKeyColorSplit = "persist.gammaos.rgb.color_split";
constexpr const char* kKeyPrimaryCustom = "persist.gammaos.primary.rgb_hex_custom";
constexpr const char* kKeyPrimary = "persist.gammaos.primary.rgb_hex";
constexpr const char* kKeyLeft = "persist.gammaos.rgb.left_hex_custom";
constexpr const char* kKeyRight = "persist.gammaos.rgb.right_hex_custom";
constexpr const char* kKeyFade = "persist.gammaos.rgb.fade.enable";
constexpr const char* kKeyFadeFps = "persist.gammaos.rgb.fade.fps";
constexpr const char* kKeyFollowFps = "persist.gammaos.rgb.fps";
constexpr const char* kKeyStartSelectLed = "persist.gammaos.startselectled";
constexpr const char* kKeyPanelBrightness = "persist.gammaos.nano.brightness";
// "persist.gammaos.rgb.effect<N>.supported", N 1-5: Nano's Effect chooser offers effect N only
// while it is "1" (ps3RgbEffectList). The Leds module writes them. "" for an N outside 1 to 5.
std::string effectSupportedKey(int n);

// The runtime keys (linux/docs/session.md, "LEDs").
// The Follow Screen colour: "RRGGBB" for every LED, or "RRGGBB,RRGGBB" for the left and the right
// zone ('#' allowed). Written by the sampler (RGB-FOLLOW), at the Sampling FPS; unset: none yet.
constexpr const char* kKeyFollow = "sys.thimsy.leds.follow";
// "1" while Start and Select are held together on a pad, "0" otherwise; written on each change by
// thimsy-padd (the key the Start+Select LED flashes on; TODO.md, RGB-LED).
constexpr const char* kKeyStartSelect = "sys.thimsy.padd.startselect";
// "sleeping" or "awake" (the session, Sleep): the LEDs are dark while the screen is off.
constexpr const char* kKeyPowerState = "sys.thimsy.power.state";

// ---- Colours -----------------------------------------------------------------------------------

struct Rgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const Rgb& o) const { return !(*this == o); }
    bool black() const { return r == 0 && g == 0 && b == 0; }
    uint8_t max() const { return r > g ? (r > b ? r : b) : (g > b ? g : b); }
};

// "#RRGGBB" or "RRGGBB", either case. False (and *out untouched) otherwise.
bool parseHex(std::string_view text, Rgb* out);
// "#RRGGBB", upper case.
std::string toHex(const Rgb& c);
// hue in degrees (any value; wrapped), saturation and value 0-1.
Rgb hsv(double hueDeg, double sat, double val);
// c scaled by f (0-1), rounded.
Rgb scaled(const Rgb& c, double f);

// The default LED Colour while neither primary key is set: white.
constexpr Rgb kDefaultColour{255, 255, 255};

// ---- The settings ------------------------------------------------------------------------------

enum class Mode { Off, Follow, Solid, Effect };

struct Settings {
    bool enabled = true;           // rgb.enable is not "0" or "false"
    bool controlOff = false;       // gammargb.control is "off"
    Mode mode = Mode::Follow;      // rgb.effect
    int effect = 0;                // 1-5 with Mode::Effect
    int speed = 10;                // 0-255
    int ledBrightness = 255;       // 0-255
    int minLed = 3;                // 0-255
    bool scaleWithBrightness = true;
    int panelBrightness = 128;     // 1-255 (0 reads as 1: a lit screen)
    bool split = false;
    bool colorSplit = false;
    Rgb primary = kDefaultColour;
    bool haveLeft = false;
    Rgb left;
    bool haveRight = false;
    Rgb right;
    bool fade = true;
    int fadeFps = 60;              // 10-240
    int followFps = 6;             // 1-60
    bool startSelectLed = false;
};

using Getter = std::function<std::string(const std::string& key)>;
// The settings from the keys above; get returns "" for an unset key. Out-of-range numbers are
// clamped, unreadable ones read as the default.
Settings readSettings(const Getter& get);

// Whether the LEDs show anything: enabled, the control not off, and an effect other than Off.
bool lit(const Settings& s);
// Whether the frame changes by itself over time (an effect runs): only then is a timer needed.
bool animated(const Settings& s);

// ---- The LEDs ----------------------------------------------------------------------------------

// The device's LEDs: zones in device.json's order, each with its LED count. A zone is named
// "left", "right" or "all". The frame has one colour per LED, the zones one after the other.
struct Layout {
    std::vector<std::string> zoneNames;
    std::vector<int> zoneCounts;
    int total() const;
    // The zone an LED belongs to (its index in the frame); -1 when out of range.
    int zoneOf(int led) const;
    // The index of the zone with this name, or -1.
    int zone(const std::string& name) const;
    // A left and a right zone both exist.
    bool hasSides() const { return zone("left") >= 0 && zone("right") >= 0; }
};

using Frame = std::vector<Rgb>;

Frame blank(const Layout& layout);

// The effects 1-5 the device can show, as a bit per effect (bit 1 for effect 1). Chase (4) and the
// rainbow wave (3) need two LEDs or more; the others run on any LED.
unsigned effectsSupported(const Layout& layout);
constexpr int kEffectCount = 5;

// The colour a zone shows in Solid Colour and as the effects' colour, before the brightness:
// Left Colour and Right Colour for the left and right zones with split and color_split on (each
// falling back to LED Colour when unset), else LED Colour.
Rgb zoneColour(const Settings& s, const Layout& layout, int zone);

// The master level and the screen's level applied to a colour (Solid Colour and the effects): scaled
// by led_brightness/255 and, with scale_with_brightness, by the screen's level/255, but never under
// min_led_brightness (on the brightest channel, the hue kept) while it follows the screen and the
// colour is lit. Follow Screen's colours are not passed through it (the sampler applied it).
Rgb applyBrightness(const Rgb& c, const Settings& s);

// ---- Follow Screen -----------------------------------------------------------------------------

struct FollowColours {
    bool have = false;
    bool sides = false;   // two colours: left, right
    Rgb all;              // one colour, or the mean of the two
    Rgb left;
    Rgb right;
};
// sys.thimsy.leds.follow's value; have is false for "" or a malformed value.
FollowColours parseFollow(std::string_view value);

// The frame Solid Colour or Follow Screen shows (black when not lit, or Follow Screen with no
// colour yet; an effect's frame at time 0 for an effect).
Frame steadyFrame(const Settings& s, const Layout& layout, const FollowColours& follow);

// ---- The effects -------------------------------------------------------------------------------

// One cycle of an effect at a speed: 8 s at speed 0, about 4.9 s at the default 10, about 0.5 s
// at 255 (kSlowestPeriodMs * kSpeedKnee / (kSpeedKnee + speed)).
constexpr Ms kSlowestPeriodMs = 8000;
constexpr int kSpeedKnee = 16;
Ms effectPeriodMs(int speed);

// The frame of effect s.effect at t ms after it started, brightness applied:
//   1 Breathe       the colour rises and falls once per cycle (a raised cosine);
//   2 Rainbow       every LED walks the hue circle once per cycle; with split on and two sides,
//                   the right side half a circle on;
//   3 Rainbow Wave  the hue circle spread over the LEDs, turning once per cycle;
//   4 Chase         one LED at a time in the colour, stepping through every LED once per cycle;
//   5 Blink         the colour on and off, four times per cycle.
Frame effectFrame(const Settings& s, const Layout& layout, Ms t);

// The tick of the timer while an effect runs or a fade or a flash plays (25 Hz): the H700's budget,
// and no tick at all otherwise.
constexpr Ms kTickMs = 40;
// A fade's step: 1000 / fade.fps, never shorter than kTickMs.
Ms fadeStepMs(const Settings& s);
// How long a change of the steady colour fades: one sample period in Follow Screen (as Android's
// sampler ramps), kSolidFadeMs otherwise. 0 with fade off.
constexpr Ms kSolidFadeMs = 300;
Ms fadeLengthMs(const Settings& s);

// A fade from one frame to another.
class Fade {
 public:
    void start(const Frame& from, const Frame& to, Ms now, Ms length);
    void stop() { active_ = false; }
    bool active(Ms now) const { return active_ && now < start_ + length_; }
    // A fade was started and not stopped; it may be over. at() then says where the LEDs should be.
    bool started() const { return active_; }
    // The frame at now (the target once it is over).
    Frame at(Ms now) const;
    const Frame& target() const { return to_; }

 private:
    bool active_ = false;
    Frame from_;
    Frame to_;
    Ms start_ = 0;
    Ms length_ = 0;
};

// ---- Start + Select ------------------------------------------------------------------------------

// The flash: every LED white at full level for 120 ms, dark for 100 ms, white for 120 ms, then back
// to what it showed (kFlashTotalMs in all). It flashes whatever the RGB settings are (even with the
// LEDs off): it is its own switch, as Toolbox > Start+Select LED is on Android.
constexpr Ms kFlashOnMs = 120;
constexpr Ms kFlashGapMs = 100;
constexpr Ms kFlashTotalMs = kFlashOnMs * 2 + kFlashGapMs;
// Whether the flash is lit t ms after it began (false at or after kFlashTotalMs).
bool flashOn(Ms t);
Frame flashFrame(const Layout& layout);

}  // namespace leds
}  // namespace session
}  // namespace thimsy
