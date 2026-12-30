// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What nano/test/unit/NanoFontIndex_test.cpp does not ask.

use super::*;

fn sample() -> Vec<u8> {
    let face = |number, chars: &[(u32, i32)]| NewFace {
        number,
        units_per_em: 1000,
        runs: runs_of(chars),
        open: vec![Range::new(0, 12)],
        keep: vec![Range::new(20, 4), Range::new(24, 1)],
    };
    let chars = [(0x20, 300), (0x21, 300), (0x3000, 1000)];
    let font = NewFont {
        name: b"a.ttf".to_vec(),
        size: 100,
        head_len: 12,
        head_crc: 5,
        mode: Mode::Ranges,
        faces: vec![face(0, &chars), face(1, &[]), face(3, &chars)],
    };
    let part = NewPart {
        kind: PartKind::Korean,
        font: 0,
        faces: 9,
        off: 1,
        len: 2,
        crc: 3,
        chars: vec![0x3000, 0x21, 0x20, 0x21],
    };
    bytes(&[font], &[part])
}

/// With a right sum again after a change.
fn summed(mut file: Vec<u8>) -> Vec<u8> {
    let sum = crc32(&file[SUMMED..], 0);
    file[12..16].copy_from_slice(&sum.to_le_bytes());
    file
}

#[test]
fn comes_back_as_it_was_made() {
    let file = sample();
    let index = parse(&file).unwrap();
    let [font] = &index.fonts[..] else { panic!() };
    assert_eq!(
        (&font.name[..], font.size, font.mode),
        (&b"a.ttf"[..], 100, Mode::Ranges)
    );
    let faces = &font.faces;
    assert_eq!((faces[0].runs, faces[0].run_count), (faces[2].runs, 2));
    assert_eq!((faces[1].run_count, faces[2].number), (0, 3));
    assert_eq!(faces[0].keep, [Range::new(20, 4), Range::new(24, 1)]);
    let table = &file[faces[0].runs as usize..][..2 * RUN];
    assert_eq!(table, runs_of(&[(0x20, 300), (0x21, 300), (0x3000, 1000)]));
    let part = &index.parts[0];
    assert_eq!(
        (part.kind, part.chars, part.page_count),
        (PartKind::Korean, 3, 2)
    );
    let pages = &file[part.pages as usize..][..2 * PAGE];
    assert_eq!((pages[0], pages[2 + 4]), (0, 3));
    assert_eq!((pages[PAGE], pages[PAGE + 2]), (0x30, 1));
}

#[test]
fn any_number_may_be_wrong() {
    let file = sample();
    for at in (SUMMED..file.len() - 3).step_by(4) {
        for number in [0, 1, 0x7fff_ffff, u32::MAX, file.len() as u32 - 4] {
            let mut file = file.clone();
            file[at..at + 4].copy_from_slice(&number.to_le_bytes());
            let Ok(index) = parse(&summed(file.clone())) else {
                continue;
            };
            for face in index.fonts.iter().flat_map(|f| &f.faces) {
                assert!(face.runs as usize + face.run_count as usize * RUN <= file.len());
            }
            for part in &index.parts {
                assert!(part.pages as usize + part.page_count as usize * PAGE <= file.len());
            }
        }
    }
}

#[test]
fn ranges_at_the_end_of_the_numbers() {
    let last = Range::new(u32::MAX, u32::MAX);
    assert_eq!(joined(vec![last, Range::new(5, 0)], 9), [last]);
    let all = joined(vec![Range::new(0, u32::MAX), last], 0);
    assert_eq!(all, [Range::new(0, u32::MAX)]);
}

#[test]
fn runs_end_where_a_number_does_not_fit() {
    // A width past 16 bits is cut, and starts a run each time.
    assert_eq!(runs_of(&[(1, 70000), (2, 70000)]).len(), 2 * RUN);
    assert_eq!(runs_of(&[(u32::MAX, 1), (0, 1)]).len(), RUN);
}
