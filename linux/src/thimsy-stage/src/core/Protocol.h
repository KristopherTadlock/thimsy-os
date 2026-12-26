// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The stage's two wire protocols (docs/linux/overlay.md 4.2), parsed and formatted here, pure.
//
// stage.sock (/run/thimsy/stage.sock, SOCK_SEQPACKET; peers: uid nano or root, and a game or an app for
// `lease` and its two reports alone, any other verb answered "error denied"). One verb per packet,
// ASCII, no newline needed (a trailing "\n" is ignored). Every verb is answered with one packet,
// "ok", "error <why>" or, for status, "status ...", sent without waiting: a client that closed at
// once (nanoplat::GamePause sends one packet on a fresh connection and closes) loses nothing.
//   pause [menu|clock|rescue] add a run-state reason (default menu): the game is held. menu and
//                             clock are the overlay's; rescue is thimsy-rescue's own, so neither
//                             child's exit or resume lets the game run under the other's menu
//   resume [menu|clock|rescue] remove it
//   close                     the close ladder (section 8): QUIT or SIGTERM, then SIGTERM, then cgroup.kill
//   close now                 Close Game / Close App (OA-80): cgroup.kill at once, no QUIT, key or SIGTERM
//   close keep                the save ladder of close, keeping the overlay for a switch (parity item 4)
//   ra <COMMAND>              one RetroArch command on its stdin (RetroArch games only)
//   heartbeat                 the overlay's, every 500 ms while the menu is shown (guard 2)
//   heartbeat off             the menu is hidden: the watchdog stops
//   card-free                 the overlay's EGL is up and holds no DRM master (CU-FIRST-BOOT-3): with
//                             Mesa's software driver the game is started only then
//   overlay-reset             padd's 10 s emergency: as the watchdog firing; the game keeps running
//   rescue-active <0|1>       thimsy-rescue's CPU Quick Menu is up (1) or down (0), as it sets
//                             sys.gammaos.nano.rescue_active: the overlay's restart waits while it is up
//   path <a|b|c|d|none> [why] how the menu reaches the screen (2A.4), as the hook told the overlay
//   status                    one line of state, for logs and tests
//   park                      Keep Running (parity item 19): freeze the game behind the home. Answered
//                             only once cgroup.events reads frozen 1 ("ok"), or after 500 ms
//                             ("error frozen", the game thawed again); then the overlay and
//                             thimsy-rescue are stopped and the session is told `parked`
//   lease                     the kept game's plane hook, after a resume: answered "lease" with the
//                             game's new display lease (SCM_RIGHTS), or "error no lease". With the
//                             screen's rotation after it ("lease 90") when the unpark named one
//   lease shown               the hook: the game's picture is on the new lease's screen
//   lease refused             the hook: that is another screen, and the game cannot be shown there
//
// The launch channel (fd 3, a SOCK_SEQPACKET socketpair the session made; overlay.md 4.2):
//   stage -> session  "hello 1"                     the protocol's version, first
//                     "spawn <name>..."             fork the game; SCM_RIGHTS carries one fd per
//                                                   name, in order: stdin (RetroArch's command
//                                                   pipe, read end), stdout (RetroArch's reply pipe,
//                                                   write end), stderr (the log pipe, write end).
//                                                   Without stdin the game's stdin is /dev/null;
//                                                   without stdout its stdout is the stderr fd
//                     "frozen sleep" | "freeze-failed sleep <why>"   the answer to freeze sleep
//                     "thawed sleep" | "thaw-failed sleep <why>"     the answer to thaw sleep
//                     "closed graceful|term|killed[ saved]"
//                                                   how a `close` or `close save` from the session ended
//                                                   (the ladder step the game ended in), sent before the
//                                                   stage exits; "saved" only when RetroArch said that
//                                                   its auto state is written (parity-07 Quick Resume
//                                                   needs it); `close now` sends none
//                     "signal term" | "signal cont" | "signal kill"
//                                                   signal the launch's game: it runs as another user
//                                                   (ROOT-ORDERS-1), so the stage's own kill() fails
//                                                   with EPERM. The session knows which process that is;
//                                                   the message never names one
//                     "parked"                      the game is frozen for the home (a park)
//                     "unparked" | "unpark-failed <why>"             the answer to unpark
//   session -> stage  "spawned <pid>"               (+ the game's pidfd, or no fd: the stage opens one)
//                     "spawn-failed <why>"
//                     "exited <pid> code <n>" | "exited <pid> signal <n>"
//                     "freeze sleep" | "thaw sleep"
//                     "close" | "close now"         the session closes the game (power, STAGE-2)
//                     "close save"                  `close` at a power off with Quick Resume on:
//                                                   RetroArch writes its auto state at this quit. On this
//                                                   channel alone
//                     "next"                      start the new game launch.json names (Between only)
//                     "unpark [<output>|- <rotation>]" (+ the game's new display lease, or no fd) a parked
//                                                   launch comes back: the stage serves stage.sock
//                                                   again, thaws the game, restarts its children. The
//                                                   screen it comes back on: an external connector or
//                                                   "-" for the built-in one, and its rotation as in
//                                                   launch.json. Nothing: the one it was on
//   stage -> session  "between"                   the old game is gone, the overlay kept (a switch)
//                     "next-failed <why>"         next refused (e.g. display); the stage stays Between
#pragma once

