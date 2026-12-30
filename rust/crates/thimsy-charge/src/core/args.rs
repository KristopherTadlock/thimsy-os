// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The command line and the exit codes. thimsy-session's Charge module starts the program with the device's facts and
//! reads the exit code (modules/charge.rs, which writes the codes again).
//!
//!   thimsy-charge [--rotation 0|90|180|270] [--power-key NAME] [--card /dev/dri/cardN]
//!                 [--screen-ms N] [--hold-ms N] [--unplug-ms N] [--poll-ms N] [--suspend]
//!
//! THIMSY_ROOT (the session passes it under --root) prefixes every path it opens.

use thimsy_base::{number, show};

use super::Ms;
use super::charge::ChargeConfig;

/// Power held: the normal boot goes on
pub const EXIT_BOOT: u8 = 0;
/// No panel or no power key: the session boots on
pub const EXIT_ERROR: u8 = 1;
pub const EXIT_USAGE: u8 = 2;
/// The charger stayed out: power off
pub const EXIT_POWER_OFF: u8 = 3;

#[derive(Clone, Debug, Default)]
pub struct Args {
    pub config: ChargeConfig,
    pub rotation: i32,
    /// The power key's input name (device.json power.key.match.name); empty: any KEY_POWER
    pub power_key: Vec<u8>,
    /// Empty: the first DRM card with a connected panel
    pub card: Vec<u8>,
}

/// A whole decimal number from `least` to `most`.
fn whole(text: &[u8], least: i64, most: i64) -> Option<i64> {
    if matches!(text.first(), None | Some(b'-' | b'+')) {
        return None;
    }
    number::long(text).filter(|n| (least..=most).contains(n))
}

/// Reads the arguments after the program's name. An error for an unknown option, a missing value, or a value out of
/// range.
pub fn parse(args: impl IntoIterator<Item = Vec<u8>>) -> Result<Args, String> {
    let mut parsed = Args::default();
    let mut args = args.into_iter();
    while let Some(option) = args.next() {
        let name = show(&option);
        let mut value = || args.next().ok_or_else(|| format!("{name} needs a value"));
        // 100 ms to a day: enough for any test or device, and no overflow in the deadlines.
        let ms = |text: Vec<u8>| -> Result<Ms, String> {
            whole(&text, 100, 86_400_000).ok_or_else(|| {
                let text = show(&text);
                format!("{name} must be a number of ms from 100 to 86400000, not '{text}'")
            })
        };
        match &option[..] {
            b"--suspend" => parsed.config.suspend = true,
            b"--rotation" => {
                let text = value()?;
                parsed.rotation = whole(&text, 0, 270)
                    .filter(|degrees| degrees % 90 == 0)
                    .ok_or_else(|| {
                        let text = show(&text);
                        format!("--rotation must be 0, 90, 180 or 270, not '{text}'")
                    })? as i32;
            }
            b"--power-key" => parsed.power_key = value()?,
            b"--card" => parsed.card = value()?,
            b"--screen-ms" => parsed.config.screen_on = ms(value()?)?,
            b"--hold-ms" => parsed.config.hold = ms(value()?)?,
            b"--unplug-ms" => parsed.config.unplug = ms(value()?)?,
            b"--poll-ms" => parsed.config.poll = ms(value()?)?,
            _ => return Err(format!("unknown option '{name}'")),
        }
    }
    Ok(parsed)
}
