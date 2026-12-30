// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Text as C's functions read it: the command line, a listing's lines and a server's answers mean the same to this
//! program as to the one in C++ before it. All of it is bytes (rust/README.md).

use thimsy_base::until_nul;

/// C's isspace: Rust's own leaves out the vertical tab.
pub fn is_space(c: u8) -> bool {
    matches!(c, b' ' | b'\t'..=b'\r')
}

pub fn trim(text: &[u8]) -> &[u8] {
    let Some(start) = text.iter().position(|c| !is_space(*c)) else {
        return b"";
    };
    let end = text
        .iter()
        .rposition(|c| !is_space(*c))
        .map_or(start, |i| i + 1);
    &text[start..end]
}

/// Where `what` is in `text`, from `from` on.
pub fn find(text: &[u8], what: &[u8], from: usize) -> Option<usize> {
    let rest = text.get(from..)?;
    match what {
        [] => Some(from),
        // The common one, and in a long text the one that must be quick.
        [one] => rest.iter().position(|c| c == one).map(|i| from + i),
        [first, ..] => {
            let mut at = 0;
            loop {
                at += rest[at..].iter().position(|c| c == first)?;
                if rest[at..].starts_with(what) {
                    return Some(from + at);
                }
                at += 1;
            }
        }
    }
}

pub fn contains(text: &[u8], what: &[u8]) -> bool {
    find(text, what, 0).is_some()
}

/// Joins the parts into one text.
#[macro_export]
macro_rules! bytes {
    ($($part:expr),* $(,)?) => {{
        let mut all: Vec<u8> = Vec::new();
        $(all.extend_from_slice($part.as_ref());)*
        all
    }};
}

/// sscanf's reading: each call takes what one conversion or one character of a format takes.
pub struct Scan<'a>(&'a [u8]);

impl<'a> Scan<'a> {
    pub fn new(text: &'a [u8]) -> Self {
        Self(until_nul(text))
    }

    /// A blank in the format, or what a conversion passes over: any number of them.
    pub fn blanks(&mut self) {
        while let [c, rest @ ..] = self.0
            && is_space(*c)
        {
            self.0 = rest;
        }
    }

    /// %d, or with a width %4d.
    pub fn int(&mut self, width: usize) -> Option<i32> {
        self.blanks();
        let end = self.0.len().min(width);
        let field = &self.0[..end];
        let sign = usize::from(matches!(field, [b'+' | b'-', ..]));
        let digits = field[sign..]
            .iter()
            .take_while(|c| c.is_ascii_digit())
            .count();
        if digits == 0 {
            return None;
        }
        let (number, rest) = self.0.split_at(sign + digits);
        self.0 = rest;
        Some(to_int(number))
    }

    /// Any %d.
    pub fn number(&mut self) -> Option<i32> {
        self.int(usize::MAX)
    }

    pub fn literal(&mut self, c: u8) -> Option<()> {
        self.0 = self.0.strip_prefix(&[c])?;
        Some(())
    }

    /// %3s: up to `most` characters that are no blanks.
    pub fn word(&mut self, most: usize) -> Option<&'a [u8]> {
        self.blanks();
        let n = self
            .0
            .iter()
            .take(most)
            .take_while(|c| !is_space(**c))
            .count();
        let (word, rest) = self.0.split_at(n);
        self.0 = rest;
        (n > 0).then_some(word)
    }
}

/// C's atoi, for a text that is a number: one that is too large is cut as C's int cuts it.
pub fn to_int(number: &[u8]) -> i32 {
    thimsy_base::number::long(number).unwrap_or(0) as i32
}
