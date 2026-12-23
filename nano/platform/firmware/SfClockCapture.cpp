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

// The app behind the PSP clock, taken from SurfaceFlinger: AL-05 moved this code here from
// NanoMenuPS3Clock.cpp without changing it (docs/android-launcher/05-window-surface.md). Where there is no
// SurfaceFlinger the clock has its other backdrops only (pspClockUseAppSource is false).

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoMenuShaders.h"  // compileShader / linkProgram (namespace android)
#include "platform/firmware/SfState.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <cutils/properties.h>
#include <unistd.h>
#include <utils/Log.h>
#include <utils/String8.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <android/gui/BnScreenCaptureListener.h>
#include <gui/BufferItem.h>
#include <gui/BufferItemConsumer.h>       // continuous mirror consumer
#include <gui/BufferQueue.h>
#include <gui/DisplayCaptureArgs.h>
#include <gui/LayerState.h>               // layer_state_t::eLayerSkipScreenshot
#include <gui/SurfaceComposerClient.h>
#include <ui/DisplayState.h>              // ui::DisplayState (layerStack)
#include <ui/Fence.h>
#include <ui/GraphicBuffer.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>

namespace android {

bool pspClockAppSrcDebug();   // NanoMenuPS3Clock.cpp

// ============================================================================
// PSP live-app capture (#5) - file-static worker <-> render-thread channel.
//
// The detached worker touches ONLY the state in this anonymous namespace plus
// its own local sp<> copies of the display token / exclude handles. It NEVER
// dereferences a NanoMenu* (safe across overlay teardown / process restart).
// The render thread does the tiny GL upload from gPspCapStaging under a
// microsecond-scale mutex. Everything here is dead unless the liveapp gate is on.
// ============================================================================
namespace {

// ---- Bounded capture listener --------------------------------------------
// SyncScreenCaptureListener::waitForResults() does resultsFuture.get() +
// fence->waitForever() - BOTH unbounded. On a wedged SF/GPU (the MediaTek/Mali
// force-SF failure modes) that hangs the worker forever, so it can never observe
// the stop flag and the process-exit wait becomes a no-op. This listener instead
// signals a condition_variable and the worker waits with a bounded timeout, and
// waits the returned fence itself with a bounded fence->wait(ms). This is the
// prerequisite that makes every "bounded / promptly-stoppable" property real.
class NanoPspCaptureListener : public gui::BnScreenCaptureListener {
public:
    binder::Status onScreenCaptureCompleted(
            const gui::ScreenCaptureResults& results) override {
        {
            std::lock_guard<std::mutex> lk(mMutex);
            mResults = results;
            mDone = true;
        }
        mCv.notify_one();
        return binder::Status::ok();
    }
    // Returns true if the callback arrived within timeoutMs (out = results).
    bool wait(int timeoutMs, gui::ScreenCaptureResults& out) {
        std::unique_lock<std::mutex> lk(mMutex);
        if (!mCv.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                          [this] { return mDone; }))
            return false;
        out = mResults;
        return true;
    }
private:
    std::mutex                 mMutex;
    std::condition_variable    mCv;
    bool                       mDone = false;
    gui::ScreenCaptureResults  mResults;
};

std::mutex               gPspCapMutex;         // guards the staging vector + dims + ready flag
std::vector<uint8_t>     gPspCapStaging;       // tightly-packed RGBA of the latest frame
int                      gPspCapW = 0, gPspCapH = 0;
bool                     gPspCapFrameReady = false;   // producer set, consumer clears
std::atomic<bool>        gPspCapRun{false};    // worker run flag; render thread clears to stop
std::atomic<bool>        gPspCapAlive{false};  // true while a worker thread exists (join-free guard)
// Binder inputs, published by the render thread under gPspCapMutex before launch.
sp<IBinder>              gPspCapDisplayToken;               // physical display token
std::vector<sp<IBinder>> gPspCapExcludeHandles;            // ALL nano-owned layer handles
uint32_t                 gPspCapWantW = 0, gPspCapWantH = 0; // capture size (0 = full display)

// Capture cadence + timeouts. The default cadence is live-tunable so the true SF
// ceiling (fastest capture that keeps the app at a full 60fps) can be dialled in per
// device WITHOUT a rebuild via persist.gammaos.nano.pspclock.capms. There is no point
// capturing faster than the overlay composites (the backdrop is only shown on a nano
// render), so the sweet spot is roughly the overlay's own frame rate. Timeouts are
// bounded so a wedged SF/GPU skips a frame instead of pinning the worker.
constexpr int kCapPeriodDefaultMs = 33;    // ~30Hz default (matches the overlay render rate)
constexpr int kCapSliceMs    = 5;     // wake this often to notice a stop request
constexpr int kCapCbTimeout  = 700;   // max wait for onScreenCaptureCompleted
constexpr int kCapFenceMs    = 500;   // max wait on the capture fence

// Live-tunable capture period (ms), clamped to a sane range. Read once per iteration.
static inline int pspCapPeriodMs() {
    int ms = (int)property_get_int32("persist.gammaos.nano.pspclock.capms", kCapPeriodDefaultMs);
    if (ms < 8)   ms = 8;      // 125Hz hard ceiling - never busy-spin SF
    if (ms > 500) ms = 500;    // 2Hz floor
    return ms;
}

// ---------------------------------------------------------------------------
// Continuous display mirror (zero-copy, render-thread only)
// ---------------------------------------------------------------------------
// The per-frame captureDisplay path (above) tops out at ~25Hz because each frame
// is a synchronous SF screenshot + a CPU readback + a GL re-upload, so the live
// app BEHIND the clock stutters. Instead, stand up a SurfaceFlinger VIRTUAL DISPLAY
// that mirrors the primary's layer stack into a BufferQueue; SF fills it every
// composite (a live 60fps feed) at ~zero extra cost. We consume the newest buffer
// each render frame, import it straight to a GL texture as an EGLImage (NO copy),
// and V-flip-blit it into mPspClockAppTex so the WHOLE downstream pipeline (blur,
// lens refraction, parallax, darken) is byte-identical to the old capture path.
// nano's own overlay layer is flagged skip-screenshot so the mirror excludes it
// (no feedback) - this replaces the captureDisplay excludeHandles mechanism.
// Everything here runs on the render thread (the only GL thread), so no mutex.
sp<IBinder>            gMirDisplay;                 // virtual display token
sp<SurfaceControl>     gMirLayer;                   // mirrorDisplay() clone (excludes skip-screenshot)
sp<BufferItemConsumer> gMirConsumer;               // consumes the mirrored frames
bool                   gMirActive = false;          // pipeline up
// Dedicated layer stack for the mirror clone + virtual display (kept off the primary's
// stack 0 so the clone is NEVER composited onto the real panel - no on-screen artifact).
constexpr uint32_t     kMirLayerStack = 0x6E414D6F;  // 'nAMo' - unlikely to collide
bool                   gMirFailed = false;          // start failed once -> fall back to worker
GLuint                 gMirFlipFbo = 0;             // FBO wrapping mPspClockAppTex for the flip blit
// Per-buffer EGLImage+texture cache. The mirror BufferQueue only cycles a handful of
// gralloc buffers, so import each ONCE (keyed by GraphicBuffer id) and reuse - recreating
// the EGLImage + rebinding the texture every frame was ~0.4ms of pure overhead.
struct MirTexEntry { uint64_t id; EGLImageKHR img; GLuint tex; };
MirTexEntry            gMirCache[8];
int                    gMirCacheN = 0;
BufferItem             gMirHeld;                    // buffer held for release next frame (GPU-read safety)
bool                   gMirHasHeld = false;
// Minimal V-flip copy program (mirror src -> mPspClockAppTex).
GLuint gMirProg = 0; GLint gMirPos = -1, gMirUV = -1, gMirSamp = -1, gMirFlip = -1;
// EGLImage entry points (loaded lazily; the overlay instance does not run the DRM init).
PFNEGLCREATEIMAGEKHRPROC            pEglCreateImageKHR = nullptr;
PFNEGLDESTROYIMAGEKHRPROC           pEglDestroyImageKHR = nullptr;
PFNGLEGLIMAGETARGETTEXTURE2DOESPROC pGlEGLImageTargetTexture2DOES = nullptr;

static const char MIR_BLIT_VS[] = R"(
    attribute vec2 aPos; attribute vec2 aUV; varying vec2 vUV;
    void main() { vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }
)";
static const char MIR_BLIT_FS[] = R"(
    precision mediump float; varying vec2 vUV; uniform sampler2D uT; uniform float uFlip;
    void main() { vec2 uv = vec2(vUV.x, mix(vUV.y, 1.0 - vUV.y, uFlip)); gl_FragColor = texture2D(uT, uv); }
)";

} // namespace

