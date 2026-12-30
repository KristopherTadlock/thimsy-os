// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::clock::{Clock, SoundLine, Stream as Which};
use super::map::Map;
use super::marked::{self, Marked};
use super::packet::{self, PACKET, PTS_WRAP, SECOND, pts_diff};
use super::pieces::Pieces;
use super::sps;
use super::tables::{self, Program, Sections, Tables};

/// One packet with this payload, filled up behind it.
fn packet(pid: i32, start: bool, payload: &[u8]) -> [u8; PACKET] {
    let mut out = [0xff; PACKET];
    out[..4].copy_from_slice(&[
        0x47,
        u8::from(start) << 6 | (pid >> 8) as u8,
        pid as u8,
        0x10,
    ]);
    out[4..4 + payload.len()].copy_from_slice(payload);
    out
}

fn section(table: u8, body: &[u8]) -> Vec<u8> {
    let length = (body.len() + 4) as u16 | 0xb000;
    let mut out = [&[table][..], &length.to_be_bytes(), body].concat();
    out.extend(tables::crc(&out).to_be_bytes());
    out
}

/// A PMT with these streams: kind, PID, descriptors.
fn pmt(streams: &[(u8, i32, &[u8])]) -> Vec<u8> {
    let mut body = vec![0, 1, 0xc1, 0, 0, 0xe1, 0x01, 0xf0, 0];
    for (kind, pid, descriptors) in streams {
        body.extend([
            *kind,
            (pid >> 8) as u8,
            *pid as u8,
            0xf0,
            descriptors.len() as u8,
        ]);
        body.extend(*descriptors);
    }
    section(2, &body)
}

fn pat(pid: i32) -> Vec<u8> {
    section(0, &[0, 1, 0xc1, 0, 0, 0, 1, (pid >> 8) as u8, pid as u8])
}

/// Every table cut and damaged in every way that one byte can: nothing panics, and nothing is read behind the end.
#[test]
fn damaged_tables_are_read_or_left_out() {
    let ca: &[u8] = &[0x09, 4, 1, 2, 3, 4, 0x0a, 4, b'e', b'n', b'g', 0];
    let table = pmt(&[(0x1b, 0x101, ca), (0x0f, 0x102, ca)]);
    let look = |s: &[u8]| {
        tables::program(s);
        tables::pat_programs(s);
        marked::without_ca(s);
        let mut tables = Tables::new(0);
        for (pid, table) in [(0, &pat(0x100)[..]), (0x100, s)] {
            let payload = [&[0], table].concat();
            tables.feed(&packet::read(&packet(pid, true, &payload)).unwrap(), false);
        }
    };
    for end in 0..table.len() {
        look(&table[..end]);
    }
    for at in 0..table.len() {
        for value in 0..=255 {
            let mut damaged = table.clone();
            damaged[at] = value;
            look(&damaged);
            damaged[0] = 0;
            look(&damaged);
        }
    }
}

#[test]
fn a_table_without_its_ca_is_whole() {
    let ca: &[u8] = &[0x09, 2, 1, 2];
    let clean = marked::without_ca(&pmt(&[(0x1b, 0x101, ca)])).unwrap();
    assert_eq!(clean, pmt(&[(0x1b, 0x101, b"")]));
    assert!(tables::is_intact(&clean));
    assert_eq!(marked::without_ca(&clean), None);
}

#[test]
fn a_section_begins_where_its_pointer_says() {
    let table = pat(0x100);
    let mut parts = Sections::new();
    assert_eq!(parts.feed(&table, false), None, "no start yet");
    assert_eq!(
        parts
            .feed(&[&[2, 9, 9], &table[..]].concat(), true)
            .as_ref(),
        Some(&table)
    );
    let all = [&[0], &table[..]].concat();
    assert_eq!(parts.feed(&all[..2], true), None);
    assert_eq!(parts.feed(&all[2..], false), Some(table));
    assert_eq!(parts.feed(&[], true), None);
    assert_eq!(parts.feed(&[200, 1, 2], true), None);
}

/// A file whose table is marked, as marked::find reads it.
fn recording() -> Vec<u8> {
    let picture = [
        &[0, 0, 1, 0xe0, 0, 0, 0x80, 0x80, 5, 0x21, 0, 1, 0, 1][..],
        &[0x55; 170],
    ]
    .concat();
    let table = pmt(&[(0x1b, 0x101, &[0x09, 4, 1, 2, 3, 4]), (0x0f, 0x102, b"")]);
    let mut file = Vec::new();
    file.extend(packet(0, true, &[&[0], &pat(0x100)[..]].concat()));
    file.extend(packet(0x100, true, &[&[0], &table[..]].concat()));
    for _ in 0..20 {
        file.extend(packet(0x101, true, &picture));
        file.extend(packet(0x102, true, &picture));
    }
    file
}

fn from(file: &[u8]) -> impl Fn(&mut [u8], i64) -> i64 {
    |to, at| {
        let rest = usize::try_from(at)
            .ok()
            .and_then(|at| file.get(at..))
            .unwrap_or_default();
        let count = rest.len().min(to.len());
        to[..count].copy_from_slice(&rest[..count]);
        count as i64
    }
}

