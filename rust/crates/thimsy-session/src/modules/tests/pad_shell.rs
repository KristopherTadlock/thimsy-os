// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PadShell (PADD-ACTIONS, W40-D5c): Run Shell Command's command read from padd's key and cleared, run through
//! thimsy-pad-shell one at a time in its own process group with its log, nice and idle I/O, the queue's bound, the 30 s
//! timeout, how each run ended in the log, and the drop to the ordinary user off under fake hardware only.

use std::cell::{Cell, RefCell};
use std::ops::Deref;
use std::rc::Rc;

use thimsy_base::padd::{PAD_SHELL_VERB, pad_shell_key};
use thimsy_base::process::{SIGKILL, Status};

use crate::modules::pad_shell::*;
use crate::testing::{Rig, text};

struct ShellRig {
    rig: Rig,
    killed: Rc<RefCell<Vec<i32>>>,
    /// The last request's
    number: Cell<u64>,
}

impl Deref for ShellRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl ShellRig {
    fn new() -> Self {
        let killed: Rc<RefCell<Vec<_>>> = Rc::default();
        let record = Rc::clone(&killed);
        let kill: Kill = Box::new(move |pid| record.borrow_mut().push(pid));
        Self {
            rig: Rig::of(with_kill(Some(kill)), "{}"),
            killed,
            number: Cell::new(0),
        }
    }

    fn started() -> Self {
        let r = Self::new();
        r.start();
        assert!(r.running("PadShell"));
        r
    }

    /// As padd does: the command in its request's key, then the request.
    fn press(&self, command: &str) -> String {
        let number = self.number.get() + 1;
        self.number.set(number);
        self.set(&pad_shell_key(number), command);
        self.ask_number(number)
    }

    fn ask_number(&self, number: u64) -> String {
        self.ask(&format!("{number}:{PAD_SHELL_VERB}"))
    }

    /// The commands started so far
    fn commands(&self) -> Vec<String> {
        self.spawned_args(1)
    }
}

#[test]
fn end_text_of_each_end() {
    let exit = |code| end_text(Status::Exited(code), false);
    assert_eq!(exit(0), "exit 0");
    assert_eq!(exit(3), "exit 3");
    assert_eq!(exit(127), "refused by the shell gate or not found (127)");
    assert_eq!(exit(126), "could not drop to an ordinary user (126)");
    let killed = |signal, timed_out| end_text(Status::Signaled(signal), timed_out);
    assert_eq!(killed(11, false), "signal 11");
    assert_eq!(killed(SIGKILL, true), "timed out after 30 s");
}

#[test]
fn the_spawn_drops_to_the_ordinary_user() {
    let log = b"/run/thimsy/log/pad-shell.log";
    let spec = pad_shell_spec(b"/usr/bin/thimsy-pad-shell", b"uptime", log, true);
    assert_eq!(spec.env, [b"HOME=/storage"]); // "~" in the user's text
    // One argument: the program hands it to the gate whole.
    let argv: Vec<_> = spec.argv.iter().map(text).collect();
    assert_eq!(argv, ["/usr/bin/thimsy-pad-shell", "uptime"]);
    assert_eq!(spec.log_file, log);
    assert!(spec.new_session);
    assert_eq!(spec.nice, 10);
    assert!(spec.ioprio_idle);
    assert_eq!(spec.oom_score_adj, 500);
    assert!(spec.pre_exec.is_some());
    assert!(pad_shell_spec(b"x", b"y", b"z", false).pre_exec.is_none());
}

