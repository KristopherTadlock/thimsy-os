// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontIndex.h: the file nano-fonts.idx, which says what is in the fonts that Nano opens only when a text needs
//! them.
//!
//! The menu asks it for each letter that it has not drawn yet, so the C++ keeps the file's bytes and looks the characters
//! up in them. This reads the file and says where in it the tables are, each of them checked: a lookup cannot leave the
//! file, nor go wrong in a table out of order. It makes such a file, too.
//!
//! All numbers are little-endian. At the start: a magic number, the version, the size, the CRC-32 of what follows it, the
//! number of fonts and that of parts. Then the fonts, the parts, and the tables of the fonts' characters.

/// "NFIX".
const MAGIC: u32 = 0x5849_464e;
const VERSION: u32 = 1;
const HEADER: usize = 24;
/// Where what the CRC is of begins.
const SUMMED: usize = 16;
/// Characters that follow one another and are equally wide: the first (32 bits), how many, how wide (16 bits each).
const RUN: usize = 8;
/// A page of a part's characters: its number (16 bits) and a bit for each of its 256.
const PAGE: usize = 34;

/// zlib's CRC-32; `crc`: of the bytes before these.
pub fn crc32(data: &[u8], crc: u32) -> u32 {
    const TABLE: [u32; 256] = {
        let mut table = [0; 256];
        let mut i = 0;
        while i < 256 {
            let mut c = i as u32;
            let mut bit = 0;
            while bit < 8 {
                c = if c & 1 != 0 {
                    0xedb8_8320 ^ (c >> 1)
                } else {
                    c >> 1
                };
                bit += 1;
            }
            table[i] = c;
            i += 1;
        }
        table
    };
    !data.iter().fold(!crc, |crc, &byte| {
        TABLE[usize::from(crc as u8 ^ byte)] ^ (crc >> 8)
    })
}

/// Bytes of a font file.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Range {
    pub off: u32,
    pub len: u32,
}
crate::wire_struct!(Range { off, len });

impl Range {
    pub fn new(off: u32, len: u32) -> Self {
        Self { off, len }
    }

    pub fn end(self) -> u64 {
        u64::from(self.off) + u64::from(self.len)
    }
}

/// Sorts them, and joins those with at most `gap` bytes between them. Those of no bytes are left out.
pub fn joined(mut ranges: Vec<Range>, gap: u32) -> Vec<Range> {
    ranges.sort_by_key(|r| r.off);
    ranges.retain(|r| r.len != 0);
    let mut out: Vec<Range> = Vec::new();
    for r in ranges {
        match out.last_mut() {
            Some(last) if u64::from(r.off) <= last.end() + u64::from(gap) => {
                let end = last.end().max(r.end());
                last.len = u32::try_from(end - u64::from(last.off)).unwrap_or(u32::MAX);
            }
            _ => out.push(r),
        }
    }
    out
}

/// How a font is read (nanofont::Mode).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Mode {
    #[default]
    Whole,
    Ranges,
    Recorded,
}
crate::wire_enum!(Mode {
    Whole = 0,
    Ranges = 1,
    Recorded = 2
});

/// What a part of the pack is for (nanofont::PartKind).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PartKind {
    Japanese,
    Korean,
    Simplified,
    Traditional,
    Symbols,
}
crate::wire_enum!(PartKind {
    Japanese = 0,
    Korean = 1,
    Simplified = 2,
    Traditional = 3,
    Symbols = 4
});

/// A face as the file has it. `runs`: where its characters are, and how many runs. Faces with the same ones share them.
#[derive(Debug, PartialEq)]
pub struct Face {
    pub number: i32,
    pub units_per_em: i32,
    pub runs: u32,
    pub run_count: u32,
    pub open: Vec<Range>,
    pub keep: Vec<Range>,
}
crate::wire_struct!(Face {
    number,
    units_per_em,
    runs,
    run_count,
    open,
    keep
});

