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

// The Linux platform's nanoplat::Launcher (docs/linux/IMPLEMENTATION.md B.6's Launch row, G7-launch-b;
// linux_handheld_plan.md 5.3 and 6.4; LAUNCH-NANO, docs/linux/DECISIONS.md CU-LAUNCH-NANO).
//
// - commit: the handshake's writes, as the firmware makes them (the property store keeps every key,
//   which Nano reads back as state, and the control keys observe them). The launcher also keeps the
//   full value of each key it wrote: the store refuses a value of 92 bytes or more (a ROM on a card's
//   long path), and then holds the key's older value, or none (requestFor).
// - The trigger: the control keys (ControlKeys.h) turn do_launch=1 or service.bootanim.nano_retroarch=1
//   into one request, debounced; main_linux.cpp gives them launchFromHandshake() as the launch
//   handler, which builds the request (LinuxLauncher::requestFor) and calls the platform's launch().
//   Only a trigger written by Nano's own commitLaunch() is a launch: one from another process is
//   logged and refused while Nano runs. A launch Nano wrote sets sys.gammaos.nano.app_launched=1
//   (kAppLaunchedKey), which Android's framework sets, so threadLoop's exit path does not wait.
// - launch: builds the launch from the emulator definitions (planFor: NanoEmuDefs.h's launch.linux
//   entry, its argv template filled from the request; Q-14), checks it (the program and the core are
//   there) and queues it. Nano's launch sites still exit after a launch, and code runs after the
//   trigger (Quick Resume saves the core's state and SRAM for RetroArch to resume from, the fades, the
//   pad grab), so the game starts only once Nano's menu thread has ended and NanoMenu is gone:
//   main_linux.cpp calls leaveQueued(), as Android starts the activity as the home exits.
// - The hand-off (O1, overlay.md 4.1 and 4.4; linux/docs/session.md "Launches" is the contract):
//   startAndLeave() writes /run/thimsy/launch.json (launchJson: the definition's id and kind, the
//   argv, the game's environment, the connector and rotation, the hook, display and close fields,
//   the ROM) and, for RetroArch, the per-launch append config (retroarchAppend), then sends the
//   session request "<seq>:launch" and Nano exits (REV4-1). thimsy-session holds Nano, makes the
//   launch's cgroups, starts thimsy-stage (or, without it, the game itself) and writes
//   sys.thimsy.game.pid. Nano starts nothing and sets no pid.
// - The test switch (Options::start, THIMSY_LAUNCH_FORK=1 in Nano's environment): the older path, in
//   which Nano forks the game itself. startQueued() and startAndLeave() then do
//   Display::releaseForChild, then fork; the child calls setsid (its own session and process
//   group), puts the signals back to their defaults, closes every descriptor but 0, 1 and 2, changes
//   to the definition's folder (cwd) and execve's the argv with Nano's environment and the game's
//   variables (gameVariables). A close-on-exec pipe tells the parent whether execve worked; when it
//   did not, or fork failed, the child is reaped, the panel is taken back (Display::reacquire) and
//   the start fails. A started child's pid is sys.thimsy.game.pid (kGamePidKey,
//   linux/docs/session.md), which the session watches (CU-SESSION-LAUNCH-9); pollChild clears it
//   when it reports the child's end. startQueued() (the resident contract, below) always forks.
// - A Nano that crashes on its way out (CU-NANO-HEAP-2): launch() also notes the queued request in
//   /run/thimsy/launch-pending.json (kPendingLaunchFile), which goes once the launch is handed over or did
//   not start. When Nano ends by a signal with the note still there, thimsy-session starts the next Nano
//   with kLaunchAgainVar, and main_linux.cpp then only hands that launch over (launchAgain): no menu, no
//   screen. Once: the note is taken before it is used, and that Nano makes none.
// - pollChild: waitpid(WNOHANG) on the child. requestChildQuit: SIGTERM to its process group.
// - The launch's end (a hand-off made, pollChild reports the child's end, or a requested launch did
//   not start): the launcher clears launch_app, launch_intent, launch_core and launch_rom, as
//   Android's framework does when it returns to Nano (nanoStopAppToHome), so the next trigger never
//   reads a stale core or ROM.
//
// - Nano exits after a launch (review findings linux-host-impls-1, -2, -6; REV4-1): main_linux.cpp
//   hands the queued launch over with leaveQueued() and returns, as Android's home exits when it
//   starts a game, so no thread ~NanoMenu leaves behind (the render watchdog, the scan workers)
//   outlives the process for the game's length. Nano exits 0 (kExitLaunchOver) after a launch,
//   handed over, started or not, else kExitNoLaunch.
//
// - runningEmulators (W37-arcade): the game sys.thimsy.game.pid names while /proc has its process, and
//   the launches parked behind the home (parkedEmulators), whose programs still have their settings open.
//   The session writes sys.thimsy.game.definition with it: that definition's Nano id (its first
//   Android package, else "emu:<id>"). Without it, the process's executable (/proc/<pid>/exe, else
//   its first argument) through emulatorIdFor: Options::retroarch is RetroArch (kRetroarchPackage),
//   and a definition's program is that definition. The overlay, another process, reads the same
//   keys, so it gets the same answer.
// - retroarchFiles (W37-arcade): Options::retroarchConfig, the config every launch passes, as both the
//   default and the launch config, its folder's config/ for "default", paths as they are (no FUSE),
//   ready while the config's folder is there (retroarchFilesFor).
//
// nanoExitsOnLaunch() is true, as the firmware's: Nano exits after every launch (above), and
// linuxplatform_test pins it; nothing reads it. The resident contract (startQueued(), pollChild(), waitForChild()) is kept for
// the fork's tests; overlay.md 3.1 rejected a resident home, and every launch is handed over.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "CardFiles.h"
#include "ControlKeys.h"
#include "NanoAutoState.h"
#include "NanoEmuDefs.h"
#include "NanoJson.h"
#include "NanoPlatform.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace launcher {

