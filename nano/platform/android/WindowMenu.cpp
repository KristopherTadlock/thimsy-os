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

// NanoMenu on a window the system gives it (feature::kAppWindow, the Window seam). The Android app builds
// this, and the headless host when it has the app's features; the firmware and Linux do not.
#define LOG_TAG "GammaOSNano"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <log/log.h>
#include <unistd.h>
#include <utils/SystemClock.h>

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "NanoMenuMusicCanyon.h"
#include "NanoMenuMusicGlobe.h"
#include "NanoMenuPS3Bg.h"
#include "NanoMenuPS3Globe.h"
#include "NanoMenuPS3Particles.h"
#include "NanoRescueShm.h"
#include "NanoVideo.h"
#include "platform/seams/Window.h"

namespace android {

// A config for the window, and for the small offscreen surface Nano starts on: the context has one config,
// so it must do for both.
EGLConfig getEglConfig(const EGLDisplay& display, bool wantAlpha) {
    for (const EGLint surfaces : {EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_PBUFFER_BIT}) {   // a host may have no windows
        const EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, surfaces,
                                  EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                                  EGL_ALPHA_SIZE, wantAlpha ? 8 : 0, EGL_DEPTH_SIZE, 0, EGL_NONE};
        EGLint count = 0;
        EGLConfig config = nullptr;
        eglChooseConfig(display, attribs, &config, 1, &count);
        if (config != nullptr) return config;
    }
    return nullptr;
}

// The end of readyToRun: the window in place of the pbuffer the start was drawn on.
status_t NanoMenu::windowMake() {
    nanoseam::window::Options options;
    options.eglDisplay = mDisplay;
    options.eglConfig = getEglConfig(mDisplay, mOverlayMode);
    options.eglContext = mContext;
    nanoseam::window::Size size;
    if (!nanoseam::window::open(options, &size)) {
        ALOGE("NanoMenu: no window to draw on");
        return NO_INIT;
    }
    eglDestroySurface(mDisplay, mSurface);
    mSurface = nanoseam::window::surface();
    mWidth = size.width;
    mHeight = size.height;
    ALOGI("NanoMenu: drawing on the app's window, %dx%d", mWidth, mHeight);
    return NO_ERROR;
}

// ---- The window goes and comes back -----------------------------------------------------------------
//
// Everything GL holds hangs on the context, so there are two cases. A window that comes back at the size it
// had is only drawn on again. A window of another size, or a context the graphics chip lost, gets a new
// context and every object made again in it: icons and glyphs are made for the size of the screen, and one
// way back for both is the one that gets tested. What the user was doing is NanoMenu's own state and stays.
//
// windowGlDrop() runs while the old context is current. A context that is still good gives its memory back;
// in a lost one the deletes do nothing, which is as good: its objects are gone. A GL name kept by mistake
// would name another object in the new context, so tools/nano-tree/tests/test_window_gl.py reads that every
// one in NanoMenu.h is named here.

struct NanoMenu::WindowRows {
    // An icon a row holds: how to get it again.
    std::unordered_map<GLuint, std::function<GLuint()>> icons;
    bool wallpaperTop = false, wallpaperBottom = false;
    bool dialogFan = false, dialogBox = false;
};

namespace {

void dropTex(GLuint& t) { glDeleteTextures(1, &t); t = 0; }
void dropFbo(GLuint& f) { glDeleteFramebuffers(1, &f); f = 0; }
void dropProgram(GLuint& p) { glDeleteProgram(p); p = 0; }
template <size_t N> void dropTex(GLuint (&t)[N]) { for (GLuint& one : t) dropTex(one); }
template <size_t N> void dropFbo(GLuint (&f)[N]) { for (GLuint& one : f) dropFbo(one); }
template <class Map> void dropTexMap(Map& m) {
    for (auto& kv : m) glDeleteTextures(1, &kv.second);
    m.clear();
}

}  // namespace