#[derive(Debug, PartialEq)]
pub struct Font {
    pub name: Vec<u8>,
    pub size: u32,
    pub head_len: u32,
    pub head_crc: u32,
    pub mode: Mode,
    pub faces: Vec<Face>,
}
crate::wire_struct!(Font {
    name,
    size,
    head_len,
    head_crc,
    mode,
    faces
});

/// `pages`: where the pages of its characters are, in rising order or not: a page that is out of order is not found.
#[derive(Debug, PartialEq)]
pub struct Part {
    pub kind: PartKind,
    pub font: i32,
    pub faces: u32,
    pub off: u32,
    pub len: u32,
    pub crc: u32,
    pub chars: u32,
    pub pages: u32,
    pub page_count: u32,
}
crate::wire_struct!(Part {
    kind,
    font,
    faces,
    off,
    len,
    crc,
    chars,
    pages,
    page_count
});

#[derive(Debug, Default, PartialEq)]
pub struct Index {
    pub fonts: Vec<Font>,
    pub parts: Vec<Part>,
}
crate::wire_struct!(Index { fonts, parts });

const CUT: &str = "cut short inside";

/// Reads the file's numbers one after another.
struct Cursor<'a> {
    file: &'a [u8],
    at: usize,
}

impl<'a> Cursor<'a> {
    fn take(&mut self, count: usize) -> Result<&'a [u8], &'static str> {
        let taken = self.file[self.at..].get(..count).ok_or(CUT)?;
        self.at += count;
        Ok(taken)
    }

    fn number(&mut self) -> Result<u32, &'static str> {
        self.take(4).map(u32_at_start)
    }

    fn signed(&mut self) -> Result<i32, &'static str> {
        self.number().map(u32::cast_signed)
    }

    /// How many things follow, of at least `each` bytes. More than there is room for is damage, and no reason to ask for
    /// the memory.
    fn count(&mut self, each: usize) -> Result<usize, &'static str> {
        let count = self.number()? as usize;
        if count > (self.file.len() - self.at) / each {
            return Err(CUT);
        }
        Ok(count)
    }

    fn align(&mut self) -> Result<(), &'static str> {
        self.take(self.at.next_multiple_of(4) - self.at).map(drop)
    }

    /// Ranges of a file of this size, in rising order and none over another.
    fn ranges(&mut self, file_size: u32) -> Result<Vec<Range>, &'static str> {
        let mut end = 0;
        (0..self.count(8)?)
            .map(|_| {
                let range = Range::new(self.number()?, self.number()?);
                let after = u64::from(range.off) >= end;
                if !after || range.len == 0 || range.end() > u64::from(file_size) {
                    return Err("a face's ranges");
                }
                end = range.end();
                Ok(range)
            })
            .collect()
    }

    /// The place and number of a face's runs, which are in rising order and none over another.
    fn runs(&mut self) -> Result<(u32, u32), &'static str> {
        const WRONG: &str = "a face's characters";
        let (at, count) = (self.number()?, self.number()?);
        let table = self.file.get(at as usize..).ok_or(WRONG)?;
        if at % 4 != 0 || count as usize > table.len() / RUN {
            return Err(WRONG);
        }
        let mut next = 0;
        for run in table.chunks_exact(RUN).take(count as usize) {
            let first = u32_at_start(run);
            let count = u16::from_le_bytes([run[4], run[5]]);
            if first < next || count == 0 || first > 0x10_ffff {
                return Err(WRONG);
            }
            next = first + u32::from(count);
        }
        Ok((at, count))
    }

    fn face(&mut self, file_size: u32) -> Result<Face, &'static str> {
        let (number, units_per_em) = (self.signed()?, self.signed()?);
        let (runs, run_count) = self.runs()?;
        if units_per_em < 0 {
            return Err("a face's ranges");
        }
        Ok(Face {
            number,
            units_per_em,
            runs,
            run_count,
            open: self.ranges(file_size)?,
            keep: self.ranges(file_size)?,
        })
    }

    fn font(&mut self) -> Result<Font, &'static str> {
        const WRONG: &str = "a font's entry";
        let name = self.count(1)?;
        let name = self.take(name)?.to_vec();
        self.align()?;
        let (size, head_len, head_crc) = (self.number()?, self.number()?, self.number()?);
        let mode = match self.number()? {
            0 => Mode::Whole,
            1 => Mode::Ranges,
            2 => Mode::Recorded,
            _ => return Err(WRONG),
        };
        if head_len == 0 || head_len > size {
            return Err(WRONG);
        }
        let faces = self.count(4)?;
        if faces == 0 {
            return Err("a font without faces");
        }
        Ok(Font {
            name,
            size,
            head_len,
            head_crc,
            mode,
            faces: (0..faces)
                .map(|_| self.face(size))
                .collect::<Result<_, _>>()?,
        })
    }

    fn part(&mut self, fonts: usize) -> Result<Part, &'static str> {
        const WRONG: &str = "a part's entry";
        let kind = match self.number()? {
            0 => PartKind::Japanese,
            1 => PartKind::Korean,
            2 => PartKind::Simplified,
            3 => PartKind::Traditional,
            4 => PartKind::Symbols,
            _ => return Err(WRONG),
        };
        let font = self.number()?;
        if font as usize >= fonts {
            return Err(WRONG);
        }
        let mut part = Part {
            kind,
            font: font.cast_signed(),
            faces: self.number()?,
            off: self.number()?,
            len: self.number()?,
            crc: self.number()?,
            chars: self.number()?,
            pages: 0,
            page_count: 0,
        };
        let pages = self.count(PAGE)?;
        part.page_count = pages as u32;
        part.pages = self.at as u32;
        self.take(pages * PAGE)?;
        self.align()?;
        Ok(part)
    }
}