// One environment variable: its name and value.
using EnvVar = std::pair<std::string, std::string>;

// How a launch starts (Launcher.h above).
enum class Start {
    Auto,     // HandOff, unless Nano's environment has kForkSwitchEnv=1 (read once, by create())
    HandOff,  // launch.json and the session's "launch" request (O1)
    Fork,     // the test switch: Nano forks the game itself and writes sys.thimsy.game.pid
};

// The test switch's variable: "1" in Nano's environment makes Start::Auto fork.
extern const char kForkSwitchEnv[];
// The session request the hand-off sends (linux/docs/session.md, "Launches").
extern const char kLaunchVerb[];
// The files under Options::runDir: launch.json, RetroArch's per-launch append config (LIBRARY-FORMAT.md
// 4.17) and the autoconfig folder the append config names (prepareAutoconfig).
extern const char kLaunchJsonFile[];
extern const char kAppendFile[];
// Under Options::runDir: the launch queued here and not handed over yet, for the Nano after a crash
// (linux/docs/session.md, "Launches", is the contract): version 1, pid (this Nano's), queued_ms
// (CLOCK_BOOTTIME), the request's fields, resume (the boot's Quick Resume launch) and state_settled.
extern const char kPendingLaunchFile[];
// In Nano's environment, from the session: the pid of the crashed Nano whose noted launch this one hands over.
inline constexpr char kLaunchAgainVar[] = "THIMSY_LAUNCH_AGAIN";
// Thimsy's SDL turns the picture for the panel unless this is 0 (the SDL patch): set for a config
// rotation, whose emulator turns its own picture (W40-D2e).
extern const char kSdlRotateVar[];
extern const char kAutoconfigDir[];
// Quick Resume (parity-07; docs/linux/DECISIONS.md CU-QUICK-RESUME): Game Settings > Quick Resume;
// the one-shot flag the boot resume writes before its hand-off (read and cleared by the launch it
// starts, which alone gets savestate_auto_load); the session's record that the last power off saved the
// game (nanoautostate::kSavedRecord; cleared at every launch, refused ones included); and whether this
// launch has Quick Resume ("1" or "0", written as it starts: with "1" the session has RetroArch write its
// state at a power off; linux/docs/session.md).
extern const char kQuickResumeKey[];
inline constexpr char kLaunchResumeKey[] = "sys.thimsy.launch.resume";  // here, as Boot.cpp writes it
extern const char kQrClosedKey[];
extern const char kLaunchAutosaveKey[];
// The user's own savestate_auto_save and _load, and what the last RetroArch launch appended over them
// (nanoautostate::AutoStateRecord; CU-GROUP-PARITY-A-2). Kept: RetroArch may have saved the appended values.
extern const char kRetroarchAutoStateKey[];
// "game" or "app": what a switch (switchFromHandshake) is starting, or what startAndLeave could not hand
// over, by Nano's rule
// (nanolaunchguard::launchIsGame). thimsy-session passes it on in the launch_failed notice and clears it.
extern const char kLaunchNextKindKey[];
// Where the retroarch-joypad-autoconfig package installs the udev profiles for common pads (P-56).
// Defined here, not in Launcher.cpp: Options' default constructor names it, and code that builds an
// Options without linking the launcher (ButtonMapPaths.cpp and its test) must still link.
inline constexpr char kShippedAutoconfigDir[] = "/usr/share/retroarch/autoconfig/udev";
// The session's key for the running definition's id (linux/docs/session.md, Launches step 3).
extern const char* const kGameDefinitionKey;  // thimsy::padd::kGameDefinitionKey
// The players thimsy-padd publishes (thimsy/padd_protocol.h).
constexpr int kPlayers = thimsy::padd::kMaxPublishedPlayers;

// Where the image keeps what a launch runs, and where the launch writes its files.
struct Options {
    // RetroArch as runningEmulators, Emulators and retroarchFiles know it. A launch runs the program,
    // the core folder and the config RetroArch's definition names (mods/emulators/retroarch.json:
    // the same paths).
    std::string retroarch = "/usr/bin/retroarch";
    std::string coreDir = "/usr/lib/libretro";                                 // <name>_libretro.so
    std::string retroarchConfig = "/storage/.config/retroarch/retroarch.cfg";  // plan 6.2's main config
    // The game's HOME, where RetroArch's "~/" paths lead (retroarchFilesFor); "": Nano's own.
    std::string home;

