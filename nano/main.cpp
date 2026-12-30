/*
 * Copyright (C) 2026 GammaOS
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

#define LOG_TAG "GammaOSNano"

#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm.h>
#include <drm_mode.h>

#include <binder/IPCThreadState.h>
#include <binder/ProcessState.h>
#include <cutils/properties.h>
#include <sys/resource.h>
#include <utils/Log.h>

#include "NanoBootSequence.h"
#include "NanoFfi.h"
#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "NanoMenuUtils.h"
#include "NanoOtaRules.h"
#include "NanoPlatform.h"
#include "NanoSoc.h"

using namespace android;

// Early DRM master fd, grabbed in main() on non-Qualcomm SoCs before
// HWC starts. On Qualcomm, this stays -1 (grab deferred to readyToRun).
int gEarlyDrmFd = -1;

// waitForSurfaceFlinger removed: readyToRun() handles SF wait internally
// when the SF path is needed (restart case). On the DRM boot path, SF is
// not required at all.

// The firmware's boot steps between sys.gammaos.nano.drm_active=0 and NanoMenu, which
// nanoBootSequence() runs there: binder's thread pool.
static void firmwareBootSteps() {
    sp<ProcessState> proc(ProcessState::self());
    ProcessState::self()->startThreadPool();
}

int main(int argc, char** argv) {
    // The platform first (docs/linux/IMPLEMENTATION.md B.6): before any thread and before
    // either NanoMenu (the overlay's too). The firmware platform never fails to start.
    nanoplat::install(nanoplat::createPlatform(nanoplat::PlatformArgs{argc, argv}));
    ALOGI("GammaOS Nano: %s", nanoffi::version().c_str());

    // Overlay XMB mode: invoked as `gammaos-nano --overlay` by the
    // gammaos-nano-overlay init service. This instance runs in the
    // full-Android context (SurfaceFlinger + WindowManager up) as a
    // translucent, background-blurred layer over the running app and is
    // toggled by the power-button hold. It must NOT grab DRM master and must
    // NOT touch menu_active /
    // kill_pkg (that would tear down the running app). See NanoMenuOverlay.cpp.
    bool overlayMode = false;
    for (int i = 1; i < argc; i++) {
        if (argv[i] && strcmp(argv[i], "--overlay") == 0) overlayMode = true;
    }
    if (overlayMode) {
        // NANO MODE ONLY. persist.gammaos.nano.overlay is a persist prop that stays 1
        // even after the user boots NORMAL Android (persist.bootanim.skip_nano != "0",
        // sys.gammaos.minimal_boot never raised), so the rc trigger can still start
        // this service there. Bail immediately - before readyToRun (which would
        // ctl.start bootanim, the random boot animation) and before any SF/nano setup.
        // The overlay service starts after boot_completed, so the persist prop is live.
        {
            char skipNano[PROPERTY_VALUE_MAX] = {};
            property_get("persist.bootanim.skip_nano", skipNano, "");
            if (strcmp(skipNano, "0") != 0) {
                ALOGI("GammaOS Nano: overlay mode but skip_nano='%s' (not nano mode), exiting",
                      skipNano);
                return 0;
            }
        }
        // GammaOS Nano: DRM-home XOR overlay backstop. The overlay must never run while
        // the DRM home owns the display. The DRM home exists only at the cold-boot home
        // (before the first app launch); after that it is gone for the session, and the
        // overlay is started by the app-launch handoff (gammaos-nano.rc) with
        // app_launched=1, or respawned with show_overlay=1. So if NEITHER app_launched
        // nor show_overlay is set, the DRM home is still the home and this overlay start
        // is premature/stray - exit (mirrors the stray-home guard on the non-overlay
        // branch below). Do NOT key on drm_active: the overlay never writes it.
        // An overlay that crashed while hidden behind an app Nano did not start (both
        // flags 0) is no stray: it ran before (overlay_ran) and the DRM home is gone.
        // Exiting there left init starting it again every 5 s, for nothing.
        char homeSvc[PROPERTY_VALUE_MAX] = {};
        property_get("init.svc.gammaos-nano", homeSvc, "");
        const bool overlayIsHome = property_get_bool("sys.gammaos.nano.overlay_ran", false) &&
                                   strcmp(homeSvc, "running") != 0;
        if (!overlayIsHome &&
            !property_get_bool("sys.gammaos.nano.app_launched", false) &&
            !property_get_bool("sys.gammaos.nano.show_overlay", false)) {
            ALOGI("GammaOS Nano: overlay started while the DRM home owns the display "
                  "(app_launched=0, show_overlay=0) - exiting so only the home runs");
            return 0;
        }
        // System Update started from this overlay as the home: it ended to give the flasher the
        // screen, and init starts it again as after a crash. Each start ends here until the
        // flasher does; the next one is then the home again.
        char flasher[PROPERTY_VALUE_MAX] = {};
        property_get("init.svc.gammaos-ota", flasher, "");
        if (nanoota::flasherHasScreen(flasher, property_get_bool("sys.gammaos.ota.staged", false))) {
            ALOGI("GammaOS Nano: overlay started while the system update has the screen, exiting");
            return 0;
        }
        // The overlay is the in-game power-hold XMB. It is summoned only while
        // an app is running (i.e. the home nano has already exited and
        // SurfaceFlinger + the app own the display), so it never fights the
        // home DRM-direct path. It runs in Nano mode and coexists with SF; the
        // SF surface setup in readyToRun waits for SurfaceFlinger to be up.
        ALOGI("GammaOS Nano: starting in OVERLAY mode (SF window, no DRM master)");
        setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_DISPLAY);
        // Do NOT write sys.gammaos.nano.drm_active here. It is a global,
        // single-writer signal for "a nano DRM-direct renderer owns the
        // panel", set by the home (1 at splash, 0 on drmStop). The overlay
        // is a resident SF process that starts
        // AFTER the DRM home and would clobber the home's 1 back to 0,
        // which (among other things) defeats the volume/brightness
        // indicator suppression that keys on this prop. The overlay never
        // touches DRM, so it has no business owning this signal.

        sp<ProcessState> proc(ProcessState::self());
        ProcessState::self()->startThreadPool();

        sp<NanoMenu> nano = new NanoMenu();
        nano->setOverlayMode(true);
        // No menu thread: end, so init starts the overlay again (as nanoBootSequence ends the home).
        const status_t started = nano->run("GammaOSNanoOverlay", PRIORITY_DISPLAY);
        if (started != NO_ERROR) {
            ALOGE("GammaOS Nano overlay: the menu thread did not start (%d); exiting", (int)started);
            _exit(1);
        }

        ALOGI("GammaOS Nano overlay running. Joining thread pool.");
        IPCThreadState::self()->joinThreadPool();
        return 0;
    }

    // GammaOS: single-instance handover. In overlay_home mode the SF overlay
    // becomes the home the moment anything is launched after cold boot, and the
    // DRM-home service is oneshot+disabled - so if this non-overlay instance
    // comes up while a game is running (app_launched) or the overlay already
    // owns the home (show_overlay), it is a STRAY second instance. It must not
    // run: two processes reading the same ungrabbed evdev nodes fight over input
    // (the stray navigates/launches on its hidden menu and grabs the gamepad via
    // the post-loop EVIOCGRAB, freezing the overlay), and its readyToRun clears
    // sys.gammaos.nano.drop_input, breaking the overlay's app isolation. Exit
    // before any setup; oneshot keeps us down so only the overlay remains. The
    // cold-boot home (app_launched=0, show_overlay=0) and the in-process
    // Quick Resume path (where this instance legitimately renders the game)
    // are excluded, so the real cold-boot launcher still runs.
    if (property_get_bool("persist.gammaos.nano.overlay_home", false) &&
        !property_get_bool("persist.gammaos.nano.qr_prepared", false) &&
        (property_get_bool("sys.gammaos.nano.app_launched", false) ||
         property_get_bool("sys.gammaos.nano.show_overlay", false))) {
        // show_overlay alone only proves an overlay owns the home if one is alive
        // (or has run this boot, so the rc respawn rule brings it back). After a
        // DRM-direct session the overlay never ran: nothing else will ever paint
        // the panel, so exiting here leaves the user on the last game frame with
        // no home (seen after Quick Resume boots, where a teardown fault
        // raised the flag). Treat that as a stale flag: clear it and
        // carry on as the DRM home.
        const bool appUp = property_get_bool("sys.gammaos.nano.app_launched", false);
        char svc[PROPERTY_VALUE_MAX] = {};
        property_get("init.svc.gammaos-nano-overlay", svc, "");
        const bool overlayAlive = (strcmp(svc, "running") == 0) ||
                                  property_get_bool("sys.gammaos.nano.overlay_ran", false);
        if (appUp || overlayAlive) {
            ALOGI("GammaOS Nano: overlay already owns the home in overlay_home mode "
                  "(app_launched/show_overlay set) - this DRM-home respawn is a stray, "
                  "exiting so only the overlay runs (oneshot keeps us down)");
            return 0;
        }
        ALOGW("GammaOS Nano: show_overlay set but no overlay is alive (svc=%s) and no app "
              "is up - stale flag, clearing it and running as the DRM home", svc);
        property_set("sys.gammaos.nano.show_overlay", "0");
        property_set("sys.gammaos.nano.overlay_wallpaper", "0");
        property_set("sys.gammaos.nano.qs_summon", "0");
    }

    // Grab DRM master early on non-Qualcomm SoCs to beat HWC.
    // On Qualcomm SDE (NanoSoc.h isQualcomm), SET_MASTER
    // disrupts the backlight controller even without modeset, so we
    // defer the grab to readyToRun() (after skip_nano check). On
    // other SoCs (Rockchip, MediaTek), SET_MASTER is safe and we
    // need it early because HWC grabs master before readyToRun().
    {
        char platform[PROPERTY_VALUE_MAX] = {};
        property_get("ro.board.platform", platform, "");
        char hardware[PROPERTY_VALUE_MAX] = {};
        property_get("ro.hardware", hardware, "");
        // GammaOS Nano: force-SurfaceFlinger home. On SoCs whose HWComposer relies on
        // IMPLICIT DRM master and never calls drmSetMaster (Unisoc/Spreadtrum
        // ums*/sc9*/sharkl*), a DRM-direct nano home that grabs card0 master starves
        // the composer's init modeset and, worse, the composer cannot RECLAIM master
        // after nano drops it at the app handoff -> the panel freezes on nano's last
        // frame. Run the whole nano home through SurfaceFlinger instead, so the
        // composer always owns the panel and nano composites as an ordinary SF layer.
        // persist.gammaos.nano.force_sf=1 is an explicit override; the SoC match is the
        // default-on. (persist props are not loaded this early, so main() keys on the
        // SoC string; the persist override is also honored later in readyToRun.)
        const bool forceSf = property_get_bool("persist.gammaos.nano.force_sf", false) ||
                             nanosoc::isUnisoc(platform);
        const bool isQualcomm = nanosoc::isQualcomm(platform, hardware);
        if (forceSf) {
            ALOGI("GammaOS Nano: force-SF home (platform='%s'), NOT grabbing DRM "
                  "master; SurfaceFlinger/HWComposer own the panel, nano composites "
                  "via a SurfaceFlinger layer", platform);
        } else if (!isQualcomm) {
            // Bounded wait for /dev/dri/card0. On render-only DRM nodes
            // (e.g. Allwinner A133 + PowerVR Rogue, where /dev/dri/card0
            // is the GPU device with NO KMS / no CRTCs and the display
            // is driven through the sunxi /dev/disp character device by
            // hwcomposer.ceres.so) the early SET_MASTER grab buys us
            // nothing — drmEarlySplash will fail in readyToRun anyway
            // because MODE_GETRESOURCES returns count_crtcs==0. Cap the
            // poll at 600 ms so devices that never expose KMS don't
            // burn boot time waiting for a card that, even if it shows
            // up, won't be useful for direct rendering. Devices with
            // proper KMS (Rockchip, MediaTek non-A133) typically have
            // card0 ready before gammaos-nano even starts, so this cap
            // does not regress them. After the poll, peek
            // MODE_GETRESOURCES; if count_crtcs is 0 we skip SET_MASTER
            // entirely and close the fd, leaving the SF path alone.
            int fd = -1;
            int polls = 0;
            for (int i = 0; i < 60; i++) {
                fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
                if (fd >= 0) break;
                usleep(10000);
                polls++;
            }
            if (fd >= 0) {
                struct drm_mode_card_res res = {};
                int hasCrtcs =
                    (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) == 0 &&
                     res.count_crtcs > 0);
                if (!hasCrtcs) {
                    ALOGI("GammaOS Nano: /dev/dri/card0 has no CRTCs "
                          "(render-only DRM node, e.g. PVR on A133); "
                          "skipping early DRM master grab");
                    close(fd);
                } else if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) == 0) {
                    gEarlyDrmFd = fd;
                    ALOGI("GammaOS Nano: early DRM master fd=%d after %d polls (%dms)",
                          fd, polls, polls * 10);
                } else {
                    ALOGW("GammaOS Nano: SET_MASTER failed after %d polls: %s",
                          polls, strerror(errno));
                    close(fd);
                }
            } else {
                ALOGW("GammaOS Nano: card0 not found after %d polls (600ms)", polls);
            }
        } else {
            ALOGI("GammaOS Nano: Qualcomm SoC (%s), deferring DRM grab", platform);
        }
    }

    sp<NanoMenu> nano = nanoBootSequence(firmwareBootSteps);

    ALOGI("GammaOS Nano running. Joining thread pool.");

    IPCThreadState::self()->joinThreadPool();

    return 0;
}
