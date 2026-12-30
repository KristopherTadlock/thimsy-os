// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What nano/NanoFontStream.h asks of a font file before FreeType opens it: where its tables are, and which of its bytes
//! every letter needs. A file can be any that a theme brings, so each number of it may be wrong.

use crate::font_index::{Range, joined};

/// No font file is larger; a damaged size must not ask for the memory.
const LARGEST: u64 = 64 * 1024 * 1024;
/// The longest dictionary of an outline table that is read.
const DICTIONARY: u64 = 4096;

/// Reads so many bytes from a place in the file. None: they did not all come.
type Read<'a> = &'a mut dyn FnMut(u32, u32) -> Option<Vec<u8>>;

struct FontFile<'a> {
    size: u64,
    read: Read<'a>,
}

/// A big-endian number of at most four bytes.
fn number(bytes: &[u8]) -> u32 {
    bytes.iter().fold(0, |n, &b| n << 8 | u32::from(b))
}

struct Table {
    name: [u8; 4],
    off: u32,
    len: u32,
}

fn find<'a>(tables: &'a [Table], name: &[u8; 4]) -> Option<&'a Table> {
    tables.iter().find(|t| t.name == *name)
}

impl<'a> FontFile<'a> {
    /// `size`: below zero where the file has none.
    fn new(size: i64, read: Read<'a>) -> Option<Self> {
        let size = u64::try_from(size).ok()?;
        (12..=LARGEST)
            .contains(&size)
            .then_some(Self { size, read })
    }

    fn get(&mut self, off: u64, count: u32) -> Option<Vec<u8>> {
        if off.checked_add(count.into())? > self.size {
            return None;
        }
        let bytes = (self.read)(u32::try_from(off).ok()?, count)?;
        (bytes.len() == count as usize).then_some(bytes)
    }

    fn number(&mut self, off: u64, bytes: u32) -> Option<u32> {
        self.get(off, bytes).map(|b| number(&b))
    }

    /// Where the table directory of each face is. None: neither a TrueType nor an OpenType file.
    fn directories(&mut self) -> Option<Vec<u32>> {
        let head = self.get(0, 12)?;
        match &head[..4] {
            b"ttcf" => {
                let faces = number(&head[8..]);
                if !(1..=64).contains(&faces) {
                    return None;
                }
                let list = self.get(12, faces * 4)?;
                Some(list.chunks_exact(4).map(number).collect())
            }
            b"\0\x01\0\0" | b"OTTO" | b"true" => Some(vec![0]),
            _ => None,
        }
    }

    /// The tables of a directory that lie in the file, and where the directory ends.
    fn tables(&mut self, directory: u32) -> Option<(Vec<Table>, u64)> {
        let directory = u64::from(directory);
        let count = self.number(directory + 4, 2)?;
        let list = self.get(directory + 12, count * 16)?;
        let tables = list.chunks_exact(16).map(|t| Table {
            name: [t[0], t[1], t[2], t[3]],
            off: number(&t[8..12]),
            len: number(&t[12..16]),
        });
        let there = |t: &Table| u64::from(t.off) + u64::from(t.len) <= self.size;
        let tables = tables.filter(there).collect();
        Some((tables, directory + 12 + list.len() as u64))
    }

    /// A list in an outline table, whose count has so many bytes: how long its count, offset size and offsets are, and
    /// where its data ends.
    fn list(&mut self, at: u64, count_bytes: u32) -> Option<(u32, u64)> {
        let count = self.number(at, count_bytes)?;
        let offsets = at + u64::from(count_bytes) + 1;
        if count == 0 {
            return Some((count_bytes, offsets - 1));
        }
        let each = self.number(offsets - 1, 1)?;
        if !(1..=4).contains(&each) || count > 0xff_ffff {
            return None;
        }
        let head = count_bytes + 1 + (count + 1) * each;
        let last = self.number(offsets + u64::from(count) * u64::from(each), each)?;
        Some((head, at + u64::from(head) - 1 + u64::from(last)))
    }