/// The number that `bytes` begins with; there are four or more.
fn u32_at_start(bytes: &[u8]) -> u32 {
    let mut number = [0; 4];
    number.copy_from_slice(&bytes[..4]);
    u32::from_le_bytes(number)
}

/// What the file says. Err: what is wrong with it, for the log.
pub fn parse(file: &[u8]) -> Result<Index, &'static str> {
    if file.len() < HEADER {
        return Err("too short");
    }
    let mut from = Cursor { file, at: 0 };
    if from.number()? != MAGIC {
        return Err("not a font index");
    }
    if from.number()? != VERSION {
        return Err("another version");
    }
    if from.number()? as usize != file.len() {
        return Err("cut short");
    }
    if from.number()? != crc32(&file[SUMMED..], 0) {
        return Err("damaged");
    }
    let (fonts, parts) = (from.count(4)?, from.count(4)?);
    Ok(Index {
        fonts: (0..fonts).map(|_| from.font()).collect::<Result<_, _>>()?,
        parts: (0..parts)
            .map(|_| from.part(fonts))
            .collect::<Result<_, _>>()?,
    })
}

/// Runs of characters in rising order, each with its width, as they stand in the file.
pub fn runs_of(chars: &[(u32, i32)]) -> Vec<u8> {
    let mut runs: Vec<(u32, u16, i16)> = Vec::new();
    for &(c, advance) in chars {
        match runs.last_mut() {
            Some((first, count, wide))
                if c == first.wrapping_add(u32::from(*count))
                    && advance == i32::from(*wide)
                    && *count < u16::MAX =>
            {
                *count += 1;
            }
            _ => runs.push((c, 1, advance as i16)),
        }
    }
    let bytes = |(first, count, wide): (u32, u16, i16)| {
        let [a, b, c, d] = first.to_le_bytes();
        let ([e, f], [g, h]) = (count.to_le_bytes(), wide.to_le_bytes());
        [a, b, c, d, e, f, g, h]
    };
    runs.into_iter().flat_map(bytes).collect()
}

/// A face to be written. `runs`: those of [`runs_of`].
pub struct NewFace {
    pub number: i32,
    pub units_per_em: i32,
    pub runs: Vec<u8>,
    pub open: Vec<Range>,
    pub keep: Vec<Range>,
}
crate::wire_struct!(NewFace {
    number,
    units_per_em,
    runs,
    open,
    keep
});

