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

// Follow Screen's sampler rules, shared by every build (W40-D12, RGB-FOLLOW; docs/linux/DECISIONS.md
// CU-W40-D12). Moved from NanoMenuRgbFollow.cpp unchanged: when it samples (the gate), which keys
// tune it and their defaults, how often (Sampling FPS), how a frame becomes a colour (GammaRgbProcess.h,
// the pipeline SurfaceFlinger's sampler shares), and the ramp between two samples. What differs by
// platform is in platform/seams/RgbFollow.h: where the colour goes, whether the sampler ramps it or
// its reader does, what the gate's keys mean when unset, and the screen's state and level.
//
// NanoMenuRgbFollow.cpp is the caller: it finds Nano's last presented frame and locks it for reading.
// Header-only; the Follower is not thread-safe (the render thread owns it).
#pragma once

#include <cutils/properties.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "GammaRgbProcess.h"   // shared selection pipeline (a copy of SurfaceFlinger's; CU-W40-D12-1)

namespace nanorgbfollow {

// ---- The keys ------------------------------------------------------------------------------------

inline int propInt(const char* k, int def) {
    char v[PROPERTY_VALUE_MAX];
    return (property_get(k, v, "") > 0 && v[0]) ? atoi(v) : def;
}
inline float propFloat(const char* k, float def) {
    char v[PROPERTY_VALUE_MAX];
    return (property_get(k, v, "") > 0 && v[0]) ? strtof(v, nullptr) : def;
}
inline bool propBool(const char* k, bool def) {
    char v[PROPERTY_VALUE_MAX];
    if (property_get(k, v, "") > 0 && v[0]) return (!strcmp(v, "1") || !strcmp(v, "true"));
    return def;
}
inline std::string propStr(const char* k, const char* def) {
    char v[PROPERTY_VALUE_MAX];
    property_get(k, v, "");
    return v[0] ? std::string(v) : std::string(def);
}

constexpr const char* kKeyEnable = "persist.gammaos.rgb.enable";
constexpr const char* kKeyControl = "persist.gammargb.control";
constexpr const char* kKeyEffect = "persist.gammaos.rgb.effect";
constexpr const char* kKeyFps = "persist.gammaos.rgb.fps";
constexpr const char* kKeyFade = "persist.gammaos.rgb.fade.enable";
constexpr const char* kKeyFadeFps = "persist.gammaos.rgb.fade.fps";
constexpr const char* kKeySampleSize = "persist.gammaos.rgb.sample_size_px";
// Pre-FX Sampling: the frame before the global shader (true) or as shown. SurfaceFlinger reads it on
// Android; on Linux the plane hook does (W40-D12b), as the game's frame or the shaded copy.
constexpr const char* kKeyPreFx = "persist.gammaos.rgb.sample.pre_fx";

// What the gate's keys mean when unset (platform/seams/RgbFollow.h's gateDefaults).
struct GateDefaults {
    bool enable = false;          // persist.gammaos.rgb.enable
    const char* effect = "";      // persist.gammaos.rgb.effect
    // The device has LEDs for the colour to go to. False keeps the gate closed whatever the keys
    // say, so no frame is sampled for LEDs that are not there (Linux: one image serves devices with
    // and without them, and its keys unset read as on).
    bool leds = true;
};

// The gate: the device has LEDs, Follow Screen is on, the LEDs are on and the screen is on. Anything
// else leaves the colour key alone, so a static colour or an effect owns the LEDs.
inline bool followOn(const GateDefaults& d, bool screenOn) {
    return d.leds && propBool(kKeyEnable, d.enable) && propStr(kKeyControl, "") != "off" &&
           propStr(kKeyEffect, d.effect) == "follow" && screenOn;
}

// Sampling FPS, the ramp's switch and its step rate. kFadeCapHz caps the ramp's publish rate: the
// reader polls the colour about 12 times a second, so faster is wasted work (a ramp always spans one
// sample period whatever the cap).
constexpr int kFadeCapHz = 20;
struct Rates {
    int fps = 6;           // 1-60
    bool fade = true;
    int fadeHz = kFadeCapHz;
};
inline Rates readRates() {
    Rates r;
    r.fps = std::max(1, std::min(60, propInt(kKeyFps, 6)));
    r.fade = propBool(kKeyFade, true);
    r.fadeHz = std::max(1, std::min(240, propInt(kKeyFadeFps, 60)));
    if (r.fadeHz > kFadeCapHz) r.fadeHz = kFadeCapHz;
    return r;
}

// Samples per side of a frame (8-256): the frame is walked with steps of width / n and height / n.
inline int sampleCount() {
    return std::max(8, std::min(256, propInt(kKeySampleSize, 64)));
}

// ---- Follow Screen over a game (W40-D12b) ----------------------------------------------------------

// What the sampler asks of whoever holds the game's frames (Linux: the plane hook, overlay.sock's
// `sample`): off, or n x n samples (sampleCount(): one a strided step of the full frame) at Sampling
// FPS, before the shader or as shown. Android's SurfaceFlinger reads the same keys itself.
struct GameRequest {
    bool on = false;
    int n = 0;
    int fps = 0;
    bool preFx = true;
    bool operator==(const GameRequest& o) const {
        return on == o.on && (!on || (n == o.n && fps == o.fps && preFx == o.preFx));
    }
    bool operator!=(const GameRequest& o) const { return !(*this == o); }
};
inline GameRequest readGameRequest(const GateDefaults& d, bool screenOn) {
    GameRequest r;
    if (!followOn(d, screenOn)) return r;
    r.on = true;
    r.n = sampleCount();
    r.fps = readRates().fps;
    r.preFx = propBool(kKeyPreFx, true);
    return r;
}

// The pipeline's tunables, read once per sample. screenLevel is the panel's level 0..1, or < 0 when
// unknown (platform/seams/RgbFollow.h's screenLevel).
inline gammargb::GammaRgbParams readParams(float screenLevel) {
    gammargb::GammaRgbParams P;
    P.grayTol             = propInt  ("persist.gammaos.rgb.gray_tolerance",         4);
    P.whiteAvg            = propInt  ("persist.gammaos.rgb.white_avg_threshold",  200);
    P.blackAvg            = propInt  ("persist.gammaos.rgb.black_avg_threshold",    3);
    P.boostThresh         = propInt  ("persist.gammaos.rgb.boost_threshold",        1);
    P.maxBoost            = propFloat("persist.gammaos.rgb.max_boost_factor",    1.0f);
    P.satPixelThreshold   = propInt  ("persist.gammaos.rgb.sat_pixel_threshold",   30);
    P.clusterOverWhite    = propBool ("persist.gammaos.rgb.cluster_over_white",  true);
    P.clusterMinShare     = propFloat("persist.gammaos.rgb.cluster_min_share",  0.03f);
    P.colorShareOverWhite = propFloat("persist.gammaos.rgb.color_share_over_white", 0.03f);
    P.bestSatGrayShareMax = propFloat("persist.gammaos.rgb.best_sat_gray_share_max", 0.05f);
    P.scaleWithBrightness = propBool ("persist.gammaos.rgb.scale_with_brightness", false);
    P.brightOverrideThresh= propInt  ("persist.gammaos.rgb.brightness_override_threshold", 3);
    P.backlightExp        = propFloat("persist.gammaos.rgb.brightness_curve_exp", 1.0f);
    P.minLedFloor         = propInt  ("persist.gammaos.rgb.min_led_brightness",     3);
    P.satBoost            = propFloat("persist.gammaos.rgb.saturation_boost",    1.4f);
    P.ledBrightness       = propInt  ("persist.gammaos.rgb.led_brightness",      255);
    // Brightness-follow scalar (only used when scale_with_brightness=1).
    P.brightnessScalar    = screenLevel;
    P.rawBrightness       = 255;
    return P;
}

// One frame to one LED colour: RGBA8888 pixels (byte 0 R) of w x h with rowBytes per row, walked to
// about sampleCount() samples a side, selected and then dimmed and boosted. False for an empty
// frame: the caller holds the last colour.
inline bool colourOf(const uint8_t* pixels, int w, int h, int rowBytes, float screenLevel,
                     int& R, int& G, int& B) {
    if (!pixels || w <= 0 || h <= 0 || rowBytes < w * 4) return false;
    const int n = sampleCount();
    const int stepX = std::max(1, w / n);
    const int stepY = std::max(1, h / n);
    const gammargb::GammaRgbParams P = readParams(screenLevel);
    if (!gammargb::selectFromPixels(pixels, w, h, rowBytes, stepX, stepY, P, R, G, B)) return false;
    gammargb::applyBrightness(R, G, B, P);
    return true;
}

// ---- The sampler's clock --------------------------------------------------------------------------

// Paces the samples at Sampling FPS and, where the sampler ramps (Android: SurfaceFlinger's sampler
// fades, so Nano's does too), eases the published colour from the last one to the new one over one
// sample period. Where the reader ramps (Linux: thimsy-session's Leds module), each new colour is
// published once, as sampled. A colour is published only when its text changes.
class Follower {
  public:
    // The gate closed: forget the colour, so the first sample after it publishes at once.
    void reset() {
        haveTarget_ = false;
        lastHex_.clear();
    }

