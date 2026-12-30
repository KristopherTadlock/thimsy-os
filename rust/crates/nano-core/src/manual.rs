// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Game manuals: which file is one, and the pages of a comic book manual (nano/NanoManual.h).

use std::cmp::Ordering;

use crate::archive::{Format, Shown, has_extension};

/// A decoded page is at most this long on either side, in pixels (kMaxPageDim).
const MAX_PAGE_SIDE: i32 = 4096;
/// And made from at most so many (kMaxSourcePixels).
const MAX_SOURCE_PIXELS: i64 = 24_000_000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    None,
    Pdf,
    Comic,
}
crate::wire_enum!(Kind { None = 0, Pdf = 1, Comic = 2 });

pub fn kind_of(path: &[u8]) -> Kind {
    if has_extension(path, ".pdf") {
        Kind::Pdf
    } else if comic_format(path) != Format::None {
        Kind::Comic
    } else {
        Kind::None
    }
}

/// The format that a comic book manual's name says.
pub fn comic_format(path: &[u8]) -> Format {
    let known = [
        (".cbz", Format::Zip),
        (".cb7", Format::SevenZip),
        (".cbr", Format::Rar),
    ];
    let found = known.iter().find(|known| has_extension(path, known.0));
    found.map_or(Format::None, |known| known.1)
}

/// The format that it is read as: `content`, what it begins with, where that says one.
pub fn comic_format_with(path: &[u8], content: Format) -> Format {
    match (comic_format(path), content) {
        (Format::None, _) => Format::None,
        (by_name, Format::None) => by_name,
        _ => content,
    }
}

/// Whether an entry is a page: a picture, not hidden (as macOS's "._" files are) and not in a __MACOSX folder.
pub fn is_page_name(path: &[u8]) -> bool {
    let mut parts = path.rsplit(|&c| c == b'/');
    let name = parts.next().unwrap_or(b"");
    !name.is_empty()
        && name[0] != b'.'
        && !parts.any(|folder| folder == b"__MACOSX")
        && [".png", ".jpg", ".jpeg", ".webp", ".gif"]
            .iter()
            .any(|extension| has_extension(name, extension))
}

/// How many of the first bytes are digits.
fn digits(text: &[u8]) -> usize {
    text.iter().take_while(|c| c.is_ascii_digit()).count()
}

/// Without the zeros in front, keeping the last digit: "007" and "7" are one number.
fn number(digits: &[u8]) -> &[u8] {
    let zeros = digits.iter().take_while(|&&c| c == b'0').count();
    &digits[zeros.min(digits.len() - 1)..]
}

/// Runs of digits as numbers, of any length, and letters in any case; '/' before all else, so that a folder's pages stay
/// together.
fn natural(mut a: &[u8], mut b: &[u8]) -> Ordering {
    // Past what both begin with, but for the digits at its end: names in one folder have much of it.
    let same = a.iter().zip(b).take_while(|(x, y)| x == y).count();
    let run = a[..same]
        .iter()
        .rev()
        .take_while(|c| c.is_ascii_digit())
        .count();
    (a, b) = (&a[same - run..], &b[same - run..]);
    // Some(byte), or None for '/', which sorts first.
    let folded = |c: u8| (c != b'/').then_some(c.to_ascii_lowercase());
    while let (Some((&first_a, rest_a)), Some((&first_b, rest_b))) =
        (a.split_first(), b.split_first())
    {
        let order = if first_a.is_ascii_digit() && first_b.is_ascii_digit() {
            let ((run_a, after_a), (run_b, after_b)) =
                (a.split_at(digits(a)), b.split_at(digits(b)));
            (a, b) = (after_a, after_b);
            let (x, y) = (number(run_a), number(run_b));
            // The longer one is the larger.
            x.len().cmp(&y.len()).then_with(|| x.cmp(y))
        } else {
            (a, b) = (rest_a, rest_b);
            folded(first_a).cmp(&folded(first_b))
        };
        if order.is_ne() {
            return order;
        }
    }
    a.len().min(1).cmp(&b.len().min(1))
}

/// Natural order; names that are equal in it go by their bytes.
pub fn natural_order(a: &[u8], b: &[u8]) -> Ordering {
    natural(a, b).then_with(|| a.cmp(b))
}

/// The pages among an archive's entries: its pictures that are not empty, links left out, in natural order, each name once.
pub fn comic_pages(entries: Vec<Shown>) -> Vec<Vec<u8>> {
    let is_page = |e: &Shown| !e.is_dir && !e.is_link && e.size > 0 && is_page_name(&e.path);
    let mut pages: Vec<Vec<u8>> = entries
        .into_iter()
        .filter(is_page)
        .map(|e| e.path)
        .collect();
    pages.sort_unstable_by(|a, b| natural_order(a, b));
    pages.dedup();
    pages
}

pub fn page_decodable(width: i32, height: i32) -> bool {
    width > 0 && height > 0 && i64::from(width) * i64::from(height) <= MAX_SOURCE_PIXELS
}

/// The size that a page is drawn at in a box: whole for zoom 0, as wide as the box for 1, twice that for 2.
pub fn page_size(page: (i32, i32), zoom: i32, in_box: (i32, i32)) -> (i32, i32) {
    let (width, height) = (page.0.max(1) as f32, page.1.max(1) as f32);
    let (box_width, box_height) = (in_box.0 as f32, in_box.1 as f32);
    let most = MAX_PAGE_SIDE as f32;
    let scale = match zoom {
        0 => (box_width / width).min(box_height / height),
        1 => box_width / width,
        _ => 2.0 * box_width / width,
    };
    let scale = scale.min((most / width).min(most / height));
    let side = |length: f32| ((length * scale).round() as i64 as i32).clamp(1, MAX_PAGE_SIDE);
    (side(width), side(height))
}

#[cfg(test)]
mod tests;
