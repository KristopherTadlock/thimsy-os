// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The tables: which streams there are.

use super::packet::Packet;

/// A 12-bit length and a 13-bit PID, as the tables have them; 0 where the bytes are not there.
pub fn length12(bytes: &[u8], at: usize) -> usize {
    usize::from(number16(bytes, at) & 0x0fff)
}
pub fn pid_at(bytes: &[u8], at: usize) -> i32 {
    i32::from(number16(bytes, at) & 0x1fff)
}
pub fn number16(bytes: &[u8], at: usize) -> u16 {
    let two = bytes.get(at..).and_then(|b| b.first_chunk());
    u16::from_be_bytes(two.copied().unwrap_or_default())
}

/// Puts a section together from the packets it is in.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Sections {
    pub bytes: Vec<u8>,
    /// Of the whole section, its head included; below 0 while that is not known.
    pub length: i32,
}
crate::wire_struct!(Sections { bytes, length });

impl Sections {
    pub fn new() -> Self {
        Self {
            bytes: Vec::new(),
            length: -1,
        }
    }

    /// The section that is whole with this packet's payload. `start`: one begins in it, where its first byte points.
    pub fn feed(&mut self, payload: &[u8], start: bool) -> Option<Vec<u8>> {
        let mut part = payload;
        if start {
            let (&pointer, behind) = payload.split_first()?;
            // What stands before belongs to the last section, which is not waited for.
            part = behind.get(pointer.into()..).unwrap_or_default();
            *self = Self::new();
        } else if self.bytes.is_empty() {
            return None;
        }
        self.bytes.extend_from_slice(part);
        if self.length < 0 && self.bytes.len() >= 3 {
            self.length = length12(&self.bytes, 1) as i32 + 3;
        }
        let length = usize::try_from(self.length).ok()?;
        if self.bytes.len() < length {
            return None;
        }
        let mut section = std::mem::replace(self, Self::new()).bytes;
        section.truncate(length);
        Some(section)
    }
}

pub fn crc(section: &[u8]) -> u32 {
    section.iter().fold(!0, |crc, &byte| {
        (0..8).fold(crc ^ u32::from(byte) << 24, |crc, _| {
            crc << 1 ^ if crc >> 31 != 0 { 0x04c1_1db7 } else { 0 }
        })
    })
}

/// Whether a section arrived whole: the CRC over all of it, its own CRC included, is 0.
pub fn is_intact(section: &[u8]) -> bool {
    crc(section) == 0
}

/// Where a section's content ends: before its CRC, and not behind what is there.
pub fn content_end(section: &[u8]) -> usize {
    (3 + length12(section, 1))
        .saturating_sub(4)
        .min(section.len())
}

/// Whether it is the table with this number, and in force.
pub fn is_table(section: &[u8], number: u8, least: usize) -> bool {
    section.len() >= least && section[0] == number && section[5] & 1 != 0
}

/// The PIDs of the programs' tables (PMT) that a PAT section lists, in its order.
pub fn pat_programs(section: &[u8]) -> Vec<i32> {
    if !is_table(section, 0x00, 8) {
        return Vec::new();
    }
    let content = &section[..content_end(section)];
    let entries = content.get(8..).unwrap_or_default().as_chunks::<4>().0;
    // Number 0 is the network's.
    let programs = entries.iter().filter(|e| number16(*e, 0) != 0);
    programs.map(|e| pid_at(e, 2)).collect()
}

/// What stands in the descriptors of `bytes`: the tag and the body of each. One that is cut off ends it.
pub fn descriptors(mut bytes: &[u8]) -> impl Iterator<Item = (u8, &[u8])> {
    std::iter::from_fn(move || {
        let (&[tag, length], rest) = bytes.split_first_chunk()?;
        let (body, rest) = rest.split_at_checked(length.into())?;
        bytes = rest;
        Some((tag, body))
    })
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Stream {
    pub pid: i32,
    /// As in the PMT; AC-3 is 0x81 however the PMT says it.
    pub kind: i32,
    /// "eng", or empty.
    pub language: Vec<u8>,
}
crate::wire_struct!(Stream {
    pid,
    kind,
    language
});

impl Default for Stream {
    fn default() -> Self {
        Self {
            pid: -1,
            kind: 0,
            language: Vec::new(),
        }
    }
}

const AC3: i32 = 0x81;
const AAC: i32 = 0x0f;
/// MPEG-1 and MPEG-2, H.264, HEVC.
pub const PICTURES: [i32; 4] = [0x01, 0x02, 0x1b, 0x24];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Program {
    pub number: i32,
    pub pcr_pid: i32,
    /// The first one.
    pub video: Stream,
    /// AC-3 and AAC: what NanoTsDemux decodes.
    pub audio: Vec<Stream>,
}
crate::wire_struct!(Program {
    number,
    pcr_pid,
    video,
    audio
});

impl Default for Program {
    fn default() -> Self {
        Self {
            number: -1,
            pcr_pid: -1,
            video: Stream::default(),
            audio: Vec::new(),
        }
    }
}

/// One stream's entry in a PMT.
pub struct Entry<'a> {
    pub kind: i32,
    pub pid: i32,
    pub descriptors: &'a [u8],
}

/// The streams of a PMT section, whose content is `content`. `strict`: one whose descriptors are cut off ends the list,
/// else it has what is there of them.
pub fn entries(content: &[u8], strict: bool) -> impl Iterator<Item = Entry<'_>> {
    let mut rest = content
        .get(12 + length12(content, 10)..)
        .unwrap_or_default();
    std::iter::from_fn(move || {
        let (head, behind) = rest.split_first_chunk::<5>()?;
        let length = length12(head, 3);
        if strict && length > behind.len() {
            return None;
        }
        let (descriptors, next) = behind.split_at(length.min(behind.len()));
        rest = next;
        Some(Entry {
            kind: head[0].into(),
            pid: pid_at(head, 1),
            descriptors,
        })
    })
}

