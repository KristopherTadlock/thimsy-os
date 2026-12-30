// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: LGPL-2.1-or-later

//! The transport stream as far as subtitles need it: the program's streams, the player's zero, the subtitle PES.

use std::fs::File;
use std::os::unix::fs::FileExt;
use std::sync::atomic::{AtomicBool, Ordering};

use super::Zero;
use crate::ts_read::packet::{self, PACKET, Packet, SECOND, SYNC, pes_pts, pts_diff};
use crate::ts_read::tables::{self, Sections, is_intact, number16, pat_programs};

/// PAT, PMT and the first pictures are at the head.
const HEAD: u64 = 8 * 1024 * 1024;
/// The largest PES whose length is given.
const LARGEST_PES: usize = 6 + 0xffff;

pub fn seconds(ticks: i64) -> f64 {
    ticks as f64 / SECOND as f64
}

/// One language's subtitles. A stream (PID) can hold several, told apart by their page numbers.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Track {
    pub pid: i32,
    /// Its own page and the one it may share; -1: the stream has no other.
    pub page: i32,
    pub shared_page: i32,
    /// "eng", or empty when the recording does not say.
    pub language: Vec<u8>,
}
crate::wire_struct!(Track {
    pid,
    page,
    shared_page,
    language
});

impl Track {
    fn whole(pid: i32, language: &[u8]) -> Self {
        Self {
            pid,
            page: -1,
            shared_page: -1,
            language: language.to_vec(),
        }
    }
}

/// Where the first byte of a packet recurs for four packets.
fn alignment(bytes: &[u8]) -> Option<usize> {
    (0..(bytes.len() + 1).saturating_sub(4 * PACKET))
        .find(|&at| (0..4).all(|i| bytes[at + i * PACKET] == SYNC))
}

/// Calls `each` for the file's packets that carry a payload, until it answers false, `budget` bytes were read or `stop`
/// is set. Reads in pieces: a recording can have gigabytes. A file that does not start as a transport stream is left at
/// once; where bytes are missing later on, the packets are found again.
pub fn each_packet(
    file: &File,
    budget: Option<u64>,
    stop: &AtomicBool,
    mut each: impl FnMut(&Packet) -> bool,
) {
    let mut buffer = vec![0; PACKET * 512];
    let mut synced = false;
    let mut at = 0;
    while budget.is_none_or(|budget| at < budget) && !stop.load(Ordering::Relaxed) {
        let Ok(got @ PACKET..) = file.read_at(&mut buffer, at) else {
            return;
        };
        let piece = &buffer[..got];
        if !synced || piece[0] != SYNC {
            let found = alignment(piece);
            if found.is_none() && !synced {
                return;
            }
            synced = true;
            if found != Some(0) {
                at += found.unwrap_or(got) as u64;
                continue;
            }
        }
        for packet in packet::each(piece) {
            if packet::read(packet).is_some_and(|packet| !each(&packet)) {
                return;
            }
        }
        at += (got - got % PACKET) as u64;
    }
}

/// What a PMT says of its program.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Program {
    pub number: i32,
    /// The one the player shows: the first.
    pub video: Option<i32>,
    pub audio: Vec<i32>,
    pub subtitles: Vec<Track>,
}

/// The three letters of a language code, in small ones; empty when they are none or say "undetermined".
fn language(code: &[u8]) -> Vec<u8> {
    let letters = code
        .get(..3)
        .filter(|c| c.iter().all(|&c| tables::is_letter(c)));
    let language = letters.unwrap_or_default().to_ascii_lowercase();
    if language == b"und" {
        Vec::new()
    } else {
        language
    }
}

/// MP1, MP2, AAC (ADTS, LATM), AC-3, E-AC-3.
const SOUNDS: [i32; 6] = [0x03, 0x04, 0x0f, 0x11, 0x81, 0x87];
const PRIVATE: i32 = 0x06;

/// What the descriptors of a private stream (0x06) say.
#[derive(Default)]
struct Private {
    sound: bool,
    subtitles: Vec<Track>,
    /// Nothing says that it is something else.
    perhaps: Option<Track>,
}

