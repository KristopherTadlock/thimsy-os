// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The session's children: their start, and what follows from the end of each.

use thimsy_base::process::{Status, Wait, wait_child};
use thimsy_base::show;
use thimsy_base::sys::monotonic_ms;

use super::Session;
use super::nano::KEY_SCRAPE_SERVICE;
use crate::core::module::{ExitFn, SpawnSpec};
use crate::io::{proc, sys};

const SIGILL: i32 = 4;
const SIGTRAP: i32 = 5;
const SIGABRT: i32 = 6;
const SIGBUS: i32 = 7;
const SIGFPE: i32 = 8;
const SIGSEGV: i32 = 11;
const SIGSYS: i32 = 31;

/// What a child is, for its end.
pub(super) enum Child {
    Nano,
    Padd,
    Scrape,
    /// The check of a drive, by its job (core/volume_policy.rs)
    Check(u32),
    /// The mount of an NTFS drive, by its job
    NtfsMount(u32),
    /// rcD
    Deferred,
    /// Nobody waits for its end but a shutdown, for its own (shutdown.rs)
    Tool,
    /// A module's, which may want to hear of its end
    Module(Option<ExitFn>),
}

/// How a child ended.
#[derive(Clone, Copy)]
pub(super) struct End {
    pub status: Status,
    /// The kernel wrote its memory to a file (WCOREDUMP).
    pub wrote_core: bool,
}

impl End {
    pub fn is_success(self) -> bool {
        self.status == Status::Exited(0)
    }

    pub fn crashed(self) -> bool {
        matches!(self.status, Status::Signaled(_))
    }

    /// It broke, and was not told to end.
    pub fn is_fault(self) -> bool {
        let faults = [SIGILL, SIGTRAP, SIGABRT, SIGBUS, SIGFPE, SIGSEGV, SIGSYS];
        matches!(self.status, Status::Signaled(signal) if faults.contains(&signal))
    }
}

impl std::fmt::Display for End {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self.status {
            Status::Exited(code) => write!(f, "exit {code}"),
            Status::Signaled(signal) => write!(f, "signal {signal}"),
            Status::Stopped => f.write_str("signal 0"),
        }
    }
}

impl Session {
    pub(super) fn spawn_child(&self, mut spec: SpawnSpec, child: Child) -> Option<i32> {
        spec.env.extend(self.options.child_env());
        match proc::spawn(&spec) {
            Ok(pid) => {
                self.children.borrow_mut().insert(pid, child);
                Some(pid)
            }
            Err(e) => {
                let name = spec.argv.first().map(|name| show(name));
                self.log(format!(
                    "cannot start {}: {}",
                    name.unwrap_or("(nothing)".into()),
                    proc::spawn_error(&e)
                ));
                None
            }
        }
    }

    /// Collects every child that has ended.
    pub(super) fn reap(&self) {
        while let Some(ended) = sys::ended_child() {
            // Nano asks for a launch and exits at once. This pass may have been called for another child, before the
            // loop heard of the request (a drive's check ended, and its mount ran while the player picked a game): the
            // exit alone would start Nano again at the next tick, and the launch would wait for a Nano that stays. What
            // Nano wrote before it exited is read first.
            if self.supervisor.borrow().nano_pid() == Some(ended.pid) {
                self.drain_store();
            }
            let Ok(Some((pid, status))) = wait_child(ended.pid, Wait::Now) else {
                continue; // collected meanwhile
            };
            let child = self.children.borrow_mut().remove(&pid);
            match child {
                Some(child) => {
                    let wrote_core = ended.wrote_core;
                    self.child_has_ended(pid, child, End { status, wrote_core });
                }
                None => self.sleep.deep_guard.borrow_mut().reaped(pid),
            }
        }
    }

    fn child_has_ended(&self, pid: i32, child: Child, end: End) {
        match child {
            Child::Nano => {
                if self.supervisor.borrow().nano_pid() == Some(pid) {
                    self.nano_has_ended(pid, end);
                }
            }
            Child::Padd => {
                self.log(format!("thimsy-padd exited ({end})"));
                if self.nano.padd_pid.get() == Some(pid) {
                    self.nano.padd_pid.set(None);
                }
                self.supervisor.borrow_mut().padd_exited(monotonic_ms());
            }
            Child::Scrape => {
                self.log(format!("scraper exited ({end})"));
                self.set(KEY_SCRAPE_SERVICE, "stopped");
                self.supervisor.borrow_mut().scrape_exited();
                self.look_at_doze_later(); // a sleep was waiting for it (core/sleep_plan.rs's doze)
            }
            Child::Check(job) => self.check_has_ended(pid, job, end),
            Child::NtfsMount(job) => self.ntfs_mount_ended(job, end.status),
            Child::Deferred => {
                self.log(format!("deferred services: rcD finished ({end})"));
                // The events rcD's scripts sent (D60firstboot's games drive above all) were queued before rcD exited;
                // read them before saying the scan is done, so the key means the list already holds what they announced
                // (KEY_DEFERRED_DONE).
                self.drain_uevents();
                self.set_deferred_done();
            }
            Child::Tool => self.tool_has_ended(pid, end),
            Child::Module(on_exit) => {
                if let Some(on_exit) = on_exit {
                    on_exit(pid, end.status); // the host logs a panic of the module's
                }
            }
        }
    }
}