fn stream_of(entry: &Entry) -> Stream {
    let mut stream = Stream {
        pid: entry.pid,
        kind: entry.kind,
        language: Vec::new(),
    };
    for (tag, body) in descriptors(entry.descriptors) {
        match tag {
            // ISO_639_language
            0x0a => {
                if let Some(code) = body.get(..3).filter(|c| c.iter().all(|&c| is_letter(c))) {
                    stream.language = code.to_vec();
                }
            }
            // DVB: AC-3, E-AC-3
            0x6a | 0x7a => stream.kind = AC3,
            _ => {}
        }
    }
    stream
}

/// Whether the byte with the bit of a small letter is one.
pub fn is_letter(c: u8) -> bool {
    (c | 0x20).is_ascii_lowercase()
}

/// A PMT section. None when it is none or names nothing to play.
pub fn program(section: &[u8]) -> Option<Program> {
    if !is_table(section, 0x02, 12) {
        return None;
    }
    let mut program = Program {
        number: number16(section, 3).into(),
        pcr_pid: pid_at(section, 8),
        ..Program::default()
    };
    for entry in entries(&section[..content_end(section)], true) {
        let stream = stream_of(&entry);
        if PICTURES.contains(&entry.kind) {
            if program.video.pid < 0 {
                // Its own kind, whatever its descriptors say.
                program.video = Stream {
                    kind: entry.kind,
                    ..stream
                };
            }
        } else if [AC3, AAC].contains(&stream.kind)
            && program.audio.iter().all(|a| a.pid != stream.pid)
        {
            program.audio.push(stream);
        }
    }
    (program.video.pid >= 0 || !program.audio.is_empty()).then_some(program)
}

/// Follows the tables through a stream (nanots::TsTables).
#[derive(Debug)]
pub struct Tables {
    which: usize,
    programs: usize,
    pmt_pid: i32,
    number: i32,
    pat_parts: Sections,
    pmt_parts: Sections,
    pat: Vec<u8>,
    pmt: Vec<u8>,
}

impl Tables {
    /// `which`: the program to take, in the PAT's order.
    pub fn new(which: usize) -> Self {
        Self {
            which,
            programs: 0,
            pmt_pid: -1,
            number: -1,
            pat_parts: Sections::new(),
            pmt_parts: Sections::new(),
            pat: Vec::new(),
            pmt: Vec::new(),
        }
    }

    /// The program, when it names its streams for the first time, or other ones than before. `checked`: a table with a
    /// wrong CRC is left out. While a recording plays, a damaged one must not change anything; at its start there may
    /// be no better one.
    pub fn feed(&mut self, packet: &Packet, checked: bool) -> Option<Program> {
        if packet.pid == 0 {
            if let Some(section) = self.pat_parts.feed(packet.payload, packet.start) {
                self.read_pat(section, checked);
            }
            return None;
        }
        if packet.pid != self.pmt_pid {
            return None;
        }
        let section = self.pmt_parts.feed(packet.payload, packet.start)?;
        if section == self.pmt || (checked && !is_intact(&section)) {
            return None;
        }
        let now = program(&section)?;
        if self.number >= 0 && now.number != self.number {
            // Two programs' tables on one PID.
            return None;
        }
        self.number = now.number;
        self.pmt = section;
        Some(now)
    }

    pub fn pmt_pid(&self) -> i32 {
        self.pmt_pid
    }

    pub fn programs(&self) -> usize {
        self.programs
    }

    fn read_pat(&mut self, section: Vec<u8>, checked: bool) {
        // Of a long PAT only the first part is read.
        if section == self.pat
            || section.len() < 8
            || section[6] != 0
            || (checked && !is_intact(&section))
        {
            return;
        }
        let pids = pat_programs(&section);
        let Some(last) = pids.len().checked_sub(1) else {
            return;
        };
        self.pat = section;
        self.programs = pids.len();
        self.number = -1;
        if pids.contains(&self.pmt_pid) {
            return;
        }
        self.pmt_pid = pids[self.which.min(last)];
        self.pmt_parts = Sections::new();
        self.pmt.clear();
    }
}

/// The player's tracks keep their number and language while the program changes under them: each goes on with its own
/// PID and language, else with the stream of its language, else with its PID, else with one that is left, else with the
/// first.
pub fn follow_tracks(tracks: &mut [Stream], now: &Program) {
    let Some(first) = now.audio.first() else {
        return;
    };
    let rules: [fn(&Stream, &Stream) -> bool; 4] = [
        |s, track| s.pid == track.pid && s.language == track.language,
        |s, track| s.language == track.language && !s.language.is_empty(),
        |s, track| s.pid == track.pid,
        |_, _| true,
    ];
    let mut left: Vec<&Stream> = now.audio.iter().collect();
    let mut to: Vec<Option<&Stream>> = vec![None; tracks.len()];
    for fits in rules {
        for (track, to) in tracks.iter().zip(&mut to) {
            if to.is_none() {
                let at = left.iter().position(|s| fits(s, track));
                *to = at.map(|at| left.remove(at));
            }
        }
    }
    for (track, to) in tracks.iter_mut().zip(to) {
        let to = to.unwrap_or(first);
        track.pid = to.pid;
        track.kind = to.kind;
    }
}
