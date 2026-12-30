// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PadShell (PADD-ACTIONS, W40-D5c; linux/docs/session.md "Button actions"; DECISIONS.md CU-W40-D5-10): Custom Button
//! Actions' Run Shell Command on Linux. On Android gammapad runs the command itself; on Linux padd runs as root, so it
//! never does (OQ-ACTIONS): it writes the command to the key of its request's number (sys.thimsy.padd.shell.<0-7>) and
//! asks "pad-shell", and this module runs it.
//!
//!   - As an ordinary user, never root: nano with no other group and no_new_privs (io/privileges.rs), whatever OA-27's
//!     switch says for Nano, since the command is whatever the user typed on the pad's editor.
//!   - Under the shell gate's rules (Nano's ShellGate, IMPLEMENTATION.md B.5): the program it starts is
//!     thimsy-pad-shell, Nano's own small program linked with the gate, which runs the command with system(); a command
//!     the gate refuses ends with 127, as a missing program does, and the gate logs its shape. The session (MIT) reads
//!     the command as data and never parses it.
//!   - Through a queue: one command at a time, in the order the presses came; up to [`QUEUE_MAX`] wait, and a press
//!     past that is refused ("error:busy"). Each is killed after [`TIMEOUT_MS`] (its process group), nice 10, idle I/O,
//!     oom_score_adj 500.
//!   - Its output goes to /run/thimsy/log/pad-shell.log; how it ended goes to the session's log.
//!   - The command is read from the key when the request comes and the key is cleared, so no command runs twice.
//!
//! Fake hardware (--fake-hw): the tool directory's thimsy-pad-shell, as the session's user. Nothing per frame: a timer
//! runs only while a command runs.

use std::collections::VecDeque;
use std::rc::Rc;

use thimsy_base::padd::{PAD_SHELL_KEYS, PAD_SHELL_VERB, pad_shell_key, request_number};
use thimsy_base::process::{SIGKILL, Status, send_signal};
use thimsy_base::users::{GID_NANO, UID_NANO};

use crate::core::Ms;
use crate::core::launch_views::STORAGE_DIR;
use crate::core::module::{Context, Declarations, Module, Request, SpawnSpec};
use crate::io::privileges::drop_privileges;

pub fn make() -> Box<dyn Module> {
    with_kill(None)
}

/// SIGKILL to a command's process group
pub type Kill = Box<dyn Fn(i32)>;

/// `kill`: the tests' own; None for the real one (which does nothing under --fake-hw).
pub fn with_kill(kill: Option<Kill>) -> Box<dyn Module> {
    Box::new(PadShell {
        kill,
        queue: VecDeque::new(),
        running: None,
    })
}

const BINARY: &str = "/usr/bin/thimsy-pad-shell";
const LOG_FILE: &str = "/run/thimsy/log/pad-shell.log";
pub const TIMEOUT_MS: Ms = 30_000;
pub const QUEUE_MAX: usize = 4;
/// The store keeps at most 91 bytes for the key (thimsy_base::config); the editor stores the command in a key of the
/// same limit, so this only guards the module itself.
const COMMAND_MAX: usize = 91;
const TIMEOUT: i32 = 1;

/// How a command ended, for the log.
pub fn end_text(status: Status, timed_out: bool) -> String {
    match status {
        _ if timed_out => format!("timed out after {} s", TIMEOUT_MS / 1000),
        Status::Signaled(number) => format!("signal {number}"),
        // io/proc.rs: 126 is the child failing before exec (here the drop to the ordinary user); 127 the exec failing,
        // or the shell gate refusing the command (its system() answers 127).
        Status::Exited(126) => "could not drop to an ordinary user (126)".into(),
        Status::Exited(127) => "refused by the shell gate or not found (127)".into(),
        Status::Exited(code) => format!("exit {code}"),
        Status::Stopped => "exit -1".into(),
    }
}

