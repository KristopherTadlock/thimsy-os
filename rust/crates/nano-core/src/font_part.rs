// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The parts of nano-fonts.pack (nano/NanoFontStore.h, FontBlock): ranges of one font file with their bytes.
//!
//! In a part, and in memory: how many ranges, then for each its place in the font file and its place among the bytes, and
//! one more such pair that ends the last range, then the bytes. All numbers are of 32 bits, little-endian.
//!
//! The C++ keeps the bytes and looks a place up in them: FreeType reads some of them several times for each letter that it
//! draws.

use crate::font_index::Range;

/// The two places of a range.
const ENTRY: usize = 8;
/// The place in the file of the pair that ends the last range.
const END: u32 = u32::MAX;

/// How many ranges a part of the pack has. None: it is none, and a lookup in it could leave it.
pub fn ranges_in(part: &[u8]) -> Option<u32> {
    let number = |bytes: &[u8]| bytes.iter().rev().fold(0, |n, &b| n << 8 | u32::from(b));
    let (count, rest) = part.split_at_checked(4)?;
    let count = number(count);
    let (table, bytes) = rest.split_at_checked(ENTRY.checked_mul(count as usize + 1)?)?;
    // Where a range is in the font file, and where among the bytes. It ends there where the next one begins.
    let mut entries = table
        .chunks_exact(ENTRY)
        .map(|e| (number(&e[..4]), number(&e[4..])));
    let (mut off, mut pos) = entries.next()?;
    if pos != 0 {
        return None;
    }
    for (i, (next_off, next_pos)) in (1..=count).zip(entries) {
        let end = off.checked_add(next_pos.checked_sub(pos)?)?;
        if next_pos == pos || i < count && next_off < end {
            return None;
        }
        (off, pos) = (next_off, next_pos);
    }
    (pos as usize == bytes.len()).then_some(count)
}

/// What is in front of the bytes of these ranges, and how long it is with them. None: they are not in rising order, or
/// one is in another or empty.
pub fn head_for(ranges: &[Range]) -> Option<(Vec<u8>, u64)> {
    let in_order = |pair: &[Range]| pair[0].end() <= u64::from(pair[1].off);
    if ranges.iter().any(|r| r.len == 0) || !ranges.windows(2).all(in_order) {
        return None;
    }
    let mut head = u32::try_from(ranges.len()).ok()?.to_le_bytes().to_vec();
    let mut pos = 0u32;
    for range in ranges {
        head.extend_from_slice(&range.off.to_le_bytes());
        head.extend_from_slice(&pos.to_le_bytes());
        pos = pos.checked_add(range.len)?;
    }
    head.extend_from_slice(&END.to_le_bytes());
    head.extend_from_slice(&pos.to_le_bytes());
    let size = head.len() as u64 + u64::from(pos);
    Some((head, size))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn part(ranges: &[Range]) -> Vec<u8> {
        let (mut part, size) = head_for(ranges).unwrap();
        part.resize(size as usize, 7);
        part
    }

    #[test]
    fn a_part_has_what_it_was_made_of() {
        let all = [
            Range::new(5, 3),
            Range::new(8, 1),
            Range::new(u32::MAX - 1, 1),
        ];
        for count in 0..=all.len() {
            assert_eq!(ranges_in(&part(&all[..count])), Some(count as u32));
        }
    }

    #[test]
    fn ranges_out_of_order_make_none() {
        let two = |a, b| head_for(&[a, b]).is_none();
        assert!(two(Range::new(5, 3), Range::new(7, 1)));
        assert!(two(Range::new(5, 3), Range::new(1, 1)));
        assert!(two(Range::new(5, 0), Range::new(7, 1)));
        assert!(two(Range::new(u32::MAX, 1), Range::new(0, 1)));
    }

    #[test]
    fn a_part_cut_short_or_with_a_wrong_number_is_none() {
        let whole = part(&[Range::new(5, 3), Range::new(8, 1)]);
        for size in 0..whole.len() {
            assert_eq!(ranges_in(&whole[..size]), None, "{size}");
        }
        for at in [0, 8, 16, 24] {
            for byte in [2, 4, 9, 0xff] {
                let mut wrong = whole.clone();
                if wrong[at] != byte {
                    wrong[at] = byte;
                    wrong[at + 3] = byte;
                    assert_eq!(ranges_in(&wrong), None, "{at} {byte}");
                }
            }
        }
        assert_eq!(ranges_in(&[0xff; 64]), None);
    }
}
