// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Which subtitle tracks of a Matroska or WebM file the player can show, and the text of one of their blocks as the file
//! stores it (nano/NanoMkvText.h). Blocks are often packed with zlib: mkvmerge does it to text subtitles unless told
//! otherwise.

use nano_sys::zlib::{Format, Inflate, State};

use crate::bytes::find;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// Pictures (VobSub, PGS), or text not read here.
    None,
    Srt,
    Ass,
    Vtt,
}
crate::wire_enum!(Kind { None = 0, Srt = 1, Ass = 2, Vtt = 3 });

/// The kind of a track by its CodecID.
pub fn kind_of(codec: &[u8]) -> Kind {
    let has = |part: &[u8]| find(codec, part).is_some();
    if has(b"ASS") || has(b"SSA") {
        Kind::Ass
    } else if has(b"WEBVTT") {
        Kind::Vtt // S_TEXT/WEBVTT, and D_WEBVTT/SUBTITLES or /CAPTIONS
    } else if has(b"UTF8") || has(b"UTF-8") {
        Kind::Srt
    } else {
        Kind::None
    }
}

/// How a track's blocks are packed.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Packing {
    /// False: encrypted, or packed in a way that is not read here.
    pub known: bool,
    pub zlib: bool,
    /// The bytes every block begins with, stored once for the track.
    pub front: Vec<u8>,
}
crate::wire_struct!(Packing { known, zlib, front });

struct Element<'a> {
    id: u64,
    payload: &'a [u8],
}

/// An EBML number, and what follows it. An id keeps its length bits.
fn ebml_number(bytes: &[u8], id: bool) -> Option<(u64, &[u8])> {
    let &first = bytes.first()?;
    let zeros = first.leading_zeros();
    let (number, rest) = bytes.split_at_checked(zeros as usize + 1)?;
    if zeros > 7 {
        return None;
    }
    let first = if id { first } else { first & (0x7f >> zeros) };
    let number = number[1..]
        .iter()
        .fold(first.into(), |n: u64, &c| n << 8 | u64::from(c));
    Some((number, rest))
}

/// The elements of `bytes`, up to the end or one that does not fit.
fn elements(mut bytes: &[u8]) -> impl Iterator<Item = Element<'_>> {
    std::iter::from_fn(move || {
        let (id, rest) = ebml_number(bytes, true)?;
        let (size, rest) = ebml_number(rest, false)?;
        let (payload, rest) = rest.split_at_checked(usize::try_from(size).ok()?)?;
        bytes = rest;
        Some(Element { id, payload })
    })
}

impl Element<'_> {
    /// Its first eight bytes as a number.
    fn number(&self) -> u64 {
        self.payload
            .iter()
            .take(8)
            .fold(0, |n, &c| n << 8 | u64::from(c))
    }
}

/// The payload of a track's ContentEncodings, read.
pub fn packing_of(encodings: &[u8]) -> Packing {
    const CONTENT_ENCODING: u64 = 0x6240;
    const SCOPE: u64 = 0x5032;
    const TYPE: u64 = 0x5033;
    const COMPRESSION: u64 = 0x5034;
    const ALGORITHM: u64 = 0x4254;
    const SETTINGS: u64 = 0x4255;
    const ZLIB: u64 = 0;
    /// It leaves the same first bytes out of every block.
    const HEADER_STRIPPING: u64 = 3;

    let mut packing = Packing {
        known: true,
        zlib: false,
        front: Vec::new(),
    };
    let mut packings = 0;
    for encoding in elements(encodings).filter(|e| e.id == CONTENT_ENCODING) {
        // What an absent element means.
        let (mut scope, mut kind, mut algorithm) = (1, 0, ZLIB);
        let mut settings: &[u8] = &[];
        for element in elements(encoding.payload) {
            match element.id {
                SCOPE => scope = element.number(),
                TYPE => kind = element.number(),
                COMPRESSION => {
                    for element in elements(element.payload) {
                        match element.id {
                            ALGORITHM => algorithm = element.number(),
                            SETTINGS => settings = element.payload,
                            _ => {}
                        }
                    }
                }
                _ => {}
            }
        }
        if scope & 1 == 0 {
            continue; // not the blocks
        }
        packings += 1;
        // Type 1 encrypts.
        if packings > 1 || kind != 0 || ![ZLIB, HEADER_STRIPPING].contains(&algorithm) {
            packing.known = false;
        }
        packing.zlib = algorithm == ZLIB;
        if algorithm == HEADER_STRIPPING {
            packing.front = settings.to_vec();
        }
    }
    packing
}

/// One block unpacked. When it is damaged or longer than `most`, what it was with its front.
pub fn unpack(packing: &Packing, block: &[u8], most: usize) -> Result<Vec<u8>, Vec<u8>> {
    let block = [&packing.front, block].concat();
    let unpacked = if packing.zlib {
        inflate(&block, most)
    } else {
        None
    };
    match unpacked {
        Some(text) => Ok(text),
        None if !packing.zlib && block.len() <= most => Ok(block),
        None => Err(block),
    }
}

fn inflate(mut block: &[u8], most: usize) -> Option<Vec<u8>> {
    let mut inflate = Inflate::new(Format::Zlib)?;
    let mut out = Vec::new();
    let mut part = [0; 4096];
    while out.len() <= most {
        let step = inflate.step(block, &mut part);
        block = &block[step.used..];
        out.extend_from_slice(&part[..step.made]);
        match step.state {
            State::End => return (out.len() <= most).then_some(out),
            // Cut short.
            State::More if (step.used, step.made) == (0, 0) => return None,
            State::More => {}
            State::Bad => return None,
        }
    }
    None
}

/// The cue in an unpacked block. WebM's D_WEBVTT puts two lines before the text: the cue's name and its settings, mostly
/// empty. S_TEXT/WEBVTT and the others have the text only.
pub fn cue_of<'a>(codec: &[u8], block: &'a [u8]) -> &'a [u8] {
    if !codec.starts_with(b"D_WEBVTT") {
        return block;
    }
    block.splitn(3, |&c| c == b'\n').nth(2).unwrap_or_default()
}

/// WebVTT text with its character references read, each once: "&amp;lt;" is the text "&lt;". SubRip has none.
pub fn vtt_text(text: &[u8]) -> Vec<u8> {
    const REFERENCES: [(&[u8], &str); 6] = [
        (b"&amp;", "&"),
        (b"&lt;", "<"),
        (b"&gt;", ">"),
        (b"&nbsp;", "\u{a0}"),
        (b"&lrm;", "\u{200e}"),
        (b"&rlm;", "\u{200f}"),
    ];
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    while let Some((&first, behind)) = rest.split_first() {
        let named = |(name, is): &(&[u8], &'static str)| Some((rest.strip_prefix(*name)?, *is));
        if first == b'&'
            && let Some((behind, is)) = REFERENCES.iter().find_map(named)
        {
            out.extend_from_slice(is.as_bytes());
            rest = behind;
        } else {
            out.push(first);
            rest = behind;
        }
    }
    out
}

#[cfg(test)]
mod tests;
