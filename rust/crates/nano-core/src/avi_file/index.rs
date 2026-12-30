// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Where the pictures and the sound are: from the file's index, from the OpenDML ones, or chunk by chunk.

use std::sync::atomic::{AtomicBool, Ordering};

use super::{AviFile, Key, Kind, MOST_SAMPLES, Sample, Stream, number16, number32};

/// Entries read at once.
const PIECE: i64 = 4096;

/// One 'movi' list. A film over 1 GB has several, each in a RIFF of its own.
pub struct Segment {
    /// Its chunks.
    pub begin: i64,
    pub end: i64,
    /// Where its idx1 is, and how long.
    pub idx1: Option<(i64, i64)>,
}

/// An ix## chunk.
struct ChunkIndex {
    /// Of the chunks in it.
    id: [u8; 4],
    base: i64,
    entries: i64,
    count: i64,
    entry_size: i64,
}

/// A chunk's id begins with its stream's number as two digits: '00', '01', .. '0a'.
fn stream_number(id: &[u8; 4]) -> Option<usize> {
    let digit = |c: u8| (c as char).to_digit(16);
    Some((digit(id[0])? * 16 + digit(id[1])?) as usize)
}

impl AviFile {
    /// The stream a chunk belongs to, or None for what is not one ('rec ', a palette, an index: 'ix00', or '00ix' from some
    /// writers).
    fn stream_of(&self, id: &[u8; 4]) -> Option<usize> {
        let number = stream_number(id)?;
        let kind = &id[2..];
        if kind == b"pc" || kind == b"ix" {
            return None;
        }
        if self
            .streams
            .get(number)
            .is_some_and(|s| s.kind != Kind::None)
        {
            return Some(number);
        }
        // A number the headers do not know: by its letters.
        match (kind, &self.video) {
            (b"dc" | b"db", Some(video)) => Some(video.stream as usize),
            (b"wb", _) if !self.playable.is_empty() => {
                self.first_audio().map(|audio| audio.stream as usize)
            }
            _ => None,
        }
    }

    /// Counts the chunk's time, and keeps where it is when it is played. An empty one is a picture that was dropped: the
    /// one before it stays for that long. `done`: the end of what is known so far.
    fn add_chunk(&mut self, id: &[u8; 4], data: i64, size: u32, key: Key, done: &mut i64) {
        let Some(number) = self.stream_of(id) else {
            return;
        };
        let length = i64::from(size);
        if self.samples.len() >= MOST_SAMPLES
            || data < 0
            || data > self.bytes.size
            || length > self.bytes.size - data
        {
            return;
        }
        *done = (*done).max(data + length + (length & 1));
        let stream: &mut Stream = &mut self.streams[number];
        let is_audio = stream.kind == Kind::Audio;
        let at = if is_audio && stream.sample_size > 0 {
            stream.bytes
        } else {
            stream.units
        };
        // Sound with pieces of changing length counts in blocks, one or more to a piece.
        stream.units += match i64::from(stream.block_align) {
            block @ 1.. if is_audio => (length + block - 1) / block,
            _ => 1,
        };
        stream.bytes += length;
        if let Some(track) = stream.track.filter(|_| size > 0) {
            // set_times() makes seconds of it.
            self.samples.push(Sample {
                offset: data,
                time: at as f64,
                size,
                track,
                key,
            });
        }
    }

    pub(super) fn index(&mut self, segment: &Segment, stop: &AtomicBool) {
        let mut done = segment.begin;
        if !self.read_idx1(segment, stop, &mut done) && !self.read_ix(segment, stop, &mut done) {
            done = segment.begin;
        }
        // What the index does not have; nothing after a whole one.
        self.scan(done, segment.end, stop);
    }

    fn read_idx1(&mut self, segment: &Segment, stop: &AtomicBool, done: &mut i64) -> bool {
        const ENTRY: i64 = 16;
        const IS_KEY: u32 = 0x10;
        let (idx1, size) = segment.idx1.unwrap_or_default();
        let count = size / ENTRY;
        let mut base = None;
        for first in (0..count).step_by(PIECE as usize) {
            let some = PIECE.min(count - first);
            if stop.load(Ordering::Relaxed) {
                break;
            }
            let Some(piece) = self
                .bytes
                .vector(idx1 + first * ENTRY, (some * ENTRY) as usize)
            else {
                break;
            };
            for entry in piece.as_chunks::<{ ENTRY as usize }>().0 {
                let id = [entry[0], entry[1], entry[2], entry[3]];
                if self.stream_of(&id).is_none() {
                    continue;
                }
                let at = i64::from(number32(entry, 8));
                // Places count from the 'movi' name, or in some files from the start of the file.
                let from = match base {
                    Some(base) => base,
                    None => match [segment.begin - 4, 0]
                        .into_iter()
                        .find(|&b| self.bytes.array(b + at) == Some(id))
                    {
                        Some(found) => *base.insert(found),
                        None => return false,
                    },
                };
                let key = if number32(entry, 4) & IS_KEY != 0 {
                    Key::Yes
                } else {
                    Key::No
                };
                self.add_chunk(&id, from + at + 8, number32(entry, 12), key, done);
            }
        }
        base.is_some()
    }