#include <sys/types.h>

#include <string>
#include <string_view>

namespace thimsy {
namespace stage {

// Run-state reasons (RunState.h). A bit set.
enum Reason : unsigned {
    kReasonMenu = 1u << 0,   // a raise the user summoned over the game (Quick Menu, map, ...)
    kReasonClock = 1u << 1,  // the PSP clock's Freeze App Under Clock
    kReasonSleep = 1u << 2,  // the session's sleep: the cgroup freezer
    kReasonRescue = 1u << 3, // thimsy-rescue's CPU Quick Menu over the game (overlay.md 8.1)
    kReasonPark = 1u << 4,   // Keep Running (parity item 19): the cgroup freezer behind the home
};
// The overlay's reasons: they go with it (its exit, its reset).
constexpr unsigned kOverlayReasons = kReasonMenu | kReasonClock;
// Every reason that holds the game without the freezer.
constexpr unsigned kHoldReasons = kOverlayReasons | kReasonRescue;

// "menu,clock", "menu,rescue", or "none".
std::string reasonsText(unsigned reasons);

enum class VerbKind {
    Pause,
    Resume,
    Close,
    CloseNow,
    CloseSave,  // the launch channel only
    CloseKeep,
    Next,  // the launch channel only
    Ra,
    Heartbeat,
    HeartbeatOff,
    CardFree,
    OverlayReset,
    RescueActive,  // arg: "0" or "1"
    Path,
    Status,
    Park,         // stage.sock only (the overlay's way home)
    Lease,        // stage.sock only (the kept game's plane hook)
    Unpark,       // the launch channel only, with the new lease fd
    FreezeSleep,  // the launch channel only
    ThawSleep,    // the launch channel only
    Invalid,
};

const char* toString(VerbKind k);

struct Verb {
    VerbKind kind = VerbKind::Invalid;
    unsigned reason = 0;   // Pause, Resume
    std::string arg;       // Ra: the command; Path: the path letter or "none";
                           // RescueActive: "0" or "1"; Lease: "", "shown" or "refused";
                           // Unpark: the output, "-" or ""; Invalid: why
    std::string why;       // Path: the reason the hook gave ("" when none)
    int rotation = -1;     // Unpark: the output's (0, 90, 180, 270), with arg
};

// A stage.sock packet. Freeze and thaw are refused here (they come on the launch channel only).
Verb parseVerb(std::string_view packet);

// A RetroArch command as `ra` takes it: a name of [A-Z0-9_] and optional printable arguments, at
// most 96 bytes, no control characters (so no second command can ride in it).
bool validRaCommand(std::string_view cmd);

// The path letters the hook reports (2A.4).
bool validPath(std::string_view path);

enum class ChanKind { Spawned, SpawnFailed, Exited, Verb, Invalid };

struct ChanMsg {
    ChanKind kind = ChanKind::Invalid;
    int pid = 0;          // Spawned, Exited
    bool signaled = false;  // Exited: by a signal
    int code = 0;         // Exited: the exit code or the signal
    std::string text;     // SpawnFailed: why; Invalid: why
    Verb verb;            // ChanKind::Verb: close, close now, close save, freeze sleep, thaw sleep, unpark
};

// A packet from the session.
ChanMsg parseChannel(std::string_view packet);

constexpr const char* kHello = "hello 1";

// "spawn stdin stdout stderr", naming the fds that follow in order.
std::string spawnMessage(bool stdinPipe, bool stdoutPipe, bool stderrPipe);

// "signal term", "signal cont" or "signal kill"; "" for any other signal.
std::string signalMessage(int sig);

// What the stage does after its own kill() of the game gave `err` (0 for none): nothing when it worked
// or the game has gone; the session's signal when the stage may not (EPERM); and with the session gone
// too, the game's cgroup is killed, which the stage may always do. A SIGCONT is then left out: it can
// only follow a stop that was sent the same way.
enum class SignalRoute { Done, AskSession, KillCgroup, GiveUp };
SignalRoute routeSignal(int err, int sig, bool channelOpen);

// Who is on stage.sock: the stage's own user and root may send every verb; a launched game or app
// (its plane hook) `lease`, `lease shown` and `lease refused` only, for its own display
// lease; anyone else is refused.
enum class PeerClass { Trusted, Launch, Refused };
PeerClass classifyPeer(uid_t uid, uid_t self);
bool launchMaySend(VerbKind k);

// "closed <how>", and " saved" after it, for how "graceful", "term" or "killed"; "" for anything else.
std::string closedMessage(std::string_view how, bool saved);

}  // namespace stage
}  // namespace thimsy