// Detached capture worker. Runs entirely on file-static state + local sp<> copies.
// Each iteration: ScreenshotClient::captureDisplay(args, listener) with a BOUNDED
// listener wait -> bounded fence->wait -> lock(SW_READ) -> memcpy tightly into
// gPspCapStaging under gPspCapMutex -> unlock -> DROP the sp<GraphicBuffer>.
// The buffer never outlives one iteration, so gralloc reclaims it every frame
// (kills the accumulation OOM). Exits promptly when gPspCapRun clears.
void NanoMenu::pspClockCaptureWorker() {
    gPspCapAlive.store(true, std::memory_order_release);

    // Snapshot the binder inputs locally (sp<> copies keep the binders alive for
    // the worker's lifetime independent of overlay/process teardown). Re-read each
    // iteration under the mutex so a mid-run refresh (rotation/relaunch) is picked
    // up and a stale exclude handle cannot silently start self-capturing.
    while (gPspCapRun.load(std::memory_order_acquire)) {
        // Live-tunable throttle; wake every kCapSliceMs to notice a stop request quickly.
        const int periodMs = pspCapPeriodMs();
        for (int i = 0; i < periodMs / kCapSliceMs &&
                        gPspCapRun.load(std::memory_order_acquire); i++)
            usleep(kCapSliceMs * 1000);
        if (!gPspCapRun.load(std::memory_order_acquire)) break;

        sp<IBinder>              token;
        std::vector<sp<IBinder>> excludes;
        uint32_t                 wantW = 0, wantH = 0;
        {
            std::lock_guard<std::mutex> lk(gPspCapMutex);
            token    = gPspCapDisplayToken;
            excludes = gPspCapExcludeHandles;
            wantW    = gPspCapWantW;
            wantH    = gPspCapWantH;
        }
        if (token == nullptr) continue;

        gui::DisplayCaptureArgs args;
        args.displayToken   = token;
        args.width          = wantW;   // 0 -> full display resolution
        args.height         = wantH;
        args.pixelFormat    = ui::PixelFormat::RGBA_8888;
        args.captureSecureLayers = false;   // secure surfaces render black - safe
        args.allowProtected      = false;   // no protected content sampling; also skips
                                            // SF's extra protected-layer main-thread round-trip
        // Exclude EVERY nano-owned layer (primary overlay + secondary wallpapers) so
        // the capture is the app underneath only - no self-recursion / white feedback,
        // and SF never has to wait on our own (potentially blocked) layer.
        for (const sp<IBinder>& h : excludes)
            if (h != nullptr) args.excludeHandles.insert(h);

        sp<NanoPspCaptureListener> listener = new NanoPspCaptureListener();
        if (ScreenshotClient::captureDisplay(args, listener) != NO_ERROR)
            continue;   // binder call failed (bad handle etc.) - no callback owed, skip

        // BOUNDED wait for the callback. If SF never delivers (service death, drop),
        // we skip rather than block forever, and stay responsive to gPspCapRun.
        gui::ScreenCaptureResults res;
        if (!listener->wait(kCapCbTimeout, res))
            continue;
        if (!res.fenceResult.ok() || res.buffer == nullptr)
            continue;

        // Bounded fence wait on the CPU before locking (our listener does NOT
        // waitForever). A wedged fence just skips this frame.
        {
            sp<Fence> f = res.fenceResult.value_or(Fence::NO_FENCE);
            if (f != nullptr && f != Fence::NO_FENCE) f->wait(kCapFenceMs);
        }

        sp<GraphicBuffer> buf = res.buffer;   // LOCAL sp<> - dropped at loop end.
        void* base = nullptr;
        if (buf->lock(GraphicBuffer::USAGE_SW_READ_OFTEN, &base) == NO_ERROR && base) {
            const int w = (int)buf->getWidth();
            const int h = (int)buf->getHeight();
            const int stride = (int)buf->getStride();
            if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
                const size_t need = (size_t)w * h * 4;
                std::lock_guard<std::mutex> lk(gPspCapMutex);
                if (gPspCapStaging.size() != need) gPspCapStaging.resize(need);
                const uint8_t* src = (const uint8_t*)base;
                // Row-REVERSE (vertical flip) as we repack: the captured buffer's TOP row
                // (display top) is written to the staging BOTTOM row, so after glTexImage2D
                // the texture is UPRIGHT (display top at v=1). Then the lens disc AND the
                // blurred backdrop both sample the app right-side up with no shader flip.
                // (GLES2 has no GL_UNPACK_ROW_LENGTH so we repack tightly anyway.)
                for (int y = 0; y < h; y++)
                    memcpy(&gPspCapStaging[(size_t)(h - 1 - y) * w * 4],
                           src + (size_t)y * stride * 4, (size_t)w * 4);
                gPspCapW = w; gPspCapH = h;
                gPspCapFrameReady = true;
            }
            buf->unlock();
        }
        // buf (and res.buffer's ref) drops here -> gralloc reclaims the buffer.
        res = gui::ScreenCaptureResults();   // drop the results' buffer ref too
    }
    gPspCapAlive.store(false, std::memory_order_release);
    // Detached: no join. The render thread waits on gPspCapAlive before relaunch.
}

