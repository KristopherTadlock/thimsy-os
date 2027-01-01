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

// Nano's platform seam, layer 4 (docs/linux/IMPLEMENTATION.md B.6). C++17; no Android or Linux
// system header is included, and none may be.
//
// Declared when used, not ahead: this header holds only the platform object and how it is made,
// installed and reached. Each interface (Display, Launcher, Audio, Volumes, Power, SystemActions,
// InputPolicy, Network, Boot, Capabilities with the Cap set, Settings, Emulators, GamePause and
// ExternalPads) is declared by the step that moves the code behind it, in the same commit as the
// move, sized to that code.
//
// Who may use it. gammaos-nano-scrape, the host tests and the other binaries built
// from Nano's files never call install(). No file they compile may include this header or name
// nanoplat:: (tools/nano-tree/tests/test_nano_ratchets.py holds that rule); they reach platform
// behaviour through the shims and link-time substitution (layers 1 to 3).
//
// Ownership and threading. main() calls createPlatform(), then install(), before any Nano thread
// starts. The platform then lives until the process exits and is never destroyed, so a reference
// from get() stays valid on every thread, including during exit. Which platform is linked is a
// link-time choice: each platform library (platform/firmware, platform/linux, platform/host) defines
// createPlatform() once.
#pragma once

#include <memory>
#include <optional>  // Launcher (G7-launch-b)
#include <string>    // Launcher (G7-launch-b)
#include <cstdint>     // Audio (G7-audio)
#include <functional>  // Audio (G7-audio)
#include <vector>      // Volumes (G7-volumes)
#include <set>         // Launcher::runningEmulators (W37-arcade)
#include <utility>     // Emulators::coreOptions (W40-D2d)

#include "NanoWifiResult.h"  // Network::wifiNetState (nano-144 wifipw48)
#include "NanoTouchMount.h"  // InputPolicy::digitizerMount (W40-C10)

namespace android {
struct LaunchTuple;  // NanoLaunchCommit.h (G7-launch-b)
namespace extpads {
struct Pad;  // NanoExtPads.h (ExternalPads)
}  // namespace extpads
}  // namespace android

namespace nanoplat {

// --- Display (G7-display) ------------------------------------------------------------------------
// The panel: taken at start-up, and handed to a game's process and back. Render thread only (the
// NanoMenu thread). startScanout runs in readyToRun() before its EGL set-up, so no EGL context is
// current then; releaseForChild and reacquire need Nano's context current. The firmware's is
// readyToRun's DRM splash decision, moved (platform/firmware/Display.cpp); Linux's always takes the panel and
// applies the rotation contract (platform/linux/display/); the host's records what it did
// (platform/host/FakeDisplay.cpp).
class Display {
 public:
    virtual ~Display() = default;

    // readyToRun(): takes the panel for Nano's own scanout (DRM master and the splash,
    // drmEarlySplash) unless this process presents through SurfaceFlinger. `earlyDrmFd` is main()'s
    // early DRM master fd, or -1; `overlayMode` is the --overlay instance; `forceSfPath` is
    // readyToRun's rule for the SoCs whose composer must keep master. Returns the early fd still
    // held, or -1; sDrmActive (NanoMenuDrm.h) tells whether the panel is Nano's.
    virtual int startScanout(int earlyDrmFd, bool overlayMode, bool (*forceSfPath)()) = 0;

    // The hand-off to a child process that becomes DRM master itself (a game), and back. Only
    // platform/linux calls it: its display and its monitor modes light the screen anew with it (a new
    // output, a new mode), and its launch test switch hands over with it (THIMSY_LAUNCH_FORK=1, where
    // Nano forks the game itself; by then threadLoop's exit path has usually stopped the display, so
    // releaseForChild returns false). Linux's default launch hands over to thimsy-session and Nano
    // exits, and the firmware's home exits on a launch, so the firmware's versions do nothing and return false.
    // releaseForChild: finishes the GPU's work, waits for the flip in flight, disables Nano's
    // overlay planes, frees the scanout ring and drops master; false when the panel was not Nano's.
    // reacquire: takes master back (retrying while the child's file is still being closed),
    // modesets and rebuilds the ring; false when the panel could not be taken back.
    virtual bool releaseForChild() = 0;
    virtual bool reacquire() = 0;

    // The dock notices (W37-screen): docked with a monitor as Nano's screen, the built-in panel is
    // off, so Nano asks for it while a notice shows ("The dock needs its own charger", "Plug the dock
    // in again") and gives it back when the notice closes. When to ask is shared
    // (nanodisplay::panelForNotice in NanoDisplayTarget.h, from dockNoticeTick); the platform keeps
    // the ask and carries it out. Render thread; neither blocks. panelAskedForNotice: whether the
    // panel is asked for now. askPanelForNotice: asks for it (true) or gives it back (false).
    // The firmware's is the system property nanodisplay::kPanelNoticeProp, which system_server's
    // screen arrangement applies; the home and the overlay acting as the home read the same property
    // back, so neither undoes the other's ask, and an ask left by a Nano that stopped is seen and
    // cleared. Linux's is sys.thimsy.display.panel_notice, read and written the same way: Nano draws
    // one screen at a time there, so while the ask stands and the device is docked, thimsy-session
    // names the panel as its screen, and the monitor once it is given back (DECISIONS.md
    // CU-DISP-OUT-8, CU-W40-D7-3). The host's keeps the ask and records each one.
    virtual bool panelAskedForNotice() = 0;
    virtual void askPanelForNotice(bool want) = 0;

    // The boot screen. True when the platform shows its own until the menu's first frame (Linux:
    // thimsy-splash and the picture in Nano's first buffer), so the menu draws none over itself
    // (NanoBootScreen.cpp, the firmware's). bootStatus: the start's next step, a key of
    // bootscreen/NanoBootStatus.h, for the line under that picture; nothing once the menu shows.
    virtual bool drawsBootScreen() { return false; }
    virtual void bootStatus(const char* /*key*/) {}
};
// --- end Display ---------------------------------------------------------------------------------

// --- Launcher (G7-launch-b) ----------------------------------------------------------------------
// Starting a game or an app. Every call site's launch handshake goes through commitLaunch()
// (NanoLaunchCommit.h), which hands its tuple to commit(). The firmware's commit is today's
// handshake, moved (platform/firmware/Launcher.cpp): the property writes in the call site's order,
// which Android's framework turns into an activity start as Nano exits. Linux's writes the same
// keys, and the handshake's trigger starts the game (platform/linux/Launcher.cpp, through the
// control keys); the host's writes them and records each launch (platform/host/FakeLauncher.cpp).

// Nano's stored launch, as the handshake's keys hold it when its trigger (do_launch=1 or
// service.bootanim.nano_retroarch=1) is written.
struct LaunchRequest {
    enum class Kind { Core, Package };
    Kind kind = Kind::Core;    // Core when the handshake names a RetroArch core, else Package
    std::string package;       // launch_app
    std::string core;          // launch_core: the core's Android path; "" for a package
    std::string rom;           // launch_rom, else launch_game (a standalone's game); may be ""
    std::string system;        // launch_system: the ROM folder's system id; may be ""
    std::string intent;        // launch_intent ("file": the intent file was written)
    std::string trigger;       // the key whose write fired the launch
};

struct ChildExit {
    int pid = 0;
    int status = 0;            // the exit status, or the signal number when signaled
    bool signaled = false;
};

// RetroArch's settings files as this platform's launches use them (Launcher::retroarchFiles), for
// Nano's writers to them: the arcade remap, the hotkey and menu-combo provisioning and D1's MAME
// profiles (NanoHotkeys.h, through NanoHotkeysRun.cpp; W37-arcade).
struct RetroArchFiles {
    bool ready = true;             // RetroArch's settings folder is there; false: nothing is written
    std::string defaultConfig;     // RetroArch's default retroarch.cfg, as its settings name paths
    std::string defaultConfigDir;  // the config folder that rgui_config_directory "default" names
    std::string launchConfig;      // the retroarch.cfg the next launch passes; "" for defaultConfig
    // A path as RetroArch's settings name it -> where Nano reads and writes it; unset: as it is.
    std::function<std::string(const std::string&)> raw;
};

class Launcher {
 public:
    virtual ~Launcher() = default;

    // Whether a launched game runs only once Nano has exited: true on both platforms. The
    // firmware's home exits as Android starts the activity; Linux's Nano hands the launch to
    // thimsy-session and exits (REV4-1; overlay.md 3.1 rejected a resident home), and even its
    // fork test switch starts the game as Nano leaves. Nothing reads it yet; Nano's launch sites
    // exit after a launch on every platform. The host's fake is scripted.
    virtual bool nanoExitsOnLaunch() const = 0;

    // commitLaunch(): one call site's handshake writes, in its order, on the calling thread.
    virtual void commit(const android::LaunchTuple& tuple) = 0;

    // Starts `request` as a child in its own session and process group, after handing the panel
    // over (Display::releaseForChild). False, with *error, when it can't be started. The firmware
    // launches only through the handshake, so its launch() always returns false; Linux's checks the
    // request and queues it until Nano's menu has ended (platform/linux/Launcher.h).
    virtual bool launch(const LaunchRequest& request, std::string* error) = 0;
    // A child was started and pollChild() has not yet reported its end.
    virtual bool childRunning() const = 0;
    // Non-blocking: the child's end, reported once, after it has ended.
    virtual std::optional<ChildExit> pollChild() = 0;
    // Asks the child to quit: SIGTERM to its process group.
    virtual void requestChildQuit() = 0;

