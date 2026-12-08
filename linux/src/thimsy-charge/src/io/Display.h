// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The built-in panel through KMS with one dumb buffer (libdrm, MIT): no GPU, no compositor. Nano is
// not running, so this program is the DRM master. The panel is the first connected connector of an
// internal kind (DSI, eDP, LVDS, DPI), else the first connected one, at its preferred mode; on()
// sets the CRTC to the buffer, off() disables the CRTC (the panel driver takes its backlight with
// it; main.cpp also sets bl_power, io/Power.h). A buffer drawn while the CRTC is off shows at the
// next on().
#pragma once

#include <xf86drmMode.h>

#include <cstdint>
#include <memory>
#include <string>

namespace thimsy {
namespace charge {

class Display {
 public:
    // card: a /dev/dri/cardN path, or "" for the first card with a connected connector. Paths are
    // under root.
    static std::unique_ptr<Display> open(const std::string& root, const std::string& card, std::string* err);
    ~Display();
    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;

    int width() const { return width_; }
    int height() const { return height_; }
    int stridePixels() const { return static_cast<int>(pitch_ / 4); }
    uint32_t* pixels() { return static_cast<uint32_t*>(map_); }
    const std::string& name() const { return name_; }

    // Shows the buffer. Retries for up to 2 s while another process still holds the display (a
    // charge screen of an earlier session being killed).
    bool on(std::string* err);
    bool off(std::string* err);

 private:
    Display() = default;

    int fd_ = -1;
    uint32_t connector_ = 0;
    uint32_t crtc_ = 0;
    uint32_t fb_ = 0;
    uint32_t handle_ = 0;
    uint32_t pitch_ = 0;
    uint64_t size_ = 0;
    void* map_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    std::string name_;
    drmModeModeInfo mode_{};
};

}  // namespace charge
}  // namespace thimsy
