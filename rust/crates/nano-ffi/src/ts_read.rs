// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoTsRead.h's and nano/NanoTsDescramble.h's calls. Small things (a clock, the sound's place, a map) go there and
//! back as their values; the tables and the pieces of a stream are objects.

use std::fs::File;
use std::os::unix::fs::FileExt;

use nano_core::ts_read::clock::{Clock, Do, SoundLine, Stream as Which};
use nano_core::ts_read::map::{Map, Place};
use nano_core::ts_read::marked::{self, Marked};
use nano_core::ts_read::packet::Packet;
use nano_core::ts_read::pieces::{Piece, Pieces};
use nano_core::ts_read::sps;
use nano_core::ts_read::tables::{self, Program, Sections, Stream, Tables};

use crate::bridge::Host;

/// The file under another descriptor, as the extractor may see it.
pub struct Cleaned {
    file: File,
    size: i64,
    program: Marked,
    no_sound: bool,
}

/// pread on a file, as [`marked::Read`] has it.
fn reader(file: &File) -> impl Fn(&mut [u8], i64) -> i64 {
    |to, at| match u64::try_from(at).map(|at| file.read_at(to, at)) {
        Ok(Ok(got)) => got as i64,
        _ => -1,
    }
}

/// A reader that is C++'s: question 1 is so many bytes at a place.
fn asked(host: Host) -> impl Fn(&mut [u8], i64) -> i64 {
    move |to, at| {
        let (got, bytes) = host.ask::<(i64, Vec<u8>)>(1, (to.len(), at));
        to[..bytes.len()].copy_from_slice(&bytes);
        got
    }
}