    // The emulators with a process now (a game still closing too), by Nano's id for each: the
    // Android package the launch fields and the hotkey profiles name it by, on every platform
    // ("com.retroarch.aarch64" for RetroArch). Nano's writers to an emulator's settings stand down
    // while it runs, as it writes them back when it closes. Any thread; reads /proc or the store and
    // never blocks. The firmware's is the scan of /proc's command lines that NanoHotkeys.cpp made
    // (runningPackages), moved: each process's name, "com.app:service" counted as com.app. Linux's
    // is the game sys.thimsy.game.pid names while its process is there, by the definition the session
    // started (sys.thimsy.game.definition) or its executable, and the apps kept running behind it.
    // childRunning() cannot serve, as Nano exits at every launch and the overlay is another process
    // (REV4-1). The host's is the fake child's from its launch until pollChild()
    // reports its end, a child asked to quit included.
    virtual std::set<std::string> runningEmulators() const = 0;
    // RetroArch's settings files as this platform's launches use them. The firmware's are Android's,
    // as NanoHotkeys.cpp read them (NanoRaConfig.h: kRaDefCfgDir's retroarch.cfg, kRaDefSd's config
    // folder, raLaunchConfigNow for the folder persist.gammaos.retroarch.dir names, raRawPath: past
    // FUSE), always ready. Linux's: the retroarch.cfg its launches pass (plan 6.2) as the default and
    // the launch config, the config folder beside it, paths as they are, and ready only while the
    // config's folder is there. Any thread; may stat a file.
    virtual RetroArchFiles retroarchFiles() const = 0;
};
// --- end Launcher --------------------------------------------------------------------------------

// ---- Audio (G7-audio): NanoAudio.cpp's output streams, in the pull shape of its AAudio callback.
// Each player opens its own stream (NanoAudioPlayer per track, NanoSfxPlayer for the UI sounds), so
// Audio makes streams rather than being one. Samples are 16-bit, interleaved.

struct AudioFormat {
    const char* name = "";    // the stream's name in log lines ("NanoAudio", "NanoSfx")
    int rate = 0;             // frames per second asked for
    int channels = 0;         // samples per frame
    bool lowLatency = false;  // firmware: AAUDIO_PERFORMANCE_MODE_LOW_LATENCY rather than NONE
};

// One open output stream, made by Audio::open() and paused until start(). Destroying it stops and
// closes it; never destroy it from its own Fill or OnDisconnect.
class AudioStream {
 public:
    virtual ~AudioStream() = default;
    virtual bool start() = 0;               // true when the output accepted the start
    // Linux's and the host's return once no Fill runs; the firmware's (AAudio) only asks, and a Fill
    // may still run for a moment after it.
    virtual void pause() = 0;
    // What the output agreed to: the firmware's may differ from the request, Linux's and the host's
    // is the request (ALSA converts).
    virtual int sampleRate() const = 0;
    virtual int channelCount() const = 0;
};

class Audio {
 public:
    virtual ~Audio() = default;
    // What a Fill returns: go on, or stop calling it (the stream then stays stopped until start()).
    static constexpr int kFillContinue = 0;
    static constexpr int kFillStop = 1;
    // Writes `count` frames into `frames`; called on the platform's audio thread while started.
    using Fill = std::function<int(int16_t* frames, int count)>;
    // The output device went away (a headphone plugged in, Bluetooth): the stream is dead and is to
    // be destroyed and opened again from another thread. Called on a platform thread.
    using OnDisconnect = std::function<void()>;
    // Null when the stream can't be opened; the platform logs why under format.name.
    virtual std::unique_ptr<AudioStream> open(const AudioFormat& format, Fill fill, OnDisconnect onDisconnect) = 0;
};

// --- Volumes (G7-volumes) -------------------------------------------------------------------------
// The removable volumes, a microSD card or a USB drive, as apps see them: /storage/<id>. What
// NanoSdMove.cpp's and NanoEsdeStore.cpp's /storage and /mnt/media_rw scans asked the filesystem,
// and NanoSdMove.cpp's card probes (W37-storage), moved behind one interface. Any thread. Every call may touch the filesystem (on Linux it also
// reads /run/thimsy/volumes.json when the session has changed it), so none is for a frame's hot path.
class Volumes {
 public:
    virtual ~Volumes() = default;
    // The microSD card: the first removable volume Nano can write to (/storage/<id>), the slot's
    // before a USB drive's; "" when there is none (NanoMenu::sdCardRoot).
    virtual std::string cardRoot() = 0;
    // The card the emulators keep their files on (CU-CARD-FILES): one rule for the launcher, the BIOS
    // installer and Joey64's start script.
    struct EmulatorCard {
        std::string path;        // "" for none
        bool onItsWay = false;   // a drive may still come in, which this answer may change: worth a short wait
        bool readOnly = false;   // no card, though one is in that nothing can be written to
    };
    // The card in use, unless the platform knows better (Linux: the boot card's games drive first).
    virtual EmulatorCard emulatorCard() {
        EmulatorCard c;
        c.path = cardRoot();
        return c;
    }
    // The volume at storagePath (/storage/<id>) is the microSD slot's (an MMC disk), not a USB
    // drive's (NanoSdMove.cpp's sdIsSlot).
    virtual bool isSlot(const std::string& storagePath) = 0;
    // The volume `id` is in: its /storage/<id> is there.
    virtual bool present(const std::string& id) = 0;
    // The volume `id` is not in: neither its raw mount nor /storage/<id> is there (NanoSdMove.cpp's
    // sdVolumeAbsent, NanoMenu::esdeStoreFollowCard). One being checked is not absent; nor is it present
    // on Linux, while Android's vold makes its folders before the check. A card whose check failed is
    // absent on Linux; on Android it is not while vold's empty folder for it stays.
    virtual bool absent(const std::string& id) = 0;
    // /storage/<id><rel> for each removable volume but `vol` where that is a folder Nano can write
    // to, in no set order (NanoMenu::esdeStoreFollowCard: the ES-DE folder on another card).
    virtual std::vector<std::string> writableFolders(const std::string& vol, const std::string& rel) = 0;

    // The card emulator files are kept on (NanoSdMove.cpp's sdDirectOk, sdRawMounted,
    // sdSlotVolumeThere and emuCardWaiting; W37-storage). `id` is a volume id the caller checked
    // (no '/', not "." or ".."). None of these but the firmware's serial() opens a block device
    // (decision I40).
    //
    // The folder volume `id` itself is mounted on, under what apps see at /storage/<id>: the
    // firmware's /mnt/media_rw/<id> (MediaProvider's FUSE view sits on top of it); on Linux
    // /storage/<id>, the drive's own mount (/mnt/media_rw/<id> only links there).
    virtual std::string rawRoot(const std::string& id) = 0;
    // Volume `id` is mounted on rawRoot(id): not just its folder, made ready before the check.
    virtual bool rawMounted(const std::string& id) = 0;
    // A microSD card is in the slot and its volume is on the way, so a launch that needs a card
    // not mounted yet is worth a wait. The firmware: vold's public node of an MMC disk is there, and
    // that device is not mounted.
    // Linux: a drive of kind "sd" is being checked, or is listed mounted before its mount shows.
    virtual bool slotVolumePresent() = 0;
    // The places the folder browser opens on, in order: true with their paths, where the platform knows
    // them. false: the caller lists internal storage and what is under /storage and /mnt/media_rw. Linux:
    // the mounted drives, each once; internal storage only while there is no games drive (CU-FOLDERS-1).
    virtual bool browseRoots(std::vector<std::string>* /*out*/) { return false; }
    // Links to volume `id`'s folders may name rawRoot(id) instead of /storage/<id> for the shipped
    // emulators. The firmware: the card's own mount is group sdcard_rw with group rwx and SELinux
    // is not enforcing, so the emulators skip the slow FUSE layer. Linux: false; /storage/<id> is
    // the drive's own mount already, with no FUSE layer.
    virtual bool directMountOk(const std::string& id) = 0;
    // The mounted volume's own serial, in *out ("" when it has none or it cannot be read), where `id`
    // does not say it: the RG Cube's vold names every first card ...0001. It is read from the card once
    // for each time the card goes in, and only with mayRead; without it (the render thread) the card is
    // never waited for, and false says that it was not read yet. Here: the id names the volume already
    // (Linux's is the serial), so there is nothing more to say.
    virtual bool serial(const std::string& /*id*/, bool /*mayRead*/, std::string* out) {
        out->clear();
        return true;
    }
};

// --- Power (G7-power) ----------------------------------------------------------------------------
// The battery, the platform's half of the brightness, the power actions, and the screen timeout's
// holds: what NanoMenuSystem.cpp asked Android's health and lights HALs, Settings and init for,
// NanoMenuMtp.cpp's charger reads (W37-storage), and what NanoMenuInput.cpp's idleSleepTick told
// PowerManagerService (W37-screen). The firmware's is that code, moved
// (platform/firmware/Power.cpp); Linux reads /sys/class/power_supply and asks thimsy-session to
// reboot or power off (platform/linux/Power.cpp); the host's records (platform/host/FakePower.cpp).
// The backlight nodes themselves are not here: NanoBacklight.h drives
// /sys/class/backlight on every platform.
class Power {
 public:
    virtual ~Power() = default;

    // pollBattery(), about once a second on the render thread: the battery's charge (0-100) and
    // whether it is charging (or full), written in place; a value no source can give is left as it
    // was (-1 and false until a first reading).
    virtual void readBattery(int& percent, bool& charging) = 0;

    // applyBrightness() and the sleep paths: the platform's own backlight control besides the
    // sysfs nodes (the firmware's lights HAL), at `level` in the panel's node range (0 is off).
    // false when the platform has none, or it was not reached.
    virtual bool setBrightnessViaHal(int level) = 0;

    // syncBrightnessToAndroid(), after it wrote persist.gammaos.nano.brightness: records Nano's
    // level (1-255) where the rest of the system keeps the brightness (the firmware: Settings.System,
    // from a worker thread, the latest level only). Any thread; does not block.
    virtual void mirrorBrightness(int level) = 0;

    // readAndroidBrightness(): that recorded level (1-255), or -1 when there is none or it can't
    // be read. May block (the firmware runs `settings get`); not on the render thread after boot.
    virtual int savedBrightness() = 0;

    // prepareShutdown()'s last step, after the running game was asked to save and quit (or not, where
    // powerActionClosesGame): `action` is "reboot" or "shutdown" (also "safemode", and "recovery" and
    // "android", which only the firmware has). Returns at once; the platform carries it out.
    virtual void powerAction(const char* action) = 0;
    // The platform's power action closes the running game itself, with its save, before the power goes.
    // The firmware: false; prepareShutdown sends the exit key and waits. Linux: true; the session's
    // orderly shutdown runs the stage's close ladder, and nothing there delivers an Android key.
    virtual bool powerActionClosesGame() { return false; }

    // prepareShutdown, before powerAction and only where powerActionClosesGame is false: closes an app that
    // writes the end of a save only as it ends, and waits for it (a few seconds at most, on the caller's
    // thread, as the wait for RetroArch's save does). The firmware: Flycast, through thimsy_app_control's
    // terminate (ThimsyCleanClose), and a language list still being written (platform/firmware/SystemLocale.h).
    // Elsewhere nothing.
    virtual void closeBeforePowerAction() {}

