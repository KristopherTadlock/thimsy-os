// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::os::unix::fs::MetadataExt;

use super::*;
use crate::testing::Folder;

fn ring(is_radio: bool) -> (Folder, Ring) {
    let folder = Folder::new();
    let ring = Ring::new(&folder.at(""), is_radio).unwrap();
    assert_eq!(folder.names(), [""; 0], "its name is gone at once");
    (folder, ring)
}

fn read(ring: &Ring, at: i64, size: usize) -> (i64, Vec<u8>) {
    let mut to = vec![0; size];
    let count = ring.read(at, &mut to, || false);
    to.truncate(usize::try_from(count).unwrap_or(0));
    (count, to)
}

#[test]
fn a_read_waits_for_its_bytes() {
    let (_folder, ring) = ring(false);
    std::thread::scope(|scope| {
        let reader = scope.spawn(|| read(&ring, 3, 8));
        std::thread::sleep(Duration::from_millis(20));
        ring.write(b"abc").unwrap();
        ring.write(b"def").unwrap();
        assert!(reader.join().unwrap().1.starts_with(b"d"));
    });
    assert_eq!(read(&ring, 0, 0).0, 0);
    ring.end();
    assert_eq!(read(&ring, 4, 8), (2, b"ef".to_vec()));
    for at in [6, 7, i64::MAX] {
        assert_eq!(read(&ring, at, 8).0, -1);
    }
    assert_eq!(read(&ring, -1, 8).0, -1);
}

#[test]
fn a_station_is_read_in_whole_pieces() {
    let (_folder, ring) = ring(true);
    ring.write(b"abc").unwrap();
    std::thread::scope(|scope| {
        let reader = scope.spawn(|| read(&ring, 0, 6));
        std::thread::sleep(Duration::from_millis(50));
        ring.write(b"def").unwrap();
        assert_eq!(reader.join().unwrap().1, b"abcdef");
    });
}

#[test]
fn a_reader_that_is_stopped_answers_at_once() {
    let (_folder, ring) = ring(false);
    ring.write(b"abc").unwrap();
    assert_eq!(ring.read(0, &mut [0; 3], || true), -1);
}

#[test]
fn what_was_read_is_given_back() {
    let (_folder, ring) = ring(true);
    let piece = vec![b'x'; MIB as usize];
    for number in 0..40 {
        assert!(ring.write(&piece).unwrap());
        assert_eq!(read(&ring, number * MIB, piece.len()).0, MIB);
    }
    let given_back = ring.given_back.load(SeqCst);
    assert!(
        given_back >= 40 * MIB - KEPT_BEHIND - STEP - MIB,
        "{given_back}"
    );
    assert!(ring.file.metadata().unwrap().blocks() * 512 < 24 << 20);
    assert_eq!(read(&ring, 0, 4), (4, b"xxxx".to_vec()), "the head stays");
    assert_eq!(
        read(&ring, KEPT_HEAD - 2, 4),
        (2, b"xx".to_vec()),
        "never zeros"
    );
    assert_eq!(read(&ring, KEPT_HEAD, 4).0, -1);
    assert_eq!(read(&ring, given_back, 4), (4, b"xxxx".to_vec()));
}

#[test]
fn a_reader_that_is_far_behind_holds_the_stream() {
    let (_folder, ring) = ring(false);
    ring.wait_for_reader(None, || false);
    ring.produced.store(MOST_AHEAD + 1, SeqCst);
    let begun = Instant::now();
    ring.wait_for_reader(Some(begun), || begun.elapsed() > Duration::from_millis(60));
    assert!(begun.elapsed() > Duration::from_millis(60) && ring.missed());
}

#[test]
fn a_folder_that_is_not_there_is_told() {
    let path = Ring::new(b"/none/here", false).unwrap_err();
    assert!(path.starts_with(b"/none/here/nano_hls_"));
}