crate::ffi! {
    fn nano_ffi_ts_clock_seek(clock: Clock, ticks: i64) -> Clock {
        let mut clock = clock;
        clock.seek(ticks);
        clock
    }
    fn nano_ffi_ts_clock_at(clock: Clock, which: Which, pts: i64) -> (Clock, i64) {
        let mut clock = clock;
        let time = clock.at(which, pts);
        (clock, time)
    }
    fn nano_ffi_ts_clock_next(clock: Clock, which: Which) -> (Clock, i64) {
        let mut clock = clock;
        let time = clock.next(which);
        (clock, time)
    }

    fn nano_ffi_ts_sound_start(line: SoundLine, time: i64) -> SoundLine {
        let mut line = line;
        line.start_at(time);
        line
    }
    fn nano_ffi_ts_sound_next(line: SoundLine, time: i64, held: bool) -> (SoundLine, Do) {
        let mut line = line;
        let what = line.next(time, held);
        (line, what)
    }
    fn nano_ffi_ts_sound_silence(line: SoundLine) -> i64 { line.silence() }
    fn nano_ffi_ts_sound_played(line: SoundLine, frames: i64, rate: i32) -> SoundLine {
        let mut line = line;
        line.played(frames, rate);
        line
    }

    new nano_ffi_ts_pieces_new() -> Pieces { Pieces::default() }
    drop nano_ffi_ts_pieces_free(Pieces);
    /// The piece that ends before this packet.
    on nano_ffi_ts_pieces_feed(
        pieces: Pieces; start: bool, cc: i32, payload: &[u8], most: usize, cut_at_gap: bool,
    ) -> Option<Piece> {
        pieces.feed(start, cc as u8, payload, most, cut_at_gap)
    }
    on nano_ffi_ts_pieces_end(pieces: Pieces; cut: bool) -> Option<Piece> { pieces.end(cut) }
    on nano_ffi_ts_pieces_bytes(pieces: Pieces;) -> Vec<u8> { pieces.bytes().to_vec() }

    fn nano_ffi_ts_section_feed(parts: Sections, payload: &[u8], start: bool) -> (Sections, Option<Vec<u8>>) {
        let mut parts = parts;
        let section = parts.feed(payload, start);
        (parts, section)
    }
    fn nano_ffi_ts_section_intact(section: &[u8]) -> bool { tables::is_intact(section) }
    fn nano_ffi_ts_program(section: &[u8]) -> Option<Program> { tables::program(section) }
    fn nano_ffi_ts_follow_tracks(tracks: Vec<Stream>, now: Program) -> Vec<Stream> {
        let mut tracks = tracks;
        tables::follow_tracks(&mut tracks, &now);
        tracks
    }

    new nano_ffi_ts_tables_new(which: usize) -> Tables { Tables::new(which) }
    drop nano_ffi_ts_tables_free(Tables);
    /// The PID of the program's table and the number of programs after this packet, and the program when it is another.
    on nano_ffi_ts_tables_feed(
        tables: Tables; pid: i32, start: bool, payload: &[u8], checked: bool,
    ) -> (i32, usize, Option<Program>) {
        let program = tables.feed(&Packet { pid, start, cc: 0, payload }, checked);
        (tables.pmt_pid(), tables.programs(), program)
    }

    fn nano_ffi_ts_without_ca(table: &[u8]) -> Vec<u8> { marked::without_ca(table).unwrap_or_default() }
    /// The program when the file with this descriptor is such a recording.
    fn nano_ffi_ts_find_marked(fd: i32, long_look: bool) -> Option<Marked> {
        let file = nano_sys::fd::duplicate(fd).map(File::from);
        let size = file.as_ref().ok().and_then(|file| file.metadata().ok()).map(|m| m.len() as i64);
        let mut program = Marked::default();
        let found = file.is_ok_and(|file| {
            size.is_some_and(|size| marked::find(reader(&file), size, long_look, &mut program))
        });
        found.then_some(program)
    }
    /// The same of a file that C++ reads (question 1).
    fn nano_ffi_ts_find_marked_with(host; size: i64, long_look: bool) -> (bool, Marked) {
        let mut program = Marked::default();
        let found = marked::find(asked(host), size, long_look, &mut program);
        (found, program)
    }
    /// How many bytes were read into a buffer of `room`, and those. C++ reads the file (question 1).
    fn nano_ffi_ts_read_cleaned_with(
        host; size: i64, program: Marked, no_sound: bool, offset: i64, room: usize,
    ) -> (i64, Vec<u8>) {
        let mut to = vec![0; room];
        let got = program.read(asked(host), size, no_sound, offset, &mut to);
        to.truncate(got.max(0) as usize);
        (got, to)
    }

    /// The program and the file, of which it makes a descriptor of its own.
    new nano_ffi_ts_cleaned_new(fd: i32, size: i64, program: Marked, no_sound: bool) -> Option<Cleaned> {
        let file = nano_sys::fd::duplicate(fd).map(File::from).ok();
        file.map(|file| Cleaned { file, size, program, no_sound })
    }
    drop nano_ffi_ts_cleaned_free(Option<Cleaned>);
    on nano_ffi_ts_cleaned_is_open(cleaned: Option<Cleaned>;) -> bool { cleaned.is_some() }
    /// Like pread, -1 at the end.
    fill nano_ffi_ts_cleaned_read(cleaned: Option<Cleaned>, to; offset: i64) -> i64 {
        match cleaned {
            Some(one) => one.program.read(reader(&one.file), one.size, one.no_sound, offset, to),
            None => -1,
        }
    }

    fn nano_ffi_ts_map_add(map: Map, byte: i64, pcr: i64) -> Map {
        let mut map = map;
        map.add(byte, pcr);
        map
    }
    fn nano_ffi_ts_map_finish(map: Map, file_size: i64) -> Map {
        let mut map = map;
        map.finish(file_size);
        map
    }
    fn nano_ffi_ts_map_find(map: Map, time: i64) -> Place { map.find(time) }

    fn nano_ffi_ts_sps_size(sps: &[u8]) -> Option<(i32, i32)> { sps::size(sps) }
}