std::shared_ptr<NanoMenu::WindowRows> NanoMenu::windowGlDrop() {
    auto rows = std::make_shared<WindowRows>();

    // The icons of the open rows, before the caches that say what they are go.
    std::set<GLuint> live{mPs3DlgIconTex, mPs3DlgIconNmap};
    const auto see = [&live](const std::vector<Ps3Item>& items) {
        for (const Ps3Item& it : items) { live.insert(it.iconTex); live.insert(it.nmapTex); }
    };
    for (const auto* stack : {&mPs3Stack, &mAppsReturn.stack, &mQsReturn.stack})
        for (const Ps3Level& level : *stack) see(level.items);
    see(mPs3SubParentItems);
    see(mPs3SubChildItems);
    see(mPs3OptCtxList);
    see(mBiosPick.items);
    live.erase(0);
    const auto knows = [&](GLuint was, std::function<GLuint()> again) {
        if (live.count(was)) rows->icons.emplace(was, std::move(again));
    };
    for (int i = 0; i < 21; i++) knows(mIconTextures[i], [this, i] { return mIconTextures[i]; });
    for (int i = 0; i < 8; i++) {
        knows(mPs3CatTex[i], [this, i] { return mPs3CatTex[i]; });
        knows(mPs3CatNmap[i], [this, i] { return mPs3CatNmap[i]; });
    }
    for (int i = 0; i < 5; i++) {
        knows(mWifiIconTex[i], [this, i] { ensureWifiIcons(); return mWifiIconTex[i]; });
        knows(mWifiNmapTex[i], [this, i] { ensureWifiIcons(); return mWifiNmapTex[i]; });
    }
    knows(mHeartIconTex, [this] { ensureHeartIcon(); return mHeartIconTex; });
    knows(mHeartNmapTex, [this] { ensureHeartIcon(); return mHeartNmapTex; });
    for (const auto& kv : mPs3NmapByIcon) knows(kv.second, [this, i = kv.first] { return nmapForIcon(i); });
    for (const auto& kv : mPs3IconTexByIndex) knows(kv.second, [this, i = kv.first] { return iconTexForIcon(i); });
    for (const auto& kv : mPs3BevelByIconIdx) knows(kv.second, [this, i = kv.first] { return bevelForIconIdx(i); });
    for (const auto& kv : mPs3IconRefCache) {
        knows(kv.second.first, [this, ref = kv.first] { GLuint t = 0, n = 0; resolveSystemIcon(ref, &t, &n); return t; });
        knows(kv.second.second, [this, ref = kv.first] { GLuint t = 0, n = 0; resolveSystemIcon(ref, &t, &n); return n; });
    }
    for (const auto& kv : mPs3AppIcons)
        knows(kv.second, [this, pkg = kv.first] {
            GLuint& t = mPs3AppIcons[pkg];
            if (t == 0) t = loadColorIconTexAbs((NANO_STATE("nano_app_icons/") + pkg + ".png").c_str());
            return t;
        });
    for (const auto& kv : mVidCustomIconCache)
        knows(kv.second, [this, file = kv.first] { return videoIconTexCached(file); });

    // The modules with objects of their own.
    ps3bg::shutdown();
    ps3globe::shutdown();
    ps3part::shutdown();
    ps3canyon::shutdown();
    ps3mpglobe::shutdown();
    for (NanoVideo* v : {mVideoTest, mWpVideoTop, mWpVideoBottom, mEsdeBgVideo, mVidPreviewDec, mVidThumbDec})
        if (v) v->glDrop();
    for (NanoVideo* v : mVidDying) if (v) v->glDrop();
    esdeDropWhiteTex();
    dropDsiDialogTex();
    bmapDropTex();

    // Programs.
    dropProgram(mShaderProgram); dropProgram(mTextProgram); dropProgram(mEsdeFxProgram);
    dropProgram(mRoundProgram); dropProgram(mParticleProgram); dropProgram(mFxProgram); dropProgram(mXmbProgram);
    dropProgram(mGlassProgram); dropProgram(mGlassDownProgram); dropProgram(mGlassGaussProgram);
    dropProgram(mPspLensProgram);
    dropProgram(mIconGlassProgram);
    mIconGlassReady = mIconGlassTried = false;

    // Text, and the frosted glass.
    dropTex(mGlyphAtlasTex);
    resetGlyphAtlas();
    freeGlassScratch();   // mGlassTex mGlassFbo mGlassDownTex mGlassGaussFbo mGlassGaussTex mGlassBlurTex
    glassScratchFree();
    mPs3DlgBlurValid = mPs3OptBlurValid = mOskGlassValid = mPs3GlassValid = false;

    // The XMB's icons.
    dropTex(mIconTextures);
    dropTex(mIconGlassAmbTex); dropTex(mIconGlassEnvTex);
    dropTex(mPs3CatTex);
    for (int i = 0; i < 8; i++) mPs3CatNmap[i] = 0;   // mPs3NmapByIcon's
    for (GLuint& t : mParkedCatTex) t = 0;            // mPs3CatTex's
    for (auto& kv : mPs3IconRefCache) { glDeleteTextures(1, &kv.second.first); glDeleteTextures(1, &kv.second.second); }
    mPs3IconRefCache.clear();
    dropTexMap(mPs3NmapByIcon); dropTexMap(mPs3IconTexByIndex); dropTexMap(mPs3BevelByIconIdx);
    dropTexMap(mGpGlassNmaps); dropTexMap(mPs3AppIcons); dropTexMap(mVidCustomIconCache);
    dropTex(mHeartIconTex); dropTex(mHeartNmapTex); dropTex(mWifiIconTex); dropTex(mWifiNmapTex);
    dropTex(mPs3TzHeaderTex);
    iconGridResetCache();   // mIconGridThumb
    dropTex(mOverlayBgTex);
    ccFreeStaticCache();    // mCcStaticTex mCcStaticFbo

    // Pictures: the scraper's, the dialog's, wallpapers.
    rows->dialogFan = mPs3DlgFanTex != 0;
    rows->dialogBox = mPs3DlgBoxTex != 0;
    dropTex(mPs3DlgFanTex); dropTex(mPs3DlgBoxTex);
    scraperFreeBoxart();    // mRomBoxartCache mFanartTex mNdsFanTex mCinfoShownTex
    dropTex(mCinfoTex);
    mCinfoTexTried = false;
    mFanartFrostTex = 0;    // mFanartTex's
    rows->wallpaperTop = mWpTexTop != 0;
    rows->wallpaperBottom = mWpTexBottom != 0;
    dropTex(mWpTexTop); dropTex(mWpTexBottom);

    // Music, photos, videos, documents.
    dropTexMap(mMpIconCache); dropTex(mMpJacketTex); mpFreeArt(); mpClearAlbumArt();   // mMpArtTex mMpAlbumArt
    photoFreeThumbs(); photoFreeCovers(); pvFreeTextures();   // mPhotoThumbCache mPhotoCoverCache mPvTexCache
    dropTexMap(mPvIconCache);
    dropTexMap(mVidIconCache);
    vidFreeChapterThumbs();
    dropTex(mVidDvbTex);
    mVidDvbTexRegion = -1;
    for (PdfTex& t : mPdfTex) glDeleteTextures(1, &t.tex);
    mPdfTex.clear();

    // The clock.
    dropTex(mPspBottomCacheTex);
    mPspBottomCacheValid = false;
    dropTex(mPspGlyphTex); dropTex(mPspGlyphGlowTex);
    mPspGlyphBaked = false;
    dropFbo(mPspGlowFbo); dropTex(mPspGlowTex); dropFbo(mPspChromeGlowFbo); dropTex(mPspChromeGlowTex);
    dropTex(mPspGlowCacheTex); dropFbo(mPspGlowCacheFbo);
    for (bool& valid : mPspGlowCacheValid) valid = false;
    dropFbo(mPspLensRedFbo); dropTex(mPspLensRedTex); dropFbo(mPspFaceFbo); dropTex(mPspFaceTex);
    mPspChromeGlowW = mPspChromeGlowH = mPspLensRedW = mPspLensRedH = mPspFaceW = mPspFaceH = 0;
    dropTex(mPspClockAppTex);
    mPspClockAppTexW = mPspClockAppTexH = 0;
    mPspClockAppTexValid = false;
    dropFbo(mPspAppLumFbo); dropTex(mPspAppLumTex);

    // The DSi theme.
    dropTex(mNdsFxTex); dropFbo(mNdsFxFbo);
    for (int i = 0; i < 2; i++) mNdsFxW[i] = mNdsFxH[i] = 0;
    dropTex(mNdsFrameTex); dropTex(mNdsTileTex); dropTex(mNdsPhotoTex); dropTex(mNdsBattTex);
    dropTex(mNdsFrameTexAccent);
    mNdsFrameAccentIdx = -999;
    dropTex(mNdsSbSpeaker); dropTex(mNdsSbSpeakerMute); dropTex(mNdsSbWifi); dropTex(mNdsSbBt); dropTex(mNdsSbNote);
    mNdsSbIconsLoaded = mNdsTexLoaded = false;
    dropTex(mNdsRingTex);
    mNdsRingLoaded = false;
    mNdsCatCardsBuilt = false;
    {   // A game's banner is decoded once and its pixels go with the upload: read again.
        std::lock_guard<std::mutex> lock(mNdsBannerMu);
        for (const auto& kv : mNdsBannerTex) {
            if (kv.second.tex == 0) continue;
            mNdsBannerTitle.erase(kv.first);
            mNdsBannerIdent.erase(kv.first);
        }
    }
    ndsBannerFreeAll();     // mNdsBannerTex

    // ES-DE's themes.
    esdeArtCancelAll();
    dropTexMap(mEsdeTexCache);
    mEsdeMediaUse.clear();
    for (auto& kv : mEsdeSvgCache) glDeleteTextures(1, &kv.second.tex);
    mEsdeSvgCache.clear();
    for (auto& kv : mEsdeAnimCache) for (GLuint& t : kv.second.frames) glDeleteTextures(1, &t);
    mEsdeAnimCache.clear();
    dropFbo(mEsdeXsFboA); dropTex(mEsdeXsTexA); dropFbo(mEsdeXsFboB); dropTex(mEsdeXsTexB);
    mEsdeXsSnapped = false;
    dropFbo(mEsdeTextRotFbo); dropTex(mEsdeTextRotTex);
    mEsdeTextRotW = mEsdeTextRotH = 0;
    dropTex(mEsdeViewerTex);
    mEsdeViewerTexIdx = -1;

    // The boot screen draws its picture on its first frame.
    dropTex(mBootScreenBaseTex); dropTex(mBootScreenStatusTex);
    mBootScreenStatus.clear();
    if (mBootScreenActive) mBootScreenFrames = 0;
    return rows;
}

