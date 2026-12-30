// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::os::fd::AsRawFd;

use super::*;
use crate::testing::Folder;

#[test]
fn boxes_that_say_too_much_end_the_list() {
    let folder = Folder::new();
    let long = |size: u64| [&1u32.to_be_bytes()[..], b"free", &size.to_be_bytes()].concat();
    let look = |bytes: &[u8]| {
        folder.write("a", bytes);
        let file = std::fs::File::open(folder.path("a")).unwrap();
        let end = bytes.len() as i64;
        [&b"trak"[..], b"free"].map(|kind| boxes(file.as_raw_fd(), 0, end, kind).count())
    };
    let trak = [&12u32.to_be_bytes()[..], b"trak", b"abcd"].concat();
    assert_eq!(look(&[&trak[..], &trak].concat()), [2, 0]);
    assert_eq!(look(&[&long(16)[..], &trak].concat()), [1, 1]);
    for size in [0, 15, 29, 1 << 62, u64::MAX] {
        assert_eq!(look(&[&long(size)[..], &trak].concat()), [0, 0], "{size}");
    }
    // 0: up to the end.
    assert_eq!(
        look(&[&trak[..], &0u32.to_be_bytes(), b"free", b"xyz"].concat()),
        [1, 1]
    );
    assert_eq!(look(&trak[..7]), [0, 0]);
    assert_eq!(box_at(-1, 0, 100), None);
    assert_eq!(box_at(-1, i64::MIN, i64::MAX), None);
}

#[test]
fn a_read_is_whole_or_none() {
    let folder = Folder::new();
    folder.write("a", b"0123456789");
    let file = std::fs::File::open(folder.path("a")).unwrap();
    let mut to = [0; 4];
    assert!(read_at(file.as_raw_fd(), 6, &mut to));
    assert_eq!(&to, b"6789");
    assert!(!read_at(file.as_raw_fd(), 7, &mut to));
    assert!(!read_at(file.as_raw_fd(), -1, &mut to));
    assert!(read_at(-1, 0, &mut []));
}

#[test]
fn samples_behind_the_files_end_have_no_place() {
    let runs = [
        ChunkRun {
            first: 1,
            samples: 2,
        },
        ChunkRun {
            first: 3,
            samples: u32::MAX,
        },
    ];
    let sizes = [10, 20, 30, 40, 5, u32::MAX, 1];
    let chunks = [100, u64::MAX, 900];
    assert_eq!(
        sample_offsets(&chunks, &runs, &sizes, 1000),
        [100, 110, -1, -1, 900, -1, -1]
    );
    assert_eq!(sample_offsets(&chunks, &[], &sizes, 1000), [0; 0]);
    assert_eq!(sample_offsets(&chunks, &runs, &sizes, -1), [0; 0]);
    assert_eq!(
        sample_offsets(
            &chunks,
            &[ChunkRun {
                first: 0,
                samples: 0
            }],
            &sizes,
            1000
        ),
        [0; 0]
    );
}

#[test]
fn numbers_are_held_within_their_bounds() {
    assert_eq!(table_entries(5, 100, 8, 8), 5);
    assert_eq!(table_entries(u32::MAX, i64::MAX, i64::MIN, 1), 100_000);
    assert_eq!(table_entries(5, 8, 8, 8), 0);
    assert_eq!(table_entries(5, 100, 8, 0), 0);
    assert_eq!(ticks_to_ns(i64::MAX, 1, 1), -1);
    assert_eq!(ticks_to_ns(i64::MAX, 0, 1000), -1);
    assert_eq!(ticks_to_ns(-2, 1, 1000), -1);
    assert_eq!(ticks_to_ns(2, 1, 1000), 3000);
    assert_eq!(style_int(b"99999999999999999999", -5, 7), 7);
    assert_eq!(style_int(b"x", -5, 7), 0);
    assert_eq!(style_float(b"inf", 0.0, 10.0), 0.0);
    assert_eq!(style_float(b" -1e99", -3.0, 10.0), -3.0);
    assert_eq!(style_float(b"\t.5pt", 0.0, 10.0), 0.5);
}
