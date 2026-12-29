// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Who runs as whom: libthimsy/include/thimsy/users.h, which has the reasons, for the programs in Rust.

/// RetroArch, the standalone emulators and the ports.
pub const UID_GAME: u32 = 1001;
/// Nano's Apps.
pub const UID_APP: u32 = 1002;

/// A user that launched programs run as: a game or an app, never Nano or root.
pub fn is_launch_uid(uid: u32) -> bool {
    uid == UID_GAME || uid == UID_APP
}