void NanoMenu::windowGlMake(bool resized, const WindowRows& rows) {
    initShaders();   // the programs, the glyph atlas and the console icons
    // render() sends the turn of the picture to these only when it changes, and a new program has none.
    const std::pair<GLuint, GLint> turned[] = {{mShaderProgram, mLocRotation}, {mTextProgram, mTextLocRotation},
                                               {mParticleProgram, mParticleLocRotation}, {mFxProgram, mFxLocRotation},
                                               {mXmbProgram, mXmbLocRotation}};
    for (const auto& [program, rotation] : turned) {
        glUseProgram(program);
        glUniformMatrix2fv(rotation, 1, GL_FALSE, sDrmRotMat);
    }
    if (mPs3MenuBuilt) {
        initGlassIcons();
        ps3LoadCatIcons();
        rebuildPs3CatsPreserveSel();
    }
    // The open rows' icons, each at its new name.
    std::unordered_map<GLuint, GLuint> now{{0, 0}};
    int unknown = 0;
    const auto again = [&](GLuint& icon) {
        auto it = now.find(icon);
        if (it == now.end()) {
            auto how = rows.icons.find(icon);
            if (how == rows.icons.end()) unknown++;
            it = now.emplace(icon, how == rows.icons.end() ? 0 : how->second()).first;
        }
        icon = it->second;
    };
    const auto renew = [&](std::vector<Ps3Item>& items) {
        for (Ps3Item& it : items) { again(it.iconTex); again(it.nmapTex); }
    };
    for (auto* stack : {&mPs3Stack, &mAppsReturn.stack, &mQsReturn.stack})
        for (Ps3Level& level : *stack) renew(level.items);
    renew(mPs3SubParentItems);
    renew(mPs3SubChildItems);
    renew(mPs3OptCtxList);
    renew(mBiosPick.items);
    again(mPs3DlgIconTex);
    again(mPs3DlgIconNmap);
    if (unknown > 0) ALOGW("window: %d icons of open rows are not known any more", unknown);

    for (NanoVideo* v : {mVideoTest, mWpVideoTop, mWpVideoBottom, mEsdeBgVideo, mVidPreviewDec, mVidThumbDec})
        if (v) v->glMake();
    if (rows.wallpaperTop) mWpPathTop.clear();   // the path is what says a picture is loaded
    if (rows.wallpaperBottom) mWpPathBottom.clear();
    if (rows.wallpaperTop || rows.wallpaperBottom) loadWallpaperTextures();
    if (rows.dialogFan && !mPs3DlgPendingFan.empty()) saRequestArt(mPs3DlgPendingFan, 1024, SA_DLG_FAN, "");
    if (rows.dialogBox && !mPs3DlgPendingBox.empty()) saRequestArt(mPs3DlgPendingBox, 512, SA_DLG_BOX, "");
    if (resized) {
        initEffects();         // the particles are spread over the screen's size
        mEsdeLoaded = false;   // a theme picks its layout by the screen's shape
    }
}

