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

// The host's fake overlay layer (FakeOverlayLayer.h).

#define LOG_TAG "NanoHost"

#include "FakeOverlayLayer.h"

#include <EGL/egl.h>

#include <mutex>
#include <string>

#include "HostControl.h"

namespace nanohost {

namespace {

std::mutex gMu;
bool gAvailable = true;                  // guarded by gMu
nanoseam::overlaylayer::Book gBook;      // guarded by gMu

const char* boolText(bool b) { return b ? "true" : "false"; }

void overlayEvent(const char* op, bool applied, const std::string& more = std::string()) {
    std::string fields = std::string("\"op\":\"") + op + "\",\"applied\":" + boolText(applied);
    if (!more.empty()) fields += "," + more;
    event("overlay", fields);
}

}  // namespace

void setOverlayLayerAvailable(bool available) {
    std::lock_guard<std::mutex> lock(gMu);
    gAvailable = available;
}

nanoseam::overlaylayer::Book overlayLayerBook() {
    std::lock_guard<std::mutex> lock(gMu);
    return gBook;
}

void resetOverlayLayerForTest() {
    std::lock_guard<std::mutex> lock(gMu);
    gAvailable = true;
    gBook = nanoseam::overlaylayer::Book();
}

}  // namespace nanohost

namespace nanoseam {
namespace overlaylayer {

using nanohost::gAvailable;
using nanohost::gBook;
using nanohost::gMu;

bool available() {
    std::lock_guard<std::mutex> lock(gMu);
    return gAvailable;
}

bool create(const Spec& spec, Created* out) {
    if (out == nullptr) return false;
    *out = Created();
    std::lock_guard<std::mutex> lock(gMu);
    const bool made = gAvailable && gBook.create();
    nanohost::overlayEvent("create", made, "\"width\":" + std::to_string(spec.width) +
                                               ",\"height\":" + std::to_string(spec.height));
    if (!made) return false;
    // No native window: the caller keeps the window surface it has (the host's pbuffer), as Linux's
    // layer will (OverlayLayer.h).
    out->width = spec.width;
    out->height = spec.height;
    return true;
}

bool ready() {
    std::lock_guard<std::mutex> lock(gMu);
    return gBook.created();
}

void show() {
    std::lock_guard<std::mutex> lock(gMu);
    const bool stale = gBook.created() && !gBook.shown() && gBook.framesSinceHide() == 0;
    const bool applied = gBook.show();
    nanohost::overlayEvent("show", applied, std::string("\"stale\":") + nanohost::boolText(applied && stale));
}

void hide(void* const* /*also*/, size_t /*alsoCount*/) {
    std::lock_guard<std::mutex> lock(gMu);
    nanohost::overlayEvent("hide", gBook.hide());
}

void setOpaque(bool opaque) {
    std::lock_guard<std::mutex> lock(gMu);
    nanohost::overlayEvent("opaque", gBook.setOpaque(opaque),
                           std::string("\"opaque\":") + nanohost::boolText(opaque));
}

bool present(void* eglDisplay, void* eglSurface) {
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gBook.present() && gBook.framesSinceHide() == 1)
            nanohost::overlayEvent("frame", true, "\"frames\":" + std::to_string(gBook.frames()));
    }
    return eglSwapBuffers(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLSurface>(eglSurface)) == EGL_TRUE;
}

Gate gamePauseGate() {
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (!gBook.created()) return Gate();
    }
    return [](bool on) {
        std::lock_guard<std::mutex> lock(gMu);
        if (!gBook.created()) return false;
        nanohost::overlayEvent("gate", gBook.gate(on), std::string("\"on\":") + nanohost::boolText(on));
        return true;
    };
}

void destroy() {
    // Every Nano's teardown calls it; only a process that made a layer has an event.
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.destroy()) nanohost::overlayEvent("destroy", true);
}

}  // namespace overlaylayer
}  // namespace nanoseam
