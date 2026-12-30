// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

/// With the parity that line 21 has.
fn odd(c: u8) -> u8 {
    if c.count_ones().is_multiple_of(2) {
        c | 0x80
    } else {
        c
    }
}

/// A picture's captions with these pairs, all in one field.
fn picture(field: u8, pairs: &[[u8; 2]]) -> Vec<u8> {
    let mut out = vec![0x40 | pairs.len() as u8, 0xff];
    for pair in pairs {
        out.extend([0xfc | field, odd(pair[0]), odd(pair[1])]);
    }
    out.push(0xff);
    out
}

#[test]
fn a_caption_that_pops_up_is_shown_whole_and_then_erased() {
    let mut decoder = Decoder::new(0);
    let row = [0x14, 0x70]; // the last row
    assert!(!decoder.feed(&picture(0, &[[0x14, 0x20], row, *b"Hi", *b"! "]), 1.0));
    assert!(decoder.cues().is_empty());
    assert!(decoder.feed(&picture(0, &[[0x14, 0x2f]]), 2.0));
    assert!(decoder.feed(&picture(0, &[[0x14, 0x2c]]), 5.0));
    assert_eq!(
        decoder.cues(),
        [Cue {
            start: 2.0,
            end: 5.0,
            text: b"Hi!".to_vec()
        }]
    );
    assert!(decoder.saw_data() && decoder.has_captions());
}

#[test]
fn rows_roll_up() {
    let mut decoder = Decoder::new(3);
    // The second channel of the second field; carriage returns between.
    let codes = [
        [0x1c, 0x25],
        [0x1c, 0x70],
        *b"a ",
        [0x1c, 0x2d],
        *b"b ",
        [0x1c, 0x2d],
        *b"c ",
    ];
    assert!(decoder.feed(&picture(1, &codes), 1.0));
    assert_eq!(decoder.cues().last().unwrap().text, b"b\nc");
    assert_eq!(decoder.channel(), 3);
}

#[test]
fn another_channel_and_another_field_are_left_out() {
    let mut decoder = Decoder::new(0);
    let codes = [[0x14, 0x29], *b"no"];
    assert!(!decoder.feed(&picture(1, &codes), 1.0));
    assert!(!decoder.saw_data());
    assert!(!decoder.feed(&picture(0, &[[0x1c, 0x29], *b"no"]), 1.0));
    assert!(decoder.saw_data() && !decoder.has_captions());
}

#[test]
fn a_cut_or_strange_picture_says_nothing() {
    let whole = picture(0, &[[0x14, 0x29], *b"ab"]);
    for end in 0..whole.len() {
        assert!(!Decoder::new(0).feed(&whole[..end], 1.0));
    }
    assert!(Decoder::new(0).feed(&whole, 1.0));
    let mut off = whole.clone();
    off[0] &= !0x40;
    assert!(!Decoder::new(0).feed(&off, 1.0));
}

/// Every control code in every mode, from the last place of a row.
#[test]
fn no_code_leaves_the_screen() {
    for mode in [0x20, 0x25, 0x26, 0x27, 0x29, 0x2b] {
        let mut decoder = Decoder::new(0);
        for first in 0..0x20 {
            for second in 0..0x80 {
                decoder.feed(
                    &picture(
                        0,
                        &[[0x14, mode], [0x11, 0x5e], [first, second], [first, second]],
                    ),
                    1.0,
                );
                decoder.feed(&picture(0, &[*b"xx"; 20]), 1.0);
            }
        }
        assert!(decoder.cues().len() <= MOST_CUES);
    }
}

#[test]
fn every_code_has_a_character() {
    assert_eq!(character(b'a'), 'a');
    assert_eq!(character(0x80), '®');
    assert_eq!(character(0xcf), '┘');
    assert_eq!(character(0xd0), '?');
    assert_eq!(character(0x1f), '?');
}
