// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What passes between thimsy-swap and the session's Swap module: the one line that each run ends with
//! (linux/docs/session.md has its form), and the free memory, which both read.

use thimsy_base::number;

use crate::is_space;

/// thimsy-swap's line. The sizes are bytes.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Report {
    pub ok: bool,
    /// "off", "memory" (compressed memory alone) or "card" (there is a file too)
    pub state: Vec<u8>,
    /// Old pages can go to a card.
    pub backing: bool,
    /// the swap area's
    pub size: i64,
    /// what the area has of the file
    pub file: i64,
    /// the file's blocks with a page
    pub used: i64,
    /// all that is swapped, on the card or not
    pub stored: i64,
    /// the memory that the compressed part takes
    pub mem: i64,
    /// written to the card by this run
    pub wrote: i64,
    /// Why it failed, why the card is not used, or what ended the writing. Often empty.
    pub why: Vec<u8>,
}

impl Report {
    /// With its line end.
    pub fn line(&self) -> Vec<u8> {
        let word = if self.ok { "ok" } else { "error" };
        let mut line = format!("{word} state=").into_bytes();
        line.extend(&self.state);
        line.extend(format!(" backing={}", u8::from(self.backing)).bytes());
        for (name, bytes) in [
            ("size", self.size),
            ("file", self.file),
            ("used", self.used),
            ("stored", self.stored),
            ("mem", self.mem),
            ("wrote", self.wrote),
        ] {
            line.extend(format!(" {name}={bytes}").bytes());
        }
        if !self.why.is_empty() {
            line.extend(b" why=");
            line.extend(&self.why);
        }
        line.push(b'\n');
        line
    }

    /// None when it is no such line.
    pub fn parse(line: &[u8]) -> Option<Self> {
        let (first, mut rest) = next_word(line)?;
        let mut report = Self {
            ok: match first {
                b"ok" => true,
                b"error" => false,
                _ => return None,
            },
            ..Self::default()
        };
        while let Some((word, after)) = next_word(rest) {
            let equals = word.iter().position(|c| *c == b'=')?;
            let value = &word[equals + 1..];
            let bytes = number::leading_long(value);
            match &word[..equals] {
                b"why" => {
                    let line = after.split(|c| *c == b'\n').next()?;
                    report.why = [value, line].concat();
                    break;
                }
                b"state" => report.state = value.to_vec(),
                b"backing" => report.backing = bytes == 1,
                b"size" => report.size = bytes,
                b"file" => report.file = bytes,
                b"used" => report.used = bytes,
                b"stored" => report.stored = bytes,
                b"mem" => report.mem = bytes,
                b"wrote" => report.wrote = bytes,
                _ => {}
            }
            rest = after;
        }
        (!report.state.is_empty()).then_some(report)
    }
}

/// The first word of a text, and what follows it.
fn next_word(text: &[u8]) -> Option<(&[u8], &[u8])> {
    let text = &text[text.iter().position(|c| !is_space(c))?..];
    Some(text.split_at(text.iter().position(is_space).unwrap_or(text.len())))
}

/// The bytes of /proc/meminfo's line NAME, which has them in kB.
pub fn meminfo(text: &[u8], name: &str) -> Option<i64> {
    let mut lines = text.split(|c| *c == b'\n');
    let value = lines.find_map(|line| line.strip_prefix(name.as_bytes())?.strip_prefix(b":"))?;
    Some(number::leading_long(value).saturating_mul(1024))
}