    Start start = Start::Auto;
    // launch.json, the append config and the autoconfig folder (tmpfs: the session's /run/thimsy).
    std::string runDir = "/run/thimsy";
    // padd's mappings (thimsy/padd_protocol.h): the SDL file and the players' autoconfig profiles.
    std::string inputDir = thimsy::padd::kInputDir;
    std::string shippedAutoconfigDir = kShippedAutoconfigDir;
    // What the image has for RetroArch's system folder: <core>/ holds that core's files (C-BIOS for
    // bluemsx, linux/package/cbios), copied where they are missing (copySystemFiles); every core's when
    // RetroArch starts in its own menu, with no core named.
    std::string shippedSystemDir = "/usr/share/thimsy/retroarch-system";
    // The emulator definitions; nullptr: the process's own (Emulators.h emulatorDefinitions()). Must
    // outlive the launcher.
    const std::vector<android::nanoemudefs::Definition>* definitions = nullptr;
    // Under which root a definition's program is looked for ("" on the device).
    std::string definitionsRoot;
    // The device, for OA-22's visibility; unset: Emulators.h deviceFacts().
    std::optional<android::nanoemudefs::DeviceFacts> facts;
    // The card in use, for {card} and the emulators' files; empty: the installed platform's
    // Volumes::emulatorCard().
    std::function<std::string()> cardRoot;
    // The saves on the card (CardFiles.h): settled before each start whose files nobody has open. `card` and
    // `notice` are the launcher's own unless set.
    cardfiles::Options cardFiles;
    std::string toastFile = "/data/system/nano_prompt/toast.json";   // a notice of it (NanoPrompt.h kToastFile)
    // Sends a thimsy-session request; empty: controlkeys::sessionRequest (the one sequence every
    // request of Nano's shares).
    std::function<void(const std::string& verb)> sessionRequest;
    // switchFromHandshake's answer wait: sends verb, true on "<seq>:ok". Empty: with sessionRequest
    // set (tests) it is called and taken as ok; else sysseams::requestAndWait (SysSeams.h).
    std::function<bool(const std::string& verb, std::string* error)> sessionRequestAndWait;
    // One stage.sock verb for a failed switch ("close"); empty: GamePause's sendStageVerb.
    std::function<bool(const std::string& verb)> stageVerb;
    std::string stagePath;  // "" = $THIMSY_STAGE_SOCK, else /run/thimsy/stage.sock
    // How long a parked launch's close for the next one may take (setParkedProvision): the session's
    // answer to the request, and the program's end. The second is under the stage's 20 s between two
    // games (thimsy-stage stage_core.rs between) and over the ladder of a program with SeedlessDS's 5 s
    // of grace (9 s). Shorter in tests.
    int parkedAskWaitMs = 5000;
    int parkedCloseWaitMs = 15000;
    std::string intentFile;   // "" = PlanContext's own
    // The lock every provisioning run takes before it writes an emulator's settings ("": the
    // hotkeys' and RetroArch's, nanora::kRaConfigLock), held while a config rotation is written.
    std::string provisionLock;
    // The auto states Quick Resume made (nanoautostate::QuickResumeStates).
    std::string autoStatesFile = "/data/system/nano_autostates.txt";
    // Whether the platform can Quick Resume (parity-07); empty: the installed platform's
    // Cap::QuickResume.
    std::function<bool()> quickResumeCap;
};

// RetroArch's Android package: a package launch of it, or of no package (launch_app "", which Nano
// and the framework read as RetroArch), starts RetroArch with no content.
extern const char kRetroarchPackage[];

// The game's pid for thimsy-session (linux/docs/session.md): the session writes it for every launch;
// this launcher only through the test switch.
extern const char kGamePidKey[];

// sys.gammaos.nano.app_launched: "1" once launchFromHandshake has taken Nano's own launch (queued
// or refused), as Android's framework sets it when it starts the app. threadLoop's exit path waits
// for it (up to ~10 s of "Loading..."), so on Linux it ends at once. thimsy-session clears it (and
// app_drawn) when the game ends and before it starts Nano with no game running: a stale "1" reads
// as a game in front of Nano (no idle sleep, no ES-DE card sweep, BIOS installs refused).
extern const char kAppLaunchedKey[];

// thimsy-nano's exit status after its menu ended (thimsy-session restarts Nano at once, its back-off
// reset, after kExitLaunchOver when no game runs; any other end counts as a crash).
constexpr int kExitLaunchOver = 0;  // a launch was asked for: handed over, left running, or not started
constexpr int kExitNoLaunch = 1;    // the menu ended with no launch

// The core's library name from Nano's Android core path:
// "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so" -> "snes9x". "_libretro_android.so",
// "_libretro.so" or ".so" is stripped (plan 6.4). "" when the path names no usable core.
std::string coreName(const std::string& corePath);

// ---- The game's environment (controls.md P-7, P-13, P-57; S-17; D-2c) ----

// RetroArch's Auto Save State and Auto Load State; the rules are NanoAutoState.h's.
using android::nanoautostate::AutoState;

