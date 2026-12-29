// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power supplies, read from <root>/sys/class/power_supply (root is empty on a device, a test tree otherwise). The
//! rules thimsy-session's Battery module follows, written again here (a program of its own): a supply whose scope is
//! Device (a pad's battery) is not the console's; the battery is the first present supply of type Battery by name; its
//! level is capacity, else charge_now / charge_full, else energy_now / energy_full; outside power is any other supply
//! online (1, or 2 for USB PD on some drivers), or, where no such supply says, the battery's status Charging or Full.
//! Read again in full each time, so a battery whose driver loads after the start is found (Thimsy's "?" fix on
//! Android).

use std::fs::File;
use std::io::{BufRead, BufReader};
use std::os::unix::ffi::OsStringExt;

use thimsy_base::{number, path as as_path};

use super::charge::Reading;

fn trimmed(text: &[u8]) -> &[u8] {
    let blank = |c: &u8| matches!(c, b' ' | b'\t' | b'\r' | b'\n');
    let start = text.iter().position(|c| !blank(c)).unwrap_or(text.len());
    let end = text
        .iter()
        .rposition(|c| !blank(c))
        .map_or(start, |n| n + 1);
    &text[start..end]
}

/// One supply's folder.
struct Supply(Vec<u8>);

impl Supply {
    /// An attribute's first line; None when it is not there, is empty or cannot be read.
    fn line(&self, attribute: &str) -> Option<Vec<u8>> {
        let file = File::open(as_path(&[&self.0, attribute.as_bytes()].concat())).ok()?;
        let mut line = vec![];
        // After an error, what came before it counts.
        let _ = BufReader::new(file).read_until(b'\n', &mut line);
        (!line.is_empty()).then(|| trimmed(&line).to_vec())
    }

    fn number(&self, attribute: &str) -> Option<i64> {
        number::exact(&self.line(attribute)?)
    }

    /// now / full of two attributes, in percent.
    fn ratio(&self, now: &str, full: &str) -> Option<u8> {
        let now = self.number(now)?;
        let full = self.number(full).filter(|full| *full > 0)?;
        Some(as_percent(i128::from(now) * 100 / i128::from(full)))
    }
}

fn as_percent(value: i128) -> u8 {
    value.clamp(0, 100) as u8
}

pub fn read_supply(root: &[u8]) -> Reading {
    let mut reading = Reading::default();
    let mut charger_told = false;
    let base = [root, b"/sys/class/power_supply"].concat();
    let mut names: Vec<_> = std::fs::read_dir(as_path(&base))
        .into_iter()
        .flatten()
        .flatten()
        .map(|entry| entry.file_name().into_vec())
        .collect();
    names.sort();
    for name in names {
        let supply = Supply([&base, &b"/"[..], &name, b"/"].concat());
        let kind = supply.line("type").unwrap_or_default();
        if supply.line("scope").is_some_and(|scope| scope == b"Device") {
            continue;
        }
        if kind == b"Battery" {
            // The first by name
            if supply.number("present") == Some(0) || reading.battery_found {
                continue;
            }
            reading.battery_found = true;
            reading.percent = supply
                .number("capacity")
                .map(|n| as_percent(n.into()))
                .or_else(|| supply.ratio("charge_now", "charge_full"))
                .or_else(|| supply.ratio("energy_now", "energy_full"));
            reading.status = supply.line("status").unwrap_or_default();
        } else if !kind.is_empty()
            && let Some(online) = supply.number("online")
        {
            charger_told = true;
            reading.online |= online != 0;
        }
    }
    // The battery's word only where no charger gives one: RK817's driver tells of a pulled charger first and reads the
    // battery's new status after it, with no second event.
    if !charger_told && matches!(&reading.status[..], b"Charging" | b"Full") {
        reading.online = true;
    }
    reading
}
