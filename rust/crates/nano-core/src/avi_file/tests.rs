// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

fn chunk(id: &[u8], data: &[u8]) -> Vec<u8> {
    let mut out = [id, &(data.len() as u32).to_le_bytes(), data].concat();
    out.resize(out.len().next_multiple_of(2), 0);
    out
}

fn list(kind: &[u8], parts: &[Vec<u8>]) -> Vec<u8> {
    chunk(b"LIST", &[kind.to_vec(), parts.concat()].concat())
}

fn stream(kind: &[u8], scale: u32, rate: u32, format: &[u8]) -> Vec<u8> {
    let mut header = [0; 56];
    header[..4].copy_from_slice(kind);
    header[20..24].copy_from_slice(&scale.to_le_bytes());
    header[24..28].copy_from_slice(&rate.to_le_bytes());
    list(b"strl", &[chunk(b"strh", &header), chunk(b"strf", format)])
}

/// A film of 25 pictures a second with MP3 sound, and with an index.
fn film(pictures: u32) -> Vec<u8> {
    let mut bitmap = [0; 40];
    bitmap[4..8].copy_from_slice(&640u32.to_le_bytes());
    bitmap[8..12].copy_from_slice(&(-480i32).to_le_bytes());
    bitmap[16..20].copy_from_slice(b"XVID");
    let mut wave = [0; 18];
    wave[..2].copy_from_slice(&0x55u16.to_le_bytes());
    wave[4..8].copy_from_slice(&44100u32.to_le_bytes());
    let headers = list(
        b"hdrl",
        &[
            stream(b"vids", 1, 25, &bitmap),
            stream(b"auds", 1152, 44100, &wave),
        ],
    );
    let (mut movi, mut index) = (Vec::new(), Vec::new());
    for i in 0..pictures {
        for (id, data) in [(b"00dc", vec![i as u8; 7]), (b"01wb", vec![0xee; 10])] {
            let place = movi.len() as u32 + 4;
            let flags = if i % 10 == 0 { 0x10 } else { 0u32 };
            index.extend(
                [
                    &id[..],
                    &flags.to_le_bytes(),
                    &place.to_le_bytes(),
                    &(data.len() as u32).to_le_bytes(),
                ]
                .concat(),
            );
            movi.extend(chunk(id, &data));
        }
    }
    let all = [
        b"AVI ".to_vec(),
        headers,
        list(b"movi", &[movi]),
        chunk(b"idx1", &index),
    ]
    .concat();
    chunk(b"RIFF", &all)
}

fn open(folder: &Folder, bytes: &[u8]) -> Option<AviFile> {
    folder.write("a.avi", bytes);
    AviFile::open(&folder.at("a.avi"), &AtomicBool::new(false))
}

/// What a player does with a file, whatever is in it.
fn play(mut avi: AviFile) {
    let never = AtomicBool::new(false);
    let count = avi.samples.len();
    for time in [-1.0, 0.0, 0.5, 1e12, f64::NAN] {
        for track in [-1, 0, 7] {
            let place = avi.seek_place(time, track, &never);
            assert!(place.video < count as i32 && place.audio < count as i32);
            avi.sound_start(track, time, place.audio);
        }
    }
    avi.video_csd();
    for (i, sample) in avi.samples.iter().enumerate() {
        avi.read_sample(i, &mut vec![0; sample.size.min(100) as usize]);
        avi.sound_seconds(i);
    }
}

#[test]
fn a_film_is_read_and_played() {
    let folder = Folder::new();
    let mut avi = open(&folder, &film(50)).unwrap();
    let video = avi.video.clone().unwrap();
    assert_eq!(
        (video.width, video.height, &video.fourcc[..], video.fps),
        (640, 480, &b"xvid"[..], 25.0)
    );
    assert_eq!((avi.samples.len(), avi.duration), (100, 2.0));
    let place = avi.seek_place(1.0, 0, &AtomicBool::new(false));
    assert_eq!(
        (avi.samples[place.video as usize].time, place.lead),
        (0.8, 5)
    );
    let mut picture = [0; 7];
    assert!(avi.read_sample(4, &mut picture));
    assert_eq!(picture, [2; 7]);
    assert!(!avi.read_sample(4, &mut [0; 6]), "another size");
    assert!(!avi.read_sample(100, &mut []));
    play(avi);
}

#[test]
fn a_damaged_film_is_read_as_far_as_it_goes() {
    let folder = Folder::new();
    let whole = film(6);
    for end in (0..whole.len()).step_by(3) {
        if let Some(avi) = open(&folder, &whole[..end]) {
            play(avi);
        }
    }
    for at in 0..whole.len() {
        for value in [0, 0x7f, 0x80, 0xff, whole[at] ^ 1] {
            let mut damaged = whole.clone();
            damaged[at] = value;
            if let Some(avi) = open(&folder, &damaged) {
                play(avi);
            }
        }
    }
}

#[test]
fn a_stopped_open_gives_nothing() {
    let folder = Folder::new();
    folder.write("a.avi", &film(50));
    assert!(AviFile::open(&folder.at("a.avi"), &AtomicBool::new(true)).is_none());
    assert!(AviFile::open(&folder.at("none.avi"), &AtomicBool::new(false)).is_none());
}

#[test]
fn sound_of_any_width_becomes_sixteen_bits() {
    let to = |data: &[u8], bits: i32| {
        let mut out = [9; 4];
        pcm_to_16(data, bits, &mut out);
        out
    };
    assert_eq!(to(&[0, 0xff], 8), [0, 0x80, 0, 0x7f]);
    assert_eq!(to(&[1, 2, 3, 4], 16), [1, 2, 3, 4]);
    assert_eq!(to(&[1, 2, 3, 4, 5, 6], 24), [2, 3, 5, 6]);
    assert_eq!(to(&[1, 2, 3, 4, 5, 6, 7, 8], 32), [3, 4, 7, 8]);
    assert_eq!(to(&[1, 2, 3], 16), [1, 2, 9, 9], "a cut sample is none");
}

#[test]
fn a_gap_of_less_than_a_frame_is_no_silence() {
    let mut gaps = SoundGaps::default();
    let part = |silence, from, to| Part { silence, from, to };
    assert_eq!(
        gaps.place(&[Gap { at: 0, bytes: 100 }], 3072, 768, 0.0),
        [part(0, 0, 3072)]
    );
    let lost = [
        Gap {
            at: 3072,
            bytes: 1536,
        },
        Gap {
            at: 9999,
            bytes: 768,
        },
    ];
    assert_eq!(
        gaps.place(&lost, 6144, 768, 0.0),
        [
            part(0, 0, 3072),
            part(3072, 3072, 6144),
            part(1536, 6144, 6144)
        ]
    );
    assert_eq!(
        gaps.place(&[Gap { at: 0, bytes: 4000 }], 0, 0, f64::INFINITY)[0].silence,
        i64::MAX
    );
}