void NanoMenu::windowContext(bool resized) {
    const std::shared_ptr<WindowRows> rows = mWindowRows ? std::move(mWindowRows) : windowGlDrop();
    mWindowRows.reset();
    const EGLint attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const EGLContext old = mContext;
    mContext = eglCreateContext(mDisplay, getEglConfig(mDisplay, mOverlayMode), EGL_NO_CONTEXT, attribs);
    if (mContext == EGL_NO_CONTEXT || eglMakeCurrent(mDisplay, mSurface, mSurface, mContext) == EGL_FALSE)
        ALOGE("window: no new GL context (0x%x)", eglGetError());
    eglDestroyContext(mDisplay, old);
    windowGlMake(resized, *rows);
}

void NanoMenu::windowTick() {
    const nanoseam::window::Event event = nanoseam::window::poll();
    if (event != nanoseam::window::Event::None) windowRestore((int)event);
}

void NanoMenu::windowRestore(int what) {
    using nanoseam::window::Event;
    Event event = (Event)what;
    const int64_t startMs = (int64_t)uptimeMillis();
    ALOGI("window: %s", event == Event::ContextLost ? "the GL context is lost"
                        : event == Event::Resized   ? "another size" : "gone");
    nanoseam::window::Size size;
    bool newContext = false;
    int64_t backMs = 0;
    for (;;) {
        nanoseam::window::releaseSurface();   // the system may be waiting for it
        mSurface = nanoseam::window::surface();
        if (exitPending() || mExitRequested) return;   // the loop ends, with the small surface current
        mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);   // waiting for a window is no hang
        if (mHb) nanorescue::progress(mHb);
        if (!nanoseam::window::waitBack(250)) continue;
        backMs = (int64_t)uptimeMillis();
        if (event == Event::ContextLost && !newContext) {
            windowContext(false);
            newContext = true;
        }
        nanoseam::window::Options options;
        options.eglDisplay = mDisplay;
        options.eglConfig = getEglConfig(mDisplay, mOverlayMode);
        options.eglContext = mContext;
        if (nanoseam::window::restoreSurface(options, &size)) break;
        event = nanoseam::window::poll();
        if (event == Event::ContextLost) newContext = false;
        usleep(50 * 1000);   // a window that cannot be drawn on yet: tried again, not in a spin
    }
    mSurface = nanoseam::window::surface();
    const bool resized = size.width != mWidth || size.height != mHeight;
    mWidth = size.width;
    mHeight = size.height;
    if (resized) {
        windowContext(true);
        mDisplaySizeChangedMs.store((long)uptimeMillis());
    }
    glViewport(0, 0, mWidth, mHeight);
    mDisplayDirty = true;
    ALOGI("window: drawing on it again, %dx%d%s, %lld ms after it went, %lld ms after it came back", mWidth, mHeight,
          newContext || resized ? " with a new GL context" : "", (long long)((int64_t)uptimeMillis() - startMs),
          (long long)((int64_t)uptimeMillis() - backMs));
}

}  // namespace android