// Stop the detached worker and give it a bounded chance to exit its loop. Called
// from process teardown (~NanoMenu and the render threadLoop before stopProcess())
// so the worker is provably out of its binder call before the binder threadpool is
// torn down. This is only correct because NanoPspCaptureListener::wait() is bounded
// (<= kCapCbTimeout) - the worker can never be parked forever, so drainMs of the
// same order reliably lets it finish. Bounded busy-wait, not a join: cannot deadlock.
void NanoMenu::pspClockStopCaptureWorker(int drainMs) {
    gPspCapRun.store(false, std::memory_order_release);
    const int slices = drainMs / 5;
    for (int i = 0; i < slices && gPspCapAlive.load(std::memory_order_acquire); i++)
        usleep(5000);
}

// Whether the continuous mirror should be used (default) vs the legacy captureDisplay
// worker. persist.gammaos.nano.pspclock.nomirror=1 forces the worker (fallback / A-B).
static inline bool pspClockMirrorEnabled() {
    return !property_get_bool("persist.gammaos.nano.pspclock.nomirror", false);
}

// Render-thread. Stand up the virtual-display mirror pipeline. Returns false (and leaves
// nothing allocated) on any failure, so the caller can fall back to the capture worker.
bool NanoMenu::pspClockMirrorStart() {
    if (gMirActive) return true;
    if (mSf->mDisplayToken == nullptr || mSf->mFlingerSurfaceControl == nullptr) return false;
    int w = mWidth, h = mHeight;
    if (w < 8 || h < 8) return false;
    // Capture the game into a REDUCED-resolution virtual display: the over-app clock is CPU/mirror
    // bound (SF composites + scans out the mirror every frame, and both the dark-scrimmed surround
    // base and the frosted disc sample the captured tex), so shrinking the mirror shrinks SF's cost
    // AND every fetch - ~1/mr^2 fewer pixels - while staying fully LIVE (SF still fills it at 60Hz,
    // only the resolution changes). Imperceptible under the 25%-appdim + 70-scrim + frosted disc.
    // persist.gammaos.nano.pspclock.mirrorres = percent (default 50; clamp 40..100 = full res).
    float mr = (float)property_get_int32("persist.gammaos.nano.pspclock.mirrorres", 50) / 100.0f;
    if (mr < 0.40f) mr = 0.40f; if (mr > 1.0f) mr = 1.0f;
    int mw = std::max(8, (int)lrintf(w * mr)), mh = std::max(8, (int)lrintf(h * mr));

    // Lazy-load the EGLImage entry points (the overlay instance never runs the DRM init).
    if (!pEglCreateImageKHR) {
        pEglCreateImageKHR  = (PFNEGLCREATEIMAGEKHRPROC) eglGetProcAddress("eglCreateImageKHR");
        pEglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
        pGlEGLImageTargetTexture2DOES =
            (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    }
    if (!pEglCreateImageKHR || !pEglDestroyImageKHR || !pGlEGLImageTargetTexture2DOES) {
        ALOGW("psp mirror: EGLImage entry points unavailable");
        return false;
    }

    // Producer/consumer pair. SF (the virtual display) is the producer; we consume as GPU texture.
    sp<IGraphicBufferProducer> producer;
    sp<IGraphicBufferConsumer> consumer;
    BufferQueue::createBufferQueue(&producer, &consumer);
    sp<BufferItemConsumer> bic = new BufferItemConsumer(
        consumer, GraphicBuffer::USAGE_HW_TEXTURE, /*bufferCount=*/4, /*controlledByApp=*/false);
    if (bic == nullptr) return false;
    bic->setName(String8("nano-clock-mirror"));
    bic->setDefaultBufferSize((uint32_t)mw, (uint32_t)mh);   // reduced-res capture (see mirrorres)
    bic->setDefaultBufferFormat(PIXEL_FORMAT_RGBA_8888);

    // Flag OUR overlay skip-screenshot FIRST and apply, so the mirror clone built below
    // excludes it (mirrorDisplay's clone loop skips isInternalDisplayOverlay layers). This
    // is what prevents a recursive-clock feedback loop in the backdrop.
    {
        SurfaceComposerClient::Transaction sk;
        sk.setFlags(mSf->mFlingerSurfaceControl, layer_state_t::eLayerSkipScreenshot,
                    layer_state_t::eLayerSkipScreenshot);
        sk.apply(/*synchronous=*/true);
    }

    // Resolve the physical display id backing our token (mirrorDisplay wants a DisplayId).
    std::optional<PhysicalDisplayId> physId;
    for (PhysicalDisplayId id : SurfaceComposerClient::getPhysicalDisplayIds()) {
        if (SurfaceComposerClient::getPhysicalDisplayToken(id) == mSf->mDisplayToken) { physId = id; break; }
    }
    if (!physId) {
        auto ids = SurfaceComposerClient::getPhysicalDisplayIds();
        if (!ids.empty()) physId = ids.front();
    }
    if (!physId) { ALOGW("psp mirror: no physical display id"); return false; }

    // A cloned mirror of the primary display's layers (EXCLUDES our skip-screenshot overlay
    // and any secure layers) - this is the feed we route to the virtual display.
    sp<SurfaceComposerClient> sess = mSf->mSession;
    sp<SurfaceControl> mirror = (sess != nullptr) ? sess->mirrorDisplay(*physId) : nullptr;
    if (mirror == nullptr) { ALOGW("psp mirror: mirrorDisplay failed"); return false; }

    // Virtual display whose OWN dedicated layer stack holds only the mirror clone, so the
    // clone is never composited onto the real panel.
    sp<IBinder> disp = SurfaceComposerClient::createDisplay(String8("nano-clock-mirror"),
                                                            /*secure=*/false);
    if (disp == nullptr) {
        SurfaceComposerClient::Transaction c; c.reparent(mirror, nullptr); c.apply();
        ALOGW("psp mirror: createDisplay failed");
        return false;
    }

    ui::LayerStack stack = ui::LayerStack::fromValue(kMirLayerStack);
    SurfaceComposerClient::Transaction t;
    t.setDisplaySurface(disp, producer);
    t.setDisplayLayerStack(disp, stack);
    // SOURCE = full primary layer stack (w,h); DEST = the reduced-res buffer (mw,mh). SF
    // hardware-downscales the full composite into the smaller buffer (no crop/letterbox; aspect
    // preserved since mw/mh scale by the same mr).
    t.setDisplayProjection(disp, ui::ROTATION_0, Rect(w, h), Rect(mw, mh));
    t.setLayerStack(mirror, stack);      // move the clone onto the vdisplay-only stack
    t.setLayer(mirror, 0x7fffffff);      // top of that stack
    t.show(mirror);
    t.apply();
    gMirLayer = mirror;

    // Minimal V-flip blit program (mirror src -> mPspClockAppTex, orientation-corrected).
    if (gMirProg == 0) {
        GLuint vs = compileShader(GL_VERTEX_SHADER, MIR_BLIT_VS);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, MIR_BLIT_FS);
        gMirProg = linkProgram(vs, fs);
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        if (gMirProg) {
            gMirPos  = glGetAttribLocation(gMirProg, "aPos");
            gMirUV   = glGetAttribLocation(gMirProg, "aUV");
            gMirSamp = glGetUniformLocation(gMirProg, "uT");
            gMirFlip = glGetUniformLocation(gMirProg, "uFlip");
        }
    }
    if (gMirProg == 0) {
        SurfaceComposerClient::Transaction c;
        c.reparent(mirror, nullptr);
        c.setFlags(mSf->mFlingerSurfaceControl, 0, layer_state_t::eLayerSkipScreenshot);
        c.apply();
        SurfaceComposerClient::destroyDisplay(disp);
        ALOGW("psp mirror: blit program link failed");
        return false;
    }

    gMirDisplay  = disp;
    gMirConsumer = bic;
    gMirActive   = true;
    ALOGW("psp mirror: started (%dx%d, stack=0x%x)", w, h, kMirLayerStack);
    return true;
}