fn private_stream(entry: &tables::Entry) -> Private {
    let (mut subtitles, mut sound, mut other) = (false, false, false);
    // The stream's, from a descriptor that is not the subtitles' own.
    let mut stream_language = Vec::new();
    let mut found: Vec<Track> = Vec::new();
    let mut rest = entry.descriptors;
    while let Some((&[tag, length], behind)) = rest.split_first_chunk() {
        // One that is cut off has what is there.
        let (body, next) = behind.split_at(behind.len().min(length.into()));
        rest = next;
        match tag {
            // Subtitles: eight bytes a language, its code, its type, its own page and the one it shares.
            0x59 => {
                subtitles = true;
                for one in body.as_chunks::<8>().0 {
                    let track = Track {
                        pid: entry.pid,
                        page: number16(one, 4).into(),
                        shared_page: number16(one, 6).into(),
                        language: language(one),
                    };
                    match found.iter_mut().find(|f| f.page == track.page) {
                        None => found.push(track),
                        // The same pictures again.
                        Some(same) if same.language.is_empty() => same.language = track.language,
                        Some(_) => {}
                    }
                }
            }
            // AC-3, E-AC-3, DTS, AAC
            0x6a | 0x7a | 0x7b | 0x7c => sound = true,
            // A language
            0x0a => {
                if stream_language.is_empty() {
                    stream_language = language(body);
                }
            }
            // A stream number says nothing.
            0x52 => {}
            // Teletext and the like
            _ => other = true,
        }
    }
    if !subtitles {
        let perhaps = (!sound && !other).then(|| Track::whole(entry.pid, &stream_language));
        return Private {
            sound,
            perhaps,
            ..Private::default()
        };
    }
    match &mut found[..] {
        // The descriptor names none, or one: that is all there is in the stream, whatever number its pages have.
        [] => found.push(Track::whole(entry.pid, &stream_language)),
        [one] => {
            let language = if one.language.is_empty() {
                &stream_language
            } else {
                &one.language
            };
            *one = Track::whole(entry.pid, language);
        }
        several => {
            // A page that is another language's own is not a shared one: its regions and objects have the same numbers,
            // and would be drawn over this language's.
            let own: Vec<i32> = several.iter().map(|t| t.page).collect();
            for track in several.iter_mut().filter(|t| own.contains(&t.shared_page)) {
                track.shared_page = track.page;
            }
        }
    }
    Private {
        sound,
        subtitles: found,
        perhaps: None,
    }
}

/// A PMT section. The subtitles are the private streams with a subtitling descriptor, one track for each language in it;
/// without any, the first such stream that no descriptor says is something else.
pub fn program_of(section: &[u8]) -> Option<Program> {
    if !tables::is_table(section, 0x02, 12) {
        return None;
    }
    let mut program = Program {
        number: number16(section, 3).into(),
        video: None,
        audio: Vec::new(),
        subtitles: Vec::new(),
    };
    let mut unnamed = None;
    for entry in tables::entries(&section[..tables::content_end(section)], false) {
        let (pid, mut sound) = (entry.pid, SOUNDS.contains(&entry.kind));
        if tables::PICTURES.contains(&entry.kind) {
            program.video.get_or_insert(pid);
        } else if entry.kind == PRIVATE {
            let private = private_stream(&entry);
            sound = private.sound;
            if program.subtitles.iter().all(|t| t.pid != pid) {
                program.subtitles.extend(private.subtitles);
            }
            unnamed = unnamed.or(private.perhaps);
        }
        if sound {
            program.audio.push(pid);
        }
    }
    if program.subtitles.is_empty() {
        program.subtitles.extend(unnamed);
    }
    Some(program)
}

/// A program of the PAT's, and its table as far as it came. A damaged one counts only as long as no whole one came.
struct Table {
    pid: i32,
    parts: Sections,
    whole: bool,
    program: Option<Program>,
}

impl Table {
    /// Whether the packet brought something new.
    fn feed(&mut self, packet: &Packet) -> bool {
        if self.pid != packet.pid {
            return false;
        }
        let Some(section) = self.parts.feed(packet.payload, packet.start) else {
            return false;
        };
        let whole = is_intact(&section);
        let settled = match &self.program {
            Some(program) if self.whole => !whole || !program.subtitles.is_empty(),
            Some(_) => !whole,
            None => false,
        };
        if settled {
            return false;
        }
        let Some(now) = program_of(&section) else {
            return false;
        };
        if self.whole
            && self
                .program
                .as_ref()
                .is_some_and(|p| p.number != now.number)
        {
            return false; // two programs' tables on one PID
        }
        self.program = Some(now);
        self.whole = whole;
        true
    }
}