    /// Where the letters' outlines are in an outline table. Some(None): it does not say.
    fn outlines(&mut self, table: &Table) -> Option<Option<Range>> {
        let head = self.get(table.off.into(), 5)?;
        let two = head[0] == 2;
        let mut at = u64::from(table.off) + u64::from(head[2]);
        let dictionary = if two {
            self.get(at, number(&head[3..]))?
        } else {
            at = self.list(at, 2)?.1; // after the font's name: a list of one dictionary
            let (head, end) = self.list(at, 2)?;
            let size = end - at;
            if size < u64::from(head) || size > DICTIONARY {
                return Some(None);
            }
            self.get(at + u64::from(head), size as u32 - head)?
        };
        let outlines = outlines_in(&dictionary);
        if outlines == 0 || outlines >= table.len {
            return Some(None);
        }
        let off = table.off + outlines;
        let (head, _) = self.list(off.into(), if two { 4 } else { 2 })?;
        Some(Some(Range::new(off, head)))
    }
}

/// Where a top dictionary says that the outlines are: its operator 17. 0: it does not.
fn outlines_in(dictionary: &[u8]) -> u32 {
    let mut last = 0;
    let mut rest = dictionary;
    while let Some((&b, more)) = rest.split_first() {
        rest = more;
        let mut skip = 0;
        last = match b {
            17 => return last,
            0..=21 => {
                skip = usize::from(b == 12);
                0
            }
            28 if more.len() >= 2 => {
                skip = 2;
                number(&more[..2])
            }
            29 if more.len() >= 4 => {
                skip = 4;
                number(&more[..4])
            }
            30 => {
                // A real number, to the half byte that ends it.
                let ends = |b: &u8| b & 0x0f == 0x0f || b >> 4 == 0x0f;
                skip = more.iter().position(ends).map_or(more.len(), |at| at + 1);
                last
            }
            247..=254 if !more.is_empty() => {
                skip = 1;
                if b < 251 {
                    (u32::from(b) - 247) * 256 + u32::from(more[0]) + 108
                } else {
                    0
                }
            }
            _ => u32::from(b).saturating_sub(139),
        };
        rest = rest.get(skip..).unwrap_or_default();
    }
    0
}

/// nanofont::FontLayout.
#[derive(Debug, PartialEq)]
pub struct Layout {
    /// The file's first bytes with every table directory in them.
    pub head_len: u32,
    pub faces: i32,
    /// Outlines in the CFF format, or pictures: no letter's reading touches another letter.
    pub ranges: bool,
}
crate::wire_struct!(Layout {
    head_len,
    faces,
    ranges
});

/// None: no such font, or not read.
pub fn layout(size: i64, read: Read) -> Option<Layout> {
    let mut file = FontFile::new(size, read)?;
    let directories = file.directories()?;
    let faces = directories.len();
    let mut head_len = if faces > 1 { 12 + faces as u64 * 4 } else { 12 };
    let mut ranges = true;
    for directory in directories {
        let (tables, end) = file.tables(directory)?;
        head_len = head_len.max(end);
        let has = |name| find(&tables, name).is_some();
        ranges &= !has(b"glyf") && (has(b"CFF ") || has(b"CFF2") || has(b"CBDT"));
    }
    Some(Layout {
        head_len: u32::try_from(head_len).ok()?,
        faces: faces as i32,
        ranges,
    })
}