// What the game's environment and launch.json read at the start, once per launch (never per frame).
struct GameFacts {
    std::string locale;          // persist.sys.locale ("" is Nano's default, en-US)
    bool docked = false;         // sys.thimsy.display.docked is "1" and .output names a connector
    // Dual Screen with the monitor as the main screen (sys.gammaos.display.main_now is "monitor" and
    // .output names a connector): never docked, but the game takes Nano's place on that monitor
    // (the session leases it the main screen, core/dual_screen.rs), so it is launched as a docked one is.
    bool dualMonitor = false;
    int sticks = -1;             // the handheld's analog sticks (ro.thimsy.device.sticks); -1 not known
    std::string output;          // that connector ("HDMI-A-1") while docked or dualMonitor, else ""
    int panelRotation = 0;       // device.json's panel.rotation (ro.thimsy.device.panel.rotation), clockwise
    std::vector<std::string> players;   // sys.thimsy.padd.player.1 to .kPlayers, "" where unset
    // Dual-Stack Display's packages (persist.gammaos.dualstack.pkgs, NanoPkgList.h): a game whose
    // package is here spans both panels of a two-panel device (DUAL-PANEL-c, CU-DUAL-PANEL-8).
    std::vector<std::string> dualStack;
    // Per-app Screen Orientation's resolved token for this launch (parity item 20,
    // NanoOrientToken.h): set by prepareRun from the plan's package, since gameFactsNow does not
    // know it. "" (not resolved, as in a bare gameFactsNow) turns nothing beyond the panel.
    std::string orientToken;
    // The accelerometer's turn now (display::kAccelTurnKey, the session's Accel module, IIO-ACCEL):
    // what a token of "auto" turns by (orienttoken::turnFor). Anything but 90, 180 or 270 (no
    // sensor, nothing published) is Landscape, as the home's Auto reads then.
    int accelTurn = 0;
    // RetroArch's own Auto Save State and Auto Load State as the user set them (nanoautostate); set by
    // prepareRun for a RetroArch launch.
    AutoState userAutoState;
};
// Reads them from the store.
GameFacts gameFactsNow();
// Whether the game runs on a monitor: docked, or Dual Screen with the monitor as the main screen, with
// its connector named. The monitor is never turned, the game is told its connector (THIMSY_OUTPUT)
// and launch.json names it, so thimsy-stage watches it for an unplug.
bool onMonitor(const GameFacts& facts);

// The locales the image generates (linux/configs/fragments/features/locales.fragment): one for
// each of System Language's 22 choices (NanoMenuStrings.cpp kLocaleInfo), "<ll>_<RR>.UTF-8".
const std::vector<std::string>& imageLocales();
// persist.sys.locale ("en-US", "zh-Hant-TW", "pt-BR", "iw-IL") as one of imageLocales(): the language
// and region as written when the image has them, else the language's own region in System
// Language's table (the language, zh's script included, as Nano's menu reads it: NanoLocaleCode.h). "" when System Language
// has no such language. An empty value is Nano's default, en-US.
std::string posixLocale(const std::string& androidLocale);

// The variables Nano gives every game, in this order:
//   SDL_JOYSTICK_HIDAPI=0                     no game reads a pad's hidraw behind thimsy-padd, which
//                                             would skip ABXY Swap, the hotkeys and menu blocking;
//   SDL_JOYSTICK_DISABLE_UDEV=1               SDL watches /dev/input itself (inotify), so a pad that
//                                             joins or leaves during a game is noticed: libudev-zero
//                                             tells a running program nothing (CU-SEEDLESS-PIN-5);
//   SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0    SDL reads a Nintendo pad by position, not by its labels;
//   SDL_GAMECONTROLLERCONFIG_FILE=<sdlMappings>   the players' mappings, which thimsy-padd writes;
//   SDL_JOYSTICK_DEVICE=<nodes>               the players' devices that stand now, player 1 first
//                                             (sdlDeviceOrder); left out when padd publishes none;
//   THIMSY_PAD_STICKS=<0, 1 or 2>             how many analog sticks the handheld has (device.json's
//                                             pad.sticks), for a program whose own defaults need one:
//                                             with 0 ScummVM's D-pad moves its pointer (its patch 0001)
//                                             and PortMaster's ports take their files for no stick
//                                             (mod_Thimsy.txt); left out when not known;
//   LANG, LANGUAGE, LC_MESSAGES               System Language (posixLocale; S-17); left out when it
//                                             has no image locale;
//   THIMSY_OUTPUT=<connector>                 on a monitor (onMonitor: docked, or Dual Screen's main
//                                             screen): the connector the game draws on (D-2c), for
//                                             Thimsy's SDL and the plane hook.
// No ALSA_CARD: the session's sound card contribution (AUDIO-ROUTE) is its one source (REG-SESSION).
std::vector<EnvVar> gameVariables(const GameFacts& facts,
                                  const std::string& sdlMappings = thimsy::padd::kSdlMappingPath);
// SDL's joystick list begins with SDL_JOYSTICK_DEVICE's nodes, in this order, then takes what else is in
// /dev/input by event number. So a program that numbers its players by SDL's list, and can name no device
// in its settings (Flycast's first four, ScummVM's one), has padd's player N at N, though a device made
// again in the session has a later node. An order only: nothing is bound, and nothing is stored.
// "/dev/input/event7:/dev/input/event9"; "" when no player has a node.
std::string sdlDeviceOrder(const std::vector<std::string>& players);
// Player N's device's name: "Thimsy Gamepad", "Thimsy Player 2" to "Thimsy Player 16" (padd's
// core/Mappings.h playerDeviceName).
std::string playerDeviceName(int player);
// The pad variables alone (the first four above).
std::vector<EnvVar> padVariables(const std::string& sdlMappings = thimsy::padd::kSdlMappingPath);
// vars with later entries replacing earlier ones of the same name, in first-seen order.
std::vector<EnvVar> mergeVariables(const std::vector<EnvVar>& first, const std::vector<EnvVar>& then);

// base (NULL-terminated "NAME=value" strings) with `set` applied, each replacing any value base has.
std::vector<std::string> gameEnvironment(char* const* base, const std::vector<EnvVar>& set);
// base with padVariables(sdlMappings) applied.
std::vector<std::string> gameEnvironment(char* const* base,
                                         const std::string& sdlMappings = thimsy::padd::kSdlMappingPath);

