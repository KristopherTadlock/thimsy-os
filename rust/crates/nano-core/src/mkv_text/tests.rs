// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

#[test]
fn a_number_has_the_length_that_its_first_byte_says() {
    assert_eq!(ebml_number(&[0x81, 9], false), Some((1, &[9][..])));
    assert_eq!(ebml_number(&[0x40, 0x02], false), Some((2, &[][..])));
    assert_eq!(
        ebml_number(&[0x1a, 0x45, 0xdf, 0xa3], true),
        Some((0x1a45_dfa3, &[][..]))
    );
    assert_eq!(
        ebml_number(&[1, 0, 0, 0, 0, 0, 0, 5], false),
        Some((5, &[][..]))
    );
    assert_eq!(ebml_number(&[1, 0, 0], false), None);
    assert_eq!(ebml_number(&[0; 9], false), None);
    assert_eq!(ebml_number(&[], true), None);
}

#[test]
fn an_element_that_does_not_fit_ends_the_list() {
    let mut elements = elements(&[0xec, 0x81, 7, 0xec, 0x82, 7]);
    let first = elements.next().unwrap();
    assert_eq!((first.id, first.payload), (0xec, &[7][..]));
    assert!(elements.next().is_none());
    // One of 2^56 - 1 bytes.
    assert!(
        super::elements(&[0xec, 1, 255, 255, 255, 255, 255, 255, 255])
            .next()
            .is_none()
    );
}

#[test]
fn a_block_that_grows_without_end_is_refused() {
    // A megabyte of zeros as zlib packs it.
    let head = [
        0x78, 0xda, 0xed, 0xc1, 0x31, 0x01, 0, 0, 0, 0xc2, 0xa0, 0xf5, 0x4f, 0x6d, 0x08, 0x5f, 0xa0,
    ];
    let zeros = [&head[..], &[0; 1016], &[0x3e, 0x03, 0, 0xf0, 0, 0x01]].concat();
    let packing = Packing {
        known: true,
        zlib: true,
        front: Vec::new(),
    };
    assert_eq!(unpack(&packing, &zeros, 1 << 20), Ok(vec![0; 1 << 20]));
    assert_eq!(unpack(&packing, &zeros, 4096), Err(zeros));
    assert_eq!(unpack(&packing, b"", 4096), Err(Vec::new()));
}

#[test]
fn a_block_gets_its_front_back() {
    let packing = Packing {
        known: true,
        zlib: false,
        front: b"Dia".to_vec(),
    };
    assert_eq!(unpack(&packing, b"logue", 8), Ok(b"Dialogue".to_vec()));
    assert_eq!(unpack(&packing, b"logue", 7), Err(b"Dialogue".to_vec()));
}

#[test]
fn references_are_read_once() {
    assert_eq!(vtt_text(b"&amp;lt; &lt;&LT;&"), b"&lt; <&LT;&");
    assert_eq!(
        cue_of(b"D_WEBVTT/SUBTITLES", b"1\n\nText\nmore"),
        b"Text\nmore"
    );
    assert_eq!(cue_of(b"D_WEBVTT/SUBTITLES", b"1\nText"), b"");
    assert_eq!(cue_of(b"S_TEXT/WEBVTT", b"1\nText"), b"1\nText");
}
