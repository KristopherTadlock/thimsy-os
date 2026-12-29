// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The kernel's uevents: a plug change or a level that the driver reports wakes the loop at once, instead of waiting
//! for the 30 s read. Without the socket the timed reads carry on.

use std::os::fd::RawFd;

use thimsy_base::{socket, uevent};

/// Reads every pending message; true when one was of the power_supply subsystem.
pub fn drain_power_supply(socket: RawFd) -> bool {
    let mut power = false;
    let mut message = [0; 8192];
    while let Ok(length @ 1..) = socket::receive(socket, &mut message) {
        power |= uevent::parse(&message[..length])
            .is_ok_and(|event| event.get("SUBSYSTEM") == b"power_supply");
    }
    power
}