/// The program's start for one command, with the drop to the ordinary user in the child (`drop_to_user` false under
/// --fake-hw, which runs as the session's own user).
pub fn pad_shell_spec(
    binary: &[u8],
    command: &[u8],
    log_file: &[u8],
    drop_to_user: bool,
) -> SpawnSpec {
    SpawnSpec {
        env: vec![format!("HOME={STORAGE_DIR}").into()], // init's "/" is read-only
        log_file: log_file.to_vec(),
        new_session: true, // its own process group, so the timeout's kill reaches all of it
        nice: 10,
        oom_score_adj: 500,
        ioprio_idle: true,
        // An ordinary user whatever OA-27's switch says for Nano: the command is the user's text.
        pre_exec: match drop_to_user {
            true => Some(Rc::new(|| drop_privileges(Some((UID_NANO, GID_NANO))))),
            false => None,
        },
        ..SpawnSpec::new([binary, command])
    }
}

struct Running {
    pid: i32,
    timed_out: bool,
}

struct PadShell {
    kill: Option<Kill>,
    queue: VecDeque<Vec<u8>>,
    running: Option<Running>,
}

impl PadShell {
    fn kill(&self, ctx: &Context, pid: i32) {
        match &self.kill {
            Some(kill) => kill(pid),
            None if pid > 1 && !ctx.fake_hw() => {
                let _ = send_signal(-pid, SIGKILL);
            }
            None => {}
        }
    }

    fn run_next(&mut self, ctx: &Context) {
        while self.running.is_none()
            && let Some(command) = self.queue.pop_front()
        {
            let fake = ctx.fake_hw();
            let binary = match fake {
                true => ctx.tool("thimsy-pad-shell"),
                false => BINARY.into(),
            };
            let spec = pad_shell_spec(&binary, &command, &ctx.path(LOG_FILE), !fake);
            let Some(pid) = ctx.spawn_then(spec, Self::ended) else {
                ctx.log("could not start a button action's command");
                continue;
            };
            self.running = Some(Running {
                pid,
                timed_out: false,
            });
            // The command is the user's own text from the pad's editor: logged by its length only.
            let bytes = command.len();
            ctx.log(format!(
                "button action's command started ({bytes} bytes), pid {pid}"
            ));
            ctx.set_timer_in(TIMEOUT, TIMEOUT_MS);
        }
    }

    fn ended(&mut self, ctx: &Context, pid: i32, status: Status) {
        let Some(running) = self.running.take_if(|running| running.pid == pid) else {
            return;
        };
        ctx.cancel_timer(TIMEOUT);
        let how = end_text(status, running.timed_out);
        ctx.log(format!("button action's command ended: {how}"));
        self.run_next(ctx);
    }

    fn take(&mut self, ctx: &Context, request: &Request) -> Result<(), &'static str> {
        if !request.arg.is_empty() {
            return Err("pad-shell takes no argument");
        }
        let line = format!("{}:", request.seq);
        let key = pad_shell_key(request_number(line.as_bytes()));
        let command = ctx.value(&key);
        ctx.set(&key, "");
        if command.is_empty() {
            return Err("no command");
        }
        if command.len() > COMMAND_MAX || command.contains(&0) {
            ctx.log("refused a button action's command: too long or not text");
            return Err("bad command");
        }
        let waiting = self.queue.len() + usize::from(self.running.is_some());
        if waiting > QUEUE_MAX {
            ctx.log(format!(
                "refused a button action's command: {waiting} already waiting"
            ));
            return Err("busy");
        }
        self.queue.push_back(command);
        self.run_next(ctx);
        Ok(())
    }
}

impl Module for PadShell {
    fn name(&self) -> &'static str {
        "PadShell"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb(PAD_SHELL_VERB);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        for n in 0..PAD_SHELL_KEYS {
            ctx.set(&pad_shell_key(n), "");
        }
        true
    }

    fn stop(&mut self, ctx: &Context) {
        ctx.cancel_timer(TIMEOUT);
        self.queue.clear();
        if let Some(running) = &self.running {
            self.kill(ctx, running.pid);
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Option<String> {
        Some(match self.take(ctx, request) {
            Ok(()) => "ok".into(),
            Err(why) => format!("error:{why}"),
        })
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        let Some(running) = &mut self.running else {
            return;
        };
        running.timed_out = true;
        let pid = running.pid;
        let seconds = TIMEOUT_MS / 1000;
        ctx.log(format!(
            "button action's command passed {seconds} s: killed"
        ));
        self.kill(ctx, pid);
    }
}
