// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The update record: one 512-byte sector, kept twice on the boot card, that thimsy-update, the start system
//! (thimsy-start) and U-Boot's boot script (linux/board/<family>/uboot/boot.cmd) share. It says what the next start does,
//! how often that may still be tried and what follows when the tries are used up (linux/docs/update.md, "The record").
//! Little-endian u32 words, so boot.cmd reads them with setexpr.l and writes them with mw.l:
//!
//! ```text
//! +0   magic   "THIM" (0x4d494854), +4 "UPD2" (0x32445055)
//! +8   go      0 the card's system; 1 the new kernel (boot_next) with the card's system; 2 the start system in the
//!              card's boot half
//! +12  tries   starts of that kind left; U-Boot takes one before each
//! +16  nonce   a random number; U-Boot hands it to the start system, which so knows its card
//! +20  else    go once the tries are used up, or cannot be counted: 0 or 2
//! +24  step    where the update is (Step), +28 result, +32 reason (Result, Reason: for the notice)
//! +36  attempts of writing the system, +40 good starts of the new one, +44 flags
//! +48  the first sector of the old boot half, +52 of the new one
//! +64  sizes in bytes, u64: system.bak (the old system), system.new, the new system, the new boot image
//! +96  their SHA-256s, 32 bytes each, in the same order
//! +224 the old version, +272 the new one (48 bytes each, NUL padded), +320 the language (8), +328 the kernel's boot_id
//!      when the update was prepared (40)
//! +504 CRC-32 of bytes 0 to 503, high byte first; +508 the same CRC, low byte first
//! ```
//!
//! The CRC is there in both byte orders because U-Boot's "crc32 ADDR LEN DEST" stores it in the one or the other, by its
//! configuration; boot.cmd takes the word that matches what its own command stored, and writes what its command stored
//! into both. A reader here takes either word in either order.
//!
//! Two copies, and the order they are written in, are what a power cut cannot spoil: first the copy that is not in use
//! (the reader takes A when it is good, else B), flushed and read back, then the other. So one good copy is on the card at
//! every moment, and what a start reads is the old record or the new one.

use thimsy_base::until_nul;

use crate::bytes::{get32, get64, put32, put64};
use crate::disk::Disk;
use crate::hash::{crc32, is_sha256_hex};

const MAGIC: &[u8; 8] = b"THIMUPD2";
pub const BYTES: usize = 512;
/// What the CRC covers.
const CRC_BYTES: usize = 504;
/// Copy A is the last sector before the uboot entry (8 MiB), copy B the last one of the 2 MiB before that: both in the
/// first loader's reserved area, far behind its end (22-uboot.sh keeps it clear), and not in one erase block of the card.
/// boot.cmd has them as 3fff and 2fff; linux/src/thimsy-update/tests/fixtures/trial.txt holds both sides to it.
pub const OFFSET_A: u64 = (8 << 20) - BYTES as u64;
pub const OFFSET_B: u64 = (6 << 20) - BYTES as u64;
/// Starts of the new system, and of the start system before it has begun, that U-Boot gives.
pub const TRIAL_BOOTS: u32 = 3;

const SIZES: usize = 64;
const SHAS: usize = 96;
/// Where each text is, and its bytes with the NUL.
const FROM: (usize, usize) = (224, 48);
const TO: (usize, usize) = (272, 48);
const LANGUAGE: (usize, usize) = (320, 8);
const BOOT_ID: (usize, usize) = (328, 40);

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Step {
    #[default]
    Idle,
    Ready,
    Writing,
    Trial,
    Restoring,
}

impl Step {
    pub const ALL: [Self; 5] = [
        Self::Idle,
        Self::Ready,
        Self::Writing,
        Self::Trial,
        Self::Restoring,
    ];

