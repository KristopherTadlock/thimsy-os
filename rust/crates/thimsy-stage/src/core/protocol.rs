// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The stage's two wire protocols (docs/linux/overlay.md 4.2), parsed and formatted.
//!
//! stage.sock (/run/thimsy/stage.sock, SOCK_SEQPACKET; peers: uid nano or root, and a game or an app for `lease` and its
//! two reports alone, any other verb answered "error denied"). One verb per packet, ASCII, no newline needed (a trailing
//! "\n" is ignored). Every verb is answered with one packet, "ok", "error <why>" or, for status, "status ...", sent
//! without waiting: a client that closed at once (nanoplat::GamePause sends one packet on a fresh connection and closes)
//! loses nothing.
//!   pause [menu|clock|rescue] add a run-state reason (default menu): the game is held. menu and clock are the overlay's;
//!                             rescue is thimsy-rescue's own, so neither child's exit or resume lets the game run under
//!                             the other's menu
//!   resume [menu|clock|rescue] remove it
//!   close                     the close ladder (section 8): QUIT or SIGTERM, then SIGTERM, then cgroup.kill
//!   close now                 Close Game / Close App (OA-80): cgroup.kill at once, no QUIT, key or SIGTERM
//!   close keep                the save ladder of close, keeping the overlay for a switch (parity item 4)
//!   ra <COMMAND>              one RetroArch command on its stdin (RetroArch games only)
//!   heartbeat                 the overlay's, every 500 ms while the menu is shown (guard 2)
//!   heartbeat off             the menu is hidden: the watchdog stops
//!   card-free                 the overlay's EGL is up and holds no DRM master (CU-FIRST-BOOT-3): with Mesa's software
//!                             driver the game is started only then
//!   overlay-reset             padd's 10 s emergency: as the watchdog firing; the game keeps running
//!   rescue-active <0|1>       thimsy-rescue's CPU Quick Menu is up (1) or down (0), as it sets
//!                             sys.gammaos.nano.rescue_active: the overlay's restart waits while it is up
//!   path <a|b|c|d|none> [why] how the menu reaches the screen (2A.4), as the hook told the overlay
//!   status                    one line of state, for logs and tests
//!   park                      Keep Running (parity item 19): freeze the game behind the home. Answered only once
//!                             cgroup.events reads frozen 1 ("ok"), or after 500 ms ("error frozen", the game thawed
//!                             again); then the overlay and thimsy-rescue are stopped and the session is told `parked`
//!   lease                     the kept game's plane hook, after a resume: answered "lease" with the game's new display
//!                             lease (SCM_RIGHTS), or "error no lease". With the screen's rotation after it ("lease 90")
//!                             when the unpark named one
//!   lease shown               the hook: the game's picture is on the new lease's screen
//!   lease refused             the hook: that is another screen, and the game cannot be shown there
//!
//! The launch channel (fd 3, a SOCK_SEQPACKET socketpair the session made; overlay.md 4.2):
//!   stage -> session  "hello 1"                     the protocol's version, first
//!                     "spawn <name>..."             fork the game; SCM_RIGHTS carries one fd per name, in order: stdin
//!                                                   (RetroArch's command pipe, read end), stdout (RetroArch's reply pipe,
//!                                                   write end), stderr (the log pipe, write end). Without stdin the
//!                                                   game's stdin is /dev/null; without stdout its stdout is the stderr fd
//!                     "frozen sleep" | "freeze-failed sleep <why>"   the answer to freeze sleep
//!                     "thawed sleep" | "thaw-failed sleep <why>"     the answer to thaw sleep
//!                     "closed graceful|term|killed[ saved]"
//!                                                   how a `close` or `close save` from the session ended (the ladder step
//!                                                   the game ended in), sent before the stage exits; "saved" only when
//!                                                   RetroArch said that its auto state is written (parity-07 Quick Resume
//!                                                   needs it); `close now` sends none
//!                     "signal term" | "signal cont" | "signal kill"
//!                                                   signal the launch's game: it runs as another user (ROOT-ORDERS-1), so
//!                                                   the stage's own kill() fails with EPERM. The session knows which
//!                                                   process that is; the message never names one
//!                     "parked"                      the game is frozen for the home (a park)
//!                     "unparked" | "unpark-failed <why>"             the answer to unpark
//!                     "between"                     the old game is gone, the overlay kept (a switch)
//!                     "next-failed <why>"           next refused (e.g. display); the stage stays Between
//!   session -> stage  "spawned <pid>"               (+ the game's pidfd, or no fd: the stage opens one)
//!                     "spawn-failed <why>"
//!                     "exited <pid> code <n>" | "exited <pid> signal <n>"
//!                     "freeze sleep" | "thaw sleep"
//!                     "close" | "close now"         the session closes the game (power, STAGE-2)
//!                     "close save"                  `close` at a power off with Quick Resume on: RetroArch writes its
//!                                                   auto state at this quit. On this channel alone
//!                     "next"                        start the new game launch.json names (Between only)
//!                     "unpark [<output>|- <rotation>]" (+ the game's new display lease, or no fd) a parked launch comes
//!                                                   back: the stage serves stage.sock again, thaws the game, restarts its
//!                                                   children. The screen it comes back on: an external connector or "-"
//!                                                   for the built-in one, and its rotation as in launch.json. Nothing:
//!                                                   the one it was on

