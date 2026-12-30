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

// thimsy-nano's main() (docs/linux/IMPLEMENTATION.md B.7, G9, G7-main): the Linux build links this
// file instead of nano/main.cpp. thimsy-session starts it (linux/docs/session.md) as the user nano
// (Session.cpp kNanoRunsAsNano), in its own mount namespace, with stdout and stderr in
// /run/thimsy/log/nano/nano.log.
//
// It sets up the platform before any thread exists, installs the Linux platform
// (LinuxPlatform.cpp), then runs main.cpp's boot steps through the shared nanoBootSequence()
// (NanoBootSequence.cpp: the display priority, drm_active=0, NanoMenu and its thread). What
// main.cpp does around that sequence is firmware-only:
//
//   main.cpp                                          here
//   --overlay (the in-game SurfaceFlinger overlay)    accepted when thimsy-stage started it
//                                                     (THIMSY_STAGE_SOCK and THIMSY_OVERLAY_SOCK
//                                                     set; OVERLAY-NANO, revises G9-17), else exit 0:
//                                                     runOverlayInstance() below. Its guards
//                                                     (skip_nano, app_launched, the flasher that has
//                                                     the screen) are Android's: the stage starts it
//                                                     only for a running game
//   overlay_home stray-instance guard                 left out: the overlay here is never the
//                                                     home, and the session starts the home only once
//                                                     the stage, and its overlay, have gone
//   early DRM master grab on /dev/dri/card0           left out: no HWComposer to beat; readyToRun's
//                                                     drmEarlySplash opens and takes the card itself
//                                                     (gEarlyDrmFd stays -1, as on Qualcomm)
//   firmwareBootSteps(): binder's thread pool        left out: nanoBootSequence(nullptr) (no binder)
//   IPCThreadState::joinThreadPool()                  NanoMenu::join(): on Android the process ends
//                                                     in threadLoop's stopProcess(); here main
//                                                     ends when the thread ends, once it has
//                                                     started the game a launch queued and left it
//                                                     running (G7-launch-b; linux-host-impls-1)
//
// tools/nano-tree/tests/test_main_linux.py fingerprints main.cpp's main() and firmwareBootSteps(),
// so a change there is reviewed against this list.
//
// `nano --overlay` (docs/linux/overlay.md 4.4, 7.4; DECISIONS.md CU-OVERLAY-NANO): thimsy-stage forks
// it parked for each launch, with THIMSY_STAGE_SOCK and THIMSY_OVERLAY_SOCK, its log on
// /run/thimsy/log/nano/overlay.log and RLIMIT_RTPRIO 2 (the overlay's SCHED_FIFO 2 while shown, which
// overlayShow sets as on Android). Before any thread: the store; sys.thimsy.overlay.process=1
// (Cap::OverlayApps; the home writes 0); and the plane, which serves overlay.sock from now on so a
// fast game's hook finds it (display/DisplayOverlayPlane.h). EGL's default display is Mesa's surfaceless
// one, as the home's, so the overlay is never the master of the card the game holds (EglWraps.cpp). Then the
// platform, and NanoMenu in overlay mode, as main.cpp's overlay branch makes it (no drm_active write:
// that is the home's signal). The parked overlay sleeps in the shared park (overlayGpuPark,
// overlayPageOutSelf; the 60 MB parked target of overlay.md 7.4 is check S7). A launch request from
// the overlay is not acted on here (the launcher's handler is the home's): a launch over a game is
// OVERLAY-QM's and KEEPRUN's.

#define LOG_TAG "ThimsyNano"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <utility>

#include <log/log.h>
#include <nanocompat/nanocompat.h>
#include <utils/StrongPointer.h>
#include <utils/Thread.h>

#include <cutils/properties.h>

#include "ControlKeys.h"
#include "GamePause.h"
#include "Emulators.h"   // publishAppsListed (W40-D10)
#include "Launcher.h"
#include "MonitorModes.h"   // cleanExit
#include "NanoBootSequence.h"
#include "NanoDsLayoutApply.h"   // setParkedProvision's two steps
#include "NanoHotkeys.h"
#include "NanoMenu.h"
#include "NanoPlatform.h"
#include "Programs.h"   // setChangeHandler
#include "SmallPages.h"
#include "display/Display.h"   // setHookLinked
#include "display/DisplayOverlayPlane.h"
#include "display/OverlayRgbFollow.h"
#include "platform/seams/RgbFollow.h"

