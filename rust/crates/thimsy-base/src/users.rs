// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Who runs as whom: libthimsy/include/thimsy/users.h, which has the reasons, for the programs in Rust.

/// Nano, its overlay, the stage, the scraper and the helpers.
pub const UID_NANO: u32 = 1000;
/// May write the config store, which is where the orders to root travel.
pub const GID_NANO: u32 = 1000;
/// RetroArch, the standalone emulators and the ports. Never in group nano.
pub const UID_GAME: u32 = 1001;
pub const GID_GAME: u32 = 1001;
/// Nano's Apps. Never in group nano.
pub const UID_APP: u32 = 1002;
pub const GID_APP: u32 = 1002;
/// A group without members of its own: Nano, the games and the apps have it, for what they share.
pub const GID_LIBRARY: u32 = 1003;
/// The Syncthing daemon: neither Nano's nor a launch's.
pub const UID_SYNCTHING: u32 = 1004;
pub const GID_SYNCTHING: u32 = 1004;

/// A user that launched programs run as: a game or an app, never Nano or root.
pub fn is_launch_uid(uid: u32) -> bool {
    uid == UID_GAME || uid == UID_APP
}