use std::fmt;

use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM};
use thimsy_base::sys::EPERM;
use thimsy_base::{show, users};

use super::ladder::Step;

/// Run-state reasons (run_state.rs), a set of them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Reasons(u32);

impl Reasons {
    pub const NONE: Self = Self(0);
    /// A raise the user summoned over the game (Quick Menu, map, ...)
    pub const MENU: Self = Self(1);
    /// The PSP clock's Freeze App Under Clock
    pub const CLOCK: Self = Self(1 << 1);
    /// The session's sleep: the cgroup freezer
    pub const SLEEP: Self = Self(1 << 2);
    /// thimsy-rescue's CPU Quick Menu over the game (overlay.md 8.1)
    pub const RESCUE: Self = Self(1 << 3);
    /// Keep Running (parity item 19): the cgroup freezer behind the home
    pub const PARK: Self = Self(1 << 4);
    /// The overlay's: they go with it (its exit, its reset)
    pub const OVERLAY: Self = Self::MENU.with(Self::CLOCK);
    /// Every one that holds the game without the freezer
    pub const HOLDS: Self = Self::OVERLAY.with(Self::RESCUE);
    /// Those that hold it with the freezer
    pub const FREEZERS: Self = Self::SLEEP.with(Self::PARK);

    pub const fn with(self, more: Self) -> Self {
        Self(self.0 | more.0)
    }

    pub fn without(self, less: Self) -> Self {
        Self(self.0 & !less.0)
    }

    pub fn only(self, these: Self) -> Self {
        Self(self.0 & these.0)
    }

    pub fn any(self, of: Self) -> bool {
        self.only(of) != Self::NONE
    }
}

/// "menu,clock", "menu,rescue", or "none".
impl fmt::Display for Reasons {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let names = [
            (Self::MENU, "menu"),
            (Self::CLOCK, "clock"),
            (Self::SLEEP, "sleep"),
            (Self::RESCUE, "rescue"),
            (Self::PARK, "park"),
        ];
        let set: Vec<_> = names
            .iter()
            .filter(|(reason, _)| self.any(*reason))
            .map(|(_, name)| *name)
            .collect();
        f.write_str(&if set.is_empty() {
            "none".into()
        } else {
            set.join(",")
        })
    }
}

/// What the kept game's plane hook says of its lease.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Lease {
    Ask,
    Shown,
    Refused,
}

