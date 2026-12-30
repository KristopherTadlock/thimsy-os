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

// The XMB wave's decisions that need no GL (NanoMenuPS3Bg.cpp): which files it takes, when a failed
// load is tried again, when the frozen picture behind the menu can be shown as it is, and when the
// glitter over it moves.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace android {
namespace waverules {

// ---- the two files of nano_xmb/wave ----
constexpr uint32_t kGrid = 128;
constexpr size_t kVerts = (size_t)kGrid * kGrid;
constexpr size_t kGeoBytes = kVerts * 9 * sizeof(float);   // clip4, normal3, uv2; no header
constexpr size_t kSeqHeader = 24;                          // "WSQ2", frames, grid, stride, -, z/w ratio
constexpr uint32_t kSeqStride = 3;                         // X, Y, W as half floats
constexpr size_t kSeqFrameBytes = kVerts * kSeqStride * sizeof(uint16_t);
constexpr uint32_t kSeqMaxFrames = 256;                    // the shipped file has 85
constexpr size_t kMaxFileBytes = kSeqHeader + kSeqMaxFrames * kSeqFrameBytes;   // 24 MB

inline bool geoOk(const uint8_t*, size_t size) { return size >= kGeoBytes; }

inline bool seqOk(const uint8_t* raw, size_t size) {
    if (size < kSeqHeader || memcmp(raw, "WSQ2", 4) != 0) return false;
    uint32_t h[3];   // frames, grid, stride
    memcpy(h, raw + 4, sizeof(h));
    if (h[0] == 0 || h[0] > kSeqMaxFrames || h[1] != kGrid || h[2] != kSeqStride) return false;
    return size >= kSeqHeader + h[0] * kSeqFrameBytes;
}

// ---- a load that failed ----
// Tried again after 2 s, then after twice as long each time, a minute at most: a missing file or a
// shader the driver refuses must not cost every frame, and a moment without memory must not cost the
// wave until the next start.
class Retry {
public:
    bool due(int64_t nowMs) const { return mWaitMs == 0 || nowMs >= mNextMs; }
    void failed(int64_t nowMs) {
        mWaitMs = mWaitMs == 0 ? 2000 : (mWaitMs >= 30000 ? 60000 : mWaitMs * 2);
        mNextMs = nowMs + mWaitMs;
    }
    void reset() { mWaitMs = 0; }
    int64_t waitMs() const { return mWaitMs; }

private:
    int64_t mWaitMs = 0;   // 0: nothing failed
    int64_t mNextMs = 0;
};

// ---- the frozen picture (setScrimWaveFreeze) ----
// The day/night blend moves the gradient in steps of 1/50.
inline float lightStep(float blend) { return floorf(blend * 50.0f) / 50.0f; }

struct Scene {
    int epoch = 0;             // counts the changes of colour, size and wave settings
    int month = -1;            // the month's colour
    float light = -1.0f;       // lightStep of the day/night blend
};

// Nothing the picture shows has changed since it was built, and nothing is on its way: no colour fade,
// and the music player's wave is where it is going (it takes a second to leave after the player closes).
inline bool sceneCurrent(const Scene& built, const Scene& now, bool fading, float musicAt, float musicTo) {
    return built.epoch == now.epoch && built.month == now.month && fabsf(built.light - now.light) <= 1e-4f &&
           !fading && musicAt == musicTo;
}

// ---- the settings of an ES-DE home, always in the Minima look ----
// Whether the Quick Menu opened there shows the wave: Minima paints a background of its own over the
// whole screen, but for a wave the user chose and no Background Colour hides.
inline bool homeMenuShowsWave(bool waveChosen, bool solidBackground) {
    return waveChosen && !solidBackground;
}

// ---- which look has the wave at all ----
// The XMB always; the DSi look as its Background Effect; ES-DE and Minima only one that homeMenuShowsWave;
// and any look while the music player shows its XMB Waves. The others never load it (ps3bg::setStill).
inline bool lookHasWave(bool minima, bool esde, bool nds, int effect, bool chosenWaveShows, bool musicWaves) {
    if (musicWaves) return true;
    if (nds) return effect == 22;
    return !(minima || esde) || chosenWaveShows;
}

// The DSi look paints a background of its own: with no Background Effect nothing goes under it.
inline bool ndsCovers(bool nds, int effect, bool player, bool clock) {
    return nds && effect == 0 && !player && !clock;
}

// What the small picture of a look's own background was made from: a colour, or a wallpaper.
struct StillKey {
    float r = 0.0f, g = 0.0f, b = 0.0f;
    uint32_t wallpaper = 0;    // its texture, 0: the colour
    int w = 0, h = 0;          // the picture's size, 0: none made
};
inline bool operator==(const StillKey& a, const StillKey& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.wallpaper == b.wallpaper && a.w == b.w && a.h == b.h;
}

// That picture's side for one of the frame's. An eighth of a wallpaper is enough for the glass and
// the frosted pages, where it is soft; the PSP clock's disc magnifies it and takes it whole.
inline int stillSide(float frame, bool clockUp) {
    const int side = (int)(clockUp ? frame : frame / 8.0f);
    return side < 8 ? 8 : side;
}

// This frame is Minima's alone, so nothing under it is drawn (a chosen wave it draws itself). Not with a
// screen that has no Minima look: the players, the PSP clock, a modal in the XMB's, glass that shows the wave.
inline bool minimaCovers(bool minima, bool player, bool clock, bool xmbModal, bool glassScreen) {
    return minima && !player && !clock && !xmbModal && !glassScreen;
}

// This frame is the ES-DE theme's alone (its home, or its start menu), which paints a background of its own over
// the whole screen. Not with a player, a screen of the XMB's (its stack, a modal) or the keyboard over it.
inline bool esdeCovers(bool esde, bool player, bool xmbStack, bool startMenu, bool modal, bool keyboard) {
    return esde && !player && !xmbStack && (startMenu || (!modal && !keyboard));
}

// ---- one picture, two screens ----
// The part of the picture's width a screen shows, centred. The picture is built once a frame, for the
// first screen; a narrower screen (a smaller LAYOUT_FIT) shows the wave as wide as its own would be.
inline float shownWidth(float fitHere, float fitBuilt) {
    return (fitHere > 0.0f && fitHere < fitBuilt) ? fitHere / fitBuilt : 1.0f;
}

// ---- the glitter over the wave (NanoMenuPS3Particles.cpp) ----
// When its points move, and when they are projected and uploaded again, which is most of its cost: every
// other frame, once for all screens. Counted by frame, not by draw: with two screens a frame the first
// one projected every time.
class GlitterClock {
public:
    // Once per frame, before it is drawn. False when no screen drew the glitter since the last one:
    // behind another wallpaper, or switched off, it stands still.
    bool newFrame() {
        mFrame++;
        const bool drawn = mDrawn;
        mDrawn = false;
        return drawn;
    }
    // A screen draws it; extra: with the music player's second field. True: project first.
    bool draw(bool extra) {
        mDrawn = true;
        if (mBuilt && extra == mExtra && mFrame - mBuiltFrame < 2u) return false;
        mBuilt = true;
        mBuiltFrame = mFrame;
        mExtra = extra;
        return true;
    }

private:
    uint32_t mFrame = 0;
    uint32_t mBuiltFrame = 0;
    bool mBuilt = false;
    bool mDrawn = false;
    bool mExtra = false;
};

} // namespace waverules
} // namespace android
