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

// The host's window: an offscreen surface of the pretend display's size (HostControl.h's DisplayConfig). The
// seam's functions are platform/android/WindowSurface.cpp's, the app's own. A frame shown on it is a present
// like DrmHost.cpp's: counted, captured when asked, paced and stopped at the barrier. The control lines
// "window" and "context" take it away, give it back and resize it (hostWindowControl). Only the host with the
// app's features opens it (THIMSY_NANO_FEATURES=android).
#define LOG_TAG "NanoHost"

#include "platform/host/Window.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <log/log.h>

#include <cutils/properties.h>
#include <malloc.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

#include "FrameCapture.h"
#include "HostControl.h"
#include "NanoFeatures.gen.h"
#include "platform/android/AppState.h"
#include "platform/android/WindowSurface.h"

// The GL stub's (nano/test/host/glstub), when the stub is what is linked.
extern "C" unsigned long glstub_draw_count(void) __attribute__((weak));
extern "C" long glstub_live_objects(void) __attribute__((weak));
extern "C" unsigned long glstub_stale_uses(void) __attribute__((weak));
extern "C" void glstub_lose_context(void) __attribute__((weak));
// AddressSanitizer's: what the program has allocated now.
extern "C" size_t __sanitizer_get_current_allocated_bytes(void) __attribute__((weak));

namespace nanohost {

namespace {

std::atomic<bool> gLoseContext{false};   // without the stub: the next frame says the context is lost
bool gBooted = false;                    // the render thread's

void windowEvent(const char* op, int width, int height, const std::string& more = {}) {
    event("window", "\"op\":" + jsonQuote(op) + ",\"w\":" + std::to_string(width) + ",\"h\":" +
                        std::to_string(height) + more);
}

void give(int width, int height) { nanoapp::windowGate().given(std::make_shared<int>(0), width, height); }

}  // namespace

void hostWindowStart() {
    const DisplayConfig display = displayConfig();
    give(display.width, display.height);
}

bool hostWindowControl(const std::string& op, int width, int height) {
    if (op == "lost") {
        const int64_t start = monotonicMs();
        const bool ok = nanoapp::windowGate().taken(std::chrono::seconds(10));
        windowEvent("lost", 0, 0, std::string(",\"let_go\":") + (ok ? "true" : "false") + ",\"ms\":" +
                                      std::to_string(monotonicMs() - start));
        return true;
    }
    if (op == "back" && width > 0 && height > 0) {
        give(width, height);
        return true;
    }
    if (op == "context_lost") {
        if (glstub_lose_context) glstub_lose_context();
        else gLoseContext = true;
        return true;
    }
    if (op == "count") {
        const size_t heap = __sanitizer_get_current_allocated_bytes ? __sanitizer_get_current_allocated_bytes()
                                                                    : mallinfo2().uordblks;
        windowEvent("count", 0, 0, ",\"objects\":" + std::to_string(glstub_live_objects ? glstub_live_objects() : -1) +
                                       ",\"stale\":" + std::to_string(glstub_stale_uses ? glstub_stale_uses() : 0) +
                                       ",\"heap\":" + std::to_string(heap));
        return true;
    }
#if NANO_HAS_STAYS_OPEN
    if (op == "app_away" || op == "app_front" || op == "app_low_memory") {
        op == "app_away" ? nanoapp::appAway() : op == "app_front" ? nanoapp::appFront() : nanoapp::appLowMemory();
        event("app", "\"op\":" + jsonQuote(op.substr(4)));
        return true;
    }
#endif
    return false;
}

}  // namespace nanohost

namespace nanoapp {

EGLSurface surfaceOn(EGLDisplay display, EGLConfig config, const WindowGate::Held& held) {
    const EGLint attribs[] = {EGL_WIDTH, held.width, EGL_HEIGHT, held.height, EGL_NONE};
    const EGLSurface surface = eglCreatePbufferSurface(display, config, attribs);
    if (surface != EGL_NO_SURFACE) {
        nanohost::windowEvent("open", held.width, held.height);
    }
    return surface;
}

Shown showFrame(EGLDisplay display, EGLSurface surface, int width, int height) {
    if (nanohost::gLoseContext.exchange(false)) return Shown::ContextLost;
    nanohost::PresentInfo info;
    info.slot = -1;
    info.width = (uint32_t)width;
    info.height = (uint32_t)height;
    info.draws = glstub_draw_count ? (int64_t)glstub_draw_count() : -1;
    const Shown shown = swapFrame(display, surface);   // nothing to swap, but it says when the context is lost
    if (shown != Shown::Yes) return shown;
    nanohost::present(info, [&](const std::string& path) {
        return nanohost::captureFramebuffer(0, (uint32_t)width, (uint32_t)height, false, path);
    });
    if (!nanohost::gBooted) {   // as DrmHost.cpp's splash: the ROM scan and every launch wait for the boot
        nanohost::gBooted = true;
        property_set("sys.boot_completed", "1");
    }
    return Shown::Yes;
}

}  // namespace nanoapp