    /// An OpenDML index chunk, checked against the first chunk it names.
    fn read_chunk_index(&self, at: i64) -> Option<ChunkIndex> {
        const HEAD: i64 = 24;
        let chunk = self.bytes.chunk(at, self.bytes.size).filter(|_| at >= 0)?;
        if i64::from(chunk.size) < HEAD {
            return None;
        }
        let head = self.bytes.array::<{ HEAD as usize }>(chunk.data)?;
        let longs = i64::from(number16(&head, 0));
        let id = [head[8], head[9], head[10], head[11]];
        if head[3] != 1 || !(2..=8).contains(&longs) || self.stream_of(&id).is_none() {
            return None;
        }
        let base = i64::from_le_bytes(std::array::from_fn(|i| head[12 + i]));
        let entries = chunk.data + HEAD;
        let entry_size = longs * 4;
        let room = (i64::from(chunk.size) - HEAD).min(self.bytes.size - entries);
        let count = i64::from(number32(&head, 4)).min(room / entry_size);
        let index = ChunkIndex {
            id,
            base,
            entries,
            count,
            entry_size,
        };
        if count <= 0 {
            return Some(index);
        }
        if !(0..=self.bytes.size).contains(&base) {
            return None;
        }
        let first = i64::from(u32::from_le_bytes(self.bytes.array(entries)?));
        (self.bytes.array(base + first - 8) == Some(id)).then_some(index)
    }

    fn read_ix(&mut self, segment: &Segment, stop: &AtomicBool, done: &mut i64) -> bool {
        const IS_NO_KEY: u32 = 0x8000_0000;
        let mut found = Vec::new();
        for stream in self.streams.iter().filter(|s| s.track.is_some()) {
            let before = found.len();
            for &at in stream
                .indexes
                .iter()
                .filter(|at| (segment.begin..segment.end).contains(at))
            {
                match self.read_chunk_index(at) {
                    Some(index) => found.push(index),
                    None => return false,
                }
            }
            if found.len() == before {
                return false;
            }
        }
        for index in &found {
            for first in (0..index.count).step_by(PIECE as usize) {
                let some = PIECE.min(index.count - first);
                if stop.load(Ordering::Relaxed) {
                    break;
                }
                let at = index.entries + first * index.entry_size;
                let Some(piece) = self.bytes.vector(at, (some * index.entry_size) as usize) else {
                    break;
                };
                for entry in piece.chunks_exact(index.entry_size as usize) {
                    let size = number32(entry, 4);
                    let key = if size & IS_NO_KEY != 0 {
                        Key::No
                    } else {
                        Key::Yes
                    };
                    let data = index.base + i64::from(number32(entry, 0));
                    self.add_chunk(&index.id, data, size & !IS_NO_KEY, key, done);
                }
            }
        }
        !found.is_empty()
    }

    /// Without an index: chunk by chunk.
    fn scan(&mut self, begin: i64, end: i64, stop: &AtomicBool) {
        let mut at = begin;
        while self.samples.len() < MOST_SAMPLES
            && !stop.load(Ordering::Relaxed)
            && let Some(chunk) = self.bytes.chunk(at, end)
        {
            if [b"LIST", b"RIFF"].contains(&&chunk.id) {
                at += 12; // 'rec ' groups
                continue;
            }
            self.add_chunk(&chunk.id, chunk.data, chunk.size, Key::Unknown, &mut 0);
            at = chunk.next;
        }
    }

    /// An index that calls no picture a key picture, or every one, says nothing: they are looked at when needed.
    pub(super) fn forget_useless_keys(&mut self) {
        let has = |key: Key| self.samples.iter().any(|s| s.is_picture() && s.key == key);
        if has(Key::Yes) && has(Key::No) {
            return;
        }
        for sample in self.samples.iter_mut().filter(|s| s.is_picture()) {
            sample.key = Key::Unknown;
        }
    }
}