    pub fn name(self) -> &'static str {
        ["idle", "ready", "writing", "trial", "restoring"][self as usize]
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Ended {
    #[default]
    None,
    Installed,
    RolledBack,
    NotInstalled,
}

/// For the log; the notice only needs [`Ended`].
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Reason {
    #[default]
    None,
    /// Three starts of the new system without the menu.
    TrialFailed,
    /// system.new or system.bak is not what was prepared.
    FilesChanged,
    /// The start system did not come up.
    NeverStarted,
    /// Writing the new system failed five times.
    WriteFailed,
}

/// system.bak holds the old system.
pub const FLAG_BACKUP: u32 = 1 << 0;
/// system.new needs no block of the old system.
pub const FLAG_WHOLE: u32 = 1 << 1;
/// Without a backup: the new system had its second three starts.
pub const FLAG_RETRIED: u32 = 1 << 2;
/// Idle, and system.bak or system.new may still be on the games drive.
pub const FLAG_FILES_LEFT: u32 = 1 << 3;
/// The last way out wrote the new system once more after its starts had failed.
pub const FLAG_REWRITTEN: u32 = 1 << 4;

/// What was hashed: its size and its SHA-256, 64 hex digits or empty for none.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Sum {
    pub size: u64,
    pub sha: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Record {
    pub go: u32,
    pub tries: u32,
    pub nonce: u32,
    pub otherwise: u32,
    pub step: Step,
    pub ended: Ended,
    pub reason: Reason,
    pub attempts: u32,
    pub good: u32,
    pub flags: u32,
    /// LBAs.
    pub old_half: u32,
    pub new_half: u32,
    /// system.bak, the old system.
    pub backup: Sum,
    /// system.new, the file.
    pub new_file: Sum,
    /// The new system.
    pub root: Sum,
    /// The new boot half's image.
    pub boot: Sum,
    pub from_version: Vec<u8>,
    pub version: Vec<u8>,
    pub language: Vec<u8>,
    pub boot_id: Vec<u8>,
}

fn text(sector: &[u8], (at, bytes): (usize, usize)) -> Vec<u8> {
    until_nul(&sector[at..at + bytes])
        .iter()
        .map(|c| match c {
            0x20..0x7f => *c,
            _ => b'?',
        })
        .collect()
}

fn put_text(sector: &mut [u8], (at, bytes): (usize, usize), text: &[u8]) {
    let text = &text[..text.len().min(bytes - 1)];
    sector[at..at + text.len()].copy_from_slice(text);
}

fn sha(bytes: &[u8]) -> String {
    if bytes.iter().all(|b| *b == 0) {
        return String::new();
    }
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn put_sha(out: &mut [u8], hex: &str) {
    if !is_sha256_hex(hex.as_bytes()) {
        return;
    }
    let digit = |c: u8| if c <= b'9' { c - b'0' } else { c - b'a' + 10 };
    for (out, pair) in out.iter_mut().zip(hex.as_bytes().chunks_exact(2)) {
        *out = digit(pair[0]) << 4 | digit(pair[1]);
    }
}

impl Record {
    pub fn encode(&self) -> [u8; BYTES] {
        let mut s = [0; BYTES];
        s[..8].copy_from_slice(MAGIC);
        let words = [
            self.go,
            self.tries,
            self.nonce,
            self.otherwise,
            self.step as u32,
            self.ended as u32,
            self.reason as u32,
            self.attempts,
            self.good,
            self.flags,
            self.old_half,
            self.new_half,
        ];
        for (i, word) in words.into_iter().enumerate() {
            put32(&mut s, 8 + 4 * i, word);
        }
        let sums = [&self.backup, &self.new_file, &self.root, &self.boot];
        for (i, sum) in sums.into_iter().enumerate() {
            put64(&mut s, SIZES + 8 * i, sum.size);
            put_sha(&mut s[SHAS + 32 * i..][..32], &sum.sha);
        }
        put_text(&mut s, FROM, &self.from_version);
        put_text(&mut s, TO, &self.version);
        put_text(&mut s, LANGUAGE, &self.language);
        put_text(&mut s, BOOT_ID, &self.boot_id);
        let crc = crc32(&s[..CRC_BYTES]);
        put32(&mut s, CRC_BYTES, crc.swap_bytes());
        put32(&mut s, CRC_BYTES + 4, crc);
        s
    }

    /// None for a sector that is no record: no magic, a wrong CRC, an unknown go or step.
    pub fn decode(s: &[u8]) -> Option<Self> {
        if s.len() < BYTES || s[..8] != *MAGIC {
            return None;
        }
        let crc = crc32(&s[..CRC_BYTES]);
        let good = |at| [crc, crc.swap_bytes()].contains(&get32(s, at));
        if !good(CRC_BYTES) && !good(CRC_BYTES + 4) {
            return None;
        }
        let word = |i: usize| get32(s, 8 + 4 * i);
        let (go, otherwise) = (word(0), word(3));
        if go > 2 || !matches!(otherwise, 0 | 2) {
            return None;
        }
        let sum = |i: usize| Sum {
            size: get64(s, SIZES + 8 * i),
            sha: sha(&s[SHAS + 32 * i..][..32]),
        };
        Some(Self {
            go,
            tries: word(1),
            nonce: word(2),
            otherwise,
            step: *Step::ALL.get(word(4) as usize)?,
            ended: match word(5) {
                1 => Ended::Installed,
                2 => Ended::RolledBack,
                3 => Ended::NotInstalled,
                _ => Ended::None,
            },
            reason: match word(6) {
                1 => Reason::TrialFailed,
                2 => Reason::FilesChanged,
                3 => Reason::NeverStarted,
                4 => Reason::WriteFailed,
                _ => Reason::None,
            },
            attempts: word(7),
            good: word(8),
            flags: word(9),
            old_half: word(10),
            new_half: word(11),
            backup: sum(0),
            new_file: sum(1),
            root: sum(2),
            boot: sum(3),
            from_version: text(s, FROM),
            version: text(s, TO),
            language: text(s, LANGUAGE),
            boot_id: text(s, BOOT_ID),
        })
    }

    pub fn has(&self, flag: u32) -> bool {
        self.flags & flag != 0
    }

    /// The record for a step (linux/docs/update.md, "The steps"): go, tries and otherwise are set with it.
    pub fn enter(&mut self, step: Step) {
        self.step = step;
        (self.go, self.tries, self.otherwise) = match step {
            Step::Idle => (0, 0, 0),
            Step::Ready => (2, TRIAL_BOOTS, 0),
            Step::Trial => (1, TRIAL_BOOTS, 2),
            Step::Writing | Step::Restoring => (2, 0, 2),
        };
    }

    /// Writes both copies in the order above. An error when either could not be written or read back.
    pub fn write(&self, disk: &Disk) -> Result<(), String> {
        let mut have = [0; BYTES];
        disk.read(OFFSET_A, &mut have)?;
        let mut order = [OFFSET_A, OFFSET_B];
        if Self::decode(&have).is_some() {
            order.reverse();
        }
        let want = self.encode();
        for at in order {
            disk.write(at, &want)?;
            disk.flush()?;
            disk.read(at, &mut have)?;
            if have != want {
                return Err("the update record reads back different".into());
            }
        }
        Ok(())
    }
}

/// Both copies as the card has them.
#[derive(Clone, Debug)]
pub struct Pair {
    pub good_a: bool,
    pub good_b: bool,
    /// Both good and equal, byte for byte.
    pub same: bool,
    /// What a reader takes: A when good, else B, else an idle record.
    pub value: Record,
}

impl Pair {
    pub fn read(disk: &Disk) -> Result<Self, String> {
        let (mut a, mut b) = ([0; BYTES], [0; BYTES]);
        disk.read(OFFSET_A, &mut a)?;
        disk.read(OFFSET_B, &mut b)?;
        let [first, second] = [Record::decode(&a), Record::decode(&b)];
        Ok(Self {
            good_a: first.is_some(),
            good_b: second.is_some(),
            same: first.is_some() && second.is_some() && a == b,
            value: first.or(second).unwrap_or_default(),
        })
    }

    pub fn any(&self) -> bool {
        self.good_a || self.good_b
    }
}
