// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the stage decides, apart from what it does. The cores never read a clock: every call that depends on time takes
//! `now`, in milliseconds of CLOCK_MONOTONIC, which does not advance in suspend, and each says when it wants to be asked
//! again, so the loop sleeps until then. They answer events with actions ([`Act`]), which the shell (stage.rs) carries
//! out, and touch no file, socket or process.

pub mod ladder;
pub mod launch_info;
pub mod miss_record;
pub mod output;
pub mod protocol;
pub mod respawn;
pub mod retroarch;
pub mod run_state;
pub mod stage_core;
pub mod watchdog;

#[cfg(test)]
mod tests;

pub type Ms = i64;
/// Later than any time.
pub const NEVER: Ms = Ms::MAX;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Act {
    /// Send `spawn` on the launch channel, with the pipes, which the shell makes
    SpawnGame,
    /// This and a newline on RetroArch's stdin
    WriteRa(String),
    /// To the game's process group
    SignalGame(i32),
    /// "1" to the game cgroup's cgroup.kill
    CgroupKill,
    /// The game cgroup's cgroup.freeze: true freezes, false thaws
    CgroupFreeze(bool),
    /// Fork `nano --overlay`, parked
    StartOverlay,
    /// To the overlay's process group
    SignalOverlay(i32),
    /// Fork `thimsy-rescue` (overlay.md 8.1, RESCUE)
    StartRescue,
    /// To thimsy-rescue's process group
    SignalRescue(i32),
    /// A key of the store; an empty value removes it
    SetKey(&'static str, Vec<u8>),
    /// A packet to the session on the launch channel
    Channel(String),
    /// One line for the stage's log
    Log(String),
    /// A record of a game that the plane hook did not reach: its key and the reason (miss_record.rs), without the date
    Miss(String, String),
    /// The stage's end, with this status
    Exit(i32),
    /// Keep Running: the answer to the stage.sock connection that asked `park`
    Reply(String),
    /// Read the game cgroup's cgroup.events again: how far the freeze is
    CheckCgroup,
    /// The clean close (CU-CLOSE58-1): read the processor time the launch has used, for `Ladder::work`
    ReadWork,
    /// Serve stage.sock, bound again, or give it up while the launch is parked
    ServeSock(bool),
    /// Remove the heartbeat that an earlier launch's overlay left
    DropHeartbeat,
}

impl Act {
    pub fn log(text: impl Into<String>) -> Self {
        Self::Log(text.into())
    }

    pub fn channel(text: impl Into<String>) -> Self {
        Self::Channel(text.into())
    }

    pub fn set_key(key: &'static str, value: impl Into<Vec<u8>>) -> Self {
        Self::SetKey(key, value.into())
    }
}

pub type Acts = Vec<Act>;