#[test]
fn a_marked_recording_is_read_clean_from_any_place() {
    let mut file = recording();
    file.extend([0x47; 100]); // it ends within a packet
    let size = file.len() as i64;
    let mut program = Marked::default();
    assert!(marked::find(from(&file), size, false, &mut program));
    assert_eq!((program.pmt_pid, &program.sound[..]), (0x100, &[0x102][..]));
    let mut whole = vec![0; file.len()];
    assert_eq!(program.read(from(&file), size, true, 0, &mut whole), size);
    assert!(!marked::find(
        from(&whole),
        size,
        false,
        &mut Marked::default()
    ));
    let sound = packet::each(&whole)
        .filter_map(packet::read)
        .filter(|p| p.pid == 0x102);
    assert_eq!(sound.count(), 0);
    for at in 0..file.len() {
        let mut some = [0; 400];
        let got = program.read(from(&file), size, true, at as i64, &mut some);
        let rest = &whole[at..];
        assert_eq!(
            &some[..got as usize],
            &rest[..rest.len().min(400)],
            "at {at}"
        );
    }
    assert_eq!(program.read(from(&file), size, true, size, &mut [0; 4]), -1);
    assert_eq!(program.read(from(&file), size, true, -1, &mut [0; 4]), -1);
    assert_eq!(program.read(|_, _| -1, size, true, 0, &mut [0; 400]), -1);
}

#[test]
fn a_program_that_is_made_up_puts_nothing_outside_a_packet() {
    let program = Marked {
        pmt_pid: 0x100,
        table: vec![2; 500],
        clean: vec![3; 900],
        parts: vec![0, 700, 100],
        ..Marked::default()
    };
    for (start, first) in [(true, 0), (true, 183), (true, 255), (false, 2)] {
        let file = packet(0x100, start, &[&[first][..], &[2; 183]].concat());
        assert_eq!(program.read(from(&file), 188, false, 0, &mut [0; 188]), 188);
    }
}

#[test]
fn a_piece_is_never_longer_than_it_may_be() {
    let mut pieces = Pieces::default();
    for cc in 0..200 {
        pieces.feed(cc == 0, cc % 16, &[cc; 184], 1000, true);
        assert!(pieces.bytes().len() <= 1000);
    }
    assert_eq!(pieces.end(false), None);
}

#[test]
fn a_clock_and_a_line_of_sound_take_any_number() {
    let numbers = [
        0,
        1,
        -1,
        SECOND,
        PTS_WRAP - 1,
        i64::MAX,
        i64::MIN,
        i64::MAX / SECOND,
    ];
    for a in numbers {
        for b in numbers {
            assert!((-PTS_WRAP / 2..PTS_WRAP / 2).contains(&pts_diff(a, b)));
            let mut clock = Clock::new(a);
            clock.seek(b);
            clock.at(Which::Picture, a);
            clock.next(Which::Picture);
            clock.at(Which::Sound, b);
            let mut line = SoundLine::default();
            line.start_at(a);
            line.played(b, 48000);
            line.next(b, true);
            line.silence();
            line.played(a, 44100);
        }
    }
}

#[test]
fn a_map_of_damaged_clocks_stays_in_the_file() {
    let mut map = Map::default();
    let size = 1 << 40;
    for (i, pcr) in [5, 0, PTS_WRAP - 1, 7, PTS_WRAP / 2, i64::MAX, 8, 9]
        .into_iter()
        .enumerate()
    {
        map.add(i as i64 * 1000 + 1, pcr);
        map.add(3, 3); // behind the last one: no point
    }
    map.finish(size);
    for time in [i64::MIN, -1, 0, 1, SECOND, 1 << 40, i64::MAX] {
        let place = map.find(time);
        assert!(
            0 <= place.low
                && place.low <= place.guess
                && place.guess <= place.high
                && place.high <= size
        );
    }
    let mut one = Map::default();
    one.add(0, 5);
    one.finish(size);
    assert_eq!(one, Map::default());
}

#[test]
fn a_parameter_set_that_ends_early_has_no_size() {
    // 1920x1080, from FFmpeg.
    let set = [
        0x67, 0x64, 0x00, 0x28, 0xac, 0xd9, 0x40, 0x78, 0x02, 0x27, 0xe5, 0xc0, 0x44, 0x00, 0x00,
        0x03, 0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0xc8, 0x3c, 0x60, 0xc6, 0x58,
    ];
    assert_eq!(sps::size(&set), Some((1920, 1080)));
    for end in 0..10 {
        assert_eq!(sps::size(&set[..end]), None);
    }
    for at in 1..set.len() {
        for bit in 0..8 {
            let mut damaged = set;
            damaged[at] ^= 1 << bit;
            if let Some((w, h)) = sps::size(&damaged) {
                assert!((1..=8192).contains(&w) && (1..=8192).contains(&h));
            }
        }
    }
}

#[test]
fn a_program_without_sound_leaves_the_tracks() {
    let mut tracks = [tables::Stream {
        pid: 5,
        ..Default::default()
    }];
    tables::follow_tracks(&mut tracks, &Program::default());
    assert_eq!(tracks[0].pid, 5);
}