using namespace android;

// main.cpp's global, read once by NanoMenu::readyToRun (NanoMenu.cpp): -1, so it opens the card.
int gEarlyDrmFd = -1;

namespace {

constexpr const char* kPersistFile = "/storage/.config/thimsy/persist.props";
constexpr const char* kRunDir = "/run/thimsy/props";
// The keyboard bridge games and apps ask through (S00base makes it, group library's).
constexpr const char* kOskDir = "/run/thimsy/osk";
constexpr const char* kLogFile = "/run/thimsy/log/nano/nano.log";
constexpr const char* kOverlayLogFile = "/run/thimsy/log/nano/overlay.log";   // thimsy-stage's file for it

bool hasArg(int argc, char** argv, const char* want) {
    for (int i = 1; i < argc; i++)
        if (argv[i] && strcmp(argv[i], want) == 0) return true;
    return false;
}

bool envSet(const char* name) {
    const char* v = getenv(name);
    return v != nullptr && *v != '\0';
}

// The overlay's realtime limit: overlayShow raises its render thread to SCHED_FIFO 2 (as Android's
// NanoMenuOverlay.cpp does), which a non-root process may only within RLIMIT_RTPRIO.
void logRealtimeLimit() {
    struct rlimit rl;
    if (getrlimit(RLIMIT_RTPRIO, &rl) != 0) return;
    if (geteuid() != 0 && rl.rlim_cur < 2)
        ALOGW("--overlay: RLIMIT_RTPRIO is %llu: the SCHED_FIFO 2 boost while shown will be refused",
              static_cast<unsigned long long>(rl.rlim_cur));
    else
        ALOGI("--overlay: RLIMIT_RTPRIO %llu", static_cast<unsigned long long>(rl.rlim_cur));
}

// Before any thread, in the overlay process: the plane serves overlay.sock. false when overlay.sock
// cannot be served (the stage starts it again).
bool prepareOverlay() {
    nanolinux::overlayplane::Options o;   // the sockets from the environment, the timeout from launch.json
    // Follow Screen over the game (W40-D12b): the shared rules, and the Linux seam's keys and colour.
    nanolinux::overlayfollow::Env follow;
    follow.request = [] {
        return nanorgbfollow::readGameRequest(nanoseam::rgbfollow::gateDefaults(), nanoseam::rgbfollow::screenOn());
    };
    follow.screenLevel = [] { return nanoseam::rgbfollow::screenLevel(); };
    follow.publish = [](const std::string& hex) { nanoseam::rgbfollow::publish(hex); };
    follow.rampHere = nanoseam::rgbfollow::rampHere();
    o.follow = std::make_shared<nanolinux::overlayfollow::GameFollow>(std::move(follow));
    if (!nanolinux::overlayplane::enableOverlayProcess(o, nanolinux::overlayplane::createEglGpu)) return false;
    // DC Dimming Emulation over the game raises the backlight only while a hook dims the picture.
    nanolinux::display::setHookLinked([] {
        nanolinux::overlayplane::PlaneLayer* plane = nanolinux::overlayplane::processPlane();
        return plane != nullptr && plane->connected();
    });
    logRealtimeLimit();
    return true;
}

// The overlay's NanoMenu, as main.cpp's overlay branch makes it (overlay mode, the display priority,
// its own thread name), then its end. Its threadLoop ends when the process is told to (the stage's
// SIGTERM, which the shared handler turns into an exit) or when it cannot start.
int runOverlayInstance() {
    ALOGI("Thimsy Nano starting in overlay mode (no card: the plane hook shows the menu)");
    setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_DISPLAY);
    sp<NanoMenu> overlay = new NanoMenu();
    overlay->setOverlayMode(true);
    overlay->run("ThimsyNanoOverlay", PRIORITY_DISPLAY);
    overlay->join();
    overlay.clear();
    nanolinux::overlayplane::stopOverlayProcess();   // the socket file goes with the process
    nanolinux::controlkeys::uninstall();
    ALOGI("Thimsy Nano overlay: menu thread ended, exiting");
    nanocompat::endProcess(0);   // as main() below
}

}  // namespace

