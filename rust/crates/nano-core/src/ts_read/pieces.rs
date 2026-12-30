// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Puts the packets of one stream together to its PES: a picture, or some frames of sound (nanots::TsPes).

/// One that is over.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Piece {
    pub bytes: Vec<u8>,
    /// Packets are missing behind it.
    pub cut: bool,
}
crate::wire_struct!(Piece { bytes, cut });

#[derive(Debug, Default)]
pub struct Pieces {
    bytes: Vec<u8>,
    started: bool,
    cc: Option<u8>,
}

impl Pieces {
    /// The piece that ends before this packet. With `cut_at_gap` a missing packet ends it too, and `cut` is true then;
    /// what follows is left out up to the next PES. One of more than `most` bytes is no PES: it is left out.
    pub fn feed(
        &mut self,
        start: bool,
        cc: u8,
        payload: &[u8],
        most: usize,
        cut_at_gap: bool,
    ) -> Option<Piece> {
        let mut over = None;
        if let Some(last) = self.cc {
            // A packet may be sent twice.
            if cc == last && self.started && self.bytes.ends_with(payload) {
                return None;
            }
            if cut_at_gap && cc != (last + 1) & 0x0f {
                over = self.end(true);
            }
        }
        self.cc = Some(cc & 0x0f);
        if start {
            // Nothing is left here where a gap has ended it.
            over = self.end(false).or(over);
            self.started = true;
        }
        if !self.started {
            return over;
        }
        if self.bytes.len() + payload.len() > most {
            self.clear();
            return over;
        }
        self.bytes.extend_from_slice(payload);
        over
    }

    pub fn end(&mut self, cut: bool) -> Option<Piece> {
        let whole = self.started && !self.bytes.is_empty();
        let bytes = whole.then(|| {
            // The next one is about as long.
            let next = Vec::with_capacity(self.bytes.len());
            std::mem::replace(&mut self.bytes, next)
        });
        self.clear();
        bytes.map(|bytes| Piece { bytes, cut })
    }

    /// What has come of the one that goes on.
    pub fn bytes(&self) -> &[u8] {
        &self.bytes
    }

    fn clear(&mut self) {
        self.bytes.clear();
        self.started = false;
    }
}