    // The chargers, as NanoMenuMtp.cpp reads them (W37-storage). Small sysfs reads: any thread, no
    // wait; the USB-C and dock looks call them about once a second.
    struct Supplies {
        bool usbOnline = false;      // a computer's USB port powers the device
        bool acOnline = false;       // a wall charger does
        bool capacityKnown = false;  // the battery's charge was read
        int capacity = 0;            // that charge, in percent
    };
    // The USB-C view's reads (typecTick): the firmware's power_supply usb/online, ac/online and
    // battery/capacity; Linux's mainline supplies by type (platform/linux/Power.h).
    virtual Supplies supplies() = 0;
    // A computer's USB port powers the device: mtpUsbOnline's first look (its fallback, the gadget
    // controller's state, stays in NanoMenuMtp.cpp).
    virtual bool usbOnline() = 0;
    // Outside power, a charger's or a dock's (externalPowerNow): the battery is charging, full or
    // held at a charge limit, or a charger is online.
    virtual bool externalPower() = 0;

    // The menu's screen timeout (idleSleepTick; NanoIdlePolicy.h says who runs it), W37-screen.
    // Render thread; none blocks. The callers keep the last value and call only on a change.
    // setScreenHold: this Nano instance is busy with something the user waits for, or a direction
    // is held to scroll (nanoidle::holdScreen); `overlay` is the --overlay instance, which has a hold
    // of its own, so one never clears the other's. setOwnTimeout: the home runs the timeout itself
    // (nanoidle::pinsForOwnTimer); the overlay never calls it. The firmware's set the properties
    // PowerManagerService reads (GammaosNanoScreenPin): sys.gammaos.nano.screen_hold, or
    // sys.gammaos.nano.overlay.screen_hold, and sys.gammaos.nano.own_timeout. Linux's do nothing:
    // Nano's home is the only timer there and reads the same holds itself, and over a game the
    // screen never times out, as on Android, where a launched app pins it (OWNER_DECISIONS_44
    // fix-sto-3; DECISIONS.md W37-screen-1). The host's record each call.
    virtual void setScreenHold(bool overlay, bool hold) = 0;
    virtual void setOwnTimeout(bool own) = 0;

    // Whether a suspend the kernel gave up half way counts as a resume for the panel's mode
    // (NanoMenuDrm.cpp drmSuspendCycleDetected): the drivers it had already suspended come back as
    // from a whole one, the display with no picture. Linux: yes, each one was asked for by the
    // session, and a tap of Power while the device falls asleep gives it up. The firmware: no, its
    // autosleep tries and gives up all the time with the screen on.
    virtual bool countsGivenUpSuspends() const { return false; }

    // Who sleeps the device, for the home's sleep loop (NanoMenuInput.cpp enterDrmSleep; render thread,
    // CU-ARCD-SLEEP-8). The firmware keeps the defaults: PowerManager sleeps it, publishes
    // sys.screen.state, and Nano reads the power key itself. Linux: thimsy-session does, and owns the key.
    // sessionSleeps: true: nothing publishes sys.screen.state, so the loop does not wait for it at the
    // wake, and it asks sleepEnded a few times a second.
    virtual bool sessionSleeps() const { return false; }
    // heldDark: the session holds the device asleep without a suspend (device.json power.mem_sleep
    // "none"), so Nano runs on behind a dark screen: it must take no input and draw nothing. Asked at
    // every input poll; an unchanged key is one compare.
    virtual bool heldDark() { return false; }
    // sleepBegins: the loop starts. sleepEnded: the session has woken the device since, by a charger,
    // the lid or a key Nano did not see; the loop ends then, or the panel would stay dark.
    virtual void sleepBegins() {}
    virtual bool sleepEnded() { return false; }

    // idleSleepTick, every menu frame: a computer is using USB file transfer (MTP), so the screen
    // stays on and the timeout counts again from its end (fix-sto-4). The firmware's is
    // sys.gammaos.nano.mtp_active, which mtpActivityTick sets while files move. Linux's is the
    // same key, set by Nano's transfer watch from umtprd's byte count with the same shared
    // usbguard::Activity (mtp_plan.md M3), read only while thimsy-session's sys.thimsy.usb.state
    // reads "connected" (mtp_plan.md 4.2 and 4.6). Both builds hold only while files move, not for
    // the whole connection (DECISIONS.md OA-81). The host's is what the test set. Any thread; reads
    // one key (Linux two while connected).
    virtual bool fileTransferActive() = 0;
    // idleSleepTick: a computer has the device connected over USB, files moving or not, so that Nano's
    // own timeout counts again from its going. Linux's is sys.thimsy.usb.state "connected". The
    // firmware keeps false: Android is unchanged (DECISIONS.md CU-MTP-AWAKE-4).
    virtual bool computerConnected() { return false; }

    // The power hold (parity plan item 5). On Android PhoneWindowManager owns the power button
    // on a standard home: at the home it sends the "powermenu" nav hook, over an app it toggles
    // the overlay, and Nano's own path runs only on a home that grabs every input device. So the
    // firmware keeps these defaults and shared code acts only when a platform answers true.
    // Linux's session owns the power key as PhoneWindowManager does and bumps
    // sys.thimsy.key.power_long at its 0.5 s long press; takePowerHold() reports each new count
    // once (the first call only records it, so a count left from before Nano started opens
    // nothing). The home opens Quick Menu > Power on it; the overlay toggles the Quick Menu.
    virtual bool takePowerHold() { return false; }
    // A shutdown the platform started is under way (Linux: sys.thimsy.shutdown_started, set by
    // thimsy-session's 7 s hold before it closes the game): the overlay lets go of a game it
    // holds so the game can save on its close. The firmware's shutdown goes through
    // prepareShutdown, which releases the game itself.
    virtual bool shutdownStarted() { return false; }
    // Whether that shutdown is a restart (Linux: sys.thimsy.shutdown_restart, written before the
    // flag above), for what the screen says. The firmware's own end is prepareShutdown's action.
    virtual bool shutdownRestarts() { return false; }
};
// --- end Power -----------------------------------------------------------------------------------

// --- SystemActions (G7-power) --------------------------------------------------------------------
// The radios and the clock settings: the Wi-Fi, Bluetooth, time-format and time-zone commands of
// NanoMenuSettings.cpp and NanoMenuSetupWizard.cpp. The firmware's are those commands, moved
// (platform/firmware/SystemActions.cpp); Linux's use wpa_supplicant's control socket, bluetoothctl
// and the zoneinfo link (platform/linux/actions/); the host's record (platform/host/FakeActions.cpp).
// Called from the menu's input and worker threads; each may block for as long as its command runs.
// The state they change is read back by the callers' own polls, so nothing is returned.
class SystemActions {
 public:
    virtual ~SystemActions() = default;

    // toggleWifiRadio(): turns the Wi-Fi radio on or off.
    virtual void setWifiEnabled(bool on) = 0;
    // forgetWifiNetwork(): removes the saved network with this id (an id the platform's own saved
    // list gave, >= 0).
    virtual void forgetWifiNetwork(int savedNetId) = 0;
    // toggleBtRadio(): turns the Bluetooth radio on or off.
    virtual void setBluetoothEnabled(bool on) = 0;
    // connectBtDevice(): reconnects a bonded device ("AA:BB:CC:DD:EE:FF").
    virtual void connectBluetooth(const std::string& mac) = 0;
    // setSetupClockFormats(), after persist.gammaos.nano.clock12 was written: tells the system's
    // clock the 12-hour (true) or 24-hour format. Does not block.
    virtual void setTimeFormat(bool h12) = 0;
    // setupApplyTimezone(): makes `tz` (an Olson id, "Europe/London") the system time zone, so
    // persist.sys.timezone reads it back.
    virtual void setTimeZone(const std::string& tz) = 0;
};
// --- end SystemActions ---------------------------------------------------------------------------

// --- Network (G7-net) ----------------------------------------------------------------------------
// The Wi-Fi and Bluetooth queries and operations of the Settings screens (NanoMenuSettings.cpp) and
// of the HUD's network poll (NanoMenuNet.cpp): the commands they ran (`cmd wifi`, `dumpsys`,
// `settings get`, the gammaos-net helper) and the parsing of their output. The firmware's is that
// code, moved (platform/firmware/Network.cpp); Linux's asks wpa_supplicant's control socket and
// bluetoothctl (platform/linux/actions/Network.cpp); the host's answers from the config's scripted
// networks and devices (platform/host/FakeNetwork.cpp). Methods are named after their call sites.
// NanoNetBridge, the firmware's resident system_server helper, stays at the call sites: it is
// reached through sys.gammaos.nano.* properties that only the firmware's bridge publishes.
//
// Threads. Each call blocks for as long as its commands run: seconds, a pairing up to minutes. The
// callers make them from their own worker threads, except wifiRadioEnabled, wifiAddresses and
// wifiMacAndIp (the menu's render thread) and wifiConnectedSsidNow (the input thread): every platform
// bounds each command of those to 1 to 3 seconds.

// A Wi-Fi network as the screens list it (NanoMenu::WifiNetEntry's fields).
struct WifiNetEntry {
    std::string ssid;
    std::string bssid;
    int rssi = -127;        // dBm; -127 when unknown
    int security = 0;       // 0 open, 1 WEP, 2 WPA/WPA2, 3 WPA3, 4 OWE
    int savedNetId = -1;    // the platform's id of the saved network, -1 when not saved
    bool connected = false;
};

// A Bluetooth device as the screens list it (NanoMenu::BtDevEntry's fields).
struct BtDevEntry {
    std::string name;
    std::string address;    // "AA:BB:CC:DD:EE:FF"
    bool bonded = false;
    bool connected = false;
    int cod = 0;            // the class of device, 0 when unknown
};

class Network {
 public:
    virtual ~Network() = default;

    // The HUD's levels; NanoMenu's WifiLevel and BtLevel have the same values.
    enum WifiLevel {
        kWifiLevel_Unknown = 0,
        kWifiLevel_Off,
        kWifiLevel_Disconnected,  // radio on, no network
        kWifiLevel_Connected,
    };
    enum BtLevel {
        kBtLevel_Unknown = 0,
        kBtLevel_Off,
        kBtLevel_On,
        kBtLevel_Connected,       // at least one device connected
    };

