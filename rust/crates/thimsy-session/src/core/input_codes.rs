// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The input events the session needs, by the kernel's names for them (device.json writes "BTN_MODE", the key FIFOs of
//! fake hardware "KEY_POWER 1"), and the bitmaps in which sysfs says what a device can send.

use thimsy_base::number::Pieces;

use super::bytes::whole_number;

pub const EV_KEY: i32 = 1;
pub const EV_ABS: i32 = 3;
pub const EV_SW: i32 = 5;

pub const SW_LID: i32 = 0;
pub const KEY_VOLUMEDOWN: i32 = 114;
pub const KEY_VOLUMEUP: i32 = 115;
pub const KEY_POWER: i32 = 116;
pub const KEY_SLEEP: i32 = 142;
pub const KEY_BRIGHTNESSDOWN: i32 = 224;
pub const KEY_BRIGHTNESSUP: i32 = 225;
pub const BTN_GAMEPAD: i32 = 0x130;
pub const BTN_TL: i32 = 0x136;
pub const BTN_TR: i32 = 0x137;
pub const BTN_SELECT: i32 = 0x13a;
pub const BTN_START: i32 = 0x13b;
pub const BTN_TOUCH: i32 = 0x14a;

/// Only the codes that the session reads or that device.json's hotkey section may name. A code with two names is
/// written with the first.
const NAMES: [(&str, i32, i32); 35] = [
    ("KEY_POWER", EV_KEY, 116),
    ("KEY_SLEEP", EV_KEY, 142),
    ("KEY_WAKEUP", EV_KEY, 143),
    ("KEY_VOLUMEUP", EV_KEY, 115),
    ("KEY_VOLUMEDOWN", EV_KEY, 114),
    ("KEY_MUTE", EV_KEY, 113),
    ("KEY_ENTER", EV_KEY, 28),
    ("KEY_BACK", EV_KEY, 158),
    ("KEY_HOMEPAGE", EV_KEY, 172),
    ("KEY_F1", EV_KEY, 59),
    ("SW_LID", EV_SW, 0),
    ("SW_HEADPHONE_INSERT", EV_SW, 2),
    ("BTN_SOUTH", EV_KEY, 0x130),
    ("BTN_A", EV_KEY, 0x130),
    ("BTN_EAST", EV_KEY, 0x131),
    ("BTN_B", EV_KEY, 0x131),
    ("BTN_C", EV_KEY, 0x132),
    ("BTN_NORTH", EV_KEY, 0x133),
    ("BTN_X", EV_KEY, 0x133),
    ("BTN_WEST", EV_KEY, 0x134),
    ("BTN_Y", EV_KEY, 0x134),
    ("BTN_Z", EV_KEY, 0x135),
    ("BTN_TL", EV_KEY, 0x136),
    ("BTN_TR", EV_KEY, 0x137),
    ("BTN_TL2", EV_KEY, 0x138),
    ("BTN_TR2", EV_KEY, 0x139),
    ("BTN_SELECT", EV_KEY, 0x13a),
    ("BTN_START", EV_KEY, 0x13b),
    ("BTN_MODE", EV_KEY, 0x13c),
    ("BTN_THUMBL", EV_KEY, 0x13d),
    ("BTN_THUMBR", EV_KEY, 0x13e),
    ("BTN_DPAD_UP", EV_KEY, 0x220),
    ("BTN_DPAD_DOWN", EV_KEY, 0x221),
    ("BTN_DPAD_LEFT", EV_KEY, 0x222),
    ("BTN_DPAD_RIGHT", EV_KEY, 0x223),
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct InputCode {
    /// EV_KEY or EV_SW
    pub kind: i32,
    pub code: i32,
}

/// A code by its name, or by its numbers ("1:116").
pub fn code_by_name(name: &[u8]) -> Option<InputCode> {
    if let Some(&(_, kind, code)) = NAMES.iter().find(|n| n.0.as_bytes() == name) {
        return Some(InputCode { kind, code });
    }
    let number = |digits| i32::try_from(whole_number(digits, 9)?).ok();
    let colon = name.iter().position(|c| *c == b':')?;
    Some(InputCode {
        kind: number(&name[..colon])?,
        code: number(&name[colon + 1..])?,
    })
}

/// The kernel's name for a code, or its numbers when it is not one of the above.
pub fn code_name(kind: i32, code: i32) -> String {
    match NAMES.iter().find(|n| (n.1, n.2) == (kind, code)) {
        Some((name, ..)) => (*name).to_owned(),
        None => format!("{kind}:{code}"),
    }
}

/// Whether one of sysfs's bitmaps ("1 0 1c000 ...": longs in hexadecimal, the highest first) has this bit.
pub fn bit_set(bitmap: &[u8], bit: i32) -> bool {
    let mut pieces = Pieces(bitmap);
    let words: Vec<_> = std::iter::from_fn(|| pieces.word()).collect();
    let Ok(bit) = usize::try_from(bit) else {
        return false;
    };
    let word = words.iter().rev().nth(bit / 64);
    let value = word.and_then(|hex| {
        let digit = |c: &u8| char::from(*c).to_digit(16).map(u64::from);
        hex.iter()
            .try_fold(0, |value: u64, c| Some(value << 4 | digit(c)?))
    });
    value.is_some_and(|value| value >> (bit % 64) & 1 != 0)
}
