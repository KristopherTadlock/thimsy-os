// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A launched program that ends at once must not leave only a menu that is back (CU-ARCD-APPS-PM-2): which ends are
//! written to the log with the program's last lines, and which ones the home says "The game did not start" or "The app
//! did not start" for.

use thimsy_base::process::Status;

use super::Ms;

/// An end sooner than this after the start is an early one.
pub const EARLY_END: Ms = 10_000;
/// An error sooner than this is a start that failed: the time Nano gives a start (nano/NanoLaunchGuard.h,
/// kStartWatchMs). PortMaster unpacks itself for longer than [`EARLY_END`] the first time.
pub const FAILED_START: Ms = 30_000;
pub const END_LOG_LINES: usize = 20;
pub const END_LOG_COLUMNS: usize = 300;
/// How much of the end of game.log is read for them.
pub const END_LOG_BYTES: u64 = 16384;
/// "1" while the stage closes the game (thimsy-stage's core/stage_core.rs). RetroArch is asked on its own socket, which
/// the session does not see.
pub const GAME_CLOSING_KEY: &str = "sys.thimsy.game.closing";

#[derive(Clone, Copy, Debug, Default)]
pub struct ProgramEnd {
    /// The program ran, and this end of it was seen.
    pub status: Option<Status>,
    pub ran: Ms,
    /// The user, the stage or a power-off closed it.
    pub asked: bool,
    /// The stage's status 5: it ended by itself without a frame.
    pub never_drew: bool,
}

pub fn ended_with_error(status: Status) -> bool {
    status != Status::Exited(0)
}

impl ProgramEnd {
    /// It ended by itself; what it said of that.
    fn by_itself(&self) -> Option<Status> {
        self.status.filter(|_| !self.asked)
    }

    /// The reason goes to the log: it ended by itself, at once or with an error.
    pub fn logs_reason(&self) -> bool {
        self.by_itself().is_some_and(|status| {
            self.never_drew || self.ran < EARLY_END || ended_with_error(status)
        })
    }

    /// The home says that it did not start. An error after a while is a crash, not a start that failed, and a program
    /// that drew and ended well at once was closed in its own menu.
    pub fn did_not_start(&self) -> bool {
        self.by_itself().is_some_and(|status| {
            self.never_drew || (self.ran < FAILED_START && ended_with_error(status))
        })
    }
}

/// The last lines of a program's output that have text, oldest first: `most` at most, each cut to [`END_LOG_COLUMNS`],
/// control characters (a console's colours) as spaces.
pub fn last_lines(text: &[u8], most: usize) -> Vec<Vec<u8>> {
    let plain = |line: &[u8]| {
        let line: Vec<u8> = line
            .iter()
            .map(|c| if *c < 0x20 || *c == 0x7f { b' ' } else { *c })
            .collect();
        let end = line.iter().rposition(|c| *c != b' ')?;
        Some(line[..=end.min(END_LOG_COLUMNS - 1)].to_vec())
    };
    let mut lines: Vec<_> = text
        .rsplit(|c| *c == b'\n')
        .filter_map(plain)
        .take(most)
        .collect();
    lines.reverse();
    lines
}