#[test]
fn runs_the_command_and_clears_the_key() {
    let r = ShellRig::started();
    assert_eq!(r.press("date +%s; ls /storage"), "ok");
    assert_eq!(r.value(&pad_shell_key(1)), "");
    let spawned = r.spawned();
    assert_eq!(spawned.len(), 1);
    // Fake hardware: the tool directory's
    assert_eq!(spawned[0].argv[0], b"/tools/thimsy-pad-shell");
    assert_eq!(spawned[0].argv[1], b"date +%s; ls /storage");
    assert!(spawned[0].pre_exec.is_none()); // and the session's own user
    let log = r.root().at("/run/thimsy/log/pad-shell.log");
    assert_eq!(spawned[0].log_file, log);
    assert!(!r.logged("ls /storage")); // the user's text is not logged
    assert!(r.logged("started (21 bytes), pid 700"));

    r.finish(0, 0);
    assert!(r.logged("ended: exit 0"));
    r.advance(60000); // no timeout left for a command that has ended
    assert!(r.killed.borrow().is_empty());
    assert_eq!(r.press("uptime"), "ok");
    assert_eq!(r.spawned().len(), 2); // nothing ran
}

/// Two presses while the session was away (a wake): the second does not take the first one's command.
#[test]
fn two_presses_that_waited_run_their_own_commands() {
    let r = ShellRig::started();
    r.set(&pad_shell_key(8), "uptime");
    r.set(&pad_shell_key(9), "date");
    assert_eq!(r.ask_number(8), "ok");
    assert_eq!(r.ask_number(9), "ok");
    r.finish(0, 0);
    assert_eq!(r.commands(), ["uptime", "date"]);
}

#[test]
fn a_command_from_before_the_session_is_forgotten() {
    let r = ShellRig::new();
    r.set(&pad_shell_key(7), "uptime");
    r.start();
    assert_eq!(r.ask_number(7), "error:no command");
    assert!(r.spawned().is_empty());
}

#[test]
fn an_empty_key_runs_nothing() {
    let r = ShellRig::started();
    assert_eq!(r.ask(PAD_SHELL_VERB), "error:no command");
    assert_eq!(r.press("uptime"), "ok");
    assert_eq!(r.ask_number(r.number.get()), "error:no command"); // nothing twice
    assert_eq!(r.spawned().len(), 1);
    let with_argument = format!("{PAD_SHELL_VERB}:x");
    assert_eq!(r.ask(&with_argument), "error:pad-shell takes no argument");
}

#[test]
fn one_at_a_time_in_order_with_a_bound() {
    let r = ShellRig::started();
    for command in ["a", "b", "c", "d", "e"] {
        assert_eq!(r.press(command), "ok", "{command}");
    }
    assert_eq!(r.press("f"), "error:busy"); // one running and four waiting
    assert!(r.logged("5 already waiting"));
    assert_eq!(r.commands(), ["a"]);
    r.finish(0, 127);
    assert!(r.logged("refused by the shell gate or not found (127)"));
    assert_eq!(r.commands(), ["a", "b"]);
    r.finish(1, 0);
    assert_eq!(r.commands(), ["a", "b", "c"]);
}

#[test]
fn killed_after_thirty_seconds() {
    let r = ShellRig::started();
    r.press("sleep 999");
    r.press("uptime");
    r.advance(29000);
    assert!(r.killed.borrow().is_empty());
    r.advance(1000);
    assert_eq!(*r.killed.borrow(), r.pids());
    r.finish(0, 0); // the fake's kill does nothing; the child's end is what the module waits on
    assert!(r.logged("ended: timed out after 30 s"));
    assert_eq!(r.commands(), ["sleep 999", "uptime"]);
    r.advance(1000);
    assert_eq!(r.killed.borrow().len(), 1); // the next has its own 30 s
}

#[test]
fn a_failed_start_goes_on_to_the_next() {
    let r = ShellRig::started();
    r.fail_spawn.set(true);
    assert_eq!(r.press("a"), "ok");
    assert!(r.logged("could not start"));
    assert!(r.spawned().is_empty());
    r.fail_spawn.set(false);
    assert_eq!(r.press("b"), "ok");
    assert_eq!(r.commands(), ["b"]);
}

#[test]
fn stop_kills_the_running_command() {
    let r = ShellRig::started();
    r.press("a");
    r.host.stop();
    assert_eq!(*r.killed.borrow(), r.pids());
    assert_eq!(r.killed.borrow().len(), 1);
}