/// The screen that an unparked game comes back on.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Screen {
    /// An external connector; empty for the built-in screen ("-" in the packet)
    pub output: Vec<u8>,
    /// 0, 90, 180 or 270
    pub rotation: i32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Verb {
    Pause(Reasons),
    Resume(Reasons),
    Close,
    CloseNow,
    /// The launch channel only
    CloseSave,
    CloseKeep,
    /// The launch channel only
    Next,
    /// The command
    Ra(String),
    Heartbeat,
    HeartbeatOff,
    CardFree,
    OverlayReset,
    RescueActive(bool),
    /// The path's letter or "none", and the reason the hook gave, empty when none
    Path(&'static str, String),
    Status,
    /// stage.sock only (the overlay's way home)
    Park,
    /// stage.sock only (the kept game's plane hook)
    Lease(Lease),
    /// The launch channel only, with the new lease's descriptor. None: the screen it was on
    Unpark(Option<Screen>),
    /// The launch channel only
    FreezeSleep,
    /// The launch channel only
    ThawSleep,
    /// Why
    Invalid(String),
}

impl Verb {
    pub fn name(&self) -> &'static str {
        match self {
            Self::Pause(_) => "pause",
            Self::Resume(_) => "resume",
            Self::Close => "close",
            Self::CloseNow => "close now",
            Self::CloseSave => "close save",
            Self::CloseKeep => "close keep",
            Self::Next => "next",
            Self::Ra(_) => "ra",
            Self::Heartbeat => "heartbeat",
            Self::HeartbeatOff => "heartbeat off",
            Self::CardFree => "card-free",
            Self::OverlayReset => "overlay-reset",
            Self::RescueActive(_) => "rescue-active",
            Self::Path(..) => "path",
            Self::Status => "status",
            Self::Park => "park",
            Self::Lease(_) => "lease",
            Self::Unpark(_) => "unpark",
            Self::FreezeSleep => "freeze sleep",
            Self::ThawSleep => "thaw sleep",
            Self::Invalid(_) => "invalid",
        }
    }

    /// A stage.sock packet. Freeze and thaw are refused here (they come on the launch channel only).
    pub fn parse(packet: &[u8]) -> Self {
        Self::read(packet, false).unwrap_or_else(Self::Invalid)
    }

    /// Both sockets' verbs; those of the channel only when `channel` is true.
    fn read(packet: &[u8], channel: bool) -> Result<Self, String> {
        let text = trimmed(packet);
        if text.is_empty() {
            return Err("empty".into());
        }
        if text.len() > 256 {
            return Err("too long".into());
        }
        if has_control(text) {
            return Err("control characters".into());
        }
        let (word, rest) = first_word(text);
        Ok(match (word, rest) {
            (b"pause", _) => Self::Pause(reason(rest)?),
            (b"resume", _) => Self::Resume(reason(rest)?),
            (b"close", b"") => Self::Close,
            (b"close", b"now") => Self::CloseNow,
            (b"close", b"keep") if !channel => Self::CloseKeep,
            (b"close", b"save") if channel => Self::CloseSave,
            (b"close", _) => {
                let third = if channel { "save" } else { "keep" };
                return Err(format!("close takes nothing, \"now\" or \"{third}\""));
            }
            (b"ra", _) if valid_ra_command(rest) => Self::Ra(show(rest).into_owned()),
            (b"ra", _) => return Err("not a RetroArch command".into()),
            (b"heartbeat", b"") => Self::Heartbeat,
            (b"heartbeat", b"off") => Self::HeartbeatOff,
            (b"heartbeat", _) => return Err("heartbeat takes nothing or \"off\"".into()),
            (b"card-free", b"") => Self::CardFree,
            (b"overlay-reset", b"") => Self::OverlayReset,
            (b"rescue-active", b"0") => Self::RescueActive(false),
            (b"rescue-active", b"1") => Self::RescueActive(true),
            (b"rescue-active", _) => return Err("rescue-active takes 0 or 1".into()),
            (b"path", _) => {
                let (letter, why) = first_word(rest);
                let path =
                    valid_path(letter).ok_or_else(|| format!("unknown path: {}", show(letter)))?;
                Self::Path(path, show(why).into_owned())
            }
            // Keep Running (parity item 19): park and lease come from stage.sock, unpark from the session.
            (b"park", b"") if !channel => Self::Park,
            (b"lease", b"") if !channel => Self::Lease(Lease::Ask),
            (b"lease", b"shown") if !channel => Self::Lease(Lease::Shown),
            (b"lease", b"refused") if !channel => Self::Lease(Lease::Refused),
            (b"lease", _) if !channel => {
                return Err("lease takes nothing, \"shown\" or \"refused\"".into());
            }
            (b"unpark", b"") if channel => Self::Unpark(None),
            (b"unpark", _) if channel => Self::Unpark(Some(
                screen(rest).ok_or("unpark takes nothing, or an output and a rotation")?,
            )),
            (b"status", b"") => Self::Status,
            (b"next", b"") if channel => Self::Next,
            (b"freeze", b"sleep") if channel => Self::FreezeSleep,
            (b"thaw", b"sleep") if channel => Self::ThawSleep,
            _ => return Err(format!("unknown verb: {}", show(word))),
        })
    }
}

