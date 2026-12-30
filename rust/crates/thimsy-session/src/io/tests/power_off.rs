// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::os::fd::AsRawFd;

use crate::core::power_watch::KeyState;
use crate::io::power_off::*;

#[test]
fn a_mount_points_escapes() {
    for (escaped, path) in [
        ("/storage/My\\040Games", "/storage/My Games"),
        ("a\\011\\012\\134b", "a\t\n\\b"),
        ("\\04", "\\04"),   // cut short
        ("\\400", "\\400"), // more than a byte
        ("\\048", "\\048"),
    ] {
        let out = unescape_mount_path(escaped.as_bytes());
        assert_eq!(out, path.as_bytes(), "{escaped}");
    }
    assert_eq!(unescape_mount_path(b"\\377"), [0xff]);
}

/// A descriptor that is no input node, as on fake hardware
#[test]
fn a_key_state_nobody_tells_is_unknown() {
    let null = std::fs::File::open("/dev/null").expect("a file");
    assert_eq!(power_key_state(&[]), KeyState::Unknown);
    assert_eq!(power_key_state(&[null.as_raw_fd(), -1]), KeyState::Unknown);
}