// ---- The launch, from the emulator definitions (Q-14, C-7d/launch) ----

// One launch as a definition's launch.linux entry describes it.
struct LaunchPlan {
    std::string definition;           // the definition's id
    bool userDefinition = false;      // it is the user's own file, not the image's
    std::string kind;                 // retroarch, standalone, port or app (nanoemudefs::kindName)
    std::string package;              // Nano's id for it (definitionId), however the request named it
    std::string entry;                // the launch.linux entry's id
    std::vector<std::string> argv;    // the template filled (planFor)
    std::vector<EnvVar> env;          // the entry's environment, filled
    std::string cwd;                  // filled; "" leaves the session's
    bool cwdIsHome = false;           // it is the definition's config.home: made at the launch when missing
    std::string hook = "preload";     // preload, linked or none; "" when the entry names none (left out)
    std::string display = "kms";      // kms or wayland
    std::string close = "sigterm";    // the stage's graceful step: sigterm or retroarch
    std::string closeKey;             // close step key: the key (the stage sends SIGTERM until STAGE-2)
    int closeGraceMs = 3000;
    bool closeClean = false;          // the stage's `close now` asks first (the definition's close.clean)
    int firstFrameTimeoutS = 20;
    std::string exitKey;
    std::string rotationMode = "none";
    // A config rotation (W40-D2e), or an sdl one with settings (CU-APPS-TURN-5): the emulator's
    // settings file (filled) and the settings for each
    // launch rotation, written before the game starts (applyRotationSettings).
    std::string rotationFile;
    std::map<int, std::vector<android::nanoemudefs::RotationSetting>> rotationValues;
    bool sdl = false;                 // an SDL program
    bool browser = false;             // a browser definition (CU-BROWSER): launch.json says so
    std::string url;                  // the page a browser opens; "" for its own start
    bool retroarch = false;           // RetroArch: the append config is written
    bool quickResume = false;         // parity-07: a RetroArch launch with Quick Resume on (a power off saves it)
    bool resumeLoad = false;          // parity-07: append savestate_auto_load (this resume launch only)
    std::string configMain;           // the definition's main settings file ({config}), "" for none
    std::string rom;                  // the content ("" for none)
    std::string system;               // the ROM folder's system id
    std::string core;                 // RetroArch's core name ("snes9x"), else ""
    std::string corePath;             // its file, else ""
    std::string systemDirectory;      // RetroArch's BIOS folder (its definition's "retroarch" target)
};

// What planFor needs beyond the request and the definitions.
struct PlanContext {
    std::string appendPath;           // {append}: <runDir>/ra-append.cfg
    std::string cardRoot;             // {card}: the card in use, "" for none
    android::nanoemudefs::DeviceFacts facts;
    bool quickResume = false;         // parity-07: mQuickResumeEnabled, as the Launcher read it
    bool resumeLoad = false;          // parity-07: sys.thimsy.launch.resume was 1 (one-shot)
    // A browser launch (CU-BROWSER): the intent file nanoWriteUrlLaunch wrote, read when the
    // request's intent is "file"; the chosen search engine's key
    // (persist.gammaos.nano.search_engine).
    std::string intentFile = "/data/system/nano_launch_intent.txt";
    std::string searchEngine;
};

// The launch for `request`:
// - a core (Kind::Core): the definition that takes systems.json's libretro launches (RetroArch's), its
//   entry for that core if one names it, else its frontend entry; {core.path} is <cores.dir>/<the
//   entry's core_file for the core>;
// - a package: the definition that names it (byPackage: an Android package, its id or "emu:<id>"),
//   shown on this device (OA-22); RetroArch's package, or "", is RetroArch with no core. The entry
//   whose systems hold the request's system, else the first with no systems of its own, else the
//   first.
// The template's placeholders: {file.path} the request's ROM as it is (a path, never a content URI:
// ffcbd5e1), {file.dir}, {file.name}, {file.stem}, {file.content} (its first line's launch ID,
// nanolaunch::readLaunchFileId; a ROM without one is refused), {core.path}, {home} and {config} (the
// definition's), {append}, {card}. With no ROM, a token that is only a {file.*} placeholder is left
// out; with no core, a token that is only {core.path} is left out with the option token before it
// ("-L"). Any other placeholder with no value refuses the launch. False with *error: no definition,
// not shown here, a core path that names no core, a placeholder with no value. A browser
// definition with intent "file" reads the intent file's -d URL into {url} (http, https and about
// only, at most 8 KB, no control characters; anything else refuses the launch) and takes the entry
// that has {url} when the one above has none, and its env gains
// THIMSY_SEARCH_URL and THIMSY_HOME_URL (the rotation is the session's THIMSY_PANEL_ROTATION,
// from launch.json). Reads no keys; reads
// the ROM's first 4 KB only when the template uses {file.content}.
bool planFor(const nanoplat::LaunchRequest& request, const std::vector<android::nanoemudefs::Definition>& defs,
             const PlanContext& context, LaunchPlan* plan, std::string* error);

// The argv planFor gives with options' definitions (Options::definitions, else the process's).
bool argvFor(const nanoplat::LaunchRequest& request, const Options& options, std::vector<std::string>* argv,
             std::string* error);