int main(int argc, char** argv) {
    // `nano --overlay` only as thimsy-stage starts it (overlay.md 4.4): both sockets in the environment.
    const bool overlayMode = hasArg(argc, argv, "--overlay");
    if (overlayMode && !(envSet(nanolinux::gamepause::kStageEnv) && envSet(nanolinux::overlayplane::kOverlaySockEnv))) {
        fprintf(stderr, "--overlay: only thimsy-stage starts the overlay (THIMSY_STAGE_SOCK and "
                        "THIMSY_OVERLAY_SOCK unset); exiting\n");
        return 0;
    }
    // The platform, before any thread: the log file, the property store (watching, so other
    // processes' writes reach Nano: thimsy-session's answers, volumes serial, power state), and the
    // control-key observers. The shell gate needs no set-up: it is linked in (--wrap).
    nanocompat::setLogFile(overlayMode ? kOverlayLogFile : kLogFile);
    ALOGI("main: the program is loaded");   // linux/tools/boot_times.py: what comes before is the loader's
    std::string err;
    nanocompat::InitOptions opts;
    opts.persistFile = kPersistFile;
    opts.runDir = kRunDir;
    opts.watch = true;
    opts.oskDir = kOskDir;
    if (!nanocompat::init(opts, &err)) {
        // Nano still runs on the lazy default store (every get gives its default): a menu with
        // default settings is better than no menu.
        ALOGE("property store %s, %s: %s", kPersistFile, kRunDir, err.c_str());
    }
    // Developer switches back to before CU-MENU-MEMORY-2 and -3.
    if (property_get_bool("persist.gammaos.nano.huge_pages", false)) nanolinux::smallpages::set(false);
    // Panfrost lays a texture of 128 x 128 or more out in tiles of 128 x 128, and rounds each of its smaller
    // sizes up to one: a 128 x 128 icon takes 544 KB, not 92. Mesa's own option turns that off. Before any GL
    // call, and not where Nano starts the games itself, which would inherit it.
    if (!property_get_bool("persist.gammaos.nano.tiled_textures", false) && !envSet("THIMSY_LAUNCH_FORK"))
        setenv("pan_afbc_tiled", "false", /*overwrite=*/0);
    // Cap::OverlayApps' runtime key: this process is the overlay, or the home (they never run at once:
    // REV4-1, and the session starts the home only once the stage has gone).
    property_set(nanolinux::overlayplane::kProcessKey, overlayMode ? "1" : "0");
    if (overlayMode && !prepareOverlay()) {
        ALOGE("--overlay: overlay.sock cannot be served; exiting (the stage starts the overlay again)");
        return 3;
    }
    // The observers now; the launch handler once the platform is installed (it reaches the platform's
    // launcher), so a trigger written in between is only logged (G7-launch-b).
    nanolinux::controlkeys::install();

    nanoplat::PlatformArgs args;
    args.argc = argc;
    args.argv = argv;
    // What NanoMenu::emuSettingsSyncLaunch writes at a launch, for one whose parked copy had to end first
    // (CU-SEEDLESS-LINUX-9), from the home and from the overlay. Without the card's copy of the settings:
    // Linux runs no NanoEmuSync.
    nanolinux::launcher::setParkedProvision([](const std::string& package) {
        android::nanohotkeys::provisionBeforeLaunch(package);
        android::nanodsl::beforeLaunch(package);
    });
    std::unique_ptr<nanoplat::Platform> platform = nanoplat::createPlatform(args);
    if (!platform) {
        ALOGE("the Linux platform did not start; exiting");
        nanolinux::controlkeys::uninstall();
        return 2;
    }
    nanoplat::install(std::move(platform));
    // W40-D10: Cap::Applications is the runtime key, so both processes publish what they list.
    nanolinux::publishAppsListed(*nanoplat::get().emulators);
    // Again when a program was removed or came back (CU-PROGRAMS).
    nanolinux::programs::setChangeHandler([] { nanolinux::publishAppsListed(*nanoplat::get().emulators); });
    if (overlayMode) return runOverlayInstance();
    nanolinux::controlkeys::setLaunchHandler(nanolinux::launcher::launchFromHandshake);  // G7-launch-b

    // The Nano before this one crashed with a launch queued (CU-NANO-HEAP-2): this one hands it over and
    // ends, with no menu and no screen. Always an exit: the session starts the home when the game ends, or
    // at once when there was nothing to hand over.
    if (envSet(nanolinux::launcher::kLaunchAgainVar)) {
        const nanolinux::launcher::LinuxLauncher::Leave again =
                nanolinux::launcher::launchAgain(getenv(nanolinux::launcher::kLaunchAgainVar));
        nanolinux::controlkeys::uninstall();
        nanocompat::endProcess(again == nanolinux::launcher::LinuxLauncher::Leave::NoLaunch
                                       ? nanolinux::launcher::kExitNoLaunch
                                       : nanolinux::launcher::kExitLaunchOver);
    }

    ALOGI("Thimsy Nano starting (Linux)");
    sp<NanoMenu> nano = nanoBootSequence(nullptr);
    // The thread runs: nanoBootSequence() ends the process (status 1, a crash to the session) when it
    // could not be started.
    nano->join();
    // The menu ended by itself: the monitor's mode did not take Nano down. endProcess() below runs no
    // atexit handler, so without this every launch would read as a crash to the next Nano, and one made
    // while a mode was still settling (20 s) would lose the mode the player kept.
    nanolinux::monitormodes::output().cleanExit();
    // A launch ends the menu thread (Nano's launch sites still exit); the launcher has queued the
    // game. A parked copy of its app that makes way is closed first, which can take many seconds, so
    // the menu is still there for the threads it leaves behind (settleParked(); the watchdog leaves a
    // menu alone once a launch was asked for). Then the launch is handed over, and only then the menu
    // dropped (~NanoMenu lets go of the pads threadLoop grabbed on its way out, closes them, and writes a
    // playlist just changed): it ends a dozen workers and frees everything, and a crash in there, when the
    // screen is long given up, cost the launch (CU-NANO-HEAP-2). The session starts nothing before Nano has
    // gone, however it goes. Nano exits at once after it, as Android's home exits when it starts a game:
    // threads ~NanoMenu leaves behind (the render watchdog, which reads NanoMenu every 2 s, and the detached
    // scan workers) end with the process instead of reading the freed menu for as long as the game runs.
    // leaveQueued() writes /run/thimsy/launch.json and sends
    // thimsy-session the request "<seq>:launch" (CU-LAUNCH-NANO-1); Nano starts nothing. The session
    // holds Nano's restart from the request on, starts the game and sets sys.thimsy.game.pid, so
    // Nano never takes the panel or the pad from it, and starts Nano without a back-off when the
    // game ends or the launch is refused (kExitLaunchOver). Only under the test switch
    // THIMSY_LAUNCH_FORK=1 does Nano fork the game itself and leave it running with
    // sys.thimsy.game.pid set (CU-LAUNCH-NANO-2; linux-host-impls-1, -2, -6): the menu goes first there,
    // since that game starts at once and needs the pads.
    nanolinux::launcher::settleParked();
    const nanolinux::launcher::LinuxLauncher* launcher = nanolinux::launcher::linuxLauncher();
    if (launcher && launcher->start() == nanolinux::launcher::Start::Fork) nano.clear();
    int gamePid = -1;
    const nanolinux::launcher::LinuxLauncher::Leave end = nanolinux::launcher::leaveQueued(&gamePid);
    if (end == nanolinux::launcher::LinuxLauncher::Leave::Started)
        ALOGI("Thimsy Nano: the launched game (pid %d) runs on; thimsy-session starts Nano when it ends",
              gamePid);
    nano.clear();
    ALOGI("Thimsy Nano: menu thread ended, exiting");
    nanolinux::controlkeys::uninstall();
    // No return: the threads left behind must not see the globals destroyed. A crash there would be this
    // process's status, which the session takes for a crash of the home rather than a launch's end.
    nanocompat::endProcess(end == nanolinux::launcher::LinuxLauncher::Leave::NoLaunch
                                   ? nanolinux::launcher::kExitNoLaunch
                                   : nanolinux::launcher::kExitLaunchOver);
}
