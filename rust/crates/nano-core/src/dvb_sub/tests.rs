// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: LGPL-2.1-or-later

use super::page::Decoder;
use super::*;
use crate::testing::Folder;
use crate::ts_read::packet::PACKET;

static NEVER: AtomicBool = AtomicBool::new(false);

fn segment(kind: u8, body: &[u8]) -> Vec<u8> {
    [
        &[0x0f, kind, 0, 1][..],
        &(body.len() as u16).to_be_bytes(),
        body,
    ]
    .concat()
}

/// A page with one region of 8 x 2 pixels of 4 bits, all of colour 1 but for the first row's last two, of colour 2.
fn picture() -> Vec<Vec<u8>> {
    let region = [0, 0x10, 0, 8, 0, 2, 0x48, 0, 0, 0, 0, 7, 0, 0, 0, 0];
    // 1 x 6 of colour 1, two of colour 2, the end; the second field: 8 of colour 1.
    let object = [
        0, 7, 0, 0, 5, 0, 4, 0x11, 0x09, 0x12, 0x20, 0x00, 0x11, 0x0c, 0x71, 0x00,
    ];
    vec![
        segment(0x10, &[5, 0x18, 0, 0, 0, 100, 0, 200]),
        segment(0x11, &region),
        segment(0x13, &object),
        segment(0x80, &[]),
    ]
}

fn payload(segments: &[Vec<u8>]) -> Vec<u8> {
    [vec![0x20, 0], segments.concat(), vec![0xff]].concat()
}

#[test]
fn a_page_is_drawn_and_goes_after_its_time() {
    let mut decoder = Decoder::new([-1, -1], &NEVER);
    decoder.decode(&payload(&picture()), 2.0);
    let sets = decoder.into_sets();
    assert_eq!(
        (sets.len(), sets[0].time, sets[0].until),
        (1, 2.0, Some(7.0))
    );
    let region = &sets[0].regions[0];
    assert_eq!(
        (region.x, region.y, region.width, region.height),
        (100, 200, 8, 2)
    );
    let mut rgba = vec![9; 8 * 2 * 4];
    paint(&region.palette, &region.runs, &mut rgba);
    assert_eq!(region.palette.len(), 16);
    assert!(
        rgba.as_chunks::<4>()
            .0
            .iter()
            .all(|pixel| region.palette.contains(pixel))
    );
}

#[test]
fn a_damaged_page_stays_in_its_region() {
    let whole = payload(&picture());
    for end in 0..whole.len() {
        Decoder::new([-1, -1], &NEVER).decode(&whole[..end], 0.0);
    }
    for at in 0..whole.len() {
        for value in 0..=255 {
            let mut damaged = whole.clone();
            damaged[at] = value;
            let mut decoder = Decoder::new([1, -1], &NEVER);
            decoder.decode(&damaged, 0.0);
            decoder.decode(&whole, 1.0);
            for region in decoder.into_sets().iter().flat_map(|set| &set.regions) {
                let mut rgba = vec![0; region.width as usize * region.height as usize * 4];
                paint(&region.palette, &region.runs, &mut rgba);
            }
        }
    }
}

#[test]
fn a_picture_sent_again_is_one_picture() {
    let mut decoder = Decoder::new([-1, -1], &NEVER);
    for time in [0.0, 1.0, 2.0, 60.0] {
        decoder.decode(&payload(&picture()), time);
    }
    let shown: Vec<_> = timeline(decoder.into_sets())
        .iter()
        .map(|r| (r.start, r.end))
        .collect();
    assert_eq!(shown, [(0.0, 7.0), (60.0, 65.0)]);
}

#[test]
fn regions_have_no_more_pixels_than_a_screen() {
    let mut decoder = Decoder::new([-1, -1], &NEVER);
    let region = |id: u8| segment(0x11, &[id, 0x10, 0x0f, 0xff, 0x04, 0, 0x48, 0, 0, 0]);
    let regions: Vec<_> = (0..=255).map(region).collect();
    decoder.decode(&payload(&regions), 0.0);
    assert!(decoder.pixels() <= 3840 * 2160);
    assert!(decoder.pixels() > 0);
}

#[test]
fn runs_that_are_too_many_or_too_few_fill_the_picture() {
    let palette = [[1; 4], [2; 4]];
    let mut to = [9; 12];
    paint(&palette, &[0xf1], &mut to);
    assert_eq!(to, [2; 12]);
    paint(&palette, &[0x01, 0x05, 0x11], &mut to);
    assert_eq!(to, [2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0]);
    paint(&[[3; 4]; 256], &[0, 255, 4], &mut to);
    assert_eq!(to, [3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0, 0]);
    paint(&[], &[0], &mut to);
    assert_eq!(to, [0; 12]);
}

#[test]
fn a_file_that_is_no_stream_has_no_subtitles() {
    let folder = Folder::new();
    let track = Track {
        pid: -1,
        page: -1,
        shared_page: -1,
        language: Vec::new(),
    };
    for bytes in [
        vec![],
        vec![0x47; 10],
        vec![0; 100_000],
        vec![0x47; PACKET * 600],
    ] {
        folder.write("a.ts", &bytes);
        assert_eq!(probe(&folder.at("a.ts")), []);
        let track = Track {
            pid: 0x47,
            ..track.clone()
        };
        assert_eq!(
            read(&folder.at("a.ts"), track, Zero::EarliestStream, &NEVER),
            []
        );
    }
    assert_eq!(
        read(&folder.at("none"), track, Zero::FirstVideo, &NEVER),
        []
    );
}