// What CardFiles.h moves and links for a definition: its storage.card_folder and files.shared, with /storage
// at storageDir.
cardfiles::Emulator cardFilesOf(const android::nanoemudefs::Definition& def, const std::string& storageDir = "/storage");

// Whether the definition opens `path`'s file type (C-7d/launch): RetroArch's for `core` from its
// core info file (under root), any other's from its entry's list, else its own. True when the list is
// empty (nothing to check). Nano's disc rule (raCoreTakesM3u, through the EmulatorPaths seam) reads
// the same lists, so a playlist reaches only a core that opens it, and any other emulator gets the
// chosen disc's own file; the launcher logs a launch this says no to and starts it as asked (the
// firmware hands over what was committed too).
bool acceptsContent(const android::nanoemudefs::Definition& def, const android::nanoemudefs::LinuxLaunch& entry,
                    const std::string& core, const std::string& path, const std::string& root = std::string());

// ---- The files a launch writes (O1, RA-PADS, P-56) ----

// The append config's text (LIBRARY-FORMAT.md 4.17, controls.md 11.3 items 1 and 2): RetroArch's
// udev joypad driver with autodetection, joypad_autoconfig_dir at autoconfigDir (the players'
// profiles and the shipped set, prepareAutoconfig) and system_directory at the BIOS folder (when
// known). Nothing of the players: each port's device is reserved by its fixed name once, in
// retroarch.cfg itself (mods/hotkeys/linux/retroarch.json; OA-86), and is the user's to change.
// Values are quoted; a '"' or control character is dropped. Also the keys the image's RetroArch relies on (W40-D2b,
// DECISIONS.md CU-W40-D2-4): stdin_cmd_enable (the stage's QUIT and the hotkey router's
// retroarch_cmd), video_driver gl (glcore waits on RA-3), video_rotation from launchRotation (degrees
// / 90, as the hook reads THIMSY_PANEL_ROTATION). RetroArch's widgets, messages and input overlays are the
// user's own settings: RetroArch leaves them out itself while it, not a display plane, turns the picture
// (gpl/patches/retroarch 0007; CU-TURN-5). savestate_auto_save and savestate_auto_load are in every
// append config: the user's own values, and auto load at the boot's resume launch
// (nanoautostate::appendedAutoState).
std::string retroarchAppend(const LaunchPlan& plan, const GameFacts& facts, const std::string& autoconfigDir);

// More lines for the append config: the folders in retroarch.cfg's text that were saved while a game's HOME was
// "/" (images before CU-ARCD-5). RetroArch saves a path under its HOME as "~/...", so "/usr/share/libretro/info"
// went into the user's file as "~/usr/share/libretro/info" and, with HOME=/storage, names a folder that is not
// there: no core information, no menu assets, no shaders (CU-ARCD-7). Each is given as the folder it was;
// RetroArch saves it so at its next exit. "" for a file with none, and never a key `append` already sets.
std::string retroarchOldHomeFolders(const std::string& cfgText, const std::string& append);

// Fills <dir>/udev with links to every *.cfg of shippedDir (once per boot: a marker file
// .thimsy-linked records it) and to each player's profile in paddDir ("<playerDeviceName(N)>.cfg", made
// again each time, so a profile padd wrote later is seen). RetroArch reads one autoconfig folder, and its udev subfolder
// first (tasks/task_autodetect.c), so both sets are linked into one. False with *error when the
// folder cannot be made; a missing shipped set is no error (a tier without the package).
bool prepareAutoconfig(const std::string& dir, const std::string& shippedDir, const std::string& paddDir,
                       std::string* error);

// Copies the files under `from` that `to` lacks, folders included (CU-IMAGE-APPS-2). A core reads one
// system folder, which is the user's, so what the image ships for it (Options::shippedSystemDir) goes in
// there; Android's image does the same as it provisions the emulators. Nothing that is there is changed,
// by any kind of entry of that name. Copies, not links: a card's FAT or exFAT holds none. A `from` that
// is not there is no error (nearly every core). False with *error at the first file that failed, the
// others still copied.
bool copySystemFiles(const std::string& from, const std::string& to, std::string* error);

// Keep Running in Background (KEEPRUN, parity item 19): the session's list of the launches parked behind
// the home (linux/docs/session.md "Parked launches"), under Options::runDir: an array of {n, definition,
// package, rom, parked_at}, with "closing" for one whose ladder runs, listed until it has ended.
//
// Whether a parked launch of the same package comes back or makes way is the session's to say, on its list
// at the request: Nano asks kLaunchVerb whatever is parked (CU-GROUP-PARITY-B-2). Nano reads the file by the
// same rule (NanoKeepRule.h's parkedChoice) for its own files alone: a copy that would make way is closed
// first (parkedCloseVerb), so the new game's settings are written with the old program gone, and a copy that
// comes back, or still closes, has its files left alone.
extern const char kParkedJsonFile[];
struct ParkedLaunch {
    int n = 0;
    std::string definition;
    std::string package;
    std::string rom;
    bool closing = false;
};
// Its entries, oldest first; none for a text that does not parse, and none without a number.
std::vector<ParkedLaunch> parkedLaunches(const std::string& parkedJson);
// The request that closes parked launch n by its ladder and starts nothing: kLaunchVerb + ":close:<n>".
std::string parkedCloseVerb(int n);

