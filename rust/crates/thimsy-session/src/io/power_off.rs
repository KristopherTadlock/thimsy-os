// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the long power-button hold (core/power_watch.rs) reads of the kernel and asks of it. The tests run none of the
//! calls that end the machine.

use std::io::Write;
use std::os::fd::RawFd;
use std::time::Duration;

use thimsy_base::atomic_file;

use thimsy_base::process::own_session;

use super::sys::{MS_RDONLY, MS_REMOUNT};
use super::{proc, sys};
use crate::core::Ms;
use crate::core::input_codes::KEY_POWER;
use crate::core::power_watch::KeyState;
use crate::core::volume_policy::parse_mount_info;

/// The power key's state on these evdev descriptors (EVIOCGKEY): Down when any node reports KEY_POWER down, Up when at
/// least one answered and none did, Unknown when none answered.
pub fn power_key_state(fds: &[RawFd]) -> KeyState {
    const BYTE: usize = KEY_POWER as usize / 8;
    let power = |bits: [u8; _]| bits[BYTE] & 1 << (KEY_POWER % 8) != 0;
    // Only a node that has the key counts (the volume keys' node and the Thimsy Gamepad do not).
    let mut answers = fds
        .iter()
        .filter(|fd| sys::node_keys(**fd, false).is_some_and(power))
        .filter_map(|fd| sys::node_keys(*fd, true).map(power))
        .peekable();
    if answers.peek().is_none() {
        KeyState::Unknown
    } else if answers.any(|down| down) {
        KeyState::Down
    } else {
        KeyState::Up
    }
}

/// mountinfo's octal escapes (\040 for a space, \011, \012, \134) back to the path's bytes.
pub fn unescape_mount_path(path: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut rest = path;
    while let Some((&c, after)) = rest.split_first() {
        let digit = |c: u8| c - b'0';
        (rest, _) = match rest {
            [
                b'\\',
                a @ b'0'..=b'3',
                b @ b'0'..=b'7',
                c @ b'0'..=b'7',
                after @ ..,
            ] => (after, out.push(digit(*a) * 64 + digit(*b) * 8 + digit(*c))),
            _ => (after, out.push(c)),
        };
    }
    out
}

/// The emergency: sync, every block-backed mount remounted read-only (the innermost first, from /proc/self/mountinfo),
/// sync again, then the kernel's power-off (or restart). Returns only if the last call fails.
pub fn emergency_power_off(restart: bool) {
    let kmsg = std::fs::OpenOptions::new().append(true).open("/dev/kmsg");
    if let Ok(mut kmsg) = kmsg {
        let _ = kmsg.write(
            b"thimsy-session: emergency power-off: sync, read-only remount, kernel power-off\n",
        );
    }
    sys::sync_all();
    let text = atomic_file::read(b"/proc/self/mountinfo").unwrap_or_default();
    // A mount under another is listed after it.
    for mount in parse_mount_info(&text).iter().rev() {
        if mount.source.starts_with(b"/dev/") {
            let target = unescape_mount_path(mount.mount_point);
            let _ = sys::mount_at(b"", &target, "", MS_REMOUNT | MS_RDONLY, "");
        }
    }
    sys::sync_all();
    sys::power_off_now(restart);
}

/// Forks the guard: a process that waits on CLOCK_MONOTONIC and then runs [`emergency_power_off`]. It ignores nothing:
/// init's SIGTERM to every process at the end of a clean shutdown ends it. Its pid; the session does not reap it.
pub fn start_shutdown_guard(delay: Ms, restart: bool) -> std::io::Result<i32> {
    proc::in_child(|| {
        // The session blocks its signals for its signalfd; the guard takes them as usual.
        proc::usual_signals();
        // A group of its own: no group signal of the session's reaches it.
        own_session();
        std::thread::sleep(Duration::from_millis(delay.max(0) as u64));
        emergency_power_off(restart);
        false
    })
}
