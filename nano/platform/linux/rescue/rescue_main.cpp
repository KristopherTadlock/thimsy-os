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

// thimsy-rescue (RESCUE, W40-D13; docs/linux/overlay.md 8.1): the CPU Quick Menu for Linux, run by
// the stage beside `nano --overlay` for every launch. Android's nano-rescue loop (rescue/
// nano_rescue.cpp) over Linux's Env, Actions and Clock (RescueLinux.h), the plane hook's buffers
// (RescueSocket.h) and padd's tap (InputPolicy.h's lease, which is setDropInput). It links no EGL,
// GLES or GBM, so a GPU the game wedged cannot stop it. Its text is nano-rescue's too
// (NanoRescueText.h): FreeType and Nano's translations for persist.sys.locale, the bitmap font in
// English when no font loads.
//
// The loop wakes on the tap and every kTickMs while the core wants ticks, else every kIdleMs, when it
// reads the summon keys and the function button's published hold (Linux has no property watcher;
// padd mirrors the summon into them and publishes the hold, CU-W40-D13-4), so a 2 s hold is seen
// within kIdleMs of its time even while nothing is up.

#define LOG_TAG "ThimsyRescue"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>

#include <vector>

#include <log/log.h>

#include "InputPolicy.h"
#include "NanoCpuRaster.h"
#include "NanoDeviceKeys.h"
#include "NanoRescueAsyncSurface.h"
#include "NanoRescueInput.h"
#include "NanoRescueText.h"
#include "rescue/RescueLinux.h"
#include "rescue/RescueSocket.h"

namespace {

// How often the summon keys and the heartbeat are read while nothing is up (Linux has no property
// watcher to wake the loop, as Android's does).
constexpr int kIdleMs = 100;

// The folders of the text's fonts (NanoRescueText.h FontDirs): Android's names, which the image
// carries as links to the shipped assets and fonts.
const android::nanorescuetext::FontDirs kFontDirs = {"/system/etc/nano_xmb/fonts", "/system/fonts"};

}  // namespace

int main() {
    using namespace nanolinux::rescue;
    namespace nrc = android::nanorescuecore;
    signal(SIGPIPE, SIG_IGN);
    ALOGI("starting");

    // padd's tap, leased only while the menu is up (Actions::setDropInput). No standby connection:
    // the summon chord is the overlay's, so padd must never hand this program the lease for it.
    nanolinux::input::LinuxInputPolicy input{nanolinux::input::Options()};
    Options opt;
    opt.dropInput = [&input](bool on) { input.silenceGamePad(on); };
    opt = withDefaults(std::move(opt));

    SockBackend backend;
    if (!backend.ok()) {
        ALOGE("cannot serve %s: %s", kRescueSock, strerror(errno));
        return 1;
    }
    nrc::AsyncSurface surface(backend, backend.geometry());
    LinuxEnv env(opt);
    LinuxActions actions(opt);
    MonoClock clock;
    // The user's language, as nano-rescue draws it; loaded before mlockall, so the fonts and
    // translations are in locked memory while a game has the system stalled.
    android::nanorescuetext::Text text;
    std::string locale = opt.prop("persist.sys.locale");   // "" is Nano's default, en-US
    const std::string lang = android::nanorescuetext::loadLocale(text, locale, kFontDirs);
    ALOGI("text: %zu font(s) for %s", text.faceCount(), lang.c_str());
    nrc::Core core(clock, surface, env, actions, text,
                   [&text](const char* key) { return text.translate(key); });
    // The tap's events are padd's, read by their print (NanoAbxy), so the shared device keys name the
    // function button and Back as Nano's menu reads them.
    TapKeys tapKeys([](int c) { return android::devkeys::isFunctionCode(c); },
                    [](int c) { return c == KEY_BACK || android::devkeys::current().isBack(c); });
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) ALOGW("mlockall: %s", strerror(errno));
    ALOGI("ready");

    std::vector<struct input_event> events;
    for (;;) {
        struct pollfd p = {input.silenced() ? input.tapFd() : -1, POLLIN, 0};
        const int timeout = core.wantsTick() ? (int)nrc::kTickMs : kIdleMs;
        (void)poll(&p, 1, timeout);  // an fd of -1 is skipped: a plain wait
        const int64_t now = clock.nowMs();
        events.clear();
        const bool leased = input.silenced();
        tapKeys.leased(leased);  // a new lease starts from a forgotten tap (TapKeys)
        if (leased) input.readTap(&events);
        for (const struct input_event& e : events) {
            // Not an event from before the menu opened, nor the release of the press that opened it.
            const int64_t evMs = (int64_t)e.input_event_sec * 1000 + e.input_event_usec / 1000;
            const auto key = tapKeys.key(e.type, e.code, e.value, now, evMs, core.shown(), core.openedAtMs());
            if (key) core.key(*key);
        }
        core.tick();
        if (!core.shown()) {
            // A language change: its translations and fonts, while nothing is on screen (as
            // nano-rescue; Linux has no property watcher, so the idle tick reads the key).
            const std::string loc = opt.prop("persist.sys.locale");
            if (loc != locale) {   // cleared is en-US again, as nano-rescue reads it
                locale = loc;
                const std::string lang = android::nanorescuetext::loadLocale(text, locale, kFontDirs);
                ALOGI("text: %zu font(s) for %s", text.faceCount(), lang.c_str());
            }
        }
    }
    return 0;
}
