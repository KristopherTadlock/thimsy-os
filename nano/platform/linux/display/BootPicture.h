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
// The boot screen's picture in Nano's own first buffer (Linux). thimsy-splash shows it on the
// kernel's framebuffer until Nano takes the display; the modeset then puts Nano's buffer there, so
// the buffer holds the same picture, painted before the modeset (NanoMenuDrm.h
// sDrmPlatformSplashPaint), until the menu's first flip. In between, status() changes the line in
// the buffer that is showing.
//
// Only at a start: when the init scripts left their status and no Nano of this boot has shown its
// menu yet (kMenuShownKey, Display.h). Decided once, at the first paint, for the process. A Nano that
// comes back after a game paints nothing.
//
// Render thread only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Display.h"
#include "splash/NanoBootPack.h"

namespace nanolinux {
namespace display {

class BootPicture {
 public:
    struct Options {
        std::string packDir = "/usr/share/thimsy/boot";
        std::string statusFile = "/run/thimsy/boot/status";
        std::string fbconRotatePath = "/sys/class/graphics/fbcon/rotate";
        IoctlFn ioctl = nullptr;   // nullptr: ::ioctl
    };
    explicit BootPicture(Options options);
    BootPicture();

    // One screen's first buffer, before its modeset. The panel's turn is read here from its connector
    // (the display's own rotation is chosen after the splash), without the Screen Orientation row's
    // turn, as thimsy-splash shows it; a monitor is never turned. Nothing when the picture is not
    // wanted or its pack is not there: the buffer keeps its fill.
    void paint(int drmFd, uint32_t connectorId, bool monitor, const nanoboot::Surface& buffer);
    // The status line, a key of NanoBootStatus.h, in every buffer painted that is one of `lit`: a
    // display whose modeset failed has its buffer unmapped after paint(), and must not be written.
    void status(const char* key, const std::vector<nanoboot::Surface>& lit);
    // The menu's first flip has landed, or the buffers are about to go: no more painting.
    void finish();

    // The panel's turn from the sources the display itself uses, read on this connector.
    int turnOf(int drmFd, uint32_t connectorId) const;

 private:
    struct Target {
        nanoboot::Surface buffer;
        int rotation = 0;
    };
    bool wanted();

    Options options_;
    enum class State { NotAsked, On, Off } state_ = State::NotAsked;
    nanoboot::BootPack pack_;
    std::string lang_, key_;
    std::vector<Target> targets_;
};

}  // namespace display
}  // namespace nanolinux