    // The net poll thread (NanoMenuNet.cpp). autoEnableWifi: once at its start, turns the radio on
    // when it is off though it should be on and networks are saved; never one the player turned off, nor in
    // Airplane Mode (the firmware: nanowifi::mayStartRadio; Linux's boot script follows the switch). pollState:
    // each tick the bridge did not answer, the state written in place over the caller's
    // Unknown/0/"" (wifiBars 0-4, wifiSsid the connected network's, btConnected the devices
    // connected); what can't be read is left as it was.
    virtual void autoEnableWifi() = 0;
    virtual void pollState(WifiLevel& wifiLevel, int& wifiBars, std::string& wifiSsid, BtLevel& btLevel,
                           int& btConnected) = 0;

    // refreshWifiList(): whether the radio is on and the network it is connected to (""), then,
    // when it is on, the saved networks (savedNetId set, rssi -127) and the scan's results
    // (savedNetId -1), one entry per line the platform gave (the caller merges them).
    struct WifiRadio {
        bool on = false;
        std::string connectedSsid;
    };
    virtual WifiRadio wifiListRadio() = 0;
    struct WifiLists {
        std::vector<WifiNetEntry> saved;
        std::vector<WifiNetEntry> scanned;
    };
    virtual WifiLists wifiLists() = 0;
    // wifiScanThreadFunc(): asks for a fresh scan; its results reach a later wifiLists().
    virtual void startWifiScan() = 0;
    // connectToSavedWifi(): connects to the saved network savedNetId and waits for it; true when
    // it connected.
    virtual bool connectSavedWifi(int savedNetId) = 0;
    // addAndConnectWifi(): saves (or, with force, overwrites) the network `ssid` with `security`
    // (WifiNetEntry's) and `password` (ignored for open and OWE), and starts connecting unless it is
    // already the connected one (force: always). True when the platform refused to start it (the
    // firmware: connect-network said "Connection failed"). The firmware's connect only starts the
    // attempt (nano-144 wifipw48); Linux's waits about 12 s for it. Either way the menu then reads
    // the outcome itself (NanoMenu::wifiAwaitOutcome, wifiNetState) and asks once more for a silent
    // no-association.
    virtual bool joinWifi(const std::string& ssid, int security, const std::string& password, bool force) = 0;
    // One look at a connect to `ssid` in progress (wifiConnectWatch's, before nano-144's
    // wifiAwaitOutcome took its place: kept for the platforms' tests).
    enum class JoinCheck { Pending, Connected, WrongPassword };
    virtual JoinCheck checkWifiJoin(const std::string& ssid) = 0;
    // wifiAwaitOutcome() and wifiSavedNow() (nano-144 wifipw48, review50): the platform's record of
    // the saved network `ssid` (NanoWifiResult.h): whether it has one, why it is disabled now, and
    // whether it ever connected. Read without the shared helper lock: the render path's helper calls
    // must not wait behind it. The firmware reads `dumpsys wifi`; Linux keeps its own record of the
    // networks that connected (wpa_supplicant has none) and reads the cause of a failure from
    // wpa_supplicant's events (nano-144 wifipw-7, nanowifi::failFromWpaEvent).
    virtual nanowifi::NetBlock wifiNetState(const std::string& ssid) = 0;
    // wifiAwaitOutcome() (nano-144 review50): forgets the saved network savedNetId after a failed join,
    // but only if stillCurrent() says so when it is asked, under the lock the platform's joins take,
    // so a newer attempt's join (which may re-add the name) cannot slip between the check and the
    // forget. True when it was forgotten; false when it was not asked for, or the platform refused.
    virtual bool forgetFailedJoin(int savedNetId, const std::function<bool()>& stillCurrent) = 0;
    // wifiConnectedNow(): one live look at the connected network's SSID ("" for none), without the
    // shared helper lock and bounded to about 2 s (review50: it runs on the input thread).
    virtual std::string wifiConnectedSsidNow() = 0;
    // A key the platform refuses before it ever tries the network (nano-144 review50): the shared
    // rule (nanowifi::passwordRefused) and, on the firmware, Android's own limits (a 64-digit raw key,
    // a length counted in characters). The menu says so at once and asks for the password again.
    virtual bool wifiRefusesKey(int security, const std::string& password) = 0;
    // wifiRadioEnabled(): the radio is on.
    virtual bool wifiRadioEnabled() = 0;
    // buildNetStatusBody(): the interface's IPv4 address, and, when `connected`, the default
    // gateway and two DNS servers; the Wi-Fi MAC. "" for what is not known.
    struct WifiAddresses {
        std::string ip, gw, dns, dns2, mac;
    };
    virtual WifiAddresses wifiAddresses(bool connected) = 0;
    // The same of the wired network while it is the one in use, all "" otherwise: the status page
    // shows it, and the first-run setup counts it as online. The firmware does not tell yet
    // (FEATURE-GAPS N-11), so there it is as if no cable were in.
    virtual WifiAddresses wiredAddresses() { return {}; }
    // buildSysInfoBody(): the Wi-Fi MAC and IPv4 address ("" when not known).
    struct WifiMacAndIp {
        std::string mac, ip;
    };
    virtual WifiMacAndIp wifiMacAndIp() = 0;
    // startNetTest(): the IPv4 address (""), and whether the system found the link reaches the
    // Internet (the firmware's VALIDATED).
    struct WifiLink {
        std::string ip;
        bool validated = false;
    };
    virtual WifiLink wifiLink() = 0;

    // refreshBtList(): whether the radio is on and, when it is, the bonded devices.
    struct BtList {
        bool on = false;
        std::vector<BtDevEntry> devices;
    };
    virtual BtList btListState() = 0;
    // discoverBtDevices(): an inquiry of about 8 s; the devices found (bonded set for bonded ones).
    virtual std::vector<BtDevEntry> discoverBt() = 0;
    // pairBtDevice(), unpairBtDevice(): bonds with / removes the bond of `mac`; true when done.
    virtual bool pairBt(const std::string& mac) = 0;
    virtual bool unpairBt(const std::string& mac) = 0;
    // The Bluetooth wizard (btWiz*Async): the radio's real state; the bonded devices (connected
    // set); turning the radio on or off, waiting for it; an inquiry of about 15 s; pairing `a`
    // with `p` ("", a PIN, or "--ask": the user answers the device's question through
    // sys.gammaos.bt.pair_request/pair_reply); accepting the inbound request of `a` (variant `v`,
    // 0 a classic PIN); connecting, disconnecting and removing `a`. The bools are true when done.
    // btWizConnect returns once `a` is really connected (true) or was not within the platform's wait
    // (both builds: about 36 s, long enough to switch the device on), btWizDisconnect once
    // the link has ended, so the bonded list read next is right; both block that long, on a worker.
    virtual bool btRadioOn() = 0;
    virtual std::vector<BtDevEntry> bondedBt() = 0;
    virtual void setBtRadio(bool on) = 0;
    virtual std::vector<BtDevEntry> btWizScan() = 0;
    virtual bool btWizPair(const std::string& a, const std::string& p) = 0;
    virtual void btConfirmInbound(const std::string& a, int v) = 0;
    virtual bool btWizConnect(const std::string& a) = 0;
    virtual bool btWizDisconnect(const std::string& a) = 0;
    virtual bool btWizUnpair(const std::string& a) = 0;
};
// --- end Network ---------------------------------------------------------------------------------

// --- InputPolicy (G7-input) ----------------------------------------------------------------------
// Who else gets the pads' events while Nano reads them. Nano's own evdev code (opening
// /dev/input/event*, reading, hotplug) is the same on every platform; what differs is silencing.
// The firmware's home grabs each device node as it opens it (EVIOCGRAB when
// persist.gammaos.nano.grab_input is set) and releases the grab before closing it: that code, moved
// from NanoMenuInput.cpp (platform/firmware/InputPolicy.cpp). On Linux the built-in pad is
// thimsy-padd's, and silencing it is padd's intercept (sys.thimsy.padd.intercept), so Linux leaves
// the device nodes alone (platform/linux/InputPolicy.cpp). The host's grabs as the firmware's does,
// so its fake devices see the same grabs, and records each call (platform/host/FakeInput.cpp).
class InputPolicy {
 public:
    virtual ~InputPolicy() = default;

    // Where Nano opened a device node: openInputDevices' first scan, checkInputHotplug's IN_CREATE,
    // or checkInputHotplug's once-a-second sweep for missed devices. The firmware's log lines name it.
    enum class Opened { AtStart, Hotplugged, Swept };

    // Render thread only, before Nano opens the node `path`: false leaves it closed until the node
    // goes and comes back. Every platform but Linux wants every device; there an overlay beside a
    // game leaves padd's gamepads alone, whose nodes the game may write (platform/linux/InputPolicy.h).
    virtual bool wantsDevice(const char* /*path*/) { return true; }

    // Render thread only (the NanoMenu thread: openInputDevices and checkInputHotplug).
    // deviceOpened: Nano has just opened the node `path` as `fd` (O_RDONLY | O_NONBLOCK; fd >= 0),
    // before it keeps the fd. deviceClosing: Nano is about to close `fd`, a device it opened whose
    // node went away (IN_DELETE, or the sweep found it deleted).
    virtual void deviceOpened(int fd, const char* path, Opened where) = 0;
    virtual void deviceClosing(int fd) = 0;

    // Any thread. Stops the built-in pad's events reaching anyone but Nano's menu (true), and gives
    // them back (false), for a platform where the menu can be up while a game runs (Linux: padd's
    // intercept; the menu then reads the pad from padd's tap). The firmware silences per device in
    // deviceOpened and its home exits on a launch, so its version does nothing.
    virtual void silenceGamePad(bool on) = 0;

    // Render thread, once, at the first touch. How the built-in touchscreen sits against the
    // picture when Nano draws straight to the panel (DRM-direct; nano/NanoTouchMount.h, W40-C10).
    // NanoMenu::touchMapRaw applies it when none of the user's osk_touch calibration props is on.
    // The firmware's is not known: nano-144's DRM-direct home uses the osk_touch props alone.
    // Linux's comes from device.json's touch block, else the panel's rotation
    // (nanotouch::mountFromDevice). The host's is not known.
    virtual nanotouch::DigitizerMount digitizerMount() = 0;

    // Render thread, once. Whether the handheld has a touchscreen. Without one Dual Screen's menus over a
    // game are not touch-only (NanoMenu::dualGameOnMain), as with Touch Input Off. The firmware keeps
    // true, as before; Linux's answer is device.json's touch block, the host's sys.thimsy.host.touchscreen.
    virtual bool hasTouchscreen() { return true; }