fn trimmed(mut text: &[u8]) -> &[u8] {
    while let [rest @ .., b'\n' | b'\r' | b' ' | 0] = text {
        text = rest;
    }
    without_spaces(text)
}

/// The text after its leading spaces.
fn without_spaces(mut text: &[u8]) -> &[u8] {
    while let [b' ', rest @ ..] = text {
        text = rest;
    }
    text
}

/// The first word, and the rest after one run of spaces.
fn first_word(text: &[u8]) -> (&[u8], &[u8]) {
    let end = text.iter().position(|c| *c == b' ');
    let (word, rest) = text.split_at(end.unwrap_or(text.len()));
    (word, without_spaces(rest))
}

fn has_control(text: &[u8]) -> bool {
    text.iter().any(u8::is_ascii_control)
}

/// A non-negative decimal number, strictly.
fn number(text: &[u8]) -> Option<i32> {
    if text.is_empty() || text.len() > 9 || !text.iter().all(u8::is_ascii_digit) {
        return None;
    }
    std::str::from_utf8(text).ok()?.parse().ok()
}

fn reason(word: &[u8]) -> Result<Reasons, String> {
    match word {
        b"" | b"menu" => Ok(Reasons::MENU),
        b"clock" => Ok(Reasons::CLOCK),
        b"rescue" => Ok(Reasons::RESCUE),
        _ => Err(format!("unknown reason: {}", show(word))),
    }
}

/// A connector's name, or "-" for the built-in screen, and a rotation. The name becomes part of a sysfs path.
fn screen(text: &[u8]) -> Option<Screen> {
    let (output, turn) = first_word(text);
    let good = |c: &u8| c.is_ascii_alphanumeric() || *c == b'-';
    if output.is_empty() || output.len() > 32 || !output.iter().all(good) {
        return None;
    }
    let output = if output == b"-" { b"" } else { output };
    let rotation = number(turn).filter(|turn| matches!(turn, 0 | 90 | 180 | 270))?;
    Some(Screen {
        output: output.to_vec(),
        rotation,
    })
}

/// A RetroArch command as `ra` takes it: a name of [A-Z0-9_] and optional printable arguments, at most 96 bytes, no
/// control characters (so no second command can ride in it).
pub fn valid_ra_command(command: &[u8]) -> bool {
    let (name, args) = first_word(command);
    let good = |c: &u8| c.is_ascii_uppercase() || c.is_ascii_digit() || *c == b'_';
    command.len() <= 96
        && !has_control(command)
        && !name.is_empty()
        && name.iter().all(good)
        && args.is_ascii()
}

/// The path letters the hook reports (2A.4).
pub fn valid_path(path: &[u8]) -> Option<&'static str> {
    ["a", "b", "c", "d", "none"]
        .into_iter()
        .find(|known| known.as_bytes() == path)
}

/// A packet from the session.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum FromSession {
    /// The game's pid
    Spawned(i32),
    /// Why
    SpawnFailed(String),
    /// The game's pid, whether a signal ended it, and the signal or the exit code
    Exited(i32, bool, i32),
    /// close, close now, close save, freeze sleep, thaw sleep, unpark or next
    Verb(Verb),
    /// Why
    Invalid(String),
}

impl FromSession {
    pub fn parse(packet: &[u8]) -> Self {
        Self::read(packet).unwrap_or_else(Self::Invalid)
    }