    // One call per presented frame. sample(R, G, B) samples the frame (false: hold the colour);
    // publish(hex) writes "#RRGGBB". rampHere: the sampler ramps (platform/seams/RgbFollow.h).
    template <class Sample, class Publish>
    void tick(double nowMs, const Rates& rates, bool rampHere, Sample&& sample, Publish&& publish) {
        const bool fade = rates.fade && rampHere;
        // 1) The sample (the only dear step), at Sampling FPS: a new target colour.
        if (nowMs - lastSampleMs_ >= 1000.0 / (double)rates.fps) {
            lastSampleMs_ = nowMs;
            int R = 0, G = 0, B = 0;
            if (sample(R, G, B)) {
                if (!haveTarget_ || !fade) {
                    // The first sample after the gate opened, or no ramp here: straight to it.
                    fromR_ = tgtR_ = curR_ = R;
                    fromG_ = tgtG_ = curG_ = G;
                    fromB_ = tgtB_ = curB_ = B;
                    prog_ = 1.0;
                    haveTarget_ = true;
                    publishCur(publish);
                } else if (R != tgtR_ || G != tgtG_ || B != tgtB_) {
                    // A new target: the ramp starts again from where it is.
                    fromR_ = curR_; fromG_ = curG_; fromB_ = curB_;
                    tgtR_ = R; tgtG_ = G; tgtB_ = B;
                    prog_ = 0.0;
                }
            }
        }
        // 2) The ramp, at the capped rate: progress advances fps / fadeHz a step, so a ramp always
        // spans one sample period whatever the publish rate.
        if (haveTarget_ && fade && prog_ < 1.0 && (nowMs - lastFadeMs_ >= 1000.0 / (double)rates.fadeHz)) {
            lastFadeMs_ = nowMs;
            prog_ += (double)rates.fps / (double)rates.fadeHz;
            if (prog_ > 1.0) prog_ = 1.0;
            curR_ = lerp(fromR_, tgtR_, prog_);
            curG_ = lerp(fromG_, tgtG_, prog_);
            curB_ = lerp(fromB_, tgtB_, prog_);
            publishCur(publish);
        }
    }

  private:
    static int lerp(int a, int b, double p) { return a + (int)std::lround((double)(b - a) * p); }

    template <class Publish>
    void publishCur(Publish& publish) {
        const std::string hex = gammargb::toHex(curR_, curG_, curB_);
        if (hex != lastHex_) {
            lastHex_ = hex;
            publish(hex);
        }
    }

    double lastSampleMs_ = 0.0;
    double lastFadeMs_ = 0.0;
    std::string lastHex_;
    bool haveTarget_ = false;
    int fromR_ = 0, fromG_ = 0, fromB_ = 0;
    int tgtR_ = 0, tgtG_ = 0, tgtB_ = 0;
    int curR_ = 0, curG_ = 0, curB_ = 0;
    double prog_ = 1.0;
};

}  // namespace nanorgbfollow
