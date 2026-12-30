// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoLowMem.h: which device is a low-memory device (DECISIONS.md CU-BROWSER). Keep Running does not keep apps
//! there. MemTotal is read at run time from /proc/meminfo, never taken from device.json's ram_mb, which is a catalogue
//! figure.

use crate::trimmed;

/// Android's LOW_MEM_KB (mods/15-update-apps.sh): at or below it, low memory.
pub const LOW_MEM_KB: i64 = 1_300_000;

/// The number of meminfo's "NAME: 123 kB" line. None when the line is missing or its number does not parse whole. The
/// name must start a line, as the kernel writes it, and the first such line is the one that counts.
fn meminfo_kb(text: &[u8], name: &str) -> Option<i64> {
    let value = text
        .split(|c| *c == b'\n')
        .find_map(|line| line.strip_prefix(name.as_bytes())?.strip_prefix(b":"))?;
    let digits = trimmed(value.strip_suffix(b"kB")?, b" \t");
    if digits.is_empty() || !digits.iter().all(u8::is_ascii_digit) {
        return None;
    }
    // No device has more than this; a corrupt file.
    const MOST: i64 = 1 << 40;
    digits
        .iter()
        .try_fold(0, |n, c| (n <= MOST).then(|| n * 10 + i64::from(c - b'0')))
}

/// /proc/meminfo's MemTotal in kB.
pub fn mem_total_kb(text: &[u8]) -> Option<i64> {
    meminfo_kb(text, "MemTotal")
}

/// /proc/meminfo's MemAvailable in kB.
pub fn mem_available_kb(text: &[u8]) -> Option<i64> {
    meminfo_kb(text, "MemAvailable")
}

/// At or below the cutoff. A MemTotal that cannot be read counts as low: the safe side is one page, or no kept app.
pub fn low_memory(mem_total_kb: Option<i64>) -> bool {
    mem_total_kb.is_none_or(|kb| kb <= LOW_MEM_KB)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_mem_total() {
        assert_eq!(
            mem_total_kb(b"MemTotal:        1913408 kB\nMemFree: 1 kB\n"),
            Some(1_913_408)
        );
        assert_eq!(
            mem_total_kb(b"MemFree: 1 kB\nMemTotal:\t1300000 kB"),
            Some(1_300_000)
        );
        assert_eq!(
            mem_available_kb(b"MemTotal: 1 kB\nMemAvailable: 204800 kB\n"),
            Some(204_800)
        );
    }

    #[test]
    fn missing_or_bad_line() {
        for text in [
            "",
            "MemFree: 1 kB\n",
            "MemTotal: lots kB\n",
            "MemTotal: 1300000\n", // no unit
            "MemTotal: 1300000 MB\n",
            "MemTotal: -5 kB\n",
            " MemTotal: 1300000 kB\n", // not at a line's start
            "MemTotalExtra: 5 kB\n",
        ] {
            assert_eq!(mem_total_kb(text.as_bytes()), None, "{text:?}");
        }
        assert_eq!(mem_available_kb(b"MemTotal: 5 kB\n"), None);
    }

    #[test]
    fn cutoff() {
        assert_eq!(LOW_MEM_KB, 1_300_000);
        assert!(low_memory(Some(1_300_000))); // Android's cutoff itself is low (Fulguris there)
        assert!(!low_memory(Some(1_300_001)));
        assert!(low_memory(Some(1_024_000))); // the ARC-S
        assert!(!low_memory(Some(1_913_408))); // the ARC-D
        assert!(low_memory(None)); // unreadable: the safe side
    }
}
