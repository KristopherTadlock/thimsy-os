// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The driver of a USB Wi-Fi stick (DECISIONS.md REFACTORING, "a USB Wi-Fi stick works when it is plugged in"). The
//! image runs no udev and no mdev, so nothing loads a module for a device that is plugged in; modules/wlan.rs does it
//! for Wi-Fi sticks, by these rules.
//!
//! A USB device can claim to be anything, so its word alone loads nothing: [`DRIVERS`] is the whole list of modules a
//! plugged-in device can bring in, and only a line of the kernel's own modules.alias that gives the device's id to one
//! of them does. The module is then loaded by its name from the list; no text the device sent is given to a program.

use thimsy_base::number::Pieces;

use crate::io::sys::glob_matches;

/// The USB Wi-Fi drivers, by module name: those the image has firmware for (the Wi-Fi components of the catalog's
/// usb-adapters pack, catalog/components.json) and those that need none. One a family's kernel does not build has no
/// line in its modules.alias, and one built in needs no loading. linux/tests/test_usb_wifi.py holds the list to the
/// catalog.
pub const DRIVERS: [&str; 26] = [
    // Atheros
    "ar5523",
    "ath9k_htc",
    "carl9170",
    // Broadcom
    "brcmfmac",
    // MediaTek
    "mt7601u",
    "mt76x0u",
    "mt76x2u",
    // Ralink (rt2500usb needs no firmware)
    "rt2500usb",
    "rt2800usb",
    "rt73usb",
    // Realtek (rtl8187 needs no firmware)
    "rtl8187",
    "rtl8192cu",
    "rtl8192du",
    "rtl8xxxu",
    "rtw88_8723du",
    "rtw88_8812au",
    "rtw88_8814au",
    "rtw88_8821au",
    "rtw88_8821cu",
    "rtw88_8822bu",
    "rtw88_8822cu",
    // Realtek, Wi-Fi 6 and 7 (CU-DRIVERS-3): their firmware is in the images whose kernel has them
    "rtw89_8851bu",
    "rtw89_8852au",
    "rtw89_8852bu",
    "rtw89_8852cu",
    "rtw89_8922au",
];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Alias {
    /// "usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin*"
    pub pattern: Vec<u8>,
    /// One of [`DRIVERS`]
    pub module: &'static str,
}

/// The lines of a modules.alias that give a USB id to one of [`DRIVERS`]; every other line is dropped.
pub fn parse_aliases(text: &[u8]) -> Vec<Alias> {
    let alias = |line: &[u8]| {
        let id = line.strip_prefix(b"alias ")?;
        let mut pieces = Pieces(Some(id).filter(|id| id.starts_with(b"usb:"))?);
        let pattern = pieces.word()?;
        let module = pieces.word()?;
        Some(Alias {
            pattern: pattern.into(),
            module: DRIVERS.iter().find(|d| d.as_bytes() == module)?,
        })
    };
    text.split(|c| *c == b'\n').filter_map(alias).collect()
}

/// What the kernel gives a USB interface as its MODALIAS: "usb:v", then letters, digits and ':' only.
pub fn is_usb_modalias(s: &[u8]) -> bool {
    let allowed = |c: &u8| c.is_ascii_alphanumeric() || *c == b':';
    s.starts_with(b"usb:v") && s.len() <= 128 && s.iter().all(allowed)
}

/// The drivers for an interface's modalias, each once, in modules.alias's order. Empty for one that is no Wi-Fi stick
/// of [`DRIVERS`].
pub fn drivers_for(aliases: &[Alias], modalias: &[u8]) -> Vec<&'static str> {
    let mut out = Vec::new();
    if is_usb_modalias(modalias) {
        for alias in aliases {
            if glob_matches(&alias.pattern, modalias) && !out.contains(&alias.module) {
                out.push(alias.module);
            }
        }
    }
    out
}
