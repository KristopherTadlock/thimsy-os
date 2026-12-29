// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Launch module: the session's half of O1 (docs/linux/overlay.md 4.1, 4.2, 4.4, 8 and 11;
// SESSION-LAUNCH; linux/docs/session.md, "Launches"). Every game starts here, not in Nano:
//
//   1. Home Nano writes /run/thimsy/launch.json and the request "<seq>:launch", then exits (REV4-1).
//      The module reads and checks the file at once (the definition exists; a port only if its
//      definition says so, OA-45; no port and no user definition in safe mode), and asks the
//      session to hold Nano (core/Supervisor.h, "launch").
//   2. Once Nano has gone (the card is closed, master is free), the module makes
//      /sys/fs/cgroup/thimsy/launch-<n>/{stage,game} (io/Cgroup.h) and writes
//      sys.thimsy.game.definition. With thimsy-stage installed (/usr/share/thimsy/features/stage
//      and the program), it starts the stage in launch-<n>/stage, as the user Nano runs as, without
//      uinput, with RLIMIT_RTPRIO 2 and the launch channel (a SOCK_SEQPACKET socketpair) as fd 3,
//      and writes sys.thimsy.stage.pid. The request is answered "ok" here.
//   3. The stage sends "spawn" on the channel; the module forks the game into launch-<n>/game, in
//      its own session (setsid), as the user game or app (never nano: core/Accounts.h
//      launchIdentity), with its own view of the files (core/LaunchViews.h), uinput only for a port, RLIMIT_RTPRIO 0, the stdio the stage
//      passed, and the game environment (launch.json's env, then the session's: the GPU pack's and
//      every module's contribution, this module's overlay.md 4.2 variables among them). It writes
//      sys.thimsy.game.pid and answers "spawned <pid>" with the game's pidfd; at the game's exit it
//      sends "exited <pid> code|signal <n>".
//   4. A power-off or reboot asks the stage to "close" (Module::closeGame, STAGE-2): its ladder lets
//      the game save before the kill.
//   5. A sleep asks the stage for "freeze sleep" (a sleep step before the game's SIGSTOP) and
//      "thaw sleep" (after the wake), each with a 500 ms wait for the answer; without one the
//      module freezes or thaws the game's cgroup itself, and a stage that answered neither is
//      taken as hung: the launch is ended (overlay.md 8, guard 4).
//   6. When the stage exits (or, with no stage, the game), the module writes cgroup.kill on the
//      launch, waits for the cgroup to empty (the game's DRM fd closes with it), removes the
//      cgroups, clears the keys and lets Nano come back.
//
// Keep Running in Background (parity item 19, docs/linux/design/parity-19-keep-running.md; session.md
// "Parked launches"): a launch whose package is on persist.gammaos.nano.background_pkgs, on an image
// with the keep-running marker and MemTotal above the low-memory cutoff (NanoLowMem.h), and with
// display leases working, gets its own lease of the panel (the module is master, the lessor). When its
// stage reports `parked` (the overlay's way home, the game frozen) the lease is revoked, master dropped
// and Nano comes back while the launch stays: parked, frozen, its cgroups and processes kept, its
// game at oom_score_adj 900. A `launch` of the same package brings it back with a new lease (passed with
// `unpark`) of the screen launch.json names now, which a TV plugged in or out meanwhile makes another one,
// or, for other content or a page, closes it by its ladder, waits for it to end, then starts
// launch.json (parkedChoice); Nano's request says neither. Before a launch with other content Nano asks
// `launch:close:<n>` and writes the new game's settings once parked.json no longer lists the copy; a launch
// that comes while one still closes waits for its end, so an app never runs twice. Any number may be parked
// beside the active launch. A launch from the Quick Menu over a kept app (`next:park`) starts when that app
// has parked, and one of a parked app (`next`) brings it back once the game in front has closed, both
// without Nano in between. Memory pressure (PSI, or MemAvailable without it) ends the oldest, at most one a
// second; a power-off closes them all with the active one; a sleep leaves them frozen. Parked launches are
// listed in sys.thimsy.launch.parked and /run/thimsy/parked.json.
//
// Without thimsy-stage the module forks the game itself (step 3 with no stage: /dev/null and the
// game log for its stdio, no overlay socket) and freezes its cgroup itself at a sleep: the old
// direct path, for images built without the stage. Nano's own fork (LAUNCH-NANO's test switch: it
// writes sys.thimsy.game.pid itself) still works through the supervisor's WatchGame.
//
// MIT, like the rest of the session (I5): the definition's kind and the launch.json fields are read
// as data; of Nano's code only the shared rules under Apache-2.0 OR MIT are used (NanoKeepRule.h,
// NanoLowMem.h, NanoAutoState.h).
#pragma once

