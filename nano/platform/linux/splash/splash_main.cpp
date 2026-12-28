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
// thimsy-splash: Thimsy's boot screen from the first moment the panel can show one until Nano's menu
// is on it (linux/docs/init.md, "The boot screen"). S00base starts it in the background, before the
// data partition is mounted, and nothing waits for it. It writes the kernel's framebuffer, which
// every program that takes the display covers and which the kernel shows again when that program lets
// go: so it is under Nano's own start too, and Nano paints the same picture into its first buffer
// (display/BootPicture.cpp).
//
// write(), not mmap(): a mapped page reaches the panel only through the kernel's deferred writeback,
// and turning the panel on is a call that takes as long as the panel does, so it gets a thread.
// Never an error to the init scripts: no framebuffer, no picture.

#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <string>
#include <thread>
#include <vector>

#include "NanoBacklight.h"
#include "splash/SplashCore.h"

namespace {

constexpr const char kDevice[] = "/usr/share/thimsy/device.json";
constexpr const char kFramebuffer[] = "/dev/fb0";
constexpr const char kPackDir[] = "/usr/share/thimsy/boot";
constexpr int64_t kFramebufferWaitMs = 5000;

volatile sig_atomic_t gStop = 0;
void onStop(int) { gStop = 1; }

int64_t nowMs() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void sleepMs(int64_t ms) {
    struct timespec t = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
    nanosleep(&t, nullptr);   // a signal ends it early
}

// boot/splash.log (S00base's redirection): the times since boot, for the boot clock.
void say(const std::string& what) {
    fprintf(stderr, "%lld.%03lld %s\n", (long long)(nowMs() / 1000), (long long)(nowMs() % 1000), what.c_str());
}

void writeAll(int fd, const uint8_t* p, size_t n, off_t at) {
    while (n > 0) {
        const ssize_t did = pwrite(fd, p, n, at);
        if (did < 0 && errno == EINTR) continue;
        if (did <= 0) return;
        p += did;
        at += did;
        n -= (size_t)did;
    }
}

}  // namespace

int main() {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onStop;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    const nanosplash::Panel panel = nanosplash::panelFrom(nanosplash::readSmall(kDevice, 1u << 20));
    int fd = -1;
    const int64_t until = nowMs() + (panel.named ? kFramebufferWaitMs : 0);
    while ((fd = open(kFramebuffer, O_RDWR | O_CLOEXEC)) < 0 && !gStop && nowMs() < until) sleepMs(10);
    if (fd < 0) {
        say("no framebuffer: no boot screen");
        return 0;
    }
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) != 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) != 0 ||
        !nanosplash::pixelsFit(var.bits_per_pixel, var.red.offset, var.green.offset, var.blue.offset) ||
        var.xres == 0 || var.yres == 0 || fix.line_length < var.xres * 4) {
        say("the framebuffer has other pixels than this program writes: no boot screen");
        return 0;
    }

    // The panel comes on beside the picture: the call returns when it is lit.
    std::thread([fd]() {
        ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
        say("the panel is on");
    }).detach();

    // The pack of the picture's own size; a screen with none shows the one there is, centred.
    const bool side = panel.rotation == 90 || panel.rotation == 270;
    const std::string size = std::to_string(side ? var.yres : var.xres) + "x" + std::to_string(side ? var.xres : var.yres);
    nanoboot::BootPack pack;
    if (!pack.load(std::string(kPackDir) + "/" + size + ".pack") && !pack.load(std::string(kPackDir) + "/default.pack"))
        say("no picture for " + size);

    std::vector<uint8_t> frame((size_t)var.yres * var.xres * 4);
    nanoboot::Surface s;
    s.pixels = frame.data();
    s.w = (int)var.xres;
    s.h = (int)var.yres;
    s.pitch = (size_t)var.xres * 4;
    const off_t origin = (off_t)var.yoffset * fix.line_length + (off_t)var.xoffset * 4;
    bool first = true;
    nanosplash::Splash::Out out;
    out.show = [&](int y, int rows) {
        if (fix.line_length == s.pitch) {
            writeAll(fd, frame.data() + (size_t)y * s.pitch, (size_t)rows * s.pitch, origin + (off_t)y * fix.line_length);
        } else {
            for (int r = y; r < y + rows; r++)
                writeAll(fd, frame.data() + (size_t)r * s.pitch, s.pitch, origin + (off_t)r * fix.line_length);
        }
        if (first) say("the boot screen is up (" + size + ", rotation " + std::to_string(panel.rotation) + ")");
        first = false;
    };
    out.backlight = [](int level) { android::nanobl::nanoBacklightSet(level); };
    nanosplash::Splash splash(nanosplash::Paths(), &pack, s, panel.rotation, out);
    while (!gStop && splash.tick(nowMs())) sleepMs(splash.waitMs(nowMs()));
    if (gStop) splash.clear();
    say(gStop ? "stopped" : "the menu is up");
    _exit(0);   // the panel's thread may still be in its call
}
