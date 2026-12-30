// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A clear recording whose table says it is protected.
//!
//! A tuner or a set-top box takes a channel's protection off and often leaves the CA descriptors in the program's table
//! (PMT). Android's extractor then takes the streams for scrambled ones and nothing plays, so it is given the file with
//! those descriptors gone. The pictures and the sound are never changed, and a recording that really is scrambled is
//! left as it is.

use super::packet::{self, PACKET, SYNC, each};
use super::tables::{self, Sections, is_intact, length12};

/// A PMT section without a stream.
const LEAST_PMT: usize = 16;
const CA_DESCRIPTOR: u8 = 0x09;
const PMT: u8 = 0x02;

/// What reads the file: like pread, how many bytes came, 0 or less at the end and where it fails.
pub trait Read: FnMut(&mut [u8], i64) -> i64 {}
impl<F: FnMut(&mut [u8], i64) -> i64> Read for F {}

/// What is needed to give such a recording as the clear one it is (nanots::MarkedProgram).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Marked {
    pub pmt_pid: i32,
    /// The PIDs of its sound.
    pub sound: Vec<i32>,
    /// Those that tell whether it is scrambled: the picture, else every stream.
    pub judged: Vec<i32>,
    /// A table that goes on in further packets: as it is sent, and without its CA descriptors.
    pub table: Vec<u8>,
    pub clean: Vec<u8>,
    /// Where in it each packet's part begins.
    pub parts: Vec<usize>,
}
crate::wire_struct!(Marked {
    pmt_pid,
    sound,
    judged,
    table,
    clean,
    parts
});

impl Default for Marked {
    fn default() -> Self {
        Self {
            pmt_pid: -1,
            sound: Vec::new(),
            judged: Vec::new(),
            table: Vec::new(),
            clean: Vec::new(),
            parts: Vec::new(),
        }
    }
}

/// A CA descriptor in a PMT section, and where the length of the list it stands in is written.
#[derive(Clone, Copy)]
struct Ca {
    at: usize,
    length: usize,
    length_at: usize,
}

/// Calls `found` for each CA descriptor in a PMT section (its CRC included), in their order.
fn each_ca(section: &[u8], mut found: impl FnMut(Ca)) {
    let last = section.len().saturating_sub(4);
    let mut list = |from: usize, end: usize, length_at: usize| {
        let mut at = from;
        while at + 2 <= end {
            let length = (2 + usize::from(section[at + 1])).min(end - at);
            if section[at] == CA_DESCRIPTOR {
                found(Ca {
                    at,
                    length,
                    length_at,
                });
            }
            at += length;
        }
    };
    let mut at = 12 + length12(section, 10);
    if at > last {
        return;
    }
    list(12, at, 10);
    while at + 5 <= last {
        let end = at + 5 + length12(section, at + 3);
        if end > last {
            return;
        }
        list(at + 5, end, at + 3);
        at = end;
    }
}

fn put_crc(section: &mut [u8]) {
    if let Some((content, crc)) = section.split_last_chunk_mut::<4>() {
        *crc = tables::crc(content).to_be_bytes();
    }
}

/// Makes the length at `at` that much shorter.
fn shorten(section: &mut [u8], at: usize, by: usize) {
    let length = length12(section, at).wrapping_sub(by);
    section[at] = section[at] & 0xf0 | (length >> 8) as u8 & 0x0f;
    section[at + 1] = length as u8;
}

/// The PMT section without its CA descriptors. None when it has none.
pub fn without_ca(table: &[u8]) -> Option<Vec<u8>> {
    let mut found = Vec::new();
    each_ca(table, |ca| found.push(ca));
    if found.is_empty() {
        return None;
    }
    let mut out = table.to_vec();
    // From the end: what is before stays where it is.
    for ca in found.iter().rev() {
        out.drain(ca.at..ca.at + ca.length);
        shorten(&mut out, ca.length_at, ca.length);
        shorten(&mut out, 1, ca.length);
    }
    put_crc(&mut out);
    Some(out)
}

