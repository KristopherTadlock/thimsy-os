/*
 * Copyright (C) 2026 GammaOS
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

// GammaOS Nano PS3 XMB background (see NanoMenuPS3Bg.h). 1:1 port of the source
// web app's steady drawBGWebGL pipeline: the month-base gradient with the theme
// colour, and the captured mesh. The boot and in-gradient-silk branches are not
// carried over.

#include "NanoMenuPS3Bg.h"
#include "NanoMenuPS3.h"
#include "NanoMenuPS3Particles.h"
#include "NanoThreadPriority.h"
#include "NanoWaveRules.h"
#include <android-base/properties.h>   // defer heavy home assets during the SetupWizard

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <atomic>
#include <chrono>
#include <utility>
#include <vector>

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <EGL/egl.h>

#define LOG_TAG "GammaOSNano"
#include <utils/Log.h>

namespace android {
namespace ps3bg {

static const int WAVE_N  = (int)waverules::kGrid;   // 128
static const int WAVE_NV = WAVE_N * WAVE_N;     // 16384

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static bool   sReady     = false;
static bool   sStill     = false;     // the look has no wave (setStill)
static waverules::Retry sLoadRetry;   // shaders and wave files
static waverules::Retry sFboRetry;    // the gradient and work textures

static int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// programs + locations
static GLuint sBgProg = 0, sWaveProg = 0, sBlitProg = 0, sCompProg = 0;
static GLuint sBlitAProg = 0;   // alpha-preserving blit (FS_BLITA) for the half-res clock overlay layer
// FS_BG (gradient, month-base path) locations
static GLint  sBgPos, sBgUV, sBgMonthBase, sBgMonthBaseBot, sBgNightBlend;
static GLint  sBgMusicVis = -1, sBgMusicTop = -1;   // music "XMB Waves" gradient flip
// wave locations (aSeqP0/A/B/P3/0 = the 4 Catmull-Rom keyframes + the crossfade
// keyframe-0; uSeqT/uSeqW = the GPU interpolation params)
static GLint  sWSeqP0, sWSeqA, sWSeqB, sWSeqP3, sWSeq0, sWSeqT, sWSeqW,
              sWNormal, sWUV, sWYFlip, sWScaleY, sWScaleX, sWOffset,
              sWFade, sWTint, sWAlpha, sWSilk, sWSpecW, sWSpecExp, sWYFade;
// blit locations
static GLint  sBlitPos, sBlitUV, sBlitTex;
static GLint  sBlitAPos, sBlitAUV, sBlitATex;   // alpha-preserving blit locations
// composite locations
static GLint  sCompPos, sCompUV, sCompTex, sCompRot, sCompExposure, sCompWhite;

// ---- per-month base colour (index.html MONTH_GRADIENT + monthBaseColor) ----
// h(deg) s v nv per calendar month (0=Jan). Jul has a distinct darker-blue
// bottom anchor. The shader (FS_BG month-base path) imposes the structure.
static const float kMonthH[12]  = {58.6f,88.9f,339.8f,118.1f,270.7f,166.5f,196.0f,288.0f,47.6f,33.2f,0.9f,0.0f};
static const float kMonthS[12]  = {0.630f,0.650f,0.562f,0.713f,0.475f,0.723f,0.620f,0.600f,0.705f,0.590f,0.668f,0.000f};
static const float kMonthV[12]  = {0.785f,0.593f,0.708f,0.277f,0.440f,0.632f,0.585f,0.672f,0.816f,0.314f,0.621f,0.808f};
static const float kMonthNV[12] = {0.176f,0.154f,0.167f,0.031f,0.188f,0.031f,0.122f,0.104f,0.176f,0.074f,0.009f,0.158f};
static const float kMonthValuePrecomp = 1.30f;
static void hsvToRgb(float h, float s, float v, float* out) {
    h = fmodf(fmodf(h, 360.0f) + 360.0f, 360.0f);
    float c = v * s;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r, g, b;
    if (h < 60)       { r = c; g = x; b = 0; }
    else if (h < 120) { r = x; g = c; b = 0; }
    else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; }
    else if (h < 300) { r = x; g = 0; b = c; }
    else              { r = c; g = 0; b = x; }
    out[0] = r + m; out[1] = g + m; out[2] = b + m;
}
// Theme Settings cross-fade state (mirrors the web dispTint / dispHSV / dispBlend
// + stepThemeFade, index.html line 586). A chosen Colour blends the per-month
// base toward the chosen tint by an animated strength (0 = Original per-month
// hue, 1 = full manual colour); the FS_BG vertical envelope re-imposes the
// dark-top / colour-bottom + day/night value structure on top. The day/night
// blend is likewise cross-faded. All glide toward their targets each frame with
// k = 1 - exp(-dt_ms / 220) (~0.4s) so colour + time-of-day changes ease in
// instead of snapping. Defaults leave the steady per-month / clock path intact.
static float sThemeTgtR = 0.0f, sThemeTgtG = 0.0f, sThemeTgtB = 0.0f;  // target tint
static float sThemeCurR = 0.0f, sThemeCurG = 0.0f, sThemeCurB = 0.0f;  // animated tint
static float sThemeStrTgt = 0.0f, sThemeStrCur = 0.0f;                 // manual-colour strength 0..1
static float sDayNightTgt = -1.0f;   // <0 = auto (follow the clock); 0..1 = forced
static float sDayNightCur = 0.0f;    // animated effective blend used downstream
static bool  sThemeFadeInit = false; // first frame snaps (no fade-from-zero)
static bool  sThemeFadingNow = false; // a colour/day-night cross-fade is in flight
// The frame gate (see newFrame): the app frame, the one the work texture was built in, and the one
// that last moved the cross-fade.
static uint32_t sFrameSerial = 0;
static uint32_t sBuiltSerial = ~0u;
static uint32_t sFadeSerial = 0;
// Background == Classic removes the glitter particle field (Theme Settings).
static bool  sParticlesEnabled = true;
// XMB Wave on/off (Theme Settings). When off, the cloth wave (and its glitter) are skipped so only the
// per-month gradient composites - the clean base a custom wallpaper sits over, or a calm plain background.
static bool  sWaveEnabled = true;
static void rgbToHsv(const float* c, float* h, float* s, float* v) {
    float r = c[0], g = c[1], b = c[2];
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
    float d = mx - mn;
    *v = mx;
    *s = (mx > 1e-6f) ? (d / mx) : 0.0f;
    if (d < 1e-6f) { *h = 0.0f; return; }
    float hh;
    if (mx == r)      hh = fmodf((g - b) / d, 6.0f);
    else if (mx == g) hh = (b - r) / d + 2.0f;
    else              hh = (r - g) / d + 4.0f;
    hh *= 60.0f; if (hh < 0.0f) hh += 360.0f;
    *h = hh;
}
// HSV hue-rotation of a per-month base colour toward the chosen tint (web
// applyHSVRotation, index.html 2967-2991): hue taken from the tint, saturation
// 65% toward the tint's, value 35% toward the tint's luma (clamped 0..1.5). So
// Black darkens, White lightens, Red turns red, while the per-month value
// structure mostly survives. luma coeffs 0.299/0.587/0.114.
static void applyThemeHSV(float* c, float tr, float tg, float tb) {
    float hG, sG, vG; rgbToHsv(c, &hG, &sG, &vG); (void)hG; (void)vG;
    float gradLuma = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    float tt[3] = {tr, tg, tb};
    float hT, sT, vT; rgbToHsv(tt, &hT, &sT, &vT); (void)vT;
    float tintLuma = 0.299f * tr + 0.587f * tg + 0.114f * tb;
    float newS = sG + (sT - sG) * 0.65f;
    float newV = gradLuma + (tintLuma - gradLuma) * 0.35f;
    if (newV < 0.0f) newV = 0.0f; else if (newV > 1.5f) newV = 1.5f;
    hsvToRgb(hT, newS, newV, c);
}
static void monthBaseColor(int month, float nightBlend, float* out) {
    int m = ((month % 12) + 12) % 12;
    // Keep more colour at night: the old night value (kMonthNV) drove the base
    // near-black, so the bottom of the screen had no colour. Raise the night
    // value partway back toward the day value (the shader's vertical gradient
    // does the top-darkening), so the bottom stays colourful.
    float nightV = kMonthNV[m] + 0.45f * (kMonthV[m] - kMonthNV[m]);
    float v = kMonthV[m] * (1.0f - nightBlend) + nightV * nightBlend;
    hsvToRgb(kMonthH[m], kMonthS[m], v * kMonthValuePrecomp, out);
    // Manual Colour: blend the per-month base toward its HSV-rotated-to-tint
    // version by the animated strength (0 = Original per-month, 1 = full colour),
    // exactly the web's mix(gradColor, applyHSVRotation(gradColor,tint), strength).
    if (sThemeStrCur > 0.001f) {
        float rot[3] = { out[0], out[1], out[2] };
        applyThemeHSV(rot, sThemeCurR, sThemeCurG, sThemeCurB);
        out[0] += (rot[0] - out[0]) * sThemeStrCur;
        out[1] += (rot[1] - out[1]) * sThemeStrCur;
        out[2] += (rot[2] - out[2]) * sThemeStrCur;
    }
}
static void monthBaseColorBot(int month, float nightBlend, float* out) {
    // (July's deep-blue bottom edge removed per request - it washed the bottom of
    // the screen strong blue. The bottom now uses the same per-month colour.)
    monthBaseColor(month, nightBlend, out);
}

// wave geometry
static GLuint sWaveAttrVBO = 0, sWaveIBO = 0;
static GLuint sWaveSeqVBO = 0;   // all 85 keyframes, interpolated in the vertex shader
// Keyframe indices + params computed each frame by animateWave; the wave draw
// points the seq attributes at these keyframe offsets and sets the uniforms.
static int sSeqIm1 = 0, sSeqI0 = 0, sSeqI1 = 0, sSeqI2 = 0;
static float sSeqT = 0.0f, sSeqW = 0.0f;
static int    sWaveIndexCount = 0;
static bool   sWaveGeoReady = false;

// wave sequence (steady loop)
static int    sSeqCount = 0;
static bool   sSeqReady = false;
static double sSeqElapsed = 0.0;             // seconds of wave playback accumulated

// Glitter-wave coupling LUT: a compact per-keyframe height profile of the silk surface so the
// particle field can ride the REAL wave undulation (waveDisplacementAt) instead of a coarse
// sinusoid. Built once from the flattened keyframes in loadWaveSeq (before the CPU copies are
// freed). sWaveLut[kf*cols + b] = mean raw NDC-Y (y/w) of the sheet in screen-X bin b for
// keyframe kf; sWaveLutMean[b] = that bin's temporal mean. Both are in the pre-transform NDC
// space (uScaleX/uScaleY/uYFlip/uOffset are applied by the wave AND particle shaders alike), so
// the displacement (current - mean) tracks the wave 1:1 once the shared transform is applied.
static const int     kWaveLutCols = 96;
static const float   kWaveLutXMin = -1.35f, kWaveLutXMax = 1.35f;
static std::vector<float> sWaveLut;          // sSeqCount * kWaveLutCols
static std::vector<float> sWaveLutMean;      // kWaveLutCols
static int    sWaveLutCols = 0;              // 0 until built

// scene/gradient FBOs
static GLuint sGradFbo = 0, sGradTex = 0;
static GLuint sWorkFbo = 0, sWorkTex = 0;
// Half-resolution render-scale target (Theme Settings > Half Resolution). Sized to half the primary
// pass viewport and reused every frame; reallocated only when the panel size changes. See beginHalfRes.
static GLuint sHalfFbo = 0, sHalfTex = 0;
static int    sHalfW = 0, sHalfH = 0;
// In-game overlay: FREEZE the offscreen wave (the glass-icon refraction source,
// never composited to the panel). It is rendered ONCE into the work-texture and
// reused every frame - the wave's animation is imperceptible in the small glass
// icons on the 90% scrim, so this is visually identical while removing the entire
// per-frame wave cost (CPU animate + vertex + gradient blit + fragment). Only the
// overlay process enables it (setScrimWaveFreeze); the home XMB and any composited
// (visible) wave always render live. sScrimEpoch bumps on every change to the
// wave's STATIC inputs (theme, day/night, resize, wave settings); render() re-renders
// the frozen wave whenever waverules::sceneCurrent says it no longer shows them.
static bool sScrimFreeze = false;
static int  sScrimEpoch = 1;       // bumped on any static-input change
static int  sScrimLastEpoch = 0;   // epoch of the last built work texture
static int    sFbW = 0, sFbH = 0;
// Wave Half Resolution (Theme Settings): when on, the work texture (the composited wave background AND
// the glass-icon refraction source) is built at half the frame size and upscaled for free by the
// composite's GL_LINEAR. sWorkW/sWorkH = the actual work-texture pixel size (== fw/fh, or half of it).
static bool   sWaveHalfEnabled = false;
static int    sWorkW = 0, sWorkH = 0;
static float  sWorkFit = 1.0f;     // LAYOUT_FIT the work texture was built with
static bool   sGradDirty = true;
static int    sGradMonth = -1;
static float  sGradBlendQ = -1.0f;
// Theme cross-fade values at the last gradient recache (so the cache refreshes
// every frame while a colour/day-night fade is in flight, then goes static).
static float  sGradLastStr = -1.0f;
static float  sGradLastR = -1.0f, sGradLastG = -1.0f, sGradLastB = -1.0f;
static float  sGradLastMv = -1.0f;   // music-vis blend at the last gradient recache

// Music "XMB Waves" visualizer morph (index.html drawBG mpVisRaw/mpVisBlend). The
// host calls setMusicVisTarget(1) while the player is open on the Waves visualizer
// and 0 otherwise; render() ramps sMvRaw toward the target over ~1s (so the leave
// transition still plays after the player closes) and smoothsteps it into sMvBlend,
// which drives the wave lift/tint/gain, the FS_BG gradient flip and the doubled
// particle pool (all 1:1 with the web).
static float  sMvTarget = 0.0f, sMvRaw = 0.0f, sMvBlend = 0.0f;
// Luminance of the current background base colour (0 dark .. ~1.2 light). The
// menu uses it to scale the text drop shadow: minimal on a dark wallpaper,
// pronounced on a light one. Updated on each gradient recache.
static float  sBgLumaEst = 0.5f;

// quad VBO (fullscreen, pos.xy + uv)
static GLuint sQuadVBO = 0;
static GLuint sCompQuadVBO = 0;   // the composite's quad (render)

// ---------------------------------------------------------------------------
// shaders
// ---------------------------------------------------------------------------
static const char* VS_FULL =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "varying vec2 vUV;\n"
    "void main(){ vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char* FS_BLIT =
    "precision mediump float;\n"
    "varying vec2 vUV;\n"
    "uniform sampler2D uTex;\n"
    "void main(){ gl_FragColor = vec4(texture2D(uTex, vUV).rgb, 1.0); }\n";

// Alpha-preserving blit: keeps the source RGBA so a half-res TRANSPARENT overlay layer (the clock)
// composites over the already-drawn scene. Used with GL_SRC_ALPHA/GL_ONE_MINUS_SRC_ALPHA blend.
static const char* FS_BLITA =
    "precision mediump float;\n"
    "varying vec2 vUV;\n"
    "uniform sampler2D uTex;\n"
    "void main(){ gl_FragColor = texture2D(uTex, vUV); }\n";

// Composite: exp2 tonemap of the (gradient + additive wave) scene. Mirrors
// FS_COMPOSITE (index.html 3880). uRotation maps logical NDC to the physical
// panel for DRM GL rotation.
static const char* VS_COMP =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "uniform mat2 uRotation;\n"
    "varying vec2 vUV;\n"
    "void main(){ vUV = aUV; gl_Position = vec4(uRotation * aPos, 0.0, 1.0); }\n";

static const char* FS_COMP =
    "precision mediump float;\n"
    "varying vec2 vUV;\n"
    "uniform sampler2D uScene;\n"
    "uniform float uExposure;\n"
    "uniform float uWhiteLevel;\n"
    "void main(){\n"
    "  vec3 scene = texture2D(uScene, vUV).rgb;\n"
    "  const float LOG2E = 1.442695;\n"
    "  vec3 toned = vec3(1.0) - exp2(-scene * (uExposure / max(uWhiteLevel, 1e-3)) * LOG2E);\n"
    "  gl_FragColor = vec4(clamp(toned, 0.0, 1.0), 1.0);\n"
    "}\n";

// Steady FS_BG: the firmware "month-base" path (index.html main() useMonthBase
// branch, 3013-3091 + the global tonemap 3260-3265). The per-month base colour
// (uMonthBase / uMonthBaseBot, computed CPU-side from MONTH_GRADIENT) carries
// the hue/sat/value; the shader imposes the vertical envelope (bright top +
// bottom, a darker band at the menu row), a chroma boost in that band, the
// horizontal + corner vignettes and the night ramp, then the *1.05 luma
// shoulder. This is what produces the bright, near-uniform per-month gradient.
static const char* FS_BG =
    "precision mediump float;\n"
    "varying vec2 vUV;\n"
    "uniform vec3 uMonthBase;\n"
    "uniform vec3 uMonthBaseBot;\n"
    "uniform float uNightDayBlend;\n"
    // Music "XMB Waves" visualizer: when uMusicVis>0 the menu gradient cross-fades to
    // the flipped music field (theme/purple top -> black bottom, music2.mp4). The
    // raised tinted wave ribbon is a separate additive pass (FS_WAVECAP), so this only
    // does the gradient. uMusicTop is the saturated peak colour (index.html FS_BG 3674).
    "uniform float uMusicVis;\n"
    "uniform vec3 uMusicTop;\n"
    // smoothstep(hi, lo, x) by its own formula: GLSL ES leaves it undefined with the higher edge first.
    "float fallstep(float hi, float lo, float x){ float t = clamp((x - hi) / (lo - hi), 0.0, 1.0);\n"
    "  return t * (t * (3.0 - 2.0 * t)); }\n"
    "void main(){\n"
    "  float screenY = 1.0 - vUV.y;\n"
    "  vec3 gradColor = mix(uMonthBase, uMonthBaseBot, smoothstep(0.70, 1.0, screenY));\n"
    "  { float l = dot(gradColor, vec3(0.299,0.587,0.114));\n"
    "    gradColor = l + (gradColor - l) * 1.25; gradColor = max(gradColor, 0.0); }\n"
    "  float dip = exp(-pow((screenY - 0.68) / 0.14, 2.0));\n"
    "  float vEnvM = 1.05 - 0.26 * dip;\n"
    "  vEnvM *= 1.0 + 0.05 * fallstep(0.30, 0.0, screenY);\n"
    "  vEnvM *= 1.0 + 0.06 * smoothstep(0.85, 1.0, screenY);\n"
    "  gradColor *= vEnvM;\n"
    "  { float l = dot(gradColor, vec3(0.299,0.587,0.114));\n"
    "    gradColor = l + (gradColor - l) * (1.0 + 0.22 * dip); }\n"
    "  { float dxm = vUV.x - 0.52;\n"
    "    float hV = 1.0 - 0.30 * dxm * dxm * (dxm < 0.0 ? 1.6 : 1.0); gradColor *= hV; }\n"
    "  { float dxm = vUV.x - 0.5;\n"
    "    float botEdge = clamp(screenY * (abs(dxm) * 2.0), 0.0, 1.0);\n"
    "    float sideM = mix(0.847, 0.925, smoothstep(-0.5, 0.5, dxm));\n"
    "    gradColor *= mix(1.0, sideM, botEdge); }\n"
    "  { float dxm = vUV.x - 0.5; float dyTopM = 1.0 - screenY;\n"
    "    float cornerM = clamp(pow(dyTopM, 1.5) * (abs(dxm) * 2.0), 0.0, 1.0);\n"
    "    float sideC = mix(0.88, 1.0, smoothstep(0.0, 0.5, dxm));\n"
    "    gradColor *= 1.0 - 0.40 * cornerM * sideC; }\n"
    "  // Unified vertical darkening: the TOP is darker (day ~40% darker, night\n"
    "  // much darker), easing to FULL colour at the bottom. The dark band reaches\n"
    "  // further down as the day darkens, but the bottom always keeps colour\n"
    "  // (screenY: 0 = top, 1 = bottom). Replaces the old uniform night ramp.\n"
    "  float topDark = mix(0.12, 0.0, uNightDayBlend);\n"    // day top as dark as the old night top; night top fully BLACK; dusk/dawn in between (darker than day)
    "  float fullAt  = mix(0.62, 0.92, uNightDayBlend);\n"   // day dark band reaches mid-screen; night reaches near the bottom (colour kept at the very bottom)
    "  float vGrad   = mix(topDark, 1.0, smoothstep(0.0, fullAt, screenY));\n"
    "  gradColor *= vGrad;\n"
    "  vec3 finalColor = gradColor * 1.05;\n"
    "  float lumT = dot(finalColor, vec3(0.299, 0.587, 0.114));\n"
    "  float lumO = lumT / (1.0 + lumT * 0.30);\n"
    "  finalColor = finalColor * (lumT > 1e-4 ? lumO / lumT : 1.0);\n"
    "  if (uMusicVis > 0.001) {\n"
    "    float tt = clamp((vUV.y - 0.49) / 0.51, 0.0, 1.0);\n"   // 1 at top, 0 by mid-screen
    "    float vert = pow(tt, 1.2);\n"
    "    float horiz = 0.59 + 0.41 * vUV.x;\n"                    // left 0.59 -> right 1.0
    "    vec3 musicGrad = uMusicTop * (vert * horiz);\n"
    "    finalColor = mix(finalColor, musicGrad, uMusicVis);\n"
    "  }\n"
    "  gl_FragColor = vec4(finalColor, 1.0);\n"
    "}\n";

// Captured cloth silk (VS/FS_WAVECAP, index.html 4846/4870). Derivative
// extension dropped (the shader uses the per-vertex normal, not dFdx/dFdy).
static const char* VS_WAVECAP =
    "precision highp float;\n"
    // The wave keyframes are interpolated ON THE GPU now: the 85 keyframes live in
    // one static buffer, and each frame the CPU just points these 4 attributes at
    // the im1/i0/i1/i2 keyframes (+ aSeed0 at keyframe 0 for the loop-seam
    // crossfade) and sets uSeqT / uSeqW. This shader runs the IDENTICAL Catmull-Rom
    // blend the CPU animateWave used to (S = 0.5*(2A + (-P0+B)t + (2P0-5A+4B-P3)t^2
    // + (-P0+3A-3B+P3)t^3); crossfade S = mix(S, C, w)). Moving it here removes the
    // ~16k-vertex per-frame CPU interpolation + the dynamic VBO re-upload.
    "attribute vec4 aSeqP0;\n"   // keyframe im1
    "attribute vec4 aSeqA;\n"    // keyframe i0
    "attribute vec4 aSeqB;\n"    // keyframe i1
    "attribute vec4 aSeqP3;\n"   // keyframe i2
    "attribute vec4 aSeq0;\n"    // keyframe 0 (loop-seam crossfade target)
    "attribute vec3 aNormal;\n"
    "attribute vec2 aUV;\n"
    "uniform float uSeqT;\n"     // Catmull-Rom fractional t
    "uniform float uSeqW;\n"     // loop-seam crossfade weight (0 = none)
    "uniform float uYFlip;\n"
    "uniform float uScaleY;\n"
    "uniform float uScaleX;\n"
    "uniform vec2 uOffset;\n"
    "varying vec3 vNdc;\n"
    "varying vec3 vNrm;\n"
    "varying vec2 vUV;\n"
    "void main(){\n"
    "  float t = uSeqT, t2 = t*t, t3 = t2*t;\n"
    "  vec4 m = 0.5 * (2.0*aSeqA + (-aSeqP0 + aSeqB)*t\n"
    "                + (2.0*aSeqP0 - 5.0*aSeqA + 4.0*aSeqB - aSeqP3)*t2\n"
    "                + (-aSeqP0 + 3.0*aSeqA - 3.0*aSeqB + aSeqP3)*t3);\n"
    "  vec4 p = mix(m, aSeq0, uSeqW);\n"
    "  p.y *= uYFlip * uScaleY;\n"
    "  p.x *= uScaleX;\n"
    "  p.xy += uOffset * p.w;\n"
    "  gl_Position = p;\n"
    "  vNdc = p.xyz / p.w;\n"
    "  vNrm = aNormal;\n"
    "  vUV = aUV;\n"
    "}\n";

static const char* FS_WAVECAP =
    "precision highp float;\n"
    "varying vec3 vNdc;\n"
    "varying vec3 vNrm;\n"
    "varying vec2 vUV;\n"
    "uniform float uFade;\n"
    "uniform vec3 uTint;\n"
    "uniform float uAlpha;\n"
    "uniform float uSilk;\n"
    "uniform float uSpecW;\n"
    "uniform float uSpecExp;\n"
    "uniform vec2 uYFade;\n"
    "void main(){\n"
    "  vec3 N = normalize(vNrm);\n"
    "  float F = 0.5 * pow(max(1.0 + dot(vec3(0.0,0.0,-1.0), N), 0.0), 3.0);\n"
    "  vec3 V  = normalize(vec3(3.12367, -0.0166247, -0.0852542));\n"
    "  vec3 L0 = normalize(vec3(0.484729, 0.382283, -0.97268));\n"
    "  vec3 H0 = normalize(L0 + V);\n"
    "  float spec0 = pow(max(dot(N, H0), 0.0), uSpecExp);\n"
    "  float silk = F * 0.667 * 1.7 + spec0 * uSpecW;\n"
    "  silk = clamp(silk, 0.0, 0.95);\n"
    "  float lit = mix(1.0, 0.107345 + silk, uSilk);\n"
    "  float edge = smoothstep(0.0, 0.06, vUV.x) * smoothstep(0.0, 0.06, 1.0 - vUV.x);\n"
    "  float yf = 1.0 - smoothstep(uYFade.x, uYFade.y, vNdc.y);\n"
    "  float a = uAlpha * edge * lit * yf;\n"
    "  gl_FragColor = vec4(uTint * uFade, clamp(a, 0.0, 1.0));\n"
    "}\n";

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        ALOGE("ps3bg: shader compile failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint linkProgram(const char* vsSrc, const char* fsSrc) {
    GLuint vs = compileShader(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        ALOGE("ps3bg: program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

// f16 -> f32 (index.html f16tof32). Infinity and not-a-number, which only a damaged file holds, are 0.
static inline float f16tof32(uint16_t h) {
    uint32_t s = (h & 0x8000u) >> 15;
    uint32_t e = (h & 0x7c00u) >> 10;
    uint32_t f = h & 0x03ffu;
    float sign = s ? -1.0f : 1.0f;
    if (e == 0)  return sign * powf(2.0f, -14.0f) * ((float)f / 1024.0f);
    if (e == 31) return 0.0f;
    return sign * powf(2.0f, (float)e - 15.0f) * (1.0f + (float)f / 1024.0f);
}

// Read a file of nano_xmb/wave into a heap buffer: the dev push dir's when there is a good one, else
// the shipped one. Caller frees with free().
static uint8_t* readAsset(const char* file, bool (*good)(const uint8_t*, size_t)) {
    static const char* const kRoots[] = {"/data/system/nano_xmb", "/system/etc/nano_xmb"};
    for (const char* root : kRoots) {
        char path[256];
        snprintf(path, sizeof(path), "%s/wave/%s", root, file);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t* buf = (sz > 0 && (size_t)sz <= waverules::kMaxFileBytes) ? (uint8_t*)malloc((size_t)sz) : nullptr;
        const bool ok = buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz && good(buf, (size_t)sz);
        fclose(f);
        if (ok) return buf;
        free(buf);
        ALOGE("ps3bg: %s cannot be used (%ld bytes)", path, sz);
    }
    ALOGE("ps3bg: no usable %s", file);
    return nullptr;
}

// A big buffer upload is checked: without the memory for it the wave would draw from an empty buffer.
static void clearGlErrors() {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {}
}
static bool uploaded(const char* what) {
    const GLenum err = glGetError();
    if (err == GL_NO_ERROR) return true;
    ALOGE("ps3bg: %s upload failed (0x%x)", what, err);
    return false;
}

// 3x3 separable box blur over a 128x128 field (clamped), matching the JS
// blur1D used to smooth the captured normals.
static void blur1D(const float* src, float* dst, bool horiz) {
    const int N = WAVE_N;
    for (int r = 0; r < N; r++) {
        for (int c = 0; c < N; c++) {
            float s = 0.0f; int w = 0;
            for (int k = -1; k <= 1; k++) {
                int rr = horiz ? r : (r + k < 0 ? 0 : (r + k > N - 1 ? N - 1 : r + k));
                int cc = horiz ? (c + k < 0 ? 0 : (c + k > N - 1 ? N - 1 : c + k)) : c;
                s += src[rr * N + cc]; w++;
            }
            dst[r * N + c] = s / (float)w;
        }
    }
}

// ---------------------------------------------------------------------------
// wave geometry / sequence load
// ---------------------------------------------------------------------------
static void loadWaveGeo() {
    uint8_t* raw = readAsset("wave_geo.bin", waverules::geoOk);
    if (!raw) return;
    const float* data = (const float*)raw;   // 16384 * 9 (clip4, normal3, uv2), no header

    // The wave's per-vertex clip position now comes entirely from the keyframe
    // buffer (sWaveSeqVBO, GPU-interpolated); only the static normal + uv from the
    // geometry file are kept. The rest-pose clip4 (b[0..3]) is unused.
    std::vector<float> attr((size_t)WAVE_NV * 5);   // normal3 + uv2
    std::vector<float> nx(WAVE_NV), ny(WAVE_NV), nz(WAVE_NV), tmp(WAVE_NV);
    for (int i = 0; i < WAVE_NV; i++) {
        const float* b = data + i * 9;
        nx[i] = b[4]; ny[i] = b[5]; nz[i] = b[6];
    }
    for (int p = 0; p < 3; p++) {
        blur1D(nx.data(), tmp.data(), true);  blur1D(tmp.data(), nx.data(), false);
        blur1D(ny.data(), tmp.data(), true);  blur1D(tmp.data(), ny.data(), false);
        blur1D(nz.data(), tmp.data(), true);  blur1D(tmp.data(), nz.data(), false);
    }
    for (int i = 0; i < WAVE_NV; i++) {
        const float* b = data + i * 9;
        float l = sqrtf(nx[i] * nx[i] + ny[i] * ny[i] + nz[i] * nz[i]);
        if (l <= 0.0f) l = 1.0f;
        attr[i * 5 + 0] = nx[i] / l; attr[i * 5 + 1] = ny[i] / l; attr[i * 5 + 2] = nz[i] / l;
        attr[i * 5 + 3] = b[7]; attr[i * 5 + 4] = b[8];
    }
    free(raw);

    clearGlErrors();
    glGenBuffers(1, &sWaveAttrVBO);
    glBindBuffer(GL_ARRAY_BUFFER, sWaveAttrVBO);
    glBufferData(GL_ARRAY_BUFFER, attr.size() * sizeof(float), attr.data(), GL_STATIC_DRAW);

    // Two triangles per quad; values < 16384 so 16-bit indices suffice.
    std::vector<uint16_t> idx;
    idx.reserve((size_t)(WAVE_N - 1) * (WAVE_N - 1) * 6);
    for (int r = 0; r < WAVE_N - 1; r++) {
        for (int c = 0; c < WAVE_N - 1; c++) {
            uint16_t a = (uint16_t)(r * WAVE_N + c);
            uint16_t b = (uint16_t)(r * WAVE_N + c + 1);
            uint16_t d = (uint16_t)((r + 1) * WAVE_N + c);
            uint16_t e = (uint16_t)((r + 1) * WAVE_N + c + 1);
            idx.push_back(a); idx.push_back(d); idx.push_back(b);
            idx.push_back(b); idx.push_back(d); idx.push_back(e);
        }
    }
    glGenBuffers(1, &sWaveIBO);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sWaveIBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(uint16_t), idx.data(), GL_STATIC_DRAW);
    sWaveIndexCount = (int)idx.size();
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (!uploaded("wave_geo")) {
        glDeleteBuffers(1, &sWaveAttrVBO); sWaveAttrVBO = 0;
        glDeleteBuffers(1, &sWaveIBO); sWaveIBO = 0;
        return;
    }
    sWaveGeoReady = true;
    ALOGI("ps3bg: wave_geo loaded (%d verts, %d indices)", WAVE_NV, sWaveIndexCount);
}

// The sequence as it is uploaded, and the glitter's table of it.
struct WaveSeq {
    std::vector<std::vector<float>> frames;   // each 16384*4 (xyzw)
    std::vector<float> lut, lutMean;
};

// All of it that needs no GL: on any thread. `stop`, where given: not wanted any more (looked at between
// the frames).
static bool readWaveSeq(WaveSeq* seq, const std::atomic<bool>* stop = nullptr) {
    auto stopped = [stop] { return stop && stop->load(std::memory_order_relaxed); };
    if (stopped()) return false;
    // seqOk checked the length against the header: a truncated or corrupt file (e.g. an
    // interrupted flash) would otherwise overread the heap at boot, since the wave loads on
    // startup. frameCount is 1 to kSeqMaxFrames.
    uint8_t* raw = readAsset("wave_seq2.bin", waverules::seqOk);
    if (!raw) return false;
    uint32_t frameCount;
    memcpy(&frameCount, raw + 4, 4);
    float zwRatio;
    memcpy(&zwRatio, raw + 20, 4);
    const int NV = WAVE_NV;
    const uint32_t vstride = waverules::kSeqStride;
    const uint16_t* u16 = (const uint16_t*)(raw + waverules::kSeqHeader);

    std::vector<std::vector<float>>& frames = seq->frames;
    frames.resize(frameCount);
    for (uint32_t f = 0; f < frameCount && !stopped(); f++) {
        std::vector<float>& fr = frames[f];
        fr.assign((size_t)NV * 4, 0.0f);
        size_t off = (size_t)f * NV * vstride;
        for (int i = 0; i < NV; i++) {
            float X = f16tof32(u16[off + i * 3 + 0]);
            float Y = f16tof32(u16[off + i * 3 + 1]);
            float W = f16tof32(u16[off + i * 3 + 2]);
            fr[i * 4 + 0] = X; fr[i * 4 + 1] = Y; fr[i * 4 + 2] = W * zwRatio; fr[i * 4 + 3] = W;
        }
    }
    free(raw);
    if (stopped()) return false;

    // Flatten the crest amplitude (per-vertex Y deviation from temporal mean).
    const float flat = 0.72f;
    std::vector<float> meanY((size_t)NV, 0.0f);
    for (uint32_t f = 0; f < frameCount; f++)
        for (int i = 0; i < NV; i++) meanY[i] += frames[f][i * 4 + 1];
    for (int i = 0; i < NV; i++) meanY[i] /= (float)frameCount;
    for (uint32_t f = 0; f < frameCount; f++)
        for (int i = 0; i < NV; i++) {
            float m = meanY[i];
            frames[f][i * 4 + 1] = m + (frames[f][i * 4 + 1] - m) * flat;
        }

    // Build the glitter-wave coupling LUT from the (flattened) keyframes, BEFORE the CPU copies are
    // freed below: for each keyframe, the mean raw NDC-Y (y/w) of the silk per screen-X bin. This lets
    // the particle field sample the real surface undulation per column (waveDisplacementAt) so the
    // glitter rides the silk instead of a coarse 2-sinusoid bob. ~96 floats/keyframe (tiny).
    {
        const int NC = kWaveLutCols;
        seq->lut.assign((size_t)frameCount * NC, 0.0f);
        seq->lutMean.assign(NC, 0.0f);
        std::vector<int> cnt(NC, 0);
        const float span = kWaveLutXMax - kWaveLutXMin;
        for (uint32_t f = 0; f < frameCount; f++) {
            float* row = &seq->lut[(size_t)f * NC];
            std::fill(cnt.begin(), cnt.end(), 0);
            for (int i = 0; i < NV; i++) {
                float w = frames[f][i * 4 + 3];
                if (w <= 1e-4f) continue;
                float xr = frames[f][i * 4 + 0] / w;
                float yr = frames[f][i * 4 + 1] / w;
                const float bin = (xr - kWaveLutXMin) / span * (float)NC;
                if (bin <= -1.0f || bin >= (float)NC) continue;   // before the cast: a tiny w goes past int
                const int b = (int)bin;
                row[b] += yr; cnt[b]++;
            }
            for (int b = 0; b < NC; b++) if (cnt[b] > 0) row[b] /= (float)cnt[b];
            // Fill empty edge bins by nearest neighbour so a sample there is stable, not 0. Forward
            // fills trailing empties from the left; backward then cascades the first filled value
            // leftward through ALL leading empties (drop the cnt[b+1] guard so multiple consecutive
            // leading empty bins are covered, not just the one adjacent to a filled bin).
            for (int b = 1; b < NC; b++)      if (cnt[b] == 0) row[b] = row[b - 1];
            for (int b = NC - 2; b >= 0; b--) if (cnt[b] == 0) row[b] = row[b + 1];
        }
        for (int b = 0; b < NC; b++) {
            double s = 0.0;
            for (uint32_t f = 0; f < frameCount; f++) s += seq->lut[(size_t)f * NC + b];
            seq->lutMean[b] = (float)(s / (double)frameCount);
        }
    }
    return true;
}

// readWaveSeq ahead, on a thread of its own (prepareSeq). The render thread's, but for `done`.
struct WaveSeqAhead {
    WaveSeq seq;
    bool ok = false;
    std::atomic<bool> stop{false};
    std::atomic<bool> done{false};
    pthread_t thread;
};
static WaveSeqAhead* sSeqAhead = nullptr;

void prepareSeq() {
    if (sSeqAhead && sSeqAhead->stop.load() && sSeqAhead->done.load()) dropPreparedSeq();   // wanted again
    if (sSeqAhead || sSeqReady || android::base::GetBoolProperty("sys.gammaos.nano.setup_active", false)) return;
    sSeqAhead = new WaveSeqAhead();
    const int rc = nanoSmallThread(&sSeqAhead->thread, [](void* arg) -> void* {
        nanoThreadNormalPriority();   // not the render thread's SCHED_FIFO
        WaveSeqAhead* ahead = static_cast<WaveSeqAhead*>(arg);
        ahead->ok = readWaveSeq(&ahead->seq, &ahead->stop);
        ahead->done.store(true);
        return nullptr;
    }, sSeqAhead);
    if (rc != 0) {   // read where it is loaded, as without this
        delete sSeqAhead;
        sSeqAhead = nullptr;
    }
}

bool preparingSeq() { return sSeqAhead && !sSeqAhead->done.load(); }

// What prepareSeq read, once it is through; false when nothing was prepared, or it could not be read.
static bool takeSeqAhead(WaveSeq* seq) {
    if (!sSeqAhead) return false;
    pthread_join(sSeqAhead->thread, nullptr);
    const bool ok = sSeqAhead->ok;
    if (ok && seq) *seq = std::move(sSeqAhead->seq);
    delete sSeqAhead;
    sSeqAhead = nullptr;
    return ok;
}

void stopPreparingSeq() {
    if (sSeqAhead && !sSeqAhead->done.load()) sSeqAhead->stop.store(true);
}

void dropPreparedSeq() {
    stopPreparingSeq();
    takeSeqAhead(nullptr);
}

static void loadWaveSeq() {
    WaveSeq seq;
    if (!takeSeqAhead(&seq) && !readWaveSeq(&seq)) return;
    const std::vector<std::vector<float>>& frames = seq.frames;
    const uint32_t frameCount = (uint32_t)frames.size();
    const int NV = WAVE_NV;
    sWaveLut = std::move(seq.lut);
    sWaveLutMean = std::move(seq.lutMean);
    sWaveLutCols = kWaveLutCols;

    // Upload ALL keyframes to one static GPU buffer; the vertex shader now does
    // the Catmull-Rom interpolation, so this replaces the per-frame CPU interp +
    // dynamic VBO re-upload. Keyframe f occupies [f*NV*4 .. (f+1)*NV*4) floats.
    // The CPU copies go with `seq` (the GPU owns them) - saves ~21MB resident.
    clearGlErrors();
    glGenBuffers(1, &sWaveSeqVBO);
    glBindBuffer(GL_ARRAY_BUFFER, sWaveSeqVBO);
    const GLsizeiptr frameBytes = (GLsizeiptr)NV * 4 * (GLsizeiptr)sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, frameBytes * (GLsizeiptr)frameCount, nullptr, GL_STATIC_DRAW);
    for (uint32_t f = 0; f < frameCount; f++)
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)f * frameBytes, frameBytes, frames[f].data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!uploaded("wave_seq2")) {
        glDeleteBuffers(1, &sWaveSeqVBO); sWaveSeqVBO = 0;
        return;
    }

    sSeqCount = (int)frameCount;
    sSeqReady = true;
    ALOGI("ps3bg: wave_seq2 loaded (%d keyframes, GPU-interpolated)", sSeqCount);
}

// 0 = day, 1 = night, smooth dusk/dawn ramps. Matches computeNightDayBlend.
static float computeNightDayBlend(float hour) {
    const float D2N_BEGIN = 16.5f, D2N_END = 20.5f, N2D_BEGIN = 4.5f, N2D_END = 7.0f;
    if (hour >= D2N_BEGIN && hour <= D2N_END) return (hour - D2N_BEGIN) / (D2N_END - D2N_BEGIN);
    if (hour > D2N_END || hour < N2D_BEGIN) return 1.0f;
    if (hour >= N2D_BEGIN && hour <= N2D_END) return 1.0f - (hour - N2D_BEGIN) / (N2D_END - N2D_BEGIN);
    return 0.0f;
}

// ---------------------------------------------------------------------------
// FBO management
// ---------------------------------------------------------------------------
// EXT_multisampled_render_to_texture: on a PowerVR TBDR the extra coverage samples
// live in on-chip tile memory and resolve for free at tile store, so MSAA on a
// reduced-resolution render target is nearly free (fragment shading still runs once
// per pixel - the half-res perf win is preserved). Used to anti-alias the half-res
// wave so lowering its render scale does not stair-step the wave silhouette / ribbon
// edges; the composite still GL_LINEAR-upscales the resolved single-sample texture.
static PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC sFbTex2DMS = nullptr;
static int  sMaxMSSamples = 1;
static bool sMSChecked = false;
static void ensureMSProc() {
    if (sMSChecked) return;
    sMSChecked = true;
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    if (ext && strstr(ext, "GL_EXT_multisampled_render_to_texture")) {
        sFbTex2DMS = (PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC)
            eglGetProcAddress("glFramebufferTexture2DMultisampleEXT");
        GLint ms = 0; glGetIntegerv(GL_MAX_SAMPLES_EXT, &ms);
        if (ms > 1) sMaxMSSamples = ms;
    }
}

// samples > 1 requests implicit MSAA (clamped to the driver max, falls back to a
// single-sample attach when the extension is absent). The texture itself stays a
// normal single-sample GL_RGBA texture; the multisample buffer is implicit and
// resolves into it when the texture is next sampled.
static bool ensureFbo(GLuint* fbo, GLuint* tex, int w, int h, int samples = 1) {
    if (!*fbo) glGenFramebuffers(1, fbo);
    if (!*tex) glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    ensureMSProc();
    int s = samples;
    if (s > sMaxMSSamples) s = sMaxMSSamples;
    if (s > 1 && sFbTex2DMS)
        sFbTex2DMS(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0, s);
    else
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static void dropFrameFbos() {
    const GLuint texs[] = {sGradTex, sWorkTex};
    glDeleteTextures(2, texs);
    const GLuint fbos[] = {sGradFbo, sWorkFbo};
    glDeleteFramebuffers(2, fbos);
    sGradFbo = sWorkFbo = sGradTex = sWorkTex = 0;
    sFbW = sFbH = sWorkW = sWorkH = 0;
}

// PowerVR Rogue is a TBDR: at the start of a render pass it LOADs the bound
// render target's existing contents into on-chip tile memory unless told they
// are undefined. The wave build pass binds sWorkFbo and immediately overwrites
// every pixel with the opaque full-screen gradient blit, so the prior contents
// are never read - but with no clear/discard the driver still loads the whole
// 1024x768x4 (~3MB) tile each frame. Marking the colour attachment undefined
// skips that load (pure bandwidth saved, pixel-identical). EXT entry point
// (ES2 context); no-op if the extension is absent.
static void discardColorTile() {
    static PFNGLDISCARDFRAMEBUFFEREXTPROC sDiscard = nullptr;
    static bool sChecked = false;
    if (!sChecked) {
        sChecked = true;
        const char* ext = (const char*)glGetString(GL_EXTENSIONS);
        if (ext && strstr(ext, "GL_EXT_discard_framebuffer"))
            sDiscard = (PFNGLDISCARDFRAMEBUFFEREXTPROC)eglGetProcAddress("glDiscardFramebufferEXT");
    }
    if (sDiscard) {
        const GLenum att[] = { GL_COLOR_ATTACHMENT0 };
        sDiscard(GL_FRAMEBUFFER, 1, att);
    }
}

// Fullscreen quad: pos.xy in [-1,1], uv in [0,1]. Reused for gradient/blit.
// Static geometry, so it lives in a one-time VBO (sQuadVBO) instead of a
// per-frame client-side array - the gradient blit runs this every steady frame,
// and a client array makes the driver copy + sync it on each draw.
static void drawFullQuad(GLint posLoc, GLint uvLoc) {
    if (!sQuadVBO) {
        static const GLfloat verts[] = {
            -1.f, -1.f, 0.f, 0.f,   1.f, -1.f, 1.f, 0.f,   1.f, 1.f, 1.f, 1.f,
            -1.f, -1.f, 0.f, 0.f,   1.f,  1.f, 1.f, 1.f,  -1.f, 1.f, 0.f, 1.f,
        };
        glGenBuffers(1, &sQuadVBO);
        glBindBuffer(GL_ARRAY_BUFFER, sQuadVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, sQuadVBO);
    glVertexAttribPointer(posLoc, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)0);
    glEnableVertexAttribArray(posLoc);
    glVertexAttribPointer(uvLoc, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          (const void*)(2 * sizeof(GLfloat)));
    glEnableVertexAttribArray(uvLoc);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// ---------------------------------------------------------------------------
// init / shutdown
// ---------------------------------------------------------------------------
static void (*sLoadWatch)(bool) = nullptr;
void setLoadWatch(void (*watch)(bool loading)) { sLoadWatch = watch; }
struct LoadScope {
    LoadScope() { if (sLoadWatch) sLoadWatch(true); }
    ~LoadScope() { if (sLoadWatch) sLoadWatch(false); }
};

bool init(bool onePart) {
    if (sStill) return false;
    // Ready, but without its textures (no memory for them): not drawn until they are due again.
    if (sReady) return sWorkTex != 0 || sFboRetry.due(nowMs());
    // Defer the heavy home GL assets (wave geometry + the 85-keyframe wave sequence ~21MB of GPU
    // memory + shaders) while the first-boot SetupWizard runs. The wizard only draws text/globe, and
    // on a 1GB device carrying 21MB+ of GPU memory through the extract+dexopt storm worsens the swap
    // thrash that slows setup. sReady stays false, so callers fall back cleanly; the assets load
    // lazily on the first home frame once setup finishes (sys.gammaos.nano.setup_active clears).
    if (android::base::GetBoolProperty("sys.gammaos.nano.setup_active", false)) return false;
    if (!sLoadRetry.due(nowMs())) return false;
    const LoadScope loading;
    android::base::SetProperty("sys.gammaos.nano.wave", "loading");   // for the host scenarios
    auto shaders = [] { return sBgProg && sWaveProg && sBlitProg && sCompProg; };
    if (!shaders()) {
        if (!sBgProg)   sBgProg   = linkProgram(VS_FULL, FS_BG);
        if (!sWaveProg) sWaveProg = linkProgram(VS_WAVECAP, FS_WAVECAP);
        if (!sBlitProg) sBlitProg = linkProgram(VS_FULL, FS_BLIT);
        // Alpha-preserving (half-res clock overlay). Not needed to be ready: without it the clock
        // draws at full resolution (beginHalfRes).
        if (!sBlitAProg) sBlitAProg = linkProgram(VS_FULL, FS_BLITA);
        if (!sCompProg) sCompProg = linkProgram(VS_COMP, FS_COMP);
        if (sBgProg) {
            sBgPos = glGetAttribLocation(sBgProg, "aPos");
            sBgUV = glGetAttribLocation(sBgProg, "aUV");
            sBgMonthBase = glGetUniformLocation(sBgProg, "uMonthBase");
            sBgMonthBaseBot = glGetUniformLocation(sBgProg, "uMonthBaseBot");
            sBgNightBlend = glGetUniformLocation(sBgProg, "uNightDayBlend");
            sBgMusicVis = glGetUniformLocation(sBgProg, "uMusicVis");
            sBgMusicTop = glGetUniformLocation(sBgProg, "uMusicTop");
        }
        if (sWaveProg) {
            sWSeqP0 = glGetAttribLocation(sWaveProg, "aSeqP0");
            sWSeqA  = glGetAttribLocation(sWaveProg, "aSeqA");
            sWSeqB  = glGetAttribLocation(sWaveProg, "aSeqB");
            sWSeqP3 = glGetAttribLocation(sWaveProg, "aSeqP3");
            sWSeq0  = glGetAttribLocation(sWaveProg, "aSeq0");
            sWSeqT  = glGetUniformLocation(sWaveProg, "uSeqT");
            sWSeqW  = glGetUniformLocation(sWaveProg, "uSeqW");
            sWNormal = glGetAttribLocation(sWaveProg, "aNormal");
            sWUV = glGetAttribLocation(sWaveProg, "aUV");
            sWYFlip = glGetUniformLocation(sWaveProg, "uYFlip");
            sWScaleY = glGetUniformLocation(sWaveProg, "uScaleY");
            sWScaleX = glGetUniformLocation(sWaveProg, "uScaleX");
            sWOffset = glGetUniformLocation(sWaveProg, "uOffset");
            sWFade = glGetUniformLocation(sWaveProg, "uFade");
            sWTint = glGetUniformLocation(sWaveProg, "uTint");
            sWAlpha = glGetUniformLocation(sWaveProg, "uAlpha");
            sWSilk = glGetUniformLocation(sWaveProg, "uSilk");
            sWSpecW = glGetUniformLocation(sWaveProg, "uSpecW");
            sWSpecExp = glGetUniformLocation(sWaveProg, "uSpecExp");
            sWYFade = glGetUniformLocation(sWaveProg, "uYFade");
        }
        if (sBlitProg) {
            sBlitPos = glGetAttribLocation(sBlitProg, "aPos");
            sBlitUV = glGetAttribLocation(sBlitProg, "aUV");
            sBlitTex = glGetUniformLocation(sBlitProg, "uTex");
        }
        if (sBlitAProg) {
            sBlitAPos = glGetAttribLocation(sBlitAProg, "aPos");
            sBlitAUV = glGetAttribLocation(sBlitAProg, "aUV");
            sBlitATex = glGetUniformLocation(sBlitAProg, "uTex");
        }
        if (sCompProg) {
            sCompPos = glGetAttribLocation(sCompProg, "aPos");
            sCompUV = glGetAttribLocation(sCompProg, "aUV");
            sCompTex = glGetUniformLocation(sCompProg, "uScene");
            sCompRot = glGetUniformLocation(sCompProg, "uRotation");
            sCompExposure = glGetUniformLocation(sCompProg, "uExposure");
            sCompWhite = glGetUniformLocation(sCompProg, "uWhiteLevel");
        }
        if (onePart && shaders()) return false;   // a failed one is marked below, for a later try
    }
    // The 21 MB of keyframes only for shaders that can draw them.
    if (shaders()) {
        if (!sWaveGeoReady) {
            loadWaveGeo();
            if (onePart && sWaveGeoReady) return false;
        }
        if (sWaveGeoReady && !sSeqReady) loadWaveSeq();
    }
    sReady = shaders() && sWaveGeoReady && sSeqReady;
    if (!sReady) {
        sLoadRetry.failed(nowMs());
        ALOGW("ps3bg: not ready, next try in %d s", (int)(sLoadRetry.waitMs() / 1000));
        return false;
    }
    sLoadRetry.reset();
    ALOGI("ps3bg: ready");
    return true;
}

bool ready() { return sReady; }

GLuint workTex() { return sWorkTex; }
GLuint workFbo() { return sWorkFbo; }
void workTexSize(int* w, int* h) { if (w) *w = sWorkW ? sWorkW : sFbW; if (h) *h = sWorkH ? sWorkH : sFbH; }
void setScrimWaveFreeze(bool on) { if (on != sScrimFreeze) { sScrimFreeze = on; sScrimEpoch++; } }

// Free ONLY the 21MB keyframe VBO (sWaveSeqVBO) and mark the sequence not-ready,
// leaving the rest of ps3bg intact (gradient, work texture, shaders). Called when
// the overlay parks behind a game: the wave is not drawn while parked, so this
// hands ~21MB of GPU memory back to the foreground app. render() rebuilds it
// lazily (loadWaveSeq) the next time a live, unfrozen home frame is drawn. Safe to
// call repeatedly. Does NOT clear sReady, so render() stays initialised and simply
// skips the wave-draw block (guarded on sSeqReady && sWaveSeqVBO) until rebuilt.
void freeWaveSeq() {
    if (sWaveSeqVBO) { glDeleteBuffers(1, &sWaveSeqVBO); sWaveSeqVBO = 0; }
    sSeqReady = false;
    sSeqCount = 0;
    sWaveLutCols = 0;   // the glitter LUT rebuilds when loadWaveSeq re-runs on the next live home frame
}

// PSP-clock transition reveal scalar (spec 5.6 wave surge). 0 = no surge.
static float sClockReveal = 0.0f;
void setClockWaveSurge(float reveal) { sClockReveal = reveal; }

// Theme Settings hooks. These set TARGETS only; render() cross-fades the live
// state toward them each frame (web stepThemeFade). setThemeColor selects a
// manual colour (strength target -> 1); clearThemeColor reverts to the per-month
// hue (strength target -> 0); setDayNightBlend forces the lighting (<0 = auto).
void setThemeColor(float r, float g, float b) {
    if (r == sThemeTgtR && g == sThemeTgtG && b == sThemeTgtB && sThemeStrTgt == 1.0f) return;
    sThemeTgtR = r; sThemeTgtG = g; sThemeTgtB = b; sThemeStrTgt = 1.0f;
    sScrimEpoch++;
}
// Every raise of the overlay sets these again. The same as before is no change, or each raise would draw the
// frozen picture anew, and load the keyframes for it where they were given back (freeWaveSeq).
void clearThemeColor() { if (sThemeStrTgt != 0.0f) { sThemeStrTgt = 0.0f; sScrimEpoch++; } }
void setDayNightBlend(float b) { if (b != sDayNightTgt) { sDayNightTgt = b; sScrimEpoch++; } }

void setParticlesEnabled(bool e) { sParticlesEnabled = e; }
void setWaveEnabled(bool e) { if (e != sWaveEnabled) { sWaveEnabled = e; sScrimEpoch++; } }
// Wave Half Resolution toggle. Bumping sScrimEpoch re-renders a frozen offscreen wave at the new size;
// the work-texture reallocation happens in render() when sWorkW/sWorkH no longer match the target.
void setWaveHalfRes(bool e) { if (e != sWaveHalfEnabled) { sWaveHalfEnabled = e; sScrimEpoch++; } }
float backgroundLuma() { return sBgLumaEst; }
// Only render() moves the fade on: one that stopped halfway because the wave is no longer drawn (another
// theme, a full-screen player) is not fading, or the menu would never go to its idle rate.
bool themeFading() { return sThemeFadingNow && sFrameSerial - sFadeSerial <= 1u; }

// Music "XMB Waves" morph target: 1 while the player is open on the Waves visualizer,
// 0 otherwise. render() ramps toward it over ~1s; the host sets it every frame.
void setMusicVisTarget(float target) { sMvTarget = (target > 0.5f) ? 1.0f : 0.0f; }
float musicVisBlend() { return sMvBlend; }

// Half-resolution render-scale (Theme Settings > Half Resolution, XMB-only). Bind a half-size FBO as
// the scene target so the whole XMB (wave + chrome + text) draws at quarter the pixel count; the
// upscale then GL_LINEAR-magnifies it to the panel. Returns 0 (leaving the previously bound target
// intact) when ps3bg is not ready yet or the FBO fails, so the caller falls back to full-res cleanly.
GLuint beginHalfRes(int fullW, int fullH) {
    if (!sReady || !sBlitAProg || fullW < 2 || fullH < 2) return 0;   // need the alpha blit for upscale
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    int hw = fullW >> 1, hh = fullH >> 1;
    if (hw < 1) hw = 1;
    if (hh < 1) hh = 1;
    if (!sHalfFbo || hw != sHalfW || hh != sHalfH) {
        // (Re)allocate only on first use or a panel-size change (ensureFbo re-uploads the texture).
        if (!ensureFbo(&sHalfFbo, &sHalfTex, hw, hh)) {
            glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);   // restore the caller's target on failure
            sHalfW = sHalfH = 0;
            return 0;
        }
        sHalfW = hw; sHalfH = hh;
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, sHalfFbo);
    }
    glViewport(0, 0, hw, hh);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);   // transparent: this is an overlay layer composited over the scene
    glClear(GL_COLOR_BUFFER_BIT);
    return sHalfFbo;
}

// Sharp GL_LINEAR, ALPHA-PRESERVING upscale of the half-size transparent overlay layer (the clock)
// onto the CURRENTLY BOUND target at fullW x fullH, composited with straight-alpha blend so it lays
// over the already-drawn scene. Identity quad -> no rotation (the half layer already holds
// panel-oriented pixels; rotation was applied when the clock passes drew into it).
void upscaleHalfResAlpha(int fullW, int fullH) {
    if (!sHalfTex || !sBlitAProg) return;
    glViewport(0, 0, fullW, fullH);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(sBlitAProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sHalfTex);
    glUniform1i(sBlitATex, 0);
    drawFullQuad(sBlitAPos, sBlitAUV);
}

void shutdown() {
    if (sBgProg) glDeleteProgram(sBgProg);
    if (sWaveProg) glDeleteProgram(sWaveProg);
    if (sBlitProg) glDeleteProgram(sBlitProg);
    if (sBlitAProg) glDeleteProgram(sBlitAProg);
    if (sCompProg) glDeleteProgram(sCompProg);
    dropFrameFbos();
    glDeleteTextures(1, &sHalfTex);
    glDeleteFramebuffers(1, &sHalfFbo);
    sHalfFbo = sHalfTex = 0; sHalfW = sHalfH = 0;
    GLuint bufs[] = {sWaveSeqVBO, sWaveAttrVBO, sWaveIBO, sQuadVBO, sCompQuadVBO};
    glDeleteBuffers(5, bufs);
    sBgProg = sWaveProg = sBlitProg = sBlitAProg = sCompProg = 0;
    sWaveHalfEnabled = false;   // wave half-res state
    sScrimFreeze = false; sScrimEpoch = 1; sScrimLastEpoch = 0;
    sWaveSeqVBO = sWaveAttrVBO = sWaveIBO = sQuadVBO = sCompQuadVBO = 0;
    sSeqCount = 0;
    dropPreparedSeq();
    sWaveLut.clear(); sWaveLutMean.clear(); sWaveLutCols = 0;   // glitter-wave coupling LUT
    sReady = false; sWaveGeoReady = false; sSeqReady = false;
    sLoadRetry.reset(); sFboRetry.reset();   // coming back tries at once
    sGradDirty = true;
}

void setStill(bool on) {
    if (on == sStill) return;
    sStill = on;
    if (!on) { dropFrameFbos(); return; }   // the wave makes its own, in its size
    // Only where something was made: this may come before there is a GL context.
    if (sBgProg || sWaveProg || sBlitProg || sCompProg || sSeqAhead) shutdown();
    sMvRaw = sMvBlend = 0.0f;               // render() no longer moves the music's blend back
}

bool still() { return sStill; }

bool stillTarget(int w, int h, float luma) {
    if (!sStill) return false;
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    const bool ok = ensureFbo(&sWorkFbo, &sWorkTex, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    if (!ok) { dropFrameFbos(); return false; }
    sWorkW = w; sWorkH = h;
    sBgLumaEst = luma;
    return true;
}

// ---------------------------------------------------------------------------
// per-frame render
// ---------------------------------------------------------------------------
static void renderGradientCache(int fw, int fh, int month, float nightDayBlend) {
    // CPU side of the firmware month-base path (index.html drawBGWebGL 6308-6326):
    // the per-month base colour carries the hue/sat/value; the FS_BG shader
    // imposes the vertical envelope, vignettes, night ramp + the *1.05 shoulder.
    float mb[3], mbb[3];
    monthBaseColor(month, nightDayBlend, mb);
    monthBaseColorBot(month, nightDayBlend, mbb);
    // Background brightness for the menu's dynamic drop shadow. Weight the bottom
    // (full-colour) anchor more than the dark-ramped top, since the menu text
    // sits over the mid-lower band.
    sBgLumaEst = 0.299f * (mb[0]*0.35f + mbb[0]*0.65f)
               + 0.587f * (mb[1]*0.35f + mbb[1]*0.65f)
               + 0.114f * (mb[2]*0.35f + mbb[2]*0.65f);
    glBindFramebuffer(GL_FRAMEBUFFER, sGradFbo);
    glViewport(0, 0, fw, fh);
    glDisable(GL_BLEND);
    glUseProgram(sBgProg);
    glUniform3f(sBgMonthBase, mb[0], mb[1], mb[2]);
    glUniform3f(sBgMonthBaseBot, mbb[0], mbb[1], mbb[2]);
    glUniform1f(sBgNightBlend, nightDayBlend);
    // Music "XMB Waves" gradient flip: the saturated peak colour (index.html 6774,
    // 0.82/0.30/1.00 * peak 0.58) cross-faded in by the morph blend.
    if (sBgMusicVis >= 0) glUniform1f(sBgMusicVis, sMvBlend);
    if (sBgMusicTop >= 0) glUniform3f(sBgMusicTop, 0.82f * 0.58f, 0.30f * 0.58f, 1.00f * 0.58f);
    drawFullQuad(sBgPos, sBgUV);
}

// Animate the wave clip positions from the captured keyframes (Catmull-Rom,
// 0.8 kf/s, 5-keyframe loop-seam crossfade) and upload to the dynamic VBO.
static void animateWave(float dt) {
    if (!sSeqReady || sSeqCount < 2) return;
    const float kfps = 0.8f;
    sSeqElapsed += (double)dt;
    const int count = sSeqCount;
    const int XF = 5;
    double pp = sSeqElapsed * kfps;
    pp = fmod(pp, (double)count);
    if (pp < 0) pp += count;
    // Pick the 4 Catmull-Rom keyframes + the fractional t and loop-seam crossfade
    // weight. The interpolation itself runs in the wave vertex shader (VS_WAVECAP)
    // straight from the static keyframe buffer - the wave draw points its seq
    // attributes at these keyframes and sets uSeqT/uSeqW. No per-frame CPU
    // interpolation of the 16384 verts and no dynamic VBO re-upload (that was the
    // dominant wave CPU cost; the GPU does the identical math now).
    sSeqI0  = ((int)floor(pp)) % count;
    sSeqI1  = (sSeqI0 + 1) % count;
    sSeqIm1 = (sSeqI0 - 1 + count) % count;
    sSeqI2  = (sSeqI1 + 1) % count;
    sSeqT   = (float)(pp - floor(pp));
    sSeqW   = (pp > count - XF) ? (float)((pp - (count - XF)) / XF) : 0.0f;
}

// Real silk-surface vertical displacement at a pre-transform NDC-X (see the header). Samples the
// per-keyframe height LUT with the SAME Catmull-Rom + loop-seam crossfade the wave vertex shader
// (VS_WAVECAP) uses on the live keyframe state, then subtracts the column's temporal mean -> the
// local undulation the glitter rides. Returned in the shared pre-transform NDC-Y space, so the
// particle shader's uYFlip*uScaleY scales it exactly like the wave. 0 before the sequence is ready.
float waveDisplacementAt(float ndcX) {
    if (!sSeqReady || sWaveLutCols < 2 || sSeqCount < 2) return 0.0f;
    const int NC = sWaveLutCols;
    float fx = (ndcX - kWaveLutXMin) / (kWaveLutXMax - kWaveLutXMin) * (float)NC;
    if (fx < 0.0f) fx = 0.0f; else if (fx > (float)(NC - 1)) fx = (float)(NC - 1);
    int b0 = (int)fx; int b1 = (b0 < NC - 1) ? b0 + 1 : b0; float bf = fx - (float)b0;
    auto kf = [&](int f) -> float {
        const float* r = &sWaveLut[(size_t)f * NC];
        return r[b0] + (r[b1] - r[b0]) * bf;   // linear across screen-X bins
    };
    // Catmull-Rom over the 4 live keyframes at sSeqT (identical spline to VS_WAVECAP), then the
    // loop-seam crossfade toward keyframe 0 at sSeqW.
    float P0 = kf(sSeqIm1), A = kf(sSeqI0), B = kf(sSeqI1), P3 = kf(sSeqI2);
    float t = sSeqT, t2 = t * t, t3 = t2 * t;
    float m = 0.5f * (2.0f * A + (-P0 + B) * t
                    + (2.0f * P0 - 5.0f * A + 4.0f * B - P3) * t2
                    + (-P0 + 3.0f * A - 3.0f * B + P3) * t3);
    float cur = m + (kf(0) - m) * sSeqW;
    float mean = sWaveLutMean[b0] + (sWaveLutMean[b1] - sWaveLutMean[b0]) * bf;
    return cur - mean;
}

// Frame gate for multi-display rendering. render() is called once per draw
// TARGET (on a dual-screen device: the wallpaper-only secondary pass, then the
// primary pass), but the wave must advance once per FRAME: time stepping per
// call runs the animation at Nx speed and skews the panels by one dt, and
// rebuilding the work texture per call doubles the whole wave cost. NanoMenu's
// render() bumps the serial once per frame via newFrame(); the first ps3bg
// call of the frame advances time and rebuilds the work texture, later calls
// in the same frame only composite the finished texture to their target.
void newFrame() { sFrameSerial++; }

// Disable every vertex attrib the wave draw enables, so the menu/UI pass after us
// inherits no stray enabled arrays. The 5 seq keyframe attributes replaced the old
// single clip attribute when the Catmull-Rom interpolation moved to the GPU.
static void disableWaveAttribs() {
    if (sWSeqP0 >= 0) glDisableVertexAttribArray(sWSeqP0);
    if (sWSeqA  >= 0) glDisableVertexAttribArray(sWSeqA);
    if (sWSeqB  >= 0) glDisableVertexAttribArray(sWSeqB);
    if (sWSeqP3 >= 0) glDisableVertexAttribArray(sWSeqP3);
    if (sWSeq0  >= 0) glDisableVertexAttribArray(sWSeq0);
    if (sWNormal >= 0) glDisableVertexAttribArray(sWNormal);
    if (sWUV >= 0)     glDisableVertexAttribArray(sWUV);
}

void render(int panelW, int panelH, float dt, const float rotMat2[4], bool /*rotActive*/,
            bool compositeToScreen) {
    if (!init()) return;

    const int fw = (int)(ps3::gFrameW + 0.5f);
    const int fh = (int)(ps3::gFrameH + 0.5f);
    if (fw < 2 || fh < 2) return;
    // The cached gradient is a smooth vertical envelope + radial vignette with no
    // high-frequency detail, so bake it at half resolution and let the work-buffer
    // blit upscale it (GL_LINEAR) - visually identical. This makes every gradient
    // re-bake ~4x cheaper, which is precisely the per-frame cost during the music
    // "XMB Waves" enter/leave morph (the bake refreshes every frame while the blend
    // moves) as well as the theme / day-night cross-fades.
    // Wave Half Resolution: build the work texture at half the frame size when enabled (the composite
    // upscales it with GL_LINEAR; rotation is applied post-upscale so there is no double-rotation).
    const int ww = (sWaveHalfEnabled && fw > 3) ? fw / 2 : fw;
    const int wh = (sWaveHalfEnabled && fh > 3) ? fh / 2 : fh;
    const int gw = ww > 3 ? ww / 2 : ww;   // gradient baked at half of the work size (smooth, upscaled)
    const int gh = wh > 3 ? wh / 2 : wh;

    // The caller's draw target (default surface OR the DRM AHB-backed FBO) and
    // its viewport must be restored for the composite pass; our FBO passes below
    // rebind both.
    GLint prevFbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevVp[4] = {0, 0, panelW, panelH}; glGetIntegerv(GL_VIEWPORT, prevVp);

    // First ps3bg call of this app frame? Only that call advances animation
    // time and rebuilds the work texture; same-frame calls for other display
    // targets reuse it (see newFrame above).
    const bool buildFrame = sBuiltSerial != sFrameSerial || sWorkTex == 0;

    // (Re)create the frame-sized FBOs on a size change OR a wave-half toggle (ww/wh changed). Only
    // where the picture is built: a second screen of another size shows the first one's (the composite
    // below fits it), or both would allocate every frame and the second would show an empty texture.
    if (buildFrame && (fw != sFbW || fh != sFbH || ww != sWorkW || wh != sWorkH)) {
        // Half-res smooth gradient (upscaled by the blit).
        bool ok = ensureFbo(&sGradFbo, &sGradTex, gw, gh);
        // Wave Half Resolution: render the reduced-size work buffer with 4x MSAA (implicit,
        // resolved in tile memory - nearly free on this TBDR) so the wave silhouette / ribbon
        // edges do not stair-step when the composite upscales it. Full-res stays single-sample.
        ok = ok && ensureFbo(&sWorkFbo, &sWorkTex, ww, wh, sWaveHalfEnabled ? 4 : 1);
        if (!ok) {
            // No memory for them. None at all is better than broken ones: workTex() is 0, and init()
            // sends the home to the plain ribbon until the next try.
            dropFrameFbos();
            sFboRetry.failed(nowMs());
            ALOGE("ps3bg: no %dx%d work texture, next try in %d s", ww, wh, (int)(sFboRetry.waitMs() / 1000));
            glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
            return;
        }
        sFboRetry.reset();
        sFbW = fw; sFbH = fh;                       // LOGICAL frame size (composite NDC mapping)
        sWorkW = ww; sWorkH = wh;                   // ACTUAL work-texture pixel size
        sGradDirty = true;
        sScrimEpoch++;   // a resize / toggle invalidates the frozen offscreen wave
    }

    // Time-of-day + month.
    time_t tt = time(nullptr);
    struct tm lt;
    localtime_r(&tt, &lt);
    float hour = lt.tm_hour + lt.tm_min / 60.0f + lt.tm_sec / 3600.0f;

    // Theme cross-fade (web stepThemeFade, index.html 586): glide the manual
    // Colour tint + strength and the day/night blend toward their targets each
    // frame. Day/night target = the forced override (>=0) or the clock. k =
    // 1 - exp(-dt_ms/220) (~0.4s), dt capped to 50ms; first frame snaps so there
    // is no fade up from zero on boot.
    float blendTarget = (sDayNightTgt >= 0.0f) ? sDayNightTgt : computeNightDayBlend(hour);
    if (buildFrame) {
        float dtms = dt * 1000.0f;
        if (dtms <= 0.0f) dtms = 16.7f; else if (dtms > 50.0f) dtms = 50.0f;
        float k = 1.0f - expf(-dtms / 220.0f);
        if (!sThemeFadeInit) {
            sThemeCurR = sThemeTgtR; sThemeCurG = sThemeTgtG; sThemeCurB = sThemeTgtB;
            sThemeStrCur = sThemeStrTgt; sDayNightCur = blendTarget; sThemeFadeInit = true;
        } else {
            sThemeCurR   += (sThemeTgtR   - sThemeCurR)   * k;
            sThemeCurG   += (sThemeTgtG   - sThemeCurG)   * k;
            sThemeCurB   += (sThemeTgtB   - sThemeCurB)   * k;
            sThemeStrCur += (sThemeStrTgt - sThemeStrCur) * k;
            sDayNightCur += (blendTarget  - sDayNightCur) * k;
        }
        // True while a colour / strength / day-night cross-fade is still settling,
        // so the menu can sample the frosted backdrop at 60Hz during a live
        // theme preview (smooth) and drop back to 15Hz once settled.
        sThemeFadingNow =
              fabsf(sThemeStrCur - sThemeStrTgt) > 1.5e-3f
           || fabsf(sThemeCurR   - sThemeTgtR)   > 2.0e-3f
           || fabsf(sThemeCurG   - sThemeTgtG)   > 2.0e-3f
           || fabsf(sThemeCurB   - sThemeTgtB)   > 2.0e-3f
           || fabsf(sDayNightCur - blendTarget)  > 2.0e-3f;
        sFadeSerial = sFrameSerial;
    }
    float nightDayBlend = sDayNightCur;

    // In-game overlay: the offscreen wave is FROZEN. Reuse the cached work-texture
    // and skip the entire per-frame wave build (gradient cache + animate + the
    // work-buffer render), unless something it shows changed or is still moving
    // (waverules::sceneCurrent): theme, day-night, month, size, wave settings, or
    // the music player's wave on its way out. On a steady frame prevFbo is still
    // bound here (the resize + gradient passes only rebind when they actually run);
    // restore it defensively so the caller's draw target is correct after the return.
    const float blendQ = waverules::lightStep(nightDayBlend);
    if (!compositeToScreen && sScrimFreeze && sWorkTex != 0
        && waverules::sceneCurrent({sScrimLastEpoch, sGradMonth, sGradBlendQ},
                                   {sScrimEpoch, lt.tm_mon, blendQ},
                                   sThemeFadingNow, sMvRaw, sMvTarget)) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        return;
    }

    if (buildFrame) {
    sBuiltSerial = sFrameSerial;
    sScrimLastEpoch = sScrimEpoch;   // the work texture is built below, for this

    // Music "XMB Waves" morph: advance linear progress toward the target over ~1.0s,
    // then smoothstep into the blend (index.html drawBG 7228-7231). This drives the
    // gradient flip, the wave lift/tint/gain and the doubled particle pool below.
    {
        float st = (dt > 0.0f && dt < 0.5f) ? dt : 0.016f;   // full 0..1 traversal in 1.0s
        if (sMvRaw < sMvTarget)      sMvRaw = fminf(sMvTarget, sMvRaw + st);
        else if (sMvRaw > sMvTarget) sMvRaw = fmaxf(sMvTarget, sMvRaw - st);
        sMvBlend = sMvRaw * sMvRaw * (3.0f - 2.0f * sMvRaw);
    }

    // Re-render the cached gradient when the month, the (animated) day/night blend
    // or the (animated) theme colour/strength moved meaningfully. While a colour
    // or day/night cross-fade is in flight these change every frame so the cache
    // refreshes every frame; once settled the deltas fall below epsilon and the
    // gradient is static again (one cheap quad into a small FBO, not the blur).
    bool themeMoved = fabsf(sThemeStrCur - sGradLastStr) > 1e-3f
                   || fabsf(sThemeCurR - sGradLastR) > 1.5e-3f
                   || fabsf(sThemeCurG - sGradLastG) > 1.5e-3f
                   || fabsf(sThemeCurB - sGradLastB) > 1.5e-3f;
    // The music-vis blend (sMvBlend) changes EVERY frame during the ~1s player morph.
    // Re-baking the gradient cache each frame forces a per-frame FBO resolve on the
    // tile GPU (the blit samples sGradTex right after), which judders the morph. The
    // shift is a slow background colour fade, so quantize the recache to ~16 steps over
    // the morph (endpoints 0 and 1 land exactly); the wave + particles still morph every
    // frame, only the cached gradient colour steps. ~4x fewer resolves during the morph.
    float mvQ = floorf(sMvBlend * 16.0f + 0.5f) / 16.0f;
    if (sGradDirty || lt.tm_mon != sGradMonth || fabsf(blendQ - sGradBlendQ) > 1e-4f || themeMoved
        || fabsf(mvQ - sGradLastMv) > 1e-4f) {
        renderGradientCache(gw, gh, lt.tm_mon, nightDayBlend);
        sGradDirty = false;
        sGradMonth = lt.tm_mon;
        sGradBlendQ = blendQ;
        sGradLastStr = sThemeStrCur;
        sGradLastR = sThemeCurR; sGradLastG = sThemeCurG; sGradLastB = sThemeCurB;
        sGradLastMv = mvQ;
    }

    // Build the work buffer at full resolution: gradient blit, then additive wave.
    // animateWave only picks the 4 Catmull-Rom keyframe indices + the fractional t
    // and crossfade weight (cheap scalar math); the 16384-vertex interpolation runs
    // in VS_WAVECAP straight from the static keyframe buffer (sWaveSeqVBO). The CPU
    // keyframe copies were freed right after the GPU upload in loadWaveSeq, so there
    // is no per-frame CPU interp and no dynamic VBO re-upload regardless of whether
    // the wave is composited (home / overlay wallpaper) or frozen offscreen (scrim).
    animateWave(dt);
    ps3part::update(dt);
    glBindFramebuffer(GL_FRAMEBUFFER, sWorkFbo);
    discardColorTile();   // TBDR: skip the LOAD of last frame's tile (overwritten next)
    glViewport(0, 0, sWorkW, sWorkH);   // == fw/fh, or half when Wave Half Resolution is on
    glDisable(GL_BLEND);
    glUseProgram(sBlitProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sGradTex);
    glUniform1i(sBlitTex, 0);
    drawFullQuad(sBlitPos, sBlitUV);

    // Lazy rebuild of the 21MB keyframe VBO if it was freed while the overlay was
    // parked behind a game (freeWaveSeq). This point is only reached on a live,
    // UNfrozen frame (the scrim-freeze early-return above bails first), so the
    // one-time reload lands on the real home/wallpaper where the wave is actually
    // drawn - never while parked or while the overlay sits frozen over a game.
    if (sWaveGeoReady && !sSeqReady && sLoadRetry.due(nowMs())) {
        const LoadScope loading;
        loadWaveSeq();
        if (sSeqReady) sLoadRetry.reset(); else sLoadRetry.failed(nowMs());
    }
    const float layoutFit = ps3::LAYOUT_FIT > 0.0f ? ps3::LAYOUT_FIT : 1.0f;
    sWorkFit = layoutFit;

    if (sWaveGeoReady && sSeqReady && sWaveSeqVBO) {
        glUseProgram(sWaveProg);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);      // additive
        glDisable(GL_DEPTH_TEST);
        // GPU Catmull-Rom: point the 4 keyframe attributes (+ keyframe 0 for the
        // loop-seam crossfade) at their slices of the one static keyframe buffer
        // and let VS_WAVECAP interpolate per vertex. Each keyframe is WAVE_NV vec4s
        // laid out contiguously, so vertex i of keyframe k lives at
        // (k*frameBytes + i*16). A base offset of k*frameBytes with stride 16 makes
        // attribute index i resolve to that vertex automatically under
        // glDrawElements - no per-frame CPU work, no dynamic upload.
        const GLintptr frameBytes = (GLintptr)WAVE_NV * 4 * (GLintptr)sizeof(float);
        glBindBuffer(GL_ARRAY_BUFFER, sWaveSeqVBO);
        glEnableVertexAttribArray(sWSeqP0); glVertexAttribPointer(sWSeqP0, 4, GL_FLOAT, GL_FALSE, 16, (const void*)((GLintptr)sSeqIm1 * frameBytes));
        glEnableVertexAttribArray(sWSeqA);  glVertexAttribPointer(sWSeqA,  4, GL_FLOAT, GL_FALSE, 16, (const void*)((GLintptr)sSeqI0  * frameBytes));
        glEnableVertexAttribArray(sWSeqB);  glVertexAttribPointer(sWSeqB,  4, GL_FLOAT, GL_FALSE, 16, (const void*)((GLintptr)sSeqI1  * frameBytes));
        glEnableVertexAttribArray(sWSeqP3); glVertexAttribPointer(sWSeqP3, 4, GL_FLOAT, GL_FALSE, 16, (const void*)((GLintptr)sSeqI2  * frameBytes));
        glEnableVertexAttribArray(sWSeq0);  glVertexAttribPointer(sWSeq0,  4, GL_FLOAT, GL_FALSE, 16, (const void*)0);
        glUniform1f(sWSeqT, sSeqT);
        glUniform1f(sWSeqW, sSeqW);
        glBindBuffer(GL_ARRAY_BUFFER, sWaveAttrVBO);
        if (sWNormal >= 0) { glEnableVertexAttribArray(sWNormal); glVertexAttribPointer(sWNormal, 3, GL_FLOAT, GL_FALSE, 20, (const void*)0); }
        if (sWUV >= 0) { glEnableVertexAttribArray(sWUV); glVertexAttribPointer(sWUV, 2, GL_FLOAT, GL_FALSE, 20, (const void*)12); }
        glUniform1f(sWYFlip, 1.0f);
        // PSP-clock wave surge (spec 5.6): swell the crest amplitude with a half-sine
        // over reveal 0.001..0.40 (peak ~0.20). The web adds 0.26 to the vertical wave
        // velocity; nano's wave is a baked keyframe VBO, so the faithful analog is a
        // 0.26 amplitude swell on uScaleY. Symmetric in reveal -> replays on close.
        float wScaleY = 0.8f;
        if (sClockReveal > 0.001f && sClockReveal < 0.40f) {
            float s = sinf((float)M_PI * fminf(1.0f, sClockReveal / 0.40f));
            wScaleY *= (1.0f + 0.26f * s);
        }
        glUniform1f(sWScaleY, wScaleY);
        glUniform1f(sWScaleX, 1.0f / layoutFit);
        // Music "XMB Waves" morph: the wave LIFTS into the visualizer position
        // (uOffset.y += 0.30*blend) and its emission is boosted (index.html 5544/5592).
        glUniform2f(sWOffset, 0.0f, 0.30f * sMvBlend);
        glUniform1f(sWFade, 1.0f + 0.35f * sMvBlend);
        // Wave base tint: silvery by default, blended toward the user-chosen
        // Colour by the animated strength (web updateWaveTintConstants writes
        // dispTint into the ribbon base-tint constants so the wave + glints pick
        // up the theme colour). Original (strength 0) keeps the tuned silver.
        float wtR = 0.96f, wtG = 0.97f, wtB = 1.00f;
        if (sThemeStrCur > 0.001f) {
            wtR += (sThemeCurR - wtR) * sThemeStrCur;
            wtG += (sThemeCurG - wtG) * sThemeStrCur;
            wtB += (sThemeCurB - wtB) * sThemeStrCur;
        }
        // Music morph: cross-fade the ribbon tint toward magenta (index.html 5572).
        if (sMvBlend > 0.0001f) {
            wtR += (1.00f - wtR) * sMvBlend;
            wtG += (0.52f - wtG) * sMvBlend;
            wtB += (1.00f - wtB) * sMvBlend;
        }
        glUniform3f(sWTint, wtR, wtG, wtB);
        glUniform1f(sWAlpha, 0.15f);
        glUniform1f(sWSilk, 1.0f);
        glUniform1f(sWSpecW, 0.30f);
        glUniform1f(sWSpecExp, 44.8563f);
        glUniform2f(sWYFade, 10.0f, 11.0f);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sWaveIBO);
        if (sWaveEnabled)   // wave off (Theme Settings): leave the work texture as the bare gradient
            glDrawElements(GL_TRIANGLES, sWaveIndexCount, GL_UNSIGNED_SHORT, (const void*)0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    }   // buildFrame: same-frame calls for other displays reuse the work texture

    // Restore the caller's draw target + viewport (always, so subsequent menu
    // draws land on the panel even when we skip the composite below).
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);

    // Overlay path: the work texture is now up to date for glass-icon refraction,
    // but we must NOT paint the wave over the panel (the visible background is the
    // SurfaceFlinger-blurred app). Skip the composite + the panel glitter field.
    if (!compositeToScreen) {
        glDisableVertexAttribArray(sCompPos);
        disableWaveAttribs();
        glActiveTexture(GL_TEXTURE0);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        return;
    }

    // Composite the work buffer to the panel with the exp2 tonemap. The quad
    // covers ps3::gFrame* (letterbox bars stay whatever the caller cleared) and
    // uRotation maps to the physical panel under DRM GL rotation.
    glDisable(GL_BLEND);
    glUseProgram(sCompProg);
    float fx0 = ps3::gFrameX, fy0 = ps3::gFrameY;
    float fx1 = fx0 + ps3::gFrameW, fy1 = fy0 + ps3::gFrameH;
    // device px -> panel NDC (y-down device to y-up NDC)
    float nx0 = fx0 / panelW * 2.0f - 1.0f, nx1 = fx1 / panelW * 2.0f - 1.0f;
    float ny0 = 1.0f - fy0 / panelH * 2.0f, ny1 = 1.0f - fy1 / panelH * 2.0f;
    // The whole picture, or its middle on a second screen narrower than the one it was built for.
    const float layoutFit = ps3::LAYOUT_FIT > 0.0f ? ps3::LAYOUT_FIT : 1.0f;
    const float shown = waverules::shownWidth(layoutFit, sWorkFit);
    // Composite quad lives in a VBO, recomputed only when the frame rect / panel
    // changes (on resize) rather than marshalled as a client-side array every
    // frame. The rotation is a uniform (sCompRot), not baked into the verts.
    static float sCq0 = 2.f, sCq1 = 2.f, sCq2 = 2.f, sCq3 = 2.f, sCq4 = 2.f;
    if (sCompQuadVBO == 0 || nx0 != sCq0 || nx1 != sCq1 || ny0 != sCq2 || ny1 != sCq3 || shown != sCq4) {
        sCq0 = nx0; sCq1 = nx1; sCq2 = ny0; sCq3 = ny1; sCq4 = shown;
        const float u0 = 0.5f - 0.5f * shown, u1 = 0.5f + 0.5f * shown;
        const GLfloat cv[] = {
            nx0, ny1, u0, 0.f,   nx1, ny1, u1, 0.f,   nx1, ny0, u1, 1.f,
            nx0, ny1, u0, 0.f,   nx1, ny0, u1, 1.f,   nx0, ny0, u0, 1.f,
        };
        if (!sCompQuadVBO) glGenBuffers(1, &sCompQuadVBO);
        glBindBuffer(GL_ARRAY_BUFFER, sCompQuadVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(cv), cv, GL_STATIC_DRAW);
    }
    static const GLfloat kIdentity[4] = {1.f, 0.f, 0.f, 1.f};
    const GLfloat* rm = rotMat2 ? rotMat2 : kIdentity;
    glUniformMatrix2fv(sCompRot, 1, GL_FALSE, rm);
    glUniform1f(sCompExposure, 1.05f);
    glUniform1f(sCompWhite, 0.899181f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sWorkTex);
    glUniform1i(sCompTex, 0);
    glBindBuffer(GL_ARRAY_BUFFER, sCompQuadVBO);
    glVertexAttribPointer(sCompPos, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)0);
    glEnableVertexAttribArray(sCompPos);
    glVertexAttribPointer(sCompUV, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          (const void*)(2 * sizeof(GLfloat)));
    glEnableVertexAttribArray(sCompUV);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // Leave no enabled client/VBO attrib arrays behind for the menu pass.
    glDisableVertexAttribArray(sCompPos);
    glDisableVertexAttribArray(sCompUV);
    disableWaveAttribs();
    glActiveTexture(GL_TEXTURE0);

    // Firmware glitter field: additive point-sprite glints drawn to the PANEL
    // AFTER the composite (so the faint HDR glints survive the tonemap, matching
    // the web). The work-space position uses the same scaleX/yFlip as the wave
    // and is mapped into the frame rect (nx0,ny1,nx1,ny0) and rotated by rm (DRM
    // rotation) - correct on every orientation. NOTE: scaleY is 1.0 here, NOT the
    // wave's 0.8: the web applies no Y-scale to particles (their cloud Y is
    // authored to land on the crest directly), so re-applying the wave's 0.8
    // double-compresses the band toward centre and lifts it off the wave.
    // ps3part restores the standard blend when done.
    if (sParticlesEnabled && sWaveEnabled) {   // glitter belongs to the wave: hidden when the wave is off
        const float frameNdc[4] = { nx0, ny1, nx1, ny0 };
        // Music "XMB Waves" morph: the doubled particle pool fades in with the blend.
        ps3part::setMusicVisBlend(sMvBlend);
        ps3part::render(1.0f / layoutFit, 1.0f, 1.0f, (float)fh, nightDayBlend,
                        (float)(sSeqElapsed * 0.4), frameNdc, rm);
    }

    // Restore the standard alpha blend the menu/UI pass relies on (we used
    // additive for the wave and disabled blend for the composite).
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace ps3bg
} // namespace android