    // Render thread. Whether the platform wants the next touch's press told, and the press: the
    // digitizer's own numbers and where in the picture they fall. Linux logs the first one, so that a
    // log says whether a touch arrived and landed right (CU-APPS-TURN-3); the firmware asks for none.
    virtual bool wantsTouchPress() const { return false; }
    virtual void touchPressed(int /*rawX*/, int /*rawY*/, float /*x*/, float /*y*/) {}
};
// --- end InputPolicy -----------------------------------------------------------------------------

// --- Boot (W6-boot) ------------------------------------------------------------------------------
// What Nano's start-up asks the platform before and while it comes up: whether this boot is Nano's
// at all, and whether what it reads at start-up (its saved settings, the sound system) is there yet.
// The firmware's is that Android code, moved (platform/firmware/Boot.cpp): readyToRun's "boot to
// Android" choice and its hand-over to Android's boot animation, the waits of readyToRun and
// threadLoop for init's persistent properties, startupPreloadStart's look at them, and the boot
// sound's look for the audio service. Linux's: Nano is the only owner of the screen, and its store
// is loaded before Nano starts, so nothing is read and nothing waits (platform/linux/Boot.cpp). The
// host's answers from its config and records each call (platform/host/FakeBoot.cpp).
class Boot {
 public:
    virtual ~Boot() = default;

    // readyToRun(), right after it took main()'s early DRM fd: true when Nano runs this boot; false
    // when the platform's own boot screen is to have the display instead (the firmware's: the user
    // chose to boot to Android). Render thread; may block (the firmware's waits up to 10 s for its
    // saved settings when the choice it caches is missing).
    virtual bool nanoOwnsBootScreen() = 0;
    // Only after nanoOwnsBootScreen() gave false: lets go of `earlyDrmFd` (main()'s early DRM
    // master fd, or -1), gives the display to the platform's boot screen unless `overlayMode` (the
    // --overlay instance never owns it), and ends the process with status 0. A platform without a
    // boot screen of its own (Linux) never gives false; if called it logs, touches nothing and
    // returns, and Nano runs on.
    virtual void handOverBootScreen(int earlyDrmFd, bool overlayMode) = 0;

    // Render thread. Waits a bounded time for Nano's saved settings to become readable, and logs
    // when they still are not; Nano then goes on with what it reads. `reader` names the call site,
    // whose bound and log lines the firmware keeps: QuickResumeCheck is readyToRun's, before the
    // Quick Resume pre-check (2 s); MenuSetup is threadLoop's first pass, before it re-reads
    // the settings and checks Quick Resume (3 s).
    enum class SettingsReader { QuickResumeCheck, MenuSetup };
    virtual void awaitSavedSettings(SettingsReader reader) = 0;
    // Non-blocking: the saved settings are readable now (startupPreloadStart preloads the fonts
    // only then).
    virtual bool savedSettingsLoaded() = 0;

    // Render thread, once at start-up: true when the home locks its pages in memory (mlockall) before
    // the menu's first frame, on the render thread, as nano-144 does (the firmware). False (Linux): on
    // a thread of its own once the menu is up, since reading every mapped file in from a card held the
    // menu back for 1.4 s (NanoPageLock.h). The overlay instance does not ask.
    virtual bool locksPagesBeforeMenu() = 0;
    // Only with the full lock (persist.gammaos.nano.lock_all), on that thread, just before it locks: load what
    // the start left for later, so that the lock holds it in memory too (Linux: the libraries of
    // platform/linux/lazy). A platform that locks before the menu is never asked.
    virtual void loadBeforeLateLock() {}
    // Otherwise, on the same thread: have those files read into the page cache, and load nothing, so that a
    // first use does not wait for the card and costs no memory before.
    virtual void readAheadForLater() {}

    // Non-blocking, any thread: the system service Nano's sound output goes through is up
    // (bootSoundStart's thread waits for it before it opens the boot sound; the firmware's is
    // Android's AudioService, which unmutes the streams). A platform whose output needs no such
    // service (Linux: ALSA, opened directly) answers true.
    virtual bool soundSystemReady() = 0;

