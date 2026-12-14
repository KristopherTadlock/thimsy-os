// GammaRGB "Follow Screen" sampler for nano's DRM-render mode.
//
// When gammaos-nano owns the panel directly (DRM master), SurfaceFlinger no
// longer composites the visible frame, so its GammaRgbSampler readback would
// only see black. This module makes nano sample its OWN just-presented frame -
// the AHardwareBuffer it renders into is allocated CPU_READ_OFTEN (linear
// RGBA), so we lock it and strided-sample straight from memory with zero GPU
// cost (no glReadPixels, no downscale pass). The pixel-to-colour maths are the
// shared gammargb::selectFromPixels pipeline, byte-identical to the SF sampler,
// so LED colour fidelity matches exactly. gammargb consumes the published
// persist.gammaos.primary.rgb_hex and fades to it, so publishing at rgb.fps is
// smooth without a sampler-side fade loop.
//
// Gated strictly to: DRM mode AND rgb.enable AND gammargb.control!=off AND
// rgb.effect=="follow" AND screen on. Any other mode leaves the prop alone so
// the static/hardware-effect paths (owned by gammargb / the SF sampler) are
// untouched.
//
// The gate, the keys, the pacing and the fade are shared code (NanoRgbFollow.h),
// and where the colour goes is the platform's (platform/seams/RgbFollow.h): on
// Linux, thimsy-session's Leds module reads sys.thimsy.leds.follow and fades
// itself (W40-D12, docs/linux/DECISIONS.md CU-W40-D12). This file finds and
// locks Nano's last presented frame; Linux's GBM back end locks its linear
// buffer for reading (platform/linux/display/DrmBuffersGbm.cpp).

#include <time.h>

#include "NanoMenuDrm.h"          // AHB ring globals + sDrmActive, <android/hardware_buffer.h>
#include "NanoRgbFollow.h"        // the shared gate, keys, pipeline and pacing
#include "platform/seams/RgbFollow.h"

namespace android {

namespace {

double nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

nanorgbfollow::Follower sFollower;

// Lock the most-recently-presented AHB ring slot (GPU-complete, being scanned
// out) and strided-sample it through the shared selection + brightness
// pipeline. sRingPresentIdx points at the NEXT slot to flip, so the last flipped
// is sRingPresentIdx-1. Returns false (caller holds the previous colour) on any
// miss. This is the only expensive step; the caller paces it at rgb.fps.
bool sampleTarget(int& R, int& G, int& B) {
    if (sRingPrimedCount < 2) return false;
    const int idx = (sRingPresentIdx - 1 + AHB_RING_DEPTH) % AHB_RING_DEPTH;
    AHardwareBuffer* ahb = sAhbRingPrimary[idx].ahb;
    if (!ahb) return false;

    AHardwareBuffer_Desc desc = {};
    AHardwareBuffer_describe(ahb, &desc);
    if (desc.width == 0 || desc.height == 0 || desc.stride == 0) return false;

    void* addr = nullptr;
    if (AHardwareBuffer_lock(ahb, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                             -1 /*no fence: slot is complete*/, nullptr, &addr) != 0 || !addr) {
        return false;
    }

    const int rowBytes = (int)desc.stride * 4;   // stride is in pixels, RGBA8888
    const bool ok = nanorgbfollow::colourOf((const uint8_t*)addr, (int)desc.width, (int)desc.height,
                                            rowBytes, nanoseam::rgbfollow::screenLevel(), R, G, B);
    AHardwareBuffer_unlock(ahb, nullptr);
    return ok;   // false: blank/secure frame
}

} // namespace

// Called once per home render iteration (after present) on the render thread.
// Cheap early-out in every non-follow / non-DRM case.
void nanoRgbFollowSample() {
    if (!sDrmActive) return;

    // Gating: only drive the colour in genuine Follow-Screen mode. The keys first and the screen's
    // state only when they say Follow Screen, as nano-144's gate read them: with the LEDs off or on
    // another effect, a frame reads no screen state.
    if (!nanorgbfollow::followOn(nanoseam::rgbfollow::gateDefaults(), true) ||
        !nanoseam::rgbfollow::screenOn()) {
        sFollower.reset();   // republish immediately when follow resumes
        return;
    }

    sFollower.tick(nowMs(), nanorgbfollow::readRates(), nanoseam::rgbfollow::rampHere(),
                   [](int& R, int& G, int& B) { return sampleTarget(R, G, B); },
                   [](const std::string& hex) { nanoseam::rgbfollow::publish(hex); });
}

} // namespace android
