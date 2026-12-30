// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What thimsy-padd and the programs in Rust share: the names, numbers and forms of
//! libthimsy/include/thimsy/padd_protocol.h (with padd_settings.d) and input_devices.h that they use. The reasons are
//! there, and padd itself, Nano and the tests in C++ use those headers.

use std::collections::BTreeMap;

use crate::config::MAX_VALUE_LENGTH;

/// Where padd keeps its files for the others, and in it the list of the input devices that it made
/// ([`parse_input_devices`]).
pub const INPUT_DIR: &str = "/run/thimsy/input";
pub const INPUT_DEVICES_FILE: &str = "devices";

/// "1" while the home Nano's own sleep loop holds the screen off.
pub const NANO_SCREEN_OFF_KEY: &str = "sys.gammaos.nano.screenoff";
/// "sleeping" just before the device sleeps, "awake" after.
pub const POWER_STATE_KEY: &str = "sys.thimsy.power.state";
/// "1" while a docked device dozes, which a controller's button then ends ([`DOCK_WAKE_VERB`]).
pub const DOCK_IDLE_KEY: &str = "sys.thimsy.dock.idle";
/// What the user is to hear of Mouse Mode over a game: "on", "off", or empty for nothing.
pub const MOUSE_SAID_KEY: &str = "sys.thimsy.padd.mouse_mode";

// ---- What padd asks of the session (linux/docs/session.md, "padd's requests") ----

/// "<n>:<verb>[:<arg>]", one a line, oldest first. Only padd writes it, and the session carries out the lines above the
/// last number it read.
pub const REQUEST_KEY: &str = "sys.thimsy.padd.request";
pub const DOCK_WAKE_VERB: &str = "wake";
/// "browser-cursor:on" or ":off"
pub const BROWSER_CURSOR_VERB: &str = "browser-cursor";
/// Runs the command that is in the key of the request's number ([`pad_shell_key`]).
pub const PAD_SHELL_VERB: &str = "pad-shell";
pub const PAD_SHELL_KEY: &str = "sys.thimsy.padd.shell";
/// More commands than requests can wait, so that a second press does not replace the command of the first.
pub const PAD_SHELL_KEYS: u64 = 8;

/// The key that request number n's command is in.
pub fn pad_shell_key(n: u64) -> String {
    format!("{PAD_SHELL_KEY}.{}", n % PAD_SHELL_KEYS)
}

/// The number of one line, 0 for a line without one.
pub fn request_number(line: &[u8]) -> u64 {
    let end = line.iter().take(19).position(|c| *c == b':');
    let digits = &line[..end.unwrap_or(0)];
    if !digits.iter().all(u8::is_ascii_digit) {
        return 0;
    }
    digits.iter().fold(0, |n, c| n * 10 + u64::from(c - b'0'))
}

/// The key's value with `verb` asked too, under the next number: a padd started again goes on from the last line's. The
/// oldest lines go when it would be longer than the store takes.
pub fn request_value(value: &[u8], verb: &str) -> Vec<u8> {
    let last = value.rsplit(|c| *c == b'\n').next().unwrap_or_default();
    let n = request_number(last) + 1;
    let line = format!("{n}:{verb}").into_bytes();
    let mut out = match n {
        1 => line,
        _ => [value, b"\n", &line].concat(),
    };
    while out.len() > MAX_VALUE_LENGTH
        && let Some(end) = out.iter().position(|c| *c == b'\n')
    {
        out.drain(..=end);
    }
    out
}

// ---- The input devices that padd made (input_devices.h, ROOT-ORDERS-5) ----

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DeviceKind {
    /// Thimsy Gamepad or a player's device: a game writes its force feedback to it
    Pad,
    /// Thimsy Keys
    Keys,
    /// Thimsy Virtual Mouse
    Mouse,
}

const KINDS: [(DeviceKind, &str); 3] = [
    (DeviceKind::Pad, "pad"),
    (DeviceKind::Keys, "keys"),
    (DeviceKind::Mouse, "mouse"),
];

/// By the kernel's own name for the device ("input37").
pub type InputDevices = BTreeMap<Vec<u8>, DeviceKind>;

/// "input" and digits: a device's own name in sysfs.
pub fn is_input_name(name: &[u8]) -> bool {
    let number = name.strip_prefix(b"input").unwrap_or_default();
    !number.is_empty() && name.len() <= 16 && number.iter().all(u8::is_ascii_digit)
}

/// The list as padd writes it. Entries whose name is not an input name (a device whose name padd could not read) are left
/// out.
pub fn input_devices_text(devices: &InputDevices) -> Vec<u8> {
    let mut out = Vec::new();
    for (name, kind) in devices.iter().filter(|(name, _)| is_input_name(name)) {
        let word = KINDS.iter().find(|(k, _)| k == kind).map_or("", |k| k.1);
        out.extend_from_slice(&[name, &b" "[..], word.as_bytes(), b"\n"].concat());
    }
    out
}

/// A line that is not exactly "<input name> <kind>" is not a device of padd's.
pub fn parse_input_devices(text: &[u8]) -> InputDevices {
    let device = |line: &[u8]| {
        let space = line.iter().position(|c| *c == b' ')?;
        let (name, word) = (&line[..space], &line[space + 1..]);
        let kind = KINDS.iter().find(|(_, w)| w.as_bytes() == word)?.0;
        is_input_name(name).then(|| (name.to_vec(), kind))
    };
    text.split(|c| *c == b'\n').filter_map(device).collect()
}
