// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Parses one kernel uevent message, as read from a NETLINK_KOBJECT_UEVENT socket:
//! "ACTION@DEVPATH\0KEY=VALUE\0KEY=VALUE\0...". udev's own messages on the same socket ("libudev" magic) are
//! refused.

use std::collections::BTreeMap;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Uevent {
    /// add, remove, change, move, online, offline, bind, unbind
    pub action: Vec<u8>,
    /// /devices/... (without /sys)
    pub devpath: Vec<u8>,
    /// MAJOR and MINOR, None if there is none
    pub major: Option<i32>,
    pub minor: Option<i32>,
    /// SEQNUM, 0 if there is none
    pub seqnum: u64,
    /// Every KEY=VALUE, the ones above included
    pub env: BTreeMap<Vec<u8>, Vec<u8>>,
}

impl Uevent {
    /// The value of an environment key; empty when there is none.
    pub fn get(&self, key: &str) -> &[u8] {
        self.env.get(key.as_bytes()).map_or(b"", Vec::as_slice)
    }
}

/// Digits alone, up to `max`.
fn number(text: &[u8], max: u64) -> Option<u64> {
    if text.is_empty() || text.len() > 20 {
        return None;
    }
    let mut value = 0u64;
    for &c in text {
        if !c.is_ascii_digit() {
            return None;
        }
        value = value.checked_mul(10)?.checked_add(u64::from(c - b'0'))?;
    }
    (value <= max).then_some(value)
}

/// Reads one message. An error is a text for a log, with the message's own bytes in it where it quotes them.
pub fn parse(message: &[u8]) -> Result<Uevent, Vec<u8>> {
    if message.is_empty() {
        return Err("empty message".into());
    }
    if message.starts_with(b"libudev\0") {
        return Err("a libudev message, not the kernel's".into());
    }
    // A missing final NUL is tolerated, and an empty field says nothing.
    let mut fields = message.split(|&c| c == 0).filter(|f| !f.is_empty());
    let header = fields.next().ok_or(*b"empty message")?;
    let at = header
        .iter()
        .position(|&c| c == b'@')
        .ok_or(*b"no ACTION@DEVPATH header")?;
    let mut event = Uevent {
        action: header[..at].to_vec(),
        devpath: header[at + 1..].to_vec(),
        ..Uevent::default()
    };
    if event.action.is_empty() || event.devpath.is_empty() {
        return Err("empty action or devpath in header".into());
    }
    for field in fields {
        match field.iter().position(|&c| c == b'=') {
            None | Some(0) => return Err([b"field without KEY=: ", field].concat()),
            Some(eq) => event
                .env
                .insert(field[..eq].to_vec(), field[eq + 1..].to_vec()),
        };
    }
    let env = &event.env;
    let value = |key: &str| env.get(key.as_bytes());
    if value("ACTION").is_some_and(|v| *v != event.action) {
        return Err("ACTION disagrees with header".into());
    }
    if value("DEVPATH").is_some_and(|v| *v != event.devpath) {
        return Err("DEVPATH disagrees with header".into());
    }
    let device_number = |key: &str| match value(key) {
        None => Ok(None),
        Some(v) => number(v, i32::MAX as u64)
            .map(|n| Some(n as i32))
            .ok_or(format!("bad {key}").into_bytes()),
    };
    event.major = device_number("MAJOR")?;
    event.minor = device_number("MINOR")?;
    if let Some(v) = value("SEQNUM") {
        event.seqnum = number(v, u64::MAX).ok_or(*b"bad SEQNUM")?;
    }
    Ok(event)
}