// Render-thread. Tear the mirror down and un-flag the overlay layer. Safe to call twice.
void NanoMenu::pspClockMirrorStop() {
    if (gMirHasHeld && gMirConsumer != nullptr) {
        gMirConsumer->releaseBuffer(gMirHeld, Fence::NO_FENCE);
        gMirHasHeld = false;
    }
    if (gMirCacheN > 0) {
        EGLDisplay dpy = eglGetCurrentDisplay();
        for (int i = 0; i < gMirCacheN; i++) {
            if (gMirCache[i].tex) glDeleteTextures(1, &gMirCache[i].tex);
            if (gMirCache[i].img != EGL_NO_IMAGE_KHR && pEglDestroyImageKHR)
                pEglDestroyImageKHR(dpy, gMirCache[i].img);
        }
        gMirCacheN = 0;
    }
    if (gMirDisplay != nullptr || gMirLayer != nullptr) {
        SurfaceComposerClient::Transaction t;
        if (gMirLayer != nullptr) t.reparent(gMirLayer, nullptr);   // drop the mirror clone
        if (mSf->mFlingerSurfaceControl != nullptr)
            t.setFlags(mSf->mFlingerSurfaceControl, 0, layer_state_t::eLayerSkipScreenshot);
        t.apply();
        if (gMirDisplay != nullptr) { SurfaceComposerClient::destroyDisplay(gMirDisplay); gMirDisplay = nullptr; }
        gMirLayer = nullptr;
    }
    if (gMirConsumer != nullptr) { gMirConsumer->abandon(); gMirConsumer = nullptr; }
    if (gMirFlipFbo) { glDeleteFramebuffers(1, &gMirFlipFbo); gMirFlipFbo = 0; }
    gMirActive = false;
}

