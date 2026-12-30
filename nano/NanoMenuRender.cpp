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

// Rendering primitives and the main frame composer. Contains:
//   - PNG decode + icon texture loading (file + embedded fallbacks)
//   - drawIcon / drawQuad
//   - FreeType font init + glyph atlas caching
//   - measureText / drawText (batched, rotation-aware)
//   - setupSecondaryEglSurfaces (post-boot wallpaper surfaces)
//   - render() — per-frame orchestrator (XMB, text menu,
//     brightness/volume HUDs, DRM/HWC present, secondary EGL swap)
//
// Extracted from NanoMenu.cpp — behavior unchanged.

#define LOG_TAG "GammaOSNano"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <setjmp.h>
#include <sys/ioctl.h>   // the parked touchscreen's EVIOCG* (parity-13)
#include <unistd.h>
#include <vector>
#include <thread>   // render-thread watchdog
#include <string>

#include <android-base/properties.h>
#include <cutils/properties.h>
#include <linux/input.h>   // BTN_* for the touch button zones
#include <sys/system_properties.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <system/thread_defs.h>
// __system_property_serial is exported by libc (libc.map.txt) but declared only in
// the internal <sys/_system_properties.h>; forward-declare it so the per-frame
// property readers can detect a change via the serial (a cheap pointer-deref)
// instead of a full name lookup every frame. Mirrors the declaration NanoMenu.cpp
// already carries. prop_info comes from <sys/system_properties.h> above.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);
// The global serial (libc.map.txt; the internal header too, as nano_rescue.cpp includes it):
// hudShownTick reads the HUD keys only when it moved (parity-08, Linux only).
extern "C" uint32_t __system_property_area_serial(void);
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>       // systemTime()

#include <gui/DisplayCaptureArgs.h>
#include <gui/SyncScreenCaptureListener.h>
#include <ui/GraphicBuffer.h>
#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <ui/LayerStack.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>
#include <ui/StaticDisplayInfo.h>

#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <png.h>

#include "NanoMenu.h"
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoCjkFace.h"   // the CJK file's face for a language (host-tested)
#include "NanoFontSet.h"    // the fonts beyond the Latin ones, read when a text needs them (host-tested)
#include "NanoLocaleCode.h"
#include "NanoRowFit.h"    // rowfit::shrink: a hint line no wider than the screen
#include "NanoTextDirection.h"   // textForDisplay's cache per reading direction
#include "NanoEffectSteps.h"  // how far the particle wallpapers move in a frame (host-tested)
#include "NanoStartupWork.h"  // icons shrunk and files parsed by the startup worker (host-tested)
#include "NanoGlyphPack.h"    // glyph atlas packing, raster size and pixel snapping (host-tested)
#include "NanoThaiMarks.h"    // where a Thai tone mark goes over a vowel (host-tested)
#include "NanoPlatform.h"  // nanoplat::get().boot: startupPreloadStart's settings check
#include "NanoMenuStrings.h"  // NanoLocale / LocaleInfo / nanoGetLocaleInfo (DSi language picker)
#include "NanoMenuDrm.h"
#include "NanoDrmRing.h"   // where the ring starts after the first picture (host-tested)
#include "NanoDisplayTargetSf.h"
#include "NanoMenuShaders.h"
#include "NanoOverlayRaise.h"
#include "platform/seams/Hud.h"          // the bar over a game (parity-08)
#include "platform/seams/OverlayLayer.h"   // the overlay layer: present, show, hide, crop (CU-OVERLAY-SEAM)
#include "platform/seams/TouchViz.h"   // who draws Show Touches / Pointer Location (parity-13)
#include "platform/seams/Panels.h"   // how many built-in panels, where the platform knows (CU-DUAL-PANEL-2)
#include "platform/seams/Programs.h"   // whether programsTick has anything to do
#include "platform/seams/SecondScreen.h"   // Dual Screen's second screen where the platform lights it (CU-DUAL-9)
#include "NanoMenuPS3.h"
#include "NanoWaveRules.h"   // whether Minima covers the wave
#include "NanoMenuPS3Bg.h"
#include "NanoMenuSbIcons.h"   // embedded status-bar glyph PNGs (framework SystemUI vectors)
#include "xmb_icons.h"

namespace android {

using ui::DisplayMode;

// A property's number, or def for text that is none. "nan" is told by its first letter: -ffast-math
// folds a NaN check away.
static float numberOr(const char* s, float def) {
    return (*s >= '0' && *s <= '9') || *s == '.' ? (float)atof(s) : def;
}

// Alpha for the SECONDARY (bottom) panel clear. In an in-game overlay (an app is running,
// no overlay wallpaper) the primary panel clears to a BLACK scrim baked into the alpha
// (persist.gammaos.nano.overlay.dim, default 0.90) so SurfaceFlinger shows the live app at
// (1-dim) through the translucent layer. The secondary panel must use the SAME scrim alpha,
// otherwise it clears to opaque black and hides the app instead of dimming it (the DSi and
// Minima bottom panels rely on this clear for their in-game scrim). Opaque (1.0) at the home
// or over an overlay wallpaper.
static float nanoSecondaryClearAlpha(bool overlayMode, bool overlayWallpaper) {
    if (!overlayMode || overlayWallpaper) return 1.0f;
    static float sSecDim = -1.0f;
    if (sSecDim < 0.0f) {
        char d[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.overlay.dim", d, "0.90");
        sSecDim = numberOr(d, 0.9f);
        if (sSecDim < 0.0f) sSecDim = 0.0f;
        if (sSecDim > 1.0f) sSecDim = 1.0f;
    }
    return sSecDim;
}

// ---------------------------------------------------------------------------
// Icon texture rendering (monochrome 32x32 icons, tinted at draw time)
// ---------------------------------------------------------------------------

// Map system index to RetroArch XMB monochrome icon filename
// Order MUST match kXmbSystemDefs (in NanoMenuXmb.cpp): NES,SNES,GB,GBC,GBA,N64,NDS,GEN,SMS,GG,PSX,PSP,DC,NGP,P8,history,<game slot has no file>,setting
static const char* kIconPngNames[21] = {
    "Nintendo - Nintendo Entertainment System.png",       // 0: NES
    "Nintendo - Super Nintendo Entertainment System.png", // 1: SNES
    "Nintendo - Game Boy.png",                            // 2: GB
    "Nintendo - Game Boy Color.png",                      // 3: GBC
    "Nintendo - Game Boy Advance.png",                    // 4: GBA
    "Nintendo - Nintendo 64.png",                         // 5: N64
    "Nintendo - Nintendo DS.png",                         // 6: NDS
    "Sega - Mega Drive - Genesis.png",                    // 7: Genesis
    "Sega - Master System - Mark III.png",                // 8: Master System
    "Sega - Game Gear.png",                               // 9: Game Gear
    "Sony - PlayStation.png",                             // 10: PSX
    "Sony - PlayStation Portable.png",                    // 11: PSP
    "Sega - Dreamcast.png",                               // 12: Dreamcast
    "SNK - Neo Geo Pocket Color.png",                     // 13: NGP
    "PICO-8.png",                                         // 14: PICO-8
    "history.png",                                        // 15: Recently Played
    nullptr,                                              // 16: generic game cartridge (embedded only)
    "setting.png",                                        // 17: Settings column
    nullptr,                                              // 18: Applications app-grid (embedded only)
    nullptr,                                              // 19: Applications 4-square grid (embedded only)
    nullptr,                                              // 20: Pinned Apps push-pin (embedded only)
};

static const char* kIconPngDir = "/data/system/nano_icons";

// Decode PNG pixel data from any source.
// If monoWhite is true, forces RGB to white and uses alpha for shape (monochrome icons).
// If monoWhite is false, preserves original RGBA colors (colored icons like PICO-8).
static bool decodePngToRGBA(png_structp png, png_infop info,
                            int* outW, int* outH, std::vector<uint8_t>* outPixels,
                            bool monoWhite = true) {
    int width = png_get_image_width(png, info);
    int height = png_get_image_height(png, info);
    if (width > 4096 || height > 4096) return false;   // 64 MB as RGBA; icons are far smaller
    png_byte colorType = png_get_color_type(png, info);
    png_byte bitDepth = png_get_bit_depth(png, info);

    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (bitDepth == 16) png_set_strip_16(png);
    bool hasTrns = png_get_valid(png, info, PNG_INFO_tRNS) != 0;
    if (hasTrns) png_set_tRNS_to_alpha(png);
    bool hasAlpha = (colorType & PNG_COLOR_MASK_ALPHA) || hasTrns;
    if (!hasAlpha) png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);

    outPixels->resize(width * height * 4);
    std::vector<png_bytep> rows(height);
    for (int y = 0; y < height; y++)
        rows[y] = outPixels->data() + y * width * 4;
    png_read_image(png, rows.data());

    if (monoWhite) {
        // White + alpha: preserve alpha, set RGB=255
        for (int p = 0; p < width * height; p++) {
            (*outPixels)[p * 4 + 0] = 255;
            (*outPixels)[p * 4 + 1] = 255;
            (*outPixels)[p * 4 + 2] = 255;
        }
    }
    *outW = width;
    *outH = height;
    return true;
}

// Upload decoded RGBA pixels as a GL texture with mipmaps. When maxSize > 0 and
// the source exceeds it, the image is box-downscaled to fit maxSize first (the
// caller sizes maxSize from the panel resolution via ps3::iconTexCap, so the
// texture is right-sized per screen with no perceptible quality loss).
static GLuint createIconTexture(const uint8_t* pixels, int width, int height,
                                int maxSize = 0) {
    std::vector<uint8_t> scaled;
    if (startupwork::shrinkIcon(pixels, width, height, maxSize, &scaled, &width, &height)) pixels = scaled.data();
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    return tex;
}

// Decode a PNG file to RGBA (no GL; safe off the render thread). Returns true on success.
static bool decodePngFile(const char* path, bool monoWhite, int* outW, int* outH,
                          std::vector<uint8_t>* outPixels) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return false;

    png_byte header[8];
    if (fread(header, 1, 8, fp) != 8 || png_sig_cmp(header, 0, 8)) {
        fclose(fp);
        return false;
    }

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) { fclose(fp); return false; }
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); fclose(fp); return false; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        fclose(fp);
        return false;
    }

    png_init_io(png, fp);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);

    if (!decodePngToRGBA(png, info, outW, outH, outPixels, monoWhite)) {
        png_destroy_read_struct(&png, &info, nullptr);
        fclose(fp);
        return false;
    }
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(fp);
    return true;
}

// Load a PNG as RGBA texture from file. Returns true on success.
static bool loadPngAsAlphaTexture(const char* path, GLuint* outTex, bool monoWhite = true,
                                  int maxSize = 0) {
    int width, height;
    std::vector<uint8_t> pixels;
    if (!decodePngFile(path, monoWhite, &width, &height, &pixels)) return false;

    *outTex = createIconTexture(pixels.data(), width, height, maxSize);
    ALOGD("NanoMenu: loaded PNG icon %s (%dx%d, %s)", path, width, height,
          monoWhite ? "mono" : "color");
    return true;
}

// Memory read callback for libpng
struct MemPngState { const uint8_t* data; size_t offset; size_t size; };
static void pngReadFromMemory(png_structp png, png_bytep out, png_size_t count) {
    MemPngState* state = (MemPngState*)png_get_io_ptr(png);
    if (state->offset + count > state->size) {
        png_error(png, "read past end");
        return;
    }
    memcpy(out, state->data + state->offset, count);
    state->offset += count;
}

// Decode an in-memory PNG to RGBA (no GL; safe off the render thread). Returns true on success.
static bool decodePngMemory(const uint8_t* pngData, int pngSize, bool monoWhite, int* outW,
                            int* outH, std::vector<uint8_t>* outPixels) {
    if (pngSize < 8 || png_sig_cmp(pngData, 0, 8)) return false;

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); return false; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }

    MemPngState memState = { pngData, 8, (size_t)pngSize };
    png_set_read_fn(png, &memState, pngReadFromMemory);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);

    if (!decodePngToRGBA(png, info, outW, outH, outPixels, monoWhite)) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

// Load a PNG from in-memory data as texture. Returns true on success.
// If monoWhite is false, preserves original colors (for colored icons like PICO-8).
static bool loadPngFromMemory(const uint8_t* pngData, int pngSize, GLuint* outTex,
                              bool monoWhite = true, int maxSize = 0) {
    int width, height;
    std::vector<uint8_t> pixels;
    if (!decodePngMemory(pngData, pngSize, monoWhite, &width, &height, &pixels)) return false;

    *outTex = createIconTexture(pixels.data(), width, height, maxSize);
    ALOGD("NanoMenu: loaded embedded PNG icon (%dx%d, %s)", width, height,
          monoWhite ? "mono" : "color");
    return true;
}

GLuint NanoMenu::overlayCaptureInProcess(int* outW, int* outH) {
    const std::vector<PhysicalDisplayId> ids =
            SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.empty()) return 0;
    // The display the overlay is on (followDisplay0: a monitor while one is the screen).
    followDisplay0();
    DisplayId did = ids.front();
    for (const PhysicalDisplayId& pid : ids)
        if (SurfaceComposerClient::getPhysicalDisplayToken(pid) == mDisplayToken) { did = pid; break; }

    gui::CaptureArgs args;
    sp<SyncScreenCaptureListener> listener = new SyncScreenCaptureListener();
    if (ScreenshotClient::captureDisplay(did, args, listener) != NO_ERROR)
        return 0;
    ScreenCaptureResults res = listener->waitForResults();
    if (!res.fenceResult.ok() || res.buffer == nullptr) return 0;

    sp<GraphicBuffer> buf = res.buffer;
    void* base = nullptr;
    if (buf->lock(GraphicBuffer::USAGE_SW_READ_OFTEN, &base) != NO_ERROR || !base)
        return 0;
    const int w = (int)buf->getWidth();
    const int h = (int)buf->getHeight();
    const int stride = (int)buf->getStride();

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (stride == w) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, base);
    } else {
        // GLES2 has no GL_UNPACK_ROW_LENGTH; repack rows tightly.
        std::vector<uint8_t> tight((size_t)w * h * 4);
        const uint8_t* src = (const uint8_t*)base;
        for (int y = 0; y < h; y++)
            memcpy(&tight[(size_t)y * w * 4], src + (size_t)y * stride * 4, (size_t)w * 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, tight.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    buf->unlock();
    if (outW) *outW = w;
    if (outH) *outH = h;
    return tex;
}

void NanoMenu::overlayCaptureBackground() {
    // Snapshot the current screen (the just-frozen foreground app) so the opaque
    // overlay can show a static, blurred+tinted backdrop of it (task-switcher
    // model) at 60fps - rather than per-frame compositing the live app. We use
    // the screencap binary via SurfaceFlinger (binder works from nano); the
    // overlay layer is still hidden at this point, so the capture is the app.
    // Fast path: in-process SurfaceFlinger capture (~50ms, no process spawn).
    int capW = mWidth, capH = mHeight;
    GLuint rawTex = overlayCaptureInProcess(&capW, &capH);
    if (rawTex == 0) {
        // Fallback: spawn the screencap binary (~1s) + PNG load.
        const char* path = "/data/local/tmp/nano_overlay_bg.png";
        unlink(path);
        int rc = system("screencap -p /data/local/tmp/nano_overlay_bg.png 2>/dev/null");
        if (!loadPngAsAlphaTexture(path, &rawTex, /*monoWhite=*/false)) {
            ALOGW("overlay: capture failed (in-process + screencap rc=%d) - bg black", rc);
            if (mOverlayBgTex) { glDeleteTextures(1, &mOverlayBgTex); mOverlayBgTex = 0; }
            return;
        }
        capW = mWidth; capH = mHeight;
        ALOGI("overlay: used screencap fallback");
    } else {
        ALOGI("overlay: in-process capture %dx%d", capW, capH);
    }

    // Blur the sharp snapshot ONCE through the dual-Kawase chain, then bake the
    // upscaled result into an owned full-res texture (mOverlayBgTex). render()
    // then just draws that texture every frame (no per-frame blur -> 60fps).
    glBindTexture(GL_TEXTURE_2D, rawTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Heavy blur - baked once so cost is irrelevant: 4 downsample levels (1/16
    // res) + 4 separable Gaussian iterations for a strong frosted backdrop.
    blurGlassChain(rawTex, capW, capH, 4, 4);

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevVp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, prevVp);
    if (mOverlayBgTex == 0) glGenTextures(1, &mOverlayBgTex);
    glBindTexture(GL_TEXTURE_2D, mOverlayBgTex);
    // RGB565 (16-bit) rather than RGBA8888: the baked backdrop is opaque and
    // heavily blurred, so 16-bit colour is visually identical while halving this
    // full-screen texture (e.g. 1024x768: 3MB -> 1.5MB). Fall back to RGBA8888 if
    // the driver cannot render 565 to an FBO colour attachment.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, mWidth, mHeight, 0,
                 GL_RGB, GL_UNSIGNED_SHORT_5_6_5, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, mOverlayBgTex, 0);
    GLenum fbStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fbStatus != GL_FRAMEBUFFER_COMPLETE) {
        // 565 not colour-renderable on this GPU: retry the proven RGBA8888 path
        // before giving up, so the backdrop still bakes (just at 32-bit).
        glBindTexture(GL_TEXTURE_2D, mOverlayBgTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mWidth, mHeight, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, mOverlayBgTex, 0);
        fbStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    }
    if (fbStatus != GL_FRAMEBUFFER_COMPLETE) {
        // GL_RGBA is not guaranteed colour-renderable on every GLES2 GPU. If the
        // attachment is incomplete, baking would silently no-op (leaving a black
        // backdrop and a fake-success diagnostic), so bail cleanly: drop the bg
        // texture (render() then falls back to a flat dark scrim) and restore
        // state. Better a clean dark backdrop than a black one with a false log.
        ALOGW("overlay: bake FBO incomplete (0x%x) - dropping bg texture", fbStatus);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &rawTex);
        if (mOverlayBgTex) { glDeleteTextures(1, &mOverlayBgTex); mOverlayBgTex = 0; }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        return;
    }
    glViewport(0, 0, mWidth, mHeight);
    glDisable(GL_BLEND);
    // The bake runs from overlayShow, which fires BEFORE any render() frame of
    // the (previously hidden) overlay - so uploadRotationMatrices() has not run
    // yet and mTextProgram's uRotation is still the zero matrix, which collapses
    // drawIconTex to nothing (the baked texture came out black). Set identity
    // rotation explicitly here (overlay SF mode has no panel rotation anyway).
    {
        static const GLfloat kIdentity2[4] = {1.0f, 0.0f, 0.0f, 1.0f};
        glUseProgram(mTextProgram);
        if (mTextLocRotation >= 0)
            glUniformMatrix2fv(mTextLocRotation, 1, GL_FALSE, kIdentity2);
    }
    if (mGlassBlurTex)
        drawIconTex(mGlassBlurTex, 0.0f, 0.0f, (float)mWidth, (float)mHeight,
                    1.0f, 1.0f, 1.0f, 1.0f);
    // Diagnostic: read back the centre of the baked texture so we can tell from
    // logcat whether the bake produced real (blurred) content or black, since
    // the opaque overlay layer cannot be seen via screencap.
    {
        uint8_t c[4] = {0, 0, 0, 0};
        glReadPixels(mWidth / 2, mHeight / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
        ALOGI("overlay: baked centre pixel RGBA=%d,%d,%d,%d (mGlassBlurTex=%u)",
              c[0], c[1], c[2], c[3], mGlassBlurTex);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &rawTex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    ALOGI("overlay: captured + baked blurred background -> tex %u (%dx%d)",
          mOverlayBgTex, mWidth, mHeight);
}

// Nano's fonts as openFontFaces leaves them, by their place in mFtFaces.
struct MenuFonts {
    FT_Library lib = nullptr;
    std::vector<FT_Face> faces;                                    // nullptr: the set's
    std::vector<std::shared_ptr<const std::vector<uint8_t>>> bytes;   // the files of those that are open
    std::vector<int> inSet;                                        // the font's number in the set, or -1
    std::vector<char> pictures;                                    // an emoji font
    std::vector<std::pair<std::string, std::shared_ptr<const std::vector<uint8_t>>>> files;   // bytes, by their path
    std::shared_ptr<nanofont::FontSet> set;
    int cjk = -1, nds = -1, esdeDefault = -1;
};
static void openFontFaces(MenuFonts* fonts, size_t maxFaces);

// What the startup worker produced. The worker writes it only before join(); the render thread
// reads it only after, so nothing in it is shared while both run.
struct NanoMenu::StartupPreload {
    std::thread worker;
    bool joined = false;
    int64_t startMs = 0;
    int64_t workerMs = 0;
    // Font faces, opened in initFonts' order on the worker's own FT_Library (fontsOk). Skipped when
    // the persist props were not loaded yet (persist.gammaos.nano.font): initFonts opens them then.
    bool fontsOk = false;
    MenuFonts fonts;
    // The 21 menu icons decoded to RGBA; initIconTextures uploads them. Once the screen's size is
    // known (startupPreloadSize) the worker also shrinks them to shrunkTo as createIconTexture would:
    // most of the 0.09 s they took the render thread on the RG ARC-D (BOOT-1500).
    startupwork::Later iconCap;
    int shrunkTo = 0;
    struct Icon {
        bool ok = false, fromFile = false;
        std::string path;
        int w = 0, h = 0;
        std::vector<uint8_t> px;
        int smallW = 0, smallH = 0;   // the shrunk copy, when it needed one
        std::vector<uint8_t> small;
    };
    Icon icons[21];

    ~StartupPreload() {
        iconCap.giveUp();   // a start that failed before the size was known
        if (worker.joinable()) worker.join();
        if (fonts.lib) {   // never adopted (initFonts did not run)
            for (FT_Face f : fonts.faces) if (f) FT_Done_Face(f);
            FT_Done_FreeType(fonts.lib);
        }
    }
};

// Started at the top of readyToRun, before EGL. Reads files only: no GL, no NanoMenu member.
void NanoMenu::startupPreloadStart() {
    auto pre = std::make_shared<StartupPreload>();
    pre->startMs = (int64_t)uptimeMillis();
    const bool fonts = nanoplat::get().boot->savedSettingsLoaded();
    // The overlay's process stays resident and seldom needs the catalogue: it parses it when it does.
    const std::function<void()> catalogAhead = mOverlayMode ? std::function<void()>() : emuCatalogAhead();
    StartupPreload* p = pre.get();
    pre->worker = std::thread([p, fonts, catalogAhead] {
        pthread_setname_np(pthread_self(), "nano-preload");
        setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_NORMAL);   // not the display priority it inherits
        if (fonts && FT_Init_FreeType(&p->fonts.lib) == 0) {
            openFontFaces(&p->fonts, MAX_FT_FACES);
            p->fontsOk = true;
        } else {
            p->fonts.lib = nullptr;
        }
        for (int i = 0; i < 21; i++) {
            StartupPreload::Icon& ic = p->icons[i];
            const bool mono = (i != 14);
            if (kIconPngNames[i]) {
                ic.path = std::string(kIconPngDir) + "/" + kIconPngNames[i];
                if (decodePngFile(ic.path.c_str(), mono, &ic.w, &ic.h, &ic.px)) {
                    ic.ok = ic.fromFile = true;
                    continue;
                }
            }
            ic.px.clear();
            ic.ok = decodePngMemory(kEmbeddedIcons[i].data, kEmbeddedIcons[i].size, mono, &ic.w, &ic.h,
                                    &ic.px);
        }
        p->workerMs = (int64_t)uptimeMillis() - p->startMs;
        ALOGI("startup preload: worker done in %lld ms (fonts %s, %d faces; icons decoded)",
              (long long)p->workerMs, p->fontsOk ? "opened" : "left to initFonts", (int)p->fonts.faces.size());
        // initXmbSystems parses these on the render thread; reading them here brings them into the
        // page cache first. Its own thread, so the render thread's join does not wait for it.
        std::thread([catalogAhead] {
            pthread_setname_np(pthread_self(), "nano-prefetch");
            setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_BACKGROUND);
            std::vector<std::string> files = {"/data/system/nano_systems.json"};
            if (DIR* d = opendir("/data/system/nano_xmb_cache")) {
                while (struct dirent* e = readdir(d)) {
                    const size_t n = strlen(e->d_name);
                    if (n > 5 && strcmp(e->d_name + n - 5, ".list") == 0)
                        files.push_back(std::string("/data/system/nano_xmb_cache/") + e->d_name);
                }
                closedir(d);
            }
            // The players' catalogue (loadEmuCatalog): 112 ms from the RG ARC-D's card, 27 ms once read.
            // Parsed here, or only read where nobody asked for more.
            if (!catalogAhead)
                for (auto& f : emuCatalogFiles()) files.push_back(std::move(f));
            startupwork::readAhead(files, SIZE_MAX);
            if (catalogAhead) {
                setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_NORMAL);   // the render thread may wait for one file
                catalogAhead();
                setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_BACKGROUND);
                // The gamelists on the games' card (esdeStoreLoadFlags), if it is in by now: the render thread
                // waited an estimated 0.16 s of the RG ARC-D's start for them and the folders (BOOT-1S). Of
                // more than 16 MB the rest is read as it is parsed.
                if (esdeStoreMode())
                    startupwork::readAhead(startupwork::gamelistFiles(esdeDataDir()), 16 << 20);
            }
        }).detach();
        if (const int cap = p->iconCap.wait()) {
            for (StartupPreload::Icon& ic : p->icons)
                if (ic.ok) startupwork::shrinkIcon(ic.px.data(), ic.w, ic.h, cap, &ic.small, &ic.smallW, &ic.smallH);
            p->shrunkTo = cap;
        }
    });
    mStartupPreload = pre;
    ALOGI("startup preload: worker started (fonts=%d)", fonts ? 1 : 0);
}

// readyToRun, once mWidth and mHeight are the lit screen's. A start that never comes here (through
// SurfaceFlinger, whose size comes late) leaves the icons to initIconTextures.
void NanoMenu::startupPreloadSize() {
    if (mStartupPreload)
        mStartupPreload->iconCap.set(ps3::iconTexCap(mWidth, mHeight, ps3::ITEM_ICON_SIZE, 256));
}

// The render thread's first use of the startup work: wait for the worker once.
NanoMenu::StartupPreload* NanoMenu::startupPreloadJoin() {
    StartupPreload* p = mStartupPreload.get();
    if (!p) return nullptr;
    if (!p->joined) {
        const int64_t t0 = (int64_t)uptimeMillis();
        p->iconCap.giveUp();   // without a size by now it does not wait for one
        if (p->worker.joinable()) p->worker.join();
        p->joined = true;
        const int64_t waited = (int64_t)uptimeMillis() - t0;
        ALOGI("startup preload: overlap %lld ms (render thread reached fonts %lld ms after the worker "
              "started, waited %lld ms; worker %lld ms)",
              (long long)std::min(p->workerMs, t0 - p->startMs), (long long)(t0 - p->startMs),
              (long long)waited, (long long)p->workerMs);
    }
    return p;
}

void NanoMenu::initIconTextures() {
    // Right-size the console icons to this panel: they are drawn at ITEM_ICON_SIZE
    // virtual px, so a 256 source is oversized on a small panel. iconTexCap keeps
    // them crisp on high-DPI screens (returns up to the full source there). Taken now: a second
    // panel's pass draws with another size.
    const int iconCap = ps3::iconTexCap(mWidth, mHeight, ps3::ITEM_ICON_SIZE, 256);
    mIconTextures.late.start(21, [this, iconCap](size_t i) {
        mIconTextures.made[i] = makeIconTexture((int)i, iconCap);
    });
}

// One menu icon as a texture (0: none could be read): the startup worker's pixels, else from its file.
GLuint NanoMenu::makeIconTexture(int i, int iconCap) {
    const bool mono = (i != 14); // PICO-8 (index 14) keeps its original colors
    GLuint tex = 0;
    if (StartupPreload* pre = startupPreloadJoin()) {
        StartupPreload::Icon& ic = pre->icons[i];
        if (ic.ok) {
            // The worker's copy when it is this size's; the same pixels either way.
            const bool ready = pre->shrunkTo == iconCap && !ic.small.empty();
            tex = ready ? createIconTexture(ic.small.data(), ic.smallW, ic.smallH, iconCap)
                        : createIconTexture(ic.px.data(), ic.w, ic.h, iconCap);
            ALOGD("NanoMenu: loaded %s PNG icon %s (%dx%d, %s)", ic.fromFile ? "file" : "embedded",
                  ic.fromFile ? ic.path.c_str() : std::to_string(i).c_str(), ic.w, ic.h, mono ? "mono" : "color");
            std::vector<uint8_t>().swap(ic.px);
            std::vector<uint8_t>().swap(ic.small);
            return tex;
        }
    } else {
        // Try loading high-res PNG from on-device RetroArch assets, then the embedded 256x256 PNG data
        const char* fname = kIconPngNames[i];
        if (fname && loadPngAsAlphaTexture((std::string(kIconPngDir) + "/" + fname).c_str(), &tex, mono, iconCap))
            return tex;
        if (loadPngFromMemory(kEmbeddedIcons[i].data, kEmbeddedIcons[i].size, &tex, mono, iconCap)) return tex;
    }
    ALOGE("NanoMenu: failed to load icon %d from file or embedded data", i);
    return 0;
}

void NanoMenu::drawIcon(int iconIdx, float x, float y, float size,
                        float r, float g, float b, float a) {
    if (iconIdx < 0 || iconIdx >= 21 || mIconTextures[iconIdx] == 0) return;

    float x0 = (x / mWidth) * 2.0f - 1.0f;
    float y0 = 1.0f - ((y + size) / mHeight) * 2.0f;
    float x1 = ((x + size) / mWidth) * 2.0f - 1.0f;
    float y1 = 1.0f - (y / mHeight) * 2.0f;

    GLfloat verts[] = { x0,y0, x1,y0, x1,y1, x1,y1, x0,y1, x0,y0 };
    GLfloat uvs[]   = { 0,1, 1,1, 1,0, 1,0, 0,0, 0,1 };
    GLfloat colors[6 * 4];
    for (int i = 0; i < 6; i++) {
        colors[i*4+0] = r; colors[i*4+1] = g;
        colors[i*4+2] = b; colors[i*4+3] = a;
    }

    glUseProgram(mTextProgram); // reuse text shader (texture * vertex color)
    if (mTextLocSharp >= 0) glUniform1f(mTextLocSharp, 0.0f);   // icons: no glyph edge-sharpen
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mIconTextures[iconIdx]);
    glUniform1i(mTextLocTexture, 0);
    // Unbind any VBO (see drawText) so the client pointers below are
    // read correctly.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(mTextLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mTextLocPosition);
    glVertexAttribPointer(mTextLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, uvs);
    glEnableVertexAttribArray(mTextLocTexCoord);
    glVertexAttribPointer(mTextLocColor, 4, GL_FLOAT, GL_FALSE, 0, colors);
    glEnableVertexAttribArray(mTextLocColor);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(mTextLocPosition);
    glDisableVertexAttribArray(mTextLocTexCoord);
    glDisableVertexAttribArray(mTextLocColor);
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

// Enable alpha blending for UI chrome. In the translucent overlay (SF) mode use
// a SEPARATE alpha term so the framebuffer alpha accumulates straight toward 1
// for opaque chrome - plain GL_SRC_ALPHA under-accumulates the alpha channel
// (dst_a = a*a + ...), so SurfaceFlinger composites the live app through "white"
// text/icons. The home DRM path is unaffected (no SF compositing of alpha).
void NanoMenu::setUiBlend() {
    glEnable(GL_BLEND);
    if (mOverlayMode) {
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ONE,       GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}

// ---------------------------------------------------------------------------
// Flat-colour batch (see beginSolidBatch in the header). While mSolidBatchActive
// is set, drawQuad/drawTriangle append their NDC vertices + a per-vertex colour
// here instead of issuing one glDrawArrays each. flushSolidBatch submits the lot
// through mParticleProgram (per-vertex colour, same uRotation as mShaderProgram,
// uploaded once per frame). Same vertices, same submission order, same blend, so
// the composited result is byte-identical to the immediate path.
static const int SOLID_BATCH_MAX_VERTS = 8192;
static GLfloat sSolidPos[SOLID_BATCH_MAX_VERTS * 2];
static GLfloat sSolidCol[SOLID_BATCH_MAX_VERTS * 4];
static int     sSolidN = 0;

static inline void solidPush(float nx, float ny, float r, float g, float b, float a) {
    int p = sSolidN * 2, c = sSolidN * 4;
    sSolidPos[p] = nx; sSolidPos[p + 1] = ny;
    sSolidCol[c] = r; sSolidCol[c + 1] = g; sSolidCol[c + 2] = b; sSolidCol[c + 3] = a;
    sSolidN++;
}

void NanoMenu::flushSolidBatch() {
    if (sSolidN <= 0) return;
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(mParticleProgram);   // gl_FragColor = vColor, uRotation set per frame
    glVertexAttribPointer(mParticleLocPosition, 2, GL_FLOAT, GL_FALSE, 0, sSolidPos);
    glEnableVertexAttribArray(mParticleLocPosition);
    glVertexAttribPointer(mParticleLocColor, 4, GL_FLOAT, GL_FALSE, 0, sSolidCol);
    glEnableVertexAttribArray(mParticleLocColor);
    glDrawArrays(GL_TRIANGLES, 0, sSolidN);
    glDisableVertexAttribArray(mParticleLocPosition);
    glDisableVertexAttribArray(mParticleLocColor);
    sSolidN = 0;
}

void NanoMenu::beginSolidBatch() {
    needProgram(kParticleProgram);
    flushSolidBatch();
    sSolidN = 0;
    // Only batch if the per-vertex-colour program exists. This guarantees
    // drawQuad/drawTriangle fall back to their immediate path rather than the
    // clock silently vanishing if the program ever fails to compile.
    mSolidBatchActive = (mParticleProgram != 0 && mParticleLocPosition >= 0 && mParticleLocColor >= 0);
}
void NanoMenu::endSolidBatch()   { flushSolidBatch(); mSolidBatchActive = false; }

void NanoMenu::drawQuad(float x, float y, float w, float h,
                         float r, float g, float b, float a) {
    float x0 = (x / mWidth) * 2.0f - 1.0f;
    float y0 = 1.0f - ((y + h) / mHeight) * 2.0f;
    float x1 = ((x + w) / mWidth) * 2.0f - 1.0f;
    float y1 = 1.0f - (y / mHeight) * 2.0f;
    if (mSolidBatchActive) {
        // Same 6-vertex order as the immediate verts[] below (BL,BR,TR,TR,TL,BL).
        if (sSolidN + 6 > SOLID_BATCH_MAX_VERTS) flushSolidBatch();
        solidPush(x0, y0, r, g, b, a); solidPush(x1, y0, r, g, b, a); solidPush(x1, y1, r, g, b, a);
        solidPush(x1, y1, r, g, b, a); solidPush(x0, y1, r, g, b, a); solidPush(x0, y0, r, g, b, a);
        return;
    }
    GLfloat verts[] = { x0,y0, x1,y0, x1,y1, x1,y1, x0,y1, x0,y0 };
    // Unbind any VBO so the glVertexAttribPointer below is treated as a
    // client memory pointer; without this, the client pointer `verts` gets
    // interpreted as a byte offset into the bound VBO and renders garbage.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(mShaderProgram);
    glUniform4f(mLocColor, r, g, b, a);
    glVertexAttribPointer(mLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mLocPosition);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(mLocPosition);
}

// Rounded-rect with a fragment-shader SDF (crisp corners at any scale). Vertex
// order matches drawQuad: BL, BR, TR, TR, TL, BL; aLocal is the centered pixel
// coordinate so the SDF abs() handles all four corners symmetrically.
void NanoMenu::drawRoundedRect(float x, float y, float w, float h, float radius,
                               float r, float g, float b, float a) {
    drawRoundedRing(x, y, w, h, radius, 0.0f, r, g, b, a);
}

// A rounded rect drawn as a hollow ring of `thick` px (0 = filled = drawRoundedRect). Each pixel is
// painted once, so a translucent frame composites exactly (nested filled rects would stack).
void NanoMenu::drawRoundedRing(float x, float y, float w, float h, float radius, float thick,
                               float r, float g, float b, float a) {
    const overlayraise::Rehearsal::Share share(mRehearsal);   // drawn unseen, in parts (overlayRehearse)
    if (!share) return;
    flushSolidBatch();   // submit any pending batched solids first so this SDF rect keeps painter order
    float x0 = (x / mWidth) * 2.0f - 1.0f;
    float y0 = 1.0f - ((y + h) / mHeight) * 2.0f;
    float x1 = ((x + w) / mWidth) * 2.0f - 1.0f;
    float y1 = 1.0f - (y / mHeight) * 2.0f;
    GLfloat verts[] = { x0,y0, x1,y0, x1,y1, x1,y1, x0,y1, x0,y0 };
    float hw = w * 0.5f, hh = h * 0.5f;
    GLfloat local[] = { -hw,hh, hw,hh, hw,-hh, hw,-hh, -hw,-hh, -hw,hh };
    float mh = (hw < hh ? hw : hh);
    if (radius > mh) radius = mh;
    if (radius < 0.0f) radius = 0.0f;
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    needProgram(kRoundProgram);
    glUseProgram(mRoundProgram);
    glUniformMatrix2fv(mRoundLocRotation, 1, GL_FALSE, sDrmRotMat);
    glUniform2f(mRoundLocHalf, hw, hh);
    glUniform1f(mRoundLocRadius, radius);
    if (mRoundLocInset >= 0) glUniform1f(mRoundLocInset, thick > 0.0f ? thick : 0.0f);
    glUniform4f(mRoundLocColor, r, g, b, a);
    glVertexAttribPointer(mRoundLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mRoundLocPosition);
    glVertexAttribPointer(mRoundLocLocal, 2, GL_FLOAT, GL_FALSE, 0, local);
    glEnableVertexAttribArray(mRoundLocLocal);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(mRoundLocPosition);
    glDisableVertexAttribArray(mRoundLocLocal);
}

// Solid-color triangle (3 verts) using the flat-color program. Relies on the
// frame's uploadRotationMatrices having set uRotation on mShaderProgram, same
// as drawQuad. Used to compose the backspace icon.
void NanoMenu::drawBolt(float x, float y, float w, float h, float r, float g, float b, float a) {
    // Six-point bolt in unit space, split into four triangles (the polygon is not convex).
    static const float P[6][2] = { {0.62f, 0.00f}, {0.18f, 0.56f}, {0.48f, 0.56f},
                                   {0.38f, 1.00f}, {0.82f, 0.44f}, {0.52f, 0.44f} };
    static const int T[4][3] = { {0, 1, 2}, {0, 2, 5}, {2, 3, 5}, {5, 3, 4} };
    for (const int* t : T)
        drawTriangle(x + P[t[0]][0] * w, y + P[t[0]][1] * h,
                     x + P[t[1]][0] * w, y + P[t[1]][1] * h,
                     x + P[t[2]][0] * w, y + P[t[2]][1] * h, r, g, b, a);
}

void NanoMenu::drawTriangle(float x0, float y0, float x1, float y1,
                            float x2, float y2,
                            float r, float g, float b, float a) {
    float n0x = (x0 / mWidth) * 2.0f - 1.0f, n0y = 1.0f - (y0 / mHeight) * 2.0f;
    float n1x = (x1 / mWidth) * 2.0f - 1.0f, n1y = 1.0f - (y1 / mHeight) * 2.0f;
    float n2x = (x2 / mWidth) * 2.0f - 1.0f, n2y = 1.0f - (y2 / mHeight) * 2.0f;
    if (mSolidBatchActive) {
        if (sSolidN + 3 > SOLID_BATCH_MAX_VERTS) flushSolidBatch();
        solidPush(n0x, n0y, r, g, b, a); solidPush(n1x, n1y, r, g, b, a); solidPush(n2x, n2y, r, g, b, a);
        return;
    }
    GLfloat verts[] = { n0x, n0y, n1x, n1y, n2x, n2y };
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(mShaderProgram);
    glUniform4f(mLocColor, r, g, b, a);
    glVertexAttribPointer(mLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mLocPosition);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(mLocPosition);
}

// Mouse cursor overlay. A small white arrow with a dark halo drawn in logical-pixel space at
// (mCursorX,mCursorY); like every other element it is authored pre-rotation so the shader's
// rotation uniform keeps it aligned on rotated/flipped panels. The size adapts to the panel so
// it works on every resolution. Self-hides a few seconds after the last pointer activity.
void NanoMenu::drawPointerCursor() {
    if (!mCursorVisible) return;
    // Don't paint the cursor over a live app: the overlay instance scrims a running app unless
    // it is showing the full PS3 wallpaper (the home). Only draw on actual nano-menu content.
    if (overAppScrim()) return;
    if ((int64_t)uptimeMillis() - mLastPointerMs > 4000) { mCursorVisible = false; return; }
    const float x = mCursorX, y = mCursorY;
    float s = (float)(mWidth < mHeight ? mWidth : mHeight) / 22.0f;
    if (s < 14.0f) s = 14.0f;
    // Dark outline arrow (slightly larger/offset), then the white arrow on top, so the cursor
    // stays visible over any wallpaper, dialog or scrim.
    drawTriangle(x - 1.5f,             y - 1.5f,
                 x - 1.5f,             y + s + 2.0f,
                 x + s * 0.72f + 1.5f, y + s * 0.72f + 1.0f,
                 0.0f, 0.0f, 0.0f, 0.75f);
    drawTriangle(x,             y,
                 x,             y + s,
                 x + s * 0.70f, y + s * 0.70f,
                 1.0f, 1.0f, 1.0f, 1.0f);
}

// ===========================================================================
// DSi System Menu theme (persist.gammaos.nano.ndstheme) - a 1:1 port of the
// /work/nds launcher (nds-web). FIRST SCAFFOLD: the bottom-screen launcher
// carousel with the real firmware geometry/colours (config.js CAROUSEL +
// launcher.js draw()), aspect-adaptive: the native 256x192 DSi design contain-
// fits and centres into any panel (letterbox), so it adapts to every resolution/
// aspect. Tile CONTENT is a placeholder pending the XMB-hierarchy feed; the
// layout, the selected blue frame, START, the name box and the scrollbar are the
// real DSi values. The DSi font/sprites and live carousel scroll come next.
// ===========================================================================
// DSi launcher home. Orchestrates the panel layout: the single-screen default fills the
// panel with the carousel; the stacked adaptation (persist.gammaos.nano.ndstheme.stack)
// puts the DSi top screen over the carousel (each contain-fit in its half, the light bg
// fills the side margins so there are never black bars). The RG DS dual-screen path renders
// the top screen on the top panel and the carousel on the bottom panel separately (later).
void NanoMenu::ensureNdsAssets() {
    if (mNdsTexLoaded) return;    // one-shot load of the real 4x SVG sprites + the layout mode
    mNdsFrameTex = ndsLoadTex("nds_frame");   // cell_00 selection frame (transparent centre)
    mNdsTileTex  = ndsLoadTex("nds_tile");    // tile_white pillow
    mNdsPhotoTex = ndsLoadTex("nds_photo");   // photo_U top-screen panel (bevel frame + mint field)
    mNdsBattTex  = ndsLoadTex("nds_batt");        // spr_batt_full sprite (only the unknown-level fallback)
    // status-bar glyphs (framework SystemUI vectors -> mono PNGs), EMBEDDED in the binary
    // (NanoMenuSbIcons.h) so they load with no /data or /system file dependency. Tinted at draw.
    if (!mNdsSbIconsLoaded) {
        mNdsSbSpeaker     = ndsLoadTexMem(kNdsSbSpeakerPng,     kNdsSbSpeakerPngLen);
        mNdsSbSpeakerMute = ndsLoadTexMem(kNdsSbSpeakerMutePng, kNdsSbSpeakerMutePngLen);
        mNdsSbWifi        = ndsLoadTexMem(kNdsSbWifiPng,        kNdsSbWifiPngLen);
        mNdsSbBt          = ndsLoadTexMem(kNdsSbBtPng,          kNdsSbBtPngLen);
        mNdsSbNote        = ndsLoadTexMem(kNdsSbNotePng,        kNdsSbNotePngLen);
        mNdsSbIconsLoaded = (mNdsSbSpeaker && mNdsSbWifi && mNdsSbBt && mNdsSbNote);
    }
    char sk[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.ndstheme.stack", sk, "auto");
    // persist.gammaos.nano.ndstheme.stack: 1/true/on -> stack the DSi top screen ABOVE the carousel
    // on a single-screen device; 0/false/off/auto/unset -> carousel-only (default). A real dual-panel
    // device ignores this and always uses its two panels. Effective mNdsStack is set per frame.
    if (sk[0] == '1' || sk[0] == 't' || (sk[0] == 'o' && sk[1] == 'n')) mNdsStackMode = 1;
    else if (sk[0] == '0' || sk[0] == 'f' || (sk[0] == 'o' && sk[1] == 'f')) mNdsStackMode = 2;
    else mNdsStackMode = 0;
    mNdsTexLoaded = true;
}

// The 36 sparkle-ring frames (launcher_d cell_53..88) played during a game launch.
// Loaded lazily on the first launch (masked by the white wash) so the ~2.6MB of ring
// texture is never resident during a normal home session.
void NanoMenu::ensureNdsRing() {
    if (mNdsRingLoaded) return;
    for (int i = 0; i < 36; i++) {
        char nm[16]; snprintf(nm, sizeof(nm), "nds_ring_%02d", i);
        mNdsRingTex[i] = ndsLoadTex(nm);
    }
    mNdsRingLoaded = true;
}

// launcher._introFall: the boot->carousel entrance cascade. Each tile at screen offset
// `off` from the centre spring-falls ~90px from off-top with one ~24px damped overshoot,
// staggered 4f/slot right-to-left. Returns the vertical offset in DS px from the settled
// position (0 = settled), or -1000 as a "not yet visible" sentinel (web returns null).
float NanoMenu::ndsIntroFall(int off, float f) {
    const float START = 3.0f, STAGGER = 4.0f, TF = 12.0f, TT = 34.0f, H = 90.0f, OV = 24.0f;
    float t = f - START - (2.0f - (float)off) * STAGGER;
    if (t < 0.0f)   return -1000.0f;   // not yet visible
    if (t >= TT)    return 0.0f;       // settled
    if (t < TF)  { float p = t / TF; return -H + (H + OV) * (p * p * (1.15f - 0.15f * p)); }
    float bt = t - TF;                 // damped bounce back to 0
    return OV * cosf(bt * 0.42f) * expf(-bt * 0.11f);
}

// Commit a scrub/fling landing (launcher.snap): write the settled slot into the live
// selection so the top screen, name box and subsequent nav all agree. The DSi carousel
// drag only runs at the top level (mPs3Stack empty), so this drives mPs3ItemIdx.
void NanoMenu::ndsCommitSelect(int slot) {
    if (!mPs3Stack.empty()) { mPs3Stack.back().sel = slot; return; }
    if (mNdsAtRoot) { mPs3CatIdx = slot; return; }
    mPs3ItemIdx = slot;
}

// DSi touch zones: only the primary panel's on-screen frame registers them, and none while a launch
// holds the home.
bool NanoMenu::ndsZonesLive() const {
    return mRenderingPanel == 0 && (mOverlayMode || mLaunchFadeStart == 0);
}

bool NanoMenu::ndsTouchStep(int depth, int dir, bool fast) {
    if (ndsNavDepth() != depth || ndsInModal()) return false;
    const int ni = ndsFocusSel() + dir;
    if (ni < 0 || ni >= ndsFocusCount()) return false;
    ndsCommitSelect(ni);
    mNdsFastScroll = fast;
    mDisplayDirty = true;
    return true;
}

bool NanoMenu::ndsListTouchLevel(std::vector<Ps3Item>*& items, int*& sel) {
    items = nullptr; sel = nullptr;
    if (ndsInModal() || !ndsCurLevelIsList()) return false;
    if (!mPs3Stack.empty()) { items = &mPs3Stack.back().items; sel = &mPs3Stack.back().sel; }
    else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) { items = &mPs3Cats[mPs3CatIdx].items; sel = &mPs3ItemIdx; }
    return items && !items->empty();
}

// renderNdsSubmenu scrolls a long list to keep the highlight at the centre row, so the highlight
// follows the scroll.
bool NanoMenu::ndsListTouchScroll(int depth, int dir, int fitRows) {
    std::vector<Ps3Item>* items; int* sel;
    if (ndsNavDepth() != depth || !ndsListTouchLevel(items, sel)) return false;
    const int n = (int)items->size(), maxScroll = n - fitRows;
    int cur = *sel - fitRows / 2;
    if (cur < 0) cur = 0; if (cur > maxScroll) cur = maxScroll;
    if (cur + dir < 0 || cur + dir > maxScroll) return false;
    *sel = std::min(n - 1, cur + dir + fitRows / 2);
    mDisplayDirty = true;
    return true;
}

void NanoMenu::ndsListTouchJump(int depth, int scrollRow, int fitRows) {
    std::vector<Ps3Item>* items; int* sel;
    if (ndsNavDepth() != depth || !ndsListTouchLevel(items, sel)) return;
    *sel = std::min((int)items->size() - 1, scrollRow + fitRows / 2);
    mDisplayDirty = true;
}

void NanoMenu::ndsListTouchTap(int depth, int row) {
    std::vector<Ps3Item>* items; int* sel;
    if (ndsNavDepth() != depth || !ndsListTouchLevel(items, sel) || row >= (int)items->size()) return;
    *sel = row;
    ndsNavSelect(true);
    mDisplayDirty = true;
}

void NanoMenu::ndsSliderTouchSet(float v) {
    if (!mPs3DlgActive || !mPs3DlgSlider || !mPs3DlgOptions.empty()) return;
    if (mPs3DlgSldStep > 0.0f) v = mPs3DlgSldMin + roundf((v - mPs3DlgSldMin) / mPs3DlgSldStep) * mPs3DlgSldStep;
    if (v < mPs3DlgSldMin) v = mPs3DlgSldMin; if (v > mPs3DlgSldMax) v = mPs3DlgSldMax;
    if (v == mPs3DlgSldVal) return;
    mPs3DlgSldVal = v; mDisplayDirty = true;
    screenCalSliderPreview();
    if (mShaderParamEdit >= 0 && mShaderParamEdit < (int)mShaderParams.size()) {
        mShaderParams[mShaderParamEdit].cur = v; shaderApplyParamLive(mShaderParamEdit);
    }
}

// ---- Stacked-carousel navigation (user redesign) ----------------------------------------
// The DSi home is a stack of carousels: the root is the XMB categories, drilling in pushes a
// child carousel into focus while the parent slides up and dims. These helpers drive that.

// A modal overlay (option chooser / dialog / OSK / a media player / wizard) owns navigation;
// while one is up the DSi nav delegates to the existing XMB handlers (restyled separately).
bool NanoMenu::ndsInModal() const {
    return mPs3OptActive || mPs3DlgActive || mOskActive || mVidActive || mMpActive || mPvActive
        || mGSearchActive || mPs3WizActive || mPs3TzActive || mPs3LangActive || mPs3BrightSlider
        || mPhotoMultiActive || mScrapeProgActive || mPvPlChooserActive || mVidPlChooserActive
        || mMpPlChooserActive || mEsdeMenuActive || mEsdeMenuClosing || mBiosDlgActive
        || ps3TopScreenKind() == PHOTO_GRID;
}

// Minima: a modal it has no look of its own for (renderMinima's branch in render() says which), so
// renderPs3Xmb draws the screen.
bool NanoMenu::minimaXmbModal(bool oskOnSecondary) const {
    return ndsInModal() && !mPs3OptActive && !mPs3OptClosing && !mPs3DlgActive && !mPs3DlgClosing
        && !mGSearchActive && (!mOskActive || (mPs3WizActive && !oskOnSecondary))
        && !mPs3BrightSlider && !mScrapeProgActive && !mBiosDlgActive
        && !mVidPlChooserActive && !mMpPlChooserActive;   // drawListPlChoosers, over Minima's list
}

bool NanoMenu::renderMinimaModals() {
    const float w = (float)mWidth, h = (float)mHeight;
    const bool dlg = mPs3DlgActive || mPs3DlgClosing;
    if (mPs3OptActive || mPs3OptClosing || (dlg && ndsDlgIsSidePanel())) renderMinimaSidePanel(0.0f, 0.0f, w, h);
    else if (!dlg) return false;
    // A game Information dialog carries a scraped cover + metadata + synopsis that the
    // generic confirm dialog cannot show (it drew almost empty); route it to the dedicated
    // Minima info page. mPs3DlgGameInfo is set for both the rich rom-info page and its
    // plain-facts fallback, so it covers every Information dialog.
    else if (mPs3DlgGameInfo || mPs3DlgRomInfo) renderMinimaInfoPage(0.0f, 0.0f, w, h);
    else renderMinimaDialog(0.0f, 0.0f, w, h);
    return true;
}

// A media player is on screen (user: "show the XMB ones when we're actually playing"). While
// one is up the DSi home hands the whole render to renderPs3Xmb() so the existing full-screen
// video / music / photo player UI shows instead of the DSi carousel.
//
// The video player also owns the screen during its LEAVE FADE (mVidActive already false, but
// mVidEnterT > 0): its decoder + audio are torn down by videoTick() only once the fade reaches 0,
// and videoTick() only runs inside renderPs3Xmb(). Without the fade-tail term the DSi/Minima render
// stops delegating the instant the user exits, so videoTick() never completes and the video keeps
// playing (audible) in the background. Mirror the XMB gating (mVidActive || mVidEnterT > 0.001f).
bool NanoMenu::ndsPlayerActive() const {
    return mVidActive || mVidEnterT > 0.001f
        || mMpActive || mPvActive || mPhotoMultiActive
        || mPvPlChooserActive || (lookIsXmb() && (mVidPlChooserActive || mMpPlChooserActive))
        || ps3TopScreenKind() == PHOTO_GRID;
}

// A dialog that is really a chooser (a scrolling list of options) or a numeric slider renders
// as the DSi settings-options SIDE PANEL; a short confirm (Yes/No/OK message) renders as the
// DSi message-box DIALOG. kind 1 side-panel choosers and sliders are always the list style.
bool NanoMenu::ndsDlgIsSidePanel() const {
    if (mPs3DlgSlider) return true;
    if (mPs3DlgKind == 1) return true;
    // The disc picker is always a list, whatever its names: a game of two discs with short names
    // would otherwise be a pair of Yes / No style buttons.
    if (mPs3DlgKind == 0 && mPs3DlgThemeKey == kDlgDiscChoice) return true;
    if (otaInBrowse()) return true;   // OTA package browser: always the DSi vertical list (a single
                                      // long "systest.zip (1.67 GB)" label overflows a modal button)
    if ((int)mPs3DlgOptions.size() > 3) return true;   // long option list -> list style, not buttons
    // A DSi three-way question keeps its message box, so its body shows: renderNdsDialog fits each
    // option's label to its button.
    if (mNdsTheme && (int)mPs3DlgOptions.size() == 3 && !mPs3DlgBody.empty()) return false;
    // 2-3 options whose labels are too long for the horizontal DSi buttons (they would collide,
    // e.g. System Update: "Update via Internet" / "Update via Storage Media") read as a vertical
    // list instead. The two canonical buttons hold ~14 chars each before overflow.
    if ((int)mPs3DlgOptions.size() >= 2)
        for (const auto& o : mPs3DlgOptions)
            if (o.size() > 14) return true;
    return false;
}

void NanoMenu::ndsBuildCatCards() {
    mNdsCatCards.clear();
    for (auto& c : mPs3Cats) {
        Ps3Item it; it.label = c.name; it.iconTex = c.iconTex; it.nmapTex = c.nmapTex;
        it.iconR = it.iconG = it.iconB = 1.0f;
        mNdsCatCards.push_back(it);
    }
    mNdsCatCardsBuilt = true;
}

int NanoMenu::ndsNavDepth() const { return mNdsAtRoot ? 0 : 1 + (int)mPs3Stack.size(); }

int NanoMenu::ndsFocusSel() const {
    if (mNdsAtRoot) return mPs3CatIdx;
    if (!mPs3Stack.empty()) return mPs3Stack.back().sel;
    return mPs3ItemIdx;
}
int NanoMenu::ndsFocusCount() const {
    if (mNdsAtRoot) return (int)mPs3Cats.size();
    if (!mPs3Stack.empty()) return (int)mPs3Stack.back().items.size();
    return (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) ? (int)mPs3Cats[mPs3CatIdx].items.size() : 0;
}

// The bottom panel's own carousel glide and list coast (ndsTouchFrame, ndsSubmenuTouch) end at the card or
// row they are on, so a button acts on what is shown and the glide's end does not undo it. A finger still
// down keeps its drag.
void NanoMenu::ndsSettleGlide() {
    mNdsListFlingVel = 0.0f;                  // the list's selection already follows its coast
    if (mNdsScrubbing || mNdsFlingVel == 0.0f) return;
    mNdsFlingVel = 0.0f;
    const int n = ndsFocusCount();
    if (n > 0) ndsCommitSelect(std::max(0, std::min(n - 1, (int)lroundf(mNdsCamera))));
}

// cycle the focused carousel's selection (root = categories, else the category/submenu items).
void NanoMenu::ndsNavHoriz(int dir) {
    if (ndsGameInfoActive()) { ndsInfoPage(dir); return; }   // L/R turn the info page
    if (ndsInModal()) { if (dir < 0) ps3XmbLeft(); else ps3XmbRight(); return; }
    if (minimaAppGridActive()) { minimaAppGridMove(0, dir < 0 ? -1 : 1); return; }   // Minima Up / Down: a grid row
    xmbCancelTouchScroll();   // the press takes over from a fling (touch steps never come here)
    ndsSettleGlide();
    mNdsFastScroll = false;   // a D-pad step uses the slow nav slide, not the blank-track fast glide
    int* sel; int n;
    if (mNdsAtRoot)              { sel = &mPs3CatIdx;  n = (int)mPs3Cats.size(); }
    else if (mPs3Stack.empty())  { sel = &mPs3ItemIdx; n = (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) ? (int)mPs3Cats[mPs3CatIdx].items.size() : 0; }
    else                         { sel = &mPs3Stack.back().sel; n = (int)mPs3Stack.back().items.size(); }
    if (n <= 0) return;
    // Wrap around the ends (user request): Up on the first row jumps to the last and Down on
    // the last jumps to the first, in the DSi/Minima lists + the Minima root list (the pure XMB
    // carousel uses its own handlers and is unaffected). On a wrap, snap the scroll/camera to the
    // new end so it does not glide-scroll through the whole list.
    int cur = *sel;
    int ni = cur + dir;
    bool wrapped = false;
    if (dir == -1 || dir == 1) {                 // single-step Up/Down wraps around the ends
        if (ni < 0)          { ni = n - 1; wrapped = (n > 1); }
        else if (ni > n - 1) { ni = 0;     wrapped = (n > 1); }
    } else {                                      // page jumps (Minima LEFT/RIGHT = +-6) clamp, never wrap
        if (ni < 0) ni = 0;
        if (ni > n - 1) ni = n - 1;
    }
    if (ni != cur) {
        *sel = ni;
        mDisplayDirty = true;
        if (wrapped) {
            mListWrapSnap = true;            // Minima list + DSi submenu snap their scroll to sel this frame
            mNdsCamera = (float)ni;          // DSi root carousel camera jumps to the wrapped card
        }
    }
    // A carousel blocked at the first/last card plays no reject blip: the real firmware's
    // TWL_LAN_SE_SCROLL_INVALID could not be captured cleanly, so the source of truth dropped it.
}

// enter/drill/launch the focused card. At the root this enters the selected category; deeper,
// it reuses ps3XmbSelect (which drills a submenu, launches a game/app, or opens a chooser).
void NanoMenu::ndsNavSelect(bool allowLaunch) {
    if (ndsInModal()) { ps3XmbSelect(); return; }
    // Minima Applications grid: the search bar (or a search with no matches) opens the keyboard.
    if (minimaAppGridActive() && !minimaAppGridOnTile()) { minimaAppGridOpenSearch(); return; }
    if (!allowLaunch) ndsSettleGlide();   // a button; a launch that waited (NanoMenu.cpp) starts what was chosen
    if (mNdsAtRoot) {
        if (mPs3CatIdx < 0 || mPs3CatIdx >= (int)mPs3Cats.size()) return;
        if (mEsdeRootMenu && mPs3Cats[mPs3CatIdx].name == "Game") { esdeCloseRootMenu(); return; }
        mNdsAtRoot = false; mPs3ItemIdx = 0;
        mNdsCamera = 0.0f; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
        mDisplayDirty = true;
        return;
    }
    size_t before = mPs3Stack.size();
    // D-pad / buttons (allowLaunch=false) navigate the hierarchy (drill submenus, open choosers)
    // but must NEVER launch a game/app - that is touch-only (user request). Snapshot the launch
    // state, run the select, and if it armed a launch on a leaf, undo it (the drill/chooser side
    // effects still stand). Touch (allowLaunch=true) launches normally.
    const int64_t savedFade = mLaunchFadeStart;
    char savedPkg[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.launched_pkg", savedPkg, "");
    // A multi-disc game's chooser is not opened from buttons either: its answer would launch
    // (discGate).
    mNdsButtonSelect = !allowLaunch;
    ps3XmbSelect();                       // drill / launch / open a chooser or dialog
    mNdsButtonSelect = false;
    if (!allowLaunch && mLaunchFadeStart != savedFade) {
        mLaunchFadeStart = savedFade; mWaitForRelease = false; mExitRequested = false;
        mLaunchTriggerDeferred = false;
        property_set("sys.gammaos.nano.launched_pkg", savedPkg);
    }
    if (mPs3Stack.size() > before) {      // drilled into a submenu -> focus its selection
        mNdsCamera = (float)mPs3Stack.back().sel; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
        mDisplayDirty = true;
    }
}

// walk up one level: pop a submenu, else leave the category back to the categories root; there, at the home,
// Back opens Game (not the D-pad's Up, key false).
void NanoMenu::ndsNavBack(bool key) {
    // Minima Applications grid: back to where it was opened from (resuming the app it was raised over).
    if (minimaAppGridActive() && !ndsInModal()) { closeApplicationsView(); return; }
    if (ndsInModal() || quickMenuBackResumes()) { ps3XmbBack(); return; }
    if (!mPs3Stack.empty()) {
        ps3XmbBack();
        mNdsCamera = mPs3Stack.empty() ? (float)mPs3ItemIdx : (float)mPs3Stack.back().sel;
        mNdsScrubbing = false; mNdsFlingVel = 0.0f; mDisplayDirty = true;
    } else if (!mNdsAtRoot) {
        mNdsAtRoot = true;
        mNdsCamera = (float)mPs3CatIdx; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
        mDisplayDirty = true;
    } else if (key && backToGames()) {
        // The home's top level: Game, or the ES-DE platforms list.
    } else if (mOverlayMode) {
        // At the DSi root inside the resume overlay there is nothing more to walk up, so B/Back
        // dismisses the overlay and resumes the running app (ps3XmbBack -> overlayResume). User
        // request: the overlay must be dismissable via B/Back.
        ps3XmbBack();
    }
}

// A drill level whose items are ALL settings kinds (data toggles / data groups / quick-settings)
// renders as the DSi vertical glossy LIST (renderNdsSubmenu) with each row's value inline, instead of
// the horizontal icon-tile carousel, so On/Off state reads at a glance (user request). The root
// categories, and any level that holds an app / game / system card, stay a carousel. Whitelisting the
// settings kinds means a media / app category is never misdetected as a list.
bool NanoMenu::ndsCurLevelIsList() const {
    if (mNdsAtRoot) return false;
    // Special-screen levels that are inherently vertical lists (the file browser, network-shares
    // list + editor, shader-file browser) always render as the DSi glossy list, regardless of their
    // row kinds. Without this they hold PS3_FE_*/PS3_NS_* rows the whitelist below rejects, so they
    // fall through to the horizontal carousel - which cannot draw or navigate them, and where UP
    // walks straight back out. (File Explorer looked broken on the DSi theme for exactly this.)
    if (!mPs3Stack.empty()) {
        switch (mPs3Stack.back().screenKind) {
            case FE_BROWSE: case NS_LIST: case NS_EDITOR:
            case SHADER_BROWSE: case GS_FOLDERBROWSE:
            // Game system list and per-system editor hold GS-kind rows (PS3_GS_SYSTEM_ROW,
            // PS3_GS_FIELD) which the item-kind whitelist below does not cover. Force list
            // mode here so Enabled toggles and scraper rows are navigable in Minima/NDS.
            // Home Categories (CAT_ORDER) holds PS3_CATORDER_ROW rows for the same reason, and the
            // per-item show/hide editor (ITEM_HIDE) holds PS3_ITEMHIDE_ROW rows.
            case GS_LIST: case GS_EDITOR: case CAT_ORDER: case ITEM_HIDE:
            // Folder lists (Scan Folders, music / photo / video folders): their rows' kinds aren't
            // in the whitelist either, and their Y Remove prompt is in the list's bottom bar.
            case GS_FOLDER: case MUSIC_FOLDER: case PHOTO_FOLDER: case VIDEO_FOLDER:
            // The Syncthing screens hold PS3_ST_ROW rows (status, toggles, choosers, actions).
            case ST_ROOT: case ST_FOLDERS: case ST_FOLDER: case ST_DEVICES: case ST_DEVICE:
            case ST_PENDING: case ST_OPTIONS: case ST_LOG: case ST_SHARE: case ST_IGNORES:
            case EXT_PADS: case EXT_PAD_PICK:  // External Controllers: lists in DSi/Minima too
            case PROGRAMS:                     // Settings > Programs: PS3_PROG_ROW rows
                return true;
            default: break;
        }
    }
    const std::vector<Ps3Item>* items = nullptr;
    if (!mPs3Stack.empty()) items = &mPs3Stack.back().items;
    else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) items = &mPs3Cats[mPs3CatIdx].items;
    if (!items || items->empty()) return false;
    for (const Ps3Item& it : *items) {
        switch (it.kind) {
            case PS3_DATA_LEAF: case PS3_DATA_SUBMENU: case PS3_QUICK:
            // Entry rows that open a settings editor screen (Game Systems under Game
            // Settings, Home Categories under Theme Settings, the Wi-Fi / Bluetooth /
            // settings-tree entries): still a settings level. Without these the two
            // pages that carry them fell back to the carousel while every other
            // settings page was a list.
            case PS3_GS_ROOT: case PS3_CATORDER_ROOT: case PS3_SETTING:
                continue;
            default:
                return false;
        }
    }
    return true;
}

// ---- DSi accent recolour ----
// Small local HSV helpers (the ones in NanoMenuPS3Bg.cpp are file-static).
static void ndsRgb2Hsv(float r, float g, float b, float& h, float& s, float& v) {
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    v = mx; s = (mx <= 0.0f) ? 0.0f : d / mx;
    if (d <= 1e-6f) { h = 0.0f; return; }
    if (mx == r)      h = 60.0f * fmodf(((g - b) / d), 6.0f);
    else if (mx == g) h = 60.0f * (((b - r) / d) + 2.0f);
    else              h = 60.0f * (((r - g) / d) + 4.0f);
    if (h < 0.0f) h += 360.0f;
}
static void ndsHsv2Rgb(float h, float s, float v, float& r, float& g, float& b) {
    h = fmodf(h, 360.0f); if (h < 0.0f) h += 360.0f;
    float c = v * s, x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f)), m = v - c;
    float rr, gg, bb;
    if      (h <  60.0f) { rr = c; gg = x; bb = 0; }
    else if (h < 120.0f) { rr = x; gg = c; bb = 0; }
    else if (h < 180.0f) { rr = 0; gg = c; bb = x; }
    else if (h < 240.0f) { rr = 0; gg = x; bb = c; }
    else if (h < 300.0f) { rr = x; gg = 0; bb = c; }
    else                 { rr = c; gg = 0; bb = x; }
    r = rr + m; g = gg + m; b = bb + m;
}

// Recolour a DSi reference-blue shade (a stop of the favColour gloss gradient or a flat blue
// accent) toward the user's Colour setting. The whole DSi palette is rotated by ONE hue delta
// (accent hue - reference azure hue) and scaled by ONE saturation ratio, so every shade keeps
// its relative gloss/brightness relationship - light stays light, deep stays deep - just in the
// new hue. At "Original" the accent is the reference azure, so this is the identity and the DSi
// stays its classic blue. Value (brightness) is preserved to keep the glossy look intact.
void NanoMenu::ndsRecolor(float& r, float& g, float& b) const {
    static const float kRefBlue[3] = {0.094f, 0.573f, 0.922f};   // reference DSi favColour azure
    float ar, ag, ab; ndsAccentRGB(ar, ag, ab);
    float refH, refS, refV;  ndsRgb2Hsv(kRefBlue[0], kRefBlue[1], kRefBlue[2], refH, refS, refV);
    float accH, accS, accV;  ndsRgb2Hsv(ar, ag, ab, accH, accS, accV);
    float sScale = (refS > 1e-3f) ? (accS / refS) : 1.0f;
    if (sScale > 1.15f) sScale = 1.15f;   // clamp so a very saturated accent does not over-boost the light stops
    float h, s, v; ndsRgb2Hsv(r, g, b, h, s, v);
    float ns = s * sScale; if (ns > 1.0f) ns = 1.0f;
    // Place the reference azure AT the accent hue and keep only a compressed share (0.35) of
    // the shade's own offset from it. The DSi blue shades span ~195..227 deg; carrying that
    // full spread over a warm accent pushed the deep stops into the neighbouring hue (a
    // green tinge on Yellow, gold on Orange). Identity at "Original" (accent == reference).
    float dh = h - refH; dh = fmodf(dh + 540.0f, 360.0f) - 180.0f;
    ndsHsv2Rgb(accH + dh * 0.35f, ns, v, r, g, b);
}

// A DSi System Settings glossy list button (settings.js _glossyButtonVec + button_grads.json):
// a dark drop-shadow rounded rect under a rounded rect filled with the exact 12-stop vertical
// gradient - glossy grey when idle, glossy accent-coloured when selected (follows the Colour
// setting via ndsRecolor). r/x/y/w/h in device px.
void NanoMenu::drawNdsGlossyBtn(float x, float y, float w, float h, float r, bool sel) {
    // button_grads.json menu.idle (grey) and menu.blue, 12 vertical stops (0..1).
    static const float grey[12][3] = {
        {0.922f,0.922f,0.922f},{0.875f,0.875f,0.875f},{0.827f,0.827f,0.827f},{0.796f,0.796f,0.796f},
        {0.765f,0.765f,0.765f},{0.733f,0.733f,0.733f},{0.698f,0.698f,0.698f},{0.682f,0.682f,0.682f},
        {0.667f,0.667f,0.667f},{0.635f,0.635f,0.635f},{0.604f,0.604f,0.604f},{0.667f,0.667f,0.667f} };
    static const float blue[12][3] = {
        {0.255f,0.667f,0.859f},{0.176f,0.651f,0.875f},{0.094f,0.635f,0.890f},{0.094f,0.604f,0.906f},
        {0.094f,0.573f,0.922f},{0.063f,0.541f,0.890f},{0.031f,0.510f,0.859f},{0.047f,0.463f,0.906f},
        {0.063f,0.412f,0.953f},{0.031f,0.380f,0.937f},{0.000f,0.349f,0.922f},{0.063f,0.412f,0.953f} };
    // Recolour the selected (blue) gradient toward the Colour accent once (identity at "Original").
    float blueAcc[12][3];
    for (int i = 0; i < 12; i++) {
        blueAcc[i][0] = blue[i][0]; blueAcc[i][1] = blue[i][1]; blueAcc[i][2] = blue[i][2];
        ndsRecolor(blueAcc[i][0], blueAcc[i][1], blueAcc[i][2]);
    }
    const float (*g)[3] = sel ? blueAcc : grey;
    float sh = fmaxf(1.0f, h * (2.0f / 24.0f));                       // shadow offset ~2 DS px
    drawRoundedRect(x, y + sh, w, h, r, 0.125f, 0.125f, 0.125f, 1.0f); // #202020 drop shadow
    // face gradient as horizontal bands with circular corner insets (radius r).
    const int rows = 24;
    float rowH = h / (float)rows;
    for (int i = 0; i < rows; i++) {
        float t = (float)i / (float)(rows - 1) * 11.0f;              // across the 12 stops
        int k = (int)t; if (k > 10) k = 10; float f = t - (float)k;
        float R = g[k][0] * (1.0f - f) + g[k + 1][0] * f;
        float G = g[k][1] * (1.0f - f) + g[k + 1][1] * f;
        float B = g[k][2] * (1.0f - f) + g[k + 1][2] * f;
        float yc = ((float)i + 0.5f) * rowH, ins = 0.0f;
        float dTop = yc, dBot = h - yc;
        if (dTop < r) { float e = r - dTop; ins = fmaxf(ins, r - sqrtf(fmaxf(0.0f, r * r - e * e))); }
        if (dBot < r) { float e = r - dBot; ins = fmaxf(ins, r - sqrtf(fmaxf(0.0f, r * r - e * e))); }
        drawQuad(x + ins, y + (float)i * rowH, w - 2.0f * ins, rowH + 0.6f, R, G, B, 1.0f);
    }
}

// DSi scrolling-list scrollbar, 1:1 with settings.js _drawCountryBottom + _scrollArrowVec: a
// recessed groove (x233..251, #414141 outer / #595959 inner / #9a9a9a 1px edges) with a glossy
// favColor-blue up/down arrow button (19x17, white triangle) at each end and a glossy blue thumb
// (white grip pad + #1069f3 grip lines) sized to the visible fraction. cx/offY/scale rebuild the
// caller's X/Y/S mapping so the same routine serves the settings list and the picker list.
void NanoMenu::drawNdsListScrollbar(float cx, float offY, float scale,
                                    float trackTopDS, float trackBotDS, float thumbFrac, float scrollFrac,
                                    int positions, std::function<bool(int)> step,
                                    std::function<void(int)> jumpTo) {
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
    auto Y = [&](float d){ return offY + d * scale; };
    auto S = [&](float v){ return v * scale; };
    const float sbx = 233.0f, sbw = 19.0f, aH = 17.0f;
    const float grooveTop = trackTopDS + aH, grooveBot = trackBotDS - aH;
    const float el = fmaxf(1.0f, S(1.0f));
    // recessed groove
    drawQuad(X(sbx),        Y(grooveTop), S(sbw),        Y(grooveBot) - Y(grooveTop), 0.255f, 0.255f, 0.255f, 1.0f); // #414141
    drawQuad(X(sbx + 2.0f), Y(grooveTop), S(sbw - 4.0f), Y(grooveBot) - Y(grooveTop), 0.349f, 0.349f, 0.349f, 1.0f); // #595959 inner
    drawQuad(X(sbx + 2.0f), Y(grooveTop), el,            Y(grooveBot) - Y(grooveTop), 0.604f, 0.604f, 0.604f, 1.0f); // #9a9a9a L edge
    drawQuad(X(sbx + 16.0f),Y(grooveTop), el,            Y(grooveBot) - Y(grooveTop), 0.604f, 0.604f, 0.604f, 1.0f); // R edge
    // glossy blue up/down arrow buttons with a white triangle (web _scrollArrowVec: cx=x+10, cy=y+9)
    auto arrow = [&](float ay, int dir){
        drawNdsGlossyBtn(X(sbx), Y(ay), S(sbw), S(aH), S(3.0f), true);
        float acx = X(sbx + 10.0f), acy = Y(ay + 9.0f);
        bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
        if (dir > 0) drawTriangle(acx, acy - S(4.0f), acx + S(5.0f), acy + S(3.0f), acx - S(5.0f), acy + S(3.0f), 0.984f, 0.984f, 0.984f, 1.0f);
        else         drawTriangle(acx, acy + S(4.0f), acx + S(5.0f), acy - S(3.0f), acx - S(5.0f), acy - S(3.0f), 0.984f, 0.984f, 0.984f, 1.0f);
        if (lb) endSolidBatch();
    };
    arrow(trackTopDS, +1);
    arrow(trackBotDS - aH, -1);
    // glossy blue thumb (sized to the visible fraction) with a white grip pad + blue grip lines
    const float grooveH = grooveBot - grooveTop;
    float tf = thumbFrac; if (tf < 0.0f) tf = 0.0f; if (tf > 1.0f) tf = 1.0f;
    float sf = scrollFrac; if (sf < 0.0f) sf = 0.0f; if (sf > 1.0f) sf = 1.0f;
    float thumbH = fmaxf(12.0f, grooveH * tf);
    if (thumbH > grooveH) thumbH = grooveH;
    float thumbY = grooveTop + (grooveH - thumbH) * sf;
    drawNdsGlossyBtn(X(sbx), Y(thumbY), S(sbw), S(thumbH), S(3.0f), true);
    if (step && jumpTo && positions > 1 && ndsZonesLive()) {
        mTouch.press({X(sbx), Y(trackTopDS), S(sbw), S(aH)}, [step]() { step(-1); });
        mTouch.press({X(sbx), Y(trackBotDS - aH), S(sbw), S(aH)}, [step]() { step(+1); });
        // The thumb follows the finger down the groove (no fling); a tap on the groove puts the
        // thumb's centre there.
        const TouchRect groove{X(sbx), Y(grooveTop), S(sbw), Y(grooveBot) - Y(grooveTop)};
        const float travel = S(grooveH - thumbH) / (float)(positions - 1);
        mTouch.scroll(groove, TouchZones::kUpDown, fmaxf(1.0f, travel),
                      [this, step](int dir) { return !mTouch.flinging() && step(-dir); });
        const int segs = std::min(positions, 48);
        for (int k = 0; k < segs; k++) {
            const float y0 = grooveTop + grooveH * (float)k / (float)segs;
            const float y1 = grooveTop + grooveH * (float)(k + 1) / (float)segs;
            float f = (grooveH > thumbH) ? ((y0 + y1) * 0.5f - grooveTop - thumbH * 0.5f) / (grooveH - thumbH) : 0.0f;
            if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;
            const int row = (int)lroundf(f * (float)(positions - 1));
            mTouch.tap({X(sbx), Y(y0), S(sbw), Y(y1) - Y(y0)}, [jumpTo, row]() { jumpTo(row); });
        }
    }
    float gpY = thumbY + thumbH * 0.5f - 3.5f;                                   // 11x7 grip pad centred in the thumb
    drawRoundedRect(X(sbx + 4.0f), Y(gpY), S(11.0f), S(7.0f), S(2.0f), 0.984f, 0.984f, 0.984f, 1.0f);
    { float gr = 0.063f, gg = 0.412f, gb = 0.953f; ndsRecolor(gr, gg, gb);       // #1069f3 grip lines -> accent
      for (float gy = gpY + 1.0f; gy <= gpY + 5.0f; gy += 2.0f)
          drawQuad(X(sbx + 5.0f), Y(gy), S(9.0f), el, gr, gg, gb, 1.0f); }
}

// DSi System Settings submenu screen (settings.js _renderBottom): a dark scanline background
// with a header title, a vertical scrolling stack of glossy list buttons (the current XMB
// stack level's items, the selected one favColour-blue), a right-edge scrollbar for long
// lists, and the bottom hint bar. Used for every DSi-theme submenu level (mPs3Stack non-empty).
void NanoMenu::renderNdsSubmenu(float rx, float ry, float rw, float rh) {
    setUiBlend();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi menu text is flat (no drop shadow / outline)
    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto Y = [&](float d){ return offY + d * scale; };
    auto S = [&](float v){ return v * scale; };
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };

    // Resolve the current drill level generically: a submenu (mPs3Stack) OR a drilled category
    // (mPs3Cats[mPs3CatIdx], e.g. the Quick Menu). The selection index differs (stack.sel vs
    // mPs3ItemIdx) exactly as ndsNavHoriz tracks it. Root never reaches here (always the carousel).
    const std::vector<Ps3Item>* itemsP = nullptr; int selSrc = 0; std::string title;
    if (!mPs3Stack.empty()) { itemsP = &mPs3Stack.back().items; selSrc = mPs3Stack.back().sel; title = mPs3Stack.back().title; }
    else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) { itemsP = &mPs3Cats[mPs3CatIdx].items; selSrc = mPs3ItemIdx; title = mPs3Cats[mPs3CatIdx].name; }
    if (!itemsP) { mTextOutlineMode = ndsPrevOutline; mNdsFontPref = ndsPrevFont; return; }
    const std::vector<Ps3Item>& items = *itemsP;
    int n = (int)items.size();
    int sel = selSrc; if (sel < 0) sel = 0; if (n > 0 && sel >= n) sel = n - 1;
    title = std::string(title.empty() ? trDyn("Settings") : trDyn(title.c_str()));

    // dark scanline background (#383838 base, #414141 every other DS row) + darker header band.
    drawQuad(rx, ry, rw, rh, 0.220f, 0.220f, 0.220f, 1.0f);
    float lh = fmaxf(1.0f, S(1.0f));
    for (float yy = ry; yy < ry + rh; yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.255f, 0.255f, 0.255f, 1.0f);
    drawQuad(rx, ry, rw, Y(23.0f) - ry, 0.188f, 0.188f, 0.188f, 1.0f);
    for (float yy = ry; yy < Y(23.0f); yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.220f, 0.220f, 0.220f, 1.0f);
    // header title (banner-style, white, DS x6 baseline like settings.js) + dashed rule y21.
    { float fs = S(13.0f) / (float)FONT_CHAR_H; drawText(title.c_str(), X(6.0f), Y(4.0f), fs, 0.984f, 0.984f, 0.984f, 1.0f); }
    for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) {   // web dashed rule (settings.js): 1px #828282 + 1px #717171, then 2px gap
        drawQuad(xx,             Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.510f, 0.510f, 0.510f, 1.0f);
        drawQuad(xx + S(1.0f),   Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.443f, 0.443f, 0.443f, 1.0f);
    }

    // list: glossy buttons x34 w186 h24. A list that FITS is vertically centred like the real
    // DSi (_btnY: pitch 40 for <4 items, 32 for 4, y0 = round(94 - (n-1)*pitch/2 - 12)); a list
    // too long to fit scrolls at pitch 32 from listTop so the selection stays visible.
    const float bh = 24.0f, bw = 186.0f, bx = 34.0f;
    const float listTop = 30.0f, listBot = 168.0f;
    const int fitRows = (int)((listBot - listTop) / 32.0f);   // rows that fit at the scroll pitch
    const bool scrolling = n > fitRows;
    const float pitch = scrolling ? 32.0f : (n >= 4 ? 32.0f : 40.0f);
    float top0;
    if (scrolling) {
        const float dt = fmaxf(0.0f, fminf(0.1f, mFrameDt));
        const float maxScroll = (float)(n - fitRows);
        // Writable selection (stack level OR drilled category) so touch scrub / fling can move the
        // highlight; `sel` (the local used to draw the highlighted row) is updated to match this frame.
        int* selPtr = !mPs3Stack.empty() ? &mPs3Stack.back().sel
                    : (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) ? &mPs3ItemIdx : nullptr;
        auto centreSel = [&]() {
            int c = (int)lroundf(mNdsSubScroll + (float)(fitRows / 2));
            if (c < 0) c = 0; if (c > n - 1) c = n - 1;
            sel = c; if (selPtr) *selPtr = c;
        };
        if (mNdsListScrub) {                               // (a) finger owns the scroll (set in ndsSubmenuTouch)
            if (mNdsSubScroll < 0.0f) mNdsSubScroll = 0.0f;
            if (mNdsSubScroll > maxScroll) mNdsSubScroll = maxScroll;
            centreSel(); mDisplayDirty = true;
        } else if (fabsf(mNdsListFlingVel) > 1e-4f) {      // (b) momentum fling (web 0.85/frame decay)
            mNdsSubScroll += mNdsListFlingVel * (dt * 60.0f);
            mNdsListFlingVel *= powf(0.85f, dt * 60.0f);
            if (mNdsSubScroll < 0.0f)        { mNdsSubScroll = 0.0f;      mNdsListFlingVel = 0.0f; }
            if (mNdsSubScroll > maxScroll)   { mNdsSubScroll = maxScroll; mNdsListFlingVel = 0.0f; }
            if (fabsf(mNdsListFlingVel) < 0.02f) { mNdsListFlingVel = 0.0f; mNdsSubScroll = roundf(mNdsSubScroll); }
            centreSel(); mDisplayDirty = true;
        } else {                                           // (c) D-pad: ease the scroll toward the selection
            float targetScroll = (float)sel - (float)(fitRows / 2);
            if (targetScroll < 0.0f) targetScroll = 0.0f;
            if (targetScroll > maxScroll) targetScroll = maxScroll;
            if (mListWrapSnap) {                            // a wrap jump: snap, do not scroll through the list
                mNdsSubScroll = targetScroll; mListWrapSnap = false;
            } else {
                float k = 1.0f - powf(1.0f - 0.4f, dt * 60.0f);
                mNdsSubScroll += (targetScroll - mNdsSubScroll) * k;
                if (fabsf(mNdsSubScroll - targetScroll) < 0.01f) mNdsSubScroll = targetScroll;
                else mDisplayDirty = true;
            }
        }
        top0 = listTop;
    } else {
        mNdsSubScroll = 0.0f; mNdsListFlingVel = 0.0f; mNdsListScrub = false; mNdsListThumb = false;
        top0 = roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f);   // _btnY centring
    }

    const bool tz = ndsZonesLive();
    const int depth = ndsNavDepth();
    const TouchRect listBox{X(bx), Y(listTop), S(bw), Y(listBot) - Y(listTop)};
    if (tz && scrolling)
        mTouch.scroll(listBox, TouchZones::kUpDown, S(pitch),
                      [this, depth, fitRows](int dir) { return ndsListTouchScroll(depth, dir, fitRows); });
    for (int i = 0; i < n; i++) {
        float rowY = top0 + ((float)i - mNdsSubScroll) * pitch;
        if (rowY + bh < listTop - 1.0f || rowY > listBot + 1.0f) continue;   // clip to the list band
        drawNdsGlossyBtn(X(bx), Y(rowY), S(bw), S(bh), S(5.0f), i == sel);
        if (tz) mTouch.tap(TouchRect{X(bx), Y(rowY), S(bw), S(bh)}.clippedTo(listBox), [this, depth, i]() { ndsListTouchTap(depth, i); });
        // External Controllers row light (req 12): half-strength tint over the
        // glossy button plus the accent dot before the name (its column is
        // reserved in the label); on the selected row the dot alone shows.
        if (items[i].padRow) {
            const float padLight = extPadLightAlpha(items[i]);
            if (padLight > 0.0f) {
                float lr = 0.09f, lg = 0.66f, lb = 0.66f; ndsRecolor(lr, lg, lb);
                if (i != sel)
                    drawRoundedRect(X(bx + 2.0f), Y(rowY + 2.0f), S(bw - 4.0f), S(bh - 4.0f),
                                    S(4.0f), lr, lg, lb, 0.25f * padLight);
                ps3FillCircle(X(bx + 26.0f), Y(rowY + bh * 0.5f), S(3.0f), lr, lg, lb, padLight);
            }
        }
        const std::string lbl = trDyn(items[i].label.c_str());
        // label: DSi banner font, cap ~12 DS px with baseline at rowTop+19 (measured off the
        // settings ref); nano drawText baseline is top+0.8*em, so S(16) at rowY+6 matches
        // (the old S(14) at rowY+4 rendered ~2px small and ~4px high in the 24px button).
        float fs = S(16.0f) / (float)FONT_CHAR_H;
        float ic = (i == sel) ? 1.0f : 0.157f;                               // white sel / #282828 idle
        // Per-row icon: draw the item's icon ONLY where it is MEANINGFUL - the settings GROUPS, the
        // Quick Menu items, and action rows that carry a real glyph (e.g. System Update = xmb_icon_008,
        // which the user confirmed the XMB shows). The ~219 leaf rows that share the generic settings
        // glyph (DATA icon index 22) stay text-only, matching the real DSi text list and avoiding a wall
        // of identical icons. Generic settings rows still HIDE their value (enter the row to change it,
        // user 2026-07-11), but game-system rows (GS_LIST On/Off list + GS_EDITOR fields) DO show their
        // value right-aligned so the enable state reads at a glance (user 2026-07-30).
        const int  iconIdx     = items[i].data ? items[i].data->icon : -1;   // -1 = Quick/dynamic (no DATA node)
        const bool genericIcon = (iconIdx == 22);                            // shared placeholder settings glyph
        const GLuint rowIcon   = videoRowIcon(items[i]);
        const bool hasIcon     = rowIcon && !genericIcon;
        const bool showVal     = (items[i].kind == PS3_GS_SYSTEM_ROW || items[i].kind == PS3_GS_FIELD
                                  || items[i].kind == PS3_CATORDER_ROW || items[i].kind == PS3_ITEMHIDE_ROW
                                  || items[i].kind == PS3_ST_ROW || ps3FolderRowKind(items[i].kind)
                                  || items[i].padValue)
                                 && !items[i].value.empty();
        // Multi-select / toggle rows (Slide Up/Down actions, Devices to Capture, Passthrough
        // Blacklist) carry their membership in it.checkState (0 = unchecked, 1 = checked, -1 =
        // not a checkbox row). The XMB theme draws a real box for these; match it here so the
        // state is visible in the DSi list too. The box takes the left gutter in place of the
        // row icon, and the value (the internal action name) is suppressed - a clean label + box.
        const bool isCheck     = (items[i].checkState >= 0);
        float rightEdge = X(bx + bw - 9.0f);
        if (showVal && !isCheck) {
            // The label keeps at least its natural width up to 45% of the row (translated labels
            // are often longer than the English ones); a value wider than the remainder is drawn
            // smaller instead of running under the label.
            const float labelLeft0 = hasIcon ? X(bx + 32.0f) : X(bx + 12.0f);
            const float avail      = rightEdge - labelLeft0 - S(10.0f);
            const float labelMin   = fminf(measureText(lbl.c_str(), fs), avail * 0.45f);
            const char* valTr = trDyn(items[i].value.c_str());
            float vfs = fs;
            float vw  = measureText(valTr, vfs);
            if (vw > avail - labelMin && vw > 0.0f) { vfs *= (avail - labelMin) / vw; vw = measureText(valTr, vfs); }
            drawText(valTr, rightEdge - vw, Y(rowY + 6.0f) + (fs - vfs) * 0.5f, vfs, ic, ic, ic, 1.0f);
            rightEdge = rightEdge - vw - S(10.0f);                           // label clipped before the value
        }
        if (isCheck) {
            // Outlined box in the icon gutter + a two-stroke tick when checked, all in the row
            // text colour ic (white on the selected button, #282828 idle) so it reads in both
            // states. Sized in DS virtual px like every other row element (S()/X()/Y()).
            const float ckd = 14.0f;                                         // box side, DS px
            float bx0 = X(bx + 8.0f), by0 = Y(rowY + (bh - ckd) * 0.5f), bs = S(ckd);
            float bwid = fmaxf(1.0f, S(1.5f));
            drawQuad(bx0,               by0,               bs,   bwid, ic, ic, ic, 1.0f);   // top
            drawQuad(bx0,               by0 + bs - bwid,   bs,   bwid, ic, ic, ic, 1.0f);   // bottom
            drawQuad(bx0,               by0,               bwid, bs,   ic, ic, ic, 1.0f);   // left
            drawQuad(bx0 + bs - bwid,   by0,               bwid, bs,   ic, ic, ic, 1.0f);   // right
            if (items[i].checkState == 1) {
                float tw = fmaxf(1.5f, S(2.0f));
                ps3ThickLine(bx0 + bs * 0.24f, by0 + bs * 0.52f, bx0 + bs * 0.44f, by0 + bs * 0.72f, tw, ic, ic, ic, 1.0f);
                ps3ThickLine(bx0 + bs * 0.44f, by0 + bs * 0.72f, bx0 + bs * 0.78f, by0 + bs * 0.26f, tw, ic, ic, ic, 1.0f);
            }
            float labelLeft = X(bx + 8.0f + ckd + 6.0f);                     // label after the box + gap
            float lmax = rightEdge - labelLeft;
            float lw = measureText(lbl.c_str(), fs);
            if (lw > lmax && lmax > 0.0f) fs *= lmax / lw;
            drawText(lbl.c_str(), labelLeft, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
        } else if (hasIcon) {
            float isz = S(18.0f);
            drawIconTex(rowIcon, X(bx + 8.0f), Y(rowY + (bh - 18.0f) * 0.5f), isz, isz, ic, ic, ic, 1.0f);
            float labelLeft = X(bx + 32.0f);                                 // label left-aligned after the icon
            float lmax = rightEdge - labelLeft;
            float lw = measureText(lbl.c_str(), fs);
            if (lw > lmax && lmax > 0.0f) fs *= lmax / lw;
            drawText(lbl.c_str(), labelLeft, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
        } else if (showVal) {
            float labelLeft = X(bx + 12.0f);                                 // value row: label left, value right
            float lmax = rightEdge - labelLeft;
            float lw = measureText(lbl.c_str(), fs);
            if (lw > lmax && lmax > 0.0f) fs *= lmax / lw;
            drawText(lbl.c_str(), labelLeft, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
        } else {
            float tw = measureText(lbl.c_str(), fs);                         // centred DSi text row
            float maxW = S(bw - 16.0f); if (tw > maxW) { fs *= maxW / tw; tw = measureText(lbl.c_str(), fs); }
            drawText(lbl.c_str(), cx - tw * 0.5f, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
        }
    }
    // right-edge scrollbar: the real DSi scrolling-list bar (blue arrows + glossy thumb) when scrolling.
    if (scrolling) {
        float thumbFrac  = (float)fitRows / (float)n;
        float scrollFrac = mNdsSubScroll / (float)(n - fitRows);
        drawNdsListScrollbar(cx, offY, scale, 26.0f, 168.0f, thumbFrac, scrollFrac, n - fitRows + 1,
                             [this, depth, fitRows](int dir) { return ndsListTouchScroll(depth, dir, fitRows); },
                             [this, depth, fitRows](int row) { ndsListTouchJump(depth, row, fitRows); });
    }
    // bottom hint bar (settings.js _settingsBottomBar): #717171 top line + a #595959->#303030
    // gradient, with the Back/OK legend.
    drawQuad(rx, Y(171.0f), rw, lh, 0.443f, 0.443f, 0.443f, 1.0f);
    { const int NB = 14; float bandH = (Y(186.0f) - Y(172.0f)) / (float)NB;
      for (int b = 0; b < NB; b++) { float t = (float)b / (float)(NB - 1); float c = 0.349f * (1.0f - t) + 0.188f * t;
          drawQuad(rx, Y(172.0f) + (float)b * bandH, rw, bandH + 0.6f, c, c, c, 1.0f); }
      drawQuad(rx, Y(186.0f), rw, Y(192.0f) - Y(186.0f), 0.188f, 0.188f, 0.188f, 1.0f); }
    { float fs = S(11.0f) / (float)FONT_CHAR_H; drawText(trDyn("Back"), X(8.0f), Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      const char* okTr = trDyn("OK"); float tw = measureText(okTr, fs); drawText(okTr, X(248.0f) - tw, Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      if (const char* ya = menuYAction()) {   // Y Remove / Restore, centred between Back and OK
          const char* yTr = trDyn(ya);
          const float glyphR = S(5.0f), gap = S(3.0f), yw = measureText(yTr, fs);
          const float groupW = glyphR * 2.0f + gap + yw, left = cx - groupW * 0.5f;
          const bool prevLetters = mFaceLetters; mFaceLetters = true;   // the DSi's own X / Y letters
          drawFaceGlyph(2, left + glyphR, Y(181.5f), glyphR, fmaxf(1.2f, S(1.0f)), 1.0f, 0.898f, 0.898f, 0.898f);
          mFaceLetters = prevLetters;
          drawText(yTr, left + glyphR * 2.0f + gap, Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
          if (tz) touchButtonZone(BTN_WEST, {left - S(4.0f), Y(171.0f), groupW + S(8.0f), Y(192.0f) - Y(171.0f)});
      }
      if (tz) {
          const float bw0 = measureText(trDyn("Back"), fs);
          touchButtonZone(BTN_EAST, {X(0.0f), Y(171.0f), X(8.0f) + bw0 + S(8.0f) - X(0.0f), Y(192.0f) - Y(171.0f)});
          // OK opens the focused row like tapping it does (a launch too, which the A button never does).
          mTouch.press({X(240.0f) - tw, Y(171.0f), X(256.0f) - X(240.0f) + tw, Y(192.0f) - Y(171.0f)}, [this, depth]() {
              if (ndsNavDepth() != depth || ndsInModal()) return;
              ndsNavSelect(true);
              mDisplayDirty = true;
          });
      } }

    // enter/back fade-in: this submenu brightens from black over ~180ms after a stack change.
    if (mNdsSubTransStart > 0) {
        float a = 1.0f - (float)((int64_t)uptimeMillis() - mNdsSubTransStart) / 180.0f;
        if (a > 0.0f) { drawQuad(rx, ry, rw, rh, 0.0f, 0.0f, 0.0f, a); mDisplayDirty = true; }
        else mNdsSubTransStart = 0;
    }
    // launch white-wash carried through from the home (a submenu item can launch a game/app).
    if (ndsLaunchOriginMs() > 0) {
        float lf = (float)((int64_t)uptimeMillis() - ndsLaunchOriginMs()) / (1000.0f / 60.0f);
        float fa = (lf - 3.0f) / 44.0f; if (fa < 0.0f) fa = 0.0f; if (fa > 1.0f) fa = 1.0f;
        if (fa > 0.0f) { drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, fa); mDisplayDirty = true; }
    }
    mTextOutlineMode = ndsPrevOutline;
    mNdsFontPref = ndsPrevFont;
}

// DSi full-screen picker list (System Language / Time Zone). The XMB theme draws these as the
// fullscreen native-language list / 3D globe; in the DSi theme they must match the rest of the
// menu, so this renders the web Country/Language screen: dark scanline field, glossy button rows
// (selected = blue), centred labels, a right-edge scrollbar and the Back/OK bar. Nav + apply are
// still driven by the XMB langPickerNav/tzGlobeNav/close* handlers (ndsInModal falls through to
// them); this only restyles the render. rx/ry/rw/rh is the target panel rect (the DSi bottom
// screen). D-pad selection is `sel`; the list scrolls to keep it visible.
void NanoMenu::renderNdsPickerList(float rx, float ry, float rw, float rh, const char* title,
                                   const std::vector<std::string>& labels, int sel) {
    setUiBlend();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi text is flat
    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto Y = [&](float d){ return offY + d * scale; };
    auto S = [&](float v){ return v * scale; };
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };

    int n = (int)labels.size();
    if (sel < 0) sel = 0; if (n > 0 && sel >= n) sel = n - 1;

    // dark scanline background + darker header band (identical to renderNdsSubmenu).
    drawQuad(rx, ry, rw, rh, 0.220f, 0.220f, 0.220f, 1.0f);
    float lh = fmaxf(1.0f, S(1.0f));
    for (float yy = ry; yy < ry + rh; yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.255f, 0.255f, 0.255f, 1.0f);
    drawQuad(rx, ry, rw, Y(23.0f) - ry, 0.188f, 0.188f, 0.188f, 1.0f);
    for (float yy = ry; yy < Y(23.0f); yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.220f, 0.220f, 0.220f, 1.0f);
    { float fs = S(13.0f) / (float)FONT_CHAR_H; drawText(title, X(6.0f), Y(4.0f), fs, 0.984f, 0.984f, 0.984f, 1.0f); }
    for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) {   // web dashed rule (settings.js): 1px #828282 + 1px #717171, then 2px gap
        drawQuad(xx,             Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.510f, 0.510f, 0.510f, 1.0f);
        drawQuad(xx + S(1.0f),   Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.443f, 0.443f, 0.443f, 1.0f);
    }

    // Dense scrollable list: wide near-edge buttons (web _drawCountryBottom style) so the long zone
    // strings ("GMT+05:30  Kolkata") fit, leaving the right margin (x233+) for the DSi scrollbar. Rows
    // h24, pitch 26. A list that fits is vertically centred (_btnY); a longer one scrolls to the sel.
    const float bh = 24.0f, bw = 210.0f, bx = 17.0f;
    const float listTop = 30.0f, listBot = 168.0f, pitch = 26.0f;
    const int fitRows = (int)((listBot - listTop) / pitch);
    const bool scrolling = n > fitRows;
    float top0;
    if (scrolling) {
        float targetScroll = (float)sel - (float)(fitRows / 2);
        if (targetScroll < 0.0f) targetScroll = 0.0f;
        if (targetScroll > (float)(n - fitRows)) targetScroll = (float)(n - fitRows);
        float dt = fmaxf(0.0f, fminf(0.1f, mFrameDt)); float k = 1.0f - powf(1.0f - 0.4f, dt * 60.0f);
        mNdsSubScroll += (targetScroll - mNdsSubScroll) * k;
        if (fabsf(mNdsSubScroll - targetScroll) < 0.01f) mNdsSubScroll = targetScroll;
        else mDisplayDirty = true;
        top0 = listTop;
    } else {
        mNdsSubScroll = 0.0f;
        top0 = roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f);
    }

    // A drag steps the pick, a tap on a row picks it and closes, Back cancels, OK confirms.
    const bool tz = ndsZonesLive() && (mPs3TzActive || mPs3LangActive);
    const bool lang = mPs3LangActive;
    auto pickStep = [this, lang, n](int dir) {
        if (lang ? !mPs3LangActive : !mPs3TzActive) return false;
        int& s = lang ? mLangSelected : mTzSelected;
        if (s + dir < 0 || s + dir >= n) return false;
        s += dir; mDisplayDirty = true;
        return true;
    };
    const TouchRect listBox{X(bx), Y(listTop), S(bw), Y(listBot) - Y(listTop)};
    if (tz && scrolling) mTouch.scroll(listBox, TouchZones::kUpDown, S(pitch), pickStep);
    for (int i = 0; i < n; i++) {
        float rowY = top0 + ((float)i - mNdsSubScroll) * pitch;
        if (rowY + bh < listTop - 1.0f || rowY > listBot + 1.0f) continue;
        drawNdsGlossyBtn(X(bx), Y(rowY), S(bw), S(bh), S(5.0f), i == sel);
        if (tz) mTouch.tap(TouchRect{X(bx), Y(rowY), S(bw), S(bh)}.clippedTo(listBox), [this, lang, i]() {
            if (lang ? !mPs3LangActive : !mPs3TzActive) return;
            if (lang) { mLangSelected = i; closeLanguagePicker(true); }
            else      { mTzSelected = i;   closeTimezoneGlobe(true); }
            mDisplayDirty = true;
        });
        float fs = S(16.0f) / (float)FONT_CHAR_H;
        float ic = (i == sel) ? 1.0f : 0.157f;                               // white sel / #282828 idle
        float tw = measureText(labels[i].c_str(), fs);
        float maxW = S(bw - 16.0f); if (tw > maxW) { fs *= maxW / tw; tw = measureText(labels[i].c_str(), fs); }
        drawText(labels[i].c_str(), cx - tw * 0.5f, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
    }
    // right-edge scrollbar: the real DSi scrolling-list bar (blue arrows + glossy thumb) when scrolling.
    if (scrolling && n > fitRows) {
        float thumbFrac  = (float)fitRows / (float)n;
        float scrollFrac = mNdsSubScroll / (float)(n - fitRows);
        // The bar moves the scroll a row at a time (the pick stays centred), so the thumb keeps up.
        auto pickScroll = [this, lang, n, fitRows](int dir) {
            if (lang ? !mPs3LangActive : !mPs3TzActive) return false;
            int& s = lang ? mLangSelected : mTzSelected;
            const int maxScroll = n - fitRows;
            const int cur = std::min(std::max(s - fitRows / 2, 0), maxScroll);
            if (cur + dir < 0 || cur + dir > maxScroll) return false;
            s = std::min(n - 1, cur + dir + fitRows / 2);
            mDisplayDirty = true;
            return true;
        };
        drawNdsListScrollbar(cx, offY, scale, 26.0f, 168.0f, thumbFrac, scrollFrac, tz ? n - fitRows + 1 : 0, pickScroll,
                             [this, lang, n, fitRows](int row) {
                                 if (lang ? !mPs3LangActive : !mPs3TzActive) return;
                                 (lang ? mLangSelected : mTzSelected) = std::min(n - 1, row + fitRows / 2);
                                 mDisplayDirty = true;
                             });
    }
    // bottom hint bar (Back / OK), identical to renderNdsSubmenu.
    drawQuad(rx, Y(171.0f), rw, lh, 0.443f, 0.443f, 0.443f, 1.0f);
    { const int NB = 14; float bandH = (Y(186.0f) - Y(172.0f)) / (float)NB;
      for (int b = 0; b < NB; b++) { float t = (float)b / (float)(NB - 1); float c = 0.349f * (1.0f - t) + 0.188f * t;
          drawQuad(rx, Y(172.0f) + (float)b * bandH, rw, bandH + 0.6f, c, c, c, 1.0f); }
      drawQuad(rx, Y(186.0f), rw, Y(192.0f) - Y(186.0f), 0.188f, 0.188f, 0.188f, 1.0f); }
    { float fs = S(11.0f) / (float)FONT_CHAR_H; drawText(trDyn("Back"), X(8.0f), Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      const char* okTr = trDyn("OK"); float tw = measureText(okTr, fs); drawText(okTr, X(248.0f) - tw, Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      if (tz) {
          const float bw0 = measureText(trDyn("Back"), fs);
          touchButtonZone(BTN_EAST, {X(0.0f), Y(171.0f), X(8.0f) + bw0 + S(8.0f) - X(0.0f), Y(192.0f) - Y(171.0f)});
          touchButtonZone(BTN_SOUTH, {X(240.0f) - tw, Y(171.0f), X(256.0f) - X(240.0f) + tw, Y(192.0f) - Y(171.0f)});
      } }

    mTextOutlineMode = ndsPrevOutline;
    mNdsFontPref = ndsPrevFont;
}

// DSi settings-options SIDE PANEL (user redesign): the Triangle option menu and the
// list/slider choosers (network settings, theme/colour pickers, GammaShader sliders) render
// as the DSi System Settings glossy list instead of the XMB side panel. The row data is
// pulled from whichever modal is active - the option menu (mPs3OptLabels, or its open
// submenu) or a dialog chooser (mPs3DlgOptions); D-pad nav is delegated to the XMB handlers
// (ndsInModal), this only restyles + drives touch (ndsSidePanelTouch). Replaces the carousel.
void NanoMenu::renderNdsSidePanel(float rx, float ry, float rw, float rh) {
    setUiBlend();
    ensureNdsAssets();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi menu text is flat (no drop shadow / outline)

    // Open/close fade (ap 0..1). renderXmbOpt/renderPs3Dialog are NOT called in the DSi path,
    // so tick + resolve the animation here (else a close would never clear). A close fades to
    // black then pops back to the carousel next frame.
    float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
    const bool optSrc = (mPs3OptActive || mPs3OptClosing);
    float ap;
    if (optSrc) {
        if (mPs3OptActive) { mPs3OptClosing = false;
            mPs3OptAnim += (1.0f - mPs3OptAnim) * (1.0f - expf(-13.0f * dt));
            if (mPs3OptAnim > 0.999f) mPs3OptAnim = 1.0f; ap = mPs3OptAnim;
        } else {
            mPs3OptCloseAnim -= mPs3OptCloseAnim * (1.0f - expf(-13.0f * dt));
            if (mPs3OptCloseAnim < 0.02f) { mPs3OptCloseAnim = 0.0f; mPs3OptClosing = false; mTextOutlineMode = ndsPrevOutline; mNdsFontPref = ndsPrevFont; return; }
            ap = mPs3OptCloseAnim;
        }
    } else {
        if (mPs3DlgActive) { mPs3DlgClosing = false;
            mPs3DlgAnim += (1.0f - mPs3DlgAnim) * (1.0f - expf(-13.0f * dt));
            if (mPs3DlgAnim > 0.999f) mPs3DlgAnim = 1.0f; ap = mPs3DlgAnim;
        } else {
            mPs3DlgCloseAnim -= mPs3DlgCloseAnim * (1.0f - expf(-13.0f * dt));
            if (mPs3DlgCloseAnim < 0.02f) { mPs3DlgCloseAnim = 0.0f; mPs3DlgClosing = false; mTextOutlineMode = ndsPrevOutline; mNdsFontPref = ndsPrevFont; return; }
            ap = mPs3DlgCloseAnim;
        }
    }
    if (ap < 0.999f) mDisplayDirty = true;

    // ---- gather the visible rows + title + selection from the active modal ----
    struct Row { std::string label; bool hasSub; bool start; int swatch = -1; int real = -1; };
    std::vector<Row> rows; std::string title; int sel = 0;
    bool slider = false;
    const bool subOpen = optSrc && mPs3OptSubOpen && mPs3OptSel >= 0 && mPs3OptSel < (int)mPs3OptSubRows.size()
                         && !mPs3OptSubRows[mPs3OptSel].empty();
    if (optSrc) {
        if (subOpen) {
            for (const auto& sr : mPs3OptSubRows[mPs3OptSel]) rows.push_back({ trDyn(sr.label.c_str()), false, false });
            sel = mPs3OptSubSel;
            title = (mPs3OptSel < (int)mPs3OptLabels.size()) ? trDyn(mPs3OptLabels[mPs3OptSel].c_str()) : trDyn("Options");
        } else {
            int n = (int)mPs3OptLabels.size();
            for (int i = 0; i < n; i++) {
                if (i < (int)mPs3OptSep.size() && mPs3OptSep[i]) continue;   // skip separators (settings list has none)
                if (i == mPs3OptSel) sel = (int)rows.size();
                rows.push_back({ trDyn(mPs3OptLabels[i].c_str()),
                                 (i < (int)mPs3OptHasSub.size() && mPs3OptHasSub[i]) != 0,
                                 (i < (int)mPs3OptStart.size() && mPs3OptStart[i]) != 0 });
                rows.back().real = i;
            }
            title = mPs3OptCtxLabel.empty() ? trDyn("Options") : trDyn(mPs3OptCtxLabel.c_str());
        }
    } else {
        title = mPs3DlgTitle.empty() ? trDyn("Options") : trDyn(mPs3DlgTitle.c_str());
        slider = mPs3DlgSlider && mPs3DlgOptions.empty();
        for (size_t oi = 0; oi < mPs3DlgOptions.size(); oi++) {
            int sw = (oi < mPs3DlgSwatch.size()) ? mPs3DlgSwatch[oi] : -1;
            rows.push_back({ trDyn(mPs3DlgOptions[oi].c_str()), false, false, sw });
        }
        sel = mPs3DlgSel;
    }
    int n = (int)rows.size();
    if (sel < 0) sel = 0; if (n > 0 && sel >= n) sel = n - 1;

    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto Y = [&](float d){ return offY + d * scale; };
    auto S = [&](float v){ return v * scale; };
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
    const float lh = fmaxf(1.0f, S(1.0f));

    // dark scanline background (#383838 base, #414141 alternate rows) + darker header band.
    drawQuad(rx, ry, rw, rh, 0.220f, 0.220f, 0.220f, 1.0f);
    for (float yy = ry; yy < ry + rh; yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.255f, 0.255f, 0.255f, 1.0f);
    drawQuad(rx, ry, rw, Y(23.0f) - ry, 0.188f, 0.188f, 0.188f, 1.0f);
    for (float yy = ry; yy < Y(23.0f); yy += S(2.0f)) drawQuad(rx, yy, rw, lh, 0.220f, 0.220f, 0.220f, 1.0f);
    { float fs = S(13.0f) / (float)FONT_CHAR_H; drawText(title.c_str(), X(6.0f), Y(4.0f), fs, 0.984f, 0.984f, 0.984f, 1.0f); }
    for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) {   // web dashed rule (settings.js): 1px #828282 + 1px #717171, then 2px gap
        drawQuad(xx,             Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.510f, 0.510f, 0.510f, 1.0f);
        drawQuad(xx + S(1.0f),   Y(21.0f), fmaxf(1.0f, S(1.0f)), lh, 0.443f, 0.443f, 0.443f, 1.0f);
    }

    // Rows pick and apply, a drag steps the pick, the slider follows a drag or a tap, Back and OK
    // press their buttons. None while the panel closes.
    const bool tz = ndsZonesLive() && (optSrc ? mPs3OptActive : mPs3DlgActive);
    auto rowPick = [this, optSrc, subOpen](int i, int real) {
        if (optSrc) {
            const bool so = mPs3OptSubOpen && mPs3OptSel >= 0 && mPs3OptSel < (int)mPs3OptSubRows.size()
                            && !mPs3OptSubRows[mPs3OptSel].empty();
            if (!mPs3OptActive || so != subOpen) return false;
            if (subOpen) { if (i >= (int)mPs3OptSubRows[mPs3OptSel].size()) return false; mPs3OptSubSel = i; }
            else { if (real < 0 || real >= (int)mPs3OptLabels.size()) return false; mPs3OptSel = real; }
        } else {
            if (!mPs3DlgActive || i >= (int)mPs3DlgOptions.size()) return false;
            mPs3DlgSel = i;
        }
        mDisplayDirty = true;
        return true;
    };
    if (slider) {
        // Numeric slider (GammaShader / bound value): a centred value read-out + a favColour
        // track with a thumb; L/R (delegated to ps3DlgNav) moves the value. Range from the dialog.
        float mn = mPs3DlgSldMin, mx = mPs3DlgSldMax, v = mPs3DlgSldVal;
        float t = (mx > mn) ? (v - mn) / (mx - mn) : 0.0f; if (t < 0.0f) t = 0.0f; if (t > 1.0f) t = 1.0f;
        char buf[32];
        if (mPs3DlgSldScale <= 0) snprintf(buf, sizeof(buf), "%d", (int)lroundf(v));
        else snprintf(buf, sizeof(buf), "%.*f", mPs3DlgSldScale, v);
        { float fs = S(30.0f) / (float)FONT_CHAR_H, tw = measureText(buf, fs);
          drawText(buf, cx - tw * 0.5f, Y(74.0f), fs, 0.984f, 0.984f, 0.984f, 1.0f); }
        const float tX = X(40.0f), tW = X(216.0f) - X(40.0f), tY = Y(120.0f), tH = S(8.0f);
        drawRoundedRect(tX, tY, tW, tH, S(3.0f), 0.125f, 0.125f, 0.125f, 1.0f);
        { float sr = 0.094f, sg = 0.573f, sb = 0.922f; ndsRecolor(sr, sg, sb);   // slider fill -> accent
          drawRoundedRect(tX, tY, tW * t, tH, S(3.0f), sr, sg, sb, 1.0f); }
        float thx = tX + tW * t; drawNdsGlossyBtn(thx - S(7.0f), tY - S(7.0f), S(14.0f), S(22.0f), S(4.0f), true);
        const float range = mx - mn, stepV = mPs3DlgSldStep > 0.0f ? mPs3DlgSldStep : range / 100.0f;
        const int steps = (range > 0.0f && stepV > 0.0f) ? std::max(1, (int)lroundf(range / stepV)) : 0;
        if (tz && steps > 0) {
            const TouchRect track{tX - S(8.0f), Y(104.0f), tW + S(16.0f), Y(140.0f) - Y(104.0f)};
            mTouch.scroll(track, TouchZones::kAcross, fmaxf(1.0f, tW / (float)steps), [this, stepV](int dir) {
                if (mTouch.flinging()) return false;
                const float before = mPs3DlgSldVal;
                ndsSliderTouchSet(mPs3DlgSldVal - (float)dir * stepV);
                return mPs3DlgSldVal != before;
            });
            const int segs = std::min(steps + 1, 48);
            for (int k = 0; k < segs; k++) {
                const float x0 = tW * (float)k / (float)segs, x1 = tW * (float)(k + 1) / (float)segs;
                const float v = mn + range * (x0 + x1) * 0.5f / tW;
                mTouch.tap({tX + x0, track.y, x1 - x0, track.h}, [this, v]() { ndsSliderTouchSet(v); });
            }
        }
    } else if (n > 0) {
        // glossy list buttons x34 w186 h24; centred when they fit, else scroll at pitch 32.
        const float bh = 24.0f, bw = 186.0f, bx = 34.0f, listTop = 30.0f, listBot = 168.0f;
        const int fitRows = (int)((listBot - listTop) / 32.0f);
        const bool scrolling = n > fitRows;
        const float pitch = scrolling ? 32.0f : (n >= 4 ? 32.0f : 40.0f);
        float top0;
        if (scrolling) {
            float targetScroll = (float)sel - (float)(fitRows / 2);
            if (targetScroll < 0.0f) targetScroll = 0.0f;
            if (targetScroll > (float)(n - fitRows)) targetScroll = (float)(n - fitRows);
            float k = 1.0f - powf(1.0f - 0.4f, fmaxf(0.0f, fminf(0.1f, mFrameDt)) * 60.0f);
            mNdsSubScroll += (targetScroll - mNdsSubScroll) * k;
            if (fabsf(mNdsSubScroll - targetScroll) < 0.01f) mNdsSubScroll = targetScroll; else mDisplayDirty = true;
            top0 = listTop;
        } else { mNdsSubScroll = 0.0f; top0 = roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f); }
        const TouchRect listBox{X(bx), Y(listTop), S(bw), Y(listBot) - Y(listTop)};
        if (tz && scrolling) {
            std::vector<int> reals;
            for (const Row& r : rows) reals.push_back(r.real);
            mTouch.scroll(listBox, TouchZones::kUpDown, S(pitch), [this, rowPick, reals, optSrc, subOpen](int dir) {
                int cur = -1;
                if (!optSrc) cur = mPs3DlgSel;
                else if (subOpen) cur = mPs3OptSubSel;
                else for (int k = 0; k < (int)reals.size(); k++) if (reals[k] == mPs3OptSel) cur = k;
                const int ns = cur + dir;
                return cur >= 0 && ns >= 0 && ns < (int)reals.size() && rowPick(ns, reals[ns]);
            });
        }
        for (int i = 0; i < n; i++) {
            float rowY = top0 + ((float)i - mNdsSubScroll) * pitch;
            if (rowY + bh < listTop - 1.0f || rowY > listBot + 1.0f) continue;
            // The tap zone is the row's whole pitch (the 8 units between the glossy buttons are
            // part of the row above or below), so a finger between two buttons still picks one.
            if (tz) mTouch.tap(TouchRect{X(bx), Y(rowY - (pitch - bh) * 0.5f), S(bw), S(pitch)}.clippedTo(listBox), [this, rowPick, optSrc, i, real = rows[i].real]() {
                if (!rowPick(i, real)) return;
                if (optSrc) xmbOptEnter(); else ps3XmbSelect();
            });
            float _sr, _sg, _sb;
            if (rows[i].swatch >= 0 && ps3SwatchColor(rows[i].swatch, _sr, _sg, _sb)) {
                // Colour-chooser swatch: fill the row with the actual colour (no grey glossy drop
                // shadow), the name in luminance-contrasting ink, selected row gets a white ring.
                float bx2 = X(bx), by2 = Y(rowY), bw2 = S(bw), bh2 = S(bh), rr = S(5.0f);
                if (i == sel) drawRoundedRect(bx2 - S(2.5f), by2 - S(2.5f), bw2 + S(5.0f), bh2 + S(5.0f), rr + S(2.0f), 0.984f, 0.984f, 0.984f, 1.0f);
                drawRoundedRect(bx2, by2, bw2, bh2, rr, _sr, _sg, _sb, 1.0f);
                const std::string& lbl = rows[i].label;
                float fs = S(13.0f) / (float)FONT_CHAR_H, tw = measureText(lbl.c_str(), fs);
                float mw = S(bw - 16.0f); if (tw > mw) { fs *= mw / tw; tw = measureText(lbl.c_str(), fs); }
                float lum = 0.299f * _sr + 0.587f * _sg + 0.114f * _sb;
                float tc = (lum > 0.55f) ? 0.0f : 1.0f;
                drawText(lbl.c_str(), cx - tw * 0.5f, Y(rowY + 6.0f), fs, tc, tc, tc, 1.0f);
                continue;
            }
            drawNdsGlossyBtn(X(bx), Y(rowY), S(bw), S(bh), S(5.0f), i == sel);
            const std::string& lbl = rows[i].label;
            const GLuint rowIcon = ps3DlgRowIcon(optSrc ? -1 : i);
            const float iconW = rowIcon ? S(14.0f) : 0.0f, iconGap = rowIcon ? S(4.0f) : 0.0f;
            float fs = S(13.0f) / (float)FONT_CHAR_H, tw = measureText(lbl.c_str(), fs);
            float maxW = S(bw - (rows[i].hasSub ? 34.0f : 16.0f)) - iconW - iconGap; if (tw > maxW) { fs *= maxW / tw; tw = measureText(lbl.c_str(), fs); }
            float ic = (i == sel) ? 1.0f : 0.157f;
            const float lx = cx - (tw + iconW + iconGap) * 0.5f;
            if (rowIcon) drawIconTex(rowIcon, lx, Y(rowY + 5.0f), iconW, iconW, ic, ic, ic, 1.0f);
            drawText(lbl.c_str(), lx + iconW + iconGap, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
            if (rows[i].hasSub) { float afs = S(13.0f) / (float)FONT_CHAR_H, aw = measureText(">", afs);
                drawText(">", X(bx + bw - 14.0f) - aw * 0.5f, Y(rowY + 6.5f), afs, ic, ic, ic, 1.0f); }
            if (rows[i].start) { float pfs = S(9.0f) / (float)FONT_CHAR_H; const char* pill = "START";
                float pw = measureText(pill, pfs); float px = X(bx + bw - 8.0f) - pw - S(6.0f);
                drawQuad(px - S(4.0f), Y(rowY + 4.5f), pw + S(8.0f), S(15.0f), 0.0f, 0.0f, 0.0f, 0.28f);
                drawText(pill, px, Y(rowY + 6.5f), pfs, 0.90f, 0.90f, 0.90f, 1.0f); }
        }
        if (scrolling) {
            drawQuad(X(250.0f), Y(32.0f), S(6.0f), Y(154.0f) - Y(32.0f), 0.125f, 0.125f, 0.125f, 1.0f);
            float trackH = Y(154.0f) - Y(34.0f);
            float thumbH = trackH * (float)fitRows / (float)n;
            float thumbY = Y(34.0f) + (trackH - thumbH) * (mNdsSubScroll / (float)(n - fitRows));
            drawQuad(X(250.0f), thumbY, S(5.0f), thumbH, 0.827f, 0.827f, 0.827f, 1.0f);
        }
    }
    // bottom hint bar (Back / OK).
    drawQuad(rx, Y(171.0f), rw, lh, 0.443f, 0.443f, 0.443f, 1.0f);
    { const int NB = 14; float bandH = (Y(186.0f) - Y(172.0f)) / (float)NB;
      for (int b = 0; b < NB; b++) { float t = (float)b / (float)(NB - 1); float c = 0.349f * (1.0f - t) + 0.188f * t;
          drawQuad(rx, Y(172.0f) + (float)b * bandH, rw, bandH + 0.6f, c, c, c, 1.0f); }
      drawQuad(rx, Y(186.0f), rw, Y(192.0f) - Y(186.0f), 0.188f, 0.188f, 0.188f, 1.0f); }
    { float fs = S(11.0f) / (float)FONT_CHAR_H; drawText(trDyn("Back"), X(8.0f), Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      const char* okTr = trDyn("OK"); float tw = measureText(okTr, fs); drawText(okTr, X(248.0f) - tw, Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
      if (tz) {
          const float bw0 = measureText(trDyn("Back"), fs);
          touchButtonZone(BTN_EAST, {X(0.0f), Y(171.0f), X(8.0f) + bw0 + S(8.0f) - X(0.0f), Y(192.0f) - Y(171.0f)});
          touchButtonZone(BTN_SOUTH, {X(240.0f) - tw, Y(171.0f), X(256.0f) - X(240.0f) + tw, Y(192.0f) - Y(171.0f)});
      } }

    if (ap < 0.999f) drawQuad(rx, ry, rw, rh, 0.0f, 0.0f, 0.0f, 1.0f - ap);   // fade in/out from black
    mTextOutlineMode = ndsPrevOutline;
    mNdsFontPref = ndsPrevFont;
}

// DSi message-box DIALOG (user redesign): confirmations like System Update or "exit settings"
// render as the DSi light message box - a rounded panel that slides up, a title, the body
// text, and glossy Yes/No (or OK) buttons - over the dimmed carousel. Reads mPs3DlgTitle /
// mPs3DlgBody / mPs3DlgOptions / mPs3DlgSel; D-pad nav is delegated (ps3DlgNav), touch via
// ndsDialogTouch. kind-0 dialogs close instantly, so only the open slide is animated.
void NanoMenu::renderNdsDialog(float rx, float ry, float rw, float rh) {
    setUiBlend();
    ensureNdsAssets();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi menu text is flat (no drop shadow / outline)
    float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
    mPs3DlgClosing = false;
    mPs3DlgAnim += (1.0f - mPs3DlgAnim) * (1.0f - expf(-15.0f * dt));
    if (mPs3DlgAnim > 0.999f) mPs3DlgAnim = 1.0f; else mDisplayDirty = true;
    const float ap = mPs3DlgAnim, ease = ap * ap * (3.0f - 2.0f * ap);

    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto S = [&](float v){ return v * scale; };
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
    auto Y = [&](float d){ return offY + d * scale; };

    NdsPal dp = ndsPal();

    // scrim over the carousel behind.
    drawQuad(rx, ry, rw, rh, 0.0f, 0.0f, 0.0f, 0.42f * ap);

    // panel x16 y18 w224 h156, sliding up from y118 into place.
    const float byTgt = 18.0f, byOff = 118.0f;
    const float by = byOff + (byTgt - byOff) * ease;
    const float px = X(16.0f), pw = S(224.0f), pyTop = Y(by), ph = S(156.0f);
    // A tap on the scrim cancels; on a dialog without a choice, a tap on the panel is OK.
    const bool tz = ndsZonesLive() && mPs3DlgActive;
    if (tz) {
        mTouch.block({rx, ry, rw, rh}, [this]() { if (mPs3DlgActive) { ps3XmbBack(); mDisplayDirty = true; } });
        TouchZones::Action panelTap;
        if (mPs3DlgOptions.size() <= 1)
            panelTap = [this]() {
                if (!mPs3DlgActive || mPs3DlgOptions.size() > 1) return;
                mPs3DlgSel = 0; ps3XmbSelect(); mDisplayDirty = true;
            };
        mTouch.block({px, pyTop, pw, ph}, panelTap);
    }
    // DSi dialog panel: the real msk_dialog_BG sprite (white body + favColour-blue border with
    // corner AA), 224x156 at x16 - matches the web `dialog_box_<favColor>` exactly (favColour 11 =
    // blue = the device default). Falls back to the flat rounded rects if the sprite is missing.
    // The white sprite is skipped in the dark theme (a white body would defeat it): the procedural
    // path below rebuilds the panel with the dark body from the palette.
    static GLuint gDsiDialogTex = 0;
    if (!gDsiDialogTex) gDsiDialogTex = ndsLoadTex("dialog_box_blue");
    if (gDsiDialogTex && ndsAccentIsDefault() && !mNdsDark) {
        drawIconTex(gDsiDialogTex, px, pyTop, pw, ph, 1.0f, 1.0f, 1.0f, ap);   // colour-preserving blue sprite
    } else {
        // Non-Original accent, the dark theme, or a missing sprite: a procedural panel with an
        // ACCENT-coloured border around the body (light in the light theme, dark in the dark theme),
        // so the dialog frame follows the Colour setting too. The sprite's own white body cannot be
        // tinted without staining it, hence the rebuild.
        float br, bg, bb; ndsAccentRGB(br, bg, bb);
        drawRoundedRect(px, pyTop + S(3.0f), pw, ph, S(6.0f), 0.05f, 0.05f, 0.05f, 0.55f * ap);   // drop shadow
        drawRoundedRect(px, pyTop, pw, ph, S(6.0f), br, bg, bb, ap);                              // accent border
        drawRoundedRect(px + S(2.0f), pyTop + S(2.0f), pw - S(4.0f), ph - S(4.0f), S(5.0f), dp.dlgBg, dp.dlgBg, dp.dlgBg, ap);  // body
    }

    // title: flat DSi ink, no drop shadow (the real DSi message-box title is flat dark grey).
    if (!mPs3DlgTitle.empty()) {
        const char* t = trDyn(mPs3DlgTitle.c_str());
        // DSi dialog title = Fonts.m (cap-height 10 DS); the DSVec face hits cap 10 at S(13)
        // (the same size the carousel name-box title was validated at). S(15) read oversized.
        float fs = S(13.0f) / (float)FONT_CHAR_H, tw = measureText(t, fs);
        if (tw > pw - S(12.0f)) { fs *= (pw - S(12.0f)) / tw; tw = measureText(t, fs); }   // shrink a long title to the panel
        float tx = cx - tw * 0.5f, ty = Y(by + 54.0f - 18.0f);
        drawText(t, tx, ty, fs, dp.dlgInk, dp.dlgInk, dp.dlgInk, ap);
    }
    // body text, word-wrapped. A confirm dialog (Yes/No) keeps its short paragraph centred; an
    // info dialog (single OK - System Information, music tags, ...) can be long, so it top-anchors
    // and PAGINATES with L/R (bottom corners) instead of truncating.
    const bool infoStyle = ((int)mPs3DlgOptions.size() <= 1);
    mNdsInfoPageCount = 1;   // stays 1 unless the info body overflows (below)
    if (!mPs3DlgBody.empty()) {
        const char* body = trDyn(mPs3DlgBody.c_str());
        float fs = S(11.0f) / (float)FONT_CHAR_H;
        const float maxW = pw - S(28.0f);
        std::vector<std::string> lines; std::string cur;
        std::string src(body);
        float lineH = S(13.0f);
        if (infoStyle) {
            size_t i = 0;
            auto flush = [&](){ if (!cur.empty()) { lines.push_back(cur); cur.clear(); } };
            while (i < src.size()) {
                size_t sp = src.find_first_of(" \n", i);
                std::string word = src.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
                bool nl = (sp != std::string::npos && src[sp] == '\n');
                std::string trial = cur.empty() ? word : cur + " " + word;
                if (measureText(trial.c_str(), fs) > maxW && !cur.empty()) { flush(); cur = word; }
                else cur = trial;
                if (nl) flush();
                i = (sp == std::string::npos) ? src.size() : sp + 1;
            }
            flush();
        } else {
            // A question cannot page: wrap it in smaller text to fit the band between the title and
            // the buttons. Only a body still too long at the smallest size falls to the marquee below.
            for (char c : src) if (c != '\n' || (!cur.empty() && cur.back() != '\n')) cur += c;   // no blank lines
            while (!cur.empty() && cur.back() == '\n') cur.pop_back();
            lines = wrapTextToFit(cur, fs, lineH, maxW, S(66.0f), fmaxf(fs * 0.55f, 12.0f / (float)FONT_CHAR_H));
        }
        const int total = (int)lines.size();
        // Rows that fit between the title and the buttons (leave room for the page number).
        const float bodyTopY = Y(by + 50.0f), bodyBotY = Y(by + 100.0f);
        int maxVis = (int)((bodyBotY - bodyTopY) / lineH); if (maxVis < 1) maxVis = 1;
        if (infoStyle && total > maxVis) {
            // paginate: top-anchored body, page number ABOVE the OK button, L/R pills in the
            // bottom corners (flanking the button).
            int pages = (total + maxVis - 1) / maxVis; mNdsInfoPageCount = pages;
            if (mNdsInfoPage < 0) mNdsInfoPage = 0; if (mNdsInfoPage > pages - 1) mNdsInfoPage = pages - 1;
            int first = mNdsInfoPage * maxVis, last = first + maxVis; if (last > total) last = total;
            for (int k = first; k < last; k++) {
                float tw = measureText(lines[k].c_str(), fs);
                drawText(lines[k].c_str(), cx - tw * 0.5f, bodyTopY + (float)(k - first) * lineH, fs, dp.dlgInk, dp.dlgInk, dp.dlgInk, ap);
            }
            char pg[24]; snprintf(pg, sizeof(pg), "%d / %d", mNdsInfoPage + 1, pages);
            float pf = S(9.0f) / (float)FONT_CHAR_H, pgw = measureText(pg, pf);
            drawText(pg, cx - pgw * 0.5f, Y(by + 106.0f), pf, dp.dlgInk, dp.dlgInk, dp.dlgInk, 0.72f * ap);   // above the button
            float pillY = Y(by + 132.0f);
            float lA = (mNdsInfoPage > 0) ? 1.0f : 0.3f, rA = (mNdsInfoPage < pages - 1) ? 1.0f : 0.3f;
            if (tz) mTouch.swipe({rx, ry, rw, rh}, [this](int axis, int dir) {   // a swipe left turns to the next page
                if (axis == TouchZones::kAcross && mPs3DlgActive) ndsInfoPage(-dir);
            });
            auto pill = [&](float dxc, const char* g, float act){
                float gw = measureText(g, pf);
                drawRoundedRect(X(dxc) - S(9.0f), pillY - S(1.5f), S(18.0f), S(13.0f), S(3.0f), dp.dlgInk, dp.dlgInk, dp.dlgInk, act * ap);
                drawText(g, X(dxc) - gw * 0.5f, pillY, pf, dp.dlgBg, dp.dlgBg, dp.dlgBg, act * ap);
                const int dir = dxc < 128.0f ? -1 : 1;
                if (tz) mTouch.press(TouchRect{X(dxc) - S(9.0f), pillY - S(1.5f), S(18.0f), S(13.0f)}.grownTo(S(30.0f), S(23.0f)),
                                   [this, dir]() { if (mPs3DlgActive) ndsInfoPage(dir); }); };
            pill(30.0f, "L", lA); pill(226.0f, "R", rA);
        } else if (!infoStyle && total > maxVis) {
            // Long confirm-dialog body (Yes/No, e.g. the IPTV disclaimer): AUTO-SCROLL it as a
            // ping-pong marquee between the title and the buttons, scissor-clipped to the band, so
            // the whole message is readable instead of being truncated (user request 2026-07-11).
            const float bandTop = Y(by + 46.0f), bandBot = Y(by + 112.0f);
            const float bandH = bandBot - bandTop;
            const float contentH = lineH * (float)total;
            float off = 0.0f;
            if (contentH > bandH + 0.5f) {                          // overflows the band -> scroll
                const float scrollRange = contentH - bandH;
                const float scrollT = scrollRange / (20.0f * scale);   // 20 DS px/s
                const float pause = 1.8f, cycle = 2.0f * (pause + scrollT);
                float tt = fmodf((float)mEffectTime, cycle);
                off = (tt < pause) ? 0.0f
                    : (tt < pause + scrollT) ? (tt - pause) / scrollT * scrollRange
                    : (tt < 2.0f * pause + scrollT) ? scrollRange
                    : scrollRange - (tt - 2.0f * pause - scrollT) / scrollT * scrollRange;
                mDisplayDirty = true;                              // keep the marquee animating
            }
            glEnable(GL_SCISSOR_TEST);
            // The first line starts at the band's top: room for a Thai tone mark above it.
            const float over = nanothai::hasToneMark(lines[0].c_str()) ? nanothai::aboveLine(FONT_CHAR_H * fs * ps3::gFontScale) : 0.0f;
            scissorLogicalRect(X(16.0f), bandTop - over, S(224.0f), bandH + over);
            for (int k = 0; k < total; k++) {
                float ty = bandTop + (float)k * lineH - off;
                if (ty > bandBot || ty + lineH < bandTop) continue;   // fully outside the band
                float tw = measureText(lines[k].c_str(), fs);
                drawText(lines[k].c_str(), cx - tw * 0.5f, ty, fs, dp.dlgInk, dp.dlgInk, dp.dlgInk, ap);
            }
            glDisable(GL_SCISSOR_TEST);
        } else {
            int shown = total; if (shown > maxVis + 1) shown = maxVis + 1;
            float blockH = lineH * (float)shown;
            float y0 = Y(by + 82.0f) - blockH * 0.5f;
            for (int k = 0; k < shown; k++) {
                float tw = measureText(lines[k].c_str(), fs);
                drawText(lines[k].c_str(), cx - tw * 0.5f, y0 + (float)k * lineH, fs, dp.dlgInk, dp.dlgInk, dp.dlgInk, ap);
            }
        }
    }
    // buttons (Yes x37 / No x134, or a single OK). Selected = blue glossy, else grey.
    int nOpt = (int)mPs3DlgOptions.size();
    int selOpt = mPs3DlgSel; if (selOpt < 0) selOpt = 0; if (nOpt > 0 && selOpt >= nOpt) selOpt = nOpt - 1;
    const float btnY = Y(by + 118.0f), btnH = S(32.0f), btnR = S(4.0f);
    if (otaInProgress()) {
        // Non-interactive OTA progress screen (Checking / Downloading / Reading / Preparing):
        // draw NO confirm button. It auto-advances to the reboot and a stray press is a no-op,
        // so a lone "OK" here was dead + un-DSi. Result/info dialogs (up-to-date, error) and
        // other 0-option info pages (System Information) still get their OK below.
    } else if (nOpt <= 1) {
        const char* lbl = (nOpt == 1) ? trDyn(mPs3DlgOptions[0].c_str()) : trDyn("OK");
        float bxp = X(84.0f), bwp = S(88.0f);
        drawNdsGlossyBtn(bxp, btnY, bwp, btnH, btnR, true);
        float fs = S(13.0f) / (float)FONT_CHAR_H, tw = measureText(lbl, fs);
        drawText(lbl, bxp + bwp * 0.5f - tw * 0.5f, btnY + btnH * 0.5f - S(6.5f), fs, 1.0f, 1.0f, 1.0f, ap);
        if (tz) mTouch.press({bxp, btnY, bwp, btnH}, [this]() {
            if (!mPs3DlgActive || mPs3DlgOptions.size() > 1) return;
            mPs3DlgSel = 0; ps3XmbSelect(); mDisplayDirty = true;
        });
    } else if (nOpt >= 3) {
        // Three buttons across the panel. A label too wide for its button breaks onto two lines at
        // the space that balances them best, then shrinks to fit.
        for (int i = 0; i < 3; i++) {
            const float bxp = X(kNdsDlg3BtnX[i]), bwp = S(kNdsDlg3BtnW);
            const bool s = (i == selOpt);
            drawNdsGlossyBtn(bxp, btnY, bwp, btnH, btnR, s);
            const std::string lbl = trDyn(mPs3DlgOptions[i].c_str());
            const float maxW = bwp - S(8.0f), maxH = btnH - S(4.0f);
            float fs = S(13.0f) / (float)FONT_CHAR_H, w = measureText(lbl.c_str(), fs);
            std::string l1 = lbl, l2;
            if (w > maxW) {
                for (size_t sp = lbl.find(' '); sp != std::string::npos; sp = lbl.find(' ', sp + 1)) {
                    const std::string a = lbl.substr(0, sp), b = lbl.substr(sp + 1);
                    const float m = fmaxf(measureText(a.c_str(), fs), measureText(b.c_str(), fs));
                    if (m < w) { w = m; l1 = a; l2 = b; }
                }
            }
            const int lines = l2.empty() ? 1 : 2;
            if (w > maxW && w > 0.0f) fs *= maxW / w;
            float em = fs * (float)FONT_CHAR_H;
            if (em * (float)lines > maxH) { fs *= maxH / (em * (float)lines); em = fs * (float)FONT_CHAR_H; }
            const float ic = s ? 1.0f : 0.16f;
            float ty = btnY + (btnH - em * (float)lines) * 0.5f;
            for (const std::string* ln : {&l1, &l2}) {
                if (ln->empty()) continue;
                const float tw = measureText(ln->c_str(), fs);
                drawText(ln->c_str(), bxp + bwp * 0.5f - tw * 0.5f, ty, fs, ic, ic, ic, ap);
                ty += em;
            }
            if (tz) mTouch.press({bxp, btnY, bwp, btnH}, [this, i]() {
                if (!mPs3DlgActive || i >= (int)mPs3DlgOptions.size()) return;
                mPs3DlgSel = i; ps3XmbSelect(); mDisplayDirty = true;
            });
        }
    } else {
        // Two buttons in the canonical DSi slots. Highlight the selected one.
        for (int i = 0; i < nOpt && i < 2; i++) {
            float bxp = (i == 0) ? X(37.0f) : X(134.0f), bwp = S(89.0f);
            bool s = (i == selOpt);
            drawNdsGlossyBtn(bxp, btnY, bwp, btnH, btnR, s);
            const char* lbl = trDyn(mPs3DlgOptions[i].c_str());
            float fs = S(13.0f) / (float)FONT_CHAR_H, tw = measureText(lbl, fs);
            float maxLblW = bwp - S(10.0f);
            if (tw > maxLblW && tw > 0) { fs *= maxLblW / tw; tw = measureText(lbl, fs); }   // shrink to fit the button
            float ic = s ? 1.0f : 0.16f;
            drawText(lbl, bxp + bwp * 0.5f - tw * 0.5f, btnY + btnH * 0.5f - S(6.5f), fs, ic, ic, ic, ap);
            if (tz) mTouch.press({bxp, btnY, bwp, btnH}, [this, i]() {
                if (!mPs3DlgActive || i >= (int)mPs3DlgOptions.size()) return;
                mPs3DlgSel = i; ps3XmbSelect(); mDisplayDirty = true;
            });
        }
    }
    mTextOutlineMode = ndsPrevOutline;
    mNdsFontPref = ndsPrevFont;
}

// Single-panel (or stacked) DSi home. On a true dual-panel device (RG DS) the
// render() dispatch drives renderNdsTop (primary panel) and renderNdsCarousel
// (secondary panel) directly, bypassing this. Both of those are self-contained
// (blend + assets + DSVec font pref), so this only picks the single-panel layout.
// The device rect the DSi carousel/list/side-panel renders into: in the single-panel STACKED
// layout it is the BOTTOM band (the top band holds the DS top screen), otherwise the whole panel.
// Single source of truth so touch (ndsMapTouchDs) maps into exactly what renderNds draws.
void NanoMenu::ndsCarouselRect(float& rx, float& ry, float& rw, float& rh) {
    rx = 0.0f; ry = 0.0f; rw = (float)mWidth; rh = (float)mHeight;
    if (!mNdsStack) return;
    // Gap between the two stacked screens (the DS "hinge"): persist.gammaos.nano.ndstheme.gap is a
    // percentage of the panel height (0..40, default 6). 0 = the screens meet in the middle; larger
    // values push each screen toward its edge (top/bottom snap).
    char gb[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.ndstheme.gap", gb, "6");
    float gapPct = (float)atof(gb);
    if (gapPct < 0.0f) gapPct = 0.0f; if (gapPct > 40.0f) gapPct = 40.0f;
    const float gap  = (float)mHeight * (gapPct / 100.0f);
    const float half = ((float)mHeight - gap) * 0.5f;
    ry = half + gap; rh = half;
}

// A DSi bottom-panel press (ndsPressFlash) lights up for 160 ms, mapped like ndsMapTouchDs.
void NanoMenu::drawNdsPressFlash() {
    const int64_t age = (int64_t)uptimeMillis() - mNdsFlashMs;
    if (mNdsFlashMs == 0 || age < 0 || age >= 160) return;
    float crx, cry, crw, crh; ndsCarouselRect(crx, cry, crw, crh);
    float scale = crh / 192.0f;
    if (256.0f * scale > crw + 0.5f) scale = crw / 256.0f;
    if (scale < 1e-3f) return;
    const float offY = cry + (crh - 192.0f * scale) * 0.5f, cx = crx + crw * 0.5f;
    const GLboolean blend = glIsEnabled(GL_BLEND);
    if (!blend) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
    drawQuad(cx + (mNdsFlashR.x - 128.0f) * scale, offY + mNdsFlashR.y * scale, mNdsFlashR.w * scale, mNdsFlashR.h * scale,
             1.0f, 1.0f, 1.0f, 0.28f * (1.0f - (float)age / 160.0f));
    if (!blend) glDisable(GL_BLEND);
    mDisplayDirty = true;   // frames for the fade
}

void NanoMenu::renderNds() {
    ensureNdsAssets();
    const float W = (float)mWidth, H = (float)mHeight;
    if (mNdsStack) {
        float crx, cry, crw, crh; ndsCarouselRect(crx, cry, crw, crh);   // bottom carousel band
        const float half = crh;          // the top screen and carousel band are equal height
        const float gap  = cry - crh;    // the DS "hinge" gap between them
        // Fill the hinge gap with the SAME background the bottom screen uses (the light DSi field,
        // or the custom wallpaper) so the two screens read as one continuous surface rather than the
        // wave showing through. Skipped in an in-game scrim so the dimmed app shows through the gap.
        // An effect and a wallpaper cover the whole panel, so they are drawn once, here, before both
        // halves: drawn by the lower half they would paint over the upper one.
        mNdsBackdropDone = false;
        if (!overAppScrim()) {
            if (ndsEffectActive()) {
                drawNdsEffectBackdrop();
                mNdsBackdropDone = true;
            } else if (wallpaperActive(mRenderingPanel)) {
                if (!(mRenderingPanel == 0 && drawTopVideoWallpaper())) drawWallpaperFill(mRenderingPanel);
                mNdsBackdropDone = true;
            } else if (gap > 0.5f) {
                NdsPal gp = ndsPal();
                drawQuad(0.0f, half, W, gap, gp.field, gp.field, gp.field, 1.0f);       // #f3 light field
                const float ec = 1.0f;
                drawQuad(0.0f, half, ec, gap, gp.edgeShadow, gp.edgeShadow, gp.edgeShadow, 1.0f);      // #db edge columns
                drawQuad(W - ec, half, ec, gap, gp.edgeShadow, gp.edgeShadow, gp.edgeShadow, 1.0f);
            }
        }
        renderNdsTop(0.0f, 0.0f, W, half);
        renderNdsCarousel(crx, cry, crw, crh, /*singleFull=*/false);
        mNdsBackdropDone = false;
    } else {
        renderNdsCarousel(0.0f, 0.0f, W, H, /*singleFull=*/true);
    }
}

// The DSi bottom screen (launcher carousel) drawn into a device-px rect. Contain-fit the
// 256x192 design vertically and EXPAND horizontally to fill rw (no letterbox: the bg field,
// name box and scrollbar span rw). rx/ry = top-left of the target rect.
void NanoMenu::renderNdsCarousel(float rx, float ry, float rw, float rh, bool singleFull) {
    setUiBlend();
    ensureNdsAssets();
    if (!mPs3MenuBuilt) initPs3Menu();   // the XMB hierarchy feeds the carousel tiles
    ndsSfxTick();                        // DSi interactive SFX: fire nav/drill/back/launch by state diff
    // The Time Zone and System Language selectors are full-screen. The XMB theme draws them as a
    // native-language list / 3D globe, which looks out of place inside the DSi menu; render them as
    // the DSi scrollable picker list instead (nav + apply stay on the XMB langPickerNav/tzGlobeNav/
    // close* handlers via ndsInModal). Time Zone: "GMT+hh:mm City" rows. Language: native names with
    // a live locale preview as the cursor moves (matching renderLanguagePicker).
    if (mPs3TzActive) {
        std::vector<std::string> labels; labels.reserve(mTzEntries.size());
        for (const auto& z : mTzEntries) labels.push_back(z.display);
        renderNdsPickerList(rx, ry, rw, rh, trDyn("Time Zone"), labels, mTzSelected);
        return;
    }
    if (mPs3LangActive) {
        nanoSetLocale((NanoLocale)mLangSelected);   // live locale preview as you scroll
        followCjkFace();
        std::vector<std::string> labels; labels.reserve(LOCALE_COUNT);
        for (int i = 0; i < LOCALE_COUNT; i++) labels.push_back(nanoGetLocaleInfo((NanoLocale)i).nativeName);
        renderNdsPickerList(rx, ry, rw, rh, trDyn("System Language"), labels, mLangSelected);
        return;
    }
    // Modal overlays (user redesign): the Triangle option menu and the list/slider choosers
    // replace the carousel with the DSi settings-options side panel; confirm dialogs are drawn
    // OVER the carousel at the end of this function (renderNdsDialog). Side panels return early.
    if (mPs3OptActive || mPs3OptClosing ||
        ((mPs3DlgActive || mPs3DlgClosing) && ndsDlgIsSidePanel())) {
        renderNdsSidePanel(rx, ry, rw, rh);
        drawPhotoBanner();   // setting-change / sort confirmation pill, over the DSi side panel
        return;
    }
    // DSi enter/back transition: stamp a fade whenever the nav depth changes (root -> category
    // -> submenu), so the new level fades in from black (settings.js fadeIn). The full stacked
    // parent-carousel visual is layered on top of this.
    { int depth = ndsNavDepth();
      if (mNdsPrevStackDepth < 0) mNdsPrevStackDepth = depth;
      else if (depth != mNdsPrevStackDepth) {
          if (ndsLaunchOriginMs() == 0) {
              mNdsSubTransStart = (int64_t)uptimeMillis();
              mNdsTransDir = (depth > mNdsPrevStackDepth) ? +1 : -1;   // drill down vs back up
          }
          mNdsPrevStackDepth = depth;
      } }
    // Settings screens (a drill level whose rows are all On/Off / choice settings, e.g. the Quick
    // Menu or a System Settings submenu) render as the DSi vertical LIST with each row's value inline,
    // not the horizontal carousel (user request). The depth-change fade was stamped just above, and
    // renderNdsSubmenu draws it; app/game/media levels fall through to the carousel below.
    if (ndsCurLevelIsList()) {
        renderNdsSubmenu(rx, ry, rw, rh);
        // A confirm/info dialog (kind-0) opened FROM a settings list must still draw: this list path
        // returns before the carousel's dialog dispatch below, so a dialog opened here (System
        // Information, IPTV/Radio disclaimer, Restore/Format confirms) would set mPs3DlgActive but
        // never render. Draw it OVER the list (scrim + DSi panel), matching the carousel path.
        // EXCEPTION: a game-info / User Guide page (mPs3DlgGameInfo) is NOT a message box - it is the
        // full-screen info page that spans both DS screens (top = part 1, bottom = part 2). Route it to
        // renderNdsInfoPage here too so the bottom shows the continuation, not the old cramped dialog.
        if ((mPs3DlgActive || mPs3DlgClosing) && !ndsDlgIsSidePanel()) {
            if (ndsGameInfoActive()) {
                bool topShowsInfo = mNdsStack || mNdsHadSecondary;
                renderNdsInfoPage(rx, ry, rw, rh, topShowsInfo ? /*bottom=*/2 : /*full=*/0);
            } else {
                renderNdsDialog(rx, ry, rw, rh);
            }
        }
        drawPhotoBanner();   // setting-change / sort confirmation pill over the DSi settings list
        return;
    }
    // Stacked-carousel nav: every other level (categories root, a category's items, or a submenu)
    // is a carousel. Build the category cards once.
    if (!mNdsCatCardsBuilt) ndsBuildCatCards();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;   // DSi text uses the DSVec faces
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi menu text is flat (no drop shadow / outline)
    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;   // width-limited: don't overflow
    float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;                        // carousel / chrome centre
    const float W = rw;                                     // "panel width" is the rect width here
    auto Y = [&](float dy){ return offY + dy * scale; };   // DS y -> device px (offY may shift per band below)
    auto S = [&](float v){ return v * scale; };            // DS length -> device px
    // DS-x -> device px, centred: the 256-wide DSi chrome (name box, scrollbar track,
    // L/R buttons, per-slot ticks) sits centred. On the RG DS (4:3) this is edge to edge
    // (rw == 256*scale); on wider panels the bg field fills the side margins (like the web).
    auto X = [&](float dx){ return cx + (dx - 128.0f) * scale; };

    // Single-screen (lone panel) layout: there is no separate top screen to carry the DSi status
    // bar, so ALWAYS reserve a status-bar strip (DS y2..17) pinned to the panel TOP and fit the
    // contiguous 192-tall carousel (name box + tiles + its own scrollbar at y170..192) below it.
    // Previously the strip was only carved from letterbox slack, so on a 4:3 (or wider) panel -
    // where the 4:3 carousel height-fits edge to edge with no slack - the status bar (clock /
    // Wi-Fi / Bluetooth / audio + date/time + battery) was skipped entirely (user: "we don't get
    // that on this 4:3 display"). Now the carousel is shrunk to make room: fit [17 (strip) + 192
    // (carousel)] into the height and 256 into the width, then centre the carousel in the area
    // below the strip. On a 4:3 panel the block fills the height so the carousel sits directly
    // under the strip; a narrower panel is width-limited and just adds letterbox below. The
    // scrollbar stays inside the carousel (ndsScrollOffY == offY, no split), so the tiles and the
    // scrollbar read as one contiguous list right under the status bar.
    const bool ndsSingleBands = singleFull;
    float ndsSingleStatusOffY = ry - 2.0f * scale;
    if (ndsSingleBands) {
        scale = rh / (192.0f + 17.0f);                      // reserve a 17 DS-unit strip above the carousel
        if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;   // narrow panel: width-limited, letterbox below
        const float sbTopH = 17.0f * scale;                 // status-bar strip (DS y2..17)
        ndsSingleStatusOffY = ry - 2.0f * scale;            // DS y2 -> panel top
        const float belowTop = ry + sbTopH;
        offY = belowTop + ((ry + rh - belowTop) - 192.0f * scale) * 0.5f;   // carousel centred below the strip
    }
    float ndsScrollOffY = offY;                             // contiguous: scrollbar stays within the carousel

    // background field fills the rect (no black bars): #f3f3f3 + #ebebeb dither lines
    // + #dbdbdb edge columns at the rect edges. SKIP the opaque field while this is a translucent
    // in-game overlay (an app is running behind: mOverlayMode && !mOverlayWallpaper) so the
    // darkened live app shows through (the overlay's own sOvDim clear provides the scrim, exactly
    // like the PS3 XMB in-game overlay) instead of the DSi stripe bg covering it (user request).
    const bool ndsInGameScrim = overAppScrim();
    if (!ndsInGameScrim && !mNdsBackdropDone) {
        if (ndsEffectActive()) {
            // Background Effect (Theme Settings): the effect replaces the wallpaper / flat field.
            drawNdsEffectBackdrop();
        } else if (wallpaperActive(mRenderingPanel)) {
            // Custom wallpaper fills the whole DSi bottom screen behind the carousel chrome.
            drawWallpaperFill(mRenderingPanel);
        } else {
            // Batched: the dither loop alone is ~96 full-width quads on the RG DS bottom
            // panel (480px / S(2)=5px), and each un-batched drawQuad is its own
            // glUseProgram + glUniform4f + attrib setup + glDrawArrays. Batching submits
            // the field, every dither line and both edge columns as ONE draw with
            // per-vertex colour, in the same order, so the composite is unchanged.
            // Texture-free region, so nothing can land out of z-order (drawIconTex does
            // NOT flush the batch — see the note at the scrollbar block below).
            bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
            NdsPal p = ndsPal();
            drawQuad(rx, ry, rw, rh, p.field, p.field, p.field, 1.0f);
            { float dl = S(2.0f); if (dl < 2.0f) dl = 2.0f;
              for (float y = ry; y < ry + rh; y += dl) drawQuad(rx, y, rw, fmaxf(1.0f, S(1.0f)), p.dither, p.dither, p.dither, 1.0f); }
            float ec = fmaxf(1.0f, S(1.0f));
            drawQuad(rx, ry, ec, rh, p.edgeShadow, p.edgeShadow, p.edgeShadow, 1.0f);
            drawQuad(rx + rw - ec, ry, ec, rh, p.edgeShadow, p.edgeShadow, p.edgeShadow, 1.0f);
            if (lb) endSolidBatch();
        }
    }

    // Single-screen: draw the DSi status bar pinned to the top strip (DS y2 mapped to the panel
    // top). The dual/stacked layouts draw it on their own top panel, so this is single-only.
    // Skipped in the in-game scrim so the darkened live app shows through the top strip too.
    if (ndsSingleBands && !ndsInGameScrim) drawNdsStatusBar(cx, ndsSingleStatusOffY, scale);

    // ---- carousel content from the XMB hierarchy. At the top level it is the current
    // category's items; inside a submenu it is the current stack level's items (so
    // selecting an item that opens a sub-list shows that list, driven by the same nav). ----
    // Focused level (stacked-carousel nav): the CATEGORIES at the root, else the selected
    // category's items, else the current submenu-stack level's items.
    const std::vector<Ps3Item>* items = nullptr;
    int sel = 0;
    std::string ndsCtxTitle;   // category name / submenu title -> name-box 2nd line
    if (mNdsAtRoot) {
        items = &mNdsCatCards;
        sel = mPs3CatIdx;
        ndsCtxTitle.clear();   // root: show only the category name, no "GammaOS" second line
    } else if (!mPs3Stack.empty()) {
        items = &mPs3Stack.back().items;
        sel = mPs3Stack.back().sel;
        ndsCtxTitle = mPs3Stack.back().title;
    } else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) {
        items = &mPs3Cats[mPs3CatIdx].items;
        sel = mPs3ItemIdx;
        ndsCtxTitle = mPs3Cats[mPs3CatIdx].name;
    }
    const int nItems = items ? (int)items->size() : 0;
    if (sel < 0) sel = 0;
    if (nItems > 0 && sel >= nItems) sel = nItems - 1;
    const bool tz = ndsZonesLive();
    const int depth = ndsNavDepth();

    // ---- game-launch animation state (launcher._drawLaunch): once the launch fade is
    // armed, the whole carousel freezes, the centred tile rises 5px/frame and the screen
    // washes to white. lFrames = frames (60fps) since the effect began; START=3f delay. ----
    const bool  ndsLaunching = (ndsLaunchOriginMs() > 0);
    const float lFrames = ndsLaunching
        ? (float)((int64_t)uptimeMillis() - ndsLaunchOriginMs()) / (1000.0f / 60.0f) : -1.0f;
    const bool  launchFx = ndsLaunching && lFrames >= 3.0f;    // effect visible after ~3f
    const float launchRise = launchFx ? (lFrames - 3.0f) * 5.0f : 0.0f;
    if (ndsLaunching) ensureNdsRing();

    // ---- boot/return entrance cascade (launcher._introFall): armed once per home
    // appearance (fresh process = replays on every return from an app), while not
    // launching. introFrame counts 60fps frames; done at 78. ----
    if (mNdsIntroStart == 0 && !ndsLaunching) {
        mNdsIntroStart = (int64_t)uptimeMillis();
        mNdsCamera = (float)sel;                          // start the cascade settled on the selection
    }
    float introFrame = (mNdsIntroStart > 0)
        ? (float)((int64_t)uptimeMillis() - mNdsIntroStart) / (1000.0f / 60.0f) : 1e9f;
    const bool introActive = !ndsLaunching && introFrame < 78.0f;
    // chrome (name box + frame + START) hard-pops/fades in only after the icons settle
    // (~frame 59), cross-fading up from the "Nintendo DSi Menu" watermark over ~8f.
    float chromeA = introActive ? fmaxf(0.0f, fminf(1.0f, (introFrame - 59.0f) / 8.0f)) : 1.0f;

    // ---- animated carousel camera. Three owners, in priority: a finger scrub (camera
    // set 1:1 in ndsTouchFrame), a release momentum fling (0.85/frame ease-out then snap,
    // launcher.update), or the D-pad nav slide (fixed 7px/frame in a 58px/slot space). ----
    float target = (nItems == 0) ? 0.0f : (float)sel;
    { float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
      const float fdt = dt * 60.0f;                                   // frames elapsed (web is per-frame @60fps)
      const float camMax = (nItems > 0) ? (float)(nItems - 1) : 0.0f;
      if (ndsLaunching) {
          /* frozen: the launch owns the scene */
      } else if (mNdsScrubbing) {
          if (mNdsCamera < 0.0f) mNdsCamera = 0.0f;
          if (mNdsCamera > camMax) mNdsCamera = camMax;               // finger owns it; just clamp
      } else if (mNdsFlingVel != 0.0f) {
          mNdsCamera += mNdsFlingVel * fdt;                           // coast
          mNdsFlingVel *= powf(0.85f, fdt);                          // ease-out decay
          if (mNdsCamera <= 0.0f)   { mNdsCamera = 0.0f;   mNdsFlingVel = 0.0f; }
          if (mNdsCamera >= camMax) { mNdsCamera = camMax; mNdsFlingVel = 0.0f; }
          if (fabsf(mNdsFlingVel) < 0.02f) mNdsFlingVel = 0.0f;
          if (mNdsFlingVel == 0.0f) {                                 // glide finished -> commit the slot, then
              // let the linear nav-slide ease the last fraction in. The web snap()
              // (launcher.js 510-516) does NOT hard-set the camera: it sets selected +
              // targetCamera = round(camera) and update()'s 7px/58px-slot slide walks the
              // camera the remaining <0.5 slot smoothly. Hard-setting mNdsCamera here popped
              // that fraction (up to ~29px) in one frame. Leave mNdsCamera fractional so the
              // else-branch below eases it to the committed slot next frames, exactly as the web.
              int snap = (int)lroundf(mNdsCamera);
              if (snap < 0) snap = 0; if (snap > (int)camMax) snap = (int)camMax;
              ndsCommitSelect(snap);
          }
      } else if (mNdsFastScroll) {
          // FAST momentum scroll (scrollbar blank-track press, launcher.scrollTo + update
          // fastScroll): ease-out ~40% of the remaining distance per frame so a far jump
          // crosses in ~0.15s then decelerates in - NOT the slow 7px/frame nav slide and
          // NOT an instant snap. Framerate-scaled to the web's per-60fps-frame k.
          float k = 1.0f - powf(1.0f - 0.40f, fdt);
          mNdsCamera += (target - mNdsCamera) * k;
          if (fabsf(mNdsCamera - target) < 0.03f) { mNdsCamera = target; mNdsFastScroll = false; }
      } else {
          if (fabsf(mNdsCamera - target) > 8.0f) mNdsCamera = target; // snap big jumps (startup / category switch)
          float step = (7.0f / 58.0f) * fdt;                          // slots this frame
          if (mNdsCamera < target)      { mNdsCamera += step; if (mNdsCamera > target) mNdsCamera = target; }
          else if (mNdsCamera > target) { mNdsCamera -= step; if (mNdsCamera < target) mNdsCamera = target; }
      } }
    const float camera = mNdsCamera;
    const bool scrubOwns = mNdsScrubbing || (mNdsFlingVel != 0.0f);
    bool camMoving = scrubOwns || introActive || ndsLaunching || fabsf(camera - target) > 0.001f;
    if (camMoving) mDisplayDirty = true;       // keep animating until settled
    // during a scrub/fling the name box + frame reflect the item under the centre cursor
    // (launcher._displaySelected), not the stale committed selection.
    int centerSlot = scrubOwns ? (int)lroundf(camera) : sel;
    if (centerSlot < 0) centerSlot = 0;
    if (nItems > 0 && centerSlot >= nItems) centerSlot = nItems - 1;
    // web _displaySelected(): the name box + top container reflect the slot under the centre
    // cursor and HARD-SWAP (never cross-fade) at 42/58 of a D-pad slide - the outgoing title
    // stays crisp until the incoming card is ~72% centred, then flips. A finger scrub tracks
    // round(camera). Published to mNdsDispSel for renderNdsTop.
    { int ns;
      if (scrubOwns) {
          ns = (int)lroundf(camera);
      } else if (fabsf(camera - (float)sel) < 0.001f) {
          ns = sel; mNdsSlideFrom = -1;                 // settled: slide finished
      } else {
          if (mNdsSlideFrom < 0) mNdsSlideFrom = mNdsDispSel;   // capture the slide origin
          float denom = (float)sel - (float)mNdsSlideFrom;
          float prog = (denom != 0.0f) ? (camera - (float)mNdsSlideFrom) / denom : 1.0f;
          ns = (prog >= 42.0f / 58.0f) ? sel : mNdsSlideFrom;
      }
      if (ns < 0) ns = 0;
      if (nItems > 0 && ns >= nItems) ns = nItems - 1;
      mNdsDispSel = ns; }
    // over a between-slots scrub the frame + START + name hide for the watermark
    const bool scrubHide = scrubOwns && fabsf(camera - (float)centerSlot) > 0.2f;
    // select-landing settle squash: on the frame the camera lands on a new item, the
    // blue selection frame insets [1,2,1]px over 3 frames then returns (config ANIM
    // settlePulseFrames 3 / settlePulseInset [1,2,1]).
    if (mNdsCamMoving && !camMoving) mNdsSettleT = 0.0f;   // fresh landing -> start the pulse
    mNdsCamMoving = camMoving;
    if (mNdsSettleT >= 0.0f) {
        mNdsSettleT += 60.0f * fmaxf(0.0f, fminf(0.1f, mFrameDt));
        if (mNdsSettleT >= 3.0f) mNdsSettleT = -1.0f;
        mDisplayDirty = true;
    }
    static const int kSettleInset[3] = {1, 2, 1};
    float frameInset = (mNdsSettleT >= 0.0f) ? (float)kSettleInset[(int)mNdsSettleT] : 0.0f;

    // JNCL slot spacing (config): 65px around the centre, 58px per gap after; a fractional
    // camera interpolates linearly between the integer anchors (matches launcher.js).
    auto slotAnchor = [](int n)->float {
        if (n == 0) return 0.0f;
        int s = n > 0 ? 1 : -1, a = n > 0 ? n : -n;
        return (float)s * (65.0f + (float)(a - 1) * 58.0f);
    };
    auto slotOffX = [&](float d)->float {
        float fl = floorf(d), fr = d - fl;
        return slotAnchor((int)fl) * (1.0f - fr) + slotAnchor((int)fl + 1) * fr;
    };

    // ---- scrollbar (DSi model, launcher.js _drawScrollTrack + _drawScrollbar) ----
    // grey rail y170..191; one tick PER game card (slot 0 anchor dot, slot 1 flat grey,
    // the rest beveled green dot-squares); a favColor thumb (29px pill + glossy window with
    // the per-card ticks redrawn on top so they read through the pill); and L/R arrow
    // buttons at the track ends. Exact DS coords via X()/Y()/S().
    {
        // Batched. This block is the draw-call hot spot of the whole carousel: the 22-row
        // rail gradient, one tick per item (the slot-0 anchor alone is a 4x4 grid of 1px
        // quads), the 21-stop favColor pill, the 7-band gloss window, its 4 corner pixels
        // and then the ticks redrawn through that window — on the order of 150-250
        // individual glDrawArrays per frame at a typical library size, each carrying a
        // full program bind + uniform upload + attrib setup. Batched they become one draw
        // (two when the held-thumb branch's drawRoundedRect splits it, which is correct —
        // it flushes first to keep painter order).
        //
        // Safe because the block is entirely texture- and text-free: drawRoundedRect and
        // drawText DO flush the batch before drawing, but drawIconTex does NOT, so a batch
        // must never span one. Verified: zero drawIconTex/drawText calls in this block.
        // drawNdsArrowBtn / drawNdsPillGrad use the same `lb` idiom, so they simply join
        // this batch instead of opening their own.
        bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
        // Single-screen: pin the scrollbar/navbar to the bottom strip (Y() reads offY by ref, so
        // swap it to the bottom-pinned origin for this block only, then restore for the tiles).
        float ndsSbSave = offY;
        if (ndsSingleBands) offY = ndsScrollOffY;
        // Single-screen the carousel is HEIGHT-fit and centred, so the 256-DS chrome is narrower
        // than a wide panel and the bar would sit inset with side margins. Span the bar edge to
        // edge instead: map its DS x-range (0..256) across the full panel width (SBX/SBS), keeping
        // the height-fit `scale` for heights and for the arrow button size so the arrows stay
        // intact and only the track (rail + ticks + thumb) stretches. Dual-screen already fills
        // the width, so SBX/SBS collapse to the normal X()/S() there.
        const float sbScaleX = ndsSingleBands ? (rw / 256.0f) : scale;
        const float sbX0     = ndsSingleBands ? rx : X(0.0f);
        auto SBX = [&](float dx){ return sbX0 + dx * sbScaleX; };   // DS x -> px across the full bar width
        auto SBS = [&](float v){ return v * sbScaleX; };            // DS length -> px along the bar
        // FULL-WIDTH grey rail (launcher._drawScrollTrack fills x0..256), drawn BEHIND the L/R
        // arrow buttons so there is no white gap between the bar and the arrows (user report).
        float railX = SBX(0.0f), railW = SBX(256.0f) - SBX(0.0f);
        // exact 22-row rail gradient (launcher._drawScrollTrack): dark #82 top -> #eb light
        // band -> #aa/#a2 bottom, one grey per DS row y170..191 (was a flat #d3 approximation).
        static const int rail22[22] = {130,162,211,235,235,219,219,195,211,195,211,195,
                                        170,162,170,162,170,162,162,162,170,170};
        float rowH = S(1.0f);
        for (int r = 0; r < 22; r++) { float v = (float)rail22[r] / 255.0f;
            // Dark theme: remap the light-chrome rail gradient into a dark grooved track (~0.17..0.22)
            // so the bottom slider reads as dark, not light chrome (HandyMarco report), while keeping
            // the same bevel shape (dark top / light band / mid bottom -> dark grey equivalent).
            if (mNdsDark) v = 0.10f + v * 0.13f;
            drawQuad(railX, Y(170.0f + (float)r), railW, rowH + 0.6f, v, v, v, 1.0f); }
        // one tick per slot at track-x = 33 + 5*i (launcher._drawScrollbar). Occupied slots
        // are beveled green SQUARES (#828a82 light top / #596959 dark edges+bottom); slot 0
        // is a 3D dark anchor dot; slot 1 is a flat grey block. All XMB items are occupied.
        // Per-slot tick colours: dark-on-light in the light theme; light-on-dark in the dark theme
        // so the marks stay readable on the dark grooved rail (they'd otherwise sink into it).
        const bool dk = mNdsDark;
        const float tkTopR = dk ? 0.62f : 0.510f, tkTopG = dk ? 0.66f : 0.541f, tkTopB = dk ? 0.62f : 0.510f;  // beveled square top
        const float tkEdR  = dk ? 0.50f : 0.349f, tkEdG  = dk ? 0.55f : 0.412f, tkEdB  = dk ? 0.50f : 0.349f;  // edges + bottom
        const float tkFlat = dk ? 0.62f : 0.510f;                                                             // flat first tick
        const float pillStep = ndsPillStep(nItems);
        const int   tickEvery = ndsTickEvery(pillStep);
        auto drawTick = [&](int i){
            if (i > 1 && (i % tickEvery) != 0) return;          // compressed rail: thin the ticks
            float cx = 33.0f + pillStep * (float)i;
            if (SBX(cx) > SBX(236.0f)) return;
            if (i == 0) {                                       // anchor: per-pixel 3D dot, x32..35 y180..183
                static const float an[4][4] = {   // rows y180..183, cols x32..35 (grey level /255)
                    {0.616f,0.255f,0.255f,0.616f}, {0.188f,0.380f,0.380f,0.188f},
                    {0.000f,0.137f,0.137f,0.000f}, {0.510f,0.000f,0.000f,0.510f} };
                for (int ry = 0; ry < 4; ry++) for (int cxi = 0; cxi < 4; cxi++) {
                    float v = an[ry][cxi]; if (v <= 0.0f) continue;   // 0 = transparent dot corner (keep skipping)
                    if (dk) v = 0.40f + v * 0.40f;                    // dark theme: lift the dot to a light 3D bevel
                    drawQuad(SBX(32.0f + cxi), Y(180.0f + ry), SBS(1.0f), S(1.0f), v, v, v, 1.0f);
                }
            } else if (i == 1) {                                // flat grey first tick, x(cx-1..cx+2) y179..184
                drawQuad(SBX(cx - 1.0f), Y(179.0f), SBS(4.0f), S(6.0f), tkFlat, tkFlat, tkFlat, 1.0f);
            } else {                                            // beveled green square
                drawQuad(SBX(cx - 1.0f), Y(180.0f), SBS(4.0f), S(2.0f), tkTopR, tkTopG, tkTopB, 1.0f); // #828a82 light top
                drawQuad(SBX(cx - 1.0f), Y(181.0f), SBS(1.0f), S(3.0f), tkEdR,  tkEdG,  tkEdB,  1.0f); // #596959 left edge
                drawQuad(SBX(cx + 2.0f), Y(181.0f), SBS(1.0f), S(3.0f), tkEdR,  tkEdG,  tkEdB,  1.0f); // right edge
                drawQuad(SBX(cx),        Y(182.0f), SBS(2.0f), S(2.0f), tkEdR,  tkEdG,  tkEdB,  1.0f); // dark bottom centre
            }
        };
        for (int i = 0; i < nItems; i++) drawTick(i);
        // L/R arrow buttons at the track ends (favColor pills + white embossed chevrons)
        // arrows at the thumb height (y171..192, 21 DS) over the full-width rail, with a SQUARE
        // track-facing edge (innerDS=0) so they read as flat ends of the bar; only the outer
        // corner (at the screen edge) keeps a small round (outerDS=3). User: no rounded corners
        // except on the screen edges; not taller than the bar.
        drawNdsArrowBtn(SBX(0.0f),              Y(171.0f), S(19.0f), S(21.0f), -1, 3.0f, 0.0f);
        drawNdsArrowBtn(SBX(256.0f) - S(19.0f), Y(171.0f), S(19.0f), S(21.0f), +1, 3.0f, 0.0f);
        if (tz && nItems > 0) {
            mTouch.press({SBX(0.0f), Y(170.0f), S(19.0f), S(22.0f)}, [this, depth]() { ndsTouchStep(depth, -1, false); });
            mTouch.press({SBX(256.0f) - S(19.0f), Y(170.0f), S(19.0f), S(22.0f)}, [this, depth]() { ndsTouchStep(depth, +1, false); });
            // The rail between the arrows: the pill follows a drag (no fling), a tap glides to the
            // card under the finger.
            const float railL = SBX(19.0f), railR = SBX(256.0f) - S(19.0f);
            const TouchRect rail{railL, Y(170.0f), railR - railL, S(22.0f)};
            mTouch.scroll(rail, TouchZones::kAcross, fmaxf(1.0f, SBS(pillStep)),
                          [this, depth](int dir) { return !mTouch.flinging() && ndsTouchStep(depth, -dir, true); });
            const float segDS = fmaxf(pillStep, 4.0f);
            for (float x0 = 19.0f; x0 < 237.0f; x0 += segDS) {
                const float x1 = fminf(x0 + segDS, 237.0f);
                int slot = (int)lroundf(((x0 + x1) * 0.5f - 33.0f) / pillStep);
                if (slot < 0) slot = 0; if (slot > nItems - 1) slot = nItems - 1;
                mTouch.tap({SBX(x0), Y(170.0f), SBX(x1) - SBX(x0), S(22.0f)}, [this, depth, slot]() {
                    if (ndsNavDepth() != depth || ndsInModal() || slot >= ndsFocusCount()) return;
                    if (slot != ndsFocusSel() || fabsf(mNdsCamera - (float)slot) > 0.001f) { ndsCommitSelect(slot); mNdsFastScroll = true; }
                    mDisplayDirty = true;
                });
            }
        }
        // favColor thumb over the ticks: DS left = clamp(19, 208, 19 + 5*camera); 29px wide.
        // Exactly like the web (launcher._drawScrollbar): a blue frame + a glossy interior
        // window, and the per-card ticks are REDRAWN on top of the window (clipped to it) so
        // they show through the pill. Idle = opaque glossy white (e3->fb->d3); held = the
        // pressed light-blue translucent window. Either way the ticks read through it.
        if (nItems > 0) {
            float tlDS = 19.0f + pillStep * camera;
            if (tlDS < 19.0f)  tlDS = 19.0f;
            if (tlDS > 208.0f) tlDS = 208.0f;
            float tx = SBX(tlDS), tw = SBS(29.0f);
            drawNdsPillGrad(tx, Y(171.0f), tw, S(21.0f));                        // exact 21-stop favColor frame (r=3)
            const float ixDS = tlDS + 4.0f, iwDS = 21.0f;                        // interior window (DS x)
            float ix = SBX(ixDS), iw = SBS(iwDS), iy = Y(172.0f), ih = S(19.0f);
            if (mNdsThumbHeld) {                                                 // pressed: light-blue translucent
                drawRoundedRect(ix, iy, iw, ih, S(2.0f), 0.827f, 0.882f, 0.984f, 0.58f);
            } else {
                // idle: the EXACT web glossy window (launcher._drawScrollbar), a per-DS-row
                // gloss ramp e3 / f3 / fb x9 / e3 / db / d3 / db from y172..190, with the blue
                // pill frame curving into the interior top/bottom corners (p11 top, p9 bottom)
                // so the window reads as a rounded glass inset, not a flat white block.
                // Dark theme: dim the near-white glossy ramp to a frosted mid-grey knob (~0.53..0.58)
                // so the handle reads as a raised grip on the dark rail, not a bright light-chrome pill,
                // while the favColor frame keeps it as the accent grabber.
                auto band = [&](float yds, float h, float v){ if (dk) v = 0.30f + v * 0.28f;
                    drawQuad(ix, Y(yds), iw + 0.6f, S(h) + 0.6f, v, v, v, 1.0f); };
                band(172.0f, 1.0f, 0.890f);   // e3 top edge
                band(173.0f, 2.0f, 0.953f);   // f3
                band(175.0f, 9.0f, 0.984f);   // fb solid white core (y175..183)
                band(184.0f, 1.0f, 0.890f);   // e3
                band(185.0f, 2.0f, 0.859f);   // db
                band(187.0f, 2.0f, 0.827f);   // d3 foot
                band(189.0f, 2.0f, 0.859f);   // db (interior runs to y190)
                // blue frame corners punched into the interior (p11 top / p9 bottom edge cols)
                float ec = fmaxf(1.0f, S(1.0f));
                drawQuad(ix,               Y(172.0f), ec, ec, 0.475f, 0.796f, 0.984f, 1.0f);
                drawQuad(ix + iw - ec,     Y(172.0f), ec, ec, 0.475f, 0.796f, 0.984f, 1.0f);
                drawQuad(ix,               Y(190.0f), ec, ec, 0.286f, 0.604f, 0.984f, 1.0f);
                drawQuad(ix + iw - ec,     Y(190.0f), ec, ec, 0.286f, 0.604f, 0.984f, 1.0f);
            }
            // ticks through the window: redraw the ones under the pill on top (web clips to it).
            for (int i = 0; i < nItems; i++) {
                float cxi = 33.0f + pillStep * (float)i;
                if (cxi + 2.0f < ixDS || cxi - 1.0f > ixDS + iwDS) continue;     // fully outside the window
                drawTick(i);
            }
        }
        if (lb) endSolidBatch();   // flush the rail + ticks + pill + gloss as one draw
        // Background Effect active: the track (rail, ticks, thumb) at 85 percent over the live
        // backdrop (user request) by re-blitting this frame's effect over the band at 15 percent.
        // The L/R chevron buttons at the ends are left out so they stay opaque.
        if (ndsFxOverlayReady()) {
            const float bxl = SBX(0.0f) + S(19.0f), bxr = SBX(256.0f) - S(19.0f);
            ndsFxOverlay(bxl, Y(170.0f), bxr - bxl, Y(192.0f) - Y(170.0f), 0.15f);
        }
        offY = ndsSbSave;   // restore the content-band origin for the tiles / name box below
    }

    // sliding tiles, centred on the panel centre (device px); the blue frame is a
    // stationary cursor at the centre. dcx = device-px centre of the tile. yoffDS lifts
    // the tile in DS px (negative = up): the launch rise + the boot/return intro cascade.
    auto drawTile = [&](float dcx, const Ps3Item* it, float yoffDS){
        float ty = Y(82.0f) + S(yoffDS);
        // The white "jewel case" pillow is dimmed in the dark theme (pal.tile) so the light glyphs
        // read on it instead of light-on-light; identity (white) in the light theme.
        float tt = ndsPal().tile;
        if (mNdsTileTex) drawIconTex(mNdsTileTex, dcx - S(32), ty, S(64), S(64), tt, tt, tt, 1.0f);   // tile_white sprite
        else             drawRoundedRect(dcx - S(32), ty, S(64), S(64), S(9), tt, tt, tt, 1.0f);
        if (!it) return;
        // DSi tile icon (iconTop 98 / iconSize 32, config.js). The DSi draws FLAT icons,
        // not the XMB's relit glass. Games/apps carry a full-colour iconTex (nmapTex==0)
        // drawn as-is; system items carry a mono-white iconTex + a glass nmap - draw that
        // mask as a flat DARK silhouette so it reads on the white tile (DSi-style), not
        // the wave-refracting glass. nmap-only items fall back to the glass glyph.
        // #66: a scraped ROM cover replaces the generic cartridge glyph on the tile
        // (user: boxart on the cards too). Aspect-fit into a 44x44 box centred on the
        // 64x64 pillow. romBoxartTex is async/cached and shares the Game free lifecycle.
        // DS Icons On Tiles (persist.gammaos.nano.nds.tileicon): the cartridge's own banner icon
        // stays on the tile even when the game has a scraped cover; the cover is still what the
        // top screen shows for the focused game (renderNdsTop). Requested on Discord 2026-09-27.
        // A PICO-8 cart shows its own label in place of the system glyph, like a DS game's banner
        // icon: always (Boxart on or off), pixel-exact at an integer scale of the 32 px icon.
        if (it->kind == PS3_ROM || it->kind == PS3_RECENT) {
            std::string rp;
            if (it->kind == PS3_ROM && it->a >= 0 && it->a < (int)mXmbSystems.size()
                && it->b >= 0 && it->b < (int)mXmbSystems[it->a].roms.size())
                rp = mXmbSystems[it->a].roms[it->b];
            else if (it->kind == PS3_RECENT && it->a >= 0 && it->a < (int)mXmbRecent.size())
                rp = mXmbRecent[it->a].romPath;
            if (!rp.empty() && romUsesCartArt(rp)) {
                float bar = 1.0f; GLuint bt = romBoxartTex(rp, &bar);
                if (bt) {
                    const float side = cartPixelSize(S(32.0f), S(44.0f));
                    const float cyt = Y(114.0f) + S(yoffDS);
                    drawIconTex(bt, floorf(dcx - side * 0.5f), floorf(cyt - side * 0.5f), side, side,
                                1.0f, 1.0f, 1.0f, 1.0f);
                    return;
                }
            }
        }
        if (mNdsTileIcon && (it->kind == PS3_ROM || it->kind == PS3_RECENT)) {
            std::string dsRom;
            if (ndsIsDsRomItem(*it, &dsRom)) {
                GLuint bt = ndsBannerTex(dsRom);
                if (bt) { drawIconTex(bt, dcx - S(16), Y(98.0f) + S(yoffDS), S(32), S(32), 1.0f, 1.0f, 1.0f, 1.0f); return; }
            }
        }
        if (mScrapeBoxartOn && (it->kind == PS3_ROM || it->kind == PS3_RECENT)) {
            std::string rp;
            if (it->kind == PS3_ROM && it->a >= 0 && it->a < (int)mXmbSystems.size()
                && it->b >= 0 && it->b < (int)mXmbSystems[it->a].roms.size())
                rp = mXmbSystems[it->a].roms[it->b];
            else if (it->kind == PS3_RECENT && it->a >= 0 && it->a < (int)mXmbRecent.size())
                rp = mXmbRecent[it->a].romPath;
            if (!rp.empty()) {
                float bar = 1.0f; GLuint bt = romBoxartTex(rp, &bar);
                if (bt) {
                    float box = S(44.0f), cxt = dcx, cyt = Y(114.0f) + S(yoffDS);
                    float bw = box, bh = box;
                    if (bar >= 1.0f) bh = box / bar; else bw = box * bar;
                    drawIconTex(bt, cxt - bw * 0.5f, cyt - bh * 0.5f, bw, bh, 1.0f, 1.0f, 1.0f, 1.0f);
                    return;
                }
            }
        }
        float ix = dcx - S(16), iy = Y(98.0f) + S(yoffDS), sz = S(32);
        // DS ROM: the cartridge's own banner icon replaces the generic glyph on the tile.
        // A scraped cover (handled above) always wins; this only fills the gap.
        if (mNdsTheme && (it->kind == PS3_ROM || it->kind == PS3_RECENT)) {
            std::string dsRom;
            if (ndsIsDsRomItem(*it, &dsRom)) {
                const ScrapeEntry* se = scrapeEntryFor(dsRom);
                if (!(mScrapeBoxartOn && se && !se->box.empty())) {
                    GLuint bt = ndsBannerTex(dsRom);
                    if (bt) { drawIconTex(bt, ix, iy, sz, sz, 1.0f, 1.0f, 1.0f, 1.0f); return; }
                }
            }
        }
        NdsPal gp = ndsPal();
        GLuint iconNmap = 0;
        const GLuint iconTex = videoRowIcon(*it, &iconNmap);
        if (iconTex) {
            if (it->flatOwnTint)  drawIconTex(iconTex, ix, iy, sz, sz, it->iconR, it->iconG, it->iconB, 1.0f);  // keep the item's own colour (e.g. the red loveheart)
            else if (iconNmap)    drawIconTex(iconTex, ix, iy, sz, sz, gp.glyphR, gp.glyphG, gp.glyphB, 1.0f);  // flat glyph (theme-tinted, dark on light / light on dark)
            else                  drawIconTex(iconTex, ix, iy, sz, sz, 1.0f, 1.0f, 1.0f, 1.0f);      // colour art
        }
        // Deliberately NO drawGlassIcon fallback on the DSi theme: the glass/normal-map relit look is
        // XMB-only. A builder that set only nmapTex (no colour tex) degrades to no icon, never glass.
    };
    // end-of-list boundary brackets (web _drawEndCaps): light-grey #dbdbdb rounded "["/"]"
    // just outside the first/last item (virtual slots -0.9 and totalSlots-1+0.9), y82..159,
    // scrolling with the carousel. Hidden during the intro cascade and the launch (web).
    if (nItems > 0 && !introActive && !launchFx) {
        // Six solid quads across the two caps -> one draw. Texture-free like the blocks above.
        bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
        NdsPal cp = ndsPal();
        auto drawCap = [&](float vslot, bool isRight){
            float bcx = cx + S(slotOffX(vslot - camera));
            if (bcx < rx - S(30.0f) || bcx > rx + rw + S(30.0f)) return;
            float top = Y(82.0f), bot = Y(159.0f), armW = S(6.0f), t = fmaxf(1.0f, S(3.0f));
            drawQuad(bcx - t * 0.5f, top, t, bot - top, cp.edge, cp.edge, cp.edge, 1.0f);   // vertical edge
            float armX = isRight ? bcx - armW : bcx - t * 0.5f;                          // arms toward centre
            drawQuad(armX, top,         armW, t, cp.edge, cp.edge, cp.edge, 1.0f);          // top arm
            drawQuad(armX, bot - t,     armW, t, cp.edge, cp.edge, cp.edge, 1.0f);          // bottom arm
        };
        drawCap(-0.9f, false);                              // left "["
        drawCap((float)(nItems - 1) + 0.9f, true);          // right "]"
        if (lb) endSolidBatch();
    }
    // enter/back level transition: the new line of cards slides into focus - on a drill the
    // old row falls up and the child row rises from below (dir +1 -> start below), on Back the
    // parent row drops back in from above (dir -1 -> start above), ~240ms ease-out. Replaces
    // the old black fade; all cards move together like a fresh row taking the focus.
    float transFall = 0.0f;
    if (mNdsSubTransStart > 0) {
        float el = (float)((int64_t)uptimeMillis() - mNdsSubTransStart);
        const float DUR = 240.0f, H = 130.0f;
        if (el >= DUR) mNdsSubTransStart = 0;
        else { float p = el / DUR; float ease = 1.0f - powf(1.0f - p, 3.0f);
               transFall = (mNdsTransDir >= 0 ? H : -H) * (1.0f - ease); mDisplayDirty = true; }
    }
    int base = (int)floorf(camera);
    int span = (int)(W / (2.0f * fmaxf(1.0f, S(58.0f)))) + 3;        // enough slots to fill the width
    // The card band: a drag along it browses (65 px a card, as the cards follow it), a drag up drills
    // into the centred card and a drag down walks back up a level. A tap on a side card picks it, a
    // tap on the picked card opens or launches it.
    if (tz && nItems > 0) {
        const TouchRect band{rx, Y(78.0f), rw, Y(165.0f) - Y(78.0f)};
        mTouch.swipe(band, [this, depth](int axis, int dir) {
            if (axis != TouchZones::kUpDown || ndsNavDepth() != depth || ndsInModal()) return;
            if (dir < 0) ndsNavSelect(false); else ndsNavBack();
            mDisplayDirty = true;
        });
        mTouch.scroll(band, TouchZones::kAcross, S(65.0f), [this, depth](int dir) { return ndsTouchStep(depth, dir, true); });
    }
    for (int idx = base - span; idx <= base + span; idx++) {
        if (nItems == 0 || idx < 0 || idx >= nItems) continue;
        float dcx = cx + S(slotOffX((float)idx - camera));
        if (dcx < -S(50.0f) || dcx > W + S(50.0f)) continue;
        float yoff = transFall;                             // the level-transition card drop/rise
        if (introActive) {                                  // spring-fall cascade in from off-top
            float io = ndsIntroFall(idx - centerSlot, introFrame);
            if (io <= -999.0f) continue;                    // not yet visible
            yoff = io;
        }
        if (launchFx && idx == centerSlot) yoff = -launchRise;   // the launching tile lifts off the top
        drawTile(dcx, &(*items)[idx], yoff);
        if (tz) mTouch.tap({dcx - S(32), Y(82.0f) + S(yoff), S(64), S(idx == sel ? 78.0f : 64.0f)}, [this, depth, idx]() {
            if (ndsNavDepth() != depth || ndsInModal() || idx >= ndsFocusCount()) return;
            if (idx == ndsFocusSel()) ndsNavSelect(true); else ndsCommitSelect(idx);
            mDisplayDirty = true;
        });
    }
    // sparkle ring at the fixed launch origin (128,114): one firmware cell per frame
    // (launcher_d cell_53..88), playing while the tile rises through it (launcher._drawLaunch).
    if (launchFx) {
        int rf = (int)(lFrames - 3.0f);
        if (rf >= 0 && rf <= 35 && mNdsRingTex[rf]) {       // 128x144 cell, origin baked at (64,72)
            drawIconTex(mNdsRingTex[rf], X(128.0f - 64.0f), Y(114.0f - 72.0f), S(128.0f), S(144.0f), 1.0f, 1.0f, 1.0f, 1.0f);
        }
    }
    // centre-chrome visibility: the blue frame + START + name box hide entirely during a
    // launch, a between-slots scrub, or while the scrollbar pill is held (launcher.draw),
    // and fade up over the boot/return intro (chromeA). The "Nintendo DSi Menu" watermark
    // cross-fades in their place (launcher._drawWatermark).
    const bool  hideChrome  = launchFx || scrubHide || mNdsThumbHeld;
    const float chromeAlpha = hideChrome ? 0.0f : chromeA;
    // The blue selection frame + START HARD-POP in one frame once the cascade settles (web
    // _drawCenterChrome: frameChrome = intro.frame >= 59 ? 1 : 0), NOT a fade - only the name
    // box cross-fades up with chromeA. Outside the intro both are full.
    const float frameChrome = hideChrome ? 0.0f : (introActive ? (introFrame >= 59.0f ? 1.0f : 0.0f) : 1.0f);
    const float wmA = launchFx ? 1.0f
                    : (scrubHide || mNdsThumbHeld) ? 1.0f
                    : introActive ? (1.0f - chromeA) : 0.0f;
    if (wmA > 0.004f) {                                       // faint 1.5x title-font watermark, top-centre
        const char* w = "Thimsy";                            // debranded (web app draws "Nintendo DSi Menu")
        float fs = S(20.0f) / (float)FONT_CHAR_H;
        float tw = measureText(w, fs);
        NdsPal wp = ndsPal();
        drawText(w, cx - tw * 0.5f, Y(30.0f), fs, wp.watermark, wp.watermark, wp.watermark, wmA);   // #d3d3d3
    }

    if (frameChrome > 0.004f || chromeAlpha > 0.004f) {
      const float ca = chromeAlpha;   // name box + watermark cross-fade (boot/return intro)
      const float cf = frameChrome;    // blue frame + START: hard-pop at frame 59, no fade
      // stationary centre cursor: the REAL cell_00 selection-frame sprite (glossy blue
      // border + START platform, transparent centre) over the centred tile that the loop
      // above already drew - the tile + its icon show through the frame's transparent window.
      // Firmware geometry: 64x80, top = selFrame.top(79) + 2 = 81, centred at cx.
      // Hue-rotate the blue frame sprite toward the Colour accent while keeping its gloss/shadows
      // (value-preserving, like ndsRecolor); identity at "Original". Drawn with a neutral tint so
      // the recoloured texels show verbatim, NOT the old accent/refBlue multiply that blackened them.
      GLuint frameTex = ndsFrameTexAccented();
      if (frameTex) {
          // settle squash: inset both sides + shrink the height a touch (web _drawCenterChrome).
          float fi = S(frameInset);
          drawIconTex(frameTex, cx - S(32) + fi, Y(81), S(64) - 2.0f * fi, S(80) - fi, 1.0f, 1.0f, 1.0f, cf);
      } else {   // procedural fallback (bevel from the cell_00 palette) if the sprite is missing
          float o0r = 0.000f, o0g = 0.157f, o0b = 0.729f; ndsRecolor(o0r, o0g, o0b);
          float o1r = 0.094f, o1g = 0.443f, o1b = 0.984f; ndsRecolor(o1r, o1g, o1b);
          drawRoundedRect(cx - S(37), Y(79), S(74), S(74), S(13), o0r, o0g, o0b, cf);
          drawRoundedRect(cx - S(35), Y(81), S(70), S(70), S(11), o1r, o1g, o1b, cf);
          const Ps3Item* it = (nItems > 0 && centerSlot >= 0 && centerSlot < nItems) ? &(*items)[centerSlot] : nullptr;
          drawTile(cx, it, 0.0f);
      }

      // START caption (config startY 141). Measured web cap height ~10.25 DS px; nano cap
      // ~= 0.76*S so S(13.5) matches. White over the blue frame bottom.
      { const char* s = "START"; float fs = S(13.5f) / (float)FONT_CHAR_H;
        float tw = measureText(s, fs);
        drawText(s, cx - tw * 0.5f, Y(142.0f), fs, 1.0f, 1.0f, 1.0f, cf); }

      // name box (balloon): the DSi beveled white rounded rect (launcher.js _drawNameBoxBg,
      // which is procedural, not a sprite): concentric border dark #515151 -> grey bevel ramp
      // #a2a2a2/#c3c3c3/#dbdbdb -> white #fbfbfb interior. Firmware rect DS x3..252, y3..76
      // (centred DS coords via X(); edge-to-edge on the 4:3 RG DS). The centred item's label.
      { float bx = X(3.0f), bw = X(253.0f) - X(3.0f), by = Y(3.0f), bh = S(73.0f);
        NdsPal nb = ndsPal();
        drawRoundedRect(bx,           by,           bw,            bh,            S(6.0f), nb.bevel0, nb.bevel0, nb.bevel0, ca);  // #515151 outer line
        drawRoundedRect(bx + S(1.0f), by + S(1.0f), bw - S(2.0f),  bh - S(2.0f),  S(5.0f), nb.bevel1, nb.bevel1, nb.bevel1, ca);  // #a2a2a2
        drawRoundedRect(bx + S(2.0f), by + S(2.0f), bw - S(4.0f),  bh - S(4.0f),  S(4.0f), nb.bevel2, nb.bevel2, nb.bevel2, ca);  // #c3c3c3
        drawRoundedRect(bx + S(3.0f), by + S(3.0f), bw - S(6.0f),  bh - S(6.0f),  S(3.0f), nb.bevel3, nb.bevel3, nb.bevel3, ca);  // #dbdbdb
        drawRoundedRect(bx + S(4.0f), by + S(4.0f), bw - S(8.0f),  bh - S(8.0f),  S(2.0f), nb.bevel4, nb.bevel4, nb.bevel4, ca);  // #fbfbfb interior
        // Background Effect active: the balloon's white interior reads at 85 percent over the live
        // backdrop (user request). Re-blit this frame's effect over the INTERIOR only, at 15 percent,
        // so the four-step bevel border stays opaque; the text goes on top.
        if (ndsFxOverlayReady()) ndsFxOverlay(bx + S(4.0f), by + S(4.0f), bw - S(8.0f), bh - S(8.0f), 0.15f * ca);
        // Two lines like the DSi (name + publisher): the centred item's label, then its
        // category for context (launcher.js _drawNameBox is multi-line, #414141, centred).
        std::string l1, l2;
        int nameSlot = mNdsDispSel;   // web _displaySelected: hard-swaps at 42/58 of a slide
        const Ps3Item* nameItem = (items && nameSlot >= 0 && nameSlot < nItems) ? &(*items)[nameSlot] : nullptr;
        if (nameItem) l1 = trDyn(nameItem->label.c_str());
        // Only a genuine data-driven settings row (PS3_DATA_LEAF: Dark Theme -> On, Screen Orientation
        // -> Landscape, Time Format -> 24-Hour Clock) shows its current value as the second line, so its
        // state is readable while scrolling without opening it. Game systems (a rom count, "Game Boy
        // Color / 3") and the Game Systems editor rows (an enabled state, "NES / On") also carry a value
        // but read as nonsense next to a proper-noun label, so they keep the category context, as do
        // apps, games and drill-in groups (which have no value anyway).
        // The System Language value is a native language name and stays untranslated.
        l2 = (nameItem && !nameItem->value.empty() && nameItem->kind == PS3_DATA_LEAF)
                 ? (nameItem->label == "System Language" ? nameItem->value : std::string(trDyn(nameItem->value.c_str())))
                 : std::string(trDyn(ndsCtxTitle.c_str()));
        if (l1.empty()) { l1 = l2; l2.clear(); }
        if (l1.empty()) l1 = "Thimsy";
        if (!l2.empty() && l2 == l1) l2.clear();
        const float baseFs = S(13.0f) / (float)FONT_CHAR_H;   // measured web title cap ~10.5 DS px
        const float maxW = bw - S(24.0f);
        auto drawLine = [&](const std::string& s, float yc, float am){
            if (am <= 0.004f || s.empty()) return;
            float f = baseFs, tw = measureText(s.c_str(), f);
            if (tw > maxW) { f *= maxW / tw; tw = measureText(s.c_str(), f); }
            drawText(s.c_str(), cx - tw * 0.5f, yc, f, nb.ink, nb.ink, nb.ink, ca * am);   // #414141
        };
        // HARD-SWAP the label (launcher.js hard-swaps game->game via _displaySelected; only
        // populated<->empty cross-fades). ca carries the boot-intro/watermark fade only.
        float y1 = l2.empty() ? Y(31.0f) : Y(22.0f);
        drawLine(l1, y1, 1.0f);
        if (!l2.empty()) drawLine(l2, Y(40.0f), 1.0f);
      }

      // down-tab: the name box's balloon tail, drawn OVER the name box bottom (launcher._drawTab).
      // Reconstructed pixel-exact from idle.bot (y73..79): a dark #130 inverted-triangle core
      // flanked by bright #251 bevel edges with AA. Was a flat triangle pair partly hidden under
      // the name box; now the full bevelled tail shows, centred on cx (web x centred on 127.5).
      { struct TP { short y, x, v; };
        static const TP tab[] = {
          {73,121,251},{73,122,251},{73,123,251},{73,124,130},{73,125,130},{73,126,130},{73,127,130},{73,128,130},{73,129,130},{73,130,130},{73,131,251},{73,132,251},{73,133,251},
          {74,121,211},{74,122,251},{74,123,235},{74,124,162},{74,125,130},{74,126,130},{74,127,130},{74,128,130},{74,129,130},{74,130,162},{74,131,235},{74,132,251},{74,133,211},
          {75,122,211},{75,123,251},{75,124,178},{75,125,130},{75,126,130},{75,127,130},{75,128,130},{75,129,130},{75,130,178},{75,131,251},{75,132,211},
          {76,120,105},{76,121,130},{76,122,170},{76,123,251},{76,124,235},{76,125,162},{76,126,130},{76,127,130},{76,128,130},{76,129,162},{76,130,235},{76,131,251},{76,132,170},{76,133,130},{76,134,105},
          {77,125,178},{77,126,130},{77,127,130},{77,128,130},{77,129,178},
          {78,126,162},{78,127,130},{78,128,162},
          {79,126,178},{79,127,130},{79,128,178},
        };
        float pw = S(1.0f) + 0.6f;
        const bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();   // one draw, not one a pixel
        for (const TP& p : tab) { float v = (float)p.v / 255.0f;
          drawQuad(X((float)p.x), Y((float)p.y), pw, pw, v, v, v, ca); }
        if (lb) endSolidBatch();
      }

      // Back button (top-left) when inside a category/submenu: a favColour arrow pill with a
      // left chevron - a visible, tappable way to escape a level (hit-tested in ndsTouchFrame,
      // drag mode 7). Hidden at the DSi category root; fades with the chrome. Half-size (user).
      if (!mNdsAtRoot && ca > 0.4f) {
          drawNdsArrowBtn(X(4.0f), Y(4.0f), S(13.0f), S(13.0f), -1);
          if (tz) touchButtonZone(BTN_EAST, {X(0.0f), Y(0.0f), S(24.0f), S(26.0f)});
      }

      // frame notch: the grey downward chevron that continues from the tail into the frame
      // top-centre (launcher._drawFrameNotch, y77..87), pointing at the selected item. Per-
      // pixel exact, drawn over the frame; complementary to the tab (tab = centre, notch =
      // edges then the point). Was entirely missing (the tail met a bare frame edge).
      { struct NP { short y, x, v; };
        static const NP notch[] = {
          {77,120,178},{77,121,81},{77,122,162},{77,123,211},{77,131,211},{77,132,162},{77,133,81},{77,134,178},
          {78,121,105},{78,122,130},{78,123,178},{78,124,251},{78,130,251},{78,131,178},{78,132,130},{78,133,105},
          {79,122,81},{79,123,162},{79,124,211},{79,130,211},{79,131,162},{79,132,81},
          {80,122,105},{80,123,130},{80,124,178},{80,125,251},{80,126,235},{80,127,170},{80,128,235},{80,129,251},{80,130,178},{80,131,130},{80,132,105},
          {81,123,81},{81,124,162},{81,125,211},{81,126,251},{81,127,235},{81,128,251},{81,129,211},{81,130,162},{81,131,81},
          {82,123,105},{82,124,130},{82,125,178},{82,126,235},{82,127,251},{82,128,235},{82,129,178},{82,130,130},{82,131,105},
          {83,124,81},{83,125,162},{83,126,195},{83,127,235},{83,128,195},{83,129,162},{83,130,81},
          {84,124,105},{84,125,130},{84,126,162},{84,127,178},{84,128,162},{84,129,130},{84,130,105},
          {85,125,105},{85,126,170},{85,127,162},{85,128,170},{85,129,105},
          {86,125,105},{86,126,130},{86,127,170},{86,128,130},{86,129,105},
          {87,126,105},{87,127,105},{87,128,105},
        };
        float pw = S(1.0f) + 0.6f;
        const bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();   // one draw, not one a pixel
        for (const NP& p : notch) { float v = (float)p.v / 255.0f;
          drawQuad(X((float)p.x), Y((float)p.y), pw, pw, v, v, v, ca); }
        if (lb) endSolidBatch();
      }
    }

    // (the enter/back transition is now the card drop/rise above, not a black fade.)
    // A game Information page: on a device that HAS a top panel (dual, or auto-stacked single),
    // the top screen shows the cover + metadata summary and THIS (bottom) screen shows the full
    // description with L/R pagination in the bottom corners. On a true single non-stacked panel
    // there is no top, so the whole page (summary + description) renders here.
    if (ndsGameInfoActive()) {
        bool topShowsInfo = mNdsStack || mNdsHadSecondary;
        renderNdsInfoPage(rx, ry, rw, rh, topShowsInfo ? /*bottom=*/2 : /*full=*/0);
    }
    // Confirm dialog (System Update, exit settings, ...) over the carousel: the DSi message box.
    // Side-panel choosers/sliders already returned early above; this is the Yes/No button style.
    else if ((mPs3DlgActive || mPs3DlgClosing) && !ndsDlgIsSidePanel())
        renderNdsDialog(rx, ry, rw, rh);
    // launch white-wash: the DSi washes BOTH screens to white on launch. The bottom
    // (carousel) ramps over frames 3..47 (44f), linear, matching launcher.launchWhiteAlpha;
    // it stays white until nano exits and the app comes forward. mLaunchFadeStart is the
    // effect origin (shared with pollInput's exit gate; see the theme-aware threshold there).
    if (ndsLaunching) {
        float fa = (lFrames - 3.0f) / 44.0f;
        if (fa < 0.0f) fa = 0.0f;
        if (fa > 1.0f) fa = 1.0f;
        drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, fa);
        mDisplayDirty = true;
    }
    // Boot hand-off: the carousel FADES IN from white over the first ~21 intro frames
    // (the boot's enter cover ended on full white; this continues it out) so the menu
    // dissolves in from white as the cards drop, matching the web menu-enter.
    if (introActive && introFrame < 21.0f) {
        float wf = 1.0f - introFrame / 21.0f;
        if (wf > 0.0f) { drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, wf); mDisplayDirty = true; }
    }
    // Sort / Group / Folder-view change banner (Y), on TOP of the carousel so it shows in the DSi
    // theme too (the XMB path draws it in renderPs3Xmb; drawn last here for the same feedback).
    drawPhotoBanner();
    mTextOutlineMode = ndsPrevOutline;   // restore the caller's text outline mode
    mNdsFontPref = ndsPrevFont;   // restore the caller's font preference
}

// A scrollbar L/R arrow button (device-px rect): a favColor-blue glossy pill with a white
// embossed chevron pointing toward `dir` (-1 = left, +1 = right). Approximates the web
// _scrollArrowBtnVec (favColor gradient pill + white chevron over an accent shadow face).
// The exact 21-stop vertical favColour gradient pill (launcher.js _scrollArrowBtnVec /
// _drawThumbVec: grad = LAUNCHER_UC0B[favColor] indices [9,10,11,10,9,8,8,7,7,7,6,4,4,4,
// 4,4,5,5,6,7,8]). Blue (bank 11, the DSi default): light specular top, dark body, a
// lighter bottom rim. Drawn as 21 horizontal rows with the corner rows inset for the pill.
void NanoMenu::drawNdsPillGrad(float x0, float y0, float wpx, float hpx,
                               float radLeftDS, float radRightDS,
                               bool flat, float fr, float fg, float fb) {
    static const float g[21][3] = {
        {0.286f,0.604f,0.984f},{0.380f,0.698f,0.984f},{0.475f,0.796f,0.984f},  // p9 p10 p11
        {0.380f,0.698f,0.984f},{0.286f,0.604f,0.984f},{0.188f,0.510f,0.984f},  // p10 p9 p8
        {0.188f,0.510f,0.984f},{0.094f,0.443f,0.984f},{0.094f,0.443f,0.984f},  // p8 p7 p7
        {0.094f,0.443f,0.984f},{0.000f,0.349f,0.953f},{0.000f,0.220f,0.827f},  // p7 p6 p4
        {0.000f,0.220f,0.827f},{0.000f,0.220f,0.827f},{0.000f,0.220f,0.827f},  // p4 p4 p4
        {0.000f,0.220f,0.827f},{0.000f,0.286f,0.890f},{0.000f,0.286f,0.890f},  // p4 p5 p5
        {0.000f,0.349f,0.953f},{0.094f,0.443f,0.984f},{0.188f,0.510f,0.984f},  // p6 p7 p8
    };
    // Recolour the favColour gradient toward the Colour accent (identity at "Original"); the flat
    // grey-rim pass keeps its literal grey. Done once into a local copy, before the interpolation.
    float gAcc[21][3];
    const float (*gs)[3] = g;
    if (!flat) {
        for (int i = 0; i < 21; i++) {
            gAcc[i][0] = g[i][0]; gAcc[i][1] = g[i][1]; gAcc[i][2] = g[i][2];
            ndsRecolor(gAcc[i][0], gAcc[i][1], gAcc[i][2]);
        }
        gs = gAcc;
    }
    // Interpolate the 21 stops across ~4x sub-rows for a SMOOTH gradient (the web uses a
    // real linear gradient; discrete 1-DS-px rows band visibly at panel scale). The corners
    // are a crisp 3-DS-px radius arc (launcher._rrPath ro=3) - NOT the old aggressive
    // percentage-of-width cut, which read as over-rounded blue buttons on hardware.
    const int rows = 81;
    float rowH = hpx / (float)rows;
    const float radL = hpx * (radLeftDS  / 21.0f);        // left-corner radius in device px
    const float radR = hpx * (radRightDS / 21.0f);        // right-corner radius in device px (independent)
    auto cornerInset = [&](float yc, float rad) -> float { // circular inset for this row's top/bottom corner
        if (rad <= 0.0f) return 0.0f;
        float ins = 0.0f, dTop = yc, dBot = hpx - yc;
        if (dTop < rad) { float e = rad - dTop; ins = fmaxf(ins, rad - sqrtf(fmaxf(0.0f, rad * rad - e * e))); }
        if (dBot < rad) { float e = rad - dBot; ins = fmaxf(ins, rad - sqrtf(fmaxf(0.0f, rad * rad - e * e))); }
        return ins;
    };
    for (int r = 0; r < rows; r++) {
        float t = (float)r / (float)(rows - 1) * 20.0f;   // position across the 21 stops
        int i = (int)t; if (i > 19) i = 19; float f = t - (float)i;
        float R = gs[i][0] * (1.0f - f) + gs[i + 1][0] * f;
        float G = gs[i][1] * (1.0f - f) + gs[i + 1][1] * f;
        float B = gs[i][2] * (1.0f - f) + gs[i + 1][2] * f;
        if (flat) { R = fr; G = fg; B = fb; }             // grey-rim / flat-fill mode
        float yc = ((float)r + 0.5f) * rowH;              // row centre from the top
        float insL = cornerInset(yc, radL);              // left  corner inset (outer=3 rounded, inner=1.5 square)
        float insR = cornerInset(yc, radR);              // right corner inset (independent per side)
        drawQuad(x0 + insL, y0 + (float)r * rowH, wpx - insL - insR, rowH + 0.6f, R, G, B, 1.0f);
    }
}

// A scrollbar L/R arrow button: the exact 21-stop favColour gradient pill with a white
// embossed chevron pointing toward `dir` (-1=left, +1=right). Chevron geometry is the exact
// launcher.js _scrollArrowBtnVec: base edge at DS x5/x14, tip at x15/x4, top y177 / mid y181
// / bottom y185 within the 19x21 button; white top face over an accent shadow face (p12).
void NanoMenu::drawNdsArrowBtn(float x0, float y0, float wpx, float hpx, int dir,
                               float outerDS, float innerDS) {
    // grey #105 outer rim (launcher._scrollArrowBtnVec strokes a 0.6px rgb(105) hairline
    // around the rounded pill; the thumb has NO rim, only the arrows do). Draw it as a
    // slightly-LARGER grey rounded-rect BEHIND the FULL-SIZE gradient pill so the blue
    // button keeps its exact 21-DS height (matching the thumb + web) and the grey reads
    // as a thin outline. Insetting the pill instead shrank the arrow ~1.2 DS shorter than
    // the thumb (user report: the arrow button height did not match).
    // per-direction corner radii (DS px): OUTER = 3 (rounded), INNER track-facing = 1.5 (reads square/flush).
    // Matches launcher.js _scrollArrowBtnVec _rrPath([ro,ri,ri,ro]) for the left arrow / [ri,ro,ro,ri] for the right,
    // so the arrow reads as part of the bar (only the outer corners round; the track-facing edge is square).
    const float radLeftDS  = (dir < 0) ? outerDS : innerDS;   // left arrow: left side is outer
    const float radRightDS = (dir < 0) ? innerDS : outerDS;   // right arrow: right side is outer
    // grey #105 rim (the 0.6px rgb(105) hairline the web strokes around the pill), drawn as a flat-grey
    // copy of the SAME asymmetric pill shape BEHIND the full-size blue pill, grown outward ONLY on the
    // outer (rounded) side + top/bottom. The inner (track-facing) side stays flush so no grey seam appears
    // against the rail. The blue pill stays full 21-DS height so the arrow height still matches the thumb.
    float g = fmaxf(1.0f, hpx * (0.6f / 21.0f));
    float gx0 = (dir < 0) ? (x0 - g) : x0;                    // expand on the outer (rounded) side ONLY -
    float gw  = wpx + g;                                      // NOT vertically, so the arrow never pokes
    drawNdsPillGrad(gx0, y0, gw, hpx, radLeftDS, radRightDS, true, 0.412f, 0.412f, 0.412f);   // above/below the bar. grey rim
    drawNdsPillGrad(x0, y0, wpx, hpx, radLeftDS, radRightDS);                                  // blue pill on top
    bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
    float bx   = x0 + wpx * ((dir < 0 ? 14.0f : 5.0f) / 19.0f);   // base vertical edge
    float tx   = x0 + wpx * ((dir < 0 ?  4.0f : 15.0f) / 19.0f);  // tip toward dir
    float ytop = y0 + hpx * (6.0f  / 21.0f);
    float ymid = y0 + hpx * (10.0f / 21.0f);
    float ybot = y0 + hpx * (14.0f / 21.0f);
    drawTriangle(bx, ytop, bx, ymid, tx, ymid, 0.984f, 0.984f, 0.984f, 1.0f);   // white top face
    { float ar = 0.573f, ag = 0.859f, ab = 0.984f; ndsRecolor(ar, ag, ab);      // accent shadow (p12) -> accent
      drawTriangle(bx, ymid, bx, ybot, tx, ymid, ar, ag, ab, 1.0f); }
    if (lb) endSolidBatch();
}

// DSi game Information page, drawn into a device-px rect (the top-screen mint canvas on a
// dual-screen device, the whole screen on single). Mirrors the PS3 XMB rich ROM Information
// (cover + scraped metadata + wrapped description + file facts) but adapted to DSi sizes and
// the mint canvas, and PAGINATED with L/R instead of a scroll bar. The unscraped case shows
// the file-facts body. mNdsInfoPageCount is recomputed here so the input clamp and the L/R
// indicator stay in sync. topScreen just tints the caption colours to the DSi teal set.
void NanoMenu::renderNdsInfoPage(float rx, float ry, float rw, float rh, int part) {
    // part: 0 = full (single screen), 1 = top summary (cover + metadata), 2 = bottom (description).
    const bool wantSummary = (part != 2);   // cover + metadata + fanart
    const bool wantDesc    = (part != 1);   // description + L/R pager
    setUiBlend();
    ensureNdsAssets();
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;
    float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
    mPs3DlgClosing = false;
    mPs3DlgAnim += (1.0f - mPs3DlgAnim) * (1.0f - expf(-15.0f * dt));
    if (mPs3DlgAnim > 0.999f) mPs3DlgAnim = 1.0f; else mDisplayDirty = true;
    const float ap = mPs3DlgAnim;

    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto S = [&](float v){ return v * scale; };
    auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
    auto Y = [&](float d){ return offY + d * scale; };
    const float FCH = (float)FONT_CHAR_H;
    NdsPal ip = ndsTopPal();
    const float hR = ip.headR, hG = ip.headG, hB = ip.headB;   // #3b766d label teal
    const float vR = ip.valR,  vG = ip.valG,  vB = ip.valB;    // darker value/body
    auto fit = [&](const char* s, float wantFs, float maxW){ float f = wantFs; float w = measureText(s, f); if (w > maxW && w > 0) f *= maxW / w; return f; };
    // The interactive panel takes every touch: a swipe or the L/R pills turn the page, the Back
    // chevron closes it.
    const bool tz = part != 1 && mPs3DlgActive && ndsZonesLive();
    if (tz) {
        mTouch.block({rx, ry, rw, rh});
        mTouch.swipe({rx, ry, rw, rh}, [this](int axis, int dir) {   // a swipe left turns to the next page
            if (axis == TouchZones::kAcross && mPs3DlgActive && ndsGameInfoActive()) ndsInfoPage(-dir);
        });
    }
    auto pillZone = [&](float dxc, float pillTop) {
        const int dir = dxc < 128.0f ? -1 : 1;
        if (tz) mTouch.press(TouchRect{X(dxc) - S(9.0f), pillTop, S(18.0f), S(13.0f)}.grownTo(S(30.0f), S(23.0f)),
                           [this, dir]() { if (mPs3DlgActive && ndsGameInfoActive()) ndsInfoPage(dir); });
    };

    // ===================== USER GUIDE (plain full-width, dual-screen) =====================
    // The User Guide reuses this info-page plumbing but is NOT a game: no cover, no mint canvas,
    // no metadata. It gets a plain full-width readable text layout that SPANS BOTH DS screens -
    // the top panel shows the title plus the first block of a "spread", the bottom panel shows the
    // continuation, and L/R turns the spread. On a single screen it is one paged panel. Both the
    // top (part 1) and bottom (part 2) calls derive the same fixed DS bands so they agree on the
    // spread math and the page count without sharing state.
    if (mPs3DlgHelp) {
        // background: the DSi light/dark field + edge columns (no mint canvas).
        drawQuad(rx, ry, rw, rh, ip.topBg, ip.topBg, ip.topBg, 1.0f);
        { float ec = fmaxf(1.0f, S(1.0f));
          drawQuad(X(0.0f), ry, ec, rh, ip.edgeShadow, ip.edgeShadow, ip.edgeShadow, 1.0f);
          drawQuad(X(255.0f), ry, ec, rh, ip.edgeShadow, ip.edgeShadow, ip.edgeShadow, 1.0f); }

        // Fixed DS layout bands (same in both the top and bottom calls). The top panel reserves
        // room for the title; the bottom panel uses the full height. lineH/font are shared.
        const float bodyFs = S(11.0f) / FCH;
        const float lineH  = 14.0f;                 // DS px per line (readable at this font)
        const float bodyLeft = 14.0f, bodyRight = 242.0f;
        const float wrapW = X(bodyRight) - X(bodyLeft);
        const float pagerY = 181.0f;                // L/R + page-number row (bottom corners)
        const float topBodyTop = 46.0f, topBodyBot = pagerY - 3.0f;   // below the title
        const float botBodyTop = 14.0f, botBodyBot = pagerY - 3.0f;   // full height (no title)
        int topRows = (int)((topBodyBot - topBodyTop) / lineH); if (topRows < 1) topRows = 1;
        int botRows = (int)((botBodyBot - botBodyTop) / lineH); if (botRows < 1) botRows = 1;

        // Wrap the whole guide to the full width once (deterministic, so every call agrees).
        std::vector<std::string> lines;
        { const char* body = mPs3DlgBody.empty() ? "" : trDyn(mPs3DlgBody.c_str());
          std::string line, word;
          auto commit = [&](){ if (word.empty()) return;
              std::string trial = line.empty() ? word : line + " " + word;
              if (!line.empty() && measureText(trial.c_str(), bodyFs) > wrapW) { lines.push_back(line); line = word; }
              else line = trial; word.clear(); };
          for (const char* q = body; ; ++q) {
              if (*q == ' ' || *q == '\n' || *q == '\0') { commit(); if (*q == '\n') lines.push_back(""); if (*q == '\0') break; }
              else word.push_back(*q);
          }
          if (!line.empty()) lines.push_back(line);
        }
        const int total = (int)lines.size();

        // part 0 = single panel (title + paged body); parts 1/2 = a spread across both screens.
        const bool single   = (part == 0);
        const int  perSpread = single ? topRows : (topRows + botRows);
        int pages = (total + perSpread - 1) / perSpread; if (pages < 1) pages = 1;
        mNdsInfoPageCount = pages;
        if (mNdsInfoPage < 0) mNdsInfoPage = 0;
        if (mNdsInfoPage > pages - 1) mNdsInfoPage = pages - 1;
        const int spreadBase = mNdsInfoPage * perSpread;

        auto drawLines = [&](int from, int count, float yTopDS){
            float ly = yTopDS;
            for (int i = from; i < from + count && i < total; i++) {
                if (!lines[i].empty()) drawText(lines[i].c_str(), X(bodyLeft), Y(ly), bodyFs, vR, vG, vB, ap);
                ly += lineH;
            }
        };

        // Title (top panel and single panel only), in the DSi teal.
        if (part != 2) {
            const char* t = trDyn(mPs3DlgTitle.empty() ? "User Guide" : mPs3DlgTitle.c_str());
            float f = fit(t, S(14.0f) / FCH, X(bodyRight) - X(bodyLeft)); float tw = measureText(t, f);
            drawText(t, cx - tw * 0.5f, Y(26.0f), f, hR, hG, hB, ap);
        }
        // Touch Back chevron on the interactive panel (bottom/full).
        if (part != 1) drawNdsArrowBtn(X(4.0f), Y(4.0f), S(13.0f), S(13.0f), -1);
        if (tz) touchButtonZone(BTN_EAST, {X(0.0f), Y(0.0f), S(24.0f), S(26.0f)});

        // Body.
        if (single)            drawLines(spreadBase, topRows, topBodyTop);
        else if (part == 1)    drawLines(spreadBase, topRows, topBodyTop);
        else /* part == 2 */   drawLines(spreadBase + topRows, botRows, botBodyTop);

        // L/R pager (bottom corners) on the interactive panel when there is more than one spread.
        if (pages > 1 && part != 1) {
            float by = Y(pagerY);
            char pg[24]; snprintf(pg, sizeof(pg), "%d / %d", mNdsInfoPage + 1, pages);
            float pf0 = S(9.0f) / FCH, pgw = measureText(pg, pf0);
            drawText(pg, cx - pgw * 0.5f, by, pf0, hR, hG, hB, ap);
            float lAct = (mNdsInfoPage > 0) ? 1.0f : 0.3f;
            float rAct = (mNdsInfoPage < pages - 1) ? 1.0f : 0.3f;
            auto pill = [&](float dxc, const char* g, float act){
                float pf = S(9.0f) / FCH, gw = measureText(g, pf);
                drawRoundedRect(X(dxc) - S(9.0f), by - S(1.5f), S(18.0f), S(13.0f), S(3.0f), hR, hG, hB, act * ap);
                drawText(g, X(dxc) - gw * 0.5f, by, pf, ip.dlgBg, ip.dlgBg, ip.dlgBg, act * ap);
                pillZone(dxc, by - S(1.5f));
            };
            pill(14.0f, "L", lAct);
            pill(242.0f, "R", rAct);
        }
        // "continued below" hint on the top panel of a multi-line spread (so it is clear the text
        // carries onto the bottom screen), only when the bottom actually has lines this spread.
        if (part == 1 && total > spreadBase + topRows) {
            const char* h = trDyn("(continued below)");
            float hf = S(8.5f) / FCH, hw = measureText(h, hf);
            drawText(h, cx - hw * 0.5f, Y(pagerY), hf, ip.mintBevel, ip.mintBevel, ip.mintBevel, 0.9f * ap);
        }

        mTextOutlineMode = ndsPrevOutline;
        mNdsFontPref = ndsPrevFont;
        return;
    }

    // light upper-screen background + side edge shading (matches renderNdsTop).
    drawQuad(rx, ry, rw, rh, ip.topBg, ip.topBg, ip.topBg, 1.0f);
    { float ec = fmaxf(1.0f, S(1.0f));
      drawQuad(X(0.0f), ry, ec, rh, ip.edgeShadow, ip.edgeShadow, ip.edgeShadow, 1.0f);
      drawQuad(X(255.0f), ry, ec, rh, ip.edgeShadow, ip.edgeShadow, ip.edgeShadow, 1.0f); }
    // mint canvas: procedural bevel -> white inset -> mint field (no photo_U camera glyph).
    const float cvL = 18.0f, cvT = 18.0f, cvRr = 240.0f, cvB = 188.0f;
    { float px = X(cvL), pw = X(cvRr) - X(cvL), py = Y(cvT), ph = Y(cvB) - Y(cvT);
      drawRoundedRect(px - S(2), py - S(2), pw + S(4), ph + S(4), S(4), ip.mintBevel, ip.mintBevel, ip.mintBevel, ap);
      drawRoundedRect(px, py, pw, ph, S(3), ip.mintInset, ip.mintInset, ip.mintInset, ap);
      drawRoundedRect(px + S(3), py + S(3), pw - S(6), ph - S(6), S(2), ip.mintR, ip.mintG, ip.mintB, ap); }
    // Faint scraped fanart CONTAINED inside the mint field (fit-inside, never overflowing the
    // green canvas), like the PS3 info backdrop.
    if (wantSummary && mPs3DlgFanTex && mPs3DlgFanW > 0 && mPs3DlgFanH > 0) {
        float fx = X(22.0f), fy = Y(22.0f), fw = X(236.0f) - X(22.0f), fh = Y(184.0f) - Y(22.0f);
        float ar = (float)mPs3DlgFanW / (float)mPs3DlgFanH, tw = fw, th = tw / ar;
        if (th > fh) { th = fh; tw = th * ar; }   // contain: shrink to fit inside the canvas
        drawIconTex(mPs3DlgFanTex, fx + (fw - tw) * 0.5f, fy + (fh - th) * 0.5f, tw, th, 1.0f, 1.0f, 1.0f, 0.16f * ap);
    }

    // ---- title (game name) ----
    { const char* t = mPs3DlgTitle.empty() ? trDyn("Information") : mPs3DlgTitle.c_str();
      float f = fit(t, S(13.0f) / FCH, S(210.0f)); float tw = measureText(t, f);
      drawText(t, cx - tw * 0.5f, Y(27.0f), f, hR, hG, hB, ap); }
    // Touch Back chevron (top-left, half-size to match the carousel) on the interactive panel
    // (bottom/full), so the page closes without the physical B button.
    if (part != 1) drawNdsArrowBtn(X(4.0f), Y(4.0f), S(13.0f), S(13.0f), -1);
    if (tz) touchButtonZone(BTN_EAST, {X(0.0f), Y(0.0f), S(24.0f), S(26.0f)});

    // ================= SUMMARY (cover + metadata), top/full =================
    // On a single screen the summary and the description each get their OWN page (L/R turns
    // between them, page 0 = summary) so the metadata and the wrapped description never overlap.
    // On a dual screen the summary always owns the top panel (part 1).
    if (wantSummary && (part != 0 || mNdsInfoPage == 0)) {
        bool hasCover = mPs3DlgRomInfo && !mPs3DlgPendingBox.empty();
        float contentL = 24.0f;
        if (hasCover) {
            float bxL = 24.0f, bxT = 42.0f, bxW = 58.0f, bxH = 92.0f;   // fits inside the canvas
            if (mPs3DlgBoxTex && mPs3DlgBoxW > 0 && mPs3DlgBoxH > 0) {
                float car = (float)mPs3DlgBoxW / (float)mPs3DlgBoxH;
                float cwd = S(bxW), chd = cwd / car; if (chd > S(bxH)) { chd = S(bxH); cwd = chd * car; }
                float cvx = X(bxL) + (S(bxW) - cwd) * 0.5f, cvy = Y(bxT) + (S(bxH) - chd) * 0.5f;
                drawQuad(cvx - S(1.5f), cvy - S(1.5f), cwd + S(3.0f), chd + S(3.0f), 1.0f, 1.0f, 1.0f, 0.9f * ap);
                drawIconTex(mPs3DlgBoxTex, cvx, cvy, cwd, chd, 1.0f, 1.0f, 1.0f, ap);
            }
            contentL = 92.0f;
        }
        const float metaLabelFs = S(10.0f) / FCH, metaValFs = S(11.0f) / FCH;
        float vy = 46.0f;
        if (mPs3DlgRomInfo) {
            auto mrow = [&](const char* label, const std::string& val){
                if (val.empty()) return;
                drawText(trDyn(label), X(contentL), Y(vy), metaLabelFs, hR, hG, hB, 0.85f * ap);
                float f = fit(val.c_str(), metaValFs, X(232.0f) - X(contentL + 54.0f));   // value stays inside canvas
                drawText(val.c_str(), X(contentL + 54.0f), Y(vy), f, vR, vG, vB, ap);
                vy += 13.0f;
            };
            mrow("Genre",     mPs3RomInfoGenre);
            mrow("Players",   mPs3RomInfoPlayers);
            mrow("Rating",    mPs3RomInfoRating);
            mrow("Released",  mPs3RomInfoDate);
            mrow("Developer", mPs3RomInfoDev);
            mrow("Publisher", mPs3RomInfoPub);
            // File facts (small, dim) under the metadata when there is room (full/top summary).
            struct FF { const char* l; const std::string* v; };
            const char* coreL = mPs3RomInfoCoreIsApp ? "App" : "Core";
            FF ff[] = { {"File", &mPs3RomInfoFileName}, {"Size", &mPs3RomInfoSize}, {coreL, &mPs3RomInfoCore}, {"System", &mPs3RomInfoSystem} };
            float fyy = fmaxf(vy + 3.0f, 132.0f);
            for (auto& e : ff) { if (e.v->empty() || fyy > 182.0f) continue;
                drawText(trDyn(e.l), X(contentL), Y(fyy), S(8.0f)/FCH, hR, hG, hB, 0.7f*ap);
                float f = fit(e.v->c_str(), S(8.0f)/FCH, X(232.0f) - X(contentL + 40.0f));
                drawText(e.v->c_str(), X(contentL + 40.0f), Y(fyy), f, vR, vG, vB, 0.85f*ap); fyy += 10.0f; }
        }
    }

    // ================= DESCRIPTION (bottom / single-screen desc page) =================
    if (wantDesc) {
        std::string bodyText = mPs3DlgRomInfo ? mPs3RomInfoSyn : mPs3DlgBody;
        // The description always gets the whole canvas and the larger, readable font: the dual-screen
        // bottom panel, and (now) each single-screen description page. Single screen pages it AFTER
        // the summary (page 0), so the metadata and the description never share the canvas.
        float bodyFs = S(12.0f) / FCH;
        float lineH  = 16.0f;
        float capY   = 42.0f;
        float bodyTop = 58.0f;
        float bodyBot = 178.0f;
        float bodyLeft = 24.0f, contentR = 236.0f;
        float wrapW = X(contentR) - X(bodyLeft);
        std::vector<std::string> lines;
        if (!bodyText.empty()) {
            std::string line, word;
            auto commit = [&](){ if (word.empty()) return;
                std::string trial = line.empty() ? word : line + " " + word;
                if (!line.empty() && measureText(trial.c_str(), bodyFs) > wrapW) { lines.push_back(line); line = word; }
                else line = trial; word.clear(); };
            for (const char* q = bodyText.c_str(); ; ++q) {
                if (*q == ' ' || *q == '\n' || *q == '\0') { commit(); if (*q == '\n') lines.push_back(""); if (*q == '\0') break; }
                else word.push_back(*q);
            }
            if (!line.empty()) lines.push_back(line);
        }
        int linesPerPage = (int)((bodyBot - bodyTop) / lineH); if (linesPerPage < 1) linesPerPage = 1;
        int total = (int)lines.size();
        int descPages = (total > 0) ? overlapPageCount(total, linesPerPage) : 0;
        // Page model: single screen (part 0) = [summary][desc pages...]; dual bottom (part 2) = [desc...].
        if (part == 0) mNdsInfoPageCount = 1 + descPages;                 // page 0 is the summary
        else           mNdsInfoPageCount = (descPages > 0) ? descPages : 1;
        if (mNdsInfoPage < 0) mNdsInfoPage = 0;
        if (mNdsInfoPage > mNdsInfoPageCount - 1) mNdsInfoPage = mNdsInfoPageCount - 1;
        const int descPage = (part == 0) ? (mNdsInfoPage - 1) : mNdsInfoPage;   // <0 => the summary page

        if (descPage >= 0 && total > 0) {
            drawText(trDyn("Description"), X(bodyLeft), Y(capY), S(9.0f) / FCH, hR, hG, hB, 0.85f * ap);
            float ly = bodyTop;
            int firstL = overlapPageFirst(descPage, linesPerPage), lastL = firstL + linesPerPage; if (lastL > total) lastL = total;
            for (int i = firstL; i < lastL; i++) { if (!lines[i].empty()) drawText(lines[i].c_str(), X(bodyLeft), Y(ly), bodyFs, vR, vG, vB, ap); ly += lineH; }
        }

        // ---- L/R pager at the BOTTOM CORNERS (whenever there is more than one page). On a single
        // screen this shows on the summary page too, so it is clear R turns to the description. ----
        if (mNdsInfoPageCount > 1) {
            float by = Y(181.0f);
            char pg[24]; snprintf(pg, sizeof(pg), "%d / %d", mNdsInfoPage + 1, mNdsInfoPageCount);
            float pf0 = S(9.0f) / FCH, pgw = measureText(pg, pf0);
            drawText(pg, cx - pgw * 0.5f, by, pf0, hR, hG, hB, ap);
            float lAct = (mNdsInfoPage > 0) ? 1.0f : 0.3f;
            float rAct = (mNdsInfoPage < mNdsInfoPageCount - 1) ? 1.0f : 0.3f;
            auto pill = [&](float dxc, const char* g, float act){
                float pf = S(9.0f) / FCH, gw = measureText(g, pf);
                drawRoundedRect(X(dxc) - S(9.0f), by - S(1.5f), S(18.0f), S(13.0f), S(3.0f), hR, hG, hB, act * ap);
                drawText(g, X(dxc) - gw * 0.5f, by, pf, ip.dlgBg, ip.dlgBg, ip.dlgBg, act * ap);
                pillZone(dxc, by - S(1.5f));
            };
            pill(14.0f, "L", lAct);    // bottom-left corner
            pill(242.0f, "R", rAct);   // bottom-right corner
        }
    }

    mTextOutlineMode = ndsPrevOutline;
    mNdsFontPref = ndsPrevFont;
}

void NanoMenu::ndsInfoPage(int dir) {
    int p = mNdsInfoPage + dir;
    if (p < 0) p = 0;
    if (p > mNdsInfoPageCount - 1) p = mNdsInfoPageCount - 1;
    if (p != mNdsInfoPage) { mNdsInfoPage = p; mDisplayDirty = true; }
}
// Top-screen / info-page palette. At Colour "Original" this is ndsPal() untouched (the DSi's
// own mint canvas and teal head/sub/value text). With any other Theme Settings colour (a preset
// or a Custom hex) the mint field and the three text tints are re-derived from that accent so
// the top screen follows the user's selection like the rest of the DSi chrome. The accent takes
// the role the mid teal (sub) has in the original scheme; the canvas is a pale tint of it and
// head/value are darker steps (light variant) or lighter steps (dark variant), keeping the
// original scheme's contrast ratios. The greys, frame and status bar inks are untouched.
NanoMenu::NdsPal NanoMenu::ndsTopPal() const {
    NdsPal p = ndsPal();
    if (ndsAccentIsDefault()) return p;
    float ar, ag, ab; ndsAccentRGB(ar, ag, ab);
    auto mix = [](float a, float b, float t){ return a + (b - a) * t; };
    if (mNdsDark) {
        p.mintR = ar * 0.45f;            p.mintG = ag * 0.45f;            p.mintB = ab * 0.45f;   // dark field: a deep shade of the accent
        p.headR = mix(ar, 1.0f, 0.20f);  p.headG = mix(ag, 1.0f, 0.20f);  p.headB = mix(ab, 1.0f, 0.20f);
        p.subR  = mix(ar, 1.0f, 0.40f);  p.subG  = mix(ag, 1.0f, 0.40f);  p.subB  = mix(ab, 1.0f, 0.40f);
        p.valR  = mix(ar, 1.0f, 0.55f);  p.valG  = mix(ag, 1.0f, 0.55f);  p.valB  = mix(ab, 1.0f, 0.55f);
    } else {
        p.mintR = mix(1.0f, ar, 0.45f);  p.mintG = mix(1.0f, ag, 0.45f);  p.mintB = mix(1.0f, ab, 0.45f);   // pale tint of the accent
        p.headR = ar * 0.73f;            p.headG = ag * 0.73f;            p.headB = ab * 0.73f;
        p.subR  = ar;                    p.subG  = ag;                    p.subB  = ab;
        p.valR  = ar * 0.50f;            p.valG  = ag * 0.50f;            p.valB  = ab * 0.50f;
    }
    return p;
}

// DSi Background Effect: the chosen wallpaper effect (particles, procedural shaders, the XMB
// ribbon or the PS3 cloth wave) rendered full-panel BEHIND the DSi chrome in place of the flat
// field / custom wallpaper, on both screens. renderEffect() paints the whole panel, and in the
// stacked single-panel layout the top and bottom screens are two bands of the same panel drawn
// in one frame, so the effect is drawn once per frame per panel (the second band's chrome lands
// over the same backdrop). Both DSi screens on a dual-panel device each get their own draw since
// they are separate panels (mRenderingPanel). Leaves the UI blend state ready for the chrome.
// The effect is rendered into a per-panel offscreen texture at the panel's window size, then
// blitted full-panel. Keeping the frame's effect as a texture lets the chrome bands (name
// balloon, scroll rail) re-blit it over themselves at 50 percent afterwards, which composites the
// chrome at exactly half over the live backdrop without an offscreen chrome pass; nested fills
// with a halved alpha would stack instead. The FBO pass happens first in the panel's frame, so
// the tiler has nothing to flush when the target switches.
void NanoMenu::drawNdsEffectBackdrop() {
    const uint64_t hb = (uint64_t)mRenderHeartbeat.load(std::memory_order_relaxed);
    const int pnl = (mRenderingPanel == 1) ? 1 : 0;
    if (mNdsFxDrawnHb == hb && mNdsFxDrawnPanel == mRenderingPanel) return;
    const bool lb = mSolidBatchActive; if (lb) endSolidBatch();
    GLint vp[4] = {0, 0, 0, 0}; glGetIntegerv(GL_VIEWPORT, vp);
    const int fw = vp[2], fh = vp[3];
    GLint prevFbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    bool viaFbo = fw > 0 && fh > 0;
    if (viaFbo) {
        if (mNdsFxTex[pnl] == 0) glGenTextures(1, &mNdsFxTex[pnl]);
        if (mNdsFxFbo[pnl] == 0) glGenFramebuffers(1, &mNdsFxFbo[pnl]);
        glBindTexture(GL_TEXTURE_2D, mNdsFxTex[pnl]);
        if (mNdsFxW[pnl] != fw || mNdsFxH[pnl] != fh) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            mNdsFxW[pnl] = fw; mNdsFxH[pnl] = fh;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, mNdsFxFbo[pnl]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mNdsFxTex[pnl], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
            viaFbo = false;
        } else {
            glViewport(0, 0, fw, fh);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
    }
    renderEffect();
    if (viaFbo) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glViewport(vp[0], vp[1], vp[2], vp[3]);
        mNdsFxDrawnHb = hb; mNdsFxDrawnPanel = mRenderingPanel;   // overlay available this frame
        setUiBlend();
        ndsFxOverlay(0.0f, 0.0f, (float)mWidth, (float)mHeight, 1.0f);
    } else {
        mNdsFxDrawnHb = hb; mNdsFxDrawnPanel = -2;                  // drawn direct: no overlay texture
    }
    setUiBlend();
    mDisplayDirty = true;   // the effect animates: keep presenting every frame
}

bool NanoMenu::ndsFxOverlayReady() const {
    const uint64_t hb = (uint64_t)mRenderHeartbeat.load(std::memory_order_relaxed);
    const int pnl = (mRenderingPanel == 1) ? 1 : 0;
    return mNdsFxDrawnHb == hb && mNdsFxDrawnPanel == mRenderingPanel && mNdsFxTex[pnl] != 0;
}

// Blit the panel's effect texture over the logical rect (x,y,w,h) at `alpha`. The texture holds the
// effect in WINDOW orientation (it was rendered through the same rotation the chrome uses), so the
// rect is mapped to window NDC through sDrmRotMat and drawn with an identity rotation, sampling the
// matching texture region 1:1.
void NanoMenu::ndsFxOverlay(float x, float y, float w, float h, float alpha) {
    const int pnl = (mRenderingPanel == 1) ? 1 : 0;
    if (mNdsFxTex[pnl] == 0) return;
    flushSolidBatch();
    float lx0 = (x / mWidth) * 2.0f - 1.0f, lx1 = ((x + w) / mWidth) * 2.0f - 1.0f;
    float ly0 = 1.0f - ((y + h) / mHeight) * 2.0f, ly1 = 1.0f - (y / mHeight) * 2.0f;
    // window NDC = sDrmRotMat (column-major 2x2) * logical NDC
    auto wx = [&](float px, float py){ return sDrmRotMat[0] * px + sDrmRotMat[2] * py; };
    auto wy = [&](float px, float py){ return sDrmRotMat[1] * px + sDrmRotMat[3] * py; };
    float cxs[4] = { wx(lx0, ly0), wx(lx1, ly0), wx(lx1, ly1), wx(lx0, ly1) };
    float cys[4] = { wy(lx0, ly0), wy(lx1, ly0), wy(lx1, ly1), wy(lx0, ly1) };
    float x0 = cxs[0], x1 = cxs[0], y0 = cys[0], y1 = cys[0];
    for (int i = 1; i < 4; i++) { x0 = fminf(x0, cxs[i]); x1 = fmaxf(x1, cxs[i]); y0 = fminf(y0, cys[i]); y1 = fmaxf(y1, cys[i]); }
    GLfloat verts[] = { x0,y0, x1,y0, x1,y1, x1,y1, x0,y1, x0,y0 };
    const float u0 = (x0 + 1.0f) * 0.5f, u1 = (x1 + 1.0f) * 0.5f, v0 = (y0 + 1.0f) * 0.5f, v1 = (y1 + 1.0f) * 0.5f;
    GLfloat uvs[] = { u0,v0, u1,v0, u1,v1, u1,v1, u0,v1, u0,v0 };
    GLfloat colors[6 * 4];
    for (int i = 0; i < 6; i++) { colors[i*4] = 1.0f; colors[i*4+1] = 1.0f; colors[i*4+2] = 1.0f; colors[i*4+3] = alpha; }
    static const GLfloat kIdent[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    glUseProgram(mTextProgram);
    glUniformMatrix2fv(mTextLocRotation, 1, GL_FALSE, kIdent);
    if (mTextLocSharp >= 0)   glUniform1f(mTextLocSharp, 0.0f);
    if (mTextLocSharpUp >= 0) glUniform2f(mTextLocSharpUp, 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mNdsFxTex[pnl]);
    glUniform1i(mTextLocTexture, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(mTextLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mTextLocPosition);
    glVertexAttribPointer(mTextLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, uvs);
    glEnableVertexAttribArray(mTextLocTexCoord);
    glVertexAttribPointer(mTextLocColor, 4, GL_FLOAT, GL_FALSE, 0, colors);
    glEnableVertexAttribArray(mTextLocColor);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(mTextLocPosition);
    glDisableVertexAttribArray(mTextLocTexCoord);
    glDisableVertexAttribArray(mTextLocColor);
    glUniformMatrix2fv(mTextLocRotation, 1, GL_FALSE, sDrmRotMat);   // restore the frame's rotation
}

// DSi status bar (topscreen.js): radio/audio glyphs on the left, date/time + battery on
// the right, at DS y2..17. Factored out of renderNdsTop so the single-screen carousel
// can draw the same bar pinned to its top strip. cx/offY/scale map DS -> device px
// exactly as the caller's X()/Y()/S().
void NanoMenu::drawNdsStatusBar(float cx, float offY, float scale) {
    // The whole bar (status glyphs, date/time, battery icon + percentage) sits 3 DS px higher
    // than the firmware's y2..17 row (user request: a few pixels up on the top screen). Every
    // element maps through Y(), so the lift keeps the row's internal alignment intact.
    const float kLift = 3.0f;
    auto X = [&](float dx){ return cx + (dx - 128.0f) * scale; };
    auto Y = [&](float dy){ return offY + (dy - kLift) * scale; };
    auto S = [&](float v){ return v * scale; };
    // ---- status bar (DS y2..17): a row of four consistent indicator glyphs on the left
    // (volume / wifi / bluetooth / audio), then date/time + battery on the right. Every
    // glyph shares ONE centre line (cy) and ONE stroke weight, is drawn to the same ~9px
    // box height, and its cell centre is evenly spaced (uniform pitch) so the row reads as
    // a single tidy cluster. Radios/audio reflect the REAL state (pollNdsStatus). ----
    { pollVolume();       // system volume -> arc count
      pollNdsStatus();    // wifi / bluetooth / audio active
      const float cy = 10.5f;          // shared icon centre line (DS)
      const float lw = S(1.25f);       // shared stroke weight
      NdsPal sp = ndsPal();
      const float on_r = sp.ink, on_g = sp.ink, on_b = sp.ink;      // #414141 active
      const float of_r = sp.subInk, of_g = sp.subInk, of_b = sp.subInk;   // #bdbdbd inactive
      // Even cell centres (uniform pitch). Each glyph is built symmetric about its centre.
      const float cVol = 12.0f, cWifi = 27.0f, cBt = 41.0f, cNote = 55.0f;

      // Crisp framework SystemUI vector glyphs (rasterised to mono PNGs), tinted per state.
      // Falls back to the procedural glyphs below if the PNGs did not load (first boot before
      // the assets bundle, or a decode miss). User: the old hand-drawn icons were too low quality.
      if (mNdsSbIconsLoaded) {
          auto sbIcon = [&](GLuint tex, float cX, float sz, float r, float g, float b){
              if (!tex) return;
              drawIconTex(tex, X(cX) - S(sz) * 0.5f, Y(cy) - S(sz) * 0.5f, S(sz), S(sz), r, g, b, 1.0f);
          };
          // Volume speaker (mute variant when silenced); always the active ink.
          sbIcon((mVolume <= 0) ? mNdsSbSpeakerMute : mNdsSbSpeaker, cVol, 13.5f, on_r, on_g, on_b);
          // WiFi: dark when connected, a mid grey when on-not-associated, dimmed when off.
          { int ws = mNdsWifiState; bool conn = ws >= 2, on = ws >= 1;
            float r = conn ? on_r : (on ? 0.5f : of_r), g = conn ? on_g : (on ? 0.5f : of_g), b = conn ? on_b : (on ? 0.5f : of_b);
            sbIcon(mNdsSbWifi, cWifi, 12.0f, r, g, b); }
          // Bluetooth: dark when the radio is on, dimmed when off.
          { float r = mNdsBtOn ? on_r : of_r, g = mNdsBtOn ? on_g : of_g, b = mNdsBtOn ? on_b : of_b;
            sbIcon(mNdsSbBt, cBt, 12.5f, r, g, b); }
          // Music note: dark when audio genuinely plays (nano's players, or a fg app over the overlay).
          { bool musicOn = mMusicPlayer.isPlaying() || mVidAudio.isPlaying()
                           || (mOverlayMode && !mOverlayWallpaper && mNdsAudioActive);
            float r = musicOn ? on_r : of_r, g = musicOn ? on_g : of_g, b = musicOn ? on_b : of_b;
            sbIcon(mNdsSbNote, cNote, 12.0f, r, g, b); }
      } else {

      // --- Volume: speaker (base box + cone) with 1..3 level arcs, mute = red slash. The
      // arcs are capped to r5.4 so a loud level no longer balloons the icon far wider than
      // its neighbours. Built symmetric about cVol.
      { int vmax = (mMaxVolume > 0) ? mMaxVolume : 15;
        float vratio = (float)mVolume / (float)vmax; if (vratio > 1.0f) vratio = 1.0f;
        bool muted = (mVolume <= 0);
        int arcs = muted ? 0 : (int)ceilf(vratio * 3.0f); if (arcs > 3) arcs = 3; if (!muted && arcs < 1) arcs = 1;
        float ax = cVol - 1.0f;   // arc/cone origin x
        bool lb = !mSolidBatchActive; if (lb) beginSolidBatch();
        drawTriangle(X(ax - 2.5f), Y(cy - 1.5f), X(ax), Y(cy - 4.2f), X(ax), Y(cy + 4.2f), on_r, on_g, on_b, 1.0f); // cone
        drawTriangle(X(ax - 2.5f), Y(cy - 1.5f), X(ax), Y(cy + 4.2f), X(ax - 2.5f), Y(cy + 1.5f), on_r, on_g, on_b, 1.0f);
        if (lb) endSolidBatch();
        drawQuad(X(ax - 4.5f), Y(cy - 1.5f), S(2.0f), S(3.0f), on_r, on_g, on_b, 1.0f);   // speaker base box
        // Feather the speaker silhouette (drawTriangle/drawQuad are hard-edged): stroke the
        // outline with the AA ps3ThickLine in the same ink so the slanted cone edges match
        // the smoothness of the wifi/bt/note glyphs. A thin width keeps the shape unchanged.
        { const float sw = S(1.0f); auto e = [&](float x0,float y0,float x1,float y1){ ps3ThickLine(X(x0),Y(y0),X(x1),Y(y1),sw,on_r,on_g,on_b,1.0f); };
          e(ax - 2.5f, cy - 1.5f, ax, cy - 4.2f);   // cone slant top
          e(ax, cy - 4.2f, ax, cy + 4.2f);          // cone mouth
          e(ax, cy + 4.2f, ax - 2.5f, cy + 1.5f);   // cone slant bottom
          e(ax - 2.5f, cy + 1.5f, ax - 4.5f, cy + 1.5f);   // base bottom
          e(ax - 4.5f, cy + 1.5f, ax - 4.5f, cy - 1.5f);   // base left
          e(ax - 4.5f, cy - 1.5f, ax - 2.5f, cy - 1.5f); } // base top
        auto arc = [&](float r){
            const int N = 6; const float a0 = -0.85f, a1 = 0.85f;
            float px = X(ax + r * cosf(a0)), py = Y(cy + r * sinf(a0));
            for (int i = 1; i <= N; i++) {
                float a = a0 + (a1 - a0) * (float)i / (float)N;
                float nx = X(ax + r * cosf(a)), ny = Y(cy + r * sinf(a));
                ps3ThickLine(px, py, nx, ny, lw, on_r, on_g, on_b, 1.0f); px = nx; py = ny;
            } };
        if (muted) ps3ThickLine(X(ax + 1.0f), Y(cy - 3.8f), X(ax + 5.0f), Y(cy + 3.8f), lw, 0.85f, 0.25f, 0.25f, 1.0f);
        else { if (arcs >= 1) arc(2.4f); if (arcs >= 2) arc(3.9f); if (arcs >= 3) arc(5.4f); }
      }
      // --- WiFi: a source dot with concentric arcs opening upward, symmetric about cWifi.
      // State 2 = connected (dark), 1 = on-not-associated (inner arc only), 0 = off (dot).
      { float wcy = cy + 3.2f; int ws = mNdsWifiState;
        auto warc = [&](float rad, bool active){
            float r = active ? on_r : of_r, g = active ? on_g : of_g, b = active ? on_b : of_b;
            const int N = 8; const float a0 = -2.36f, a1 = -0.78f;   // ~90 deg upward fan
            float px = X(cWifi + rad * cosf(a0)), py = Y(wcy + rad * sinf(a0));
            for (int i = 1; i <= N; i++) {
                float a = a0 + (a1 - a0) * (float)i / (float)N;
                float nx = X(cWifi + rad * cosf(a)), ny = Y(wcy + rad * sinf(a));
                ps3ThickLine(px, py, nx, ny, lw, r, g, b, 1.0f); px = nx; py = ny;
            } };
        warc(6.6f, ws >= 2);
        warc(4.5f, ws >= 2);
        warc(2.4f, ws >= 1);
        bool srcOn = ws >= 1;
        ps3FillCircle(X(cWifi), Y(wcy), S(1.2f), srcOn ? on_r : of_r, srcOn ? on_g : of_g, srcOn ? on_b : of_b, 1.0f);
      }
      // --- Bluetooth rune: vertical staff, two right knuckles, two crossing diagonals whose
      // tips poke left. Symmetric about cBt. Dark when the radio is on, dimmed when off.
      { float hh = 4.3f, xr = cBt + 2.7f, xl = cBt - 2.7f;
        float y0 = cy - hh, y1 = cy + hh, yq = cy - hh * 0.5f, yl = cy + hh * 0.5f;
        float r = mNdsBtOn ? on_r : of_r, g = mNdsBtOn ? on_g : of_g, b = mNdsBtOn ? on_b : of_b;
        auto seg = [&](float ax, float ay, float bx2, float by2){ ps3ThickLine(X(ax), Y(ay), X(bx2), Y(by2), lw, r, g, b, 1.0f); };
        seg(cBt, y0, cBt, y1);   // staff
        seg(cBt, y0, xr,  yq);   // top -> upper-right knuckle
        seg(xr,  yq, xl,  yl);   // upper-right -> lower-left (crosses staff)
        seg(xl,  yq, xr,  yl);   // upper-left  -> lower-right (crosses staff)
        seg(xr,  yl, cBt, y1);   // lower-right -> bottom
      }
      // --- Music note (eighth note): filled head, vertical stem, flag; symmetric about cNote.
      // Dark when audio is genuinely playing (nano's own players, or a foreground app while
      // nano overlays it); dimmed when silent. Ambiance-only home audio is not counted.
      { bool musicOn = mMusicPlayer.isPlaying() || mVidAudio.isPlaying()
                       || (mOverlayMode && !mOverlayWallpaper && mNdsAudioActive);
        float r = musicOn ? on_r : of_r, g = musicOn ? on_g : of_g, b = musicOn ? on_b : of_b;
        float hx = cNote - 1.8f, hy = cy + 3.4f, sx = cNote + 0.4f;
        ps3ThickLine(X(sx), Y(hy), X(sx), Y(cy - 4.3f), lw, r, g, b, 1.0f);            // stem
        ps3ThickLine(X(sx), Y(cy - 4.3f), X(sx + 2.8f), Y(cy - 1.6f), lw, r, g, b, 1.0f); // flag
        ps3FillCircle(X(hx), Y(hy), S(1.8f), r, g, b, 1.0f);                            // note head
      } }
    }  // end procedural status-glyph fallback (else of mNdsSbIconsLoaded)
    // date/time (topscreen.js): the SMALL font, two right-aligned fields (date, 5px gap, time)
    // ending 6px before the battery. Drawn with FIXED per-glyph advances (digit 7, ':'/space 4,
    // '/' 5 DS px) so the 1 Hz colon blink never shifts the digits (the web reserves the same
    // 4px cell for ':' and ' '). Baseline y15 (cell-top y5 + Fonts.s baseline 10).
    { time_t tt = time(nullptr); struct tm lt; localtime_r(&tt, &lt);
      clockRefreshMaybe();
      NdsPal sp2 = ndsPal();
      bool blinkOff = (lt.tm_sec & 1);
      mClockSecondsShown = true;   // the colon blinks each second
      char ds[16], ts[16];
      // Honor the Date Format setting (mPs3DateFormatIdx 2 = DD/MM, else MM/DD), same as the XMB clock.
      if (mPs3DateFormatIdx == 2) snprintf(ds, sizeof(ds), "%02d/%02d", lt.tm_mday, lt.tm_mon + 1);
      else                        snprintf(ds, sizeof(ds), "%02d/%02d", lt.tm_mon + 1, lt.tm_mday);
      int hr = lt.tm_hour;
      if (mClock12h.load()) { hr %= 12; if (hr == 0) hr = 12; }   // honor the 12/24-hour setting (fixed layout, no AM/PM)
      snprintf(ts, sizeof(ts), "%02d%c%02d", hr, blinkOff ? ' ' : ':', lt.tm_min);
      float fs = S(9.0f) / (float)FONT_CHAR_H;
      // centre the date/time ink on the icon centre (DS y10.5), level with the battery/volume.
      float cy = Y(10.5f - 0.415f * 9.0f);
      auto adv = [](char c){ return (c == ':' || c == ' ') ? 4.0f : (c == '/') ? 5.0f : 7.0f; };
      auto fieldW = [&](const char* s){ float w = 0.0f; for (const char* p = s; *p; ++p) w += adv(*p); return w; };
      auto drawField = [&](const char* s, float rightXpx){
          float x = rightXpx - S(fieldW(s));
          for (const char* p = s; *p; ++p) {
              float cellPx = S(adv(*p));
              if (*p != ' ') { char buf[2] = { *p, 0 }; float gw = measureText(buf, fs);
                  drawText(buf, x + (cellPx - gw) * 0.5f, cy, fs, sp2.ink, sp2.ink, sp2.ink, 1.0f); }   // centre in the fixed cell
              x += cellPx;
          } };
      // Optional battery percentage (Theme Settings > Battery Percentage, shared with the Minima
      // toggle): a small number just left of the battery icon; the clock shifts left to make room.
      char battPb[8] = {};
      { if (property_get_bool("persist.gammaos.nano.battpct", false) && mBatteryPercent >= 0) {
            int p = mBatteryPercent; if (p > 100) p = 100; snprintf(battPb, sizeof(battPb), "%d%%", p); } }
      const float battPbW = battPb[0] ? measureText(battPb, fs) : 0.0f;
      if (battPb[0]) drawText(battPb, X(234.0f) - battPbW, cy, fs, sp2.ink, sp2.ink, sp2.ink, 1.0f);
      float clockRight = battPb[0] ? (X(234.0f) - battPbW - S(4.0f))   // just before the % label
                                   : X(231.0f);                        // battInkX(237) - 6
      drawField(ts, clockRight);
      drawField(ds, clockRight - S(fieldW(ts)) - S(5.0f));
      // A scrape running in the background: its count, left of the date.
      if (const std::string scrape = scrapeStatusLabel(); !scrape.empty()) {
          const float dateLeft = clockRight - S(fieldW(ts)) - S(5.0f) - S(fieldW(ds));
          const float sx = dateLeft - S(8.0f) - measureText(scrape.c_str(), fs);
          if (sx >= X(64.0f))   // clear of the glyphs at the bar's left end
              drawText(scrape.c_str(), sx, cy, fs, sp2.ink, sp2.ink, sp2.ink, 1.0f);
      }
      // battery: a DSi-styled indicator with a PROPORTIONAL fill so it reflects the real
      // charge level, not just full/low/charge states (user request). Dark frame + terminal
      // nub, light empty track, fill width = level%, coloured by state (green while charging,
      // red <=15%, DSi orange otherwise). Real host battery via pollBattery (HAL/sysfs).
      pollBattery();
      { int pct = mBatteryPercent;
        if (pct < 0) {                                   // unknown: static full sprite fallback
            if (mNdsBattTex) drawIconTex(mNdsBattTex, X(235.0f), Y(5.0f), S(17.0f), S(11.0f), 1.0f, 1.0f, 1.0f, 1.0f);
        } else {
            if (pct > 100) pct = 100;
            float bx = X(236.0f), by = Y(6.0f), bw = S(12.5f), bh = S(9.0f);
            drawRoundedRect(bx, by, bw, bh, S(1.5f), sp2.ink, sp2.ink, sp2.ink, 1.0f);               // dark frame
            drawQuad(bx + bw, by + S(2.0f), S(2.0f), bh - S(4.0f), sp2.ink, sp2.ink, sp2.ink, 1.0f); // terminal nub
            float ix = bx + S(1.5f), iy = by + S(1.5f), iw = bw - S(3.0f), ih = bh - S(3.0f);
            drawQuad(ix, iy, iw, ih, 0.902f, 0.902f, 0.902f, 1.0f);                               // empty track
            float fr, fg, fb;
            if (mBatteryCharging)   { fr = 0.30f; fg = 0.78f; fb = 0.36f; }   // charging -> green
            else if (pct <= 15)     { fr = 0.93f; fg = 0.26f; fb = 0.20f; }   // low -> red
            else                    { fr = 1.00f; fg = 0.55f; fb = 0.16f; }   // DSi orange
            float fw = iw * ((float)pct / 100.0f);
            if (fw > 0.5f) drawQuad(ix, iy, fw, ih, fr, fg, fb, 1.0f);                             // proportional fill
            // Charging: a bolt over the fill (the green alone was too easy to miss, user request).
            if (mBatteryCharging) drawBolt(ix + iw * 0.30f, iy - S(0.5f), iw * 0.40f, ih + S(1.0f),
                                           sp2.ink, sp2.ink, sp2.ink, 1.0f);
        } } }
}


// The DSi top screen drawn into a device-px rect: the light upper-screen background, the
// status bar (username left, date + time and battery right, per topscreen.js) and a content
// panel. The firmware top screen shows a photo/camera widget; the GammaOS adaptation shows
// the current category and selected item in the same DSi style. Contain-fit, edges filled.
void NanoMenu::renderNdsTop(float rx, float ry, float rw, float rh) {
    setUiBlend();
    ensureNdsAssets();
    if (!mPs3MenuBuilt) initPs3Menu();   // ensure the XMB hierarchy exists (top screen reads it)
    // Game-launch whiteout for the TOP screen (web main.js applies launcher.drawLaunchWhite(top,
    // true) right after topscreen.draw). The top ramps from f6 over 41f, a touch behind the bottom
    // carousel (f3/44f), so BOTH screens brighten together on launch (RE'd out/wfa/launch_*). Drawn
    // last, over whatever the top showed (mint panel or the game Information page), exactly as the
    // bottom carousel applies its own launchWhiteAlpha at the end of renderNdsCarousel.
    auto ndsTopLaunchWhite = [&]() {
        if (ndsLaunchOriginMs() <= 0) return;
        float lf = (float)((int64_t)uptimeMillis() - ndsLaunchOriginMs()) / (1000.0f / 60.0f);
        float fa = (lf - 6.0f) / 41.0f;
        if (fa < 0.0f) fa = 0.0f; if (fa > 1.0f) fa = 1.0f;
        if (fa > 0.0f) { drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, fa); mDisplayDirty = true; }
    };
    // A game Information page owns the top screen (dual) / this panel (stacked): the cover +
    // metadata summary shows here; the description goes on the bottom screen (renderNdsCarousel).
    if (ndsGameInfoActive()) { renderNdsInfoPage(rx, ry, rw, rh, /*part=*/1); ndsTopLaunchWhite(); return; }
    const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;   // DSi text uses the DSVec faces
    const int ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi menu text is flat (no drop shadow / outline)
    float scale = rh / 192.0f;
    if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
    const float offY = ry + (rh - 192.0f * scale) * 0.5f;
    const float cx = rx + rw * 0.5f;
    auto Y = [&](float dy){ return offY + dy * scale; };
    auto S = [&](float v){ return v * scale; };

    auto X = [&](float dx){ return cx + (dx - 128.0f) * scale; };   // centred DS-x -> px

    // light DSi upper-screen background (#f6f6f6) + #dbdbdb edge columns. Skip the opaque fill in
    // a translucent in-game overlay so the darkened live app shows through (the overlay scrim),
    // like the PS3 XMB overlay (user request); the opaque post-game launcher + home keep it.
    const bool ndsTopScrim = overAppScrim();
    NdsPal tpal = ndsTopPal();
    if (!ndsTopScrim && !mNdsBackdropDone) {
        if (ndsEffectActive()) {
            // Background Effect (Theme Settings): the effect replaces the wallpaper / flat field.
            drawNdsEffectBackdrop();
        } else if (wallpaperActive(mRenderingPanel)) {
            // Custom wallpaper fills the whole DSi top screen behind all the chrome, replacing the flat
            // light field: a looping video on the top panel, else a still. The chrome still draws over it.
            if (!(mRenderingPanel == 0 && drawTopVideoWallpaper()))
                drawWallpaperFill(mRenderingPanel);
        } else {
            drawQuad(rx, ry, rw, rh, tpal.topBg, tpal.topBg, tpal.topBg, 1.0f);
            float ec = fmaxf(1.0f, S(1.0f));
            drawQuad(X(0.0f), ry, ec, rh, tpal.edgeShadow, tpal.edgeShadow, tpal.edgeShadow, 1.0f);
            drawQuad(X(255.0f), ry, ec, rh, tpal.edgeShadow, tpal.edgeShadow, tpal.edgeShadow, 1.0f);
        }
    }

    // ---- photo panel (DSi bg_photo_u, topscreen.js:58): the REAL firmware panel - a
    // beveled grey+white frame around a mint field - blitted from photo_U cropped to its
    // opaque bounds (DS x18..239 y18..187 -> 222x170). This restores the frame border and
    // the correct 4:3 proportions the procedural mint rect was missing. GammaOS overlays
    // the current category + selected item in the same DSi teal. ----
    // Draw the mint canvas PROCEDURALLY (grey bevel -> white inset -> mint field), the same
    // camera-glyph-free frame renderNdsInfoPage uses, instead of blitting photo_U (which has a
    // firmware CAMERA glyph baked into the mint field). The highlighted card's own icon is drawn
    // into this clean field below, so the camera never shows through for non-game items.
    { float px = X(18.0f), pw = X(240.0f) - X(18.0f), py = Y(18.0f), ph = Y(188.0f) - Y(18.0f);
      // The bevel and inset are drawn as RINGS (not nested fills) so the field's interior is never
      // painted by them, and the mint field itself is 85 percent opaque (user request): a custom
      // wallpaper or Background Effect shows through the canvas while the frame stays opaque.
      drawRoundedRing(px - S(2), py - S(2), pw + S(4), ph + S(4), S(4), S(2), tpal.mintBevel, tpal.mintBevel, tpal.mintBevel, 1.0f);   // grey bevel ring
      drawRoundedRing(px, py, pw, ph, S(3), S(3), tpal.mintInset, tpal.mintInset, tpal.mintInset, 1.0f);                                // white inset ring
      drawRoundedRect(px + S(3), py + S(3), pw - S(6), ph - S(6), S(2), tpal.mintR, tpal.mintG, tpal.mintB, 0.85f); } // mint field, 85 percent
    // panel content: current category (head) + selected item (sub), DSi teal, centred.
    // Top screen shows the current level / parent context (head) + the focused selection (sub).
    // The focused item follows the SAME hard-swap selection as the bottom name box
    // (mNdsDispSel, web _displaySelected) so both screens flip together at 42/58 of a slide.
    std::string head, sub;
    const Ps3Item* selItem = nullptr;
    // Icon of the currently highlighted card, resolved at whatever level we are on, so the mint
    // field shows the SAME glyph as the focused bottom-screen card (root = the category icon,
    // inside = the focused item/app/game icon). Follows the mNdsDispSel hard-swap.
    GLuint hlIconTex = 0, hlNmapTex = 0; float hlIconR = 1.0f, hlIconG = 1.0f, hlIconB = 1.0f; bool hlOwnTint = false;
    if (mNdsAtRoot) {                                     // categories root
        head = "Thimsy";
        int d = mNdsDispSel; if (d < 0) d = 0; if (d >= (int)mPs3Cats.size()) d = (int)mPs3Cats.size() - 1;
        if (d >= 0) { sub = mPs3Cats[d].name; hlIconTex = mPs3Cats[d].iconTex; hlNmapTex = mPs3Cats[d].nmapTex; }
    } else if (!mPs3Stack.empty()) {
        head = mPs3Stack.back().title;
        const auto& its = mPs3Stack.back().items;
        // A LIST level (renderNdsSubmenu) returns before the carousel updates mNdsDispSel, so that
        // index is stale here - use the list's real selection so the top panel tracks the highlighted
        // row exactly (a carousel level keeps the animated hard-swap index).
        int s = ndsCurLevelIsList() ? mPs3Stack.back().sel : mNdsDispSel;
        if (s < 0) s = 0; if (s >= (int)its.size()) s = (int)its.size() - 1;
        if (s >= 0 && s < (int)its.size()) { sub = its[s].label; selItem = &its[s]; }
    } else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) {
        head = mPs3Cats[mPs3CatIdx].name;
        const auto& its = mPs3Cats[mPs3CatIdx].items;
        int s = ndsCurLevelIsList() ? mPs3ItemIdx : mNdsDispSel;
        if (s < 0) s = 0; if (s >= (int)its.size()) s = (int)its.size() - 1;
        if (s >= 0 && s < (int)its.size()) { sub = its[s].label; selItem = &its[s]; }
    }
    // For a focused item/app/game inside a category or submenu, use that item's own icon.
    if (selItem) { hlIconTex = videoRowIcon(*selItem, &hlNmapTex);
                   hlIconR = selItem->iconR; hlIconG = selItem->iconG; hlIconB = selItem->iconB;
                   hlOwnTint = selItem->flatOwnTint; }
    if (head.empty()) head = "Thimsy";

    // ---- game preview (#66) -------------------------------------------------
    // When a scraped ROM (or Recently Played entry) is focused, show its boxart in
    // the photo panel; if the game also has scraped fanart/background art, CROSS-FADE
    // between the two on a slow cycle (user request). The art is resolved + decoded
    // exactly like the XMB column boxart (romBoxartTex / SA_NDS_FAN), sharing the
    // Game-category free lifecycle. Non-game items keep the DSi text preview.
    std::string romPath;
    if (selItem) {
        if (selItem->kind == PS3_ROM && selItem->a >= 0 && selItem->a < (int)mXmbSystems.size()
            && selItem->b >= 0 && selItem->b < (int)mXmbSystems[selItem->a].roms.size())
            romPath = mXmbSystems[selItem->a].roms[selItem->b];
        else if (selItem->kind == PS3_RECENT && selItem->a >= 0 && selItem->a < (int)mXmbRecent.size())
            romPath = mXmbRecent[selItem->a].romPath;
    }
    GLuint boxTex = 0; float boxAR = 1.0f, fanAR = 1.0f; GLuint fanTex = 0;
    // A PICO-8 cart's label is its cover even with Boxart off, as the tile shows it.
    const bool boxOn = scraperBoxartEnabled();
    if (!romPath.empty() && (boxOn || romUsesCartArt(romPath))) {
        boxTex = romBoxartTex(romPath, &boxAR);   // async; 0 until the cover lands
        const ScrapeEntry* se = scrapeEntryFor(romPath);
        std::string fanFile = (se && boxOn && scraperFanartEnabled()) ? se->fan : std::string();
        if (!fanFile.empty()) {
            if (mNdsFanPath != fanFile) {          // focus changed to a game with fanart: (re)load it
                mNdsFanPath = fanFile;
                if (mNdsFanTex) { glDeleteTextures(1, &mNdsFanTex); mNdsFanTex = 0; mNdsFanW = mNdsFanH = 0; }
                saRequestArt(fanFile, 1024, SA_NDS_FAN, "");
            }
            fanTex = mNdsFanTex; fanAR = (mNdsFanH > 0) ? (float)mNdsFanW / (float)mNdsFanH : 1.0f;
        } else if (!mNdsFanPath.empty()) {          // game without fanart: drop the old preview art
            mNdsFanPath.clear();
            if (mNdsFanTex) { glDeleteTextures(1, &mNdsFanTex); mNdsFanTex = 0; mNdsFanW = mNdsFanH = 0; }
        }
    } else if (!mNdsFanPath.empty()) {              // left games entirely: clear the preview fanart focus
        mNdsFanPath.clear();
    }
    // Re-arm the cross-fade phase when the focused ROM changes; and on a game->game
    // change, hold the outgoing game's cover so the preview DISSOLVES between the two
    // instead of hard-swapping (user: "fade animation between cards").
    if (romPath != mNdsPreviewRom) {
        if (!mNdsPreviewRom.empty() && !romPath.empty()) {   // game -> game
            mNdsPrevPreviewRom = mNdsPreviewRom;
            mNdsGameXfadeStart = mEffectTime;
        } else {                                             // to/from a non-game: no dissolve
            mNdsPrevPreviewRom.clear();
            mNdsGameXfadeStart = -1.0f;
        }
        mNdsPreviewRom = romPath;
        mNdsPreviewT0 = mEffectTime;
    }
    float gt = 1.0f;                                 // game-transition alpha (0 = just changed)
    if (mNdsGameXfadeStart >= 0.0f) {
        float e2 = mEffectTime - mNdsGameXfadeStart; if (e2 < 0.0f) e2 += 500.0f;
        gt = e2 / 0.22f;                             // ~220ms dissolve
        if (gt >= 1.0f) { gt = 1.0f; mNdsGameXfadeStart = -1.0f; mNdsPrevPreviewRom.clear(); }
        else mDisplayDirty = true;
    }
    // Outgoing game's cover (still cached until Game is left), drawn under the new art.
    GLuint oldBoxTex = 0; float oldBoxAR = 1.0f; bool oldBoxPixel = false;
    if (gt < 1.0f && !mNdsPrevPreviewRom.empty()) {
        auto itc = mRomBoxartCache.find(mNdsPrevPreviewRom);
        if (itc != mRomBoxartCache.end()) {
            oldBoxTex = itc->second.tex; oldBoxAR = itc->second.ar; oldBoxPixel = itc->second.pixel;
        }
    }
    bool boxPixel = false;
    if (boxTex) { auto itc = mRomBoxartCache.find(romPath); boxPixel = itc != mRomBoxartCache.end() && itc->second.pixel; }
    float xf = 0.0f;                                 // 0 = show boxart, 1 = show fanart
    if (boxTex && fanTex) {
        float t = mEffectTime - mNdsPreviewT0; if (t < 0.0f) t += 500.0f;   // mEffectTime wraps at 500s
        t = fmodf(t, 8.0f);                          // 8s cycle: 3s box, 1s fade, 3s fan, 1s fade
        if      (t < 3.0f) xf = 0.0f;
        else if (t < 4.0f) xf = t - 3.0f;
        else if (t < 7.0f) xf = 1.0f;
        else               xf = 8.0f - t;
        mDisplayDirty = true;                        // keep the cross-fade animating
    } else if (fanTex && !boxTex) {
        xf = 1.0f;
    }

    if (boxTex || fanTex || oldBoxTex) {
        // Art sits directly over the panel's existing mint field (no extra backplate -
        // user: do not expand the green canvas). Contain-fit inside this rect, with a bit
        // of top margin so it clears the panel frame. During a game->game switch the
        // outgoing cover fades out (1-gt) while the incoming art fades in (gt).
        float ax = X(24.0f), ay = Y(31.0f), aw = X(234.0f) - X(24.0f), ah = Y(154.0f) - Y(31.0f);
        auto drawContain = [&](GLuint tex, float ar, float alpha, bool pixel) {
            if (!tex || alpha <= 0.001f) return;
            if (pixel) {
                // PICO-8 cart label: the size of the icon it replaces (S(72), the focused-item
                // glyph), at an integer scale with NEAREST so the pixel art stays square.
                const float side = cartPixelSize(S(72.0f), fminf(aw, ah));
                drawIconTex(tex, floorf(ax + (aw - side) * 0.5f), floorf(ay + (ah - side) * 0.5f),
                            side, side, 1.0f, 1.0f, 1.0f, alpha);
                return;
            }
            float bw = aw, bh = ah;
            if (ar >= aw / ah) bh = aw / ar; else bw = ah * ar;   // contain-fit
            float bx = ax + (aw - bw) * 0.5f, by = ay + (ah - bh) * 0.5f;
            drawIconTex(tex, bx, by, bw, bh, 1.0f, 1.0f, 1.0f, alpha);
        };
        if (oldBoxTex) drawContain(oldBoxTex, oldBoxAR, 1.0f - gt, oldBoxPixel);
        if (boxTex) drawContain(boxTex, boxAR, (1.0f - xf) * gt, boxPixel);
        if (fanTex) drawContain(fanTex, fanAR, (boxTex ? xf : 1.0f) * gt, false);
        // game name below the art, cross-faded like the rest of the DSi selection text.
        // Long titles (e.g. "Tobu Tobu Girl Deluxe") are kept inside the panel by shrinking
        // the caption to fit one line, and word-wrapping to two shrink-to-fit lines only once
        // a single line would be too small to read (user request: adaptive scale + wrap).
        const float subMaxW = aw - S(6.0f);
        auto drawSub = [&](const std::string& s, float am){
            if (am <= 0.004f || s.empty()) return;
            float fs = S(13.0f) / (float)FONT_CHAR_H;
            float w = measureText(s.c_str(), fs);
            if (w <= subMaxW) {                                   // fits at full size
                drawText(s.c_str(), cx - w * 0.5f, Y(160.0f), fs, tpal.headR, tpal.headG, tpal.headB, am);
                return;
            }
            float minFs = S(9.0f) / (float)FONT_CHAR_H;           // readability floor
            float scaled = fs * (subMaxW / w);
            if (scaled >= minFs) {                                // one line, shrunk to fit
                float w2 = measureText(s.c_str(), scaled);
                drawText(s.c_str(), cx - w2 * 0.5f, Y(160.0f), scaled, tpal.headR, tpal.headG, tpal.headB, am);
                return;
            }
            // two lines: split at the space nearest the middle (hard split if no space).
            int mid = (int)s.size() / 2, split = -1, best = 1 << 30;
            for (int i = 0; i < (int)s.size(); i++) if (s[i] == ' ') {
                int d = i > mid ? i - mid : mid - i; if (d < best) { best = d; split = i; }
            }
            std::string l1, l2;
            if (split > 0) { l1 = s.substr(0, split); l2 = s.substr(split + 1); }
            else           { l1 = s.substr(0, s.size() / 2); l2 = s.substr(s.size() / 2); }
            auto drawFit = [&](const std::string& tstr, float yc){
                float f = S(11.0f) / (float)FONT_CHAR_H; float lw = measureText(tstr.c_str(), f);
                if (lw > subMaxW) { f *= subMaxW / lw; lw = measureText(tstr.c_str(), f); }
                drawText(tstr.c_str(), cx - lw * 0.5f, yc, f, tpal.headR, tpal.headG, tpal.headB, am);
            };
            drawFit(l1, Y(154.0f));
            drawFit(l2, Y(167.0f));
        };
        drawSub(sub, 1.0f);   // hard-swap (matches the bottom name box)
    } else {
        // context = DSi mint-panel text = Fonts.m (cap-height 10 DS) -> S(13), matching the rest of
        // the DSi theme (the web photo-panel text is all cap-10; S(18) was a cap-14 outlier). Head
        // (category/parent) and item stay distinguished by the two teal shades, not size, and sit
        // as a centred two-line block in the panel. Both cross-fade on a selection change.
        // shrink-to-fit so a long category/item name (e.g. "Settings and Connection
        // Status List") stays inside the panel instead of running past the frame.
        const float ctxMaxW = (X(234.0f) - X(24.0f)) - S(6.0f);
        auto drawCtx = [&](const std::string& s, float yc, float am, float r, float g, float b){
            if (am <= 0.004f || s.empty()) return; float fs = S(13.0f) / (float)FONT_CHAR_H;
            const char* st = trDyn(s.c_str());
            float tw = measureText(st, fs);
            if (tw > ctxMaxW) { fs *= ctxMaxW / tw; tw = measureText(st, fs); }
            drawText(st, cx - tw * 0.5f, yc, fs, r, g, b, am); };
        // The focused settings item's DESCRIPTION (help text), like the PS3 XMB context. The current
        // VALUE is deliberately NOT shown while browsing (user 2026-07-11: "don't show the current
        // value, the user should enter the menu to see it") - so val stays empty and only the name +
        // help + icon appear on the top screen. Games (selItem with art) show art above, not this.
        std::string val;
        std::string dsc = selItem ? selItem->desc : std::string();
        if (!val.empty() && val == sub) val.clear();   // don't echo the label as a value
        if (val.empty() && dsc.empty()) {
            // ---- highlighted card icon in the mint field (replaces the firmware camera glyph) ----
            // Drawn large + centred in the FLAT DSi style the carousel tiles use (drawTile): a dark
            // silhouette for glass/system glyphs, full-colour for game/app art, or the relit glass
            // glyph as a last resort. Only in the plain-label case so settings value/description
            // readouts keep their space; game boxart/fanart is the if-branch above, untouched.
            { const float isz = S(72.0f); const float ixI = cx - isz * 0.5f; const float iyI = Y(46.0f);
              if (hlIconTex) {
                  if (hlOwnTint)      drawIconTex(hlIconTex, ixI, iyI, isz, isz, hlIconR, hlIconG, hlIconB, 1.0f);   // item's own colour (red loveheart)
                  else if (hlNmapTex) drawIconTex(hlIconTex, ixI, iyI, isz, isz, tpal.glyphR, tpal.glyphG, tpal.glyphB, 1.0f);   // flat glyph (theme-tinted)
                  else                drawIconTex(hlIconTex, ixI, iyI, isz, isz, 1.0f, 1.0f, 1.0f, 1.0f);        // colour art (game/app)
              } }
              // No glass fallback on the DSi top panel: glass is XMB-only (see the carousel tile).
            drawCtx(head, Y(132.0f), 1.0f, tpal.headR, tpal.headG, tpal.headB);   // #3b766d (hard-swap), below the icon
            drawCtx(sub,  Y(148.0f), 1.0f, tpal.subR, tpal.subG, tpal.subB);      // #59a29a teal
        } else {
            drawCtx(head, Y(64.0f), 1.0f, tpal.headR, tpal.headG, tpal.headB);
            drawCtx(sub,  Y(80.0f), 1.0f, tpal.subR, tpal.subG, tpal.subB);
            if (!val.empty()) drawCtx(val, Y(98.0f), 1.0f, tpal.valR, tpal.valG, tpal.valB);   // current value, darker
            if (!dsc.empty()) {                                                       // wrapped description
                const char* d = trDyn(dsc.c_str());
                float fs = S(9.0f) / (float)FONT_CHAR_H;
                std::vector<std::string> ln; std::string line, word;
                auto commit = [&](){ if (word.empty()) return;
                    std::string tr = line.empty() ? word : line + " " + word;
                    if (!line.empty() && measureText(tr.c_str(), fs) > ctxMaxW) { ln.push_back(line); line = word; }
                    else line = tr; word.clear(); };
                for (const char* q = d; ; ++q) { if (*q==' '||*q=='\n'||*q=='\0'){ commit(); if(*q=='\n') ln.push_back(""); if(*q=='\0') break; } else word.push_back(*q); }
                if (!line.empty()) ln.push_back(line);
                int maxL = 5; if ((int)ln.size() > maxL) ln.resize(maxL);
                float ly = Y(118.0f);
                for (auto& s : ln) { if (!s.empty()) { float tw = measureText(s.c_str(), fs); drawText(s.c_str(), cx - tw*0.5f, ly, fs, tpal.headR, tpal.headG, tpal.headB, 1.0f); } ly += S(11.0f); }
            }
        }
    }

    drawNdsStatusBar(cx, offY, scale);

    // Bottom-corner button legends, like the DSi home menu's "L Camera / Camera R" shoulder
    // hints: X = Options at the bottom-left, Y = Sort at the bottom-right. Each is shown ONLY
    // where its button actually does that in the current menu, mirroring the BTN_NORTH / BTN_WEST
    // handlers in NanoMenuInput.cpp, so the legend never implies an action that is not live here.
    {
        const bool ndsModal = mPs3OptActive || mPs3DlgActive || mOskActive || mMpActive
                              || mPvActive || mVidActive || mPs3WizActive || mPs3TzActive
                              || mPs3LangActive;
        const int tsk = ps3TopScreenKind();
        const char* catNm = (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size())
                          ? mPs3Cats[mPs3CatIdx].name.c_str() : "";
        // Focused browsing item (same lookup as the Minima legend): the current stack row, else the
        // current category's item. Used to name what Y does on it (Pin / Info).
        const Ps3Item* foc = nullptr;
        if (!ndsModal) {
            if (!mPs3Stack.empty()) {
                const auto& its = mPs3Stack.back().items; int s = mPs3Stack.back().sel;
                if (s >= 0 && s < (int)its.size()) foc = &its[s];
            } else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) {
                const auto& its = mPs3Cats[mPs3CatIdx].items;
                if (mPs3ItemIdx >= 0 && mPs3ItemIdx < (int)its.size()) foc = &its[mPs3ItemIdx];
            }
        }
        // Y = Sort: only where Y cycles a Sort order - the photo thumbnail grid, or a media / game
        // column root with content loaded (see NanoMenuInput.cpp BTN_WEST).
        const bool sortLegend = mPs3Xmb && !ndsModal && (
            tsk == PHOTO_GRID ||
            (mPs3Stack.empty() && (
                !strcmp(catNm, "Game") ||
                (!strcmp(catNm, "Photo") && mPhotoLoaded) ||
                (!strcmp(catNm, "Video") && mVideoLoaded && !mVideos.empty()) ||
                (!strcmp(catNm, "Music") && mMusicLoaded && !mMusicTracks.empty()))));
        // Y label, in the exact precedence the BTN_WEST handler uses: Sort first, then Pin/Unpin on a
        // focused app, then Info on a focused game with scraped art. Empty when Y does nothing here.
        const char* yLabel = nullptr;
        if (sortLegend) yLabel = trDyn("Sort");
        else if (mPs3Xmb && !ndsModal && tsk == GS_NONE && foc
                 && foc->kind == PS3_APP && !foc->payloadStr.empty())
            yLabel = isAppPinned(foc->payloadStr) ? trDyn("Unpin") : trDyn("Pin");
        else if (mPs3Xmb && !ndsModal && tsk == GS_NONE && focusedScrapeEntry())
            yLabel = trDyn("Info");
        // X = Options: normal XMB browsing with a focused item (X opens its per-item option menu).
        // The editor / list sub-screens (GS_LIST, CAT_ORDER, ...) give X a different toggle, so the
        // legend is limited to plain browsing (GS_NONE).
        const bool optLegend = mPs3Xmb && !ndsModal && tsk == GS_NONE && foc != nullptr;
        if (yLabel || optLegend) {
            const float fs = S(9.0f) / (float)FONT_CHAR_H;
            const float th = S(9.0f);
            const float gap = S(3.0f), padIn = S(6.0f);
            const float glyphR = S(5.5f), glw = fmaxf(1.4f, S(1.1f));
            // The DSi draws its L/R camera hints on a glossy translucent scrim at the very bottom of
            // the top screen (webapp src/topscreen.js _cameraScrim: y171..192, a grey gradient with a
            // sheen band, flush to the screen edge). Mirror that so the X/Y hints match the theme and
            // stay legible over the field, dark-theme aware (light scrim + dark ink on the light DSi
            // top; dark scrim + light ink on the dark theme). The face glyphs use drawFaceGlyph with
            // Nintendo letters forced (these ARE the X / Y face buttons) so they read as the real
            // DS button prompts regardless of the global PlayStation/Nintendo prompt preference.
            const float scTop = Y(170.0f), scBot = Y(192.0f), scH = scBot - scTop, scRad = S(3.0f);
            const float gcy = scTop + scH * 0.5f;          // glyph + text vertical centre
            const float tvy = gcy - th * 0.5f;             // label top so the text centres on the scrim
            const float scGrey = mNdsDark ? 0.16f : 0.941f;
            const float scAlpha = mNdsDark ? 0.72f : 0.86f;
            const float sheenA  = mNdsDark ? 0.10f : 0.42f;
            auto drawScrim = [&](float x0, float x1) {
                if (x1 <= x0) return;
                drawRoundedRect(x0, scTop, x1 - x0, scH + S(2.0f), scRad, scGrey, scGrey, scGrey, scAlpha);
                drawQuad(x0, scTop + scH * 0.20f, x1 - x0, fmaxf(1.0f, S(1.0f)), 1.0f, 1.0f, 1.0f, sheenA);  // glossy sheen
            };
            const bool prevFaceLetters = mFaceLetters; mFaceLetters = true;   // NDS theme: real X/Y letters
            const bool legendZones = mNdsStack && ndsZonesLive();   // drawn on the touch panel
            auto drawLegend = [&](int glyphRole, const char* label, bool rightSide, uint16_t code) {
                const float lw = measureText(label, fs);
                const float contentW = glyphR * 2.0f + gap + lw;
                float gcx, lx, sx0, sx1;
                if (!rightSide) {   // (X) Options, flush to the left edge
                    gcx = X(0.0f) + padIn + glyphR; lx = gcx + glyphR + gap;
                    sx0 = fmaxf(rx, X(-6.0f)); sx1 = X(0.0f) + padIn + contentW + padIn;
                } else {            // Sort (Y), flush to the right edge
                    gcx = X(255.0f) - padIn - glyphR; lx = gcx - glyphR - gap - lw;
                    sx0 = X(255.0f) - padIn - contentW - padIn; sx1 = fminf(rx + rw, X(261.0f));
                }
                drawScrim(sx0, sx1);
                drawFaceGlyph(glyphRole, gcx, gcy, glyphR, glw, 1.0f, tpal.ink, tpal.ink, tpal.ink);   // 2 = Y, 3 = X
                drawText(label, lx, tvy, fs, tpal.ink, tpal.ink, tpal.ink, 1.0f);
                if (legendZones) touchButtonZone(code, {sx0, scTop, sx1 - sx0, scH});
            };
            if (optLegend)  drawLegend(3, trDyn("Options"), false, BTN_NORTH);   // X
            if (yLabel)     drawLegend(2, yLabel, true, BTN_WEST);               // Y
            mFaceLetters = prevFaceLetters;
        }
    }
    // launch white-wash (top screen): ramps over frames 6..47 (launcher.launchWhiteAlpha:
    // the top screen lags the bottom by 3f), holding white until nano exits to the app. The
    // generic render() fade is gated off for the NDS theme so each screen washes at its own rate.
    if (ndsLaunchOriginMs() > 0) {
        float lf = (float)((int64_t)uptimeMillis() - ndsLaunchOriginMs()) / (1000.0f / 60.0f);
        float fa = (lf - 6.0f) / 41.0f;
        if (fa < 0.0f) fa = 0.0f;
        if (fa > 1.0f) fa = 1.0f;
        if (fa > 0.0f) { drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, fa); mDisplayDirty = true; }
    }
    // Boot hand-off: the TOP screen fades in from white in lock-step with the carousel
    // (both panels dissolve in from the boot's enter-white as the cards drop). Keyed on the
    // carousel's intro clock (mNdsIntroStart) so the two screens stay synchronised.
    if (mNdsIntroStart > 0) {
        float introFrame = (float)((int64_t)uptimeMillis() - mNdsIntroStart) / (1000.0f / 60.0f);
        if (introFrame < 21.0f) {
            float wf = 1.0f - introFrame / 21.0f;
            if (wf > 0.0f) { drawQuad(rx, ry, rw, rh, 1.0f, 1.0f, 1.0f, wf); mDisplayDirty = true; }
        }
    }
    ndsTopLaunchWhite();                  // both screens wash to white on a game launch
    mTextOutlineMode = ndsPrevOutline;   // restore the caller's text outline mode
    mNdsFontPref = ndsPrevFont;   // restore the caller's font preference
}

void NanoMenu::triAA(float x0, float y0, float a0,
                     float x1, float y1, float a1,
                     float x2, float y2, float a2,
                     float r, float g, float b) {
    if (mSolidBatchActive) {
        if (sSolidN + 3 > SOLID_BATCH_MAX_VERTS) flushSolidBatch();
        solidPush((x0 / mWidth) * 2.0f - 1.0f, 1.0f - (y0 / mHeight) * 2.0f, r, g, b, a0);
        solidPush((x1 / mWidth) * 2.0f - 1.0f, 1.0f - (y1 / mHeight) * 2.0f, r, g, b, a1);
        solidPush((x2 / mWidth) * 2.0f - 1.0f, 1.0f - (y2 / mHeight) * 2.0f, r, g, b, a2);
        return;
    }
    // No per-vertex-colour batch open (rare: the clock and dialog glyphs always
    // run inside one). Fall back to a flat solid triangle so nothing vanishes.
    drawTriangle(x0, y0, x1, y1, x2, y2, r, g, b, (a0 + a1 + a2) * (1.0f / 3.0f));
}

// Snapshot the WHOLE framebuffer into mGlassTex, then blur it. We capture the
// full viewport (not just the panel rect) so this is rotation/flip agnostic:
// under DRM rotation the panel-rect-to-FB mapping is rotated and a per-region
// copy grabbed the wrong pixels (the old code just bailed via sDrmGlRotation,
// which is why the frosted glass never appeared on rotated panels like the
// 180-degree Brick). drawFrostedGlass maps each panel vertex into FB-NDC via
// sDrmRotMat so it samples the correct screen region behind the panel.
// Free the glass-blur scratch buffers (downsample pyramid + Gaussian ping-pong +
// the full-screen capture snapshot). These are pure scratch: the overlay bakes its
// backdrop once into mOverlayBgTex and samples only that, so while parked behind a
// game none of this is needed. All paths re-allocate lazily (ensureFbo on tex==0,
// captureGlass gen-on-zero), so this is safe to call on the park transition and the
// next blur/capture rebuilds transparently.
void NanoMenu::freeGlassScratch() {
    for (int i = 0; i < 4; i++) {
        if (mGlassDownTex[i]) { glDeleteTextures(1, &mGlassDownTex[i]); mGlassDownTex[i] = 0; }
        if (mGlassFbo[i])     { glDeleteFramebuffers(1, &mGlassFbo[i]); mGlassFbo[i] = 0; }
        mGlassDownW[i] = mGlassDownH[i] = 0;
    }
    for (int i = 0; i < 2; i++) {
        if (mGlassGaussTex[i]) { glDeleteTextures(1, &mGlassGaussTex[i]); mGlassGaussTex[i] = 0; }
        if (mGlassGaussFbo[i]) { glDeleteFramebuffers(1, &mGlassGaussFbo[i]); mGlassGaussFbo[i] = 0; }
        mGlassGaussW[i] = mGlassGaussH[i] = 0;
    }
    mGlassBlurTex = 0;
    if (mGlassTex) { glDeleteTextures(1, &mGlassTex); mGlassTex = 0; mGlassTexW = mGlassTexH = 0; }
}

bool NanoMenu::captureGlass(float /*x*/, float /*y*/, float /*w*/, float /*h*/) {
    GLint vp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, vp);
    int fbX = vp[0], fbY = vp[1], fbW = vp[2], fbH = vp[3];
    if (fbW <= 0 || fbH <= 0) return false;
    // Self-heal if the snapshot texture was freed while parked (freeGlassScratch).
    if (mGlassTex == 0) { glGenTextures(1, &mGlassTex); mGlassTexW = mGlassTexH = 0; }
    glBindTexture(GL_TEXTURE_2D, mGlassTex);
    if (mGlassTexW != fbW || mGlassTexH != fbH) {
        // A new texture's own filter wants mipmaps: without these it samples black.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fbW, fbH, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        mGlassTexW = fbW; mGlassTexH = fbH;
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fbX, fbY, fbW, fbH);
    // Downsample + separable-Gaussian blur the captured screen.
    blurGlassChain(mGlassTex, mGlassTexW, mGlassTexH);
    return true;
}

bool NanoMenu::copyGlassBlur(GLuint* tex, int* w, int* h) {
    if (mGlassBlurTex == 0 || mGlassBlurTex != mGlassGaussTex[1] || mGlassGaussFbo[1] == 0) return false;
    glActiveTexture(GL_TEXTURE0);
    if (*tex == 0) { glGenTextures(1, tex); *w = *h = 0; }
    glBindTexture(GL_TEXTURE_2D, *tex);
    if (*w != mGlassBlurW || *h != mGlassBlurH) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mGlassBlurW, mGlassBlurH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        *w = mGlassBlurW; *h = mGlassBlurH;
    }
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, mGlassGaussFbo[1]);   // blurGlassChain's last target
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, mGlassBlurW, mGlassBlurH);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    return true;
}

// Blur the PS3 XMB live wave/gradient scene (ps3bg::workTex) WITHOUT a full
// framebuffer capture. workTex is already rendered into its own FBO each frame
// (the gradient + additive wave), so reading it costs no mid-frame tile flush -
// unlike captureGlass's glCopyTexSubImage2D, which forces a resolve on this
// tiler GPU (~20ms) and dropped submenus to ~40fps. The blur result lands in
// mGlassBlurTex in LOGICAL (un-rotated) orientation spanning the frame, so the
// frosted panel must sample it with drawFrostedGlass(..., waveSpace=true).
// Returns false if the wave is not ready yet (caller keeps the prior blur).
bool NanoMenu::captureGlassFromWave() {
    GLuint wt = ps3bg::workTex();
    if (wt == 0) return false;
    if (ps3bg::still()) {   // a look's own background, small and even: nothing to blur
        mGlassBlurTex = wt;
        ps3bg::workTexSize(&mGlassBlurW, &mGlassBlurH);
        return true;
    }
    int fw = (int)(ps3::gFrameW + 0.5f);
    int fh = (int)(ps3::gFrameH + 0.5f);
    if (fw < 8 || fh < 8) return false;
    // 2 downsample levels (~1/4 res) box pyramid + NO Gaussian. A bit more frost
    // than 1/2-res but a SMALLER blur source, so the per-frame tent upsample is
    // cheaper (fewer texture-cache misses) and there is no Gaussian pass: more
    // blur AND faster, which is the perf-positive direction.
    blurGlassChain(wt, fw, fh, 2, 0);
    return true;
}

// Render the full-screen capture (mGlassTex) down through THREE box-filter
// passes (1/2 -> 1/4 -> 1/8) into mGlassDownTex[0..2], then run a TRUE separable
// Gaussian (horizontal then vertical) twice on the 1/8 texture using the two
// scratch buffers mGlassGaussTex[0]/[1]. Leaves the final smooth result in
// mGlassBlurTex / mGlassBlurW/H for drawFrostedGlass to tent-upsample. The 1/8
// downsample plus the side-lobe-free Gaussian collapse the background into
// smooth blurred color with no readable text.
// On any failure (no program, FBO
// incomplete) it falls back to the smallest level it reached (or the full-res
// capture) so the panel still draws. Saves/restores FBO binding, viewport, and
// blend; no pass ever samples the texture it renders to; guards tiny captures.
void NanoMenu::blurGlassChain(GLuint srcTexIn, int srcWIn, int srcHIn,
                              int downLevels, int gaussIters) {
    mGlassBlurTex = srcTexIn;
    mGlassBlurW = srcWIn;
    mGlassBlurH = srcHIn;
    needProgram(kGlassDownProgram);
    if (mGlassDownProgram == 0 || srcWIn < 8 || srcHIn < 8) return;
    if (downLevels < 1) downLevels = 1;
    if (gaussIters < 0) gaussIters = 0;

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    GLboolean wasBlend = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);

    static const GLfloat quad[]  = { -1,-1, 1,-1, 1,1, 1,1, -1,1, -1,-1 };
    static const GLfloat quadT[] = {  0, 0, 1, 0, 1,1, 1,1,  0,1,  0, 0 };

    // (Re)allocate an RGBA FBO texture of size (dw,dh). NPOT + GL_LINEAR +
    // GL_CLAMP_TO_EDGE + no mipmaps (valid in ES2). Returns false if the FBO is
    // incomplete after attaching.
    auto ensureFbo = [&](GLuint* tex, GLuint* fbo, int* tw, int* th,
                         int dw, int dh) -> bool {
        if (*tex == 0 || *tw != dw || *th != dh) {
            if (*tex == 0) glGenTextures(1, tex);
            glBindTexture(GL_TEXTURE_2D, *tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, dw, dh, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            *tw = dw; *th = dh;
        }
        if (*fbo == 0) glGenFramebuffers(1, fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, *tex, 0);
        return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };

    // ---- Stage 1: 3-level box downsample pyramid (1/2, 1/4, 1/8) ----
    glUseProgram(mGlassDownProgram);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(mGlassDownLocTexture, 0);
    glUniform1f(mGlassDownLocOffset, 1.0f);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    const int DOWN_LEVELS = downLevels;    // 3 -> ~1/8 res (strong); 2 -> ~1/4 (half)
    int   srcW = srcWIn, srcH = srcHIn;
    GLuint srcTex = srcTexIn;
    bool   pyramidOk = true;
    for (int i = 0; i < DOWN_LEVELS; i++) {
        int dw = srcW / 2; if (dw < 1) dw = 1;
        int dh = srcH / 2; if (dh < 1) dh = 1;
        if (!ensureFbo(&mGlassDownTex[i], &mGlassFbo[i],
                       &mGlassDownW[i], &mGlassDownH[i], dw, dh)) {
            pyramidOk = false;
            break;                         // keep whatever level we reached
        }
        glViewport(0, 0, dw, dh);
        glBindTexture(GL_TEXTURE_2D, srcTex);
        glUniform2f(mGlassDownLocHalfpixel, 1.0f / (float)srcW, 1.0f / (float)srcH);
        glVertexAttribPointer(mGlassDownLocPosition, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glEnableVertexAttribArray(mGlassDownLocPosition);
        glVertexAttribPointer(mGlassDownLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, quadT);
        glEnableVertexAttribArray(mGlassDownLocTexCoord);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(mGlassDownLocPosition);
        glDisableVertexAttribArray(mGlassDownLocTexCoord);
        srcTex = mGlassDownTex[i]; srcW = dw; srcH = dh;
        mGlassBlurTex = srcTex; mGlassBlurW = srcW; mGlassBlurH = srcH;
    }

    // ---- Stage 2: separable Gaussian (H then V), run GAUSS_ITERS times ----
    // Each H+V iteration multiplies the effective sigma by ~sqrt(2); two passes
    // give a wide, smooth frost that erases even bright large title text. The
    // >=2 size check prevents 1/srcH div issues / degenerate 1px gauss textures
    // on odd captures (falls back cleanly to the box-pyramid result). Both
    // ping-pong buffers are allocated up front so the loop just swaps targets.
    // gaussIters == 0 skips the Gaussian entirely: mGlassBlurTex keeps the box
    // downsample-pyramid result (cheaper, lighter frost). The downsample loop
    // already left mGlassBlurTex pointing at the last (smallest) level.
    if (gaussIters > 0) needProgram(kGlassGaussProgram);
    bool gaussOk = (gaussIters > 0 && mGlassGaussProgram != 0 && pyramidOk && srcW >= 2 && srcH >= 2);
    if (gaussOk)
        gaussOk = ensureFbo(&mGlassGaussTex[0], &mGlassGaussFbo[0],
                            &mGlassGaussW[0], &mGlassGaussH[0], srcW, srcH);
    if (gaussOk)
        gaussOk = ensureFbo(&mGlassGaussTex[1], &mGlassGaussFbo[1],
                            &mGlassGaussW[1], &mGlassGaussH[1], srcW, srcH);
    if (gaussOk) {
        glUseProgram(mGlassGaussProgram);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(mGlassGaussLocTexture, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glVertexAttribPointer(mGlassGaussLocPosition, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glEnableVertexAttribArray(mGlassGaussLocPosition);
        glVertexAttribPointer(mGlassGaussLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, quadT);
        glEnableVertexAttribArray(mGlassGaussLocTexCoord);

        const int GAUSS_ITERS = gaussIters;
        GLuint gsrc = srcTex;                 // first read = pyramid result
        for (int it = 0; it < GAUSS_ITERS; it++) {
            // Horizontal: gsrc -> gauss[0].
            glBindFramebuffer(GL_FRAMEBUFFER, mGlassGaussFbo[0]);
            glViewport(0, 0, srcW, srcH);
            glBindTexture(GL_TEXTURE_2D, gsrc);
            glUniform2f(mGlassGaussLocDir, 1.0f / (float)srcW, 0.0f);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            // Vertical: gauss[0] -> gauss[1] (ping-pong, never read==write).
            glBindFramebuffer(GL_FRAMEBUFFER, mGlassGaussFbo[1]);
            glViewport(0, 0, srcW, srcH);
            glBindTexture(GL_TEXTURE_2D, mGlassGaussTex[0]);
            glUniform2f(mGlassGaussLocDir, 0.0f, 1.0f / (float)srcH);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            gsrc = mGlassGaussTex[1];         // next iteration blurs the result
        }
        glDisableVertexAttribArray(mGlassGaussLocPosition);
        glDisableVertexAttribArray(mGlassGaussLocTexCoord);
        mGlassBlurTex = mGlassGaussTex[1];
        mGlassBlurW = srcW; mGlassBlurH = srcH;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    if (wasBlend) glEnable(GL_BLEND);
}

// Enable a scissor covering the LOGICAL rect (x,y,w,h) in menu coordinates,
// valid for any panel rotation/flip. The call sites this replaces hand-rolled
// a switch on sDrmRotationDeg alone, which ignored the flips composed into
// sDrmRotMat (the persist.gammaos.nano.drm_flip_h/v device props, and the
// DRM PRIME scanout Y-flip on non-rotated installs): on a rotated+flipped
// panel (RG Vita Pro: 270 install + drm_flip_v=1, matrix [0,-1,-1,0]) every
// band landed MIRRORED, clipping content that should be visible --
// highlighted labels truncated mid-string, the boot-logo wipe scissoring
// away the entire logo. Transform the rect's two opposite corners
// through the SAME composed matrix the vertex shaders apply (uRotation =
// sDrmRotMat); it is always a signed permutation of the axes, so min/max of
// two opposite corners is the exact window-space rect. NDC maps to pixels via
// the CURRENT viewport, which is authoritative: under rotation the main pass
// renders into the panel-native AHB FBO while mWidth/mHeight stay logical.
// Only valid during the main full-target pass (true for every caller); do not
// call inside offscreen sub-viewport passes (blur/capture) without rework.
void NanoMenu::scissorLogicalRect(float x, float y, float w, float h) {
    float lx0 = (x / mWidth) * 2.0f - 1.0f;
    float lx1 = ((x + w) / mWidth) * 2.0f - 1.0f;
    float ly0 = 1.0f - ((y + h) / mHeight) * 2.0f;
    float ly1 = 1.0f - (y / mHeight) * 2.0f;
    float ax = lx0, ay = ly0, bx = lx1, by = ly1;
    if (sDrmGlRotation) {
        ax = sDrmRotMat[0] * lx0 + sDrmRotMat[2] * ly0;
        ay = sDrmRotMat[1] * lx0 + sDrmRotMat[3] * ly0;
        bx = sDrmRotMat[0] * lx1 + sDrmRotMat[2] * ly1;
        by = sDrmRotMat[1] * lx1 + sDrmRotMat[3] * ly1;
    }
    float loX = fminf(ax, bx), hiX = fmaxf(ax, bx);
    float loY = fminf(ay, by), hiY = fmaxf(ay, by);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    int sx = vp[0] + (int)floorf((loX + 1.0f) * 0.5f * (float)vp[2]);
    int sy = vp[1] + (int)floorf((loY + 1.0f) * 0.5f * (float)vp[3]);
    int sw = (int)ceilf((hiX - loX) * 0.5f * (float)vp[2]);
    int sh = (int)ceilf((hiY - loY) * 0.5f * (float)vp[3]);
    if (sw < 0) sw = 0;
    if (sh < 0) sh = 0;
    glEnable(GL_SCISSOR_TEST);
    glScissor(sx, sy, sw, sh);
}

// Draw the frosted panel sampling mGlassTex (captured by captureGlass with the
// same rect). texcoords are v-flipped because the FB snapshot is y-up.
void NanoMenu::drawFrostedGlass(float x, float y, float w, float h, float radius,
                                float tr, float tg, float tb, float tintA, float fade,
                                bool waveSpace, float tonemapOverride,
                                GLuint srcTexOverride, int srcOverrideW, int srcOverrideH) {
    float x0 = (x / mWidth) * 2.0f - 1.0f;
    float y0 = 1.0f - ((y + h) / mHeight) * 2.0f;
    float x1 = ((x + w) / mWidth) * 2.0f - 1.0f;
    float y1 = 1.0f - (y / mHeight) * 2.0f;
    GLfloat verts[] = { x0,y0, x1,y0, x1,y1, x1,y1, x0,y1, x0,y0 };
    float hw = w * 0.5f, hh = h * 0.5f;
    GLfloat local[] = { -hw,hh, hw,hh, hw,-hh, hw,-hh, -hw,-hh, -hw,hh };
    // Texcoords: map each panel vertex through the SAME transform the vertex
    // shader applies (uRotation = sDrmRotMat), into FB-NDC, then to [0,1]. This
    // samples the full-screen blur texture at exactly the screen pixels behind
    // the panel for any rotation/flip (identity matrix => the usual 0..1 map).
    // sDrmRotMat is column-major: (rx,ry) = (m0*lx+m2*ly, m1*lx+m3*ly).
    //
    // waveSpace: the blur source is ps3bg::workTex (captureGlassFromWave), which
    // is already in LOGICAL (un-rotated) orientation, GL y-up, spanning the frame.
    // So map logical NDC straight to [0,1] with NO rotation - the vertex position
    // still goes through uRotation for display, but the texcoord stays logical.
    auto fbTex = [waveSpace](float lx, float ly, float& tu, float& tv) {
        if (waveSpace) { tu = lx * 0.5f + 0.5f; tv = ly * 0.5f + 0.5f; return; }
        float rx = sDrmRotMat[0] * lx + sDrmRotMat[2] * ly;
        float ry = sDrmRotMat[1] * lx + sDrmRotMat[3] * ly;
        tu = rx * 0.5f + 0.5f;
        tv = ry * 0.5f + 0.5f;
    };
    GLfloat tex[12];
    fbTex(x0, y0, tex[0],  tex[1]);
    fbTex(x1, y0, tex[2],  tex[3]);
    fbTex(x1, y1, tex[4],  tex[5]);
    fbTex(x1, y1, tex[6],  tex[7]);
    fbTex(x0, y1, tex[8],  tex[9]);
    fbTex(x0, y0, tex[10], tex[11]);
    float mh = (hw < hh ? hw : hh);
    if (radius > mh) radius = mh;
    if (radius < 0.0f) radius = 0.0f;
    // Tent-upsample spread, in texels of the 1/8-res Gaussian-blurred texture.
    // The heavy frost already comes from the 1/8 downsample + separable Gaussian;
    // this is just a ~1-texel tent for smooth bilinear magnification without
    // over-spreading past the rounded panel edge.
    // srcTexOverride lets a caller sample its OWN persistent blur texture instead of the
    // shared mGlassBlurTex (used by the clock backdrop, whose 30Hz-throttled blur must not
    // be clobbered by the later chrome-glow blurGlassChain). 0 = the usual shared source.
    int   bw = srcTexOverride ? srcOverrideW : ((mGlassBlurW > 0) ? mGlassBlurW : mGlassTexW);
    int   bh = srcTexOverride ? srcOverrideH : ((mGlassBlurH > 0) ? mGlassBlurH : mGlassTexH);
    float texelX = (bw > 0) ? 1.0f / (float)bw : 0.02f;
    float texelY = (bh > 0) ? 1.0f / (float)bh : 0.02f;
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    needProgram(kGlassProgram);
    glUseProgram(mGlassProgram);
    glUniformMatrix2fv(mGlassLocRotation, 1, GL_FALSE, sDrmRotMat);
    glUniform2f(mGlassLocHalf, hw, hh);
    glUniform1f(mGlassLocRadius, radius);
    glUniform2f(mGlassLocTexel, texelX, texelY);
    glUniform4f(mGlassLocTint, tr, tg, tb, tintA);
    glUniform1f(mGlassLocAlpha, fade);
    // waveSpace blur samples the LINEAR scene (ps3bg::workTex); tonemap it to
    // display space so the frosted backdrop matches the on-screen background.
    // 1.6846 = uExposure(1.05)/uWhiteLevel(0.899181) * LOG2E(1.442695).
    // tonemapOverride >= 0 forces the exp2 tonemap amount (the live-app backdrop passes 0:
    // the captured app is already display sRGB, so it must NOT be tonemapped like the LINEAR wave).
    // The still picture of a look without the wave holds display colours too.
    float glassTm = (tonemapOverride >= 0.0f) ? tonemapOverride
                                              : (waveSpace && !ps3bg::still() ? 1.6846f : 0.0f);
    if (mGlassLocTonemap >= 0) glUniform1f(mGlassLocTonemap, glassTm);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, srcTexOverride ? srcTexOverride
                                                : ((mGlassBlurTex != 0) ? mGlassBlurTex : mGlassTex));
    glUniform1i(mGlassLocTexture, 0);
    glVertexAttribPointer(mGlassLocPosition, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(mGlassLocPosition);
    glVertexAttribPointer(mGlassLocLocal, 2, GL_FLOAT, GL_FALSE, 0, local);
    glEnableVertexAttribArray(mGlassLocLocal);
    glVertexAttribPointer(mGlassLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, tex);
    glEnableVertexAttribArray(mGlassLocTexCoord);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(mGlassLocPosition);
    glDisableVertexAttribArray(mGlassLocLocal);
    glDisableVertexAttribArray(mGlassLocTexCoord);
}

// ---------------------------------------------------------------------------
// FreeType font initialization
// ---------------------------------------------------------------------------

static const char* const kCjkFont = "/system/fonts/NotoSansCJK-Regular.ttc";

// A font whole in memory, so that no letter of it ever waits for the storage. nullptr: no such file, or no font.
static std::shared_ptr<const std::vector<uint8_t>> openFontFile(FT_Library lib, const std::string& path, FT_Face* face) {
    nanofont::FileReader reader;
    auto bytes = std::make_shared<std::vector<uint8_t>>();
    if (!nanofont::readAll(reader, path, 32 * 1024 * 1024, bytes.get()) ||
        FT_New_Memory_Face(lib, bytes->data(), (FT_Long)bytes->size(), 0, face) != 0)
        return nullptr;
    return bytes;
}

// Nano's fonts in their fixed order: a letter comes from the first one that has it, and the renderer addresses
// some of them by their place. Open here, whole in Nano's memory, are only those that nearly every text of this
// home needs: the Latin ones, and the theme's own. The others are the FontSet's, which reads what a text needs of
// them in the background (NanoFontSet.h, CU-FONTS); the menu's language has its letters asked for right away.
// Touches only what it is given, so the startup worker runs it with its own FT_Library, handed to the render
// thread once it is done.
static void openFontFaces(MenuFonts* fonts, size_t maxFaces) {
    using Script = nanofont::FontSet::Script;
    const auto reader = std::make_shared<nanofont::FileReader>();
    const auto put = [&](FT_Face face, std::shared_ptr<const std::vector<uint8_t>> bytes, int inSet, bool pictures) {
        fonts->faces.push_back(face);
        fonts->bytes.push_back(std::move(bytes));
        fonts->inSet.push_back(inSet);
        fonts->pictures.push_back(pictures);
        return (int)fonts->faces.size() - 1;
    };
    // Its place, or -1: no such file, or no font.
    const auto openNow = [&](const char* path) {
        FT_Face face = nullptr;
        auto bytes = openFontFile(fonts->lib, path, &face);
        if (!bytes || fonts->faces.size() >= maxFaces) return -1;
        ALOGD("NanoMenu: loaded font: %s", path);
        fonts->files.emplace_back(path, bytes);
        return put(face, std::move(bytes), -1, !FT_IS_SCALABLE(face));
    };
    // Theme override: a theme can replace the primary (Latin/UI) typeface by
    // pointing persist.gammaos.nano.font at any .ttf/.otf (absolute path). This is
    // the font-themeability hook; it loads as the first face so it wins for Latin,
    // while CJK / Arabic / Thai / Hebrew / emoji still fall through to the Noto
    // faces below. Empty / unloadable -> the bundled Rodin path runs as normal.
    char fontProp[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.font", fontProp, "");
    if (fontProp[0]) openNow(fontProp);
    // PS3 Rodin so Latin text uses the authentic XMB font when no theme font is
    // set. Prefer the dev push dir, then the shipped asset.
    const char* rodinPaths[] = {
        "/data/system/nano_xmb/fonts/ps3-rodin-regular.ttf",
        "/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf",
    };
    if (fonts->faces.empty())
        for (const char* rp : rodinPaths)
            if (openNow(rp) >= 0) break;

    const std::string own = rodinPaths[1];
    const std::string pack = own.substr(0, own.find("nano_xmb/")) + nanofont::kPackFolder;
    std::string why;
    nanofont::FontWorker::Setup setup;
    setup.reader = reader;
    setup.index = nanofont::readIndex(*reader, pack, &why);
    if (!setup.index) ALOGW("NanoMenu: no pack of the common letters (%s): the fonts are read by themselves", why.c_str());
    setup.pack = pack + "/" + nanofont::kPackName;
    setup.open = nanofont::fontOpener(setup.index, setup.pack);
    setup.wake = [] { FrameFlag::wake(); };
    setup.nowMs = [] { return (int64_t)uptimeMillis(); };
    fonts->set = std::make_shared<nanofont::FontSet>(std::move(setup));
    const auto addLater = [&](const std::string& path, Script script, int face = 0) {
        if (fonts->faces.size() >= maxFaces) return -1;
        const int inSet = fonts->set->add(path, script, face);
        if (inSet < 0) {
            ALOGW("NanoMenu: no font: %s", path.c_str());
            return -1;
        }
        return put(nullptr, nullptr, inSet, script == Script::Emoji);
    };

    // The language as nanoInitLocaleFromSystem will read it: it has not run yet. followCjkFace mends it if the
    // two differ.
    char locale[PROPERTY_VALUE_MAX] = {};
    property_get("persist.sys.locale", locale, "en-US");
    const std::string language = nanolocale::i18nCodeForLocale(locale);
    const struct {
        const char* path;
        Script script;
    } fontPaths[] = {
        {"/system/fonts/Roboto-Regular.ttf", Script::Other},
        {"/system/fonts/DroidSans.ttf", Script::Other},
        {kCjkFont, Script::Cjk},
        {"/system/fonts/NotoNaskhArabic-Regular.ttf", Script::Arabic},
        {"/system/fonts/NotoSansThai-Regular.ttf", Script::Thai},
        {"/system/fonts/NotoSansHebrew-Regular.ttf", Script::Hebrew},
        {"/system/fonts/NotoColorEmoji.ttf", Script::Emoji},
    };
    for (const auto& f : fontPaths) {
        if (f.script != Script::Other) {
            const int slot = addLater(f.script == Script::Emoji ? nanofont::emojiFile(f.path) : f.path, f.script,
                                      f.script == Script::Cjk ? nanocjk::menuFaceFor(language) : 0);
            if (f.script == Script::Cjk) fonts->cjk = slot;
        } else if (!nanofont::sameFile(f.path, fontPaths[0].path) || f.path == fontPaths[0].path) {   // DroidSans is a link to Roboto
            if (openNow(f.path) < 0) ALOGW("NanoMenu: failed to load font: %s", f.path);
        }
    }
    // What this home writes with, beside those: the DSi's own typeface, or ES-DE's and its symbols.
    const int home = property_get_int32("persist.gammaos.nano.ndstheme", 0);
    const auto openOrLater = [&](const char* path, bool now) {
        const int slot = now ? openNow(path) : -1;
        return slot >= 0 ? slot : addLater(path, Script::Other);
    };
    // FontAwesome icon glyphs. ES-DE merges FontAwesome as a fallback into its font stack so themes
    // can use its private-use-area codepoints: the gamelist info line's controller (U+F11B) and star
    // (U+F005) counters, the folder/filter markers, and similar. Loaded as a plain fallback face - it
    // carries no ASCII so it never shadows normal text; ensureGlyph reaches it only after the Latin,
    // CJK and emoji faces miss the codepoint. Dev push dir first, then the shipped asset.
    openOrLater(access("/data/system/nano_xmb/fonts/fontawesome-webfont.ttf", R_OK) == 0
                    ? "/data/system/nano_xmb/fonts/fontawesome-webfont.ttf"
                    : "/system/etc/nano_xmb/fonts/fontawesome-webfont.ttf", home == 3);
    // DSi System Menu theme font: M PLUS Rounded 1c (OFL), for letters and digits alike.
    // Loaded as an extra face; ensureGlyph prefers it only while mNdsFontPref is set, so
    // normal menu text is untouched. Dev-override under /data first, then the bundled path.
    const char* ndsDev = "/data/system/nano_xmb/nds/dsvecnum.ttf";
    fonts->nds = openOrLater(access(ndsDev, R_OK) == 0 ? ndsDev : "/system/etc/nano_xmb/nds/dsvecnum.ttf", home == 1);
    // ES-DE's built-in default typeface. ES-DE renders any theme element that does not set its own
    // <fontPath> - help prompts, the system-view game counter, unstyled labels - in this font. The
    // exact weight matters: ES-DE's getDefaultPath() returns FONT_PATH_REGULAR, which is defined as
    // Akrobat-SemiBold.ttf (Font.h), NOT Akrobat-Regular; every default TextComponent/HelpComponent
    // starts on Font::get(..., getDefaultPath()). SemiBold is a touch heavier and wider than Regular,
    // so loading Regular here left no-fontPath text visibly thin and narrow against the control. Load
    // SemiBold to match ES-DE's metrics (fall back to Regular only if SemiBold is absent). Returned
    // from esdeFontFace for an empty path; only the ES-DE engine consults it, XMB/DSi/Minima untouched.
    // Dev push dir first, then the shipped asset.
    fonts->esdeDefault = openOrLater(NanoMenu::esdeDefaultFontPath(), home == 3);
    if (fonts->esdeDefault < 0) ALOGW("NanoMenu: ES-DE default font (Akrobat) not found; no-fontPath text uses the UI font");
    fonts->set->setLanguage(language, (int64_t)uptimeMillis());
}

const char* NanoMenu::esdeDefaultFontPath() {
    const char* paths[] = {"/data/system/nano_xmb/fonts/akrobat-semibold.ttf",
                           "/system/etc/nano_xmb/fonts/akrobat-semibold.ttf",
                           "/data/system/nano_xmb/fonts/akrobat-regular.ttf",
                           "/system/etc/nano_xmb/fonts/akrobat-regular.ttf"};
    for (const char* p : paths)
        if (access(p, R_OK) == 0) return p;
    return paths[3];
}

void NanoMenu::initFonts() {
    StartupPreload* pre = startupPreloadJoin();
    MenuFonts own;
    MenuFonts& fonts = pre && pre->fontsOk ? pre->fonts : own;
    if (!fonts.lib) {
        if (FT_Init_FreeType(&fonts.lib) != 0) {
            ALOGE("NanoMenu: FreeType init failed");
            return;
        }
        openFontFaces(&fonts, MAX_FT_FACES);
    }
    mFtLib = fonts.lib;
    fonts.lib = nullptr;   // adopted
    mFtNumFaces = (int)fonts.faces.size();
    for (size_t i = 0; i < fonts.faces.size(); i++) {
        mFtFaces[i] = fonts.faces[i];
        mFtBytes[i] = std::move(fonts.bytes[i]);
        mFtFont[i] = fonts.inSet[i];
        mFtPictures[i] = fonts.pictures[i] != 0;
    }
    mFontFiles = std::move(fonts.files);
    mFonts = std::move(fonts.set);
    mNdsFontIdx = mNdsNumIdx = fonts.nds;
    mEsdeDefaultFace = fonts.esdeDefault;
    mFtOwnFaces = mFtNumFaces;
    // Base atlas render size. Higher = sharper LARGE text (the setup-wizard
    // welcome greeting is drawn at ~57-85px and was upscaling/blurring from a
    // 48px atlas). Displayed text size is FONT_CHAR_H*scale (independent of
    // mFontSize), so this only raises the source resolution: crisper big text
    // and crisper minified text, with no layout change and no outline change.
    mFontSize = 64;
    // A menu in Japanese, Chinese, Korean, Arabic, Thai or Hebrew: its letters have been on their way since the
    // startup worker began, and the first picture has them if the storage is no slower than this.
    for (const int64_t t0 = (int64_t)uptimeMillis(); !mFonts->languageReady() && (int64_t)uptimeMillis() - t0 < 250;
         usleep(2000))
        if (mFonts->due((int64_t)uptimeMillis())) mFonts->take((int64_t)uptimeMillis());
    // Create RGBA glyph atlas: 2048x2048 (16 MB) with 2 GB of RAM or more, else
    // 1024x2048 (8 MB). One screen's working set is a few hundred glyphs, but glyphs
    // are cached per pixel size, and a monitor beside the panel (dual screen) draws
    // every label at two sizes each frame, which can overflow 1024x2048 and make the
    // resetGlyphAtlas() recycle run every frame (FreeType re-rasterizing the visible
    // text each time). About half could be saved by moving mono glyphs to
    // LUMINANCE_ALPHA with a separate small RGBA color-emoji atlas, which needs the
    // text batch split per atlas.
    struct sysinfo si = {};
    const bool roomy = sysinfo(&si) == 0 && (unsigned long long)si.totalram * si.mem_unit >= (2ULL << 30) * 9 / 10;
    mAtlasW = roomy ? 2048 : 1024;
    mAtlasMaxH = 2048;
    // Its first quarter alone, and more as letters come (growGlyphAtlas); 0: all of it at once, as before.
    mAtlasH = property_get_bool("persist.gammaos.nano.glyph_grow", true) ? nanoglyph::startH(mAtlasMaxH) : mAtlasMaxH;
    // Packing starts in the corner: every glyph carries its own transparent ring (see
    // nanoglyph::pack), so the atlas edge needs no spare texel of its own.
    mAtlasCurX = 0;
    mAtlasCurY = 0;
    mAtlasRowH = 0;
    glGenTextures(1, &mGlyphAtlasTex);
    glBindTexture(GL_TEXTURE_2D, mGlyphAtlasTex);
    // Plain GL_LINEAR everywhere. The old mipmap-minification AA path
    // (setGlyphAtlasAA) is a permanent no-op now that glyphs rasterize at their
    // exact display pixel size, so the atlas needs no mip chain: keeping only
    // level 0 saves ~5 MB of GPU memory per process (it is mlocked-resident on
    // this RAM-tight panel) and avoids a full-atlas glGenerateMipmap on recycle.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Not filled: each glyph brings its own ring of white with alpha 0 (ensureGlyph: RGB stays 255, so
    // there is no dark fringe) and nothing past the ring is ever read, as after resetGlyphAtlas, which
    // leaves the old glyphs in. Filling it sent 16 MB at every start (BOOT-1S).
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mAtlasW, mAtlasH, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    // No mip chain: MIN_FILTER is GL_LINEAR (level 0 only), so the texture is
    // complete without one.
    ALOGD("NanoMenu: font atlas %dx%d, %d faces loaded", mAtlasW, mAtlasH, mFtNumFaces);
}

// Toggle crisp anti-aliased text on the glyph atlas. On: trilinear minification
// (GL_LINEAR_MIPMAP_LINEAR) gives a clean, shimmer-free coverage sample, and the
// text shader's uSharp pass re-sharpens the glyph edge to ~1px so the result is
// crisp, not the soft trilinear blur. Off: plain GL_LINEAR + uSharp 0 (byte
// identical to the original text path). Scoped per region: the home-XMB menu
// content, the dialogs and the setup wizard (after the Hello screen) turn it on;
// the OSK, the welcome greeting and legacy menus stay off. MIN_FILTER is
// texture-object state (one call covers the region); mTextSharp is uploaded by
// drawText. mGlyphAtlasMinFilter skips redundant GL calls.
void NanoMenu::setGlyphAtlasAA(bool /*on*/) {
    // Superseded by per-size glyph rasterization: glyphs are now rendered at their
    // exact display pixel size and blitted 1:1, which is inherently crisp, so the
    // mipmap-minification + shader edge-sharpen workarounds are disabled (they
    // would re-threshold already-crisp native glyphs). Kept as a no-op so the
    // per-region call sites need no churn. Plain GL_LINEAR + uSharp 0 everywhere.
    mTextSharp = 0.0f;
    if (mGlyphAtlasMinFilter == GL_LINEAR) return;
    glBindTexture(GL_TEXTURE_2D, mGlyphAtlasTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    mGlyphAtlasMinFilter = GL_LINEAR;
}

// ---------------------------------------------------------------------------
// Glyph caching
// ---------------------------------------------------------------------------

// Recycle the glyph atlas: drop every cached glyph and rewind the packing
// cursor so the next rasterizations refill from the top. Called when the atlas
// fills mid-frame. The visible working set (the menu plus an open keyboard) is a
// few hundred glyphs and packs into a small corner of the 2048x2048 atlas, so a
// recycle reclaims all the space taken by glyphs from screens no longer shown.
// The texture itself is not cleared, so old glyph pixels stay in it. They are NOT harmless on their
// own: GL_LINEAR reads one texel past a glyph's bitmap whenever its quad is not on whole pixels, and
// that texel could be an old glyph's. Every pack therefore writes the glyph's transparent ring too
// (ensureGlyph), which overwrites exactly the texels a sample can reach; nothing else is ever read.
// A pass for another panel: its glyphs may recycle the atlas once too, unless recycling has gone on
// frame after frame (both panels' glyphs never fit: each would re-rasterize the other's every frame).
void NanoMenu::glyphPanelPass() {
    if (mGlyphRecycleStreak < 30) mGlyphAtlasReset = false;
}

// Twice the height, the letters copied by the GPU. What was drawn from the old texture is finished with it; a
// string being laid out is laid out again (mGlyphAtlasGen), as after a recycle.
bool NanoMenu::growGlyphAtlas() {
    if (!nanoglyph::mayGrow(mAtlasH, mAtlasMaxH, uptimeMillis(), mAtlasGrowMs)) return false;
    const int fromH = mAtlasH, toH = nanoglyph::grownH(mAtlasH, mAtlasMaxH);
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; i++) {}   // an older error is not this one's
    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mAtlasW, toH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mGlyphAtlasTex, 0);
    const bool readable = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (readable) glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, mAtlasW, fromH);
    const GLenum err = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glDeleteFramebuffers(1, &fbo);
    if (!readable || err != GL_NO_ERROR) {
        glDeleteTextures(1, &tex);
        // It is recycled meanwhile; for good where it cannot be copied.
        if (err == GL_OUT_OF_MEMORY) mAtlasGrowMs = uptimeMillis() + nanoglyph::kGrowAgainMs;
        else mAtlasMaxH = mAtlasH;
        ALOGW("NanoMenu: font atlas stays at %dx%d: %s 0x%x", mAtlasW, mAtlasH, readable ? "GL error" : "not readable", err);
        return false;
    }
    glDeleteTextures(1, &mGlyphAtlasTex);
    mGlyphAtlasTex = tex;
    mGlyphAtlasMinFilter = GL_LINEAR;
    mAtlasH = toH;
    for (auto& g : mGlyphCache) {
        g.second.v0 = nanoglyph::grownV(g.second.v0, fromH, toH);
        g.second.v1 = nanoglyph::grownV(g.second.v1, fromH, toH);
    }
    mGlyphAtlasGen++;
    ALOGI("NanoMenu: font atlas %dx%d now, for %zu letters", mAtlasW, mAtlasH, mGlyphCache.size());
    return true;
}

void NanoMenu::glyphAtlasRoom() {
    if (mAtlasH < mAtlasMaxH && nanoglyph::nearlyFull(mAtlasCurY, mAtlasRowH, mAtlasH)) growGlyphAtlas();
}

void NanoMenu::resetGlyphAtlas() {
    mGlyphAtlasGen++;
    static int64_t sLastLogMs = 0;
    static unsigned sSinceLog = 0;
    sSinceLog++;
    const int64_t now = (int64_t)uptimeMillis();
    if (now - sLastLogMs >= 10000) {   // every frame would flood the log when two screens overflow it
        ALOGI("NanoMenu: glyph atlas recycled (%u times in %lld ms)", sSinceLog,
              sLastLogMs ? (long long)(now - sLastLogMs) : 0LL);
        sLastLogMs = now;
        sSinceLog = 0;
    }
    mGlyphCache.clear();
    mTextWidthCache.clear();   // widths reference glyph advances we just dropped
    mAtlasCurX = 0;
    mAtlasCurY = 0;
    mAtlasRowH = 0;
}

// Called each frame and where a picker previews a language: one comparison, until the language is another. Then
// its own letters are asked for, and the CJK file's face for it. Until that face is here (3 s at most, on a card
// that answers slowly) the letters drawn already stand and new ones wait; fontsTick puts the new forms in their
// place, all at once. Render thread.
void NanoMenu::followCjkFace() {
    const int locale = (int)nanoGetLocale();
    if (locale == mCjkLocale) return;
    mCjkLocale = locale;
    if (mFonts) mFonts->setLanguage(nanoLocaleCode(), (int64_t)uptimeMillis());
}

void NanoMenu::fontsTick() {
    followCjkFace();
    if (!mFonts) return;
    const int64_t now = (int64_t)uptimeMillis();
    if (!mFonts->due(now)) return;
    const nanofont::FontSet::News news = mFonts->take(now);
    if (news.forms) resetGlyphAtlas();
    for (const uint64_t key : news.letters) {
        auto it = mGlyphCache.find(key);
        if (it == mGlyphCache.end() || it->second.awaited == 0) continue;
        if (it->second.guessed) mGlyphCache.erase(it);   // its width may be known by now
        else it->second.asked = false;                   // the next text with it tries again (awaitedGlyph)
    }
    if (!news.redraw) return;
    mFontNews++;
    mPspBottomCacheValid = false;
}

NanoMenu::FontBytes NanoMenu::fontFileInMemory(const std::string& path) const {
    for (const auto& [name, bytes] : mFontFiles)
        if (name == path) return bytes;
    return nullptr;
}

void NanoMenu::foreseeText(uint32_t scripts) {
    if (mFonts) mFonts->foresee(scripts);
}

FT_Face NanoMenu::fontFace(int slot) const {
    if (mFtFaces[slot]) return mFtFaces[slot];
    return mFtFont[slot] >= 0 ? mFonts->face(mFtFont[slot]) : nullptr;
}

// Load an ES-DE theme's typeface (an absolute .ttf/.otf path from a text element's fontPath) into
// a spare FT face and return its mFtFaces index, so drawText/measureText can prefer it. Cached by
// path (failures cached as -1). Returns -1 for an empty path, a missing file, or no free face slot,
// in which case the caller falls back to the default UI font chain.
int NanoMenu::esdeFontFace(const std::string& path) {
    // No <fontPath>: ES-DE falls back to its bundled Akrobat typeface, so use that (not nano's wider
    // UI default) to keep no-fontPath text at ES-DE's metrics. mEsdeDefaultFace is -1 if Akrobat did
    // not load, which drawText/measureText treat as the UI font (previous behaviour).
    if (path.empty() && (mEsdeDefaultFace < 0 || mFtFaces[mEsdeDefaultFace])) return mEsdeDefaultFace;
    auto it = mEsdeFontFaces.find(path);
    if (it != mEsdeFontFaces.end()) return it->second;
    // Its bytes have been read with the theme, on the thread that built it (EsdeThemeBuilder); here only where
    // that thread did not know of it. Akrobat too, where the ES-DE home came up after another one.
    int idx = path.empty() ? mEsdeDefaultFace : mFtNumFaces;
    if (mFtLib && idx < MAX_FT_FACES) {
        const std::string file = path.empty() ? esdeDefaultFontPath() : path;
        FT_Face face = nullptr;
        FontBytes bytes;
        if (!esdeTakeFont(file, &bytes)) bytes = openFontFile(mFtLib, file, &face);
        else if (bytes && FT_New_Memory_Face(mFtLib, bytes->data(), (FT_Long)bytes->size(), 0, &face) != 0) bytes.reset();
        if (bytes) {
            mFtFaces[idx] = face;
            mFtBytes[idx] = std::move(bytes);
            if (path.empty()) return idx;
            mFtFont[idx] = -1;
            mFtPictures[idx] = !FT_IS_SCALABLE(face);
            mFtNumFaces++;
            ALOGD("NanoMenu: loaded ES-DE theme font: %s (face %d)", path.c_str(), idx);
            return mEsdeFontFaces[path] = idx;
        }
    }
    return mEsdeFontFaces[path] = path.empty() ? idx : -1;
}

// Frees the theme's faces, and with them every cached glyph and width: those are kept by face number, and the
// next theme's faces get the same numbers. Render thread, between two themes (ensureEsdeTheme).
void NanoMenu::esdeFreeFonts() {
    mEsdeFontFaces.clear();   // the paths that failed too
    if (mEsdeDocSerial != 0) esdeForgetFonts();   // before the first theme: they have been read ahead for it
    if (mFtNumFaces <= mFtOwnFaces) return;
    while (mFtNumFaces > mFtOwnFaces) {
        mFtNumFaces--;
        FT_Done_Face(mFtFaces[mFtNumFaces]);
        mFtFaces[mFtNumFaces] = nullptr;
        mFtBytes[mFtNumFaces].reset();
    }
    resetGlyphAtlas();
}

// The width of a letter that cannot be drawn yet and whose font does not say it: as wide as such letters are.
static int guessedWidth(uint32_t cp, int px) { return cp >= 0x1100 ? px : px / 2; }

const GlyphInfo* NanoMenu::ensureGlyph(uint32_t cp, int rasterPx, int preferFace, float fracEm, bool measuring) {
    if (rasterPx < 6) rasterPx = 6;
    // Regular glyphs rasterise at their own size up to kMonoRasterMax (so text of 65..128 px is drawn
    // 1:1 on whole pixels, not magnified from a 64 px strike); drawText upscales only beyond that.
    if (rasterPx > nanoglyph::kMonoRasterMax) rasterPx = nanoglyph::kMonoRasterMax;
    if (preferFace < 0 || preferFace >= mFtNumFaces) preferFace = -1;
    // ES-DE renders glyphs at the FRACTIONAL em (FT_Set_Char_Size), only meaningful for a non-upscaled
    // mono glyph; drop it once the raster is clamped to the cap (upscale/color take the integer path).
    if (fracEm > (float)nanoglyph::kMonoRasterMax + 0.5f) fracEm = 0.0f;
    const bool useFrac = (fracEm > 1.0f);
    // Fast path: already cached at this raster size (mono), or as a color strike
    // (cached once under mFontSize regardless of the requested size).
    // When rendering DSi-theme text, the DSVec faces cache in a separate slot (a spare
    // high bit) so they never collide with the primary font's glyph at the same size.
    // An ES-DE theme font (preferFace >= 0) caches under its own face index (bits 41-44) so a
    // codepoint drawn from the theme typeface never reuses the default font's cached glyph.
    const uint64_t ndsBit  = mNdsFontPref ? ((uint64_t)1 << 40) : 0;
    const uint64_t faceBit = preferFace >= 0 ? ((uint64_t)(preferFace + 1) << 41) : 0;
    // A fractional (ES-DE) glyph must never share a cache slot with an integer (XMB/DSi/Minima) glyph
    // at the same rasterPx, or a later mode would draw the other mode's raster. Mark it (bit 50, clear
    // of ndsBit/faceBit which use <=46). Same-rasterPx ES-DE glyphs at slightly different fracEm share a
    // slot (sub-pixel, harmless); the fix is the +1px-advance step, which rasterPx buckets already track.
    const uint64_t fracBit = useFrac ? ((uint64_t)1 << 50) : 0;
    const uint64_t monoKey = (((uint64_t)(uint32_t)rasterPx << 32) | cp) | ndsBit | faceBit | fracBit;
    {
        auto it = mGlyphCache.find(monoKey);
        if (it != mGlyphCache.end()) return &it->second;
    }
    const uint64_t colorKey = ((uint64_t)(uint32_t)mFontSize << 32) | cp;
    if (monoKey != colorKey) {
        auto it = mGlyphCache.find(colorKey);
        if (it != mGlyphCache.end() && it->second.color) return &it->second;
    }
    if (mFtNumFaces == 0) return nullptr;

    using Has = nanofont::FontSet::Has;
    int font = -1;
    FT_UInt gi = 0;
    // Whether that font has the letter. Unknown: it is opened to see, before a later font is asked.
    const auto takes = [&](int i) {
        if (const FT_Face f = fontFace(i)) gi = FT_Get_Char_Index(f, cp);
        else if (mFtFont[i] < 0 || mFonts->has(mFtFont[i], cp) == Has::No) return false;
        else gi = 0;
        if (gi != 0 || !fontFace(i)) font = i;
        return font >= 0;
    };
    // ES-DE theme font: try the element's typeface first (it covers Latin), so CJK/Arabic/emoji
    // still fall through to the Noto faces below.
    // A theme font of pictures only (an emoji font) has no outlines to draw text with: the faces below.
    if (preferFace >= 0 && !mFtPictures[preferFace]) takes(preferFace);
    // DSi theme: try the DSVec faces first (digits -> DSVecNum, else DSVec letters).
    if (font < 0 && mNdsFontPref) {
        const int pref = (cp >= '0' && cp <= '9' && mNdsNumIdx >= 0) ? mNdsNumIdx : mNdsFontIdx;
        if (pref >= 0) {
            // All of the DSi home's texts: the whole file at once.
            if (!mFtFaces[pref] && mFtFont[pref] >= 0) mFonts->openAhead(mFtFont[pref], true);
            takes(pref);
        }
    }
    for (int i = 0; font < 0 && i < mFtNumFaces; i++) takes(i);
    if (font < 0 && mFtFaces[0]) {
        // Fallback to '?' in primary font
        gi = FT_Get_Char_Index(mFtFaces[0], '?');
        if (gi != 0) font = 0;
    }
    if (font < 0) {
        // No glyph anywhere (not even '?'): cache a blank so we do not re-probe
        // every face for this codepoint every frame.
        GlyphInfo blank = {};
        blank.scaleW = 1.0f;
        blank.scaleH = 1.0f;
        auto r = mGlyphCache.emplace(monoKey, blank);
        return &r.first->second;
    }
    FT_Face face = fontFace(font);
    const int inSet = mFtFaces[font] ? -1 : mFtFont[font];   // the background reader's
    const bool isColorFace = mFtPictures[font] || (inSet < 0 && font != preferFace && FT_HAS_COLOR(face));

    // Mono glyphs rasterize at the exact display size (crisp); color emoji use a
    // fixed strike normalized to mFontSize. The cache key picks the matching slot.
    const int px = isColorFace ? mFontSize : rasterPx;
    const uint64_t key = isColorFace ? colorKey : monoKey;
    // The DSi theme's DSVec faces are pixel-grid designs and keep full hinting; all else is hinted lightly.
    const bool dsvecFace = font == mNdsFontIdx || font == mNdsNumIdx;
    // The letter's place in a text while it is not here: the width it will have, by the rule FreeType rounds it
    // with (nanofont::widthAt, host-tested), so that nothing moves when it comes.
    const auto awaited = [&](bool asked) {
        GlyphInfo g = {};
        g.awaited = key;
        g.asked = asked;
        g.color = isColorFace;
        g.scaleW = g.scaleH = isColorFace ? (float)mFontSize / 128.0f : 1.0f;   // Noto's emoji: pictures of 136 by 128
        const int size = useFrac ? (int)lroundf(fracEm * 64.0f) : px * 64;
        g.advance = isColorFace ? 136 : dsvecFace ? -1 : mFonts->width(inSet, cp, size);
        if (g.advance < 0) {
            g.guessed = true;
            g.advance = guessedWidth(cp, px);
        }
        return &mGlyphCache.insert_or_assign(key, g).first->second;
    };
    if (inSet >= 0) {
        if (measuring && !mFonts->here(inSet, cp)) return awaited(false);
        const int64_t now = (int64_t)uptimeMillis();
        if (face) mFonts->use(inSet, now);
        else if (mFonts->wait(inSet, key, cp, now)) return awaited(true);
        else return ensureGlyph(cp, rasterPx, preferFace, fracEm);   // it cannot be opened: the next font
    }

    if (isColorFace && FT_HAS_FIXED_SIZES(face)) {
        int bestIdx = 0;
        int bestDiff = 99999;
        for (int i = 0; i < face->num_fixed_sizes; i++) {
            int diff = abs(face->available_sizes[i].height - mFontSize);
            if (diff < bestDiff) { bestDiff = diff; bestIdx = i; }
        }
        FT_Select_Size(face, bestIdx);
    } else if (!isColorFace) {
        // ES-DE path: set the FRACTIONAL char size exactly like es-core Font (FT_Set_Char_Size, 72dpi),
        // so a pixel font's monospace advance rounds the same way (0.5*26.67=13.33->13, not
        // 0.5*27=13.5->14). For integer em this is identical to FT_Set_Pixel_Sizes, so the non-frac
        // (XMB/DSi/Minima) path is byte-unchanged.
        if (useFrac) FT_Set_Char_Size(face, 0, (FT_F26Dot6)lroundf(fracEm * 64.0f), 0, 0);
        else         FT_Set_Pixel_Sizes(face, 0, px);
    }

    FT_Int32 loadFlags = FT_LOAD_RENDER;
    // Outlines only for a text face: a built-in black-and-white bitmap has 8 pixels to a byte, and the
    // copy below reads one byte a pixel.
    loadFlags |= isColorFace ? FT_LOAD_COLOR : FT_LOAD_NO_BITMAP;
    // Light hinting snaps only vertically (baseline, x-height), so small text stays sharp without
    // full hinting's stair-stepped horizontal edges; advances stay whole pixels either way.
    if (!isColorFace && !dsvecFace) loadFlags |= FT_LOAD_TARGET_LIGHT;
    if (FT_Load_Glyph(face, gi, loadFlags) != 0) {
        if (inSet >= 0 && mFonts->wait(inSet, key, cp, (int64_t)uptimeMillis())) return awaited(true);
        // Cache a blank so an unloadable glyph is not re-attempted (and re-read
        // off EROFS) every frame.
        GlyphInfo blank = {};
        blank.scaleW = 1.0f;
        blank.scaleH = 1.0f;
        auto r = mGlyphCache.emplace(key, blank);
        return &r.first->second;
    }

    if (inSet >= 0) mFonts->drawn(key);

    FT_Bitmap* bmp = &face->glyph->bitmap;
    int bw = (int)bmp->width;
    int bh = (int)bmp->rows;
    bool isColor = (bmp->pixel_mode == FT_PIXEL_MODE_BGRA);

    // Pack into atlas (row-based, simple packer)
    nanoglyph::Slot slot;
    if (bw > 0 && bh > 0) {
        // Each glyph owns a block: its bitmap plus a ring of transparent texels (nanoglyph::pack).
        // GL_LINEAR reads one texel past the bitmap whenever a quad is not on whole pixels
        // (magnified text, a shadow copy at a fractional offset); the ring makes that texel
        // transparent whatever the atlas held before (a neighbour, or a glyph from before a recycle).
        slot = nanoglyph::pack(mAtlasCurX, mAtlasCurY, mAtlasRowH, bw, bh, mAtlasW, mAtlasH);
        if (!slot.fits && growGlyphAtlas()) return ensureGlyph(cp, rasterPx, preferFace, fracEm, measuring);
        if (!slot.fits) {
            // Atlas full. Returning nullptr without caching would make the next
            // frame re-run FT_Load_Glyph for this glyph again (an on-demand read
            // of the lz4-compressed font off EROFS), and so on every frame for
            // every glyph that no longer fits: a sustained decompress storm that
            // pins memory until the kernel OOM-kills. Instead recycle the atlas
            // once per frame and retry into the freshly-rewound space.
            if (!mGlyphAtlasReset) {
                mGlyphAtlasReset = true;
                resetGlyphAtlas();
                return ensureGlyph(cp, rasterPx, preferFace, fracEm, measuring);
            }
            // Already recycled this frame. Two ways here: a single frame whose
            // visible glyphs exceed the whole atlas (pathological, never happens
            // for the menu/keyboard), or the boot prewarm warming more of the
            // DATA tree than fits. Return nullptr WITHOUT caching: a real render
            // frame fits comfortably after one recycle so this is unreachable
            // there, and the prewarm tail simply rasterizes lazily on first draw
            // (a one-off hitch, not a permanent blank, not a per-frame storm).
            ALOGW("NanoMenu: glyph atlas full at cp=%u px=%d after recycle", cp, px);
            return nullptr;
        }

        // Convert to RGBA into the whole block. The ring is white with alpha 0 (the atlas's clear
        // colour: RGB stays 255 so only coverage falls off at an edge, no dark fringe).
        const int blockW = slot.blockW;
        std::vector<uint8_t> rgba((size_t)blockW * slot.blockH * 4, 255);
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 0;
        for (int y = 0; y < bh; y++) {
            for (int x = 0; x < bw; x++) {
                int di = ((y + nanoglyph::kRing) * blockW + (x + nanoglyph::kRing)) * 4;
                if (isColor) {
                    int si = y * bmp->pitch + x * 4;
                    rgba[di + 0] = bmp->buffer[si + 2]; // B->R
                    rgba[di + 1] = bmp->buffer[si + 1]; // G->G
                    rgba[di + 2] = bmp->buffer[si + 0]; // R->B
                    rgba[di + 3] = bmp->buffer[si + 3]; // A
                } else {
                    uint8_t a = bmp->buffer[y * bmp->pitch + x];
                    rgba[di + 0] = 255;
                    rgba[di + 1] = 255;
                    rgba[di + 2] = 255;
                    rgba[di + 3] = a;
                }
            }
        }
        glBindTexture(GL_TEXTURE_2D, mGlyphAtlasTex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, slot.blockX, slot.blockY,
                        slot.blockW, slot.blockH, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        // No mip regen: per-size glyphs are sampled 1:1 with GL_LINEAR (mipmaps
        // unused now), so rebuilding the chain per glyph pack would be wasted work.
    }

    GlyphInfo info = {};
    if (bw > 0 && bh > 0) {
        const nanoglyph::Uv rect = nanoglyph::uv(slot, bw, bh, mAtlasW, mAtlasH);   // the bitmap, not the ring
        info.u0 = rect.u0;
        info.v0 = rect.v0;
        info.u1 = rect.u1;
        info.v1 = rect.v1;
    }
    info.bmpW = bw;
    info.bmpH = bh;
    info.bearingX = face->glyph->bitmap_left;
    info.bearingY = face->glyph->bitmap_top;
    info.advance = (int)(face->glyph->advance.x >> 6);
    info.color = isColor;

    // For emoji, compute scale factor to normalize to mFontSize
    if (isColor && bh > 0) {
        float s = (float)mFontSize / (float)bh;
        info.scaleW = s;
        info.scaleH = s;
        info.advance = mFontSize; // square emoji advance
    } else {
        info.scaleW = 1.0f;
        info.scaleH = 1.0f;
    }

    auto res = mGlyphCache.emplace(key, info);
    GlyphInfo* stored = &res.first->second;

    if (bw > 0 && bh > 0) {
        mAtlasCurX = slot.nextX;
        mAtlasCurY = slot.nextY;
        mAtlasRowH = slot.rowH;
    }
    return stored;
}

// For a text that is being drawn and has a letter without a picture. Here: the letter has come, so the text is
// laid out again. LeaveOut: it is being read, and the text keeps its space empty until all of it is here (3 s at
// most). Gap: the text is drawn with a space for it; it comes in once it is read after all. `gi` is not to be used
// afterwards.
NanoMenu::Awaited NanoMenu::awaitedGlyph(const GlyphInfo& gi, uint32_t cp, int rasterPx, int preferFace, float fracEm) {
    const uint64_t key = gi.awaited;
    if (!gi.asked) {
        const bool guessed = gi.guessed;
        const float width = gi.advance * gi.scaleW;
        mGlyphCache.erase(key);
        const GlyphInfo* now = ensureGlyph(cp, rasterPx, preferFace, fracEm);
        if (!now) return Awaited::Gap;   // no room in the atlas
        if (now->awaited == 0) {
            if (guessed || now->advance * now->scaleW != width) {   // laid out with another width: measured again
                mTextWidthCache.clear();
                requestFrame();
            }
            return Awaited::Here;
        }
    }
    return mFonts->held(key, (int64_t)uptimeMillis()) ? Awaited::LeaveOut : Awaited::Gap;
}

// ---------------------------------------------------------------------------
// Text measurement and rendering
// ---------------------------------------------------------------------------

// Logical->visual bidi/shaping hook in front of the glyph pipeline. Lead
// bytes below 0xD6 can only start codepoints under U+0580 (ASCII, Latin-1/
// Extended, Greek, Cyrillic), which never need shaping, reordering, or
// zero-width stripping, so the common case returns str untouched without a
// single allocation. Anything else resolves through mBidiCache: the transform
// (nanoBidiVisual in NanoBidi.cpp) runs once per distinct string, not per
// frame. Returned pointers stay valid across rehash (values are node-stable);
// the wholesale clear() only runs between lookups, never while a caller still
// holds the pointer within one draw call. A text can read differently in an Arabic or Hebrew Nano,
// so these languages have a cache of their own (the language picker switches between the two).
const char* NanoMenu::textForDisplay(const char* str) {
    const unsigned char* p = (const unsigned char*)str;
    while (*p && *p < 0xD6) p++;
    if (!*p) return str;
    auto& cache = mBidiCache[nanoLanguageIsRtl() ? 1 : 0];
    auto it = cache.find(str);
    if (it == cache.end()) {
        if (cache.size() > 4096) cache.clear();   // OSK user text backstop
        it = cache.emplace(str, nanoBidiVisual(str)).first;
    }
    return it->second.c_str();
}

float NanoMenu::measureText(const char* str, float scale, int preferFace) {
    if (!str || !*str) return 0.0f;
    const overlayraise::Rehearsal::Share share(mRehearsal);
    if (preferFace < 0 || preferFace >= mFtNumFaces) preferFace = -1;
    str = textForDisplay(str);   // Arabic shaping / bidi (width = visual form's width)
    scale *= ps3::gFontScale;   // user Font Size (kept in lockstep with drawText so widths track)
    // Match drawText's per-size layout: glyphs are rasterized at the integer
    // display pixel size and (for regular glyphs up to kMonoRasterMax) drawn 1:1, so the summed
    // advances are already the device-px width. The residuals cover the upscaled case: regular glyphs
    // beyond kMonoRasterMax, colour glyphs beyond the master strike size.
    float displayEm = (float)FONT_CHAR_H * scale;
    // Raster size and magnification share one rule (nanoglyph, host-tested): regular text is drawn 1:1
    // up to kMonoRasterMax, so it sits on whole pixels instead of being magnified from a 64 px strike.
    const int rasterPx = nanoglyph::rasterPx(displayEm, nanoglyph::kMonoRasterMax);
    const float monoRes = nanoglyph::monoResidual(displayEm, nanoglyph::kMonoRasterMax);
    const float colorRes = nanoglyph::colorMeasureResidual(displayEm, mFontSize);
    // Width cache keyed by raster size + string (advances now differ per size).
    // drawList measures every visible label AND value every frame, so this keeps
    // the UTF-8 decode + per-glyph walk off the steady-state path.
    // Composed into a reusable buffer instead of a fresh std::string: labels are
    // usually past the SSO limit, so building the key cost a malloc+free on EVERY
    // call - including the cache hits this cache exists to make cheap. assign()
    // reuses the capacity, so a hit now allocates nothing. Render-thread only,
    // like mTextWidthCache itself.
    static std::string key;
    key.assign(1, (char)rasterPx);
    // DSVec advances differ, and ES-DE's are measured at the fractional size: separate slots.
    key += (char)((mNdsFontPref ? 1 : 0) | (mEsdeTheme ? 2 : 0));
    key += (char)(preferFace + 1);         // ES-DE theme font advances differ; separate slot per face
    key += str;
    auto cached = mTextWidthCache.find(key);
    if (cached != mTextWidthCache.end()) return cached->second.first * monoRes + cached->second.second * colorRes;
    if (!share) return 0.5f * displayEm * (float)strlen(str);   // a rehearsal's next part measures it: about right, and not kept
    float unit = 0.0f, colorUnit = 0.0f;
    bool missing = false;
    for (const char* p = str; *p; ) {
        uint32_t cp;
        uint8_t b0 = (uint8_t)*p;
        if (b0 < 0x80) { cp = b0; p++; }
        else if (!p[1] || (b0 >= 0xE0 && !p[2]) || (b0 >= 0xF0 && !p[3])) break;   // cut mid-character
        else if ((b0 & 0xE0) == 0xC0) { cp = ((b0 & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
        else if ((b0 & 0xF0) == 0xE0) { cp = ((b0 & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
        else if ((b0 & 0xF8) == 0xF0) { cp = ((b0 & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
        else { p++; continue; }
        const GlyphInfo* gi = ensureGlyph(cp, rasterPx, preferFace, mEsdeTheme ? displayEm : 0.0f, /*measuring=*/true);
        if (gi) { if (gi->color) colorUnit += gi->advance * gi->scaleW; else unit += gi->advance * gi->scaleW; }
        if (!gi || gi->guessed) missing = true;
    }
    // A glyph the full atlas had no room for, or one whose font is not known yet: measured again later.
    if (missing) return unit * monoRes + colorUnit * colorRes;
    // Copy, not move: moving out of the reusable buffer would surrender the
    // capacity this reuse exists to keep. The map owns a string either way, so
    // this is the same allocation the old std::move paid - it has simply moved
    // off the hit path onto the miss path, which is where a cache should pay it.
    mTextWidthCache.emplace(key, std::make_pair(unit, colorUnit));
    return unit * monoRes + colorUnit * colorRes;
}

// 5x capacity: 4 shadow passes + 1 main pass batched into one draw
static const int TEXT_MAX_CHARS = 256;
static const int TEXT_BUF_QUADS = TEXT_MAX_CHARS * 5;
static GLfloat sTextVerts[TEXT_BUF_QUADS * 6 * 2];
static GLfloat sTextUVs[TEXT_BUF_QUADS * 6 * 2];
static GLfloat sTextColors[TEXT_BUF_QUADS * 6 * 4];

// Helper: emit one glyph quad into the batch buffers at position n.
static inline void emitGlyph(int n, float x0, float y0, float x1, float y1,
                              float u0, float v0, float u1, float v1,
                              float cr, float cg, float cb, float ca) {
    int vi = n * 12;
    sTextVerts[vi]= x0; sTextVerts[vi+1]= y0;
    sTextVerts[vi+2]= x1; sTextVerts[vi+3]= y0;
    sTextVerts[vi+4]= x1; sTextVerts[vi+5]= y1;
    sTextVerts[vi+6]= x1; sTextVerts[vi+7]= y1;
    sTextVerts[vi+8]= x0; sTextVerts[vi+9]= y1;
    sTextVerts[vi+10]= x0; sTextVerts[vi+11]= y0;
    int ui = n * 12;
    sTextUVs[ui]= u0; sTextUVs[ui+1]= v1;
    sTextUVs[ui+2]= u1; sTextUVs[ui+3]= v1;
    sTextUVs[ui+4]= u1; sTextUVs[ui+5]= v0;
    sTextUVs[ui+6]= u1; sTextUVs[ui+7]= v0;
    sTextUVs[ui+8]= u0; sTextUVs[ui+9]= v0;
    sTextUVs[ui+10]= u0; sTextUVs[ui+11]= v1;
    int ci = n * 24;
    for (int v = 0; v < 6; v++) {
        sTextColors[ci + v*4] = cr;
        sTextColors[ci + v*4 + 1] = cg;
        sTextColors[ci + v*4 + 2] = cb;
        sTextColors[ci + v*4 + 3] = ca;
    }
}

// Dual screen: text on the panel draws with the UI's blending whatever ran before it, and logs the
// state it found there every 10 s (the panel's game list showed its glyphs as blocks).
void NanoMenu::panelTextBlend() {
    if (!mDualPanel || mRenderingPanel == 0) return;
    static int64_t sLogMs = 0;
    const int64_t now = (int64_t)uptimeMillis();
    if (now - sLogMs >= 10000) {
        sLogMs = now;
        GLint src = 0, dst = 0, srcA = 0, eq = 0, tex = 0;
        glGetIntegerv(GL_BLEND_SRC_RGB, &src);
        glGetIntegerv(GL_BLEND_DST_RGB, &dst);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcA);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        EGLint surfCfg = 0, ctxCfg = 0;
        eglQuerySurface(mDisplay, eglGetCurrentSurface(EGL_DRAW), EGL_CONFIG_ID, &surfCfg);
        eglQueryContext(mDisplay, mContext, EGL_CONFIG_ID, &ctxCfg);
        ALOGI("NanoMenu: panel text: blend %d src 0x%x dst 0x%x srcA 0x%x eq 0x%x tex %d atlas %u "
              "config surface %d context %d gl error 0x%x",
              (int)glIsEnabled(GL_BLEND), src, dst, srcA, eq, tex, mGlyphAtlasTex, surfCfg, ctxCfg,
              glGetError());
    }
    setUiBlend();
}

void NanoMenu::drawText(const char* str, float px, float py, float scale,
                        float r, float g, float b, float a, int preferFace) {
    if (!str || !*str || mFtNumFaces == 0) return;
    const overlayraise::Rehearsal::Share share(mRehearsal);   // drawn unseen, in parts (overlayRehearse)
    if (!share) return;
    str = textForDisplay(str);   // Arabic shaping / bidi reordering
    scale *= ps3::gFontScale;   // user Font Size (matches measureText so layout widths track)
    flushSolidBatch();   // submit any pending batched solids first so this glyph pass keeps painter order
    // Per-size: rasterize glyphs at the integer display pixel size and blit them
    // 1:1 (for mono text at/below the master) so strokes are crisp and evenly
    // scaled instead of a fractional downscale of the 64px master atlas.
    float displayEm = (float)FONT_CHAR_H * scale;   // device-px em height
    // Raster size and magnification share one rule (nanoglyph, host-tested): regular text is drawn 1:1
    // up to kMonoRasterMax, so it sits on whole pixels instead of being magnified from a 64 px strike.
    const int rasterPx = nanoglyph::rasterPx(displayEm, nanoglyph::kMonoRasterMax);
    float invW = 2.0f / mWidth, invH = 2.0f / mHeight;
    float baseline = py + displayEm * 0.8f;
    // Whole pixels, so every shadow/outline copy lands on the same texel grid as the main glyph (a copy
    // at a fractional offset is sampled between texels: a soft shadow that reads past the bitmap edge).
    float off = nanoglyph::wholeOffset(fmaxf(1.0f, scale * 0.4f) * mTextOutlineWidthMul);
    // Pixel offset in NDC
    float offX = off * invW;
    float offY = off * invH;

    // First pass: parse glyphs and compute base positions
    struct GlyphPos { float x0, y0, x1, y1, u0, v0, u1, v1; bool color; };
    GlyphPos glyphs[TEXT_MAX_CHARS];
    int nGlyphs = 0;
    float curX = px;
    // A glyph atlas recycle part way through the string moves the glyphs laid out before it: lay the
    // string out again in the fresh atlas (one recycle per frame, so at most once); and so does a letter that
    // was only measured before and is drawn now.
    bool leaveOut = false;
    for (int pass = 0; pass < 3; pass++) {
        const uint32_t atlasGen = mGlyphAtlasGen;
        bool came = false;
        leaveOut = false;
        nGlyphs = 0;
        curX = px;
        nanothai::Marks thai;
        for (const char* p = str; *p && nGlyphs < TEXT_MAX_CHARS; ) {
            uint32_t cp;
            uint8_t b0 = (uint8_t)*p;
            if (b0 < 0x80) { cp = b0; p++; }
            else if (!p[1] || (b0 >= 0xE0 && !p[2]) || (b0 >= 0xF0 && !p[3])) break;   // cut mid-character
            else if ((b0 & 0xE0) == 0xC0) { cp = ((b0 & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
            else if ((b0 & 0xF0) == 0xE0) { cp = ((b0 & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
            else if ((b0 & 0xF8) == 0xF0) { cp = ((b0 & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
            else { p++; continue; }

            const GlyphInfo* git = ensureGlyph(cp, rasterPx, preferFace, mEsdeTheme ? displayEm : 0.0f);
            if (!git) continue;
            const GlyphInfo& gi = *git;
            // residual = 1.0 for crisp 1:1 mono at its rasterized size; > 1 only when
            // the text is bigger than the master (upscaled) or a color emoji strike.
            float residual = gi.color ? nanoglyph::colorResidual(displayEm, mFontSize)
                                      : nanoglyph::monoResidual(displayEm, nanoglyph::kMonoRasterMax);
            const nanothai::Move move =
                thai.next(cp, {gi.bearingX, gi.bearingY, gi.bmpW, gi.bmpH, gi.advance}, rasterPx);
            if (thai.before() > 0 && nGlyphs > 0) {   // the tone mark before sara am, over its ring
                glyphs[nGlyphs - 1].y0 += thai.before() * residual * invH;
                glyphs[nGlyphs - 1].y1 += thai.before() * residual * invH;
            }
            if (gi.bmpW == 0 || gi.bmpH == 0) {
                curX += gi.advance * gi.scaleW * residual;
                if (gi.awaited != 0) {
                    const Awaited a = awaitedGlyph(gi, cp, rasterPx, preferFace, mEsdeTheme ? displayEm : 0.0f);
                    came = came || a == Awaited::Here;
                    leaveOut = leaveOut || a == Awaited::LeaveOut;
                }
                continue;
            }

            float gw = gi.bmpW * gi.scaleW * residual;
            float gh = gi.bmpH * gi.scaleH * residual;
            float gx = curX + gi.bearingX * gi.scaleW * residual;
            float gy = baseline - gi.bearingY * gi.scaleH * residual;
            // Snap crisp 1:1 glyphs to the device pixel grid so the rasterized-at-size
            // bitmap maps pixel-for-pixel (no sub-pixel blur). The pen advance stays
            // fractional (even spacing); only the blit origin snaps. Upscaled/color
            // glyphs keep sub-pixel positions (smooth).
            if (residual == 1.0f) { gx = nanoglyph::snapPx(gx); gy = nanoglyph::snapPx(gy); }
            gx += move.dx * residual;
            gy -= move.up * residual;

            GlyphPos& gp = glyphs[nGlyphs];
            gp.x0 = gx * invW - 1.0f;
            gp.y0 = 1.0f - (gy + gh) * invH;
            gp.x1 = (gx + gw) * invW - 1.0f;
            gp.y1 = 1.0f - gy * invH;
            gp.u0 = gi.u0; gp.v0 = gi.v0;
            gp.u1 = gi.u1; gp.v1 = gi.v1;
            gp.color = gi.color;
            curX += gi.advance * gi.scaleW * residual;
            nGlyphs++;
        }
        if (mGlyphAtlasGen == atlasGen && !came) break;
    }
    if (nGlyphs == 0 || leaveOut) return;   // whole, once all its letters are here (awaitedGlyph)

    // Shadow pass selection:
    // - XMB mode uses a single drop shadow (+1,+1). The XMB ribbon background
    //   is dark and moving, so one offset is enough for readability and it
    //   cuts text geometry by 60% (2 passes vs 5). This is a hot path on
    //   Mali-G52: every visible game item emits one drawText call per frame,
    //   and the footer string alone is 76 glyphs.
    // - Normal menu mode keeps the 4-offset outline shadow since the flat
    //   menu background benefits from an omnidirectional outline for
    //   legibility against the blue selection bar.
    // Outline / shadow pass. mTextOutlineMode (see NanoMenu.h): 0 = default
    // (single down-right drop in XMB mode, else 4-offset outline) at 0.8*alpha;
    // 1 = even 4-offset outline at mTextOutlineRatio*alpha (PS3 XMB - symmetric on
    // all four sides, subtle, brightness-scaled, all in this one draw call);
    // 2 = none (glow/halo white copies). The whole pass is one batched glDrawArrays
    // with the main glyphs, so the even outline costs no extra draw calls.
    int n = 0;
    if (mTextOutlineMode != 2) {
        const float ratio = (mTextOutlineMode == 1) ? mTextOutlineRatio : 0.8f;
        const float shadowA = a * ratio;
        const bool single = mXmbMode && (mTextOutlineMode == 0);
        if (single) {
            // Single drop shadow (down-right) — emits nGlyphs quads.
            const float sdx = offX;
            const float sdy = offY;
            for (int i = 0; i < nGlyphs && n < TEXT_BUF_QUADS; i++, n++) {
                const GlyphPos& gp = glyphs[i];
                emitGlyph(n, gp.x0 + sdx, gp.y0 + sdy, gp.x1 + sdx, gp.y1 + sdy,
                          gp.u0, gp.v0, gp.u1, gp.v1,
                          0.0f, 0.0f, 0.0f, shadowA);
            }
        } else {
            // Even 4-offset outline (left/right/up/down).
            static const float dirs[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
            for (int d = 0; d < 4; d++) {
                float dx = dirs[d][0] * offX;
                float dy = dirs[d][1] * offY;
                for (int i = 0; i < nGlyphs && n < TEXT_BUF_QUADS; i++, n++) {
                    const GlyphPos& gp = glyphs[i];
                    emitGlyph(n, gp.x0 + dx, gp.y0 + dy, gp.x1 + dx, gp.y1 + dy,
                              gp.u0, gp.v0, gp.u1, gp.v1,
                              0.0f, 0.0f, 0.0f, shadowA);
                }
            }
        }
    }
    // Main pass (on top)
    for (int i = 0; i < nGlyphs && n < TEXT_BUF_QUADS; i++, n++) {
        const GlyphPos& gp = glyphs[i];
        float cr = gp.color ? 1.0f : r;
        float cg = gp.color ? 1.0f : g;
        float cb = gp.color ? 1.0f : b;
        emitGlyph(n, gp.x0, gp.y0, gp.x1, gp.y1,
                  gp.u0, gp.v0, gp.u1, gp.v1, cr, cg, cb, a);
    }

    panelTextBlend();
    glUseProgram(mTextProgram);
    if (mTextLocSharp >= 0) glUniform1f(mTextLocSharp, mTextSharp);
    // uSharpUp is shared with drawIconTex, which sets it per icon (sharp-bilinear upscale of
    // nearest-filtered ES-DE art). Glyphs are sampled plain: left set, the text after such an
    // image drew every glyph as a solid block (the ES-DE search keyboard's labels).
    if (mTextLocSharpUp >= 0) glUniform2f(mTextLocSharpUp, 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mGlyphAtlasTex);
    glUniform1i(mTextLocTexture, 0);
    // Unbind any VBO so the glVertexAttribPointer calls below use the
    // client memory pointers (sTextVerts/UVs/Colors); without this unbind
    // the driver treats our pointers as byte offsets into a bound VBO and
    // the glyph verts come out of garbage.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(mTextLocPosition, 2, GL_FLOAT, GL_FALSE, 0, sTextVerts);
    glEnableVertexAttribArray(mTextLocPosition);
    glVertexAttribPointer(mTextLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, sTextUVs);
    glEnableVertexAttribArray(mTextLocTexCoord);
    glVertexAttribPointer(mTextLocColor, 4, GL_FLOAT, GL_FALSE, 0, sTextColors);
    glEnableVertexAttribArray(mTextLocColor);
    glDrawArrays(GL_TRIANGLES, 0, n * 6);
    glDisableVertexAttribArray(mTextLocPosition);
    glDisableVertexAttribArray(mTextLocTexCoord);
    glDisableVertexAttribArray(mTextLocColor);
}

// Selected-label glow. The pulsing halo behind the active item/category label was
// 15 separate drawText calls (8 outer ring + 6 inner ring + 1 centre), each of
// which re-decoded the UTF-8 string and re-looked-up every glyph in the cache
// before laying it out. Here the glyph cache lookups happen ONCE; each of the 15
// copies then re-runs drawText's exact advance accumulation from its own offset
// origin (px+dx, py+dy) and emits into the shared batch, flushed in as few draws
// as the buffer allows (one draw for any normal-length label). Bit-identical to
// the original loop: the per-copy arithmetic (curX accumulation, baseline, the
// gx/gy/gw/gh and NDC formulas) is byte-for-byte what drawText does, and the copies
// are emitted in the same order so the additive translucent blend is unchanged.
// All copies are white with mTextOutlineMode == 2 (no outline), matching the loop.
void NanoMenu::drawTextGlow(const char* str, float px, float py, float scale,
                            float oR, float iR, float outerA, float innerA, float mainA) {
    if (!str || !*str || mFtNumFaces == 0) return;
    const overlayraise::Rehearsal::Share share(mRehearsal);   // drawn unseen, in parts (overlayRehearse)
    if (!share) return;
    str = textForDisplay(str);   // Arabic shaping / bidi reordering
    scale *= ps3::gFontScale;   // user Font Size (keep the glowing active label in step with inactive ones)
    float displayEm = (float)FONT_CHAR_H * scale;
    // Raster size and magnification share one rule (nanoglyph, host-tested): regular text is drawn 1:1
    // up to kMonoRasterMax, so it sits on whole pixels instead of being magnified from a 64 px strike.
    const int rasterPx = nanoglyph::rasterPx(displayEm, nanoglyph::kMonoRasterMax);
    float invW = 2.0f / mWidth, invH = 2.0f / mHeight;
    // Pass 1: resolve glyphs ONCE (the expensive UTF-8 decode + cache lookup).
    const GlyphInfo* gl[TEXT_MAX_CHARS];
    int markDx[TEXT_MAX_CHARS], markUp[TEXT_MAX_CHARS];   // Thai marks, as drawText moves them
    int nG = 0;
    bool leaveOut = false;
    for (int pass = 0; pass < 3; pass++) {   // again after an atlas recycle (it drops the cached glyphs), as drawText
        const uint32_t atlasGen = mGlyphAtlasGen;
        bool came = false;
        leaveOut = false;
        nG = 0;
        nanothai::Marks thai;
        for (const char* p = str; *p && nG < TEXT_MAX_CHARS; ) {
            uint32_t cp;
            uint8_t b0 = (uint8_t)*p;
            if (b0 < 0x80) { cp = b0; p++; }
            else if (!p[1] || (b0 >= 0xE0 && !p[2]) || (b0 >= 0xF0 && !p[3])) break;   // cut mid-character
            else if ((b0 & 0xE0) == 0xC0) { cp = ((b0 & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
            else if ((b0 & 0xF0) == 0xE0) { cp = ((b0 & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
            else if ((b0 & 0xF8) == 0xF0) { cp = ((b0 & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
            else { p++; continue; }
            const GlyphInfo* gptr = ensureGlyph(cp, rasterPx);
            if (!gptr) continue;
            if (gptr->bmpW == 0 && gptr->awaited != 0) {
                const Awaited a = awaitedGlyph(*gptr, cp, rasterPx, -1, 0.0f);
                came = came || a == Awaited::Here;
                leaveOut = leaveOut || a == Awaited::LeaveOut;
                gptr = ensureGlyph(cp, rasterPx);   // it may be another one now
                if (!gptr) continue;
            }
            const nanothai::Move move =
                thai.next(cp, {gptr->bearingX, gptr->bearingY, gptr->bmpW, gptr->bmpH, gptr->advance}, rasterPx);
            if (nG > 0) markUp[nG - 1] += thai.before();
            markDx[nG] = move.dx;
            markUp[nG] = move.up;
            gl[nG++] = gptr;
        }
        if (mGlyphAtlasGen == atlasGen && !came) break;
    }
    if (nG == 0 || leaveOut) return;
    // The 15 copies, in submission order (8 outer ring, 6 inner ring, centre).
    struct Tap { float dx, dy, a; };
    Tap taps[15];
    int nT = 0;
    for (int k = 0; k < 8; k++) { float a = (float)k / 8.0f * 2.0f * (float)M_PI;
        taps[nT].dx = cosf(a) * oR; taps[nT].dy = sinf(a) * oR; taps[nT].a = outerA; nT++; }
    for (int k = 0; k < 6; k++) { float a = ((float)k + 0.5f) / 6.0f * 2.0f * (float)M_PI;
        taps[nT].dx = cosf(a) * iR; taps[nT].dy = sinf(a) * iR; taps[nT].a = innerA; nT++; }
    taps[nT].dx = 0.0f; taps[nT].dy = 0.0f; taps[nT].a = mainA; nT++;

    panelTextBlend();
    glUseProgram(mTextProgram);
    if (mTextLocSharp >= 0) glUniform1f(mTextLocSharp, mTextSharp);
    // uSharpUp is shared with drawIconTex, which sets it per icon (sharp-bilinear upscale of
    // nearest-filtered ES-DE art). Glyphs are sampled plain: left set, the text after such an
    // image drew every glyph as a solid block (the ES-DE search keyboard's labels).
    if (mTextLocSharpUp >= 0) glUniform2f(mTextLocSharpUp, 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mGlyphAtlasTex);
    glUniform1i(mTextLocTexture, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    int n = 0;
    auto flush = [&]() {
        if (n == 0) return;
        glVertexAttribPointer(mTextLocPosition, 2, GL_FLOAT, GL_FALSE, 0, sTextVerts);
        glEnableVertexAttribArray(mTextLocPosition);
        glVertexAttribPointer(mTextLocTexCoord, 2, GL_FLOAT, GL_FALSE, 0, sTextUVs);
        glEnableVertexAttribArray(mTextLocTexCoord);
        glVertexAttribPointer(mTextLocColor, 4, GL_FLOAT, GL_FALSE, 0, sTextColors);
        glEnableVertexAttribArray(mTextLocColor);
        glDrawArrays(GL_TRIANGLES, 0, n * 6);
        n = 0;
    };
    for (int t = 0; t < nT; t++) {
        float curX = px + taps[t].dx;
        float baseline = (py + taps[t].dy) + displayEm * 0.8f;
        float a = taps[t].a;
        bool isCenter = (taps[t].dx == 0.0f && taps[t].dy == 0.0f);
        for (int i = 0; i < nG; i++) {
            const GlyphInfo& gi = *gl[i];
            float residual = gi.color ? nanoglyph::colorResidual(displayEm, mFontSize)
                                      : nanoglyph::monoResidual(displayEm, nanoglyph::kMonoRasterMax);
            if (gi.bmpW == 0 || gi.bmpH == 0) { curX += gi.advance * gi.scaleW * residual; continue; }
            float gw = gi.bmpW * gi.scaleW * residual;
            float gh = gi.bmpH * gi.scaleH * residual;
            float gx = curX + gi.bearingX * gi.scaleW * residual;
            float gy = baseline - gi.bearingY * gi.scaleH * residual;
            // Snap the crisp centre copy (the actual active label) to the grid;
            // halo copies stay sub-pixel so the glow stays smooth.
            if (isCenter && residual == 1.0f) { gx = nanoglyph::snapPx(gx); gy = nanoglyph::snapPx(gy); }
            gx += markDx[i] * residual;
            gy -= markUp[i] * residual;
            if (n >= TEXT_BUF_QUADS) flush();
            float qx0 = gx * invW - 1.0f;
            float qy0 = 1.0f - (gy + gh) * invH;
            float qx1 = (gx + gw) * invW - 1.0f;
            float qy1 = 1.0f - gy * invH;
            // Glow copies are white (the original passed r=g=b=1); colour glyphs
            // still render their own atlas colour, matching drawText's main pass.
            emitGlyph(n++, qx0, qy0, qx1, qy1, gi.u0, gi.v0, gi.u1, gi.v1, 1.0f, 1.0f, 1.0f, a);
            curX += gi.advance * gi.scaleW * residual;
        }
    }
    flush();
    glDisableVertexAttribArray(mTextLocPosition);
    glDisableVertexAttribArray(mTextLocTexCoord);
    glDisableVertexAttribArray(mTextLocColor);
}

// ---------------------------------------------------------------------------
// Secondary display setup (post-boot)
// ---------------------------------------------------------------------------

// True when this is a physical dual-screen device (e.g. the RG DS: dual DSI). Used to gate
// dual-screen-only UI such as the per-app Dual-Stack allowlist toggle in the XMB option menu.
// The physical display set does not change at runtime here, so cache the first query (a binder
// call to SurfaceFlinger) and reuse it.
// An external monitor is not a second panel (nanodisplay::isMonitor, as system_server decides it).
static bool nanoInternalDisplay(const PhysicalDisplayId& id) {
    ui::StaticDisplayInfo info;
    if (SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) != NO_ERROR) return true;
    const bool external = info.connectionType != ui::DisplayConnectionType::Internal;
    const bool connected = nanodisplay::monitorConnected();
    const bool hasInfo = info.deviceProductInfo.has_value();
    const bool two = nanodisplay::twoPanels();
    // A monitor unplugged and still listed is no panel either (isGhostMonitor).
    return !nanodisplay::isMonitor(external, connected, hasInfo, two) &&
           !nanodisplay::isGhostMonitor(external, connected, hasInfo, two);
}

bool NanoMenu::hasSecondaryDisplay() const {
    // A platform that knows its built-in panels says so (Linux: device.json's panels.count, whose
    // compositor stubs list no displays); the firmware answers -1 and SurfaceFlinger decides as before
    // (DUAL-PANEL, CU-DUAL-PANEL-2).
    const int panels = nanoseam::panels::builtIn();
    if (panels >= 0) return panels > 1;
    if (mDualScreenCache < 0) {
        const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
        const int dual = std::count_if(ids.begin(), ids.end(), nanoInternalDisplay) > 1 ? 1 : 0;
        // Asked again while a monitor is in, or on its way out (its connector already reads
        // disconnected while SurfaceFlinger still lists it): a display the composer calls external on a
        // one-panel device.
        bool settled = !nanodisplay::monitorConnected();
        for (const PhysicalDisplayId& id : ids) {
            ui::StaticDisplayInfo info;
            if (!nanodisplay::twoPanels() && SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) == NO_ERROR
                && info.connectionType != ui::DisplayConnectionType::Internal)
                settled = false;
        }
        if (settled) mDualScreenCache = dual;
        return dual == 1;
    }
    return mDualScreenCache == 1;
}

// Create EGL window surfaces for every non-primary physical display so the
// existing post-HWC render loop can drive wallpaper rendering on those panels.
// Called once after drmStop() — before that point the DRM-direct path's
// secondary AHB is feeding those displays directly.
//
// Idempotent: returns immediately if surfaces are already set up.
//
// Concretely on the RG DS (RK3568, dual DSI 640x480):
//   - persist.gammaos.nano.primary_display=1 → port 1 holds the XMB.
//   - This function creates a wallpaper SurfaceControl on port 0's
//     layerStack and wraps it in an EGLSurface. The render loop renders
//     the wallpaper effect into it every frame.
//   - Bootanim is killed once the surface is up so it stops fighting for
//     the secondary display's layer stack.
// Dual screen, the XMB home: its background on the panel beside the monitor, the wallpaper or the
// wave, centred and cropped to the panel. ps3bg composites this frame's scene again without rebuilding
// it, at the same frame size.
void NanoMenu::renderPanelBackdrop() {
    if (!mLookWave && !ndsEffectActive()) {   // a look without the wave: its own background
        drawLookBackground(0);
        return;
    }
    if (wallpaperActive(0) && !mXmbWave) {
        drawWallpaperFill(0);
        return;
    }
    if (mCurrentEffect != 22) {   // another Background effect than the wave
        renderEffect();
        return;
    }
    const float fx = ps3::gFrameX, fy = ps3::gFrameY;
    ps3::gFrameX = ((float)mWidth - ps3::gFrameW) * 0.5f;
    ps3::gFrameY = ((float)mHeight - ps3::gFrameH) * 0.5f;
    ps3bg::render(mWidth, mHeight, mFrameDt, sDrmRotMat, false);
    ps3::gFrameX = fx;
    ps3::gFrameY = fy;
}

// The config mContext was created with.
static EGLConfig nanoContextConfig(EGLDisplay display, EGLContext context) {
    EGLint id = 0;
    if (!eglQueryContext(display, context, EGL_CONFIG_ID, &id)) return nullptr;
    const EGLint attribs[] = {EGL_CONFIG_ID, id, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = 0;
    return eglChooseConfig(display, attribs, &config, 1, &n) && n == 1 ? config : nullptr;
}

void NanoMenu::setupSecondaryEglSurfaces() {
    if (!mSecondaryEglSurfaces.empty()) return; // already set up
    if (panelsOff()) return;   // one screen at a time: the panels are off for the monitor
    if (mDisplay == EGL_NO_DISPLAY) return;
    // A platform that lights the second screen itself (the second screen seam; Linux, CU-DUAL-9): its
    // surface in place of SurfaceFlinger's layer, made only while Dual Screen is on (setDualPanel) or the
    // overlay holds a two-panel device's bottom panel (setBuiltInPanelSecond).
    if (nanoseam::secondscreen::available()) {
        nanoseam::secondscreen::Created made;
        if (!(mDualPanel || mBuiltInPanelSecond) ||   // or a two-panel device's bottom one (CU-DUAL-PANEL-7)
            !nanoseam::secondscreen::create(mDisplay, nanoContextConfig(mDisplay, mContext), mContext, &made))
            return;
        mSecondaryEglSurfaces.push_back((EGLSurface)made.eglSurface);
        mSecondaryCreatedSize.push_back({made.width, made.height});
        mSecondaryAppliedLssH.push_back(-1);
        ALOGI("NanoMenu: the second screen's surface is ready: %dx%d", made.width, made.height);
        return;
    }

    int64_t t0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;

    const std::vector<PhysicalDisplayId> ids =
            SurfaceComposerClient::getPhysicalDisplayIds();
    // Called every frame until set up: remember a display set with no second panel (one being an
    // external monitor) instead of querying each display again.
    static size_t sNoSecondPanelFor = 0;
    if (ids.size() <= 1 || (!mDualPanel && ids.size() == sNoSecondPanelFor)) {
        return;
    }
    if (!mDualPanel && std::count_if(ids.begin(), ids.end(), nanoInternalDisplay) <= 1) {
        sNoSecondPanelFor = ids.size();
        return;
    }

    // Match the same primary_display port the readyToRun() path used so we
    // skip exactly the display the XMB renders on.
    int primaryPort = 0;
    {
        char p[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.primary_display", p, "0");
        primaryPort = atoi(p);
    }

    // wantAlpha=true: the secondary layer is RGBA now (focus ring shows a bottom app through its
    // transparent centre, and the CC dashboard alpha-force needs a writable alpha plane). The dual
    // screen panel is drawn like the primary: the context's own config (an EGL surface must match
    // its context's), on an opaque layer.
    EGLConfig config = mDualPanel ? nanoContextConfig(mDisplay, mContext) : getEglConfig(mDisplay, true);
    if (mDualPanel) {
        EGLint ctxId = 0, alpha = -1;
        eglQueryContext(mDisplay, mContext, EGL_CONFIG_ID, &ctxId);
        if (config) eglGetConfigAttrib(mDisplay, config, EGL_ALPHA_SIZE, &alpha);
        ALOGI("NanoMenu: dual screen panel surface: context config %d (alpha %d)", ctxId, alpha);
    }
    if (config == nullptr) {
        ALOGW("NanoMenu: secondary setup failed — no EGL config");
        return;
    }

    for (const PhysicalDisplayId& pid : ids) {
        const int port = static_cast<int>(pid.getPort());
        // Dual screen: the panel beside the monitor, which WindowManager owns (no projection, and
        // DisplayManager powers it with the monitor).
        if (mDualPanel ? pid.value != mDualPanelId : (port == primaryPort || !nanoInternalDisplay(pid)))
            continue;

        sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(pid);
        if (token == nullptr) {
            ALOGW("NanoMenu: secondary port %d has no display token", port);
            continue;
        }

        // GammaOS: When nano restarts after exiting an SF/HWC-based app
        // (e.g. RetroArch), SurfaceFlinger may leave the secondary HWC
        // display in an inactive power state. dumpsys SurfaceFlinger shows
        // it as "Display 1 (inactive)" and the bottom screen stays blank
        // no matter what we render into it. Force the display ON here so
        // the HWC scans out our wallpaper surface. PowerMode::ON = 2 per
        // android.hardware.graphics.composer@2.1 IComposerClient.hal.
        if (!mDualPanel) SurfaceComposerClient::setDisplayPowerMode(token, 2);

        ui::DisplayState state;
        ui::LayerStack stack = ui::DEFAULT_LAYER_STACK;
        if (SurfaceComposerClient::getDisplayState(token, &state) == NO_ERROR) {
            stack = state.layerStack;
        } else {
            ALOGW("NanoMenu: secondary port %d getDisplayState failed", port);
            continue;
        }

        DisplayMode mode;
        if (SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
            ALOGW("NanoMenu: secondary port %d getActiveDisplayMode failed", port);
            continue;
        }

        ui::Size res = mode.resolution;
        if (mDualPanel && stack == ui::INVALID_LAYER_STACK) continue;   // not enabled yet: next frame
        if (mDualPanel && state.layerStackSpaceRect.getWidth() > 0 && state.layerStackSpaceRect.getHeight() > 0)
            res = ui::Size(state.layerStackSpaceRect.getWidth(), state.layerStackSpaceRect.getHeight());   // WindowManager's size
        // TRANSLUCENT (RGBA, no eOpaque), mirroring the top overlay layer (NanoMenu.cpp:1070): the CC
        // frames still fill the panel opaquely (they clear alpha=1 and force alpha=1 before the swap),
        // but this lets the focus-ring frame clear to alpha 0 so a bottom app shows through the ring's
        // transparent centre. With nothing behind the CC on this display, opaque vs translucent looks
        // identical for the dashboard.
        sp<SurfaceControl> sc = session()->createSurface(
                String8("GammaOSNanoWallpaper"),
                res.getWidth(), res.getHeight(),
                mDualPanel ? PIXEL_FORMAT_RGBX_8888 : PIXEL_FORMAT_RGBA_8888,
                mDualPanel ? ISurfaceComposerClient::eOpaque : 0u);
        if (sc == nullptr || !sc->isValid()) {
            ALOGW("NanoMenu: secondary port %d createSurface failed", port);
            continue;
        }

        // Route to the secondary display's layer stack at top z so it
        // overrides bootanim (which uses STRATUM_BOOT_PROGRESS layers).
        SurfaceComposerClient::Transaction t;
        Rect bounds(0, 0, res.width, res.height);
        // Do NOT reset this port's projection to the physical size while a Dual-Stack app has
        // forced it to a TALL logical canvas (640x960): that clobbers DualStackController's tall
        // projection (the documented WM/SF desync), which then flips layerStackSpaceRect back to
        // 640x480 and defeats the Dual-Stack coverage stretch below (carousel drops to half). Let
        // DualStack own the projection while it is active; the coverage stretch fills the canvas.
        if (!mDualPanel && !property_get_bool("sys.gammaos.dualstack.active", false)) {
            t.setDisplayProjection(token, ui::ROTATION_0, bounds, bounds);
        }
        // Dual screen, the overlay: the Quick Menu over a game draws here (uiOnPanel), at the overlay's
        // own Z, above anything else on the panel (only the CPU Quick Menu goes higher).
        t.setLayer(sc, (mDualPanel && mOverlayMode) ? 0x7FFFFFF0 : 0x40000001);
        t.setLayerStack(sc, stack);
        t.show(sc);
        t.apply();

        sp<Surface> s = sc->getSurface();
        EGLSurface eglSurf = eglCreateWindowSurface(mDisplay, config, s.get(), nullptr);
        if (eglSurf == EGL_NO_SURFACE) {
            ALOGW("NanoMenu: secondary port %d eglCreateWindowSurface failed: 0x%x",
                  port, eglGetError());
            continue;
        }

        // Set the secondary surface to swap interval 0 (no vsync wait) so its
        // swap doesn't block the primary 60fps loop. The wallpaper still
        // animates smoothly because the render loop runs every frame; we just
        // don't artificially serialize on the secondary's vsync.
        // eglSwapInterval applies to the surface that is currently bound, so
        // we need to make the secondary current temporarily.
        EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
        EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
        EGLContext prevCtx  = eglGetCurrentContext();
        if (eglMakeCurrent(mDisplay, eglSurf, eglSurf, mContext) == EGL_TRUE) {
            eglSwapInterval(mDisplay, 0);
            // Restore primary as current.
            eglMakeCurrent(mDisplay, prevDraw, prevRead, prevCtx);
        }

        mSecondaryDisplayTokens.push_back(token);
        mSecondaryWallpaperControls.push_back(sc);
        mSecondarySurfaces.push_back(s);
        mSecondaryEglSurfaces.push_back(eglSurf);
        mSecondaryAppliedLayerStacks.push_back(stack.id);
        mSecondaryCreatedSize.push_back({res.width, res.height});
        mSecondaryAppliedLssH.push_back(-1);   // stretch not yet applied (Dual-Stack coverage)

        int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
        ALOGI("NanoMenu: secondary EGL surface ready: port=%d layerStack=%u %dx%d at T+%lldms",
              port, stack.id, res.width, res.height, now);
    }

    if (!mSecondaryEglSurfaces.empty()) {
        // Tell bootanim to exit so it stops painting on the secondary display.
        // CRITICAL: do NOT set service.bootanim.exit — that property is also
        // nano's OWN exit signal, polled in threadLoop. Setting it here would
        // make nano shut itself down two frames after secondary setup. Use the
        // init ctl.stop command instead, which kills the bootanimation
        // service via init without touching the shared exit-signal property.
        property_set("ctl.stop", "bootanim");
        int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
        ALOGI("NanoMenu: secondary wallpaper setup complete (%zu surfaces, %lldms)",
              mSecondaryEglSurfaces.size(), now - t0);
    }
}

// Control Center present: render the bottom-screen dashboard on the SECONDARY panel while a
// single-screen app owns the top. Called from the overlay park branch (NanoMenu.cpp threadLoop)
// instead of fully parking, so it must be self-contained: set up the secondary EGL surface once,
// show its layer (hidden by default during app play), render the dashboard, present, and restore
// the primary surface current. Kept lightweight (small GL footprint, capped rate by the caller).
// Pagination dots along the CC bottom edge: two pills (dashboard, apps). The active page's pill is
// bright and elongated, the other a dim dot; both cross-fade with mCcPageOffset so the indicator
// tracks the horizontal slide 1:1. Device-pixel sized so it adapts to any panel resolution.
void NanoMenu::renderCcPageDots() {
    const int nPages = ccHasAppsPage() ? 3 : 2;
    float dotR = (float)mHeight * 0.0105f;          // ~5px tall at 480; scales with the panel
    if (dotR < 2.0f) dotR = 2.0f;
    float gap  = dotR * 3.6f;                        // centre-to-centre spacing
    float cy   = (float)mHeight - dotR * 3.4f;       // just above the bottom edge
    float x0   = (float)mWidth * 0.5f - gap * (float)(nPages - 1) * 0.5f;
    setUiBlend();
    for (int i = 0; i < nPages; i++) {
        float act = 1.0f - fabsf(mCcPageOffset - (float)i);   // n-page cross-fade tracking the slide
        if (act < 0.0f) act = 0.0f; else if (act > 1.0f) act = 1.0f;
        float cx    = x0 + gap * (float)i;
        float br    = 0.30f + 0.62f * act;           // dim grey -> bright white
        float halfW = dotR * (1.0f + 1.4f * act);    // dot -> short pill as it becomes active
        // subtle shadow so the dots read on a light dashboard card as well as the dark app grid
        drawRoundedRect(cx - halfW, cy - dotR + 1.0f, halfW * 2.0f, dotR * 2.0f, dotR, 0.0f, 0.0f, 0.0f, 0.35f);
        drawRoundedRect(cx - halfW, cy - dotR,        halfW * 2.0f, dotR * 2.0f, dotR, br,   br,   br,   0.92f);
    }
}

// Present one focus-ring frame on the TOP overlay surface (mSurface / mFlingerSurfaceControl). That
// layer is a resident, translucent (RGBA), top-z overlay created hidden; render only the ring over the
// fully-visible app (clear alpha 0) then reveal it once (deferred, like overlayShow, so no opaque flash).
// Never touched while the power-button overlay owns the layer (guarded by !mOverlayShown + the caller).
void NanoMenu::renderTopFocusRing() {
    if (mFlingerSurfaceControl == nullptr || mSurface == EGL_NO_SURFACE) return;
    if (mBannerLayerShown) bannerLayerRelease(false);   // a parked banner's crop goes: the ring draws the whole layer
    mHudPark.layerLost();   // the ring draws over a parked bar's frame: the bar comes back after it (parity-08)
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    glViewport(0, 0, mWidth, mHeight);
    {   // upload the overlay (identity) rotation to the draw programs so the ring lands upright
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);   // transparent: the app shows through everywhere but the ring
    glClear(GL_COLOR_BUFFER_BIT);
    drawFocusRing(ccRingT());
    nanoseam::overlaylayer::present(mDisplay, mSurface);   // the overlay layer seam (CU-OVERLAY-SEAM)
    if (!mTopRingShown) {                    // reveal AFTER the first transparent+ring frame is composited
        nanoseam::overlaylayer::show();
        mTopRingShown = true;
    }
}

void NanoMenu::hideTopFocusRing() {
    if (!mTopRingShown) return;
    if (mOverlayShown) { mTopRingShown = false; return; }   // never hide a layer the real overlay owns
    nanoseam::overlaylayer::hide();
    mTopRingShown = false;
}


// Show Touches and Pointer Location (parity-13; NanoTouchViz.h): Nano draws them only where
// the seam says so (Linux; on Android the framework does). At the home and in Nano's menus
// touchVizFrame is called last in the frame, so the dots sit above every menu; over a running
// game touchVizParkedTick draws them on the parked overlay layer.
void NanoMenu::drawTouchViz() {
    const int64_t nowMs = (int64_t)uptimeMillis();
    const bool show = mShowTouches.load();
    const bool pointer = mPointerLocation.load();
    if (!show && !pointer) return;
    // 24 dp disc: dp here is the panel's short side over 360, as Android's density buckets.
    const float dp = (float)std::min(mWidth, mHeight) / 360.0f;
    const float radius = 12.0f * std::max(dp, 0.5f);
    for (int slot = 0; slot < nanotouchviz::kMaxSlots; slot++) {
        const nanotouchviz::Contact& c = mTouchViz.contact(slot);
        if (!c.seen) continue;
        if (pointer) {
            // The trail as a polyline of thick segments, then a 1 px crosshair.
            const auto& trail = c.trail;
            for (size_t i = 1; i < trail.size(); i++) {
                const float x0 = trail[i - 1].x, y0 = trail[i - 1].y;
                const float x1 = trail[i].x, y1 = trail[i].y;
                const float dx = x1 - x0, dy = y1 - y0;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < 0.5f) continue;
                const float nx = -dy / len * 0.5f, ny = dx / len * 0.5f;
                drawTriangle(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny,
                             1.0f, 0.0f, 1.0f, 0.8f);
                drawTriangle(x0 - nx, y0 - ny, x1 - nx, y1 - ny, x1 + nx, y1 + ny,
                             1.0f, 0.0f, 1.0f, 0.8f);
            }
            if (c.down) {
                drawQuad(0, c.y, (float)mWidth, 1.0f, 1.0f, 0.0f, 1.0f, 0.8f);
                drawQuad(c.x, 0, 1.0f, (float)mHeight, 1.0f, 0.0f, 1.0f, 0.8f);
            }
        }
        if (show) {
            const float alpha = mTouchViz.showAlpha(slot, nowMs);
            if (alpha <= 0.0f) continue;
            constexpr int kSides = 16;
            for (int i = 0; i < kSides; i++) {
                const float a0 = (float)i / kSides * 6.2831853f;
                const float a1 = (float)(i + 1) / kSides * 6.2831853f;
                drawTriangle(c.x, c.y,
                             c.x + radius * std::cos(a0), c.y + radius * std::sin(a0),
                             c.x + radius * std::cos(a1), c.y + radius * std::sin(a1),
                             1.0f, 1.0f, 1.0f, alpha);
            }
        }
    }
    if (pointer) {
        // The bar across the top, in the theme's small font, as Android's stays on screen.
        const float scale = std::max(0.6f, (float)std::min(mWidth, mHeight) / 720.0f);
        const float barH = FONT_CHAR_H * scale + 6.0f;
        drawQuad(0, 0, (float)mWidth, barH, 0.0f, 0.0f, 0.0f, 0.6f);
        drawText(mTouchViz.barText().c_str(), 4.0f, 3.0f, scale, 1.0f, 1.0f, 1.0f, 1.0f);
    }
}

void NanoMenu::touchVizFrame() {
    if (!nanoseam::touchviz::nanoDraws()) return;
    if (!mShowTouches.load() && !mPointerLocation.load()) return;
    drawTouchViz();
}

// NanoTouchViz.h's EvdevBatch names the evdev codes itself (no kernel header in the model).
static_assert(nanotouchviz::kEvSyn == EV_SYN && nanotouchviz::kEvKey == EV_KEY && nanotouchviz::kEvAbs == EV_ABS,
              "EvdevBatch's event types");
static_assert(nanotouchviz::kSynReport == SYN_REPORT && nanotouchviz::kSynDropped == SYN_DROPPED,
              "EvdevBatch's SYN codes");
static_assert(nanotouchviz::kBtnTouch == BTN_TOUCH && nanotouchviz::kAbsMtSlot == ABS_MT_SLOT &&
              nanotouchviz::kAbsMtTouchMajor == ABS_MT_TOUCH_MAJOR &&
              nanotouchviz::kAbsMtPositionX == ABS_MT_POSITION_X &&
              nanotouchviz::kAbsMtPositionY == ABS_MT_POSITION_Y &&
              nanotouchviz::kAbsMtTrackingId == ABS_MT_TRACKING_ID &&
              nanotouchviz::kAbsMtPressure == ABS_MT_PRESSURE,
              "EvdevBatch's touch codes");

// The parked touchscreen: opened read-only without EVIOCGRAB, so the game still gets every
// event (an evdev node delivers each event to every reader that has not grabbed it). A game
// that grabs the touchscreen itself starves the dots (PARITY, CU-PARITY-13-2). The node is
// searched for once per park; when none can be opened the search waits 5 s before the next.
// Opened, its backlog is dropped and the contacts already down are read from the device.
int NanoMenu::touchVizParkedFd() {
    if (!nanoseam::touchviz::nanoDraws()) return -1;
    if (!mShowTouches.load() && !mPointerLocation.load()) return -1;
    if (mTouchVizFd >= 0) return mTouchVizFd;
    const int64_t nowMs = (int64_t)uptimeMillis();
    if (mTouchVizScanMs != 0 && nowMs - mTouchVizScanMs < 5000) return -1;
    DIR* dir = opendir("/dev/input");
    if (!dir) { mTouchVizScanMs = nowMs > 0 ? nowMs : 1; return -1; }
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    while (dirent* e = readdir(dir)) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
        const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char name[128] = {};
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        unsigned long absBits[(ABS_CNT + kBits - 1) / kBits] = {};
        unsigned long keyBits[(KEY_CNT + kBits - 1) / kBits] = {};
        unsigned long props[(INPUT_PROP_CNT + kBits - 1) / kBits] = {};
        const bool hasBits = ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) >= 0 &&
                             ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0;
        auto bit = [](const unsigned long* bits, int b) { return ((bits[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        // A touchscreen as pollInput's touchPanel takes one: direct, or at least not a pointer or a
        // button pad (a pad's touchpad). The vendor joypad's "virtual_gamepad" is no touchscreen.
        bool direct = true;
        if (ioctl(fd, EVIOCGPROP(sizeof(props)), props) >= 0)
            direct = bit(props, INPUT_PROP_DIRECT) ||
                     !(bit(props, INPUT_PROP_POINTER) || bit(props, INPUT_PROP_BUTTONPAD));
        const bool isTouch = hasBits && bit(absBits, ABS_MT_POSITION_X) && bit(keyBits, BTN_TOUCH) && direct &&
                             strcmp(name, "virtual_gamepad") != 0;
        if (!isTouch) { close(fd); continue; }
        mTouchVizFd = fd;
        mTouchVizRange = touchRangeOf(fd);
        ALOGI("touch viz: parked reader on %s (%s), no grab", path, name);
        break;
    }
    closedir(dir);
    if (mTouchVizFd < 0) {
        mTouchVizScanMs = nowMs > 0 ? nowMs : 1;
        if (!mTouchVizScanLogged) {
            mTouchVizScanLogged = true;
            ALOGI("touch viz: no touchscreen node readable parked; dots over a game unavailable");
        }
        return -1;
    }
    mTouchVizScanMs = 0;
    // What queued before this park is not drawn: read to EAGAIN and dropped, then the contacts down
    // now come from the device.
    mTouchVizParkedBatch.reset(mTouchViz, nowMs);
    touchVizSetupBatch(mTouchVizFd, mTouchVizParkedBatch);
    input_event drop[64];
    while (read(mTouchVizFd, drop, sizeof(drop)) > 0) {}
    if (touchVizReadDevice(mTouchVizFd, mTouchVizRange, mTouchVizParkedBatch)) mTouchVizPending = true;
    return mTouchVizFd;
}

// The parked reader goes: on a raise (the shown overlay reads the touchscreen through pollInput,
// and an fd left open meanwhile would queue a backlog for the next park) and when both settings go
// off. Its contacts are let go.
void NanoMenu::touchVizParkedClose() {
    if (mTouchVizParkedBatch.reset(mTouchViz, (int64_t)uptimeMillis())) mTouchVizPending = true;
    if (mTouchVizFd >= 0) { close(mTouchVizFd); mTouchVizFd = -1; }
    mTouchVizScanMs = 0;   // the next park searches at once
}

// The parked wait's timeout while the touchscreen is in it (NanoMenu.cpp's parked loop). Within a
// frame (33 ms) of a parked draw the touchscreen stays out of the wait, so a moving finger (60 to
// 120 reports a second) wakes the loop at most 30 times a second, not at every report; a summon
// still wakes it at once. A change held back by that cap, or a disc fading, is drawn when the frame
// is up; otherwise the wait is the loop's usual 250 ms.
int NanoMenu::touchVizWaitMs(bool& withTouch) {
    withTouch = true;
    const int64_t nowMs = (int64_t)uptimeMillis();
    const int64_t since = nowMs - mTouchVizDrawMs;
    const bool redraw = !mTouchVizBlocked && (mTouchVizPending || mTouchViz.fading(mShowTouches.load(), nowMs));
    if (mTouchVizLayerShown && since >= 0 && since < kTouchVizFrameMs) {
        withTouch = false;
        return (int)(kTouchVizFrameMs - since);
    }
    if (mTouchVizBlocked && mParkedRetry.holds(nowMs)) {   // no report can be drawn before then
        withTouch = false;
        return (int)mParkedRetry.leftMs(nowMs);
    }
    return redraw ? 0 : 250;
}

void NanoMenu::touchVizParkedTick() {
    if (!mOverlayMode || mOverlayShown) return;
    if (!nanoseam::touchviz::nanoDraws()) return;
    const bool show = mShowTouches.load();
    const bool pointer = mPointerLocation.load();
    if (!show && !pointer) {
        if (mTouchVizLayerShown) bannerLayerRelease(true);
        touchVizParkedClose();
        mTouchVizPending = false;
        return;
    }
    // Drain the touchscreen (no grab: the game keeps every event), a report at a time.
    const int fd = touchVizParkedFd();
    if (fd >= 0) {
        input_event evs[64];
        ssize_t n;
        auto map = [this](int rx, int ry, float& x, float& y) { return touchMapRaw(mTouchVizRange, rx, ry, x, y); };
        while ((n = read(fd, evs, sizeof(evs))) > 0) {
            const int64_t nowMs = (int64_t)uptimeMillis();
            for (ssize_t i = 0; i < n / (ssize_t)sizeof(input_event); i++) {
                const input_event& ev = evs[i];
                if (ev.type == EV_ABS || (ev.type == EV_KEY && ev.code == BTN_TOUCH))
                    mTouchFromPointer = false;   // a real finger: touchMapRaw maps the digitizer, not the cursor
                if (mTouchVizParkedBatch.feed(mTouchViz, ev.type, ev.code, ev.value, nowMs, map))
                    mTouchVizPending = true;
            }
        }
        const int err = n < 0 ? errno : 0;
        if (err == ENODEV) {   // the touchscreen went: searched for again
            ALOGI("touch viz: parked reader's device went");
            touchVizParkedClose();
        } else if (mTouchVizParkedBatch.needsResync() && touchVizReadDevice(fd, mTouchVizRange, mTouchVizParkedBatch)) {
            // A drop (SYN_DROPPED): the queue is read to its end, so the device's state is now's.
            mTouchVizPending = true;
        }
    }
    const int64_t nowMs = (int64_t)uptimeMillis();
    const bool bannerWanted = mBanner.up && mPromptOwner;
    const bool barWanted = mHudPark.liveAt(nowMs);   // hudParkedTick, just before, has taken the steps
    const bool wantLayer = mTouchViz.layerShown(show, pointer, nowMs) || bannerWanted || barWanted;
    if (!wantLayer) {
        if (mTouchVizLayerShown || mBannerLayerShown) bannerLayerRelease(true);
        mTouchVizPending = false;
        return;
    }
    // Something else has the layer or the screen: nothing is drawn, and the wait does not hurry for
    // a held-back change (touchVizWaitMs), it is drawn once the layer can be had again.
    mTouchVizBlocked = true;
    if (mTopRingShown || !mDisplayShown || mSurface == EGL_NO_SURFACE) return;
    mTouchVizBlocked = false;
    // Drawn only when something changed: a report, the banner, a fading disc, or the layer newly
    // wanted. Pointer Location's bar alone over a still game costs nothing per frame.
    const int64_t bannerGen = bannerWanted ? mBanner.cur.gen : 0;
    const bool needDraw = !mTouchVizLayerShown || mTouchVizPending || bannerGen != mTouchVizBannerGen ||
                          mTouchViz.fading(show, nowMs);
    if (!needDraw) return;
    // 30 draws a second over a game at most (overlay.md 7.3); the wait wakes when the frame is up.
    if (mTouchVizLayerShown && nowMs - mTouchVizDrawMs < kTouchVizFrameMs) return;
    if (mParkedRetry.holds(nowMs) || !nanoseam::overlaylayer::ready()) { mTouchVizBlocked = true; return; }
    if (mUiOnPanel) uiToPanel(false);
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    nanoTargetViewport(mWidth, mHeight);
    {
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint locs[] = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    if (bannerWanted) drawBanner();   // one shared parked frame
    if (barWanted) drawParkedHudBars();
    glEnable(GL_BLEND);
    drawTouchViz();
    glDisable(GL_BLEND);
    if (!nanoseam::overlaylayer::present(mDisplay, mSurface)) {   // it did not go out: all of it is still to draw
        mParkedRetry.failed((int64_t)uptimeMillis());
        mTouchVizBlocked = true;
        return;
    }
    // The whole layer (no crop): the dots go anywhere. Shown with its first frame; after that the
    // layer stays as it is, until something else takes it (a raise, the focus ring), which clears
    // mTouchVizLayerShown (bannerLayerRelease, overlayHide), so the next frame shows it again.
    nanoseam::overlaylayer::setCrop(0, 0, 0, 0,
                                    mTouchVizLayerShown ? nanoseam::overlaylayer::Visibility::Keep
                                                        : nanoseam::overlaylayer::Visibility::Show);
    mTouchVizLayerShown = true;
    mBannerLayerShown = true;   // the layer is ours now; bannerLayerRelease hides it
    mBannerDrawnGen = bannerGen;
    mTouchVizBannerGen = bannerGen;
    mTouchVizPending = false;
    mTouchVizDrawMs = nowMs;
    if (barWanted) mHudPark.drawn(nowMs, bannerWanted, mBanner.cur.gen);
}

// A passive banner (an app's toast, a Nano notice) over an app, with the overlay parked
// (NanoMenuPrompt.cpp, nano_systemui_plan.md 5.2.10): the layer is shown for the banner alone, with
// no XMB, without show_overlay or drop_input, so the app keeps the controller and touch. One frame
// per banner (it does not move), the layer shown after it is drawn, cropped to the banner, and hidden
// when the banner ends: nothing is drawn per frame, and SurfaceFlinger blends only the banner's box
// over the app. Not while the Quick Menu's layer is up (it owns the layer), nor while the focus ring
// has it or the screens off. Dual Screen: banners go on the main screen
// (the monitor, with the game), whatever screen the menu was last on. Called from the parked loop
// about every 250 ms.
void NanoMenu::bannerParkedTick() {
    if (!mOverlayMode || mOverlayShown) return;
    // Show Touches / Pointer Location share the parked frame (parity-13): when either is on,
    // touchVizParkedTick draws the banner and then the dots into the same buffer.
    if (nanoseam::touchviz::nanoDraws() && (mShowTouches.load() || mPointerLocation.load()))
        return;
    // The layer is the overlay layer seam's (CU-OVERLAY-SEAM): ready() is the layer's own word that it
    // exists, on every platform (Android: the same SurfaceControl as mFlingerSurfaceControl in overlay
    // mode; Linux: the plane hook's layer, which has no SurfaceControl, CU-W40-D3-4). Asked last: on
    // Linux it also binds the layer's next target, which the banner's frame then draws into.
    const bool show = mBanner.up && mPromptOwner && mDisplayShown &&
                      nanoseam::overlaylayer::ready();
    // mUiOnPanel follows only as Nano draws (dualPanelTick): parked after a menu over the game, it
    // still says the panel. The parked layer is the monitor's: the UI's surface goes back to it (the
    // next raise puts the UI where it belongs again).
    if (show && mUiOnPanel) uiToPanel(false);
    if (mTopRingShown) {
        // The focus ring (RG DS) has the layer now, never hidden here: the banner is drawn again once
        // the ring is done (hideTopFocusRing hides the layer).
        if (mBannerLayerShown) bannerLayerRelease(false);
        return;
    }
    if (show && !mUiOnPanel && mSurface != EGL_NO_SURFACE) {
        if ((!mBannerLayerShown || mBannerDrawnGen != mBanner.cur.gen) &&
            !mParkedRetry.holds(systemTime(SYSTEM_TIME_MONOTONIC) / 1000000)) renderParkedBanner();
    } else if (mBannerLayerShown) {
        bannerLayerRelease(true);
    }
}

// The parked layer stops being the banner's: its crop goes (the overlay and the focus ring draw the
// whole layer), hidden too when hide is set. Nothing when the banner does not have it.
void NanoMenu::bannerLayerRelease(bool hide) {
    // A live bar holds the layer too (parity-08): the banner's crop goes, the layer stays, and
    // hudParkedTick redraws the bar without the banner. Not with the screens off, nor before the
    // bar's first frame: the layer hides, and the bar's own frame shows it again while it is up.
    if (hide && mDisplayShown && mHudPark.layerShown() &&
        mHudPark.liveAt(systemTime(SYSTEM_TIME_MONOTONIC) / 1000000)) hide = false;
    if (mBannerLayerShown && nanoseam::overlaylayer::ready()) {
        nanoseam::overlaylayer::setCrop(0, 0, 0, 0,   // empty: no crop
                                        hide ? nanoseam::overlaylayer::Visibility::Hide
                                             : nanoseam::overlaylayer::Visibility::Keep);
        if (hide) mHudPark.layerLost();
    }
    // The bar's last frame held the touch dots too (parity-13): a live bar is drawn without them.
    if (mTouchVizLayerShown) mHudPark.redraw();
    mBannerLayerShown = false;
    mBannerDrawnGen = 0;
    // The touch dots shared this layer (parity-13): whoever takes it now, their next parked frame
    // shows it again (Visibility::Show), never Keep on a layer someone else hid.
    mTouchVizLayerShown = false;
    mTouchVizBannerGen = 0;
}

// Called from bannerParkedTick only, just after the seam's ready() (which, on Linux, bound the layer's
// next target in this context; the make-current below keeps that binding).
void NanoMenu::renderParkedBanner() {
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    nanoTargetViewport(mWidth, mHeight);   // a turned canvas's own size (ORIENT)
    {   // the overlay's own rotation, as the focus ring does
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);   // transparent: the app shows everywhere but the banner
    glClear(GL_COLOR_BUFFER_BIT);
    const nanoprompt::Rect box = drawBanner();
    if (!nanoseam::overlaylayer::present(mDisplay, mSurface)) {   // the overlay layer seam (CU-OVERLAY-SEAM)
        // A game still loading takes no frame yet: the banner is not noted as drawn, so
        // bannerParkedTick draws it again while its time runs.
        mParkedRetry.failed(systemTime(SYSTEM_TIME_MONOTONIC) / 1000000);
        return;
    }
    // The layer cropped to the banner: SurfaceFlinger blends that box over the app, not a whole
    // transparent screen, for the banner's 2 to 4 s. Only with the overlay drawn upright (no render
    // rotation or flip), where the surface's pixels are the layout's; otherwise the whole layer, as
    // the focus ring does.
    const bool upright = sDrmRotMat[0] == 1.0f && sDrmRotMat[1] == 0.0f && sDrmRotMat[2] == 0.0f &&
                         sDrmRotMat[3] == 1.0f;
    int l = 0, tp = 0, r = 0, b = 0;   // empty: no crop
    if (upright) {
        const int m = 4;   // a few pixels' margin for the edges' blending
        l = std::max(0, (int)floorf(box.x) - m);
        tp = std::max(0, (int)floorf(box.y) - m);
        r = std::min(mWidth, (int)ceilf(box.x + box.w) + m);
        b = std::min(mHeight, (int)ceilf(box.y + box.h) + m);
    }
    // One transaction on Android, the crop and the show together: shown after its frame is drawn,
    // never a stale one.
    nanoseam::overlaylayer::setCrop(l, tp, r, b,
                                    mBannerLayerShown ? nanoseam::overlaylayer::Visibility::Keep
                                                      : nanoseam::overlaylayer::Visibility::Show);
    mBannerLayerShown = true;
    mBannerDrawnGen = mBanner.cur.gen;
}


// The volume and brightness bar over a game (parity-08, platform/seams/Hud.h): the session steps
// the level and writes sys.thimsy.hud.*; the parked overlay draws Nano's shared flat slider over
// the game through the overlay layer seam, exactly as the banner does -- no raise, no pause, no
// input lease, the game keeps running and keeps the pad. When it draws and when the bar goes is
// mHudPark's (NanoHudPark.h): one frame per step, at most 30 a second, the bar up 1500 ms after the
// last step (Nano's own 90 frames at 60 fps, NanoMenuSystem.cpp). The firmware's take() is always
// false, so Android's parked overlay never draws here (PhoneWindowManager draws its window).
void NanoMenu::hudApplyStep(int kind, int value) {
    if (kind == 0) {
        mMaxVolume = 20;
        mVolume = value / 5;   // the index the session's mirror writes (persist.gammaos.nano.volume)
        mShowVolumeBar = true;
        mVolumeBarTimer = 90;
    } else {
        mBrightness = value;
        mShowBrightnessBar = true;
        mBrightnessBarTimer = 90;
    }
}

// The shown overlay (the Quick Menu over a game): a session step sets the bar from the session's
// level and its 90-frame timer. The overlay reads the volume key device too, and leaves the bar to
// this while the steps own it (hudpark::stepsOwnBar, NanoMenuInput.cpp). render() draws it. Only in overlay mode: at the home Nano's own key handling
// already sets the bar, and a step left from a game must not show there. Called every frame, so
// the keys are read only when the store's global serial moved (seams/README.md: never from the
// render loop at frame rate); the firmware has no steps and reads nothing.
void NanoMenu::hudShownTick() {
    if (!hudpark::stepsOwnBar(mOverlayMode, mOverlayShown, nanoseam::hud::present())) return;
    static uint32_t sSeenSerial = 0;
    const uint32_t serial = __system_property_area_serial();
    if (serial == sSeenSerial) return;
    sSeenSerial = serial;
    nanoseam::hud::Step step;
    while (nanoseam::hud::take(&step))
        hudApplyStep(step.kind == nanoseam::hud::Step::Kind::Volume ? 0 : 1, step.value);
}

void NanoMenu::hudBarsOff() {
    mShowVolumeBar = false;
    mShowBrightnessBar = false;
}

// The parked loop's tick, right after bannerParkedTick: the session's steps, then what mHudPark
// answers. A draw waits, still pending, while the focus ring has the layer, the screens are off or
// the layer cannot take a frame -- the banner's own gates.
void NanoMenu::hudParkedTick() {
    if (!mOverlayMode || mOverlayShown) return;
    const int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000;
    bool stepped = false;
    nanoseam::hud::Step step;
    while (nanoseam::hud::take(&step)) {
        hudApplyStep(step.kind == nanoseam::hud::Step::Kind::Volume ? 0 : 1, step.value);
        stepped = true;
    }
    if (stepped) mParkedRetry.clear();
    // Show Touches / Pointer Location on (parity-13): the parked frame is touchVizParkedTick's, right
    // after this, with the banner, the bars and the dots in it. A bar to draw or one whose time is over
    // only asks for that frame; without anything left to show, that tick hides the layer.
    if (nanoseam::touchviz::nanoDraws() && (mShowTouches.load() || mPointerLocation.load())) {
        switch (mHudPark.tick(now, stepped, mBanner.up && mPromptOwner, mBanner.cur.gen)) {
            case android::hudpark::Action::None:
                return;
            case android::hudpark::Action::Expire:
                hudBarsOff();
                break;
            case android::hudpark::Action::Hide:
            case android::hudpark::Action::RedrawBannerAlone:
                hudBarsOff();
                // The bar's frame was its own (the settings just came on) and the dots never took the
                // layer: hidden here, and shown again by the frame below if there is one.
                if (!mTouchVizLayerShown && nanoseam::overlaylayer::ready())
                    nanoseam::overlaylayer::setCrop(0, 0, 0, 0, nanoseam::overlaylayer::Visibility::Hide);
                break;
            case android::hudpark::Action::Draw:
                break;
        }
        mTouchVizPending = true;
        return;
    }
    const bool bannerNow = mBanner.up && mBannerLayerShown;
    switch (mHudPark.tick(now, stepped, bannerNow, mBanner.cur.gen)) {
        case android::hudpark::Action::None:
            return;
        case android::hudpark::Action::Expire:
            hudBarsOff();
            return;
        case android::hudpark::Action::Hide:
            hudBarsOff();
            if (nanoseam::overlaylayer::ready())
                nanoseam::overlaylayer::setCrop(0, 0, 0, 0, nanoseam::overlaylayer::Visibility::Hide);
            return;
        case android::hudpark::Action::RedrawBannerAlone:
            hudBarsOff();
            mBannerDrawnGen = 0;   // the layer holds the bar too until this frame, or a later one, goes out
            // The banner's frame alone, cropped to it again (renderParkedBanner's own crop).
            if (mSurface != EGL_NO_SURFACE && nanoseam::overlaylayer::ready()) renderParkedBanner();
            return;
        case android::hudpark::Action::Draw:
            break;
    }
    if (mTopRingShown || mSurface == EGL_NO_SURFACE || !mDisplayShown) return;   // drawn when it can be
    if (mParkedRetry.holds(now)) return;
    // Asked last, as bannerParkedTick does: on Linux it binds the layer's next target.
    if (!nanoseam::overlaylayer::ready()) return;
    // mUiOnPanel follows only as Nano draws: parked after a menu on the bottom panel, it still says
    // the panel. The bar is the game's layer's: the UI's surface goes back to it, as for a banner.
    if (mUiOnPanel) uiToPanel(false);
    if (mUiOnPanel || mSurface == EGL_NO_SURFACE) return;
    if (!renderParkedHud()) return;   // still pending: tried again until the bar's time is over
    mHudPark.drawn(now, bannerNow, mBanner.cur.gen);
    if (bannerNow) mBannerDrawnGen = mBanner.cur.gen;   // also one whose own frame did not go out before
}

// The bars in a parked frame (renderParkedHud's, or touchVizParkedTick's with the dots): the flat
// slider in every theme, as the themed textures may have been dropped by overlayGpuPark. The
// frame-counted timers are flags here, set high before the draw; mHudPark's deadline decides when
// the bar goes.
void NanoMenu::drawParkedHudBars() {
    if (mShowVolumeBar) mVolumeBarTimer = 90;
    if (mShowBrightnessBar) mBrightnessBarTimer = 90;
    // The UI's blending, whatever ran before: a parked overlay's last picture ends with it off, and
    // the 25% white track then replaces the panel under it instead of tinting it. The game's plane
    // adds such a pixel as full white, so the bar looked full at every level (CU-VOLUME-BAR-1).
    setUiBlend();
    mHudParkedDraw = true;
    renderBrightnessBar();   // brightness on top, as at the home (the volume slot stacks below it)
    renderVolumeBar();
    mHudParkedDraw = false;
}

// One parked frame, as renderParkedBanner draws: transparent, the banner too if one is up, then
// the bars. Always shown, whole (the bar is not cropped): another owner
// may have hidden the layer since the last frame (the Quick Menu's hide, the focus ring's), and
// showing a shown layer is nothing on every platform.
bool NanoMenu::renderParkedHud() {
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    nanoTargetViewport(mWidth, mHeight);
    {
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (mBanner.up && mBannerLayerShown) drawBanner();
    drawParkedHudBars();
    if (!nanoseam::overlaylayer::present(mDisplay, mSurface)) {
        mParkedRetry.failed(systemTime(SYSTEM_TIME_MONOTONIC) / 1000000);
        return false;
    }
    // Shown after its frame is drawn, never a stale one.
    nanoseam::overlaylayer::setCrop(0, 0, 0, 0, nanoseam::overlaylayer::Visibility::Show);
    return true;
}

// Present one focus-ring frame on the BOTTOM secondary surface. Reused over the CC dashboard (already
// shown) and over a bottom app (shown here; the secondary is translucent so the alpha-0 clear lets the
// app through the ring's centre). Restores the primary current after.
void NanoMenu::renderBottomFocusRing() {
    if (mSecondaryEglSurfaces.empty() || mTargetMonitor) return;   // the panels are off for a monitor
    eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[0], mSecondaryEglSurfaces[0], mContext);
    glViewport(0, 0, mWidth, mHeight);
    nanoseam::secondscreen::bind(mSecondaryEglSurfaces[0]);   // Linux: the bottom panel's own buffer (CU-DUAL-PANEL-7)
    {
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    drawFocusRing(ccRingT());
    if (!nanoseam::secondscreen::present(mDisplay, mSecondaryEglSurfaces[0]))
        eglSwapBuffers(mDisplay, mSecondaryEglSurfaces[0]);
    // Reveal AFTER the transparent ring frame is queued (deferred, like the top path): otherwise the
    // secondary's last opaque dashboard buffer (from before the bottom app hid it) would flash over the
    // app for one frame on show.
    if (!mSecondaryWallpaperControls.empty() && !mNdsSecondaryShown) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.show(sc);
        t.apply();
        mNdsSecondaryShown = true;
    }
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);   // restore primary current
}

// Hide the Control Center's secondary layer so the pinned bottom-panel IME (system soft keyboard, routed
// to display 0 on a dual-screen device) shows through and receives the bottom digitizer. The CC surface is
// a high-layer SF layer over display 0 that visually occludes the IME window beneath it; hiding it reveals
// the keyboard. Idempotent - the next renderControlCenterFrame re-shows it via its !mNdsSecondaryShown
// t.show once the IME hides. Called from the park loop when sys.gammaos.nano.ime_visible=1.
void NanoMenu::ccHideForIme() {
    if (!mNdsSecondaryShown || mSecondaryWallpaperControls.empty()) return;
    SurfaceComposerClient::Transaction t;
    for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.hide(sc);
    t.apply();
    mNdsSecondaryShown = false;
}

void NanoMenu::renderControlCenterFrame() {
    if (mTargetMonitor) return;   // the panels are off for a monitor
    if (mSecondaryEglSurfaces.empty()) {
        setupSecondaryEglSurfaces();
        if (mSecondaryEglSurfaces.empty()) return;   // genuine single-screen / setup failed
    }
    // Make the secondary layer visible so the dashboard covers the bottom panel (the running
    // single-screen app does not draw there). Hidden again on teardown (see the park branch).
    if (!mSecondaryWallpaperControls.empty() && !mNdsSecondaryShown) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.show(sc);
        t.apply();
        mNdsSecondaryShown = true;
    }
    // Stacked-canvas coverage for the Control Center (RG DS): the CC's secondary display (port 0,
    // the bottom panel) presents a TALL logical canvas (640x960 - top+bottom stacked into one
    // display), but the CC surface is created at the PHYSICAL mode size (640x480). With the surface
    // matrix at identity it maps to only the top 640x480 of the 640x960 canvas; SF down-projects the
    // full canvas onto the 640x480 physical panel, so the CC reads squished into the top half ("like
    // dualstack mode"). Stretching the CC LAYER by sy=canvasH/createdH fills the tall canvas, and the
    // panel's own down-projection cancels the stretch so the CC reads at its natural size. This is the
    // SAME transform as the overlay ds-cover block in the main secondary loop, but that block lives
    // PAST the CC park-branch `continue`, so it never runs while the CC renders over an app - the CC
    // path must (re)assert it here. A display reconfigure on app launch resets the layer transform back
    // to identity while the logical size is unchanged, so re-apply every CC frame; setMatrix is a cheap
    // idempotent transaction at the CC's ~20fps and only the port-0 (index 0) surface is the CC's.
    if (!mSecondaryWallpaperControls.empty()
            && !mSecondaryDisplayTokens.empty()
            && !mSecondaryCreatedSize.empty()
            && mSecondaryWallpaperControls[0] != nullptr
            && mSecondaryDisplayTokens[0] != nullptr) {
        ui::DisplayState st;
        if (SurfaceComposerClient::getDisplayState(mSecondaryDisplayTokens[0], &st) == NO_ERROR) {
            const int lssW = (int)st.layerStackSpaceRect.getWidth();
            const int lssH = (int)st.layerStackSpaceRect.getHeight();
            const int cw = mSecondaryCreatedSize[0].first;
            const int ch = mSecondaryCreatedSize[0].second;
            if (lssW > 0 && lssH > 0 && cw > 0 && ch > 0) {
                SurfaceComposerClient::Transaction t;
                t.setMatrix(mSecondaryWallpaperControls[0],
                            (float)lssW / (float)cw, 0.0f, 0.0f, (float)lssH / (float)ch);
                t.apply();
            }
        }
    }
    eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[0], mSecondaryEglSurfaces[0], mContext);
    glViewport(0, 0, mWidth, mHeight);   // secondary is the same resolution as the primary
    nanoseam::secondscreen::bind(mSecondaryEglSurfaces[0]);   // Linux: the bottom panel's own buffer (CU-DUAL-PANEL-7)
    mCcPanelLit = true;
    // Upload the (overlay = identity) panel rotation to the draw programs so drawText/quads land
    // right on the secondary (render()'s uploadRotationMatrices lambda is out of scope here).
    {
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) { if (progs[i]) { glUseProgram(progs[i]); glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat); } }
    }
    pollControlCenterStats();   // once per frame here (renderCcPass no longer polls) so the cache
                                // signature and the dynamic numbers both read the same fresh sCc.
    // Static-layer cache: bake the frame-invariant dashboard into mCcStaticTex (only when its signature
    // changes), composite it as one opaque full-panel quad, then redraw just the live elements over it.
    // Gate/fallback: persist.gammaos.nano.cc.cache=0 or an FBO-incomplete GPU uses the all-immediate path
    // (pixel-identical by construction). Read the gate once.
    static int sCcCacheOn = -1;
    if (sCcCacheOn < 0) sCcCacheOn = property_get_bool("persist.gammaos.nano.cc.cache", true) ? 1 : 0;
    // Page slide: ease mCcPageOffset toward the target page (0 = dashboard, 1 = app grid) over ~0.28s.
    float pgTarget = (float)mCcPage;
    if (mCcPageOffset != pgTarget) {
        float step = (mFrameDt > 0.0f ? mFrameDt : 0.016f) / 0.28f;
        if (mCcPageOffset < pgTarget) { mCcPageOffset += step; if (mCcPageOffset > pgTarget) mCcPageOffset = pgTarget; }
        else                          { mCcPageOffset -= step; if (mCcPageOffset < pgTarget) mCcPageOffset = pgTarget; }
    }
    const bool onDashboard = (mCcPageOffset <= 0.001f);
    mCcPassXoff = 0.0f;
    if (onDashboard && sCcCacheOn) {
        ccEnsureStaticCache();
        glViewport(0, 0, mWidth, mHeight);   // ccEnsureStaticCache restored the caller viewport; re-assert
    }
    if (onDashboard && sCcCacheOn && mCcStaticValid && mCcStaticTex) {
        // Dashboard settled: composite the static cache + dynamic overlay (the cheap steady-state path).
        glDisable(GL_BLEND);   // opaque 1:1 composite of the cache (texel.a irrelevant)
        // flipV: the cache is an FBO render (GL bottom-left origin), so sample it V-flipped to stay upright.
        drawIconTex(mCcStaticTex, 0.0f, 0.0f, (float)mWidth, (float)mHeight, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, true);
        renderCcDynamic();     // re-issues setUiBlend(); draws hands/arcs/numbers/fills/status/date over the cache
    } else {
        // Mid-slide or on a non-dashboard page (or cache disabled): render immediate. The offset runs
        // 0..2 across three pages (dashboard, apps, options); only the two pages straddling the current
        // fractional position are drawn, each translated so the outgoing page slides left while the
        // incoming one slides in from the right. Smoothstep within the segment keeps the original feel.
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        int lo = (int)floorf(mCcPageOffset);
        const int last = ccHasAppsPage() ? 1 : 0;      // the last transition starts at page 1 (1->2)
        if (lo < 0) lo = 0; else if (lo > last) lo = last;
        float f = mCcPageOffset - (float)lo;
        float e = f * f * (3.0f - 2.0f * f);           // smoothstep slide within this segment
        auto drawCcPage = [&](int idx, float xoff) {
            mCcPassXoff = xoff;
            if      (idx == 0) renderControlCenterUI();   // dashboard
            else if (idx == 1 && ccHasAppsPage()) renderCcApps(true, true);  // app grid
            else               renderCcSettings();        // screen options
        };
        if (e < 0.999f) drawCcPage(lo,     -e * (float)mWidth);
        if (e > 0.001f) drawCcPage(lo + 1, (1.0f - e) * (float)mWidth);
        mCcPassXoff = 0.0f;
    }
    // Pagination dots: which CC page is showing (dashboard <-> apps). Drawn after both pages so they
    // sit fixed at the bottom edge (they do not slide with the pages) and animate with mCcPageOffset.
    renderCcPageDots();
    // Fade the dashboard in from black each time the CC comes up (reset on the activation edge in the
    // park branch). A shrinking full-panel black quad over the composited frame; smoothstep for a soft
    // ease. ~0.45s. Costs nothing once done (mCcFadeIn latches at 1 -> the quad is skipped).
    if (mCcFadeIn < 1.0f) {
        mCcFadeIn += (mFrameDt > 0.0f ? mFrameDt : 0.016f) / 0.45f;
        if (mCcFadeIn > 1.0f) mCcFadeIn = 1.0f;
        float e = mCcFadeIn * mCcFadeIn * (3.0f - 2.0f * mCcFadeIn);   // smoothstep reveal
        float black = 1.0f - e;
        if (black > 0.001f) {
            setUiBlend();
            drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, black);
        }
    }
    // Focus ring over the CC dashboard (bottom took the controller). Drawn opaquely over the CC (the
    // app is not behind the CC on this display), so no transparency is needed here.
    if (ccRingActive() && mCcRingDisp == property_get_int32("persist.gammaos.nano.cc.bottomdisplay", 0))
        drawFocusRing(ccRingT());
    // The secondary layer is RGBA (translucent) now so the bottom-app ring can show the app through.
    // The dashboard must stay opaque though: force the whole panel's alpha to 1 (RGB untouched) so any
    // drawn alpha<1 never becomes a see-through hole on the dashboard.
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (!nanoseam::secondscreen::present(mDisplay, mSecondaryEglSurfaces[0]))
        eglSwapBuffers(mDisplay, mSecondaryEglSurfaces[0]);
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);   // restore the primary current
}

// Hide the control-center secondary layer again (on teardown: app exit / overlay raised / feature
// off) so a subsequent game's bottom screen is not covered by a stale nano surface.
void NanoMenu::hideControlCenterLayer() {
    if (!mSecondaryWallpaperControls.empty() && mNdsSecondaryShown) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.hide(sc);
        t.apply();
        mNdsSecondaryShown = false;
    }
    // A platform that lights the bottom panel itself (the second screen seam, CU-DUAL-PANEL-7) has no
    // layer to hide: the panel is the overlay's alone, so it goes black, as a hidden layer leaves it.
    if (mCcPanelLit && !mSecondaryEglSurfaces.empty() &&
        nanoseam::secondscreen::owns(mSecondaryEglSurfaces[0])) {
        EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
        EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
        EGLContext prevCtx  = eglGetCurrentContext();
        if (eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[0], mSecondaryEglSurfaces[0], mContext) == EGL_TRUE) {
            nanoseam::secondscreen::bind(mSecondaryEglSurfaces[0]);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            nanoseam::secondscreen::present(mDisplay, mSecondaryEglSurfaces[0]);
            eglMakeCurrent(mDisplay, prevDraw, prevRead, prevCtx);
        }
    }
    mCcPanelLit = false;
    // Free the static-layer cache so a later CC activation re-bakes at the then-current size/state and we
    // do not leak an FBO + full-panel RGBA8 texture while hidden. This runs from the park loop's NOT-showing
    // branch with the PRIMARY surface current, but the GL objects live on the shared mContext, so make a
    // secondary surface current to delete them, then restore the previous surface/context.
    if ((mCcStaticFbo || mCcStaticTex) && !mSecondaryEglSurfaces.empty()) {
        EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
        EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
        EGLContext prevCtx  = eglGetCurrentContext();
        if (eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[0], mSecondaryEglSurfaces[0], mContext) == EGL_TRUE) {
            ccFreeStaticCache();
            eglMakeCurrent(mDisplay, prevDraw, prevRead, prevCtx);
        }
    }
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------

// GammaOS Nano debug capture: when sys.gammaos.nano.shot is set, read the
// just-composited frame straight out of the bound framebuffer and write it as a
// binary PPM. This is the only capture that works on the DRM-direct path, where
// SurfaceFlinger (screencap) and fbdev (/dev/graphics/fb0) see only black.
// Set the prop to "1" for the default path, or to an absolute file path; it is
// cleared after one capture.
// Non-static so the Quick Resume splash loop (NanoMenu.cpp), which renders
// outside the normal render() path, can capture its live game preview too.
// `pi`/`ser`/`have` are the CALLER's serial cache for `prop` (one per prop name).
// Both shot props are polled every single frame and are unset in production, so
// the property name lookup was pure per-frame overhead; watching the serial turns
// the miss into a pointer-deref while still firing on the frame the prop is written.
// scanFbo: when the target renders into a turned-panel scratch, read the real scanout
// AHB (the previous frame's resolved image) so the dump shows what the panel scans.
static void nanoScreenshotProp(const prop_info*& pi, uint32_t& ser, bool& have,
                               const char* prop, const char* defPath, GLuint scanFbo = 0) {
    if (!pi) pi = __system_property_find(prop);
    if (!pi) { have = false; return; }          // never set: nothing to capture
    const uint32_t nowSer = __system_property_serial(pi);
    if (have && nowSer == ser) return;          // unchanged since the last look
    ser = nowSer;
    have = true;
    char val[PROPERTY_VALUE_MAX] = {};
    property_get(prop, val, "");
    if (!val[0]) return;
    GLint vp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, vp);
    int w = vp[2], h = vp[3];
    if (w <= 0 || h <= 0) { property_set(prop, ""); return; }
    std::vector<unsigned char> px((size_t)w * h * 4);
    GLint prevFbo = 0;
    if (scanFbo) { glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo); glBindFramebuffer(GL_FRAMEBUFFER, scanFbo); }
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (scanFbo) glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    const char* path = (val[0] == '1' && !val[1]) ? defPath : val;
    FILE* f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        std::vector<unsigned char> row((size_t)w * 3);
        for (int y = h - 1; y >= 0; y--) {     // glReadPixels is bottom-up
            const unsigned char* src = px.data() + (size_t)y * w * 4;
            for (int x = 0; x < w; x++) {
                row[x * 3 + 0] = src[x * 4 + 0];
                row[x * 3 + 1] = src[x * 4 + 1];
                row[x * 3 + 2] = src[x * 4 + 2];
            }
            fwrite(row.data(), 1, row.size(), f);
        }
        fclose(f);
        ALOGI("nano: screenshot %dx%d -> %s", w, h, path);
    } else {
        ALOGE("nano: screenshot open failed: %s", path);
    }
    property_set(prop, "");
}

// Capture the just-composited SECONDARY (bottom DS) panel: sys.gammaos.nano.shot2.
// Must be called while the secondary EGL surface is current (in the secondary pass).
void maybeNanoScreenshotSecondary() {
    static const prop_info* pi = nullptr; static uint32_t ser = 0; static bool have = false;
    nanoScreenshotProp(pi, ser, have,
                       "sys.gammaos.nano.shot2", "/data/local/tmp/nano_shot2.ppm",
                       (sDrmActive && sDrmZeroCopy) ? sAhbTargetSecondary.scanFbo : 0);
}

void maybeNanoScreenshot() {
    static const prop_info* pi = nullptr; static uint32_t ser = 0; static bool have = false;
    nanoScreenshotProp(pi, ser, have,
                       "sys.gammaos.nano.shot", "/data/local/tmp/nano_shot.ppm",
                       (sDrmActive && sDrmZeroCopy) ? sAhbTarget.scanFbo : 0);
}

// Background watchdog: if render() stops bumping mRenderHeartbeat for ~8s the
// render thread is hung (infinite loop or a stuck GL/IPC call). We abort() from
// here, which debuggerd turns into a tombstone containing EVERY thread's stack
// (so the hung render thread's exact location is captured under /data/tombstones),
// and init then restarts gammaos-nano - turning a silent permanent freeze into a
// diagnosable, self-recovering event. Generous timeout so legitimate slow asset
// loads never trip it; only a true stall (no frame for 8s) aborts.
void NanoMenu::startRenderWatchdog() {
    std::thread([this]() {
        uint64_t last = 0;
        int stuck = 0;
        for (;;) {
            usleep(2000000);   // 2s
            // enterDrmSleep() intentionally parks the render thread (screen off /
            // waiting for the wake press), so the heartbeat legitimately stops.
            // Aborting then kills the oneshot home process: the panel never
            // relights, the power button looks dead, and background music dies.
            // Skip the stall check while parked.
            //
            // A foreground app owns the whole screen (sys.gammaos.nano.app_launched=1):
            // nano is parked behind it (render() skipped) and its teardown/idle path makes
            // GL/EGL calls (videoHardFree/freeMusicVisGl in the park loop, or the overlay
            // instance drawing the clock/CC over the app). Those calls SHARE the one Mali
            // GPU with the app. When the app's own RenderThread faults on this GPU/driver
            // (e.g. the streaming players' 960x544 hwui AHardwareBuffer-import abort), the
            // shared GPU/driver wedges and nano's next GL call blocks indefinitely - the
            // heartbeat freezes and this watchdog would abort nano too, leaving BOTH dead
            // (a black "limbo" panel) instead of just the app crashing. nano renders
            // nothing useful while an app is foreground, so do NOT self-kill on an external
            // GPU wedge: skip the stall check while an app is up. On app exit app_launched
            // clears, the exemption lifts, and a still-stalled nano recovers normally.
            if (mInDrmSleep.load(std::memory_order_relaxed)
                || mVidTeardownExempt.load(std::memory_order_relaxed)
                // First-boot SetupWizard: the render thread legitimately stalls under the extract +
                // dexopt IO/memory storm (blocking present ioctl on a starved composer, or a page
                // fault waiting on reclaim/swap on a 1GB microSD device). setup.sh runs headless and
                // finishes regardless, so the stall is TRANSIENT - the render thread recovers once the
                // storm passes. Aborting nano here just makes the wizard vanish mid-install for no gain
                // (same rationale as the sleep / app-launched exemptions above). setup_active is set by
                // startSetupWizard() and cleared by finishSetupWizard().
                || property_get_bool("sys.gammaos.nano.setup_active", false)
                || property_get_bool("sys.gammaos.nano.app_launched", false)) {
                // Parked for sleep, joining a wedged video-open worker during a forced
                // teardown (sleep/occlusion), or parked behind a foreground app whose crash
                // may have wedged the shared GPU: the heartbeat legitimately stalls; don't
                // abort. NOTE: a NORMAL video open no longer exempts the watchdog - the
                // render thread stays responsive (it spins the loading spinner); only this
                // rare blocking teardown join is exempt.
                stuck = 0;
                last = mRenderHeartbeat.load(std::memory_order_relaxed);
                continue;
            }
            uint64_t cur = mRenderHeartbeat.load(std::memory_order_relaxed);
            if (cur != 0 && cur == last) {
                if (++stuck >= 15) {   // ~30s with no new frame
                    ALOGE("NanoMenu WATCHDOG: render thread stalled ~30s "
                          "(heartbeat=%llu) - aborting for a stack tombstone",
                          (unsigned long long)cur);
                    abort();   // -> debuggerd tombstone (all thread stacks) + restart
                }
            } else {
                stuck = 0;
            }
            last = cur;
        }
    }).detach();
}

// User Font Size: read the fast mirror prop (persist.gammaos.nano.fontscale, kept in sync with the
// System font_scale setting by the Settings write hook) and publish it to the render globals so every
// theme's text primitives scale live. property_get is a cheap shmem read, safe on the render path
// (unlike `settings get`, a popen). Clamped to a sane band.
void NanoMenu::refreshUserFontScale() {
    // One-time seed: if the fast prop was never written (a build before this feature), pull the
    // current System font_scale once so a value chosen while the row was a no-op (it still showed the
    // selection) takes effect without re-selecting. Done on a detached thread because `settings get`
    // is a popen and must never block the render thread; the next frame reads the seeded prop.
    static std::atomic<bool> sSeeded{false};
    bool expected = false;
    if (sSeeded.compare_exchange_strong(expected, true)) {
        char cur[PROPERTY_VALUE_MAX] = {};
        if (property_get("persist.gammaos.nano.fontscale", cur, "") <= 0 || cur[0] == '\0') {
            std::thread([]() {
                FILE* f = popen("settings get system font_scale 2>/dev/null", "r");
                if (!f) return;
                char b[64] = {};
                bool got = fgets(b, sizeof(b), f) != nullptr;
                pclose(f);
                if (!got) return;
                for (char* p = b; *p; ++p) { if (*p == '\n' || *p == '\r') { *p = '\0'; break; } }
                if (b[0] && strcmp(b, "null") != 0)
                    property_set("persist.gammaos.nano.fontscale", b);
            }).detach();
        }
    }
    // Serial-cached. This runs at the top of EVERY render() call, so the property
    // name lookup + atof + clamp ran 60x/s for a value the user changes maybe once
    // a session. Watch the property's serial instead (a pointer-deref) and re-parse
    // only when it actually advances, so the Font Size row still takes effect on the
    // very next frame. Same idiom threadLoop() already uses for app_launched /
    // show_overlay / pspclock. sFsHave (rather than trusting serial != 0) covers a
    // freshly-created property whose first serial legitimately reads back as 0.
    static const prop_info* sFsPi = nullptr;
    static uint32_t sFsSer = 0;
    static bool sFsHave = false;
    static float sFsVal = 1.0f;
    if (!sFsPi) sFsPi = __system_property_find("persist.gammaos.nano.fontscale");
    if (!sFsPi) {
        sFsHave = false;
        sFsVal = 1.0f;          // not created yet: identical to the "1.0" default
    } else {
        const uint32_t ser = __system_property_serial(sFsPi);
        if (!sFsHave || ser != sFsSer) {
            sFsSer = ser;
            sFsHave = true;
            char b[PROPERTY_VALUE_MAX] = {};
            property_get("persist.gammaos.nano.fontscale", b, "1.0");
            float f = numberOr(b, 1.0f);
            if (f < 0.5f) f = 0.5f;
            if (f > 1.6f) f = 1.6f;
            sFsVal = f;
        }
    }
    mUserFontScale = sFsVal;
    ps3::gFontScale = sFsVal;
}

void NanoMenu::render() {
    struct InRender { InRender() { FrameFlag::tInRender = true; } ~InRender() { FrameFlag::tInRender = false; } } inRender;
    // The overlay's frame is a GPU section for nano-rescue (NanoRescueShm.h): it opens here and closes
    // when eglSwapBuffers returns (a frame) or render() returns without one. A GL call wedged by a game
    // never returns, so the section stays open and nano-rescue sees it (PLAN.md section 4.3).
    struct GpuSection {
        nanorescue::OverlayHeartbeat* hb;
        explicit GpuSection(nanorescue::OverlayHeartbeat* h) : hb(h) {
            if (hb) nanorescue::gpuBegin(hb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
        }
        ~GpuSection() {
            if (hb && hb->gpuOpStartNs.load(std::memory_order_relaxed) != 0)
                nanorescue::gpuEnd(hb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC), false);
        }
    } gpuSection(mOverlayMode && mOverlayShown ? mHb : nullptr);
    mClockSecondsShown = false;
    static bool sFirstFrame = true;
    if (sFirstFrame) {
        sFirstFrame = false;
    }
    // Perf probe (dual-screen SetupWizard): per-frame render() start time. Logged (throttled) only
    // while the wizard runs, so we can see nano's per-frame CPU cost while setup.sh provisions.
    const int64_t sSetupRenderT0 = systemTime(SYSTEM_TIME_MONOTONIC);
    // A button-map raise left the XMB unbuilt; the map has closed into it, or something else opened.
    if (overlayraise::catchUp(mOverlayXmbDeferred, mOverlayShown, bmapOverAppOnly() || mPromptStandalone)) {
        // The XMB built now, on a frame: seconds of CPU inside this frame's GPU section, which is
        // paused for it (nanorescue::BuildScope), so nano-rescue doesn't take it for a stuck GL call.
        nanorescue::BuildScope build(mOverlayMode && mOverlayShown ? mHb : nullptr,
                                     [] { return (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC); });
        overlayPrepareXmb(0);
    }
    refreshUserFontScale();   // publish the live user Font Size to ps3::gFontScale before any text draws
    esdeSettingsThemeTick();
    if ((mQsReturn.valid || mQsReturn.byPower) && !quickMenuOpen())
        mQsReturn = QsReturn();   // left some other way: the Anbernic button's return point is stale
    // Render-thread watchdog heartbeat: bumped every frame so a background thread
    // can detect a hang (e.g. an infinite loop or a stuck GL call inside a render
    // path) and abort into a tombstone instead of leaving the device frozen.
    mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);
    if (!mWatchdogStarted) { mWatchdogStarted = true; startRenderWatchdog(); }
    dualPanelTick();   // dual screen: the UI on the panel or the monitor, before anything draws

    // Touch zones: a fling moves on, then this frame's inputs register as they draw (NanoTouch.h).
    if (mTouch.tick(mFrameDt * 1000.0f, (int64_t)uptimeMillis())) mDisplayDirty = true;
    mTouch.beginFrame();
    bootScreenFrameStart();

    // GammaOS System Update (OTA): pump the check/download state machine + live download %
    // while the flow owns the shared dialog (NanoMenuOta.cpp). A handoff exits the process.
    if (mOtaFlowActive) otaFlowTick();
    else if (!mBoardStopModel.empty()) boardStopTick();   // a card on the wrong device (Linux): say so, power off
    else otaResultNoticeTick();   // after a restart into an update (Linux): how it went, once
    if (nanoseam::programs::listed()) programsTick();   // the programs on the games drive (Linux)
    debugGateTick();   // a debugging switch held for its password: write it once set (parity-14)

    // Live boxart reload: an external editor (PC Boxart Tool) can rewrite index.json/
    // names.json and bump sys.gammaos.nano.scrape_reload; pick that up without a restart.
    scraperPollReload();

    // Live ES-DE user theme reload: a set dropped into /sdcard/ES-DE/themes (or an edit to the
    // active set) is picked up without a restart. Cheap stat-only poll, self-throttled to ~1.5s.
    esdeSdcardThemesTick();

    // Allow at most one glyph-atlas recycle per frame (see ensureGlyph): the
    // first overflow rewinds the atlas, later overflows in the same frame fall
    // back to blank glyphs rather than recycling in a loop. A second panel gets
    // one recycle of its own (glyphPanelPass) unless frames keep recycling, which
    // means the two panels' glyphs never fit together: then one per frame only.
    mGlyphRecycleStreak = mGlyphAtlasGen != mGlyphGenAtFrame ? mGlyphRecycleStreak + 1 : 0;
    mGlyphGenAtFrame = mGlyphAtlasGen;
    mGlyphAtlasReset = false;
    glyphAtlasRoom();
    fontsTick();   // before this frame's text

    // (The glyph atlas has no mip chain: setGlyphAtlasAA is a no-op and all text
    // samples level 0 via GL_LINEAR, so there is nothing to regenerate here.)
    // Default text AA off each frame; the home-XMB content and the post-Hello
    // setup-wizard steps opt in, and renderOsk() forces it back off so the
    // keyboard never gets it. This also covers legacy/text-menu modes that do
    // not manage the flag.
    setGlyphAtlasAA(false);

    // Once-per-frame state update for background effects (particle motion,
    // XMB ribbon time advance). Must run before either pass below so both
    // AHBs render the same effect state. A frame that took longer moves the particles
    // on by as many 1/60 s steps, so they keep their speed at the idle 30 fps.
    for (int n = effectsteps::stepsFor(mFrameDt); n > 0; --n) updateEffect();
    // Same per-frame gate for the PS3 wave background: the first ps3bg::render
    // call this frame advances the wave/glitter/theme time and rebuilds the
    // work texture; the wallpaper passes for any additional displays then
    // composite that same texture (identical state on every panel, single
    // wave build per frame).
    ps3bg::newFrame();
    lookWaveUpdate();
    // Dual-screen SetupWizard perf: while the wizard runs on a dual-screen device, the setup.sh
    // provisioning script needs the SoC. Skip the animated wallpaper on the primary (plain black
    // behind the setup UI) and skip all wallpaper/backdrop rendering on the secondary panel, while
    // still drawing the interactive touch overlays (net wizard / global search / OSK) so Wi-Fi/BT
    // entry keeps working. Single-screen devices are unaffected (hasSecondaryDisplay()==false).
    const bool setupBlankDual = mSetupWizardActive && hasSecondaryDisplay();
    // The INSTALLING step is where setup.sh provisions (the CPU-critical phase; no user interaction,
    // no OSK). There, additionally skip the secondary panel entirely and throttle the render loop to
    // ~10fps (see the end of render()). nano's render thread runs SCHED_FIFO (RT), so a 60fps loop
    // preempts dexopt/extraction - the real cause of the slow nano-driven setup vs single-screen.
    // Gate on mSetupScriptRunning (true for the whole life of the setup.sh provisioning, set in
    // startSetupScript / cleared when the log-tail thread finishes) rather than only the INSTALLING
    // step: a nano restart mid-setup resets mSetupStep to WELCOME while setup.sh keeps running, so a
    // step-only gate would miss the exact window we must throttle. Keep the step as a fallback.
    const bool setupInstalling = setupBlankDual &&
                                 (mSetupScriptRunning || mSetupStep == SETUP_INSTALLING);
    // Dual-screen wizard: once every ring slot of the (blank) secondary panel holds a black
    // frame, stop flipping the secondary at all. On the RG DS the two DSI panels are not
    // phase-locked and the bottom panel's flip lands ~18 ms after the top one, so the
    // page-flip drain that paces the frame waited on it every frame and the wizard ran at
    // 26 to 30 fps even when the render itself fit a vblank. With the secondary skipped the
    // frame is gated by the top panel alone; the bottom panel simply keeps its last (black)
    // pixels. Also skips the
    // secondary render pass below: nothing is drawn there during setup anyway.
    static int sSetupSecondaryBlackFrames = 0;
    if (setupBlankDual) { if (sSetupSecondaryBlackFrames < 64) sSetupSecondaryBlackFrames++; }
    else sSetupSecondaryBlackFrames = 0;
    const bool setupSkipSecondary = setupBlankDual && sSetupSecondaryBlackFrames > AHB_RING_DEPTH + 2;
    // Reap async-freed decoders every frame on BOTH themes (renderPs3Xmb reaps only on the XMB path; the
    // DSi carousel home never calls it). Without this, a video-wallpaper teardown on the DSi theme leaves
    // mVidPrevCodecFreed stuck false, so the wallpaper never re-opens and the decoder leaks. Idempotent.
    vidReapDying();
    wpVideoTick();   // video wallpaper: adopt a finished open + loop / re-open, once per frame (both themes)
    vidPreviewTick();   // Video Wallpaper picker: manage the focused-cell live preview (owns the single decoder there)
    videoThumbTick();   // auto-thumbnail: decode one frame per fresh video into the 'v' poster cache (hard-gated on a free HW decoder)
    if (mMpArtStarted) mpDrainAlbumArt();   // covers and share wallpapers read off this thread: upload what finished (every look)
    wallpaperRetryIfNeeded();   // cold boot may run the theme load before /storage is ready; retry until it loads

    // GammaOS: Helper lambda that uploads the DRM rotation matrix to all
    // shader programs. Called at the start of each render pass since the
    // rotation is global state that every program reads.
    auto uploadRotationMatrices = [this]() {
        // Upload-on-change: the rotation matrix is identity in overlay mode and
        // constant per orientation on the DRM home, so skip the 5 program re-binds
        // + uniform uploads when it has not moved since the last upload. The
        // programs retain their last-uploaded value, so this stays correct - a
        // naive unconditional skip would leave the default-zero uRotation and
        // collapse all text/icons (which rely on this global upload) to the origin.
        static float sLastRot[4] = {2.f, 2.f, 2.f, 2.f};   // impossible -> first upload runs
        if (sLastRot[0] == sDrmRotMat[0] && sLastRot[1] == sDrmRotMat[1] &&
            sLastRot[2] == sDrmRotMat[2] && sLastRot[3] == sDrmRotMat[3])
            return;
        sLastRot[0] = sDrmRotMat[0]; sLastRot[1] = sDrmRotMat[1];
        sLastRot[2] = sDrmRotMat[2]; sLastRot[3] = sDrmRotMat[3];
        const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram,
                                mFxProgram, mXmbProgram};
        const GLint  locs[]  = {mLocRotation, mTextLocRotation, mParticleLocRotation,
                                mFxLocRotation, mXmbLocRotation};
        for (int i = 0; i < 5; i++) {
            if (!progs[i]) continue;   // not made yet: it takes the turn when it is (makeLateProgram)
            glUseProgram(progs[i]);
            glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat);
        }
    };

    // Half Resolution (Theme Settings): three INDEPENDENT per-subsystem toggles - wave wallpaper, glass
    // icons, and the PSP clock - each renders ONLY its subsystem at half res and sharp-linear upscales it.
    // Shared scope: the TRUE PS3 XMB home only - not DSi/Minima (mPs3Xmb is shared by all three home
    // themes), not the fullscreen video player, and not the
    // in-game translucent overlay (the
    // icon/clock overlays composite onto the panel; the opaque post-game overlay-wallpaper home is fine).
    // The three transient members are read by the wave push (NanoMenuEffects), drawGlassIcon and
    // drawPspClock, so those sites do not re-check the scope.
    const bool halfScope = mPs3Xmb && !mNdsTheme && !mMinimaTheme &&
                           !(mVidActive || mVidEnterT > 0.001f) &&
                           !(mOverlayMode && !mOverlayWallpaper);
    mWaveHalfActive  = mPs3HalfResWave  && halfScope;
    // Half-res glass icons was removed: on this PowerVR TBDR the per-icon scratch-FBO ping-pong
    // costs more (2N tile flush/resolve) than it saves, so it tanked FPS (60 -> 33). Force off.
    mIconsHalfActive = false;
    mClockHalfActive = mPs3HalfResClock && halfScope;
    // Resolve the effective DSi screen-stacking for this frame from the requested mode and
    // whether a live secondary panel exists (DRM AHB or SF EGL). Auto (default) stacks both
    // DSi screens onto the one panel of a single-screen device so the top screen is not lost,
    // and keeps the dual-panel split on a two-screen device (RG DS). Computed here, before any
    // NDS branch reads mNdsStack. mNdsTexLoaded gate: mNdsStackMode is valid after first load.
    if (mNdsTheme) {
        // Re-read the stack mode live so the Theme Settings "Dual Screen" chooser applies without a
        // restart (ensureNdsAssets reads it once at load; this refreshes it every frame). Cheap.
        { char sk[PROPERTY_VALUE_MAX] = {}; property_get("persist.gammaos.nano.ndstheme.stack", sk, "auto");
          if (sk[0] == '1' || sk[0] == 't' || (sk[0] == 'o' && sk[1] == 'n')) mNdsStackMode = 1;
          else if (sk[0] == '0' || sk[0] == 'f' || (sk[0] == 'o' && sk[1] == 'f')) mNdsStackMode = 2;
          else mNdsStackMode = 0; }
        // Latch: a secondary panel, once seen, stays seen for the session. glFbo can read 0 on
        // a handoff frame (boot -> carousel) which would otherwise briefly flip a dual device
        // into single-screen stacked mode and flash the wave on the second panel.
        if (sAhbTargetSecondary.glFbo != 0 || !mSecondaryEglSurfaces.empty()) mNdsHadSecondary = true;
        // A real dual-panel device (RG DS) always renders the two DSi screens on their own
        // panels (the dual-panel split), never stacked. On a SINGLE-screen device the default
        // is now carousel-only - just the bottom screen, letterboxed to the panel's aspect ratio
        // (user request) - and the DSi top screen is only stacked above it when the user opts in
        // via persist.gammaos.nano.ndstheme.stack. Mode 1 = force stack, mode 2 = force carousel-
        // only, mode 0 = Auto: stack on a TALL single-screen PORTRAIT panel (e.g. 480x800), where
        // the DS's native top+bottom layout fills the screen far better than a letterboxed single
        // carousel, and carousel-only on 4:3/square/landscape where a stack would squash. A real
        // dual-panel device (RG DS) never stacks - it uses its two physical panels.
        const bool ndsTallSingle = (mHeight >= (int)(mWidth * 1.35f));
        mNdsStack = mNdsHadSecondary ? false
                  : (mNdsStackMode == 1 || (mNdsStackMode == 0 && ndsTallSingle));
    }

    // Dual-screen bottom PSP clock: statically present whenever it is enabled.
    if (mPs3BottomClock && !mNdsTheme) {
        mPspBottomFrameCtr++;
        const float dtMs = (mFrameDt > 0.0f) ? mFrameDt * 1000.0f : 16.0f;
        mPspBottomReveal = 1.0f;
        // Advance the comet trail EVERY frame (even 30fps-cap skip frames) so it stays smooth and
        // correctly timed independent of the render cadence. renderPspClockSecondary just reads it.
        advanceBottomTrail(dtMs);
    }

    // GammaOS: Secondary display pass — wallpaper only, no menu/icons/text.
    // Runs only in DRM direct mode when a secondary AHB was allocated.
    // Renders into sAhbTargetSecondary which drmFlipAll() will blit to every
    // non-primary DRM display. This gives the secondary screen a clean
    // wallpaper view without paying for the menu geometry.
    //
    // The XMB ribbon / procedural effects are cheap fullscreen shaders on
    // Mali-G52, so rendering them twice (once here, once on the primary AHB
    // below) costs well under a millisecond total on 640x480.
    if (sDrmActive && sDrmZeroCopy && sAhbTargetSecondary.glFbo != 0 && !setupInstalling
        && !setupSkipSecondary) {
        glBindFramebuffer(GL_FRAMEBUFFER, sAhbTargetSecondary.glFbo);
        glViewport(0, 0, sAhbTargetSecondary.w, sAhbTargetSecondary.h);
        uploadRotationMatrices();
        glClearColor(0.0f, 0.0f, 0.0f, nanoSecondaryClearAlpha(mOverlayMode, mOverlayWallpaper));
        glClear(GL_COLOR_BUFFER_BIT);
        mRenderingPanel = 1;   // this whole pass targets the BOTTOM panel: pick the bottom wallpaper
        glyphPanelPass();
        if (setupBlankDual) {
            // Dual-screen SetupWizard: the bottom panel is fully released - keep it BLACK (the opaque
            // clear above) and draw NOTHING. Every setup dialog (the Wi-Fi/Bluetooth net wizard, the
            // global search overlay and the OSK/IME) renders on the PRIMARY (top) panel instead, so the
            // secondary is not driven at all during setup. Skipping all work here frees the SoC for
            // setup.sh. The OSK is routed to the primary by clearing oskOnSecondary during setup below.
        } else if (mNdsTheme) {
            // DSi theme dual-panel: the carousel (bottom DS screen) renders onto the
            // secondary panel. A live secondary always shows DSi content (never the PS3 wave),
            // independent of the primary's stacking mode. The NDS draw helpers project via
            // mWidth/mHeight, so map them to the secondary AHB dims for this pass, then restore.
            int sw = mWidth, sh = mHeight;
            mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
            if (mSetupWizardActive) {
                // First-run setup: do NOT expose the home carousel on the bottom panel yet
                // (the nano home must stay hidden until setup completes). Paint the same DSi
                // setup backdrop (field + dim/blue) the top panel wears, so the bottom reads as
                // "setup in progress"; the net wizard (WiFi/BT) + OSK still draw on this touch
                // panel below.
                renderSetupNdsBackdrop();
            } else {
                renderNdsCarousel(0.0f, 0.0f, (float)mWidth, (float)mHeight);
            }
            // The Internet Connection / Bluetooth setup wizard (mPs3WizActive, renderNetWizard) was
            // only dispatched from renderPs3Xmb (skipped in the DSi theme), so the WiFi/BT flow never
            // drew even though nav worked - draw it here on the BOTTOM touch panel (its password/PIN
            // OSK also lives here). renderNetWizard early-returns when the wizard is not active.
            if (mPs3WizActive) renderNetWizard();
            // Global search (SELECT): the results overlay + its keyboard both live on the BOTTOM
            // touch panel. renderGlobalSearch was only dispatched from renderPs3Xmb (skipped in the
            // DSi theme), so the results never appeared - draw them here on the secondary panel.
            if (mGSearchActive) renderGlobalSearch();
            renderOsk();   // DSi keyboard/OSK on the bottom touch panel (self-gates on mOskActive)
            drawNdsPressFlash();
            mWidth = sw; mHeight = sh;
        } else if (mMinimaTheme) {
            // Minima dual-panel: the interactive list is on the PRIMARY (top) panel; the secondary
            // (bottom) panel wears the Minima backdrop + big clock, not the XMB wave. The setup
            // wizard / global search / OSK still draw on this touch panel.
            int sw = mWidth, sh = mHeight;
            mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
            renderMinimaSecondary(0.0f, 0.0f, (float)mWidth, (float)mHeight);
            if (mPs3WizActive) renderNetWizard();
            if (mGSearchActive) renderGlobalSearch();
            renderOsk();
            mWidth = sw; mHeight = sh;
        } else if (mEsdeTheme) {
            // ES-DE dual-panel: a plain themed backdrop on the bottom for now (the
            // interactive views stay on the primary). Remap to the secondary AHB dims.
            int sw = mWidth, sh = mHeight;
            mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
            renderEsdeSecondary();
            if (mPs3WizActive) renderNetWizard();
            if (mGSearchActive) renderGlobalSearch();
            renderOsk();
            mWidth = sw; mHeight = sh;
        } else {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            const bool bottomClock = mPs3BottomClock && (!mOverlayMode || mOverlayWallpaper);
            // 30fps cap (RG DS load): once the clock is fully revealed, render the heavy passes only
            // every 2nd frame and re-present the cached last frame in between (prop .fps: 30 default,
            // 60 = off). The secondary
            // ring rotates, so we write the CURRENT slot every frame (fresh or cached) - no stale slot.
            // While the OSK is up on this panel, DISABLE the 30fps cache: the cached-frame blit alternates
            // with fresh frames and re-presents a snapshot taken BEFORE the keyboard, so the OSK backdrop
            // (and its glyphs) flicker between the two. Rendering fresh every frame keeps the scene stable.
            const bool bcCap = bottomClock && mPspBottomReveal >= 0.999f && !mOskActive &&
                property_get_int32("persist.gammaos.nano.ps3xmb.bottomclock.fps", 30) <= 45;
            const bool bcSkip = bcCap && (mPspBottomFrameCtr & 1) && mPspBottomCacheValid &&
                mPspBottomCacheW == sAhbTargetSecondary.w && mPspBottomCacheH == sAhbTargetSecondary.h;
            if (bcSkip) {
                bottomClockCacheBlit();   // re-present the cached wave+clock (skips renderEffect + clock)
            } else {
                renderEffect();
                // Dual-screen XMB: PSP clock on the bottom panel (opt-in), over the wave.
                // Remap mWidth/mHeight to the secondary AHB dims for the px->NDC projection.
                if (bottomClock) {
                    int sw = mWidth, sh = mHeight;
                    mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
                    renderPspClockSecondary();
                    // Snapshot the composited panel for the next 30fps skip frame (FBO still bound).
                    if (bcCap) bottomClockCacheSnapshot(sAhbTargetSecondary.w, sAhbTargetSecondary.h);
                    mWidth = sw; mHeight = sh;
                }
            }
            // Dual-screen XMB: the search / Wi-Fi password / System Name keyboard belongs on the BOTTOM
            // touch panel too (like the DSi theme above). Remap to the secondary AHB dims so the OSK layout
            // scales to the bottom panel; drawn after the bcSkip/else converge so it sits on top of the
            // wave/clock in both the cached and fresh frames. Self-gates on mOskActive.
            {
                int sw = mWidth, sh = mHeight;
                mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
                renderOsk();
                mWidth = sw; mHeight = sh;
            }
            glDisable(GL_BLEND);
        }
        if (mPromptUp && !setupBlankDual) {   // the pop-up is on the main panel: this one says so
            int sw = mWidth, sh = mHeight;
            mWidth = sAhbTargetSecondary.w; mHeight = sAhbTargetSecondary.h;
            renderPromptOtherScreen();
            mWidth = sw; mHeight = sh;
        }
        mRenderingPanel = 0;   // back to the primary/top panel for the main pass below
        glyphPanelPass();
        maybeNanoScreenshotSecondary();   // debug capture of the DRM bottom (AHB) panel
    }

    // GammaOS: Primary pass — wallpaper + full menu (XMB or normal). When
    // DRM zero-copy is active, binds sAhbTarget (primary AHB). When post-
    // boot, the default SurfaceFlinger-backed FBO is used via the EGL path.
    // The UI on a second screen the platform lights itself (Linux, CU-DUAL-12) draws into that
    // screen's buffers (bind, below), not the main screen's ring.
    const bool uiOnSecondScreen = nanoseam::secondscreen::owns(mSurface);
    if (sDrmActive && sDrmZeroCopy && !uiOnSecondScreen) {
        drmBindNextFbo();
    }
    // GammaOS: When GL rotation is active AND we are rendering into the DRM zero-copy
    // AHB, use the AHB (panel-native) dimensions for the viewport, not the logical
    // mWidth/mHeight. The rotation matrix in the vertex shaders maps logical NDC to the
    // panel-native viewport. CRUCIAL: sAhbTarget is sAhbRingPrimary[...], which is only
    // allocated on the DRM zero-copy path; in force-SF overlay mode (drm_active=0) it is
    // 0x0. The hardware-rotate feature sets sDrmGlRotation=true via
    // nanoSetOverlayRenderRotation() even in force-SF mode, so gating the AHB viewport on
    // sDrmGlRotation alone would collapse the viewport to glViewport(0,0,0,0) - every
    // primitive clipped away while glClear still paints (the "wallpaper blanks to blue /
    // overlay icons vanish but scrim stays" rotation bug). Require sDrmZeroCopy so the
    // SF-overlay self-rotate renders into the full mWidth x mHeight surface. nanoTargetViewport keeps
    // that rule; a turned canvas (the Linux overlay over a portrait panel, ORIENT) takes its own size.
    nanoTargetViewport(mWidth, mHeight);
    uploadRotationMatrices();
    nanoseam::secondscreen::bind(mSurface);   // its own buffer and viewport; nothing for another surface
    // Overlay: show the FULL PS3 WALLPAPER (opaque) ONLY in launcher/no-app state
    // (mOverlayWallpaper). When there is a LIVE APP behind us (the in-game overlay),
    // keep the translucent scrim at EVERY level - top AND submenus - so the user
    // always sees the dimmed running app, never the wallpaper (user request). The
    // scrim is dark but the live app stays visible (persist.gammaos.nano.overlay.dim
    // default 0.90 = 90% black, 10% app showing through - user request).
    // Dual screen: on the panel beside the game the overlay is the whole screen, the wallpaper behind.
    const bool ovWallpaper = mOverlayMode && (mOverlayWallpaper || mUiOnPanel);
    if (mOverlayMode && !ovWallpaper) {
        // In-game XMB top level: clear to a BLACK scrim baked into the alpha
        // channel (0,0,0, dim). SurfaceFlinger shows the LIVE app at (1-dim)
        // through the translucent layer; opaque XMB chrome on top reaches alpha 1.
        // Baking the scrim into the clear avoids GL_SRC_ALPHA under-accumulating
        // the framebuffer alpha. Tunable via persist.gammaos.nano.overlay.dim (0.9).
        static float sOvDim = -1.0f;
        if (sOvDim < 0.0f) {
            char d[PROPERTY_VALUE_MAX] = {};
            property_get("persist.gammaos.nano.overlay.dim", d, "0.90");
            sOvDim = numberOr(d, 0.9f);
            if (sOvDim < 0.0f) sOvDim = 0.0f;
            if (sOvDim > 1.0f) sOvDim = 1.0f;
        }
        // PSP clock (F12) over a live app: the clock draws its OWN backdrop darken
        // (pspClockBackdropBlur, 0.38*reveal) which is meant to be the only dimming
        // behind the clock. The overlay scrim is baked into this clear's alpha, so fade
        // it out on the SAME reveal ramp the clock backdrop fades in on (clockReveal =
        // clamp01((reveal-0.3)/0.7)) - a continuous handoff, no double-dim, no pop (user
        // bug #8). PS3 XMB only (DSi untouched).
        float ovScrim = sOvDim;
        if (mPspClockStandalone) {
            // Summoned over an app with NO overlay open first: keep the scrim at 0 for the
            // WHOLE summon INCLUDING reveal 0 (the first deferred-shown frame). The layer is
            // shown only after this first frame composites, so if it were full black here the
            // user sees a black flash before the clock drops. At 0 the game is fully visible
            // and the clock's own backdrop-blur darken (ramps with clockReveal) fades the game
            // gently into the scrim as the disc drops in (user: no black on summon).
            ovScrim = 0.0f;
        } else if (mOskOverApp || bmapOverAppOnly() || mPromptStandalone) {
            // Only the keyboard is up, for the app's own text field: leave the app readable. The
            // button map draws its own dim.
            ovScrim = 0.0f;
        } else if (mPs3Xmb && mPspClockEnabled && mPspClockReveal > 0.0f) {
            float clkReveal = (mPspClockReveal - 0.3f) / 0.7f;
            if (clkReveal < 0.0f) clkReveal = 0.0f;
            if (clkReveal > 1.0f) clkReveal = 1.0f;
            ovScrim = sOvDim * (1.0f - clkReveal);
        }
        glClearColor(0.0f, 0.0f, 0.0f, ovScrim);
    } else if (setupBlankDual) {
        // Dual-screen SetupWizard: plain black behind the setup UI (no wallpaper/wave).
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    } else {
        // Home XMB or overlay wallpaper/submenu mode: OPAQUE clear
        // (alpha 1) so the layer fully covers whatever is behind it.
        glClearColor(0.05f, 0.05f, 0.10f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Frames whose look paints its own opaque background over all of it: the wallpaper would be loaded (the
    // wave: 21 MB, a third of a second) and drawn for nobody. In pure ES-DE mode real ES-DE has no wave, and a
    // theme with no background element shows the dark clear. Kept on any frame that may fall back to the
    // shared XMB chrome (a media player, an unskinned modal, the native Quick Menu, the keyboard). So at the
    // home, and in the overlay while it stands as the home (every way home from a game on Linux).
    const bool clockUp = mPspClockStandalone || mPspClockOn || mPspClockReveal > 0.0f;
    // A dialog, option panel, progress or BIOS window with no menu open: over the ES-DE home itself.
    const bool esdeWindow = mEsdeTheme && !mSetupWizardActive && mPs3Stack.empty() && !ndsPlayerActive()
            && !overAppScrim() && !mGSearchActive && !mOskActive && !mPs3WizActive && !mPs3TzActive && !mPs3LangActive
            && (mPs3DlgActive || mPs3DlgClosing || mPs3OptActive || mPs3OptClosing || mScrapeProgActive || mBiosDlgActive);
    const bool esdePureHome = waverules::esdeCovers(mEsdeTheme && !mSetupWizardActive, ndsPlayerActive(), !mPs3Stack.empty(),
                                                    mEsdeMenuActive || mEsdeMenuClosing, ndsInModal() && !esdeWindow, mOskActive);
    // Minima, as the home or for the settings of an ES-DE home, paints its own opaque background over all of
    // it, so an early Quick Menu does not wait for the wave (CU-ARCD-23). The setup draws no Minima page.
    // Buttons of glass want the wave only where the look has one; else its still picture (below).
    const bool glassScreen = mLookWave && (mGpTestActive || mGpCalibActive || mGpCaptureActive);
    const bool minimaCovers = waverules::minimaCovers(
            mMinimaTheme && !mSetupWizardActive, ndsPlayerActive(), clockUp,
            minimaXmbModal(/*oskOnSecondary=*/false), glassScreen || (mLookWave && mCpActive));
    const bool ndsCovers = waverules::ndsCovers(mNdsTheme, mCurrentEffect, ndsPlayerActive(), clockUp);
    if (mOverlayMode) {
        if (ovWallpaper) {
            // Launcher / no-app state: render the user's CHOSEN wallpaper exactly
            // like the home XMB instead of a hardcoded wave. renderEffect() honours
            // mCurrentEffect (wave 22, procedural ribbon 21, particles/FX 1-20); in
            // the overlay sDrmActive is false so it composites in logical
            // orientation, which is what the SF layer wants. For any non-wave
            // wallpaper also keep the wave work-texture updated OFFSCREEN so the
            // glass icons (gated on ps3bg::workTex()) still refract - same decouple
            // as the home path below.
            if (esdePureHome || minimaCovers || ndsCovers) ps3::layoutComputeNative(mWidth, mHeight);   // as with the wave drawn
            else {
                renderEffect();
                if (mPs3Xmb && mCurrentEffect != 22) {
                    ps3::layoutComputeNative(mWidth, mHeight);
                    lookStillScene();   // a look without the wave: this in its place
                    // Shown where the player of another look than the XMB's is on XMB Waves, as at the home.
                    ps3bg::render(mWidth, mHeight, mFrameDt, sDrmRotMat, nanoTargetTurned(),
                                  /*compositeToScreen=*/!lookIsXmb() && mpWavesShown());
                }
            }
        } else {
            // Scrim over a live app: render the wave OFFSCREEN only (never
            // composited) so the glass icons refract it without painting over the
            // dark-scrim view of the running app. persist.gammaos.nano.overlay.wave
            // =0 skips it (glass goes flat) as a perf lever. EXCEPTION: while the
            // Now-Playing screen is open on the XMB Waves visualizer, COMPOSITE the
            // wave morph to the screen so the visualizer shows over the app (the
            // Canyon/Globe already composite directly; this brings Waves in line so
            // the music player's default visualizer is the morph, not the dim app).
            static int sOvWave = -1;
            if (sOvWave < 0) sOvWave = property_get_bool("persist.gammaos.nano.overlay.wave", true) ? 1 : 0;
            const bool mpWavesVis = mpWavesShown();
            // Minima has no glass and leaves the scrim alone: the wave (21 MB, a third of a second to load)
            // is for a screen that is drawn in the XMB's look over it, as at the home below.
            const bool covered = property_get_bool("persist.gammaos.nano.raise.small_set", true) &&
                    waverules::minimaCovers(overlayNoWave(), ndsPlayerActive(), clockUp,
                                            minimaXmbModal(/*oskOnSecondary=*/false), glassScreen);
            if (covered) ps3::layoutComputeNative(mWidth, mHeight);   // as with the wave drawn
            else if (overlayraise::scrimWave(sOvWave != 0, mpWavesVis, bmapOverAppOnly() || mPromptStandalone)) {
                ps3::layoutComputeNative(mWidth, mHeight);
                lookStillScene();
                ps3bg::render(mWidth, mHeight, mFrameDt, sDrmRotMat,
                              nanoTargetTurned(), /*compositeToScreen=*/mpWavesVis);
            }
        }
        // Loaded for one of those screens, or by Minima's own page later in the last frame: frozen from here on,
        // as overlayGpuUnpark does it (no change once it is).
        if (ps3bg::ready()) ps3bg::setScrimWaveFreeze(true);
        // Standard chrome blend (separate-alpha in overlay so opaque white chrome
        // reaches framebuffer alpha 1 and the live app cannot bleed through it).
        setUiBlend();
    } else {
        // Background effect on primary AHB, but where nobody sees it (above).
        if (minimaCovers || ndsCovers) ps3::layoutComputeNative(mWidth, mHeight);   // as with the wave drawn
        else if (!esdePureHome && !setupBlankDual)
            renderEffect();
        // Decouple the glass icons from the wave WALLPAPER. The glass-icon shader
        // refracts the PS3 wave's offscreen work-texture (ps3bg::workTex), but
        // renderEffect only produces that texture for the wave effect (22). With
        // ANY other wallpaper (the default is even effect 21) the work-texture is
        // never created, and the glass icons - gated on workTex()!=0 - silently
        // vanish. Keep the wave work-texture updated OFFSCREEN every frame (no draw
        // to screen) whenever the PS3 chrome is active but the wave is not the
        // visible wallpaper, so the glass icons always render regardless of the
        // wallpaper the user picked.
        // Skip the offscreen wave work-texture (only feeds glass-icon refraction,
        // which the Now-Playing screen does not use) while a full-screen visualizer
        // (Canyon or Globe) fully covers.
        bool visCovers = mMpActive && ((mMpVis == 1 && mMpCanyonAlpha >= 0.999f) ||
                                       (mMpVis == 2 && mMpGlobeAlpha >= 0.999f));
        // The full-screen video player paints an opaque black backdrop over the whole
        // screen for the entire time it is up (enter fade, playback and leave fade), so
        // the home wallpaper/wave behind it is never visible. Skip the wave work-texture
        // render whenever the video player covers (it does not use glass-icon refraction).
        if (mVidActive || mVidEnterT > 0.001f) visCovers = true;
        // The music player's XMB Waves visualizer (vis 0) IS the wave morph, so it
        // must show the wave regardless of the home wallpaper. When it is active and
        // the wallpaper is not already the wave, composite the (morphing) wave to the
        // screen over the rendered wallpaper; otherwise keep the wave OFFSCREEN only
        // (it just feeds glass-icon refraction).
        const bool mpWavesVis = mpWavesShown();
        if (mPs3Xmb && mCurrentEffect != 22 && !visCovers && !setupBlankDual && !minimaCovers && !ndsCovers) {
            ps3::layoutComputeNative(mWidth, mHeight);
            if (!esdePureHome || mpWavesVis) {
                lookStillScene();   // a look without the wave: this in its place
                ps3bg::render(mWidth, mHeight, mFrameDt, sDrmRotMat,
                              nanoTargetTurned(), /*compositeToScreen=*/mpWavesVis);
            }
        }
    }

    // Dual-screen (RG DS): the nano OSK belongs on the BOTTOM touch panel, not the untouchable TOP one, in
    // EVERY state that draws it (setup wizard, over-app, home). Compute the routing ONCE and gate all three
    // primary (top) draws with it; the secondary (bottom) passes draw the OSK when this is true, so it is
    // never drawn on both panels. mPs3Xmb covers the XMB and DSi themes; a single-panel device has no
    // secondary target so this stays false and the OSK still draws on the only (primary) panel.
    // During the dual-screen SetupWizard the secondary panel is fully released (drawn black, no
    // overlays), so the OSK/IME must render on the PRIMARY instead of the (now blank) bottom panel -
    // otherwise Wi-Fi password / System Name entry would have no visible keyboard. Force it onto the
    // primary for the whole of setup.
    // Not in Dual Screen mode (dualfocus48): the secondary surface there is the second screen's UI
    // surface, which the keyboard shares with the menu (it is swapped in as mSurface while the UI is on
    // the panel), so the keyboard draws in the main pass on whichever screen the UI is on. Counting it
    // as the DSi bottom screen left the keyboard drawn nowhere.
    const bool oskOnSecondary = mPs3Xmb && !setupBlankDual && !mDualPanel &&
        (sAhbTargetSecondary.glFbo != 0 || !mSecondaryEglSurfaces.empty());
    mOskOnSecondary = oskOnSecondary;   // the touch dispatch keeps oskTouchFrame for it

    if (mSetupWizardActive) {
        // The setup follows the screen as the home does. On Android the loop's followDisplay0 moves it
        // (every state); where the platform holds the output (Linux: the session's named output and
        // the monitor's held mode, the MonitorModes seam) that is this tick, which did not run here,
        // so a monitor plugged in or out during setup left it on the old screen.
        monitorOutputTick();
        renderSetupWizard();
        if (!oskOnSecondary) renderOsk();   // dual-screen: keyboard on the bottom (secondary pass)
    } else if (mPromptStandalone) {
        // A Nano pop-up alone over a live app (NanoMenuPrompt.cpp): drawn last, below.
        setUiBlend();
    } else if (bmapOverAppOnly()) {
        // The button map alone over a live app (qs_summon=3): no Quick Menu behind it. Its edit mode's
        // keyboard over it (wiibmap53), as the other branches draw the keyboard after the map.
        setUiBlend();
        renderButtonMap();
        if (!oskOnSecondary) renderOsk();
    } else if (mPs3Xmb && mOskOverApp) {
        // OSK-only over a live app (an app requested text entry; see overlayOskPoll).
        // The app shows through the translucent overlay layer undimmed, so the page
        // stays readable; just the keyboard is drawn, no Quick Menu behind it. The
        // keyboard moves to the bottom panel on dual-screen.
        setUiBlend();
        if (!oskOnSecondary) renderOsk();   // dual-screen: keyboard on the bottom (secondary pass)
    } else if (mPs3Xmb) {
        externalDisplayTick();   // every theme: the DSi and Minima homes skip renderPs3Xmb
        extPadsTick();           // External Controllers: lights, answers, list (same reason)
        musicWriterTick();       // the music library and playlists: what became of a save (same reason)
        videoPosterTick(true);   // the video rows' posters
        mEsdeUnderMoves = true;  // until the ES-DE home below says otherwise
        // PS3 XMB layout (NanoMenuPS3Menu.cpp). renderPs3Xmb() draws the Wi-Fi /
        // Bluetooth sub-screens itself when mMenuState is MENU_WIFI / MENU_BT.
        // The DSi System Menu theme (persist.gammaos.nano.ndstheme) swaps the home
        // render for the DSi launcher carousel; the whole overlay / OSK / launch-fade
        // tail below is shared.
        // DSi home background ambiance: loop while the carousel home is up (not during
        // a media player, or the in-game scrim overlay); stopped otherwise.
        // Also silence the home BGM the instant a launch begins (the home launch fade, or an
        // overlay launch) so it does not bleed into the game/app (user: stop the bgm when we
        // launch into overlay mode). The in-game overlay case is already covered by the
        // mOverlayWallpaper clause above.
        // app_launched is the LIVE "a nano app is running" signal; mOverlayWallpaper is only
        // re-evaluated on overlay show, so after a launch FROM the overlay it stays stale-true
        // and the ambiance would keep playing over the game. Gate on app_launched directly.
        ndsAmbianceTick(mNdsTheme && !ndsPlayerActive()
                        && !(mOverlayMode && !mOverlayWallpaper)
                        && mLaunchFadeStart == 0 && !mOverlayLaunchPending
                        && !property_get_bool("sys.gammaos.nano.app_launched", false)
                        // Theme Settings > Menu Music (DSi only). Off -> wantOnHome
                        // false -> ndsAmbianceTick runs its stop branch, so it tears
                        // down live and restarts when turned back on.
                        && property_get_bool("persist.gammaos.nano.nds.ambiance", true));
        // PS3 XMB theme: hold card0 open through the pre-boot-complete window so nav SFX are audible
        // in the early menu (self-gates to !mNdsTheme; the DSi hold is ndsAmbianceTick above). Runs
        // every frame, so nano owns card0 before the audio HAL can grab it.
        ps3EarlyAudioTick();
        // GammaOS: the PSP Go slide clock (drawPspClock) is normally rendered only by the XMB
        // path. When it is summoned (slide-close, mPspClockOn / the framework's over-app
        // pspclock_summon -> mPspClockStandalone) in a DSi/Minima theme, route the primary render
        // through renderPs3Xmb for the duration of the summon so the clock draws over the theme.
        const bool pspClockActive =
            mPspClockStandalone || mPspClockOn || mPspClockReveal > 0.0f;
        mPspClockThemeBackdrop = false;   // reset each frame; drawPspClockThemeBackdrop() re-sets it below
        mPspClockThemeBackdropLight = false;   // ditto; only the DSi/Minima solid-backdrop branch sets it true
        if ((mNdsTheme || mMinimaTheme) && pspClockActive) {
            // GammaOS: PSP Go slide clock summoned (slide-close) in a non-XMB theme. Render via the
            // XMB path for the summon's duration so drawPspClock (inside renderPs3Xmb, which also
            // fills the wave FBO/workTex + rotation the clock's glass samples) runs; the full-screen
            // clock covers the DSi/Minima menu. Reverts to the theme render the frame the clock
            // finishes retracting (pspClockActive -> false at reveal 0).
            // Gate on the visual theme (mNdsTheme / mMinimaTheme), NOT on !mPs3Xmb: DSi and Minima
            // reuse the XMB home infrastructure, so mPs3Xmb is forced true for them in the theme
            // setup. The old "!mPs3Xmb" test was therefore always false in exactly these themes,
            // leaving this branch dead - the slide-shut summon fell through to the DSi/Minima home
            // render and the menu appeared over the app instead of the clock.
            // Backdrop: renderPs3Xmb draws the XMB wave, which is wrong for the DSi/Minima HOME (Minima
            // is black by default; both honour a custom photo/video wallpaper). Paint the THEME's own
            // home backdrop to screen AND into the clock's work texture first, so the surround and the
            // glass disc show it instead of the wave. Over a live app this no-ops (the captured app is
            // used) - see drawPspClockThemeBackdrop.
            drawPspClockThemeBackdrop();
            renderPs3Xmb();
        } else if (mNdsTheme && ndsPlayerActive()) {
            // A media player is up: show the existing full-screen XMB video / music / photo
            // player on the primary (top) screen (user: "show the XMB ones when actually
            // playing"). The carousel keeps rendering on the secondary (bottom) panel.
            renderPs3Xmb();
        } else if (mNdsTheme) {
            // On a true dual-panel device (RG DS) the DSi TOP screen fills the primary
            // panel and the carousel renders onto the secondary panel via the secondary
            // passes (DRM AHB above / SF EGL below). Detect a live secondary render target.
            // Run the scraper-art lifecycle here (renderPs3Xmb is skipped in this theme):
            // caches the boxart toggle, frees on leaving Game, and uploads async cover /
            // fanart decodes so the DSi tiles + top-screen preview actually get their art.
            scraperArtTick();
            appInfoTick();   // App Information submenu: renderPs3Xmb (which normally ticks it) is
                             // skipped in this theme, so drive the async framework fill here too -
                             // otherwise an app's Information hangs forever on "Loading...".
            extPadsTick();   // External Controllers: the list again (same reason as appInfoTick)
            fbTick();        // File Explorer / folder browser: adopt a directory listing the worker
                             // finished (same reason as appInfoTick - without this the browser is
                             // stuck on "Loading..." forever in the DSi theme).
            gsAutoAddTick(); // ES-DE bulk auto-add: apply matched folders (renderPs3Xmb is skipped
                             // in this theme, so the worker's results must be applied from here too).
            feTick();        // File Explorer: reap a finished copy / move / delete op + its result dialog.
            nsTick();        // Network Shares: follow a mount coming up / going away while the list is open.
            stTick();        // Syncthing: refresh worker + rebuild while a Syncthing screen is open.
            ensureNdsAssets();
            bool ndsDual = !mNdsStack &&
                (sAhbTargetSecondary.glFbo != 0 || !mSecondaryEglSurfaces.empty());
            if (ndsDual) {
                renderNdsTop(0.0f, 0.0f, (float)mWidth, (float)mHeight);
                // Dual-panel: the net wizard + global search + OSK draw on the bottom (secondary pass).
            } else {
                renderNds();
                // Single-panel DSi (no secondary): the Wi-Fi/Bluetooth wizard and global search have
                // no bottom panel to draw on, so paint them here over the carousel (their opaque body
                // covers it) - otherwise the WK_TEXT field never showed and the OSK floated over the
                // bare carousel. The OSK itself draws below on this same panel (oskOnSecondary false).
                if (mPs3WizActive) renderNetWizard();
                if (mGSearchActive) renderGlobalSearch();
            }
        } else if (mMinimaTheme && ndsPlayerActive()) {
            // Minima: media players show the existing full-screen XMB video / music / photo player.
            renderPs3Xmb();
        } else if (mMinimaTheme) {
            // Minima home + its own modals. The option menu / list+slider choosers render as a Minima
            // side panel; confirm/message dialogs as a Minima dialog. Other modals (tz/lang pickers,
            // net wizard, global search, game info / boxart page, photo grid) still use the XMB chrome
            // for now. renderPs3Xmb is skipped for the home, so drive its lifecycle ticks here.
            const bool minSearch    = mGSearchActive;   // SELECT global search: Minima results over the home
            // The OSK renders on the bottom touch panel, so it must NOT force the top to XMB. The
            // brightness/volume slider HUD and the boxart-scraper progress modal are now themed for
            // Minima and render OVER the Minima home, so they must not fall into the XMB fallback
            // either (user 2026-07-30). Remaining unskinned modals (tz/lang pickers, net wizard,
            // photo grid) still use the XMB chrome for now.
            // The net wizard's WK_TEXT (Wi-Fi password / SSID / static-IP) field must stay drawn
            // UNDER the OSK on a single-panel device, where the OSK shares this panel (oskOnSecondary
            // false). Excluding mOskActive outright dropped the wizard for renderMinima(), so the OSK
            // floated over the settings list instead of the password field. On a dual-panel device the
            // OSK is on the bottom (oskOnSecondary true) so the top keeps the old behaviour.
            if (minimaXmbModal(oskOnSecondary)) {
                renderPs3Xmb();
            } else {
                scraperArtTick();
                appInfoTick();
                extPadsTick();
                fbTick();    // File Explorer / folder browser: adopt a finished directory listing
                             // (renderPs3Xmb, which normally ticks this, is skipped for the Minima
                             // home - without it the browser is stuck on "Loading..." forever).
                gsAutoAddTick(); // ES-DE bulk auto-add: apply matched folders (renderPs3Xmb skipped
                                 // in the Minima theme too, so apply the worker's results from here).
                feTick();    // File Explorer: reap a finished copy / move / delete op + its result dialog.
                nsTick();    // Network Shares: follow a mount coming up / going away while the list is open.
                stTick();    // Syncthing: refresh worker + rebuild while a Syncthing screen is open.
                renderMinima();
                if (!renderMinimaModals() && minSearch) renderGlobalSearch();   // Minima-styled results overlay (see renderGlobalSearch)
            }
        } else if (mEsdeTheme && ndsPlayerActive()) {
            // ES-DE: media players fall back to the shared full-screen XMB player.
            renderPs3Xmb();
        } else if (mEsdeTheme) {
            // ES-DE theme engine home (renderEsde). renderPs3Xmb is skipped for the home,
            // so pump the shared per-frame lifecycle ticks here exactly as DSi/Minima do,
            // or App Info / File Explorer / bulk-add would hang on "Loading...". Modals
            // nano has not yet skinned for ES-DE fall back to the shared XMB chrome.
            if (mEsdeMenuActive || mEsdeMenuClosing) {
                // ES-DE start menu: draw the live home first, then the options panel on top.
                esdeDlTick();            // join a finished downloader worker
                scraperArtTick();
                appInfoTick();
                extPadsTick();
                fbTick();
                gsAutoAddTick();
                feTick();
                nsTick();
                mEsdeWantsFastFrame = false;
                renderEsde();
                mEsdeUnderMoves = mEsdeWantsFastFrame;
                renderEsdeMenu();
            } else {
                // The native Quick Menu (power-hold -> openQuickPowerMenu) and any drilled-in XMB
                // submenu live in mPs3Stack and are not skinned for ES-DE, so - like the other
                // unskinned modals above - fall back to the shared XMB chrome to draw them. Without
                // this the quick menu opened but rendered nothing over the ES-DE home.
                const bool esdeNativeMenu = !mPs3Stack.empty();
                // The disc picker has its own ES-DE skin (renderEsdeDiscList), drawn over the home.
                const bool esdeDiscList = dlgIsDiscList() && !esdeNativeMenu && !mPs3OptActive && !mPs3OptClosing
                                          && !mOskActive && !mPs3WizActive && !mGSearchActive;
                // The search view (and its keyboard) is drawn the same whichever list opened it: with the
                // keyboard open and no menu level, the plain modal rule drew the ES-DE home instead of it.
                nanosearchhome::EsdeRoute route;
                route.searchActive = mGSearchActive;
                route.modalOpen = ndsInModal();
                route.keyboardOpen = mOskActive;
                route.wizardOnThisPanel = mPs3WizActive && !oskOnSecondary;
                route.nativeMenuLevel = esdeNativeMenu;
                route.discList = esdeDiscList;
                route.overHome = esdeWindow;
                const bool esdeOtherModal = nanosearchhome::esdeDrawsXmbChrome(route);
                if (esdeOtherModal) {
                    renderPs3Xmb();
                } else {
                    scraperArtTick();
                    appInfoTick();
                    extPadsTick();
                    fbTick();
                    gsAutoAddTick();
                    feTick();
                    nsTick();
                    // renderEsde() plus any active system<->gamelist transition; on a cold boot,
                    // once the boot screen has shown (the first draw loads the theme, a stall).
                    if (!bootScreenDefersHome()) renderEsdeHome();
                    mEsdeUnderMoves = mEsdeWantsFastFrame || mEsdeXsActive;
                    if (esdeDiscList) renderEsdeDiscList();
                    else if (esdeWindow) renderMinimaModals();   // the two others are drawn below, over any theme
                }
            }
        } else {
            renderPs3Xmb();
        }
        // Live controller Test / Calibration screens draw over the menu when open.
        // The HSV colour picker draws here too (after every theme branch) so it is available
        // and looks identical in the XMB, DSi and Minima homes.
        mGlassUniformsSet = false;   // for the glass buttons of these screens: the other looks' homes skip renderPs3Xmb
        // A look without the wave: what their glass and their background take, where nothing drew it above.
        if (mGpTestActive || mGpCalibActive || mGpCaptureActive || mCpActive) lookStillScene();
        if (mGpTestActive) renderGamepadTest();
        else if (mGpCalibActive) renderGamepadCalib();
        else if (mGpCaptureActive) renderGamepadCapture();
        else if (mCpActive) renderColorPicker();
        // A theme or game video stops once the ES-DE home is not drawn (any theme); split across the
        // screens, the panel's pass later in the frame resolves it.
        if (!(mEsdeTheme && esdeSplit())) esdeVideoIdleCheck();
        if (!lookIsXmb() && !ndsPlayerActive()) drawListPlChoosers();
        renderScrapeProgress();   // boxart-scraper progress / result modal, over the XMB
        renderBiosDialog();       // Game Settings > Install Your Own BIOS Files, over any theme
        renderButtonMap();        // the button map (Anbernic + the bottom button), over any theme
        renderEsdeInfo();         // ES-DE game information panel (Game Options > Information)
        renderEsdeViewer();       // ES-DE media viewer (X in a game list), full screen
        esdeBackdropFrameEnd();
        renderPdf();              // a game's manual, opened from the media viewer
        // Dual-screen: the home OSK (search / Wi-Fi password / System Name) draws on the BOTTOM touch
        // panel via the secondary pass (oskOnSecondary hoisted above the setup-wizard branch); a
        // single-panel device draws it here on the only panel.
        if (!oskOnSecondary) renderOsk();
    } else if (mXmbMode) {
        renderXmb();
        // The Settings tree's Gamepad > External Controllers (the PS3 branch above ticks it for its
        // own screens): lights, answers, the list, a settled step, and identify mode off again once
        // the page is left, which renderSettingsTree alone would miss when the tree itself closes.
        extPadsTick();
        if (mMenuState == MENU_WIFI) renderWifiScreen();
        else if (mMenuState == MENU_BT) renderBtScreen();
        else if (mMenuState == MENU_SETTINGS) renderSettingsTree();
        // OSK is drawn last so the password keyboard sits on top of the
        // Wi-Fi / BT overlays (otherwise renderWifiScreen overdraws it).
        renderOsk();
    } else {

    // Responsive scaling: fit to both width and height so the menu
    // looks correct on any aspect ratio (4:3, 16:9, 16:10, 3:2, etc.)
    float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
    if (sf < 0.5f) sf = 0.5f;

    // Font scales
    float titleScale = 4.0f * sf;
    float subScale   = 2.0f * sf;
    float footScale  = 1.5f * sf;

    // Rebuild display items only when state changes (avoids per-frame heap allocs)
    if (mDisplayDirty) rebuildDisplayItems();

    // Storage readiness is polled by the outer loop (threadLoop) every ~0.5s.
    // No per-frame access() here — that syscall was costing ~2us at 60fps which
    // adds up on Cortex-A55 and is visible in perf traces during boot.

    float menuScale = 3.0f * sf;
    int currentSelected = (mMenuState == MENU_APPS) ? mAppSelectedIndex
                        : (mMenuState == MENU_RECENT) ? mRecentSelectedIndex : mSelectedIndex;
    int numItems = (int)mDisplayItems.size();

    // Element heights
    float titleH = FONT_CHAR_H * titleScale;
    float subH   = FONT_CHAR_H * subScale;
    float itemH  = FONT_CHAR_H * menuScale;
    float footH  = FONT_CHAR_H * footScale;

    // Gaps
    float gap1 = 10.0f * sf;   // title -> subtitle
    float gap2 = 20.0f * sf;   // subtitle -> separator
    float sepH = 2.0f * sf;
    float gap3 = 30.0f * sf;   // separator -> menu
    float itemSpacing = 12.0f * sf;

    // Place heading using the main menu's item count (7) so the title,
    // subtitle, separator, and footer stay at identical positions regardless
    // of which menu state is active.
    int layoutItems = 8; // main menu item count — used as the reference layout
    float menuContentH = titleH + gap1 + subH + gap2 + sepH + gap3
                        + layoutItems * itemH + (layoutItems - 1) * itemSpacing;
    float startY = (mHeight - menuContentH) / 6.0f;
    if (startY < 10.0f) startY = 10.0f;

    // Title
    const char* titleTr = trDyn(mTitle.c_str());
    float titleW = measureText(titleTr, titleScale);
    float titleX = (mWidth - titleW) / 2.0f;
    float titleY = startY;
    drawText(titleTr, titleX, titleY, titleScale,
             0.0f, 0.85f, 1.0f, 1.0f);

    // Subtitle
    float subW = measureText(mSubtitle.c_str(), subScale);
    float subX = (mWidth - subW) / 2.0f;
    float subY = titleY + titleH + gap1;
    drawText(mSubtitle.c_str(), subX, subY, subScale,
             0.5f, 0.5f, 0.6f, 1.0f);

    // Separator
    float sepY = subY + subH + gap2;
    drawQuad(mWidth * 0.1f, sepY, mWidth * 0.8f, sepH, 0.3f, 0.3f, 0.4f, 1.0f);

    // Menu items
    float menuStartY = sepY + sepH + gap3;
    float menuX = mWidth * 0.15f;

    // Available text width for menu items (from menuX to 85% of screen)
    float maxTextW = mWidth * 0.85f - menuX;
    float charW = FONT_CHAR_W * menuScale;

    // Calculate how many items fit on screen (between menu start and footer)
    float footY = mHeight - footH - startY;
    float availableH = footY - menuStartY - 10.0f * sf;
    int maxVisibleItems = (int)(availableH / (itemH + itemSpacing));
    if (maxVisibleItems < 1) maxVisibleItems = 1;

    // Vertical scrolling for submenus with more items than fit
    if (mMenuState != MENU_MAIN && numItems > maxVisibleItems) {
        // Ensure selected item is visible
        if (currentSelected < mMenuScrollTop) {
            mMenuScrollTop = currentSelected;
        } else if (currentSelected >= mMenuScrollTop + maxVisibleItems) {
            mMenuScrollTop = currentSelected - maxVisibleItems + 1;
        }
        // Clamp
        if (mMenuScrollTop > numItems - maxVisibleItems) {
            mMenuScrollTop = numItems - maxVisibleItems;
        }
        if (mMenuScrollTop < 0) mMenuScrollTop = 0;
    } else {
        mMenuScrollTop = 0;
    }

    int renderEnd = (mMenuState != MENU_MAIN && numItems > maxVisibleItems)
                  ? mMenuScrollTop + maxVisibleItems : numItems;
    if (renderEnd > numItems) renderEnd = numItems;

    for (int i = mMenuScrollTop; i < renderEnd; i++) {
        float itemY = menuStartY + (i - mMenuScrollTop) * (itemH + itemSpacing);
        bool selected = (i == currentSelected);

        // Grey out "Recently Played" and "Applications" in main menu when storage isn't ready
        bool greyed = (mMenuState == MENU_MAIN && !mStorageReady
                       && (mDisplayItems[i] == "Recently Played"
                           || mDisplayItems[i] == "Applications"));

        if (selected && !greyed) {
            drawQuad(mWidth * 0.10f, itemY - 4.0f * sf,
                     mWidth * 0.80f, itemH + 8.0f * sf,
                     0.0f, 0.35f, 0.6f, 0.8f);
        }
        const char* prefix = (selected && !greyed) ? "> " : "  ";
        float r, g, b;
        if (greyed) {
            r = 0.35f; g = 0.35f; b = 0.4f; // dimmed
        } else if (selected) {
            r = 1.0f; g = 1.0f; b = 1.0f;
        } else {
            r = 0.7f; g = 0.7f; b = 0.75f;
        }

        // Draw prefix at fixed position
        float prefixW = 2 * charW; // "> " or "  " is always 2 chars
        drawText(prefix, menuX, itemY, menuScale, r, g, b, 1.0f);

        // Content area: from after prefix to end of blue selection bar
        float contentLeft = menuX + prefixW;
        float contentRight = mWidth * 0.90f; // right edge of selection bar
        float contentW = contentRight - contentLeft;
        float textW = measureText(mDisplayItems[i].c_str(), menuScale);

        // Horizontal scroll for selected items that overflow (Recently Played)
        float drawX = contentLeft;
        bool scrolling = false;
        if (selected && !greyed
            && (mMenuState == MENU_RECENT || mMenuState == MENU_APPS)
            && textW > contentW
            && ((mMenuState == MENU_RECENT && i < (int)mRecentEntries.size())
                || (mMenuState == MENU_APPS && i < (int)mAppEntries.size()))) {
            scrolling = true;
            // Reset scroll when selection changes
            if (mLastScrolledIdx != i) {
                mLastScrolledIdx = i;
                mScrollOffset = 0.0f;
                mScrollDir = 1;
                mScrollPause = 60; // pause ~1s at start before scrolling
            }
            float overflow = textW - contentW;
            if (mScrollPause > 0) {
                mScrollPause--;
            } else {
                mScrollOffset += mScrollDir * 1.5f * sf; // scroll speed
                if (mScrollOffset >= overflow) {
                    mScrollOffset = overflow;
                    mScrollDir = -1;
                    mScrollPause = 60;
                } else if (mScrollOffset <= 0.0f) {
                    mScrollOffset = 0.0f;
                    mScrollDir = 1;
                    mScrollPause = 60;
                }
            }
            drawX = contentLeft - mScrollOffset;
        }

        // Scissor clip: all game entries in MENU_RECENT clip at the bar's right edge.
        // Selected items clip at both left and right (for scroll), unselected only right.
        bool needsClip = scrolling
            || ((mMenuState == MENU_RECENT && i < (int)mRecentEntries.size()
                 && textW > contentW)
                || (mMenuState == MENU_APPS && i < (int)mAppEntries.size()
                    && textW > contentW));
        if (needsClip) {
            glEnable(GL_SCISSOR_TEST);
            // Scissor is applied in FBO pixel coords AFTER the vertex
            // shader's rotation, so the logical-landscape band must be mapped
            // through the COMPOSED sDrmRotMat (rotation AND flips - the old
            // rotation-only switch here mirrored the band on flipped panels).
            // RK3576 (1080x1920 portrait, 270 install + drm_flip_v=1) is the
            // device that surfaced both halves of this.
            scissorLogicalRect(contentLeft, 0.0f, contentW, (float)mHeight);
        }
        drawText(mDisplayItems[i].c_str(), drawX, itemY, menuScale,
                 r, g, b, 1.0f);
        if (needsClip) {
            glDisable(GL_SCISSOR_TEST);
        }
    }

    // Footer (footY already computed above for scroll calculations)
    footScale *= rowfit::shrinkLine(mWidth, measureText(mFooter.c_str(), footScale));
    float footW = measureText(mFooter.c_str(), footScale);
    float footX = (mWidth - footW) / 2.0f;
    drawText(mFooter.c_str(), footX, footY, footScale, 0.4f, 0.4f, 0.5f, 1.0f);

    } // end !mXmbMode text menu

    // Brightness bar overlay (a session step over the shown menu sets it first, parity-08)
    hudShownTick();
    renderBrightnessBar();
    renderVolumeBar();
    // GammaOS Nano: launch-busy toast (centred). Drawn before the top
    // HUD so the dim black backplate doesn't fight with battery/QR
    // icons, but after volume/brightness so those still appear on top.
    renderLaunchBusyToast();

    // Top-bar HUD (battery / network / quick resume) is suppressed while
    // the user is inside a Settings sub-screen so the full row is available
    // for the toggle + device list without overlap or duplication.
    bool inSettingsModal = (mMenuState == MENU_WIFI || mMenuState == MENU_BT
                            || mMenuState == MENU_SETTINGS
                            || mSetupWizardActive);

    // Battery + Network indicators (XMB only; mirrors the Quick Resume HUD
    // on the opposite side). Text-menu mode keeps its minimal top-bar free
    // so the classic boot layout isn't visually disturbed.
    if ((mXmbMode || mPs3Xmb) && !inSettingsModal) {
        pollBattery();
        // In the PS3 XMB layout the battery percentage and Wi-Fi/Bluetooth icons
        // live inside the clock bar (drawPs3Clock), so skip the legacy top-left
        // battery + network HUD entirely there (it would double up the battery).
        if (!mPs3Xmb) {
            float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
            if (sf < 0.5f) sf = 0.5f;
            float pad = 15.0f * sf;
            float textScale = 1.5f * sf;
            float rowY = pad;
            // Match the height that renderBatteryIndicator uses internally
            // so network icons sit on the same baseline.
            float rowH = fmaxf(18.0f * sf, FONT_CHAR_H * textScale);
            float batteryRightX = renderBatteryIndicator();
            renderNetworkIndicators(batteryRightX, rowY, rowH, sf, textScale);
        }
    }

    // Quick Resume indicator (top-right corner). Hidden in the PS3 XMB layout
    // where the clock occupies that corner, and where the platform has no Quick Resume
    // (CU-ROWS: its R1 toggle is off there too; mRowCaps is cached, no call per frame).
    if (!inSettingsModal && !mPs3Xmb && menurows::quickResumeSwitchShown(mRowCaps)) {
        float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
        if (sf < 0.5f) sf = 0.5f;
        float qrScale = 1.5f * sf;
        float dotSize = 10.0f * sf;
        float pad = 15.0f * sf;
        const char* qrLabel = trDyn("Quick Resume");
        float qrLabelW = measureText(qrLabel, qrScale);
        float qrX = mWidth - qrLabelW - pad;
        float dotX = qrX + qrLabelW / 2.0f - dotSize / 2.0f;
        float dotY = pad;
        float labelY = dotY + dotSize + 5.0f * sf;
        if (mQuickResumeEnabled) {
            drawQuad(dotX, dotY, dotSize, dotSize, 0.0f, 0.85f, 0.0f, 1.0f);
            drawText(qrLabel, qrX, labelY, qrScale,
                     0.4f, 0.7f, 0.4f, 0.8f);
        } else {
            drawQuad(dotX, dotY, dotSize, dotSize, 0.85f, 0.0f, 0.0f, 1.0f);
            drawText(qrLabel, qrX, labelY, qrScale,
                     0.5f, 0.35f, 0.35f, 0.6f);
        }
    }
    renderBootScreen();   // a cold boot: over everything until the home can draw
    renderDockNotice();   // a dock notice (NanoMenuMtp.cpp): until it is closed or no longer true
    renderBanner();       // an app's toast or a Nano notice (NanoMenuPrompt.cpp), under a pop-up
    renderPrompt();       // a Nano pop-up (NanoMenuPrompt.cpp): over everything
    if (mPspClockOn || mPspClockReveal > 0.0f) pspClockTouchZones();   // over the modals drawn after the clock
    mTouch.endFrame();    // the zones this frame drew answer touches from now on
    {   // a pressed on-screen button lights up as the finger lands
        TouchRect pr; float pa = 0.0f;
        if (mTouch.pressShown((int64_t)uptimeMillis(), pr, pa)) drawQuad(pr.x, pr.y, pr.w, pr.h, 1.0f, 1.0f, 1.0f, 0.28f * pa);
    }

    // Mouse cursor overlay: drawn last (over the XMB, dialogs, OSK and scrims) while blend is
    // still enabled and before the screenshot capture, so it sits on top of everything and is
    // captured in the sys.gammaos.nano.shot PPM. Self-hides after a few idle seconds.
    drawPointerCursor();
    touchVizFrame();   // Show Touches / Pointer Location last, above every menu (parity-13)

    glDisable(GL_BLEND);

    // Debug frame capture (no-op unless sys.gammaos.nano.shot is set).
    maybeNanoScreenshot();

    // sys.gammaos.nano.show_overlay was read FIVE times below (three secondary-
    // setup gates, the secondary show/hide toggle, the secondary render gate),
    // i.e. five property lookups per frame in overlay mode for one flag that
    // cannot change midway through a frame anyway. Read it once instead.
    //
    // The guard keeps the DRM-direct home at ZERO lookups, which is what it had:
    // the three setup gates live on the !sDrmActive (SurfaceFlinger) branch and
    // never run there, and the other two short-circuit on mOverlayMode. So the
    // read is skipped in exactly the case where no consumer would have reached it,
    // and every consumer still sees the value it saw before, refreshed each frame.
    const bool showOverlayProp = (mOverlayMode || !sDrmActive) &&
            property_get_bool("sys.gammaos.nano.show_overlay", false);

    // GammaOS: DRM direct rendering path.
    // - Zero-copy: GPU rendered straight into the scanout FBO; just page flip.
    // - Fallback: glReadPixels → CPU copy to dumb buffer → page flip.
    // Either way, skip eglSwapBuffers (it blocks when HWC doesn't consume buffers).
    if (sDrmActive && !uiOnSecondScreen) {
        if (sDrmZeroCopy) {
            // XMB ring path: triple-buffer mechanism.
            // Decouples glFinish (GPU wait, ~11 ms on RK3576 1080x1920) from
            // the CPU-side blit+flip (~10 ms) by presenting a slot whose GPU
            // work is ~2 iterations old -- its fence is already signaled so
            // the per-slot AHB_lock returns fast, and we don't block the
            // render thread on the current slot's in-flight GPU work. Gated
            // on persist.gammaos.nano.triple_buffer (same prop as QR). Resolved
            // once per process since the prop + slot availability don't change
            // at runtime.
            static int sXmbRingEnabled = -1;
            bool shown = false;   // this picture is on the screen already (the first one, NanoDrmRing.h)
            if (sXmbRingEnabled < 0) {
                char prop[PROPERTY_VALUE_MAX] = {};
                property_get("persist.gammaos.nano.triple_buffer", prop, "1");
                const bool flagOn = (prop[0] == '1');
                bool slotsOk = (sEglCreateSyncKHR != nullptr) &&
                               (sRingEglDpy != EGL_NO_DISPLAY);
                if (sDrmRingPending) {
                    drmFrameEnd(mDisplay, mSurface);   // slot 0, as without a ring
                    shown = true;
                    slotsOk = flagOn && slotsOk && drmFinishRing(sRingEglDpy);
                    ALOGI("the first picture is with the screen, before the ring's other buffers");
                }
                for (int i = 0; i < AHB_RING_DEPTH && slotsOk; i++) {
                    if (sAhbRingPrimary[i].glFbo == 0) slotsOk = false;
                }
                sXmbRingEnabled = (flagOn && slotsOk) ? 1 : 0;
                if (sXmbRingEnabled) {
                    const drmring::Start at = drmring::start(shown);
                    sRingRenderIdx = at.render;
                    sRingPresentIdx = at.present;
                    sRingPrimedCount = at.primed;
                }
                ALOGW("NanoMenu XMB ring %s (flag=%d slotsOk=%d)",
                      sXmbRingEnabled ? "ENABLED" : "disabled",
                      flagOn ? 1 : 0, slotsOk ? 1 : 0);
            }

            if (shown) {
                // nothing left to do for it
            } else if (sXmbRingEnabled) {
                const int renderIdxNow = sRingRenderIdx;
                // Unbind the AHB FBO and insert a native fence. This implicit
                // flush kicks the GPU without waiting -- the fence will signal
                // when all commands issued for this slot complete.
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                if (sAhbRingSyncPrimary[renderIdxNow] != EGL_NO_SYNC_KHR
                        && sEglDestroySyncKHR) {
                    sEglDestroySyncKHR(sRingEglDpy,
                            sAhbRingSyncPrimary[renderIdxNow]);
                }
                drmResolveTurnedTargets(renderIdxNow);   // turned panel: scratch -> scanout AHB, covered by this fence
                sAhbRingSyncPrimary[renderIdxNow] = sEglCreateSyncKHR(
                        sRingEglDpy, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
                if (sAhbRingSyncPrimary[renderIdxNow] == EGL_NO_SYNC_KHR) {
                    // Fence creation failed -- explicit flush so downstream
                    // drmFlipRingSlot's glFinish fallback observes our work.
                    glFlush();
                }
                // Advance render cursor BEFORE present so the macro
                // sAhbTarget resolves to the next slot on the next render()
                // call. Present uses presentIdx which lags by 2 (ring depth
                // minus 1), reading an older slot whose fence is signaled.
                sRingRenderIdx = (renderIdxNow + 1) % AHB_RING_DEPTH;
                // Threshold = 2 (not depth-1) keeps present-lag at 2 regardless of
// ring depth. With depth N and lag L, slot M is rendered at iter M
// and re-rendered at iter M+N, but display still owns it through
// iter M+L+1. Race-free requires L <= N-2. With depth 4 and L=2
// (this threshold), we have 1 slot of headroom = no GL/scanout
// races on the DRM PRIME path.
if (sRingPrimedCount >= 2) {
                    const int presentIdxNow = sRingPresentIdx;
                    drmFlipRingSlot(presentIdxNow, setupSkipSecondary);
                    sRingPresentIdx =
                            (presentIdxNow + 1) % AHB_RING_DEPTH;
                } else {
                    sRingPrimedCount++;
                }
            } else {
                drmFrameEnd(mDisplay, mSurface);   // a turned panel's copy, glFinish, slot 0's flip
            }
        } else {
            drmPushFrame(mWidth, mHeight);
        }

        // GammaOS: Vsync lock for DRM-direct XMB rendering.
        //
        // Without an explicit DRM_IOCTL_WAIT_VBLANK here the loop runs as
        // fast as drmFlipAll can complete, which on Mali G52 is ~8-11 ms
        // per frame. Every second call to drmModePageFlip can return
        // -EBUSY (previous flip pending), which falls through to the
        // blocking drmModeSetCrtc in drmFlipAll's fallback path and
        // produces irregular pacing. Baseline measurement (2026-04-13)
        // showed XMB at 46-48 fps in DRM-direct mode, with frame times
        // oscillating 8-35 ms.
        //
        // Relative-vblank sequence=1 blocks until the panel has
        // completed one vblank, matching the QR loop's pacing at
        // line ~6822 of this file and giving us a stable 60 fps lock
        // as long as the per-frame work fits inside 16.67 ms.
        // Render-loop sync. Two paths:
        //
        // - Working vblank (default): DRM_IOCTL_WAIT_VBLANK with relative
        //   sequence=1 blocks until the next panel vblank. Cheap (one
        //   ioctl) and ignores cross-CRTC timing on dual-display setups.
        //
        // - Broken vblank (RK3576 DSI command-mode): the kernel's vblank
        //   queue never wakes -> WAIT_VBLANK hits the 3s timeout. The
        //   first slow wait flips sDrmVblankBroken; subsequent iterations
        //   skip the ioctl and pace via drmDrainPageFlipEvents() instead
        //   (which reads the per-flip events those panels DO generate).
        //
        // The whole gate can be disabled at runtime with
        // persist.gammaos.nano.vsync=0 (default 1) -- diagnostic, lets us
        // measure vsync overhead vs other sources of jitter. Read once.
        if (sVsyncEnabled < 0) {
            char vp[PROPERTY_VALUE_MAX] = {};
            property_get("persist.gammaos.nano.vsync", vp, "1");
            sVsyncEnabled = (vp[0] == '0') ? 0 : 1;
            ALOGW("NanoMenu vsync gate %s",
                  sVsyncEnabled ? "ENABLED" : "DISABLED (no WAIT_VBLANK / no event drain)");
        }
        if (sVsyncEnabled) {
            // WAIT_VBLANK is only safe on single-CRTC setups with working
            // vblank. Multi-CRTC setups (RG DS dual DSI) pace via
            // drmDrainPageFlipEvents instead so the sync gate waits for
            // flips on BOTH displays to complete. Broken-vblank panels
            // (RK3576 DSI command-mode) also skip WAIT_VBLANK.
            if (sDrmFd >= 0 && !sDrmDisplays.empty() &&
                !sDrmVblankBroken && sDrmDisplays.size() <= 1) {
                drmWaitPrimaryVblank();
            }
            // Drain pending events. No-op when no events were requested
            // (single-display + working vblank). Sync gate for broken-vblank
            // and multi-display setups.
            drmDrainPageFlipEvents();
        } else {
            // Vsync disabled: still cap the render rate at 60 fps so we
            // can compare CPU/pacing fairly. Tearing is expected.
            drmPaceWithoutVsync();
        }

        // GammaOS: drmStop() is no longer called from here.
        //
        // The previous behaviour was "after 30 frames post
        // boot_completed, unconditionally switch the XMB pipeline from
        // DRM-direct to HWC". The intent was to hand displays to
        // SurfaceFlinger so a launched app could present. But the
        // transition happened whether or not the user was actually
        // about to launch an app, which meant the XMB itself ran in
        // HWC for the rest of the session -- with the extra latency
        // of eglSwapBuffers paced by HWC's compositor tick.
        //
        // For idle XMB (no app in flight) we get better and more
        // predictable pacing by staying in DRM-direct mode:
        //   - Our render thread directly controls page flips via
        //     drmModePageFlip + DRM_IOCTL_WAIT_VBLANK above.
        //   - No SurfaceFlinger compositor tick in the critical path.
        //   - No BLASTBufferQueue buffer starvation under load.
        //
        // drmStop() + setupSecondaryEglSurfaces() now run exactly
        // once, immediately after the main XMB loop exits (see the
        // post-loop section further down, gated on
        // mExitRequested). That way SurfaceFlinger is given the
        // displays at the moment we are about to launch an Android
        // app, which matches the original intent without paying the
        // DRM->HWC transition cost for XMB browsing.
    } else {
        // Overlay WALLPAPER/launcher mode (no app behind us): present exactly like
        // the non-overlay home. PS3 text / glow / anti-aliased edges and bright
        // wallpaper pixels draw with framebuffer alpha < 1 (the wallpaper effect uses
        // GL_SRC_ALPHA blending), and on this HWC SurfaceFlinger blends whatever is
        // behind through those holes - so a just-exited app bleeds through bright
        // wallpaper areas for a moment. Force the framebuffer fully OPAQUE (alpha = 1)
        // with an alpha-only masked clear (RGB untouched, so it is visually identical)
        // before presenting: the layer then occludes everything and SF composites it
        // like the opaque home layer and can drop the now-occluded app (perf + memory).
        // Scrim mode (a live app behind us) is deliberately left translucent so the
        // dimmed app keeps showing through. The surface never changes between the two,
        // so the switch is seamless and the overlay stays warm/instant.
        if ((mOverlayMode && mOverlayWallpaper) || mUiOnPanel) {   // the panel's surface is translucent too
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        }
        overlayInjectGpuStall();   // test only: a "GPU lock" before the swap (PLAN.md section 5)
        // The overlay's frames go out through its layer (platform/seams/OverlayLayer.h: Android's is
        // this same eglSwapBuffers; Linux's sends the frame to the plane hook, CU-OVERLAY-SEAM).
        // The UI on a second screen the platform lights itself goes out through that screen (Linux's
        // flip on its own CRTC, CU-DUAL-12), in the overlay as at the home.
        if (nanoseam::secondscreen::present(mDisplay, mSurface)) {}
        else if (mOverlayMode) nanoseam::overlaylayer::present(mDisplay, mSurface);
        else eglSwapBuffers(mDisplay, mSurface);
        if (mOverlayMode && mOverlayShown && mHb) {
            nanorescue::gpuEnd(mHb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC), true);
            nanorescue::setState(mHb, nanorescue::OverlayState::Shown);
        }
        // The raise's latency, summon to its first frame queued (PLAN.md section 3.2).
        if (mOverlayMode && mOverlayShown && !mRaiseFirstFrameLogged && mRaiseStartMs > 0) {
            mRaiseFirstFrameLogged = true;
            ALOGI("overlay: first frame %lld ms after the raise began (suspended=%d)",
                  (long long)(uptimeMillis() - mRaiseStartMs),
                  mGameHold.holds(overlaypause::kReasonMenu) ? 1 : 0);
            // Where that time went. What comes after it is the layer's: on Linux its "shown" line says how
            // long the frame's GPU work and the game's hook took.
            const OverlayFaults faults = overlayThreadFaults();
            ALOGI("overlay: raise: menu %s; lists %lld ms, menu %lld ms, wave %lld ms, rows %lld ms, the rest and "
                  "the first frame %lld ms; page faults: %ld brought back, %ld others",
                  mRaiseFound, (long long)mRaiseReadMs, (long long)mRaiseMenuMs, (long long)mRaiseWaveMs,
                  (long long)mRaiseRowsMs,
                  (long long)(uptimeMillis() - mRaiseStartMs - mRaiseReadMs - mRaiseMenuMs - mRaiseWaveMs - mRaiseRowsMs),
                  faults.major - mRaiseFaults.major, faults.minor - mRaiseFaults.minor);
        }
        // A2: deferred overlay show. overlayShow() does NOT t.show() the layer;
        // it sets mOverlayPendingShow so the FIRST composited frame is already the
        // faded-out (reveal~0) entrance frame. Now that that frame is on screen,
        // reveal the layer - so the XMB animates IN instead of flashing the full
        // (stale-buffer) chrome for one frame.
        // Not while a touch-only menu waits for the second screen over a swap (review52b): it stays pending,
        // and shows once touch-only ends there or goes nowhere once the UI is on the second screen again.
        if (mOverlayMode && mOverlayPendingShow && !touchOnlySecondPending()) {
            // Dual screen over a game: the UI is on the panel and the monitor shows the game alone.
            if (!mUiOnPanel || mOverlayWallpaper) {
                nanoseam::overlaylayer::show();   // the overlay layer seam (CU-OVERLAY-SEAM)
                mMonitorLayerShown = true;
            }
            mOverlayPendingShow = false;
        }
        if (!mUiOnPanel && !panelUiRaw(nullptr)) mMonitorFresh = true;   // dual screen: a frame of the home, no menu
        // Restart path (returning from game): readyToRun() saw boot
        // already complete and skipped DRM splash, so the drmStop()
        // branch above never runs. Set up secondary EGL surfaces here
        // on the first EGL swap so the wallpaper renders on the
        // secondary display in restart sessions too. The sFirstFrame
        // static at the top of render() is consumed on the first call,
        // so we track the setup state via the vector's emptiness
        // instead — gives exactly-once semantics without relying on
        // a flag that got reset four function-screens above.
        // Overlay mode is normally a single translucent layer over the running app on the
        // primary (no secondary). EXCEPTION: the DSi theme's OPAQUE post-game launcher
        // (overlay_home Quick Resume: the app is dead, mOverlayWallpaper=true) is a full home,
        // so it must present the bottom (carousel) screen too. Set the secondary up there; the
        // visibility toggle below hides it again if the overlay later goes translucent.
        // Gate on the REQUESTED stack mode, NOT the computed mNdsStack: in a fresh overlay
        // process (returning to the DSi home after an app exit that dropped us to SF) no
        // secondary has been seen yet, so mNdsHadSecondary is false and mNdsStack (auto) is
        // true - and !mNdsStack would then always skip the setup, so mNdsStack never clears
        // (deadlock: single-screen forever, the bottom panel stays black). Attempting the
        // setup is a no-op on a genuine single-screen device (no secondary port -> the vector
        // stays empty), so only a user-FORCED single-screen (mode 1) should skip it.
        // Set up the secondary for ANY displayed DSi overlay - the post-game launcher AND the
        // in-game overlay summoned over a live app (user: the overlay should show on BOTH screens).
        // Gate on show_overlay (overlay displayed) + the requested stack mode, NOT mOverlayWallpaper
        // or the computed mNdsStack (deadlock, see the deleted note). No-op on a genuine 1-panel
        // device (no secondary port). The visibility toggle below hides it again on dismiss.
        const bool ndsOverlayLauncher = mNdsTheme && mNdsStackMode != 1 && showOverlayProp;
        // Dual-screen XMB bottom clock: the nds gate above only sets up the SF secondary in the DSi
        // theme, but the overlay-home also needs a secondary surface in PURE XMB to render the PSP
        // clock on the bottom panel. Gate on show_overlay so it only sets up while the overlay-home
        // is displayed, and on wallpaper mode so it is NOT set up over a live app (the clock is a
        // wallpaper-only feature; over an app the app/dual-stack owns the bottom panel). No-op on a
        // genuine 1-panel device (no secondary port).
        const bool xmbBottomClockLauncher = mPs3BottomClock && !mNdsTheme && mOverlayWallpaper && showOverlayProp;
        // Minima needs its own SF secondary surface while the overlay-home is displayed, so the
        // bottom panel shows the Minima category+boxart view (renderMinimaSecondary) in overlay mode
        // and after returning from an app, instead of the PS3 wave.
        const bool minimaOverlayLauncher = mMinimaTheme && showOverlayProp;
        if (mSecondaryEglSurfaces.empty()
                && (!mOverlayMode || ndsOverlayLauncher || xmbBottomClockLauncher || minimaOverlayLauncher)) {
            setupSecondaryEglSurfaces();
        }
    }

    // DSi overlay bottom panel: present the secondary (carousel) whenever the overlay is
    // DISPLAYED (show_overlay=1) - both the post-game launcher AND the in-game overlay summoned
    // over a live app, so the DSi menu shows on BOTH screens (user request). It is hidden the
    // instant the overlay is dismissed (show_overlay=0, also forced by overlayHide) so the opaque
    // RGBX surface never covers the running game's bottom screen. Toggle only on change.
    if (mOverlayMode && !mSecondaryWallpaperControls.empty()) {
        // The panels are off for a monitor; beside one, the panel's own app shows unless the UI is there.
        const bool wantShown = showOverlayProp && !panelsOff() && (mPanelApp.empty() || mUiOnPanel);
        if (mDualPanel && wantShown && !mNdsSecondaryShown) {
            mPanelRevealPending = true;   // over this frame's panel pass (dualPanelReveal)
        } else if (wantShown != mNdsSecondaryShown) {
            SurfaceComposerClient::Transaction t;
            for (const auto& sc : mSecondaryWallpaperControls) {
                if (wantShown) t.show(sc); else t.hide(sc);
            }
            t.apply();
            mNdsSecondaryShown = wantShown;
        }
    }
    // Dual-Stack coverage: when a dualstack app forces the carousel's display (port 0) to a TALL
    // logical canvas (e.g. 640x960), the carousel surface - created at the physical mode size
    // (640x480) - covers only the TOP HALF of that canvas, leaving the app visible in the bottom
    // half (user: over a dualstack app "the bottom screen is only half covered"). SF projects the
    // tall canvas back down onto the physical panel, so scaling the carousel LAYER to fill the full
    // logical canvas makes the panel show the whole carousel with no app bleed - and the panel's
    // own down-projection cancels the stretch, so the carousel still reads at its normal size. The
    // scale is a pure function of the display's current logical size vs the created buffer size, so
    // it self-adjusts: identity (1x) on a normal 640x480 canvas, 2x under a 640x960 dualstack canvas,
    // and reverts automatically when dualstack ends. Re-issue the transaction only when the logical
    // height changes; poll cheaply (~every 15 frames) since the tall size only toggles on app changes.
    if (mOverlayMode && !mDualPanel && !mSecondaryWallpaperControls.empty()) {   // no Dual-Stack beside a monitor
        static int sDsCoverCtr = 0;
        if ((sDsCoverCtr++ % 15) == 0) {
            for (size_t i = 0; i < mSecondaryWallpaperControls.size()
                            && i < mSecondaryDisplayTokens.size()
                            && i < mSecondaryCreatedSize.size()
                            && i < mSecondaryAppliedLssH.size(); i++) {
                if (mSecondaryWallpaperControls[i] == nullptr
                        || mSecondaryDisplayTokens[i] == nullptr) continue;
                ui::DisplayState st;
                if (SurfaceComposerClient::getDisplayState(mSecondaryDisplayTokens[i], &st) != NO_ERROR)
                    continue;
                const int lssW = (int)st.layerStackSpaceRect.getWidth();
                const int lssH = (int)st.layerStackSpaceRect.getHeight();
                const int cw = mSecondaryCreatedSize[i].first;
                const int ch = mSecondaryCreatedSize[i].second;
                if (lssW <= 0 || lssH <= 0 || cw <= 0 || ch <= 0) continue;
                const float sx = (float)lssW / (float)cw;
                const float sy = (float)lssH / (float)ch;
                // REASSERT the stretch every tick, not just when lssH changes. A display reconfigure
                // (an app taking display 0 on launch, or a resume from sleep) resets the secondary
                // surface's transform back to identity while its logical size is UNCHANGED; the old
                // skip-if-unchanged then never re-applied, leaving the Control Center squished into the
                // top half of the panel (user: "stretched/squished, like dualstack mode"). setMatrix is a
                // cheap idempotent ~4Hz transaction, so reassert unconditionally and only log on a real move.
                SurfaceComposerClient::Transaction t;
                t.setMatrix(mSecondaryWallpaperControls[i], sx, 0.0f, 0.0f, sy);
                t.apply();
                if (lssH != mSecondaryAppliedLssH[i]) {
                    mSecondaryAppliedLssH[i] = lssH;
                    ALOGI("nano ds-cover: secondary %zu stretch buf %dx%d -> canvas %dx%d (sx=%.2f sy=%.2f)",
                          i, cw, ch, lssW, lssH, sx, sy);
                }
            }
        }
    }

    // Skip the secondary render only while the overlay is DISMISSED (show_overlay=0) so the
    // running game owns its bottom screen; while the overlay is displayed, render the carousel
    // on the secondary (the in-game scrim path in renderNdsCarousel dims the live app behind it).
    const bool ndsSecondaryHidden = mOverlayMode && !showOverlayProp;

    // GammaOS: Render wallpaper to secondary display(s). Switch to each secondary
    // EGL surface, render, swap.
    // Dual screen: the panel's own size for the pass (the RG DS's two panels share one), and nothing
    // while the UI itself is on the panel (the monitor keeps its last frame).
    const int primaryW = mWidth, primaryH = mHeight;
    bool panelZones = false;   // the panel pass below registered touch zones (touchRouteNow)
    // The monitor as the second screen is drawn at half the frame rate while it shows only the backdrop: it
    // is many times the Cube's own panel in pixels, and the frame it keeps between draws is the same
    // (swaproles49, no added per-frame cost beyond the usual arrangement). Every frame while a layer is
    // being revealed over it (mPanelRevealPending) so it never shows a stale one.
    static uint32_t sMonitorSecondFrame = 0;
    const bool skipMonitorSecond = secondIsMonitor() && !mPanelRevealPending && ((sMonitorSecondFrame++ & 1u) != 0);
    for (size_t i = 0; !ndsSecondaryHidden && !setupInstalling && !panelsOff() && !mUiOnPanel && !skipMonitorSecond
                       && !(mDualPanel && !mPanelApp.empty()) && i < mSecondaryEglSurfaces.size(); i++) {
        if (eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[i], mSecondaryEglSurfaces[i], mContext) == EGL_FALSE) {
            ALOGW("NanoMenu: secondary %zu eglMakeCurrent failed: 0x%x", i, eglGetError());
            continue;
        }
        if (mDualPanel && i < mSecondaryCreatedSize.size()) {
            mWidth = mSecondaryCreatedSize[i].first;
            mHeight = mSecondaryCreatedSize[i].second;
        }
        glViewport(0, 0, mWidth, mHeight);
        nanoseam::secondscreen::bind(mSecondaryEglSurfaces[i]);   // Linux: its own buffer (CU-DUAL-9)
        glClearColor(0.0f, 0.0f, 0.0f, nanoSecondaryClearAlpha(mOverlayMode, mOverlayWallpaper));
        glClear(GL_COLOR_BUFFER_BIT);
        setUiBlend();   // the primary pass can end with blending off: text would draw as blocks
        mRenderingPanel = 1;   // secondary/bottom panel: pick its own wallpaper (empty -> normal bg)
        glyphPanelPass();
        if (setupBlankDual) {
            // Dual-screen SetupWizard: the bottom panel is fully released - keep it BLACK (the opaque
            // clear above) and draw NOTHING. Every setup dialog (the Wi-Fi/Bluetooth net wizard, the
            // global search overlay and the OSK/IME) renders on the PRIMARY (top) panel instead, so the
            // secondary is not driven at all during setup. The OSK is routed to the primary by clearing
            // oskOnSecondary during setup below.
        } else if (secondIsMonitor()) {
            // The monitor as the second screen (the built-in screen is the main screen, swaproles49): Nano's
            // backdrop, whichever theme. The themes' second screens are touch screens drawn for the Cube's own
            // panel (carousel, game list, keyboard), and nothing could touch them on a monitor. Laid out
            // by the surface's own size, so any resolution. Drawn every other frame, so it advances by two.
            const float dtKept = mFrameDt;
            if (!mPanelRevealPending) mFrameDt = dtKept * 2.0f;
            renderPanelBackdrop();
            mFrameDt = dtKept;
        } else if (mNdsTheme) {
            // DSi theme dual-panel: a live secondary always shows the carousel (never the PS3
            // wave), independent of the primary's stacking mode (same resolution as primary).
            // During first-run setup, show the DSi setup backdrop instead of the home carousel
            // so the bottom panel does not expose the home before setup completes.
            if (mSetupWizardActive) renderSetupNdsBackdrop();
            else                    renderNdsCarousel(0.0f, 0.0f, (float)mWidth, (float)mHeight);
            if (i == 0 && mPs3WizActive) renderNetWizard();       // WiFi/BT setup wizard on the bottom panel
            if (i == 0 && mGSearchActive) renderGlobalSearch();   // global search results on the bottom panel
            if (i == 0) renderOsk();   // DSi keyboard/OSK on the bottom touch panel (self-gates on mOskActive)
            if (i == 0) drawNdsPressFlash();
        } else if (mMinimaTheme) {
            // Minima live secondary (the RG DS bottom): the category + boxart panel, NOT the PS3 wave.
            // This is the pass that runs in overlay mode and after returning from an app (the DRM
            // secondary above is skipped once HWC owns the display), so it fixes the bottom showing
            // the wave in those contexts too.
            renderMinimaSecondary(0.0f, 0.0f, (float)mWidth, (float)mHeight);
            if (i == 0 && mPs3WizActive) renderNetWizard();
            if (i == 0 && mGSearchActive) renderGlobalSearch();
            if (i == 0) renderOsk();
        } else if (mEsdeTheme) {
            // ES-DE live secondary: a plain themed backdrop, not the PS3 wave (mirrors the
            // DRM secondary branch). A themed bottom view is a follow-up.
            // Beside a monitor the game list's zones are the touch zones of the panel's own screen. The
            // monitor's stay live for a mouse; the panel's own set answers the touchscreen (below, after
            // the loop), made in the panel's size.
            if (i == 0 && mTargetMonitor && esdeSplit()) {
                std::swap(mTouch, mTouchPanel);   // draw into the panel's own zone set; the monitor's stay for a mouse
                // review50: the panel's set moves its fling on as the monitor's does above (a flick of the
                // panel's list stopped dead, and the stale fling then ate the next tap).
                if (mTouch.tick(mFrameDt * 1000.0f, (int64_t)uptimeMillis())) mDisplayDirty = true;
                mTouch.beginFrame();
                panelZones = true;
            }
            renderEsdeSecondary();
            if (i == 0 && mPs3WizActive) renderNetWizard();
            if (i == 0 && mGSearchActive) renderGlobalSearch();
            if (i == 0) renderOsk();
        } else if (mDualPanel) {
            renderPanelBackdrop();   // the XMB beside a monitor: its wave or wallpaper
        } else {
            renderEffect();
            // Dual-screen XMB: static PSP clock on the bottom panel (opt-in), over the wave. No
            // mWidth/mHeight remap here - on the SF path they already equal the secondary dims.
            if (mPs3BottomClock && i == 0 && (!mOverlayMode || mOverlayWallpaper))
                renderPspClockSecondary();
            // XMB search / Wi-Fi password / System Name keyboard on the BOTTOM touch panel (like the DSi
            // branch above). No remap needed - both panels are 640x480 on the SF path. Self-gates on mOskActive.
            if (i == 0) renderOsk();
        }
        if (i == 0) maybeNanoScreenshotSecondary();   // debug capture of the bottom DS panel
        if (mDualPanel) {   // alpha 1, as the layer is opaque (CC-style frames clear it otherwise)
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        }
        if (!nanoseam::secondscreen::present(mDisplay, mSecondaryEglSurfaces[i]))
            eglSwapBuffers(mDisplay, mSecondaryEglSurfaces[i]);
        mWidth = primaryW;
        mHeight = primaryH;
    }
    mRenderingPanel = 0;   // back to the primary/top panel
    // The panel's zones answer the panel's touches from now on; none drawn this frame, none live (the
    // route in NanoDisplayTarget.h follows what was drawn, so a stale flag cannot keep a dead zone set).
    if (panelZones) { mTouch.endFrame(); std::swap(mTouch, mTouchPanel); }
    mPanelZonesLive = panelZones;
    // Switch back to primary
    if (!mSecondaryEglSurfaces.empty()) {
        eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    }
    dualPanelReveal();

    // Perf probe (throttled ~1/s): while the SetupWizard runs, report render() CPU cost so we can
    // see nano's per-frame contribution during setup.sh provisioning and confirm the dual-screen
    // blanking engaged (wallpaper + secondary panel skipped -> black).
    if (mSetupWizardActive) {
        const double renderMs =
                (systemTime(SYSTEM_TIME_MONOTONIC) - sSetupRenderT0) / 1000000.0;
        static double sSetupMsAcc = 0.0; static int sSetupMsCtr = 0;
        sSetupMsAcc += renderMs;
        if ((++sSetupMsCtr % 60) == 0) {
            ALOGI("nano setup-perf: render=%.2fms avg60=%.2fms dualBlank=%d wallpaper=%s",
                  renderMs, sSetupMsAcc / 60.0, (int)setupBlankDual,
                  setupBlankDual ? "BLACK(skipped)" : "drawn");
            sSetupMsAcc = 0.0;
        }
    }

    // Frame-rate throttle: during the INSTALLING step, hand the SoC back to setup.sh. nano's render
    // thread is SCHED_FIFO (RT), so a 60fps loop preempts dexopt/extraction; cap to ~10fps (the
    // install progress screen needs no more). Interactive steps (Wi-Fi/BT/OSK) stay unthrottled.
    if (setupInstalling) {
        const int64_t targetNs = 100000000LL; // ~10 fps
        const int64_t elapsed = systemTime(SYSTEM_TIME_MONOTONIC) - sSetupRenderT0;
        if (elapsed < targetNs) usleep((useconds_t)((targetNs - elapsed) / 1000));
    }
}

} // namespace android
