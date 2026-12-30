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

#include <mutex>
#include <string>

#include <cutils/properties.h>

#include "HostControl.h"

// eglSwapBuffers by its ABI (EGLBoolean is unsigned int, EGLDisplay and EGLSurface are pointers), as
// the GL stub defines it (nano/test/host/glstub/README.md): no EGL header is needed, so the fake also
// builds in check-headless-0, where those headers are not assumed (fake_overlaylayer_test).
extern "C" unsigned int eglSwapBuffers(void* dpy, void* surface);

namespace nanohost {

namespace {

std::mutex gMu;
nanoseam::overlaylayer::Book gBook;      // guarded by gMu

const char* boolText(bool b) { return b ? "true" : "false"; }

void overlayEvent(const char* op, bool applied, const std::string& more = std::string()) {
    std::string fields = std::string("\"op\":\"") + op + "\",\"applied\":" + boolText(applied);
    if (!more.empty()) fields += "," + more;
    event("overlay", fields);
}

// show() and hide() under gMu, shared with setCrop.
void showLocked() {
    const bool stale = gBook.created() && !gBook.shown() && gBook.framesSinceHide() == 0;
    const bool applied = gBook.show();
    overlayEvent("show", applied, std::string("\"stale\":") + boolText(applied && stale));
}

void hideLocked() { overlayEvent("hide", gBook.hide()); }

}  // namespace

nanoseam::overlaylayer::Book overlayLayerBook() {
    std::lock_guard<std::mutex> lock(gMu);
    return gBook;
}

void resetOverlayLayerForTest() {
    std::lock_guard<std::mutex> lock(gMu);
    gOverlayLayerAvailable = true;
    gBook = nanoseam::overlaylayer::Book();
}

}  // namespace nanohost

namespace nanoseam {
namespace overlaylayer {

using nanohost::gBook;
using nanohost::gMu;

bool available() { return nanohost::gOverlayLayerAvailable; }

bool needsComposer() { return false; }   // as Linux

// As Android: the scenarios' raises build as before. sys.thimsy.host.overlay_app_up 1: a platform that has the
// menu built behind the app, whose picture is up; 2: the app still loads.
AppBehind appBehind() {
    switch (property_get_int32("sys.thimsy.host.overlay_app_up", 0)) {
    case 0: return AppBehind::NotAsked;
    case 2: return AppBehind::Starting;
    default: return AppBehind::Up;
    }
}

// With that, as Linux; sys.thimsy.host.overlay_stays 1: as Android, whose overlay lives across launches.
bool endsWithApp() {
    return appBehind() != AppBehind::NotAsked && !property_get_bool("sys.thimsy.host.overlay_stays", false);
}

PressKeys pressKeys() { return {"sys.thimsy.padd.fn", "sys.thimsy.padd.fn_hold"}; }   // as Linux

bool create(const Spec& spec, Created* out) {
    if (out == nullptr) return false;
    *out = Created();
    std::lock_guard<std::mutex> lock(gMu);
    const bool made = nanohost::gOverlayLayerAvailable && gBook.create();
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
    nanohost::showLocked();
}

void hide(void* const* /*also*/, size_t /*alsoCount*/) {
    std::lock_guard<std::mutex> lock(gMu);
    nanohost::hideLocked();
}

// The crop is recorded ("crop": the rectangle, or "none" when it is empty), with a layer only; then
// the visibility goes as show() and hide() go, each with its own event.
void setCrop(int left, int top, int right, int bottom, Visibility vis) {
    std::lock_guard<std::mutex> lock(gMu);
    const bool cropped = right > left && bottom > top;
    nanohost::overlayEvent(
        "crop", gBook.created(),
        cropped ? "\"crop\":[" + std::to_string(left) + "," + std::to_string(top) + "," +
                      std::to_string(right) + "," + std::to_string(bottom) + "]"
                : std::string("\"crop\":\"none\""));
    if (vis == Visibility::Show) nanohost::showLocked();
    else if (vis == Visibility::Hide) nanohost::hideLocked();
}

void setOpaque(bool opaque) {
    std::lock_guard<std::mutex> lock(gMu);
    nanohost::overlayEvent("opaque", gBook.setOpaque(opaque),
                           std::string("\"opaque\":") + nanohost::boolText(opaque));
}

bool present(void* eglDisplay, void* eglSurface) {
    if (property_get_bool("sys.thimsy.host.overlay_no_hook", false)) {
        std::lock_guard<std::mutex> lock(gMu);
        if (gBook.created()) {
            nanohost::overlayEvent("frame", false);
            return false;
        }
    }
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gBook.present() && gBook.framesSinceHide() == 1)
            nanohost::overlayEvent("frame", true, "\"frames\":" + std::to_string(gBook.frames()));
    }
    return eglSwapBuffers(eglDisplay, eglSurface) != 0;   // EGL_TRUE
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
