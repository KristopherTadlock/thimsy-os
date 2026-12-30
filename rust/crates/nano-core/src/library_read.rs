// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Whether the game library is known yet (nano/NanoLibraryRead.h). A scan that started before the drives of this start
//! were mounted reads their folders as empty, so its result does not say that there are no games: the library is known
//! after the first scan that started with the drives in.

/// How often the drives are looked at while they are missing.
const LOOK_MS: i64 = 2000;

#[derive(Debug, Default)]
pub struct LibraryRead {
    known: bool,
    drives_in: bool,
    next_look_ms: i64,
}

impl LibraryRead {
    pub fn scan_started(&mut self, drives_in: bool) {
        self.drives_in = drives_in;
    }

    /// A scan's result was taken in. `again`: another scan was asked for meanwhile, so parts of this one may have been
    /// dropped. True when the library is known from here on.
    pub fn result_in(&mut self, again: bool) -> bool {
        if self.known || !self.drives_in || again {
            return false;
        }
        self.known = true;
        true
    }

    /// Whether to see now if the drives came in after the last scan had started, and to scan again then.
    pub fn look_due(&mut self, now_ms: i64) -> bool {
        if self.known || now_ms < self.next_look_ms {
            return false;
        }
        self.next_look_ms = now_ms.saturating_add(LOOK_MS);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn known_after_a_whole_scan_with_the_drives_in() {
        let mut read = LibraryRead::default();
        assert!(!read.result_in(false));
        assert!(read.look_due(5) && !read.look_due(2004) && read.look_due(2005));
        read.scan_started(true);
        assert!(!read.result_in(true));
        assert!(read.result_in(false) && !read.result_in(false));
        assert!(!read.look_due(i64::MAX));
    }
}
