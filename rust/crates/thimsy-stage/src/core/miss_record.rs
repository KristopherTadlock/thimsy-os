// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The record kept when the plane hook does not reach a game (docs/linux/overlay.md 4.5).
//!
//! Key: persist.thimsy.overlay.miss.<id>, one per game:
//!   a port:      port.<script's name>.<hash>       (its launch script)
//!   any other:   <definition>.<rom's name>.<hash>  (the definition plus the ROM)
//!                <definition>                       (a launch with no ROM)
//! Names keep [A-Za-z0-9_-] (anything else becomes '_') and at most 40 characters; <hash> is the FNV-1a 32-bit hash of the
//! whole path in 8 hex digits, so two ROMs of one name in different folders get different keys. Store keys allow
//! [A-Za-z0-9_.:@-], so the key is always valid. Value: "<YYYY-MM-DD> <reason>", at most 91 bytes (the store's limit),
//! printable ASCII.
//!
//! Informational only (OA-69 Q9): Game Settings shows "Nano menu: not available (reason)", and the next launch tries again.
//! The core emits the record (Act::Miss: the key and the reason) when the overlay reports the hook's `path none`, and the
//! shell logs it with miss_value(today, reason). Writing it to the store, the first-frame timeout and the Game Settings row
//! are STAGE-2's (OV-O5-miss), which owns the rule for when a record is kept or cleared.

use thimsy_base::config::MAX_VALUE_LENGTH;

use super::launch_info::{LaunchInfo, base_name};

/// The keys' root, without the '.' that follows it: the settings inventory (tools/nano-tree's prefs scan) reads a literal
/// ending in '.' as a prefix that needs a key family, and these keys are the stage's alone (prefs.d/stage-core.json).
const MISS_KEY_ROOT: &str = "persist.thimsy.overlay.miss";

pub fn fnv1a32(text: &[u8]) -> u32 {
    text.iter().fold(2166136261, |hash, byte| {
        (hash ^ u32::from(*byte)).wrapping_mul(16777619)
    })
}

/// [A-Za-z0-9_-] kept, anything else '_', cut to 40 characters; "x" when empty.
pub fn key_slug(text: &[u8]) -> String {
    let keep = |c: &u8| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-');
    if text.is_empty() {
        return "x".into();
    }
    text.iter()
        .take(40)
        .map(|c| if keep(c) { char::from(*c) } else { '_' })
        .collect()
}

/// The full key for a launch; None when the launch names no definition.
pub fn miss_key(launch: &LaunchInfo) -> Option<String> {
    let named = |what: &str, path: &[u8]| {
        let name = key_slug(base_name(path));
        format!("{MISS_KEY_ROOT}.{what}.{name}.{:08x}", fnv1a32(path))
    };
    if launch.definition.is_empty() {
        return None;
    }
    if launch.port() && !launch.script().is_empty() {
        return Some(named("port", launch.script()));
    }
    let definition = key_slug(&launch.definition);
    Some(if launch.rom.is_empty() {
        format!("{MISS_KEY_ROOT}.{definition}")
    } else {
        named(&definition, &launch.rom)
    })
}

/// The value: date ("2026-12-08") and reason, cut to the store's 91 bytes.
pub fn miss_value(date: &str, reason: &str) -> String {
    let space = if reason.is_empty() { "" } else { " " };
    format!("{date}{space}{reason}")
        .bytes()
        .take(MAX_VALUE_LENGTH)
        .map(|c| {
            if matches!(c, b' '..=b'~') {
                char::from(c)
            } else {
                '?'
            }
        })
        .collect()
}
