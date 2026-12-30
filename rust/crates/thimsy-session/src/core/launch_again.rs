// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A launch survives a crash of Nano on its way out (docs/linux/DECISIONS.md CU-NANO-HEAP-2). Nano notes each launch it
//! has queued in /run/thimsy/launch-pending.json (nano/platform/linux/Launcher.cpp) and removes the note once the
//! request is out, or when the launch did not start; the session removes it too as it reads the request, taken or
//! refused. A Nano that ends by a signal with its note still there had not handed the launch over: the next Nano is
//! started with THIMSY_LAUNCH_AGAIN=<the dead one's pid>, hands that launch over and exits, with no menu. The game's
//! files need Nano's own code, so the session cannot start it from the note itself.

use thimsy_base::json::{self, ParseOptions};

use super::Ms;
use super::bytes::contains;

pub const PENDING_LAUNCH_JSON: &str = "/run/thimsy/launch-pending.json";
pub const LAUNCH_AGAIN_VAR: &str = "THIMSY_LAUNCH_AGAIN";
/// From the queueing to the next Nano's start. Nano's way out may wait 10 s for a gamelist on a busy card and 15 s for
/// a parked copy of the app to close; past this the user has long given up on the press.
pub const LAUNCH_AGAIN: Ms = 30_000;
/// The same where the kernel wrote the crashed Nano's core first (development images): up to 512 MiB
/// (core/accounts.rs) to a card that may write 10 MB/s, and Nano is reaped only after it.
pub const LAUNCH_AGAIN_CORE: Ms = 90_000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PendingLaunch {
    /// The Nano that noted it
    pub pid: i32,
    /// CLOCK_BOOTTIME
    pub queued_at: Ms,
    pub limit: Ms,
}

impl PendingLaunch {
    /// Whether the Nano started at `now` may hand it over.
    pub fn stands(&self, now: Ms) -> bool {
        now >= self.queued_at && now - self.queued_at <= self.limit
    }
}

/// The note in `text` when `nano`, the Nano that has just ended, made it. `wrote_core`: its core was written
/// (WCOREDUMP).
pub fn pending_launch_of(text: &[u8], nano: i32, wrote_core: bool) -> Option<PendingLaunch> {
    // The names in it are the file system's own bytes, as in launch.json.
    let note = json::parse(text, ParseOptions { any_bytes: true }).ok()?;
    let is = |key: &str, value: i64| note[key].as_int() == Some(value);
    if nano <= 0 || !is("version", 1) || !is("pid", nano.into()) {
        return None;
    }
    Some(PendingLaunch {
        pid: nano,
        queued_at: note["queued_ms"].as_int().filter(|at| *at >= 0)?,
        limit: if wrote_core {
            LAUNCH_AGAIN_CORE
        } else {
            LAUNCH_AGAIN
        },
    })
}

/// Whether the kernel writes this process's core now (/proc/<pid>/status, Linux 4.15). It ends by itself after that; a
/// SIGKILL would cut the core short.
pub fn writing_core(proc_status: &[u8]) -> bool {
    contains(proc_status, "\nCoreDumping:\t1")
}