    // Quick Resume at boot (parity-07; NanoMenu.cpp's boot resume). Render thread, non-blocking.
    // quickResumePreview: run the cached core in Nano as a playable preview before the handoff
    // (the firmware: yes; Linux: no, LibretroRunner is firmware-only, so the splash alone shows).
    virtual bool quickResumePreview() = 0;
    // quickResumeAllowed: the armed prime may resume. The firmware: always. Linux: only when
    // persist.thimsy.qr.closed is "saved" (nanoautostate::resumeAllowed: the session recorded that
    // RetroArch wrote this arm's state at the power off), so a forced power-off, a close that did not save, and a prime left
    // by an older image never resume an older state; Nano clears qr_prepared and stays home.
    virtual bool quickResumeAllowed() = 0;
    // quickResumeReady(rom): boot and the ROM's storage are ready for the handoff. The firmware:
    // isQrRomStorageReady() && isRaConfigVolumeReady() (today's gates, moved). Linux:
    // sys.boot_completed is set and the drive holding the ROM is mounted (internal storage is
    // always there). Nano waits at most 1800 splash frames, then launches anyway, as Android. A ROM on
    // a network share is Nano's own check on both (nanoshare::pathShare): without its share it is not
    // launched, and the home shows.
    virtual bool quickResumeReady(const std::string& rom) = 0;
    // quickResumeStaysArmed: whether the prime may stay armed while the home shows, so that a game whose
    // share did not come is resumed at a later start. Linux: yes, the saved record stays with it until
    // the next launch, and sys.gammaos.nano.qr_share_missing keeps this boot from trying again. The
    // firmware: no, a stray home request starts RetroArch while qr_prepared is 1
    // (OWNER_DECISIONS_43.md fix-review2-5); the save state stays, as after a cancel with Back.
    virtual bool quickResumeStaysArmed() = 0;
    // quickResumeStarting: the boot resume's hand-off comes next, so the launch it starts is the one
    // that loads the saved state. Linux: sys.thimsy.launch.resume, which its Launcher reads and clears
    // (that launch alone gets RetroArch's Auto Load State). The firmware: nothing, RetroArch's own
    // settings load it there.
    virtual void quickResumeStarting() = 0;
};
// --- end Boot ------------------------------------------------------------------------------------

// --- Capabilities (W6-caps) ----------------------------------------------------------------------
// What the platform can do, by intent, for features that are not settings (docs/linux/
// ARCHITECTURE-AUDIT.md R3 and R4): the menus ask Platform::has() and hide what the platform has
// not implemented, so it is never attempted. The firmware's answers true for every capability
// (Android does all of these today) except ShaderStatusEveryCustomType and SwapAutomatic, which say how
// Android's shaders and swap file behave rather than what it can do, and DebugPassword, which only Linux
// has (platform/firmware/Capabilities.cpp). Linux's answers
// true only for what it really implements (platform/linux/Capabilities.cpp: what the image and the
// device have is read once as Nano starts, a key the session writes is followed); the host's answers as
// the firmware's unless its config answers otherwise, so a scenario can run with either platform's
// (platform/host/FakeCapabilities.cpp). Any thread; never blocks. Adding a capability: append it
// before Count, and give each platform's answer (the firmware's and Linux's switches have no
// default, so the compiler asks for them; Linux's answer is a detection rule in its rule table,
// docs/linux/IMPLEMENTATION.md "Catch-up registries"). The catch-up's capabilities (CU-REG-NANO)
// were all added in one wave, so later work turns a rule on (a marker file, a device key, a runtime
// key or a feature define) without editing this header.
enum class Cap {
    OverlayApps,         // the overlay home: Nano drawn over a running app, with its app controls
    DualStack,           // two panels driven as one stacked display
    SystemSettingsApp,   // the platform's own full settings app, opened from Nano's menus
    FactoryReset,        // erase the user's data and start again
    ResetRadios,         // turn the Wi-Fi and Bluetooth radios off and on again (Reset Options)
    RebootRecovery,      // restart into the recovery system
    RebootSafeMode,      // restart with third-party apps disabled
    RebootAndroid,       // restart into Android's own home instead of Nano
    OtaUpdate,           // check for, download and install a system update (OA-16)
    Mtp,                 // USB file transfer to a computer
    TypecRole,           // switch the USB-C port between host and device
    MediaPlayback,       // video snaps, theme videos and the music player (OA-24)
    // Quick Menu > Device > Performance Mode and the Control Center's Performance tile: the CPU and
    // GPU profiles (stock, max, powersave). Linux: once the family hook offers perf-max (its
    // "# thimsy-hook-actions:" line), which the session's perf: verbs run.
    CpuProfiles,
    Dnd,                 // Do Not Disturb
    LocationToggle,      // the location service on or off
    DarkTheme,           // the system-wide dark theme
    ImeSelect,           // choosing the system's input method (keyboard app)
    Notifications,       // the system's notifications, shown in Nano
    ArchiveBrowsing,     // games inside .zip and .7z in the file explorer (OA-16)
    ManualViewer,        // PDF and comic-archive manuals (OA-16)
    // W26-shaders (OA-70, OA-73). The global shaders run (docs/linux/global-shaders.md 7): the
    // Quick Menu's Global Shaders row and the Settings tree's shader categories are offered. The
    // firmware: always (SurfaceFlinger runs them). Linux: once the image ships the shader runner
    // and the plane hook that runs it inside games.
    GlobalShaders,
    // sys.gammaos.shader.status speaks for every custom engine, so the Custom Shader row shows it
    // for each. The firmware: no, only its GL chain publishes the status (custom-gl). Linux: yes,
    // the one runner publishes it for every custom type.
    ShaderStatusEveryCustomType,
    // The custom engines run (custom-vk, custom-gl and the SkSL custom): the Global Shaders menu
    // offers Custom (Vulkan) and Custom (GLSL) with their preset browser, Resolution Scale, Scanline
    // Density and Parameters rows, and the Settings tree its Custom Preset and Custom Res Scale rows.
    // The firmware: always. Linux: once thimsy-shaderc and the session's compile runner ship (phase
    // SH3); until then those rows would only store values nothing reads (OA-4 R3/R4), so they are
    // hidden.
    CustomShaders,
    // --- The catch-up's capabilities (CU-REG-NANO). The firmware: true wherever Android has the
    // feature today (each device still asks its own question where it did before, such as a slide
    // or a second panel). Linux: the rule in platform/linux/Capabilities.cpp's table.
    Applications,        // the Applications list and the Android Games system (on Linux: ports and apps)
    Fan,                 // a fan the system drives (Fan Mode, Quick Menu > Fan Speed)
    Leds,                // RGB stick LEDs (the RGB rows and effects)
    LedFollow,           // RGB Follow Screen: the LEDs sample the game's picture
    Accelerometer,       // an accelerometer (Auto rotation, the PSP clock's Parallax)
    SlideSwitch,         // a slide or swivel sensor (Slide Behaviour)
    DisplayColour,       // the panel's colour controls that mix the channels (saturation, reading mode)
    DisplayGains,        // those that scale each channel (night light, calibration)
    DcDimming,           // DC dimming emulation: a low level drawn in the picture, on the built-in panel
    MonitorModes,        // an external monitor's modes (resolution and refresh choices)
    MirrorMode,          // the same picture on both screens (External Display > Mirror)
    NetworkShares,       // SMB and NFS shares mounted as folders
    NetworkSharesFuse,   // WebDAV and FTP shares (a user-space file system)
    Syncthing,           // the Syncthing service and its rows
    Swap,                // a swap file (Swap Size)
    SwapAutomatic,       // the system finds the swap file's size itself: Virtual Memory is Automatic or Off
    SpeakerEq,           // the speaker equaliser (GammaEQ)
    AirplaneMode,        // airplane mode: every radio off, then back as it was
    WebBrowser,          // a web browser Nano can open a page in
    BrowserTabs,         // the browser has tabs (both Android browsers do; Linux: Cog above the
                         // low-memory cutoff, NanoLowMem.h: one page at or below it)
    ScreenMap,           // touch-to-buttons screen mapping
    MouseMode,           // the stick as a mouse pointer
    CpuQuickMenu,        // the CPU fallback Quick Menu, drawn without the GPU
    ChargingSounds,      // a sound when the charger is plugged in
    LockSounds,          // sounds on sleep and wake
    MultiVolume,         // a separate volume for each output (speaker, headphones, HDMI, Bluetooth)
    Bfi,                 // black frame insertion
    RefreshLock,         // locking the panel's refresh rate
    UsbDebugging,        // USB debugging (adb)
    UsbRoleSwitch,       // the USB Controller Switch: the port as a host for controllers
    TouchViz,            // showing touches on screen (Show Touches, Pointer Location)
    ExternalDisplay,     // Nano and games on an external display (HDMI or USB-C)
    StayAwake,           // Stay Awake While Charging
    ScreenSaver,         // a screen saver while idle
    PadTransforms,       // the pad's transforms: stick inversion, sensitivity, remaps, combos, blacklist
    PadActions,          // custom button actions (launch, set a key, run a command)
    DualScreen,          // two programs on two outputs (the Dual choice, Second Screen App)
    QuickResume,         // the game saved at power off and resumed at the next boot
    BluetoothAudio,      // Bluetooth audio (A2DP) and its volume
    KeepRunning,         // Keep Running in Background: the game kept frozen behind Nano's home
    // Gamepad Settings > Button Mapping > Edit Button Mappings (App): opens LineageParts' button
    // mapping editor, an Android app. The firmware only; Linux's equivalent is Nano's own Button
    // and Axis Remap rows.
    AppButtonMappings,
    // Battery > Battery Saver (global low_power) and the XMB's Battery Saver row: Android's own
    // battery saver. The firmware only; Linux hides it (the owner's Linux settings split of
    // 2026-12-11, W40-C9): its power is the Performance Mode profiles.
    BatterySaver,
    // Custom Button Actions' Launch Activity: an Android activity. The firmware only; Linux has no
    // activities (OQ-ACTIONS, DECISIONS.md CU-W40-D5-3).
    PadActionActivity,
    // Custom Button Actions' Launch App and Run Shell Command. The firmware; Linux with thimsy-padd
    // (OQ-ACTIONS): the home starts an emulator definition padd asks for (platform/seams/PadOpen.h,
    // CU-W40-D5-9), and the session runs a command as an ordinary user under the shell gate
    // (thimsy-pad-shell, CU-W40-D5-10).
    PadActionLaunch,
    // Gamepad Settings > Button Mapping > Per-App Actions: rules for the app in front. The firmware's
    // apps are Android packages; Linux's are the emulator definitions (Emulators::padActionApps),
    // which padd keys the rules by (sys.thimsy.game.definition; CU-W40-D5-2, CU-W40-D5-6).
    PerAppPadActions,
    // An app on Dual Screen's second screen, and moved between the screens while it runs: Move to
    // Other Screen, Open on Monitor and Open on Built-in Screen. The firmware: system_server's task
    // move (NanoMoveApp.h). Linux: not yet; the second screen there is the home's and the Quick
    // Menu's, and a running app moves when the session re-targets its lease (DUAL-2b, after the
    // device check of OQ-LEASES; DECISIONS.md CU-DUAL-15).
    SecondScreenApps,
    // The Control Center: the dashboard on a two-panel device's bottom panel while an app runs on the
    // top (NanoControlCenter.cpp) and its rows (Control Centre, Control Centre Double Tap and Timeout).
    // The firmware: the overlay draws it on the second panel's SurfaceFlinger surface. Linux: on the
    // bottom panel's lease, while the session splits the panels (DECISIONS.md CU-DUAL-PANEL-5, -7).
    ControlCenter,
    // Per-app Screen Orientation (Quick Menu > Display over a game, and an app's options): the
    // system turns an app's output to the orientation Nano picks for it (appOrientSet's file and
    // sys.gammaos.nano.force_orientation). The firmware: WindowManagerService reads the key.
    // Linux: the app-orientation marker, which thimsy-nano installs (parity plan item 20: Nano's
    // Launcher and overlay turn the output); without it the rows hide, since nothing would apply it.
    AppOrientation,
    WirelessDebugging,   // Wireless Debugging (Android: adb over Wi-Fi; Linux: SSH, parity-14)
    // The device has Wi-Fi: the Wi-Fi switch, screen and tile, the Internet Connection settings and the
    // setup's Wi-Fi page. A radio that is off still counts. The firmware: every device has it. Linux:
    // sys.thimsy.net.wifi, unset until the session knows (shown); it changes while Nano runs, as a USB
    // Wi-Fi stick comes and goes, so ask when a menu is built and never keep the answer.
    Wifi,
    // The device has Bluetooth (off still counts): the menus' Bluetooth device screens. The firmware: every
    // device has it. Linux: ro.thimsy.device.bluetooth, as the Bluetooth switch (bluetooth_on).
    Bluetooth,
    // The user decides whether the emulators' files are on the card: Move Emulator Files to microSD, Keep
    // Emulator Files on microSD and the setup's row. The firmware: Android's emulators keep them in their own
    // folders until then. Linux: never; saves are on the games drive or a card by themselves
    // (Launcher's settleCardFiles, DECISIONS.md CU-CARD-FILES).
    EmulatorFilesMove,
    // Developer Options > Debugging Password: setting root's SSH password at any time. The firmware:
    // never; adbd has no password. Linux: where USB and Wireless Debugging are SSH.
    DebugPassword,
    Count                // not a capability: how many there are
};

class Capabilities {
 public:
    virtual ~Capabilities() = default;
    virtual bool has(Cap cap) const = 0;
};
// --- end Capabilities ----------------------------------------------------------------------------

// --- Settings (W6-caps) --------------------------------------------------------------------------
// The settings dispatcher behind NanoMenuSettingsTree.h's readSettingValue, writeSettingValue and
// settingSupported (the settings tree's rows, the XMB's settings bindings, and their direct
// callers). A setting is a store and a key: kProp is a property (a Nano preference, or a key another
// part of the system reads), kGlobal, kSecure and kSystem are the platform's system settings tables
// (Android's Settings.Global, Secure and System); the values are android::SettingSource's
// (NanoMenuSettingsTree.h). The firmware's is Android's code, moved: property_get and property_set,
// `settings get` and `settings put`, and the post-write hooks that make some writes take effect
// (platform/firmware/Settings.cpp); it supports every key. Linux's answers from a keyed table:
// Nano's own preferences through the property store, the few system settings Linux implements
// itself, and nothing else, so an unknown key is unsupported (platform/linux/Settings.cpp). The
// host's supports what its config does not turn off (platform/host/FakeSettings.cpp). Any thread;
// read and write may block (the firmware's run a command for the system tables).
enum class SettingSource { kNone, kProp, kGlobal, kSecure, kSystem };

class Settings {
 public:
    virtual ~Settings() = default;
    // Whether the platform keeps `key` of `source` and gives a write to it its effect, or (read-only
    // state, such as the device's name) provides it; the menus hide a row bound to an unsupported
    // setting. Does not block.
    virtual bool supports(SettingSource source, const std::string& key) const = 0;
    // The stored value; `def` when there is none, it can't be read, or the setting is unsupported.
    virtual std::string read(SettingSource source, const std::string& key, const std::string& def) = 0;
    // Stores `value` and applies it. A write to an unsupported setting does nothing (logged once
    // per setting) and returns false; false too when the store refused the value.
    virtual bool write(SettingSource source, const std::string& key, const std::string& value) = 0;
};
// --- end Settings --------------------------------------------------------------------------------

// --- Emulators (W8-EMU) --------------------------------------------------------------------------
// Which emulators this platform can run, and the image's own default emulator per system (OA-38: a
// pick this platform cannot run starts with that default instead). Nano names an emulator the same
// way on every platform, as its launch fields do: a libretro core by its Android file name
// (<core>_libretro_android.so) and a standalone emulator by its Android package. The firmware's
// answers are NanoMenu::coreSoExists and packageInstalled, moved (platform/firmware/Emulators.cpp);
// Linux's come from the image's core folder and the emulator definitions, which are read once, at the
// first question (platform/linux/Emulators.cpp); the host's from the config's scripted lists
// (platform/host/FakeEmulators.cpp). Any thread; each call may touch the filesystem.

// One system's emulator in the launch fields' terms (NanoMenu::XmbSystem's): a core, or an app.
struct SystemEmulator {
    std::string system;   // the system's id, which is its ROM folder for the built-in systems ("psx")
    std::string coreSo;   // a libretro core, "<core>_libretro_android.so"; "" for an app
    std::string package;  // a standalone emulator's package; "" for a core
    std::string intent;   // the app's am start template ({file.uri} and the rest); "" for a core
};

// One core's option values for this device (W40-D2d, CU-CORES-4), which the hotkey provisioning
// writes into RetroArch's options file for the core only where the key is unset (NanoHotkeys.h
// Host::coreOptions, nanora::CoreOptions).
struct CoreOptions {
    std::string library;   // the core's library_name, which names its options folder and file
    std::vector<std::pair<std::string, std::string>> options;   // key, value
};

// One app a Per-App Actions scope can name (W40-D5b, CU-W40-D5-6).
struct PadActionApp {
    std::string id;     // what the scope keeps (persist.gammaos.gamepad.pa<N>_pkg)
    std::string label;  // its name in the picker
};

// One row of the Applications list (W40-D10, CU-W40-D10-1).
struct ListedApp {
    std::string package;  // what launchInstalledApp starts: an Android package, or Linux's "emu:<id>"
    std::string label;    // its name in the list
    std::string icon = std::string();   // its picture's file, a PNG; "" for none (Nano's placeholder)
};

// A browser the platform lists itself (CU-BROWSER): nano_browsers.txt's three fields.
struct BrowserApp {
    std::string package;    // "emu:<id>" on Linux
    std::string label;      // its name in Default Browser
    std::string component;  // "emu:<id>/<entry>": what launchUrl hands the URL launch
};

// A system the platform's own software adds to Nano's list (W40-D10, CU-W40-D10-2): Linux's PortMaster
// ports, the PortMaster playlist, as the firmware's build adds Android Games (nano-systems.txt). Nano
// adds it once, on this device only (deviceOnly), when no system has its folder name; the user may
// change it afterwards like any other system.
struct PlatformSystem {
    std::string romDir;     // its folder name and id ("ports")
    std::string name;       // shown in Nano ("PortMaster")
    std::string shortName;  // the short name ("PM")
    std::string folder;     // the one folder its games are in, scanned without subfolders ("/roms/ports")
    std::string package;    // the emulator that starts them ("emu:portmaster")
    std::string exts;       // accepted extensions, comma-separated, with dots (".sh")
    // A gamelist.xml the platform keeps for its games ("/roms/ports/gamelist.xml", PortMaster's
    // gameinfo.xml merged by gamelist-merge.py), read before ES-DE's own, so ES-DE's entries, read
    // after it, win (esdesys::gamelistsInReadOrder); "" for none. Its <path>s are relative to its own folder.
    std::string gamelist;
    // The picture (a PNG) of a game that has none: a port's cover and screenshot come from its own folder,
    // by the gamelist (NanoPlatformArt.h). "" for none (Nano's placeholder).
    std::string icon = std::string();
};

// An emulator the user added, for one system it plays: a row of its own in Nano's emulator catalog
// (nanosys::addOwnEmulator).
struct OwnEmulator {
    std::string name;       // shown in Nano ("My DS")
    std::string package;    // what starts it ("emu:<id>")
    std::vector<std::string> packages;   // the Android packages it stands for; may be empty
    std::string system;     // the system's ES-DE folder name ("nds")
    std::string exts;       // the file types it opens, comma-separated, with dots (".nds,.zip"); "" not said
};

class Emulators {
 public:
    virtual ~Emulators() = default;
    // The libretro core `coreSo` (Nano's name for it) can run here. True for "": no core to check.
    virtual bool coreInstalled(const std::string& coreSo) = 0;
    // The standalone emulator `package` can run here. True for "": no app to check.
    virtual bool appInstalled(const std::string& package) = 0;
    // Whether the emulator catalog counts the standalone `package` as ready to pick, given
    // whether Android's package list names it (`inPackageList`). The firmware: the list alone,
    // as the catalog always counted it -- appInstalled() fails open when the list cannot be
    // read, which must not make every standalone look ready on Android. Linux has no package
    // list, so its runnable definitions answer instead (CU-YABA2-LINUX-1).
    virtual bool catalogAppReady(const std::string& package, bool inPackageList) = 0;
    // What can run here is known now, so a choice made from coreInstalled and catalogAppReady is not
    // made too early (the split-off folders heal, once per config). The firmware: RetroArch's cores
    // folder and the package list can be read, which a cold boot has only after the unlock. Linux: the
    // emulator definitions loaded and there are some. One look, no wait; the render thread asks.
    virtual bool choicesReady() = 0;
    // The image's default emulator for each system it has one for, which Nano writes into the
    // device's store of defaults on its first run (OA-38). Empty when the image's defaults are the
    // systems shared code already reads: the firmware's are the build's nano_systems.json, else
    // Nano's built-in table (NanoMenu::imageEmuDefaults has them all). A platform with a table here
    // also marks a system without a default in it off (OA-55 Q15) and gives seeded systems its
    // defaults (parity-02), so the firmware's stays empty.
    virtual std::vector<SystemEmulator> imageDefaults() = 0;
    // This platform's shipped builds kept the emulator picks in ES-DE's labels in store mode, so the
    // first start of a build with per-device picks imports them once (OA-55 Q5). False where no
    // build has shipped (Linux, the host).
    virtual bool shippedLabelPicks() = 0;
    // The core options this device's image sets, each core once (W40-D2d): Linux's from the image
    // definitions' core_options (CU-CORES-4); none on the firmware, whose cores keep their defaults.
    virtual std::vector<CoreOptions> coreOptions() = 0;
    // The apps Gamepad Settings > Button Mapping > Per-App Actions offers (W40-D5b, CU-W40-D5-6):
    // nullopt where Nano lists the installed apps itself (the firmware: loadInstalledApps' Android
    // packages, which gammapad matches the app in front by); Linux's are the emulator definitions
    // that can run here, by id, which padd matches the running launch by (sys.thimsy.game.definition).
    virtual std::optional<std::vector<PadActionApp>> padActionApps() = 0;
    // The Applications list (W40-D10, CU-W40-D10-1): nullopt where Nano lists the installed apps itself
    // (the firmware: loadInstalledApps' Android packages); Linux's are the emulator definitions of kind
    // "app" that can run here (installed, shown on this device), by "emu:<id>", which the launcher
    // starts with no game, sorted by name. Linux publishes whether it is empty as
    // sys.thimsy.apps.listed (Cap::Applications).
    virtual std::optional<std::vector<ListedApp>> applications() = 0;
    // The systems the platform adds (PlatformSystem): none on the firmware, whose build lists Android
    // Games itself; on Linux the PortMaster playlist while a port definition can run here.
    virtual std::vector<PlatformSystem> platformSystems() = 0;
    // The emulators the user added, which Game Systems lists under their own names (the owner,
    // 2026-12-27): Linux's from the user's emulator definitions that can run here, one for each system;
    // none on the firmware, where an emulator is an installed app.
    virtual std::vector<OwnEmulator> ownEmulators() { return {}; }
    // The platform lists the browsers itself (CU-BROWSER): Linux writes nano_browsers.txt from the
    // runnable browser definitions, so launchUrl never asks Android for the default browser and
    // takes the first listed when none is picked. False on the firmware (Android resolves it).
    virtual bool listsBrowsers() { return false; }
    // The browsers it lists, for writing that file: nullopt where Nano lists them itself.
    virtual std::optional<std::vector<BrowserApp>> browsers() { return std::nullopt; }
};
// --- end Emulators -------------------------------------------------------------------------------
// --- GamePause (W28-android-pause, W35) ----------------------------------------------------------
// Pauses the game under Nano's overlays and undoes it (OA-69 Q4, OA-71, OA-72), and closes it for
// Close Game / Close App. Shared code decides when (overlaypause::Hold and raiseHolds in
// NanoOverlayPause.h, kept by NanoMenuOverlay.cpp); the platform decides how, and which call each exit
// makes is overlaypause::releaseCall's. The firmware's runs the driver the game's hotkey profile names,
// by default `appctl`, nano-144's freeze through system_server's thimsy_app_control (a native
// session by its cgroup), else ShaderControl's NanoPauseActivity, RetroArch's command port or SIGSTOP;
// the PSP clock's hold never freezes (platform/firmware/GamePause.cpp, W34-1). Linux's asks the stage
// for reason `menu` on stage.sock (RetroArch's PAUSE_TOGGLE) and closes the plane hook's gate
// (docs/linux/overlay.md 2A.5 and section 6; platform/linux/GamePause.cpp). The host's records each
// call (platform/host/FakeGamePause.cpp). Every call is safe when nothing is paused.
class GamePause {
 public:
    virtual ~GamePause() = default;