/// The streams of the program the player shows, from the file's head: the first in the PAT's order that is in the
/// recording and has a picture (a PAT often still names every channel the broadcaster sent). Reads until its PMT names
/// subtitles.
pub fn find_program(file: &File, stop: &AtomicBool) -> Program {
    let mut pat = Sections::new();
    let mut pids: Vec<i32> = Vec::new();
    let mut tables: Vec<Table> = Vec::new();
    each_packet(file, Some(HEAD), stop, |packet| {
        if packet.pid == 0 {
            let Some(section) = pat.feed(packet.payload, packet.start) else {
                return true;
            };
            let now = pat_programs(&section);
            if !now.is_empty() && now != pids && (pids.is_empty() || is_intact(&section)) {
                let table = |&pid| Table {
                    pid,
                    parts: Sections::new(),
                    whole: false,
                    program: None,
                };
                tables = now.iter().map(table).collect();
                pids = now;
            }
            return true;
        }
        // Each of them, as a PAT may list one PID twice.
        let news = tables
            .iter_mut()
            .fold(false, |news, table| table.feed(packet) | news);
        if !news {
            return true;
        }
        for table in &tables {
            match &table.program {
                Some(program) if table.whole => {
                    if program.video.is_some() {
                        return program.subtitles.is_empty();
                    }
                }
                _ => return true, // it may still come
            }
        }
        true
    });
    let programs: Vec<Program> = tables.into_iter().filter_map(|t| t.program).collect();
    let shown = programs.iter().position(|p| p.video.is_some()).unwrap_or(0);
    let none = Program {
        number: -1,
        video: None,
        audio: Vec::new(),
        subtitles: Vec::new(),
    };
    programs.into_iter().nth(shown).unwrap_or(none)
}

/// The PTS the player calls 0. None when the head has none.
pub fn find_zero(file: &File, program: &Program, zero: Zero, stop: &AtomicBool) -> Option<i64> {
    // The streams whose first PTS is still to come.
    let mut wait: Vec<i32> = program.video.into_iter().collect();
    if zero == Zero::EarliestStream {
        wait.extend(&program.audio);
    }
    if wait.is_empty() {
        return None;
    }
    let mut earliest = None;
    each_packet(file, Some(HEAD), stop, |packet| {
        if !packet.start {
            return true;
        }
        let Some(at) = wait.iter().position(|&pid| pid == packet.pid) else {
            return true;
        };
        let Some(first) = pes_pts(packet.payload) else {
            return true;
        };
        if earliest.is_none_or(|pts| pts_diff(first, pts) < 0) {
            earliest = Some(first);
        }
        wait.remove(at);
        !wait.is_empty()
    });
    earliest
}

/// Puts the subtitle PES together. One with a lost packet is left out: what comes after the gap would be read as
/// something else.
#[derive(Default)]
pub struct Assembler {
    bytes: Vec<u8>,
    started: bool,
    cc: u8,
}

impl Assembler {
    /// The whole PES's size, where it says it.
    fn length(&self) -> Option<usize> {
        match number16(&self.bytes, 4) {
            0 => None,
            length => Some(6 + usize::from(length)),
        }
    }

    fn drop_it(&mut self) {
        self.bytes.clear();
        self.started = false;
    }

    /// The PES that are complete with this packet: one that did not give its length, and one that did.
    pub fn feed(&mut self, packet: &Packet) -> [Option<Vec<u8>>; 2] {
        let mut before = None;
        if packet.start {
            before = self.finish();
            self.started = true;
        } else {
            // A packet may be sent twice.
            if !self.started || packet.cc == self.cc {
                return [None, None];
            }
            if packet.cc != (self.cc + 1) & 0x0f
                || self.bytes.len() + packet.payload.len() > LARGEST_PES + PACKET
            {
                self.drop_it();
                return [None, None];
            }
        }
        self.bytes.extend_from_slice(packet.payload);
        self.cc = packet.cc;
        let whole = self
            .length()
            .filter(|&length| self.bytes.len() >= length)
            .map(|length| {
                let whole = self.bytes[..length].to_vec();
                self.drop_it();
                whole
            });
        [before, whole]
    }

    /// The next PES begins, or the file ends: one that does not give its length ends here.
    pub fn finish(&mut self) -> Option<Vec<u8>> {
        let whole = self.started && self.length().is_none();
        let bytes = std::mem::take(&mut self.bytes);
        self.drop_it();
        whole.then_some(bytes)
    }
}

/// What a PES of private_stream_1 carries, and its PTS (90 kHz) where it has one. None for anything else.
pub fn pes_payload(pes: &[u8]) -> Option<(Option<i64>, &[u8])> {
    let head: &[u8; 9] = pes.first_chunk()?;
    if head[..4] != [0, 0, 1, 0xbd] || head[6] & 0xc0 != 0x80 {
        return None;
    }
    let payload = pes.get(9 + usize::from(head[8])..)?;
    Some((pes_pts(pes), payload))
}
