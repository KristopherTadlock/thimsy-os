// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A theme's variables, `${name}`, and what one load of a theme may take.

use std::borrow::Cow;
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};

/// A theme is refused once it needs more than this (nano/NanoEsdeTheme.h has the same numbers and why).
pub const MAX_FILES: usize = 512;
pub const MAX_BYTES: usize = 16 << 20;
pub const MAX_VALUE: usize = 64 << 10;
pub const MAX_EXPANDED: usize = 16 << 20;
pub const MAX_VALUES: usize = 200000;

/// What a `${system.*}` variable that does not apply stands for: a property that holds it is left out.
pub const DOES_NOT_APPLY: u8 = b'\x08';

/// What one load read, for the log and for sizing the limits.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Stats {
    /// Theme files read; an include counts each time.
    pub files: usize,
    /// Their size together.
    pub bytes: usize,
    /// Variables there are at the end.
    pub vars: usize,
    /// The longest text that came out of putting variables in.
    pub longest_value: usize,
    /// Bytes that variables put in, all together.
    pub expanded: usize,
    /// Variables, elements and properties read, each time one is.
    pub values: usize,
}
crate::wire_struct!(Stats {
    files,
    bytes,
    vars,
    longest_value,
    expanded,
    values
});

/// Why a load ends early.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Stop {
    /// The caller does not want it any more.
    Cancelled,
    /// The theme needs more than it may, and of what.
    Limit(&'static str),
}

/// What one load has taken so far.
pub struct Budget<'a> {
    pub stats: Stats,
    cancelled: &'a AtomicBool,
}

impl<'a> Budget<'a> {
    pub fn new(cancelled: &'a AtomicBool) -> Self {
        let stats = Stats::default();
        Self { stats, cancelled }
    }

    pub fn go_on(&self) -> Result<(), Stop> {
        if self.cancelled.load(Ordering::Relaxed) {
            return Err(Stop::Cancelled);
        }
        Ok(())
    }

    /// One more value is read. This is what ends a file that repeats itself through long lists of names, and a cancel
    /// in the middle of a large file.
    pub fn value(&mut self) -> Result<(), Stop> {
        self.go_on()?;
        self.stats.values += 1;
        if self.stats.values > MAX_VALUES {
            return Err(Stop::Limit("more than 200000 values"));
        }
        Ok(())
    }

    /// One more file of this size is read.
    pub fn file(&mut self, size: u64) -> Result<(), Stop> {
        if self.stats.files + 1 > MAX_FILES {
            return Err(Stop::Limit("more than 512 theme files"));
        }
        let bytes = size.saturating_add(self.stats.bytes as u64);
        if bytes > MAX_BYTES as u64 {
            return Err(Stop::Limit("theme files over 16 MB"));
        }
        self.stats.files += 1;
        self.stats.bytes = bytes as usize;
        Ok(())
    }
}

pub type Variables = HashMap<Vec<u8>, Vec<u8>>;

/// What becomes of `${system.*}`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum System {
    /// The variable's value, as of any other.
    Resolved,
    /// It stays: one layout is read for all systems, and paths get the system's names when they are drawn.
    Kept,
}

/// `text` with the variables' values in it, and with those in the values, a few levels deep. An unknown one is nothing.
///
/// Nano has no ES-DE collections, so `${system.X.noCollections}` is `${system.X}`, and `.autoCollections` and
/// `.customCollections` do not apply.
pub fn put_in<'t>(
    text: &'t [u8],
    variables: &Variables,
    system: System,
    budget: &mut Budget,
) -> Result<Cow<'t, [u8]>, Stop> {
    if text.len() > MAX_VALUE {
        return Err(Stop::Limit("a value over 64 KB"));
    }
    if find(text, b"${").is_none() {
        return Ok(Cow::Borrowed(text));
    }
    let mut text = Cow::Borrowed(text);
    for _ in 0..8 {
        let (next, any) = put_in_once(&text, variables, system, budget)?;
        text = Cow::Owned(next);
        if !any {
            break;
        }
    }
    budget.stats.longest_value = budget.stats.longest_value.max(text.len());
    Ok(text)
}

/// The text after one look at it from the left, and whether a variable went in.
fn put_in_once(
    text: &[u8],
    variables: &Variables,
    system: System,
    budget: &mut Budget,
) -> Result<(Vec<u8>, bool), Stop> {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    let mut any = false;
    while let Some(start) = find(rest, b"${") {
        let Some(size) = rest[start..].iter().position(|&c| c == b'}') else {
            break;
        };
        let name = &rest[start + 2..start + size];
        out.extend_from_slice(&rest[..start]);
        rest = &rest[start + size + 1..];

        let of_system = name.starts_with(b"system.");
        let mut name = name;
        let value: &[u8] = if of_system
            && (name.ends_with(b".autoCollections") || name.ends_with(b".customCollections"))
        {
            &[DOES_NOT_APPLY]
        } else {
            if of_system {
                name = name.strip_suffix(b".noCollections").unwrap_or(name);
                if system == System::Kept {
                    out.extend([b"${", name, b"}"].concat());
                    continue;
                }
            }
            variables.get(name).map_or(b"", Vec::as_slice)
        };
        if out.len() + value.len() + rest.len() > MAX_VALUE {
            return Err(Stop::Limit("a substituted value over 64 KB"));
        }
        budget.stats.expanded += value.len();
        if budget.stats.expanded > MAX_EXPANDED {
            return Err(Stop::Limit("variable substitution over 16 MB"));
        }
        out.extend_from_slice(value);
        any = true;
    }
    out.extend_from_slice(rest);
    Ok((out, any))
}

fn find(text: &[u8], what: &[u8]) -> Option<usize> {
    text.windows(what.len()).position(|part| part == what)
}