// Render-thread. Import a mirror GraphicBuffer straight to a GL texture (no copy) and
// V-flip-blit it into mPspClockAppTex, which the rest of the clock samples unchanged.
void NanoMenu::pspClockMirrorImportAndBlit(const sp<GraphicBuffer>& buf) {
    if (buf == nullptr) return;
    const int w = (int)buf->getWidth(), h = (int)buf->getHeight();
    if (w < 8 || h < 8) return;
    EGLDisplay dpy = eglGetCurrentDisplay();

    // Import this buffer ONCE (keyed by its id) and reuse the texture on later frames.
    const uint64_t id = buf->getId();
    GLuint srcTex = 0;
    for (int i = 0; i < gMirCacheN; i++) if (gMirCache[i].id == id) { srcTex = gMirCache[i].tex; break; }
    if (srcTex == 0) {
        EGLint attrs[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
        EGLImageKHR img = pEglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                             (EGLClientBuffer)buf->getNativeBuffer(), attrs);
        if (img == EGL_NO_IMAGE_KHR) return;
        glGenTextures(1, &srcTex);
        glBindTexture(GL_TEXTURE_2D, srcTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        pGlEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)img);
        if (glGetError() != GL_NO_ERROR) {
            glDeleteTextures(1, &srcTex);
            pEglDestroyImageKHR(dpy, img);
            return;
        }
        if (gMirCacheN >= (int)(sizeof(gMirCache) / sizeof(gMirCache[0]))) {
            // Full (buffer set churned): evict the oldest entry.
            glDeleteTextures(1, &gMirCache[0].tex);
            pEglDestroyImageKHR(dpy, gMirCache[0].img);
            for (int i = 1; i < gMirCacheN; i++) gMirCache[i - 1] = gMirCache[i];
            gMirCacheN--;
        }
        gMirCache[gMirCacheN++] = { id, img, srcTex };
    } else {
        glBindTexture(GL_TEXTURE_2D, srcTex);
    }

    // (Re)allocate mPspClockAppTex to the buffer size and attach it to the flip FBO.
    if (mPspClockAppTex == 0) glGenTextures(1, &mPspClockAppTex);
    if (w != mPspClockAppTexW || h != mPspClockAppTexH) {
        glBindTexture(GL_TEXTURE_2D, mPspClockAppTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        // Nearest-neighbour so the game content behind the clock stays crisp/pixel-sharp when the
        // refracting lens samples it at sub-texel UVs, instead of a bilinear-smeared look.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        mPspClockAppTexW = w; mPspClockAppTexH = h;
    }
    // Snapshot the GL state this helper changes so it leaves it EXACTLY as found. The blit
    // runs mid-frame before the backdrop/entrance passes; leaking a disabled blend makes the
    // entrance icons/glyphs render opaque (white squares), and leaking a logical-sized viewport
    // blanks the rotated surround. Restore all three on exit.
    GLint prevFbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevVp[4]; glGetIntegerv(GL_VIEWPORT, prevVp);
    GLboolean prevBlend = glIsEnabled(GL_BLEND);
    if (gMirFlipFbo == 0) glGenFramebuffers(1, &gMirFlipFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gMirFlipFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mPspClockAppTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        return;
    }
    glViewport(0, 0, w, h);
    glDisable(GL_BLEND);
    glUseProgram(gMirProg);
    // Fullscreen quad (triangle strip). Default flip=0 (NO Y-flip): the mirror buffer imported
    // as an EGLImage already lands upright in mPspClockAppTex for the downstream consumers - the
    // surround drawIconTex, the glass lens, and the colour/dim samplers all read it directly.
    // The old flip=1 default inverted it: it was invisible while the surround was black (the app
    // only showed through the small refracting disc, where an upside-down game does not read as
    // wrong), but once the live app filled the whole scrimmed surround the inversion was obvious
    // (reported as "the background is flipped"). Device-verified upright at flip=0, both surround
    // and lens coherent. Live-tunable via the prop in case a panel needs the opposite convention.
    static const GLfloat pos[] = { -1,-1,  1,-1, -1, 1,  1, 1 };
    static const GLfloat uv[]  = {  0, 0,  1, 0,  0, 1,  1, 1 };
    glVertexAttribPointer(gMirPos, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glEnableVertexAttribArray(gMirPos);
    glVertexAttribPointer(gMirUV, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glEnableVertexAttribArray(gMirUV);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    glUniform1i(gMirSamp, 0);
    glUniform1f(gMirFlip, property_get_bool("persist.gammaos.nano.pspclock.mirrorflip", false) ? 1.0f : 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(gMirPos);
    glDisableVertexAttribArray(gMirUV);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    mPspClockAppTexValid = true;
    mPspClockAppFrameSeq++;   // fresh mirror frame -> advance the freeze gate
}

// Render-thread. Lifecycle + per-frame pump for the continuous mirror. Drains to the
// NEWEST queued frame (dropping older ones), imports it zero-copy, holds it one frame for
// GPU-read safety, then releases it on the next pump.
void NanoMenu::pspClockMirrorTick(bool want) {
    if (want && !gMirActive) {
        if (!pspClockMirrorStart()) { gMirFailed = true; return; }
        gMirFailed = false;
    } else if (!want && gMirActive) {
        pspClockMirrorStop();
        return;
    }
    if (!gMirActive || gMirConsumer == nullptr) return;

    // Release the buffer we held last frame (its GPU read has completed by now).
    if (gMirHasHeld) {
        gMirConsumer->releaseBuffer(gMirHeld, Fence::NO_FENCE);
        gMirHasHeld = false;
    }
    // Drain to the newest available buffer (mirror runs at SF's 60fps; keep only the latest).
    BufferItem item, newest; bool have = false;
    while (gMirConsumer->acquireBuffer(&item, 0, /*waitForFence=*/false) == NO_ERROR) {
        if (have) gMirConsumer->releaseBuffer(newest, Fence::NO_FENCE);
        newest = item; have = true;
    }
    if (!have) return;                       // no new frame this tick; keep the last texture

    // Import-rate throttle. The BufferQueue is ALWAYS drained above (so SF never
    // back-pressures the virtual display into the watchdog, and the surround stays LIVE
    // - it just updates at mirrorhz instead of 60). The expensive work - the game render
    // fence wait + the EGLImage import + the FBO blit - only runs at mirrorhz. When the
    // game is the bottleneck this is the biggest in-app fps lever: the fence wait blocks
    // the clock's render thread on the game's GPU frame, and importing at 30 instead of 60
    // lets the clock keep pace while the surround stays live at 30. Default 60 = full rate
    // (effectively every frame, since the in-app render loop sits below 60fps), which is the
    // standard; drop to 30 via the prop if the game is heavy enough to need the headroom.
    int mhz = property_get_int32("persist.gammaos.nano.pspclock.mirrorhz", 60);
    if (mhz > 0) {
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        int64_t nowNs = (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
        static int64_t sLastImportNs = 0;
        const int64_t minNs = 1000000000LL / mhz;
        if (sLastImportNs != 0 && (nowNs - sLastImportNs) < minNs) {
            gMirConsumer->releaseBuffer(newest, Fence::NO_FENCE);  // drop, keep last texture
            return;
        }
        sLastImportNs = nowNs;
    }

    if (newest.mFence != nullptr && newest.mFence != Fence::NO_FENCE)
        newest.mFence->wait(kCapFenceMs);
    pspClockMirrorImportAndBlit(newest.mGraphicBuffer);
    gMirHeld = newest; gMirHasHeld = true;   // hold one frame for GPU-read safety
}

// Render-thread ONLY. Starts/stops the detached worker to match the gate, refreshes
// the worker's binder inputs each frame (so a rotation/relaunch cannot leave a stale
// exclude handle -> self-capture, or a stale display token), and uploads the latest
// CPU frame into mPspClockAppTex. The mutex is held only for a pointer swap + scalars
// (microseconds) - NEVER across a binder call, a GL call, or a SW buffer lock, so it
// cannot stall the render thread into the ~8s watchdog.
void NanoMenu::pspClockAppCaptureTick() {
    // Freeze App Under Clock: once the game is SIGSTOP'd it produces no new frames, so stop the
    // mirror/worker and HOLD the last captured still - mPspClockAppTex stays valid, so the surround
    // and lens keep sampling it and the gyro parallax keeps panning it. Held right through the close
    // transition (until the overlay is fully gone), so no launcher/stale frame shows. Do NOT clear
    // the texture.
    if (mPspAppFrozen) {
        if (mPspClockCaptureRunning) { gPspCapRun.store(false, std::memory_order_release); mPspClockCaptureRunning = false; }
        if (gMirActive) pspClockMirrorStop();
        return;
    }
    // Diagnostic kill-switch: force the live-app SF capture OFF to A/B whether the
    // full-display captureDisplay is what stalls the game. persist.gammaos.nano.pspclock.nocap=1.
    const bool want = pspClockLiveAppEnabled()
                   && !property_get_bool("persist.gammaos.nano.pspclock.nocap", false)
                   && ((mOverlayMode && !mOverlayWallpaper) || pspClockAppSrcDebug());

    // Preferred path: the continuous virtual-display mirror (live 60fps, zero-copy). It
    // supersedes the captureDisplay worker below. If the mirror fails to start once we
    // fall through to the worker (never a hard black), and nomirror=1 forces the worker.
    if (pspClockMirrorEnabled() && !gMirFailed) {
        // The mirror owns live-app capture; make sure the legacy worker is fully stopped.
        if (mPspClockCaptureRunning) {
            gPspCapRun.store(false, std::memory_order_release);
            mPspClockCaptureRunning = false;
        }
        pspClockMirrorTick(want);
        return;   // mirror path handles the whole lifecycle for this frame
    }
    // Mirror disabled or failed to start: tear it down (if up) and run the worker path.
    if (gMirActive) pspClockMirrorStop();

    // ---- collect the current nano-owned layer handles (render thread) ----
    // Exclude the primary overlay layer AND every secondary wallpaper control that
    // may be on the captured display, so the capture is strictly the app underneath.
    // Recomputed every frame -> survives layer recreation on rotation/display change.
    auto collectExcludes = [&]() {
        std::vector<sp<IBinder>> h;
        if (mSf->mFlingerSurfaceControl != nullptr) {
            sp<IBinder> ph = mSf->mFlingerSurfaceControl->getHandle();
            if (ph != nullptr) h.push_back(ph);
        }
        for (const sp<SurfaceControl>& sc : mSf->mSecondaryWallpaperControls) {
            if (sc != nullptr) {
                sp<IBinder> sh = sc->getHandle();
                if (sh != nullptr) h.push_back(sh);
            }
        }
        return h;
    };

    // ---- lifecycle: start ----
    if (want && !mPspClockCaptureRunning) {
        // Only launch if no prior worker is still alive (join-free single-owner guard).
        if (!gPspCapAlive.load(std::memory_order_acquire) && mSf->mDisplayToken != nullptr) {
            std::vector<sp<IBinder>> excl = collectExcludes();
            {
                std::lock_guard<std::mutex> lk(gPspCapMutex);
                gPspCapFrameReady    = false;          // discard any stale frame
                gPspCapDisplayToken  = mSf->mDisplayToken;  // already the primary display token
                gPspCapExcludeHandles = std::move(excl);
                gPspCapWantW = 0; gPspCapWantH = 0;    // full display; lens samples a disc from it
            }
            gPspCapRun.store(true, std::memory_order_release);
            std::thread(&NanoMenu::pspClockCaptureWorker).detach();
            mPspClockCaptureRunning = true;
        }
    } else if (want && mPspClockCaptureRunning) {
        // Running: refresh the exclude set + token in case the layer/display changed.
        std::vector<sp<IBinder>> excl = collectExcludes();
        std::lock_guard<std::mutex> lk(gPspCapMutex);
        gPspCapDisplayToken   = mSf->mDisplayToken;
        gPspCapExcludeHandles = std::move(excl);
    }

    // ---- lifecycle: stop (gate dropped) ----
    if (!want && mPspClockCaptureRunning) {
        gPspCapRun.store(false, std::memory_order_release);   // worker exits on its own
        mPspClockCaptureRunning = false;
        // Keep mPspClockAppTex (last frame) so a brief gate flicker does not flash the
        // disc back to the wave; freed in pspClockReleaseGL / on process exit.
    }

    // ---- upload the newest CPU frame (if any) ----
    // Retained render-thread scratch: we swap it with the staging vector under the
    // mutex (O(1), no copy) and upload OUTSIDE the lock so the worker can produce the
    // next frame in parallel. Swapping (not clearing) hands the worker back a buffer
    // with capacity, avoiding a per-frame realloc on its side.
    static std::vector<uint8_t> sUpload;
    bool haveNew = false; int uw = 0, uh = 0;
    {
        std::lock_guard<std::mutex> lk(gPspCapMutex);
        if (gPspCapFrameReady && gPspCapW > 0 && gPspCapH > 0) {
            uw = gPspCapW; uh = gPspCapH;
            sUpload.swap(gPspCapStaging);   // O(1) hand-off (staging keeps sUpload's capacity)
            gPspCapFrameReady = false;
            haveNew = true;
        }
    }   // mutex released BEFORE the GL upload

    if (haveNew && (size_t)uw * uh * 4 <= sUpload.size()) {
        if (mPspClockAppTex == 0) glGenTextures(1, &mPspClockAppTex);
        glBindTexture(GL_TEXTURE_2D, mPspClockAppTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (uw != mPspClockAppTexW || uh != mPspClockAppTexH) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, uw, uh, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, sUpload.data());
            mPspClockAppTexW = uw; mPspClockAppTexH = uh;
            // Nearest-neighbour: keep the game content behind the clock crisp under the lens refraction.
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, uw, uh,
                            GL_RGBA, GL_UNSIGNED_BYTE, sUpload.data());
        }
        mPspClockAppTexValid = true;
        mPspClockAppFrameSeq++;   // fresh worker frame -> advance the freeze gate
    }
}

// The clock is off, or fully closed: the worker is told to stop and the mirror goes.
void NanoMenu::pspClockCaptureOff() {
    if (mPspClockCaptureRunning) {
        gPspCapRun.store(false, std::memory_order_release);
        mPspClockCaptureRunning = false;
    }
    if (gMirActive) pspClockMirrorStop();
}

}  // namespace android