pub struct NewFont {
    pub name: Vec<u8>,
    pub size: u32,
    pub head_len: u32,
    pub head_crc: u32,
    pub mode: Mode,
    pub faces: Vec<NewFace>,
}
crate::wire_struct!(NewFont {
    name,
    size,
    head_len,
    head_crc,
    mode,
    faces
});

pub struct NewPart {
    pub kind: PartKind,
    pub font: i32,
    pub faces: u32,
    pub off: u32,
    pub len: u32,
    pub crc: u32,
    pub chars: Vec<u32>,
}
crate::wire_struct!(NewPart {
    kind,
    font,
    faces,
    off,
    len,
    crc,
    chars
});

#[derive(Default)]
struct Out(Vec<u8>);

impl Out {
    fn number(&mut self, number: u32) {
        self.0.extend_from_slice(&number.to_le_bytes());
    }

    fn align(&mut self) {
        self.0.resize(self.0.len().next_multiple_of(4), 0);
    }

    fn put(&mut self, at: usize, number: u32) {
        self.0[at..at + 4].copy_from_slice(&number.to_le_bytes());
    }
}

/// The pages of these characters.
fn pages_of(chars: &[u32]) -> Vec<u8> {
    let mut pages = Vec::new();
    for page in chars.chunk_by(|a, b| a >> 8 == b >> 8) {
        let mut bits = [0u8; PAGE];
        bits[..2].copy_from_slice(&((page[0] >> 8) as u16).to_le_bytes());
        for &c in page {
            bits[2 + (c as usize & 0xff) / 8] |= 1 << (c & 7);
        }
        pages.extend_from_slice(&bits);
    }
    pages
}

/// The file.
pub fn bytes(fonts: &[NewFont], parts: &[NewPart]) -> Vec<u8> {
    let mut out = Out(vec![0; SUMMED]);
    out.number(fonts.len() as u32);
    out.number(parts.len() as u32);
    // The faces' characters, and where each face's entry names their place.
    let mut tables: Vec<(&[u8], Vec<usize>)> = Vec::new();
    for font in fonts {
        out.number(font.name.len() as u32);
        out.0.extend_from_slice(&font.name);
        out.align();
        out.number(font.size);
        out.number(font.head_len);
        out.number(font.head_crc);
        out.number(font.mode as u32);
        out.number(font.faces.len() as u32);
        for face in &font.faces {
            out.number(face.number.cast_unsigned());
            out.number(face.units_per_em.cast_unsigned());
            let named = out.0.len();
            match tables.iter_mut().find(|t| t.0 == face.runs) {
                Some(table) => table.1.push(named),
                None => tables.push((&face.runs, vec![named])),
            }
            out.number(0);
            out.number((face.runs.len() / RUN) as u32);
            for list in [&face.open, &face.keep] {
                out.number(list.len() as u32);
                for range in list {
                    out.number(range.off);
                    out.number(range.len);
                }
            }
        }
    }
    for part in parts {
        out.number(part.kind as u32);
        out.number(part.font.cast_unsigned());
        for number in [part.faces, part.off, part.len, part.crc] {
            out.number(number);
        }
        let mut chars = part.chars.clone();
        chars.sort_unstable();
        chars.dedup();
        out.number(chars.len() as u32);
        let pages = pages_of(&chars);
        out.number((pages.len() / PAGE) as u32);
        out.0.extend_from_slice(&pages);
        out.align();
    }
    for (runs, named) in tables {
        let place = out.0.len() as u32;
        for at in named {
            out.put(at, place);
        }
        out.0.extend_from_slice(runs);
    }
    out.put(0, MAGIC);
    out.put(4, VERSION);
    out.put(8, out.0.len() as u32);
    out.put(12, crc32(&out.0[SUMMED..], 0));
    out.0
}

#[cfg(test)]
mod tests;