// /run/thimsy/launch.json's text (linux/docs/session.md, "Launches": version 1, definition, kind, argv,
// env, output and rotation, hook, display, cwd, rom; and the fields the stage reads: close,
// close_grace_ms, close_clean; the overlay's first_frame_timeout_s; and, kept by the session as strings for
// the modules: system, core, package, entry, exit_key, close_key, rotation_mode, sdl_program, dual_stack).
// env is the plan's, then `variables`, whose values win. On a monitor (onMonitor: docked, or Dual Screen with the monitor as
// the main screen): output is the connector and rotation 0; else no output (the stage's default
// connector) and the panel's rotation. dual_stack is "1" when the plan's package is
// in facts.dualStack and the game is not docked (the session leases it both panels; CU-DUAL-PANEL-8),
// else left out.
std::string launchJson(const LaunchPlan& plan, const GameFacts& facts, const std::vector<EnvVar>& variables);
// launch.json's rotation, which the session passes on as THIMSY_PANEL_ROTATION: 0 on a monitor
// (onMonitor, never turned), else the panel's rotation plus the orient token's turn (parity item 20;
// "auto" takes facts.accelTurn, read at the launch, not followed after it) as programs are given it,
// counter-clockwise from the picture to the panel (PanelTurn.h): 0, 90, 180 or 270.
int launchRotation(const GameFacts& facts);
// The token for a launch of `package` (launch.json's package): an app launch (kind "app") resolves
// rule 3, a ROM launch rule 4 (its emulator package's entry, else Nano's setting), Force
// Orientation above both. Reads persist.gammaos.nano.orientation/.orient_mode and
// /data/system/nano_app_orient.json (THIMSY_APP_ORIENT_FILE overrides the path, for tests).
std::string orientTokenFor(const std::string& package, bool appLaunch);

// A config rotation's settings (W40-D2e, DECISIONS.md CU-W40-D2-7): the plan's values for
// `rotation` (launchRotation's degrees) as provision rules, one ini set rule a section in the
// definition's order (nanoprovision::iniSetRule). None for a definition with no settings or a
// rotation it does not name.
std::vector<android::njson::Value> rotationRules(const LaunchPlan& plan, int rotation);
// Writes them into the plan's settings file before the game starts, with the provisioning lock at
// lockPath held: the file's folder is made when missing (the emulator's first start), the file too,
// and each value is set whatever it was, since the panel's turn is not the user's to change. The
// shared writer leaves a file reached through a link alone. False with *error when nothing could be
// written; the launch goes on (the picture is then turned wrong, not lost).
bool applyRotationSettings(const LaunchPlan& plan, int rotation, const std::string& lockPath, std::string* error);

// ---- Running emulators and RetroArch's files ----

// Nano's id for the emulator a game's executable is (NanoPlatform.h Launcher::runningEmulators): its
// Android package. exe: /proc/<pid>/exe's target, or the process's first argument; a " (deleted)"
// the kernel adds after the file was replaced is ignored. Options::retroarch (the path, the file it
// resolves to, or a program of the same name) is RetroArch, kRetroarchPackage; a definition whose
// first entry's program is exe is that definition (definitionId). "" for any other program.
std::string emulatorIdFor(const std::string& exe, const Options& options);
// Nano's id for a definition: its first Android package, else "emu:<id>". "" for no definition.
std::string definitionId(const android::nanoemudefs::Definition* def);

// runningEmulators() over the /proc at procRoot: gamePid is sys.thimsy.game.pid's value, definition
// sys.thimsy.game.definition's. Empty when gamePid names no process there ("", not a number, the
// process gone or a zombie with no executable left); else the definition's id when the options'
// definitions have it (and, for a definition with no package, the package of the one that starts the
// same program: Joey64's own library is Joey64 running), else the executable's (emulatorIdFor), else nothing.
std::set<std::string> runningEmulatorsAt(const std::string& procRoot, const std::string& gamePid,
                                         const Options& options, const std::string& definition = std::string());
// The emulators of the parked launches (kParkedJsonFile's text), closing ones too: each entry's package
// and its definition's id. The session clears the game's keys at a park, but the frozen program still has its
// settings in memory and writes them when it goes on or is closed, so to every writer of an emulator's
// files it runs, as a kept app does on Android, whose process the /proc scan finds.
std::set<std::string> parkedEmulators(const std::string& parkedJson, const Options& options);

// retroarchFiles() for options (Launcher.h above). ready: the config's folder is a directory now.
// raw: RetroArch on Linux saves a path under its HOME as "~/..." (fill_pathname_abbreviate_special),
// so a leading "~" is the game's HOME (Options::home, else $HOME, else the folder that holds the
// config's .config); any other path is returned as it is.
nanoplat::RetroArchFiles retroarchFilesFor(const Options& options);

// The request in the handshake's keys, as the control keys read them when the trigger fired.
nanoplat::LaunchRequest requestFromHandshake(const controlkeys::LaunchRequest& handshake);

// The Linux launcher's calls beyond nanoplat::Launcher's (linuxLauncher() finds the installed one).
class LinuxLauncher : public nanoplat::Launcher {
 public:
    // requestFromHandshake(handshake), with the value this launcher's commit() last wrote to a key
    // wherever the store still holds what it held right after that write (the store refused a value
    // too long for a property, so it kept the older value, or "").
    virtual nanoplat::LaunchRequest requestFor(const controlkeys::LaunchRequest& handshake) const = 0;
    // Whether the trigger being handled now was written by this launcher's commit() on this thread
    // (Nano's own launch), not by another process.
    virtual bool inCommit() const = 0;
    // A launch is queued (launch() accepted it and no start has taken it yet).
    virtual bool queued() const = 0;
    // The resident contract (Launcher.h above): forks the queued launch, whatever Options::start
    // says. True when the child started. False when nothing was queued (*error "") or it could not
    // start (*error says why; the handshake is cleared, as at a launch's end).
    virtual bool startQueued(std::string* error) = 0;