    // Any thread; returns at once, and the platform carries the requests out in order on its own
    // thread. pause: the hold's set of reasons (overlaypause::kReason*) is now `reasons`, never 0:
    // the first reason arrived, or the set changed while held (Linux pauses once for any set; the
    // firmware pauses the menu's and the clock's reasons differently). `package` is the app under the
    // overlay.
    // resume: undo the pause it made, as a menu close does (a game the player had paused stays paused
    // where the driver can tell).
    virtual void pause(const std::string& package, unsigned reasons) = 0;
    virtual void resume() = 0;
    // resume, but only the game named: a main screen change's waiting resume (NanoMenuOverlay.cpp's
    // swapResumeWait) must not thaw a different game a newer raise holds (SYNC54 slice 5). A game
    // that is not held, or another game held, is left as it is. Any thread; returns at once.
    virtual void resumeTarget(const std::string& package) = 0;
    // The worker's read-back: this game is held now, or a suspend of it is scheduled to be tried
    // again (the firmware's busy-binder retry), so the ask still stands. The menu asks instead of
    // reckoning from its own flags (overlaySwapSuspended; needsSuspend's clientEffective). Any
    // thread; reads the platform's own state and does not block.
    virtual bool held(const std::string& package) = 0;

    // The game is closing while paused (Close Game, Kill All, a launch over it, a power-off, the
    // microSD move's RetroArch stop). It is not resumed first: with exitKey, the platform only lets
    // the exit key Nano sends next reach the game, and returns once it can, whether or not the
    // overlay is still up (firmware: the app thawed, or the pause activity finished and the game back
    // in front; Linux: the hook's gate opened, and no `resume`, so RetroArch gets no PAUSE_TOGGLE
    // back); without, it clears its pause after the game has gone, the exit having called stopping()
    // before its stop (Linux: the gate is already open, so nothing is left). Blocks until that is done
    // (a few seconds at most on the firmware), so call it off the render thread; a power-off
    // (prepareShutdown) may call it there, since it blocks that thread for seconds anyway while the
    // game saves.
    virtual void abandon(bool exitKey) = 0;