/// What drawing any letter of a face reads beside the letter's own bytes: the widths, and where each outline is. Empty
/// where it was not read, too.
pub fn keep_ranges(size: i64, face: i32, read: Read) -> Vec<Range> {
    fn ranges(size: i64, face: i32, read: Read) -> Option<Vec<Range>> {
        let mut file = FontFile::new(size, read)?;
        let directories = file.directories()?;
        let directory = *directories.get(usize::try_from(face).ok()?)?;
        let (tables, _) = file.tables(directory)?;
        let widths = [b"hmtx", b"vmtx", b"HVAR"];
        let widths = widths.into_iter().filter_map(|name| find(&tables, name));
        let mut ranges: Vec<Range> = widths.map(|t| Range::new(t.off, t.len)).collect();
        if let Some(table) = find(&tables, b"CFF ").or_else(|| find(&tables, b"CFF2")) {
            ranges.extend(file.outlines(table)?);
        }
        Some(ranges)
    }
    joined(ranges(size, face, read).unwrap_or_default(), 0)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn reader(file: &[u8]) -> impl FnMut(u32, u32) -> Option<Vec<u8>> {
        |off, count| Some(file.get(off as usize..)?.get(..count as usize)?.to_vec())
    }

    /// A font of one face with these tables, one behind the other.
    fn font(tables: &[(&[u8; 4], &[u8])]) -> Vec<u8> {
        let mut file = b"OTTO\0".to_vec();
        file.push(tables.len() as u8);
        file.resize(12, 0);
        let mut at = 12 + tables.len() * 16;
        for (name, bytes) in tables {
            file.extend_from_slice(*name);
            file.extend_from_slice(&[0; 4]);
            file.extend_from_slice(&(at as u32).to_be_bytes());
            file.extend_from_slice(&(bytes.len() as u32).to_be_bytes());
            at += bytes.len();
        }
        for (_, bytes) in tables {
            file.extend_from_slice(bytes);
        }
        file
    }

    /// A CFF table whose outlines, two of them, begin at byte 16.
    const OUTLINES: &[u8] = &[
        1, 0, 4, 1, // its head
        0, 0, // no name
        0, 1, 1, 1, 3, 155, 17, // a dictionary: 16, operator 17
        0, 0, 0, // nothing
        0, 2, 1, 1, 3, 4, 9, 9, 9, // the outlines
    ];

    #[test]
    fn the_widths_and_the_places_of_the_outlines() {
        let file = font(&[(b"CFF ", OUTLINES), (b"hmtx", &[7; 10])]);
        let size = file.len() as i64;
        let layout = layout(size, &mut reader(&file));
        assert_eq!(
            layout,
            Some(Layout {
                head_len: 44,
                faces: 1,
                ranges: true
            })
        );
        let keep = keep_ranges(size, 0, &mut reader(&file));
        assert_eq!(
            keep,
            [
                Range::new(44 + 16, 6),
                Range::new(44 + OUTLINES.len() as u32, 10)
            ]
        );
        assert!(keep_ranges(size, 1, &mut reader(&file)).is_empty());
        assert!(keep_ranges(size, -1, &mut reader(&file)).is_empty());
    }

    #[test]
    fn what_is_no_font_and_what_was_not_read() {
        let file = font(&[(b"glyf", &[0; 4])]);
        assert!(
            !layout(file.len() as i64, &mut reader(&file))
                .unwrap()
                .ranges
        );
        for size in [-1, 0, 11, LARGEST as i64 + 1, i64::MAX] {
            assert_eq!(layout(size, &mut |_, _| Some(vec![0; 12])), None);
        }
        assert_eq!(layout(100, &mut |_, _| None), None);
        assert_eq!(layout(100, &mut |_, _| Some(vec![1; 12])), None);
    }

    #[test]
    fn any_byte_may_be_wrong() {
        let file = font(&[(b"CFF ", OUTLINES), (b"hmtx", &[7; 10])]);
        let size = file.len() as i64;
        for at in 0..file.len() {
            for byte in [0, 1, 2, 0x7f, 0xff] {
                let mut file = file.clone();
                file[at] = byte;
                layout(size, &mut reader(&file));
                for range in keep_ranges(size, 0, &mut reader(&file)) {
                    assert!(range.end() <= size as u64, "byte {at}: {range:?}");
                }
            }
        }
    }

    #[test]
    fn the_numbers_of_a_dictionary() {
        assert_eq!(outlines_in(&[28, 1, 2, 17]), 0x102);
        assert_eq!(outlines_in(&[29, 0, 1, 2, 3, 17]), 0x10203);
        assert_eq!(outlines_in(&[247, 0, 17]), 108);
        // A real number is no place, an operator between ends one.
        assert_eq!(outlines_in(&[150, 30, 0x12, 0x3f, 17]), 11);
        assert_eq!(outlines_in(&[150, 12, 7, 17]), 0);
        assert_eq!(outlines_in(&[150, 15]), 0);
        for cut in [&[28, 1][..], &[29, 1, 2, 3], &[30, 1], &[247], &[12], &[]] {
            assert_eq!(outlines_in(cut), 0);
        }
    }
}