/// Of the pieces (PES) of `pids` that begin in these packets: how many more are clear than scrambled.
fn clear_pieces(bytes: &[u8], pids: &[i32]) -> i64 {
    let judge = |raw: &[u8; PACKET]| {
        let packet = packet::read(raw).filter(|p| p.start && pids.contains(&p.pid))?;
        if packet.payload.starts_with(&[0, 0, 1]) {
            // Its header can be read, so the packet is clear, whatever its flags say; the rest may not be.
            let scrambled = packet
                .payload
                .get(6)
                .is_some_and(|flags| flags & 0xe0 == 0xa0);
            return Some(if scrambled { -1 } else { 1 });
        }
        (raw[3] & 0x80 != 0).then_some(-1)
    };
    each(bytes).filter_map(judge).sum()
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Says {
    /// No program's table is in there.
    Nothing,
    Clear,
    /// Protected, and it is not scrambled.
    Marked,
    Scrambled,
}

/// What a program's table says of the streams' kinds: MP1, MP2, AAC (ADTS, LATM), AC-3, E-AC-3, DTS.
const SOUNDS: [i32; 7] = [0x03, 0x04, 0x0f, 0x11, 0x81, 0x87, 0x8a];

/// The table on `pid`, if it is there: what it says, and whether it is marked.
fn read_table(head: &[u8], pid: i32) -> Option<(Marked, bool)> {
    let mut out = Marked {
        pmt_pid: pid,
        ..Marked::default()
    };
    let mut parts = Sections::new();
    let mut begins = Vec::new();
    let (mut there, mut marked) = (false, false);
    for packet in each(head).filter_map(packet::read).filter(|p| p.pid == pid) {
        if packet.start {
            begins.clear();
        } else if parts.bytes.is_empty() {
            continue;
        }
        begins.push(if packet.start { 0 } else { parts.bytes.len() });
        let Some(section) = parts.feed(packet.payload, packet.start) else {
            continue;
        };
        if section.len() < LEAST_PMT || section[0] != PMT {
            continue; // another table
        }
        let goes_on = begins.len() > 1;
        if goes_on && !is_intact(&section) {
            continue; // a packet is missing
        }
        there = true;
        let content = &section[..section.len() - 4];
        for entry in tables::entries(content, true) {
            if SOUNDS.contains(&entry.kind) && !out.sound.contains(&entry.pid) {
                out.sound.push(entry.pid);
            }
        }
        let Some(clean) = without_ca(&section) else {
            continue;
        };
        if !marked {
            marked = true;
            let picture = tables::program(&section).map_or(-1, |named| named.video.pid);
            if picture >= 0 {
                out.judged.push(picture);
            } else {
                out.judged
                    .extend(tables::entries(content, true).map(|e| e.pid));
            }
        }
        if goes_on && out.table.is_empty() {
            (out.table, out.clean) = (section, clean);
            out.parts.clone_from(&begins);
        }
    }
    there.then_some((out, marked))
}

/// What the program's table in a file's first bytes says. The first program of the PAT whose table is there counts: a
/// recording may hold one program while its PAT still lists the channel's others.
fn read_marks(head: &[u8]) -> (Says, Marked) {
    const MOST_PROGRAMS: usize = 64;
    let mut parts = Sections::new();
    let mut pat = each(head).filter_map(packet::read).filter(|p| p.pid == 0);
    let programs = pat.find_map(|p| {
        let programs = tables::pat_programs(&parts.feed(p.payload, p.start)?);
        (!programs.is_empty()).then_some(programs)
    });
    let mut last = Marked::default();
    for pid in programs.into_iter().flatten().take(MOST_PROGRAMS) {
        let Some((marks, marked)) = read_table(head, pid) else {
            last.pmt_pid = pid;
            continue;
        };
        let says = if !marked {
            Says::Clear
        } else if clear_pieces(head, &marks.judged) < 0 {
            Says::Scrambled
        } else {
            Says::Marked
        };
        return (says, marks);
    }
    (Says::Nothing, last)
}

/// The program of the file if it is such a recording. A full channel may send more than the first look reads before its
/// table comes: with `long_look` a second one reads four times as much, when the first found no table. Where the
/// recording starts scrambled, as before a card is ready, it also looks at three places further on.
///
/// `out` gets what was seen last also where the answer is false.
pub fn find(mut read: impl Read, file_size: i64, long_look: bool, out: &mut Marked) -> bool {
    let mut buffer = Vec::new();
    for packets in [4000, 16000] {
        buffer.resize(packets * PACKET, 0);
        let got = read(&mut buffer, 0);
        let there = usize::try_from(got).unwrap_or(0).min(buffer.len());
        let in_step = |i: usize| buffer[i * PACKET] == SYNC;
        if there < 8 * PACKET || !(in_step(0) && in_step(1) && in_step(2)) {
            return false;
        }
        let (says, marks) = read_marks(&buffer[..there]);
        *out = marks;
        match says {
            Says::Marked => return true,
            Says::Clear => return false,
            _ if !long_look => return false,
            Says::Scrambled => {
                return (1..4).any(|quarter| {
                    let at = file_size / 4 * quarter / PACKET as i64 * PACKET as i64;
                    let some = &mut buffer[..PACKET * 1000];
                    let got = usize::try_from(read(some, at)).unwrap_or(0).min(some.len());
                    clear_pieces(&some[..got], &out.judged) > 0
                });
            }
            // That was all of it.
            Says::Nothing if there < buffer.len() => return false,
            Says::Nothing => {}
        }
    }
    false
}

/// A null packet: every reader leaves it out.
fn make_null(packet: &mut [u8; PACKET]) {
    packet[1] = packet[1] & 0xe0 | 0x1f;
    packet[2] = 0xff;
}

impl Marked {
    /// Writes the clean table over the part of the marked one that begins at `from`, when that is what stands there.
    /// False too when nothing of the clean one is left for this packet.
    fn put_clean(&self, from: usize, to: &mut [u8]) -> bool {
        // It is shorter than the marked one.
        let Some(clean) = self.clean.get(from..).filter(|c| !c.is_empty()) else {
            return false;
        };
        let marked = &self.table[from.min(self.table.len())..];
        let there = to.len().min(marked.len());
        if to[..there] != marked[..there] {
            return false;
        }
        let (table, rest) = to.split_at_mut(there.min(clean.len()));
        table.copy_from_slice(&clean[..table.len()]);
        rest.fill(0xff);
        true
    }

    /// The table in this packet, as the extractor may see it. False when it has none, or not one that is known.
    fn clean_table(&self, packet: &mut [u8; PACKET]) -> bool {
        let Some((start, length)) = packet::read(packet).map(|p| (p.start, p.payload.len())) else {
            return false;
        };
        let payload = &mut packet[PACKET - length..];
        if !start {
            return self
                .parts
                .iter()
                .skip(1)
                .any(|&from| self.put_clean(from, payload));
        }
        // The pointer, and what is behind it.
        let from = 1 + usize::from(payload[0]);
        let Some(section) = payload
            .get_mut(from..)
            .filter(|s| s.len() >= 3 && s[0] == PMT)
        else {
            return false;
        };
        let size = 3 + length12(section, 1);
        if size > section.len() {
            return self.put_clean(0, section);
        }
        if size < LEAST_PMT {
            return false;
        }
        let section = &mut section[..size];
        let mut found = Vec::new();
        each_ca(section, |ca| found.push(ca.at));
        for &at in &found {
            section[at] = 0xff;
        }
        if !found.is_empty() {
            put_crc(section);
        }
        true
    }

    /// One packet as the extractor may see it. A table that is whole in its packet stays where it is, its CA
    /// descriptors get a tag nobody knows. Of a longer one the clean copy is given. Anything else on the table's PID
    /// becomes a null packet: Android's parser gives up at another table there (HDHomeRun sends its own, 0xc0), and at
    /// the rest of a table whose start it did not get.
    fn clean_packet(&self, packet: &mut [u8; PACKET], no_sound: bool) {
        if packet[0] != SYNC {
            return;
        }
        if packet::pid_of(packet) == self.pmt_pid && !self.clean_table(packet) {
            make_null(packet);
        }
        if no_sound && self.sound.contains(&packet::pid_of(packet)) {
            make_null(packet);
        }
    }

    /// The file as the extractor may see it: like pread, from any place, -1 at the end. With `no_sound` the sound's
    /// packets are null packets too. Several threads may read at once.
    pub fn read(
        &self,
        mut read: impl Read,
        file_size: i64,
        no_sound: bool,
        offset: i64,
        to: &mut [u8],
    ) -> i64 {
        if to.is_empty() {
            return 0;
        }
        if offset < 0 || offset >= file_size {
            return -1;
        }
        let left = usize::try_from(file_size - offset).unwrap_or(usize::MAX);
        let bytes = to.len().min(left);
        let mut done = 0;
        while done < bytes {
            let at = offset + done as i64;
            let into = (at % PACKET as i64) as usize;
            let rest = &mut to[done..bytes];
            if into == 0 && rest.len() >= PACKET {
                let packets = rest.as_chunks_mut::<PACKET>().0;
                let Ok(got @ 1..) = usize::try_from(read(packets.as_flattened_mut(), at)) else {
                    break;
                };
                let whole = got / PACKET;
                for packet in packets.iter_mut().take(whole) {
                    self.clean_packet(packet, no_sound);
                }
                if whole == 0 {
                    // The file ends within a packet.
                    done += got;
                    break;
                }
                done += whole * PACKET;
            } else {
                // The read begins or ends within a packet.
                let mut one = [0; PACKET];
                let got = usize::try_from(read(&mut one, at - into as i64))
                    .unwrap_or(0)
                    .min(PACKET);
                if got <= into {
                    break;
                }
                if got == PACKET {
                    self.clean_packet(&mut one, no_sound);
                }
                let count = rest.len().min(got - into);
                rest[..count].copy_from_slice(&one[into..into + count]);
                done += count;
                if got < PACKET {
                    break;
                }
            }
        }
        if done > 0 { done as i64 } else { -1 }
    }
}
