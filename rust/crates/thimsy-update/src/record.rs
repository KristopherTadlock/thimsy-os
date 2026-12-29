// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The update record: one 512-byte sector on the boot card that the updater and the boot script
//! (board/<family>/uboot/boot.cmd) share, so U-Boot can count the new system's boots and fall back to the old one after
//! three that never reached Nano's first frame (linux/docs/update.md, "The record"). Little-endian u32 words, so
//! boot.cmd reads them with setexpr.l and writes them with mw.l:
//!
//! ```text
//! +0   magic   "THIM" (0x4d494854)
//! +4   magic   "UPDT" (0x54445055)
//! +8   state   0 none, 1 trial (boot the halves named *_next), 2 failed (U-Boot gave up)
//! +12  tries   boots of the new system left; U-Boot takes one before each
//! +16  format  1
//! +20  flags   bit 0: uboot_next holds a new U-Boot; bit 1: boot; bit 2: root
//! +24  check   state ^ tries ^ 0xa5a5a5a5 (what U-Boot can compute; a torn or stray sector fails)
//! +28  0
//! +32  version the update's version, NUL-padded (64 bytes; for the messages only)
//! +96  boot id the kernel's boot_id when the updater wrote the trial, NUL-padded (40 bytes), so a later start of the
//!              session in that same boot never mistakes it for a stale record
//! rest 0
//! ```
//!
//! No CRC: U-Boot changes state and tries in place and has no CRC it could store little-endian, so the check word guards
//! the two fields it writes, and the magic the rest.

use crate::bytes::{get32, put32};

const MAGIC: &[u8; 8] = b"THIMUPDT";
const CHECK_XOR: u32 = 0xa5a5_a5a5;
const FORMAT: u32 = 1;
pub const BYTES: usize = 512;

/// Where a text is, with room for its NUL.
struct Text(usize, usize);
const VERSION: Text = Text(32, 64);
const BOOT_ID: Text = Text(96, 40);

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u32)]
pub enum State {
    #[default]
    None = 0,
    Trial = 1,
    Failed = 2,
}

pub const FLAG_UBOOT: u32 = 1 << 0;
pub const FLAG_BOOT: u32 = 1 << 1;
pub const FLAG_ROOT: u32 = 1 << 2;

#[derive(Clone, Debug, Default)]
pub struct Record {
    pub state: State,
    pub tries: u32,
    pub flags: u32,
    pub version: Vec<u8>,
    pub boot_id: Vec<u8>,
}

impl Text {
    fn put(&self, sector: &mut [u8], text: &[u8]) {
        let n = text.len().min(self.1 - 1);
        sector[self.0..self.0 + n].copy_from_slice(&text[..n]);
    }

    fn get(&self, sector: &[u8]) -> Vec<u8> {
        sector[self.0..self.0 + self.1 - 1]
            .iter()
            .take_while(|c| **c != 0)
            .map(|c| if matches!(c, b' '..=b'~') { *c } else { b'?' })
            .collect()
    }
}

impl Record {
    pub fn encode(&self) -> [u8; BYTES] {
        let mut s = [0; BYTES];
        let state = self.state as u32;
        s[..8].copy_from_slice(MAGIC);
        put32(&mut s, 8, state);
        put32(&mut s, 12, self.tries);
        put32(&mut s, 16, FORMAT);
        put32(&mut s, 20, self.flags);
        put32(&mut s, 24, state ^ self.tries ^ CHECK_XOR);
        VERSION.put(&mut s, &self.version);
        BOOT_ID.put(&mut s, &self.boot_id);
        s
    }

    /// None for a sector that is not a record (no magic, a bad check word, an unknown format or state): the card then
    /// has no update pending, whatever the sector holds.
    pub fn decode(s: &[u8; BYTES]) -> Option<Self> {
        let (state, tries) = (get32(s, 8), get32(s, 12));
        if s[..8] != *MAGIC || get32(s, 24) != state ^ tries ^ CHECK_XOR || get32(s, 16) != FORMAT {
            return None;
        }
        Some(Self {
            state: match state {
                0 => State::None,
                1 => State::Trial,
                2 => State::Failed,
                _ => return None,
            },
            tries,
            flags: get32(s, 20),
            version: VERSION.get(s),
            boot_id: BOOT_ID.get(s),
        })
    }
}