#include <sys/types.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "NanoKeepRule.h"
#include "core/Accounts.h"
#include "core/Module.h"
#include "thimsy/json.h"
#include "thimsy/kms.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeLaunchModule();

// The card for Keep Running's leases (the DualScreen module's own is DualScreenIo): injectable, so the
// tests drive the module on testing/fake_kms.h.
struct LaunchIo {
    std::function<int(const std::string& path)> open;   // read-write, close-on-exec; -1 with errno
    kms::IoctlFn ioctl;
};
std::unique_ptr<Module> makeLaunchModuleWith(LaunchIo io);

namespace launch {

// ---- Paths and keys ----------------------------------------------------------------------------

constexpr const char* kLaunchJson = "/run/thimsy/launch.json";
constexpr const char* kStageBin = "/usr/bin/thimsy-stage";
// STAGE-CORE's package installs it with the program (Cap::Stage's marker).
constexpr const char* kStageMarker = "/usr/share/thimsy/features/stage";
// Emulator definitions (per_device_config_plan.md 2.8, proposed paths; EMU-DEFS installs them).
// A user definition with a shipped id replaces it (user_emulators_plan.md 4), so it is read first.
constexpr const char* kUserDefinitions = "/storage/.config/thimsy/emulators";
constexpr const char* kShippedDefinitions = "/usr/share/thimsy/emulators";
constexpr const char* kCgroupMount = "/sys/fs/cgroup";
constexpr const char* kOverlaySock = "/run/thimsy/overlay.sock";
// thimsy-rescue's socket, which the plane hook connects to beside overlay.sock (overlay.md 8.1, D13c).
constexpr const char* kRescueSock = "/run/thimsy/rescue.sock";
// The plane hook (libthimsy-plane) and Thimsy's SDL2, for LD_PRELOAD (overlay.md 4.2, 3.3). The
// 32-bit copies: TODO(PLANE-MENU, SDL-PATCH) the armhf packages fix their install paths; these are
// the expected multilib places. Each is added only when the file is there.
constexpr const char* kHookLib = "/usr/lib/thimsy/libthimsy-plane.so";
constexpr const char* kHookLib32 = "/usr/lib32/thimsy/libthimsy-plane.so";
constexpr const char* kSdlLib = "/usr/lib/libSDL2-2.0.so.0";
constexpr const char* kSdlLib32 = "/usr/lib32/libSDL2-2.0.so.0";
constexpr const char* kStageLog = "/run/thimsy/log/stage.log";
constexpr const char* kGameLog = "/run/thimsy/log/nano/game.log";

// "1" while Nano's home draws on the card (nano/NanoMenuDrm.cpp, drmEarlySplash and drmStop).
constexpr const char* kKeyNanoOnCard = "sys.gammaos.nano.drm_active";
// "1" once a launch is over: the picture on the screen (the launcher's last, CU-ARCD-19) is for the Nano that
// comes, which goes on from it and clears the key (nano/platform/linux/display/Display.h kLeftPictureKey).
constexpr const char* kKeyLeftPicture = "sys.thimsy.launch.picture";
// How long the picture waits for that Nano.
constexpr Ms kLeftPictureMs = 10000;
constexpr const char* kKeyStagePid = "sys.thimsy.stage.pid";
constexpr const char* kKeyGamePid = "sys.thimsy.game.pid";
// The running definition's id, for padd's per-emulator action sets (PADD-ACTIONS) and the overlay.
constexpr const char* kKeyGameDefinition = "sys.thimsy.game.definition";
// Its kind ("retroarch", "standalone", "port" or "app"), for padd: whether the program names the face buttons
// as RetroPad or as an Xbox pad does (CU-ARCD-LABELS-1).
constexpr const char* kKeyGameKind = "sys.thimsy.game.kind";
// "1" while the launch is a browser (CU-BROWSER), from the definition's "browser": true.
constexpr const char* kKeyGameBrowser = "sys.thimsy.game.browser";
constexpr const char* kKeySafeMode = "sys.thimsy.safe_mode";
// Quick Resume (parity-07): the user's switch (on unless "0"), Nano's prime, and the record that its
// state was saved at the power off (nanoautostate::kSavedRecord).
constexpr const char* kKeyQuickResume = "persist.gammaos.nano.quick_resume";
constexpr const char* kKeyQrPrepared = "persist.gammaos.nano.qr_prepared";
constexpr const char* kKeyQrClosed = "persist.thimsy.qr.closed";
// "1" for a RetroArch launch with Quick Resume on (nano/platform/linux/Launcher.cpp), "0" otherwise: only
// then does a power off ask for a state (kCloseSaveVerb) and record it.
constexpr const char* kKeyLaunchAutosave = "sys.thimsy.launch.autosave";
constexpr const char* kKeyShutdownStarted = "sys.thimsy.shutdown_started";
// "app" or "game": what Nano's switch is starting, by Nano's own rule, for the launch_failed notice's
// argument if it never does. Read and cleared at the launch's end.
constexpr const char* kKeyLaunchNextKind = "sys.thimsy.launch.next_kind";
// The running launch's package (launch.json's "package"), for padd's Back hold (KEEPRUN) and the
// shader hook's 4x3.exclude and 4x3.window.<package> (libthimsy-shade's settings.c).
constexpr const char* kKeyGamePackage = "sys.thimsy.game.package";
// Keep Running (parity item 19): the parked launches, "<n>:<package>" comma-separated, oldest first,
// and the same with their definitions and content in parked.json, the closing ones too (Nano reads it).
constexpr const char* kKeyParked = "sys.thimsy.launch.parked";
// Nano's guard while its overlay switches apps ("1"); the overlay ends with its stage before it could
// clear it when the switch goes through a park.
constexpr const char* kKeyKilling = "sys.gammaos.nano.killing";
constexpr const char* kParkedJson = "/run/thimsy/parked.json";
// "1" while this image keeps apps behind the home (the marker, and MemTotal above the cutoff), for
// padd's Back hold; the session publishes it at start.
constexpr const char* kKeyKeepRunning = "sys.thimsy.keep_running";
// thimsy-session's keep-running marker (BR2_PACKAGE_THIMSY_SESSION_KEEPRUN; Cap::KeepRunning's).
constexpr const char* kKeepRunningMarker = "/usr/share/thimsy/features/keep-running";
// The DualScreen module's probe: "1" when display leases work on the card.
constexpr const char* kKeyLeasesWork = "sys.thimsy.display.leases";
constexpr const char* kMeminfo = "/proc/meminfo";
constexpr const char* kPressureMemory = "/proc/pressure/memory";
// The stage's socket, which a kept game's plane hook asks for its new lease after a resume.
constexpr const char* kStageSock = "/run/thimsy/stage.sock";
constexpr const char* kStageSockEnv = "THIMSY_STAGE_SOCK";

// ---- Users, limits and times -------------------------------------------------------------------

// The stage drops root for nano (OA-27, W40-D14c), and the game for the user game or app
// (ROOT-ORDERS-1); the launch's game cgroup is delegated to nano, whose stage freezes and kills it.
// Not under fake hardware, where everything is the test's own user.
constexpr bool kDropsRoot = true;
using session::kNanoGid;   // core/Accounts.h
using session::kNanoUid;
constexpr int kStageRtprio = 2;   // the overlay's SCHED_FIFO 2 (overlay.md 4.1, decision 12)
constexpr int kGameRtprio = 0;
// What the stage's child may still do as nano besides its SCHED_FIFO (kStageRtprio, set by the
// launch itself): nice and mlockall as Nano has them (core/Accounts.h kNanoLimits), for the overlay
// (setpriority, mlockall) and the rescue screen (mlockall) it starts. The game gets neither.
constexpr UserLimits stageLimits() { return UserLimits{-1, kNanoLimits.nice, kNanoLimits.memlockBytes}; }
// DUAL-1: the number thimsy-stage gets the overlay's display lease as (--lease-fd); the game gets
// its own as core/Module.h's kLaunchFdNumber.
constexpr int kStageLeaseFd = 4;

constexpr int kFreezeRank = 150;   // before the game's SIGSTOP (sleeprank::kStopGame, 200)
constexpr int kThawRank = 250;     // after the backlight, before the game's SIGCONT (300)
// Nano asks, then takes its menu down, which can wait 10 s for a BIOS install to stop (CU-NANO-HEAP-2); with
// the software GPU driver it ends the frame it draws, seconds under QEMU (CU-FIRST-BOOT-7).
// After that it is killed, and the launch starts: it handed everything over before it asked.
constexpr int kNanoExitWaitMs = 20000;
constexpr int kNanoCoreLookMs = 500;     // while its core is written instead: how often it is looked at again
constexpr int kSpawnWaitMs = 15000;      // the stage asks for its game soon after it starts
// The stage's last word on a launch it is to end: its game has gone (it kills what is left in the
// cgroup and gives up on that after 10 s), or it waits between two games (its own timer is 20 s). A
// stage that hangs would leave the screen black for good, so the session ends the launch then.
constexpr int kStageEndMs = 20000;
constexpr int kStageBetweenMs = 30000;
// With the software GPU driver the stage may hold the game back for its cardFreeMs (20 s; thimsy-stage's
// core/StageCore.h, CU-FIRST-BOOT-3), so this is longer.
constexpr int kSpawnWaitSoftwareMs = 35000;
constexpr int kSleepAnswerMs = 500;      // overlay.md 6: the stage's answer to freeze or thaw
constexpr int kReapPollMs = 100;         // while a launch's processes die
constexpr int kReapSlowPollMs = 1000;    // after kReapWarnMs
constexpr int kReapWarnMs = 10000;       // overlay.md 8: an unkillable game
constexpr int kLeftoverWaitMs = 800;     // at start: a leftover launch's processes die (start stays < 1 s)
// Keep Running (parity item 19).
constexpr int kParkedOomAdj = 900;             // Android's lowest cached-app adj
constexpr int kEvictGapMs = 1000;              // at most one eviction a second
constexpr int kMemPollMs = 1000;               // MemAvailable's poll without CONFIG_PSI
// MemAvailable under which the oldest parked launch is ended, without PSI. A guess (device check 6).
constexpr long kEvictAvailableKb = 102400;
// AOSP lmkd's partial-stall default: 200 ms of some-stall in a 1 s window. A guess (device check 6).
constexpr const char* kPsiTrigger = "some 200000 1000000";

// ---- launch.json -------------------------------------------------------------------------------

// /run/thimsy/launch.json (linux/docs/session.md, "Launches", is the contract; LAUNCH-NANO writes
// it). Fields not listed are kept in `extra` when they are strings.
struct Spec {
    std::string definition;   // the emulator definition's id
    std::string definitionFrom;   // the file Nano read it from: user or image; "" when not said
    std::string kind;         // retroarch, standalone, port or app ("" until the definition says)
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::string>> env;   // launch.json's "env", in file order
    std::string display = "kms";   // kms, or wayland (O7's Stage)
    std::string hook;              // linked, preload or none ("" until defaulted by kind)
    std::string sdl = "system";    // system or preload
    std::string abi;               // aarch64 or armhf; "" when unknown
    std::string output;            // the connector, e.g. "DSI-1"; "" for the default
    int rotation = 0;              // 0, 90, 180 or 270
    Ms closeGraceMs = 3000;        // the stage's graceful step (kStageGraceMs without the field)
    std::string cwd;               // the game's working directory; "" leaves the session's
    std::string rom;
    std::string url;   // the page a browser launch opens; "" for a plain start of the browser
    bool browser = false;   // the definition says so (CU-BROWSER); launch.json alone never does
    bool userDefinition = false;   // the definition is the user's own, from kUserDefinitions
    std::string userHome;          // its settings folder, when that is one to open to it (userEmulatorHome)
    std::map<std::string, std::string> extra;   // every top-level string field
    std::string text;                           // launch.json itself (writeSpecBack)
};

// A connector the device's own screen is on (DSI, eDP, LVDS, DPI), by the kernel's name for it.
bool builtInConnector(std::string_view name);

// A kept launch that comes back on another screen (`output`, "" for the built-in one): the spec, and
// its launch.json text, name it from then on. `rotation` stays the one the program was started with,
// which Nano's live turn counts from (GamePause.cpp), and the program no longer turns itself.
void moveSpec(Spec* spec, const std::string& output);

// Parses launch.json. False (with *err) for bad JSON, a version other than 1, no definition, an
// empty or non-string argv, an env that is not an object of NAME: string, a bad rotation or
// close_grace_ms (0 to 60000), or a definition_from, display, hook or sdl value outside its set.
bool parseSpec(std::string_view text, Spec* out, std::string* err);

// [a-z0-9][a-z0-9._-]{0,63}: a file name under the definition folders.
bool validDefinitionId(std::string_view id);

// The kind a definition file states: its top-level "kind", else the first launch.linux entry's
// (an object, or an array of objects). "" when it states none.
std::string definitionKind(const json::Value& def);

// The definition folders to search, in order: the user's then the shipped ones, or only the
// shipped ones in safe mode (sys.thimsy.safe_mode=1; NanoEmuDefs does the same) and for a launch
// from the image's file (from: launch.json's definition_from), whatever the user's folder holds.
std::vector<std::string> definitionDirs(bool safeMode, const std::string& from = "");

// Fills the spec's kind from the definition and checks it: a launch.json kind that the definition
// contradicts is refused, a port needs a definition that says "port" (OA-45), safe mode starts no
// port, and the kind must be known. Defaults hook by kind (retroarch: linked; others: preload).
bool checkAgainstDefinition(Spec* spec, const std::string& defKind, bool defBrowser, bool safeMode, std::string* err);

// The GameInfo the game-environment contributions see (core/Module.h).
GameInfo gameInfoOf(const Spec& spec);

// ---- The game's and the stage's start ----------------------------------------------------------

// /etc/group: name -> gid (core/Accounts.h).
using session::parseGroupFile;

// overlay.md 4.2's variables for a game: SDL_VIDEODRIVER=kmsdrm, SDL_JOYSTICK_HIDAPI=0 and
// SDL_JOYSTICK_DISABLE_UDEV=1 for a kms game; THIMSY_OVERLAY_SOCK while a stage runs it; the plane hook in LD_PRELOAD for hook mode
// preload, and Thimsy's SDL2 ahead of it for sdl preload (the armhf copies for abi armhf), each
// only when exists(path); and, on a turned output with the hook in the game, THIMSY_TURN_COPY: 1 when
// the launch's rotation_mode is "hook" (the plane hook turns the game's frames, CU-W40-D4-4), auto for a
// port whose rotation_mode is "sdl" (the hook turns what does not turn itself, CU-TURN-6). A wayland game
// (O7) gets none of them.
constexpr const char* kTurnCopyVar = "THIMSY_TURN_COPY";
constexpr const char* kRotationModeHook = "hook";
constexpr const char* kRotationModeSdl = "sdl";
void overlayEnvironment(const GameInfo& game, bool withStage, const std::function<bool(const std::string&)>& exists,
                        Env* env);

// The game's environment entries: launch.json's env, then the session's (Services::gameEnvironment),
// whose values win, except LD_PRELOAD, where the session's libraries go ahead of launch.json's.
std::vector<std::string> mergeGameEnvironment(const Spec& spec, const Env& session);
// Sets NAME=value in a NAME=VALUE list, in place of any entry of that name.
void setEntry(std::vector<std::string>* entries, const std::string& name, const std::string& value);

// thimsy-stage --display <d> --def <id> [--output <connector>] --rotation <deg> (overlay.md 4.4),
// then the paths the stage would otherwise guess (thimsy-stage's main.cpp): --cgroup <the game's
// cgroup>, --launch <launch.json>, --sysfs <sysfs>, each left out when empty. The session passes
// the game cgroup whenever the launch has one, launch.json always, and sysfs only under --root.
std::vector<std::string> stageArgv(const std::string& program, const Spec& spec, const std::string& gameCgroup,
                                   const std::string& launchFile, const std::string& sysfsRoot);

// ---- The launch channel ------------------------------------------------------------------------
//
// The same wire format as thimsy-stage's src/core/Protocol.h (STAGE-CORE): one ASCII message per
// SOCK_SEQPACKET packet, a trailing "\n" ignored.
//   stage -> session   hello <version> | between | next-failed <why> | spawn [stdin] [stdout] [stderr] (fds
//                      in that order) | frozen sleep | freeze-failed sleep <why> | thawed sleep |
//                      thaw-failed sleep <why> | closed graceful|term|killed[ saved]
//                      (how the session's `close` or `close save` ended, and whether RetroArch wrote its
//                      auto state; `close now` sends none)
//                      signal term|cont|kill (for the game, which the stage's user may not signal) |
//                      parked (Keep Running: the game is frozen, the overlay and rescue stopped) |
//                      unparked | unpark-failed <why>
//   session -> stage   spawned <pid> (with the game's pidfd, or none) | spawn-failed <why> |
//                      exited <pid> code <n> | exited <pid> signal <n> | freeze sleep | thaw sleep |
//                      close | close save | close now (Module::closeGame; `close save` is a power-off's
//                      or reboot's with Quick Resume on: RetroArch writes its auto state at this quit) |
//                      unpark [<output>|- <rotation>] (with the game's new display lease, or none;
//                      the screen it comes back on, when that is another than it was on)

constexpr int kChannelVersion = 1;
// The session closes the game (STAGE-2, W40-D1): the stage's ladder, or Close Game's kill at once.
constexpr const char* kCloseVerb = "close";
constexpr const char* kCloseSaveVerb = "close save";
constexpr const char* kCloseNowVerb = "close now";
// How long a power-off waits once the stage has the close: thimsy-stage's ladder (src/core/Ladder.h:
// graceMs, which is the launch's close_grace_ms, then termMs 3000, then cgroup.kill) and a second for
// the cgroup to empty; a second for "close now"'s kill alone.
constexpr Ms kStageGraceMs = 3000;   // launch.json without close_grace_ms, as the stage's own default
constexpr Ms kStageTermMs = 3000;
constexpr Ms kStageCloseNowWaitMs = 1000;
constexpr Ms stageCloseWaitMs(Ms graceMs) { return graceMs + kStageTermMs + kStageCloseNowWaitMs; }
constexpr Ms kStageCloseWaitMs = stageCloseWaitMs(kStageGraceMs);   // 7 s
// Where the session gives up on a ladder: that wait and a margin.
//   Keep Running: a replace waits this long for the parked launch's ladder, then kills what is left
//   and starts the new launch.
//   `next:park`: the running launch's park comes within the stage's 500 ms, its close (when the freeze
//   failed) within the ladder; past this the launch that waited is dropped.
constexpr Ms closeLimitMs(Ms graceMs) { return stageCloseWaitMs(graceMs) + 3000; }
constexpr Ms kReplaceWaitMs = closeLimitMs(kStageGraceMs);   // 10 s
constexpr Ms kThenWaitMs = closeLimitMs(kStageGraceMs);

enum class ChanKind { Hello, Spawn, Frozen, FreezeFailed, Thawed, ThawFailed, Between, NextFailed, Closed, Signal, Parked, Unparked, UnparkFailed, Invalid };

struct ChanIn {
    ChanKind kind = ChanKind::Invalid;
    int version = 0;   // Hello
    // Spawn: the names in order ("stdin", "stdout", "stderr"; each at most once).
    std::vector<std::string> names;
    int signal = 0;    // Signal: SIGTERM, SIGCONT or SIGKILL
    std::string why;   // FreezeFailed, ThawFailed, NextFailed, UnparkFailed; Invalid: what was wrong; Closed: graceful|term|killed
    bool saved = false;   // Closed: RetroArch said that its auto state is written
};

ChanIn parseChannel(std::string_view packet);

// ---- Keep Running (parity item 19) -------------------------------------------------------------

// Whether this image keeps apps behind the home: the marker, and /proc/meminfo's MemTotal above
// Android's cutoff (NanoLowMem.h: an unreadable MemTotal counts as low memory).
bool keepRunningHere(bool marker, const std::string& meminfo);

struct ParkedEntry {
    int n = 0;
    std::string definition;
    std::string package;   // launch.json's "package", else the definition's id
    std::string rom;
    Ms parkedAt = 0;
    bool closing = false;   // its ladder runs: in parked.json until it has ended ("closing"), not in the key
};
// sys.thimsy.launch.parked's value (those that stay: one that closes is never resumed or replaced; the
// newest that fit the store's 91 bytes, which is about three) and parked.json's text (a JSON array, all of
// them, oldest first, the closing ones marked).
std::string parkedKey(const std::vector<ParkedEntry>& entries);
std::string parkedJson(const std::vector<ParkedEntry>& entries);
// Whether the devices programs make are kept from Nano and the session: while a port lives, and from
// then on for as long as any launched program does (a kept app, one that did not end). A port can hand
// its open /dev/uinput to a program that runs beside it, so the port's end alone does not end it; once
// no launched program is left, nobody holds one.
bool guardsPortDevices(bool guarded, bool portLives, bool anyLives);
// What a launch means for the parked ones: Nano's launcher and this module ask one rule
// (nano/NanoKeepRule.h), and this module's answer, on its own list at the request, is the one that counts.
// One rule for a launch from the home and for one that follows another (startThen, onNextRequest).
using android::keeprule::ParkedChoice;
using android::keeprule::ParkedUse;
using android::keeprule::parkedChoice;
// "close:<n>": the parked launch Nano asks to have closed before a launch; 0 for anything else.
int parkedCloseArg(const std::string& arg);
// "exited <pid> code <n>" or "exited <pid> signal <n>" from a waitpid status.
std::string exitedMessage(pid_t pid, int waitStatus);

// The launch channel's socketpair: [0] the session's end, [1] the stage's; both close-on-exec.
// Tests replace it to keep a copy of the stage's end (nullptr restores socketpair(2)).
using ChannelPairFn = bool (*)(int fds[2]);
void setChannelPairForTest(ChannelPairFn fn);

}  // namespace launch
}  // namespace session
}  // namespace thimsy