    fn read(packet: &[u8]) -> Result<Self, String> {
        let text = trimmed(packet);
        if has_control(text) {
            return Err("control characters".into());
        }
        let pid = |text: &[u8]| number(text).filter(|pid| *pid > 0);
        let (word, rest) = first_word(text);
        match word {
            b"spawned" => return Ok(Self::Spawned(pid(rest).ok_or("bad pid")?)),
            b"spawn-failed" if rest.is_empty() => {
                return Ok(Self::SpawnFailed("no reason given".into()));
            }
            b"spawn-failed" => return Ok(Self::SpawnFailed(show(rest).into_owned())),
            b"exited" => {
                let (who, rest) = first_word(rest);
                let (how, code) = first_word(rest);
                let (Some(who), Some(code), b"code" | b"signal") = (pid(who), number(code), how)
                else {
                    return Err("bad exited".into());
                };
                return Ok(Self::Exited(who, how == b"signal", code));
            }
            _ => {}
        }
        match Verb::read(text, true)? {
            verb @ (Verb::Close
            | Verb::CloseNow
            | Verb::CloseSave
            | Verb::Unpark(_)
            | Verb::FreezeSleep
            | Verb::ThawSleep
            | Verb::Next) => Ok(Self::Verb(verb)),
            _ => Err("not a channel verb".into()),
        }
    }
}

pub const HELLO: &str = "hello 1";

/// "spawn stdin stdout stderr", naming the descriptors that follow in order.
pub fn spawn_message(stdin: bool, stdout: bool, stderr: bool) -> String {
    let names = [(stdin, " stdin"), (stdout, " stdout"), (stderr, " stderr")];
    names
        .iter()
        .filter(|(there, _)| *there)
        .fold("spawn".into(), |message, (_, name)| message + name)
}

/// How a close from the session ended: "closed graceful", "closed term" or "closed killed" for the ladder's step that the
/// game ended in, and " saved" after it; None for the other steps.
pub fn closed_message(step: Step, saved: bool) -> Option<String> {
    let how = match step {
        Step::Graceful => "graceful",
        Step::Term => "term",
        Step::Killed | Step::GaveUp => "killed",
        Step::Idle | Step::Clean | Step::Done => return None,
    };
    let saved = if saved { " saved" } else { "" };
    Some(format!("closed {how}{saved}"))
}

/// "signal term", "signal cont" or "signal kill"; None for any other signal.
pub fn signal_message(signal: i32) -> Option<&'static str> {
    match signal {
        SIGTERM => Some("signal term"),
        SIGCONT => Some("signal cont"),
        SIGKILL => Some("signal kill"),
        _ => None,
    }
}

/// What the stage does after its own signal to the game gave an error (or 0): nothing when it worked or the game has gone;
/// the session's signal when the stage may not (EPERM); and with the session gone too, the game's cgroup is killed, which
/// the stage may always do. A SIGCONT is then left out: it can only follow a stop that was sent the same way.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SignalRoute {
    Done,
    AskSession(&'static str),
    KillCgroup,
    GiveUp,
}

impl SignalRoute {
    pub fn after(error: i32, signal: i32, channel_open: bool) -> Self {
        if error != EPERM {
            return Self::Done;
        }
        match signal_message(signal) {
            Some(message) if channel_open => Self::AskSession(message),
            _ if matches!(signal, SIGTERM | SIGKILL) => Self::KillCgroup,
            _ => Self::GiveUp,
        }
    }
}

/// Who is on stage.sock: the stage's own user and root may send every verb; a launched game or app (its plane hook)
/// `lease`, `lease shown` and `lease refused` only, for its own display lease; anyone else is refused.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PeerClass {
    Trusted,
    Launch,
    Refused,
}

impl PeerClass {
    pub fn of(uid: u32, own: u32) -> Self {
        if uid == 0 || uid == own {
            Self::Trusted
        } else if users::is_launch_uid(uid) {
            Self::Launch
        } else {
            Self::Refused
        }
    }

    pub fn may_send(self, verb: &Verb) -> bool {
        match self {
            Self::Trusted => true,
            Self::Launch => matches!(verb, Verb::Lease(_)),
            Self::Refused => false,
        }
    }
}