    // The long part of the queued launch's hand-off, before it: a parked copy of its app that makes way is
    // closed and waited for (up to parkedCloseWaitMs), and the app's settings are written then.
    // startAndLeave() does not repeat it, and does it itself where nobody asked for it first. Nothing
    // without a queued launch, or where Nano forks the game itself.
    virtual void settleParked() {}

    // What startAndLeave() did.
    enum class Leave {
        NoLaunch,    // no launch was asked for since the last one ended
        Started,     // the test switch: the child started and is left running
        NotStarted,  // a launch was asked for and refused, or it could not start (*error says why); with
                     // the hand-off the session is asked for the notice (launch:failed)
        HandedOff,   // launch.json is written and the session asked to start it
    };
    // The queued launch for a Nano that exits after it (main_linux.cpp, through leaveQueued()). With
    // the hand-off: the files and the session's request (*pid -1). With the test switch: a started
    // child is left running (pollChild() no longer reports it; sys.thimsy.game.pid stays set for the
    // session) and *pid is its pid. Either way the launch is over for Nano: the handshake is cleared.
    virtual Leave startAndLeave(int* pid, std::string* error) = 0;
    // Queues the launch the Nano with this pid had noted (kPendingLaunchFile) when it crashed. The note is
    // removed first, whatever it holds, and none is made for this one, so a launch is tried again once at
    // most. With a note, what the menu's exit leaves behind is made sure of too: app_launched, the card
    // given up (drm_active), the user's performance mode. False with *error: no note of that Nano's, or launch() would refuse it.
    virtual bool queueAgain(const std::string& fromPid, std::string* error) = 0;
    // How this launcher starts a launch (Options::start with Auto resolved).
    virtual Start start() const = 0;
    // Parity item 4: start the committed launch as the running launch's next game (the overlay
    // worker, after close keep). launch() + prepareRun + launch.json as handOff, but "next" and
    // wait for its answer; any failure sends stage "close" and returns false. parkOld (Keep Running):
    // the running app is kept, so "next:park" is sent, answered at once: the session starts the launch
    // once the caller has parked that app. A failure then leaves the app alone.
    virtual bool switchFromHandshake(std::string* error, bool parkOld = false) = 0;
};

// `display` is the platform's (may be null: no hand-off of the panel); it must outlive the launcher.
std::unique_ptr<LinuxLauncher> create(nanoplat::Display* display, const Options& options = Options());

// Writes what Nano writes into a package's own files before it starts (its hotkey rules, its DS layout).
// Every launcher calls it when a parked launch of the package was closed for the one starting, since the
// launch's own run (NanoMenu::emuSettingsSyncLaunch) found the program still there (CU-SEEDLESS-LINUX-9),
// and for any package on the Keep Running list with no copy left: one may have ended since that run.
// main_linux.cpp sets it, before any launch: the steps link the menu's writers, which the launcher does
// not. Empty: nothing is written.
void setParkedProvision(std::function<void(const std::string& package)> provision);

// The installed platform's launcher when it is a LinuxLauncher, else nullptr.
LinuxLauncher* linuxLauncher();

// controlkeys::Handlers.launch: refused (logged) unless the trigger came from the launcher's own
// commit(); else LinuxLauncher::requestFor, then launch(); a launch that can't be queued is logged.
// Either way kAppLaunchedKey is then "1" (Nano's launch site ends the menu, and Nano exits).
void launchFromHandshake(const controlkeys::LaunchRequest& handshake);
// The installed launcher's switchFromHandshake; false when it is not Linux's.
bool switchFromHandshake(std::string* error, bool parkOld = false);

// Polls `launcher` every pollMs until its child has ended; the child's end, or nullopt when there
// was no child.
std::optional<nanoplat::ChildExit> waitForChild(nanoplat::Launcher& launcher, int pollMs = 100);

// A resident Nano's end of a launch: starts the queued launch of the installed launcher (a failure
// is logged) and waits for the child (waitForChild). The child's end, or nullopt when no child ran.
std::optional<nanoplat::ChildExit> runQueued(int pollMs = 100);

// main_linux.cpp, once the menu thread has ended and while NanoMenu is still there: the installed
// launcher's settleParked(). The threads ~NanoMenu leaves behind (the render watchdog, the detached
// workers) read NanoMenu until the process ends, so nothing may wait for seconds once it is freed.
void settleParked();

// main_linux.cpp, after settleParked(): the installed launcher's
// startAndLeave() (a launch that does not start is logged); *pid is the child left running, or -1.
LinuxLauncher::Leave leaveQueued(int* pid);

// main_linux.cpp, in a Nano started with kLaunchAgainVar=fromPid, in place of the menu: the launch that
// Nano had queued when it crashed (queueAgain), handed over as leaveQueued() does. NotStarted, with its
// notice, when it is refused now; NoLaunch when there is no note of that Nano's.
LinuxLauncher::Leave launchAgain(const std::string& fromPid);

}  // namespace launcher
}  // namespace nanolinux
