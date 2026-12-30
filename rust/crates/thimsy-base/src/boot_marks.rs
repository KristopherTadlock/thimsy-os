// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The boot's deferred work, as its readers name it: libthimsy/include/thimsy/boot_marks.h, which has the reasons, for the
//! programs in Rust.

/// S00base's folder, root's own and 0755.
pub const DIR: &str = "/run/thimsy/boot";
/// Before the first deferred script and after the last. Each file's text is the seconds since boot, as /proc/uptime has
/// them.
pub const DEFERRED_START: &str = "deferred-start";
pub const DEFERRED_DONE: &str = "deferred-done";
/// "1" once rcD has finished and the session has read the uevents that waited then; "0" from the session's start on.
pub const DEFERRED_DONE_KEY: &str = "sys.thimsy.boot.deferred_done";
/// "1" once the session's drive list holds the drives that were in at boot.
pub const DRIVES_SCANNED_KEY: &str = "sys.thimsy.boot.drives_scanned";
/// D10cards' "1": the uevents of every drive that was in are in the session's socket.
pub const CARDS_SENT_KEY: &str = "sys.thimsy.boot.cards_sent";
/// How long after deferred-start the end of the deferred work is waited for.
pub const DEFERRED_GIVE_UP_SEC: f64 = 300.0;