    // Any thread; returns at once. The game is about to be stopped while paused, without an exit key
    // (overlaypause::releaseStopsFirst: before the force-stop, which on Linux is the stage's graceful
    // `close`, or closeGame), and abandon(false) follows once it has gone. Linux opens the hook's
    // gate here, with no `resume`, so the game reads the close's QUIT or SIGTERM and saves on exit
    // rather than being SIGKILLed at the gate; before closeGame's `close now` the game is sent
    // nothing, and is killed a moment later. The firmware does nothing: its force-stop and its
    // terminate are hard kills (of a frozen app too), and finishing the pause activity first would
    // bring the game back to the front for its last moments.
    virtual void stopping() = 0;

    // The game is kept running while another app starts over it (Keep Running in Background, a
    // foreground service): its pause is undone as a menu close undoes it (RetroArch's PAUSE_TOGGLE
    // is sent back), and the call blocks until it is (the app thawed, the pause activity gone and the
    // game back in front), so the pause never lands on the next app. A few seconds at most; off the
    // render thread.
    virtual void resumeKept() = 0;

    // The game must run for an action while it is held for the menu (overlaypause::needFor: its Esc
    // save before a launch over it, a quit or a power-off, a Quick Resume save, laying itself out for
    // an orientation or a screen move; Kill All thaws it before its force-stop, as nano-144 does).
    // Blocks, at most timeoutMs, until it can; true when it could in time. The firmware thaws an
    // `appctl` freeze and waits for system_server's answer (nano-144's resume-and-wait), and
    // continues a `sigstop`; its other
    // drivers' pauses leave the app able to act (their exits go through abandon), and so does Linux's
    // gate (abandon and stopping lift it before the game is sent anything), so they return true at
    // once. The hold itself stays: the menu's close or the exit's release still follows.
    virtual bool letRun(int timeoutMs) = 0;

    // Blocks, at most timeoutMs, until every pause request made so far has been carried out
    // (nano-144's client waitSent, CU-SYNC54): before a main screen swap or revert changes
    // the screens under a game that was just suspended. True when nothing waits or is in flight in time.
    virtual bool waitSent(int timeoutMs) = 0;

    // Close Game / Close App (the Quick Menu's first row) closes at once on both builds (DECISIONS.md
    // OA-80, "Close at once": nano-144's Close Game). closeAsksFirst: whether the row asks No / Yes
    // before it closes, opening on No; both builds say yes.
    virtual bool closeAsksFirst() const = 0;
    // closeGame: close the game under the overlay now, with no exit key and no save, after stopping()
    // and before abandon(false) (overlaypause::Release::kAbandonAfterGone). The firmware:
    // thimsy_app_control's terminate while it is still frozen (no thaw and no Esc save: nano-144,
    // PLAN.md 2.3), `am force-stop` only when the service gave no answer. Linux: the stage's `close now`, cgroup.kill at once (SIGKILL to the
    // game's cgroup; no QUIT, Esc or SIGTERM, so no save; not the ladder the other exits use). Blocks
    // until it is sent (the firmware: a few seconds at most), so call it off the render thread.
    virtual void closeGame(const std::string& package) = 0;
    // A close of `package` that does not go through closeGame, around all of it: the overlay's quit to
    // its launcher (overlayQuitToHome). waitClosed waits for it too. Linux: nothing.
    virtual void closeBegins(const std::string& /*package*/) {}
    virtual void closeEnds(const std::string& /*package*/) {}
    // Before `package` is started: blocks, at most timeoutMs, while a close of it is still under way
    // (the home is up before the close is through), or that close would end the game just started. True
    // when none is, at once as a rule. Off the render thread. Linux: always true, its switch joins the
    // stage's close (nanoseam::overlaylaunch::closeForSwitch).
    virtual bool waitClosed(const std::string& /*package*/, int /*timeoutMs*/) { return true; }

    // Keep Running in Background (KEEPRUN, parity item 19): freeze the kept app behind the home
    // instead of leaving it running. True once the stage says it is frozen (Linux: the stage's `park`,
    // answered `ok` once its cgroup reads frozen; only with Cap::KeepRunning), and the caller then
    // hides and lets the home come back. Blocks at most ~600 ms, so it is never called per frame.
    // Firmware: false, Android keeps the app alive through the framework (the caller's restart).
    virtual bool park() { return false; }
    // Whether this platform keeps an app behind the home only by parking it (Linux with
    // Cap::KeepRunning). Then an app park() could not freeze is closed as at any quit, never left
    // running behind a home that cannot come up over it; and Back held 3 s over a kept app parks it
    // as the Quick Menu's way home does. Firmware: false (the framework keeps it, park() unused).
    virtual bool parks() const { return false; }

    // Once, when the overlay starts: undo a pause that an earlier overlay process left behind (it
    // crashed or was stopped while it held a game).
    virtual void recover() = 0;

    // Per-app Screen Orientation changed over the running program (parity item 20): turn it live
    // to `token` (NanoOrientToken.h's resolved token) as the overlay hides. Linux sends
    // RetroArch THIMSY_ROTATION through the stage, Thimsy's SDL a `rotation` line and the rest a
    // hook `turn <delta>`; the firmware does nothing (WindowManagerService turns the app from
    // force_orientation) and answers false. True when the live turn was sent.
    virtual bool turnLive(const std::string& /*token*/) { return false; }
};
// --- end GamePause -------------------------------------------------------------------------------
// --- ExternalPads (W31-external-controllers) -----------------------------------------------------
// The controllers attached now and their player numbers, for the External Controllers screen (Quick Menu >
// Controller, Gamepad Settings > Controllers and the legacy Settings tree's Gamepad page), and the ways to
// ask for a new number and to find a controller (player_slots_plan.md section 10). The platform's controller
// service owns the numbers and applies the shared rule (NanoPadMerge.h's PlayerPlan); Nano only shows the
// list and asks. The rows, the picker and the lights are NanoExtPads.h's, one copy for every platform.
// The firmware's talks to gammapad: its slots file (/data/misc/gammapad/slots) and the
// sys.gammaos.gamepad.* properties (platform/firmware/ExternalPads.cpp). Linux's talks to thimsy-padd the
// same way: its slots file, in the same format, and its keys in the store (thimsy/padd_protocol.h;
// platform/linux/ExternalPads.cpp). The host's lists nothing and records each request
// (platform/host/FakeExternalPads.cpp). Any thread; each call reads or writes a few store keys or one
// small file and returns at once. A request is carried out a moment later, by the service: read the list
// again.

// One attached controller, the built-in controls included: NanoExtPads.h's Pad (an implementation or a
// caller that looks into one includes that header; it brings linux/input.h, which this one may not).
using ExternalPad = android::extpads::Pad;

class ExternalPads {
 public:
    virtual ~ExternalPads() = default;
    // Whether this platform's controller service lists its pads and takes requests.
    virtual bool available() = 0;
    // The attached controllers, the built-in controls among them; empty when none (or not available).
    virtual std::vector<ExternalPad> list() = 0;
    // available() and list() from one read: true when the service lists its pads (*out is them).
    virtual bool read(std::vector<ExternalPad>* out) = 0;
    // Asks the service to make pad `id` player `player` (0: Automatic). The service decides by the shared
    // rule; a request it refuses changes nothing, and it never moves the built-in controls. False when
    // the request could not be sent.
    virtual bool assign(int id, int player) = 0;
    // Asks the service to buzz pad `id` once. False when the request could not be sent; the answer comes
    // under vibratedKey() with this request's number, lastVibrateSeq().
    virtual bool vibrate(int id) = 0;
    virtual int lastVibrateSeq() const = 0;
    // Identify mode, on while the screen is open: the service reports the pads that are pressed
    // (pressedKey()) and acts on vibrate. False when it could not be asked.
    virtual bool identify(bool on) = 0;
    // The store keys of the service's two reports (NanoExtPads.h's parsePressed and parseVibrated); ""
    // when it makes none. The caller watches the first one's serial, so a still screen costs no reads.
    virtual const char* pressedKey() const = 0;
    virtual const char* vibratedKey() const = 0;
    // Whether the service numbers controllers only while Controller Enable is on (gammapad), so the
    // screen says so when it is off. thimsy-padd always runs.
    virtual bool needsControllerEnable() const = 0;
};
// --- end ExternalPads ----------------------------------------------------------------------------

// The platform's services, one member per G7 area. Each platform library derives from it to keep
// its own state, and its createPlatform() sets every member, so call sites use them untested.
struct Platform {
    virtual ~Platform();
    // Whether the platform implements `cap` (caps->has); false when caps is not set.
    bool has(Cap cap) const;
    std::unique_ptr<Display> display;  // G7-display: never null once createPlatform() returns
    std::unique_ptr<Launcher> launcher;  // G7-launch-b: never null once createPlatform() returns
    std::unique_ptr<Audio> audio;  // G7-audio: set by every createPlatform(), never null after install()
    std::unique_ptr<Volumes> volumes;   // G7-volumes
    std::unique_ptr<Power> power;  // G7-power: never null once createPlatform() returns
    std::unique_ptr<SystemActions> actions;  // G7-power: never null once createPlatform() returns
    std::unique_ptr<InputPolicy> input;  // G7-input: never null once createPlatform() returns
    std::unique_ptr<Network> net;  // G7-net: never null once createPlatform() returns
    std::unique_ptr<Boot> boot;  // W6-boot: never null once createPlatform() returns
    std::unique_ptr<Capabilities> caps;  // W6-caps: never null once createPlatform() returns
    std::unique_ptr<Settings> settings;  // W6-caps: never null once createPlatform() returns
    std::unique_ptr<Emulators> emulators;  // W8-EMU: never null once createPlatform() returns
    std::unique_ptr<GamePause> pause;  // W28-android-pause: never null once createPlatform() returns
    std::unique_ptr<ExternalPads> pads;  // W31-external-controllers: never null once createPlatform() returns
};

struct PlatformArgs {
    int argc = 0;
    char** argv = nullptr;
};

// Made by the linked platform library. Returns nullptr when the platform can't start (the reason
// is logged); main() then exits with an error.
std::unique_ptr<Platform> createPlatform(const PlatformArgs& args);

// Makes `platform` the process's platform. Call it once, from main(), before any Nano thread
// starts. Aborts with a message when `platform` is null or a platform is already installed.
void install(std::unique_ptr<Platform> platform);

// The installed platform; any thread. Never null: aborts with a message if install() was never
// called (which the rule above keeps out of the binaries that don't call it).
Platform& get();

}  // namespace nanoplat
