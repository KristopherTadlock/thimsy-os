// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How an .avi file is read (nano/NanoAviFile.h): its streams, where each picture and piece of sound lies, when it is
//! shown, and where a seek starts. NanoAviDemux plays with it; the video library takes a film's length and size from it.
//!
//! The file comes from outside, and the library reads every one it finds: no size in it is believed before it is held
//! against the file, and what is kept in memory has a limit.

mod index;
mod sound_gaps;
mod times;

use std::fs::File;
use std::io::{Seek, SeekFrom};
use std::os::unix::fs::FileExt;
use std::sync::atomic::{AtomicBool, Ordering};

pub use sound_gaps::{Gap, Part, SoundGaps};

/// A larger picture or piece of sound is damage.
const LARGEST_SAMPLE: u32 = 16 << 20;
/// About 8 hours; 48 MB.
const MOST_SAMPLES: usize = 2_000_000;
/// Of a stream's format, and of its list of indexes.
const LARGEST_HEADER: i64 = 64 * 1024;
const MOST_STREAMS: usize = 64;
/// Pictures looked at for a key picture: two minutes of film.
const MOST_KEY_READS: usize = 3000;
/// NanoVideo's paused seek shows a picture this much before the place.
const SHOWN_EARLY: f64 = 0.02;
/// A longer gap between two pictures is a still scene (PicturePace).
const STILL: f64 = 0.5;

/// Sample::track of a picture; a sound track has 0 and up.
pub const VIDEO: i16 = -1;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct VideoInfo {
    /// biCompression or fccHandler in small letters ("xvid"), up to four.
    pub fourcc: Vec<u8>,
    /// The stream's number (the NN in 'NNdc').
    pub stream: i32,
    pub width: i32,
    pub height: i32,
    pub fps: f64,
    /// What follows the BITMAPINFOHEADER (the MPEG-4 VOL, or nothing).
    pub csd: Vec<u8>,
}
crate::wire_struct!(VideoInfo {
    fourcc,
    stream,
    width,
    height,
    fps,
    csd
});

const PCM: i32 = 0x0001;
const MP3: i32 = 0x0055;
const AC3: i32 = 0x2000;
/// Says that the format is further on.
const EXTENSIBLE: i32 = 0xfffe;

/// A sound stream's WAVEFORMATEX.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AudioInfo {
    pub stream: i32,
    pub format: i32,
    pub channels: i32,
    pub sample_rate: i32,
    pub bits: i32,
    pub block_align: i32,
    pub bytes_a_second: i32,
}
crate::wire_struct!(AudioInfo {
    stream,
    format,
    channels,
    sample_rate,
    bits,
    block_align,
    bytes_a_second
});

impl AudioInfo {
    fn is_playable(&self) -> bool {
        match self.format {
            MP3 | AC3 => true,
            PCM => matches!(self.bits, 0 | 8 | 16 | 24 | 32),
            _ => false,
        }
    }

    /// The rate that it decodes to: 48 kHz for AC-3, always.
    pub fn fed_rate(&self) -> i32 {
        if self.format == AC3 || self.sample_rate <= 0 {
            48000
        } else {
            self.sample_rate
        }
    }
}

/// Whether a picture can be decoded by itself.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Key {
    No,
    Yes,
    Unknown,
}
crate::wire_enum!(Key { No = 0, Yes = 1, Unknown = 2 });

/// One picture or piece of sound, in the order of the file.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sample {
    pub offset: i64,
    pub time: f64,
    pub size: u32,
    pub track: i16,
    /// Pictures only.
    pub key: Key,
}
crate::wire_struct!(Sample {
    offset,
    time,
    size,
    track,
    key
});

impl Sample {
    fn is_picture(&self) -> bool {
        self.track == VIDEO
    }
}

/// Where playing starts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Place {
    /// The key picture to decode from; -1: no pictures.
    pub video: i32,
    /// So many pictures from there on are only decoded for the one at the place.
    pub lead: i32,
    /// That one is from before the place and still on screen then: it gets the place's time.
    pub is_held: bool,
    /// The piece of the track with the place in it, else its first; -1: it has none.
    pub audio: i32,
}
crate::wire_struct!(Place {
    video,
    lead,
    is_held,
    audio
});

/// How the sound of a track starts at a place.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SoundStart {
    /// The first piece to decode; -1: none is left.
    pub first: i32,
    /// Of what it decodes to, from before the place.
    pub skip_frames: i64,
    /// It begins so much later.
    pub silence: f64,
}
crate::wire_struct!(SoundStart {
    first,
    skip_frames,
    silence
});

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Kind {
    None,
    Video,
    Audio,
}

/// An AVI stream, as its header says.
#[derive(Clone, Debug)]
struct Stream {
    kind: Kind,
    /// The Sample::track of its samples; None for a stream that is not played.
    track: Option<i16>,
    scale: u32,
    rate: u32,
    start: u32,
    sample_size: u32,
    block_align: i32,
    bytes_a_second: i32,
    /// OpenDML: where its ix## chunks are.
    indexes: Vec<i64>,
    /// Counted so far.
    units: i64,
    bytes: i64,
}

fn number16(bytes: &[u8], at: usize) -> u16 {
    let two = bytes.get(at..).and_then(|b| b.first_chunk());
    u16::from_le_bytes(two.copied().unwrap_or_default())
}

fn number32(bytes: &[u8], at: usize) -> u32 {
    let four = bytes.get(at..).and_then(|b| b.first_chunk());
    u32::from_le_bytes(four.copied().unwrap_or_default())
}

struct Chunk {
    id: [u8; 4],
    size: u32,
    data: i64,
    next: i64,
}

/// The file, and how long it is.
struct Bytes {
    file: File,
    size: i64,
}

impl Bytes {
    fn read(&self, at: i64, to: &mut [u8]) -> bool {
        u64::try_from(at).is_ok_and(|at| self.file.read_exact_at(to, at).is_ok())
    }

    fn array<const N: usize>(&self, at: i64) -> Option<[u8; N]> {
        let mut out = [0; N];
        self.read(at, &mut out).then_some(out)
    }

    fn vector(&self, at: i64, size: usize) -> Option<Vec<u8>> {
        let mut out = vec![0; size];
        self.read(at, &mut out).then_some(out)
    }

    /// The chunk at `at`. None at the end, and where there is no chunk: the rest of a download that stopped is often
    /// gigabytes of zeros.
    fn chunk(&self, at: i64, end: i64) -> Option<Chunk> {
        if at.checked_add(8)? > end {
            return None;
        }
        let [id0, id1, id2, id3, size @ ..] = self.array::<8>(at)?;
        let id = [id0, id1, id2, id3];
        if !id.iter().all(|c| (0x20..=0x7e).contains(c)) {
            return None;
        }
        let (size, data) = (u32::from_le_bytes(size), at + 8);
        // Chunks are word-aligned.
        Some(Chunk {
            id,
            size,
            data,
            next: data + i64::from(size) + i64::from(size & 1),
        })
    }

    /// The chunks from `at` on.
    fn chunks(&self, at: i64, end: i64) -> impl Iterator<Item = Chunk> {
        let mut at = at;
        std::iter::from_fn(move || {
            let chunk = self.chunk(at, end)?;
            at = chunk.next;
            Some(chunk)
        })
    }
}

/// An open file with anything in it.
pub struct AviFile {
    bytes: Bytes,
    pub video: Option<VideoInfo>,
    /// Every sound stream.
    pub audio: Vec<AudioInfo>,
    /// The tracks: places in `audio`. All have the output rate of the first one: the output is opened once for a film, so
    /// a track of another rate is left out.
    pub playable: Vec<i32>,
    pub duration: f64,
    pub samples: Vec<Sample>,
    /// From the file's main header.
    header_fps: f64,
    streams: Vec<Stream>,
}

impl AviFile {
    /// Reads the headers and the index (without one, every chunk's header). None when it is no AVI with anything in it, or
    /// once `stop` is set: a long film without an index takes minutes on a slow card.
    pub fn open(path: &[u8], stop: &AtomicBool) -> Option<Self> {
        let mut file = File::open(crate::path(path)).ok()?;
        let size = i64::try_from(file.seek(SeekFrom::End(0)).ok()?).ok()?;
        let bytes = Bytes { file, size };
        let head = bytes.array::<12>(0)?;
        if !head.starts_with(b"RIFF") || !head.ends_with(b"AVI ") {
            return None;
        }
        let mut avi = Self {
            bytes,
            video: None,
            audio: Vec::new(),
            playable: Vec::new(),
            duration: 0.0,
            samples: Vec::new(),
            header_fps: 0.0,
            streams: Vec::new(),
        };
        let segments = avi.read_layout();
        avi.choose_playable();
        for segment in &segments {
            avi.index(segment, stop);
        }
        if stop.load(Ordering::Relaxed) {
            return None;
        }
        let any = if avi.video.is_some() {
            avi.samples.iter().any(Sample::is_picture)
        } else {
            avi.streams.iter().any(|s| s.units > 0)
        };
        if !any {
            return None;
        }
        // The film in the order of the file. Two entries of an index for one picture: it is shown for both.
        avi.samples
            .sort_by(|a, b| a.offset.cmp(&b.offset).then(a.time.total_cmp(&b.time)));
        avi.samples.dedup_by_key(|s| s.offset);
        avi.forget_useless_keys();
        avi.set_times();
        Some(avi)
    }

    /// The chunks of the first RIFF, and of the 'AVIX' ones after it: the headers, and where the pictures and the sound
    /// are.
    fn read_layout(&mut self) -> Vec<index::Segment> {
        let mut segments: Vec<index::Segment> = Vec::new();
        let mut at = 12;
        while let Some(chunk) = self.bytes.chunk(at, self.bytes.size) {
            if &chunk.id == b"RIFF" {
                at += 12;
                continue;
            }
            at = chunk.next;
            let list = if &chunk.id == b"LIST" {
                self.bytes.array::<4>(chunk.data)
            } else {
                None
            };
            match list.as_ref() {
                Some(b"hdrl") if self.streams.is_empty() => {
                    self.read_headers(chunk.data + 4, chunk.next.min(self.bytes.size));
                }
                Some(b"movi") => {
                    // A recording that was cut off never got its size.
                    let is_open = chunk.size <= 4 || chunk.next > self.bytes.size;
                    let end = if is_open {
                        self.bytes.size
                    } else {
                        chunk.data + i64::from(chunk.size)
                    };
                    segments.push(index::Segment {
                        begin: chunk.data + 4,
                        end,
                        idx1: None,
                    });
                    if is_open {
                        break;
                    }
                }
                _ if &chunk.id == b"idx1" => {
                    if let Some(segment) = segments.last_mut().filter(|s| s.idx1.is_none()) {
                        segment.idx1 = Some((
                            chunk.data,
                            i64::from(chunk.size).min(self.bytes.size - chunk.data),
                        ));
                    }
                }
                _ => {}
            }
        }
        segments
    }

    fn read_headers(&mut self, at: i64, end: i64) {
        let mut at = at;
        while self.streams.len() < MOST_STREAMS
            && let Some(chunk) = self.bytes.chunk(at, end)
        {
            at = chunk.next;
            let first = if chunk.size >= 4 || &chunk.id == b"LIST" {
                self.bytes.array::<4>(chunk.data)
            } else {
                None
            };
            match (&chunk.id, first) {
                (b"avih", Some(frame)) => {
                    let microseconds = u32::from_le_bytes(frame);
                    if microseconds > 0 {
                        self.header_fps = 1e6 / f64::from(microseconds);
                    }
                }
                (b"LIST", Some(kind)) if &kind == b"strl" => {
                    self.read_stream(chunk.data + 4, chunk.next.min(end))
                }
                _ => {}
            }
        }
    }

    /// One stream: its header, its format, and where its index is.
    fn read_stream(&mut self, at: i64, end: i64) {
        let mut header = [0; 48];
        let mut format = Vec::new();
        let mut indexes = Vec::new();
        for chunk in self.bytes.chunks(at, end) {
            let have = i64::from(chunk.size)
                .min(LARGEST_HEADER)
                .min(self.bytes.size - chunk.data);
            let have = usize::try_from(have).unwrap_or(0);
            match &chunk.id {
                b"strh" => {
                    let there = have.min(header.len());
                    if there < 40 || !self.bytes.read(chunk.data, &mut header[..there]) {
                        header.fill(0);
                    }
                }
                b"strf" => format = self.bytes.vector(chunk.data, have).unwrap_or_default(),
                b"indx" if have >= 24 => {
                    let index = self.bytes.vector(chunk.data, have).unwrap_or_default();
                    // An index of indexes: entries of 16 bytes, each the place and size of an ix## chunk.
                    if index.get(3) == Some(&0) && number16(&index, 0) == 4 {
                        let count = number32(&index, 4) as usize;
                        let entries = index[24..].as_chunks::<16>().0.iter().take(count);
                        indexes.extend(
                            entries.map(|e| i64::from_le_bytes(std::array::from_fn(|i| e[i]))),
                        );
                    }
                }
                _ => {}
            }
        }
        let mut stream = Stream {
            kind: Kind::None,
            track: None,
            scale: number32(&header, 20),
            rate: number32(&header, 24),
            start: number32(&header, 28),
            sample_size: number32(&header, 44),
            block_align: 0,
            bytes_a_second: 0,
            indexes,
            units: 0,
            bytes: 0,
        };
        let number = self.streams.len() as i32;
        if header.starts_with(b"vids") {
            stream.kind = Kind::Video;
            if self.video.is_none() && format.len() >= 40 {
                stream.track = Some(VIDEO);
                self.video = Some(video_info(number, &header, &format));
            }
        } else if header.starts_with(b"auds") {
            stream.kind = Kind::Audio;
            if format.len() >= 16 {
                let info = audio_info(number, &format);
                stream.block_align = info.block_align;
                stream.bytes_a_second = info.bytes_a_second;
                self.audio.push(info);
            }
        }
        self.streams.push(stream);
    }

    fn choose_playable(&mut self) {
        let mut rate = None;
        for (i, info) in self
            .audio
            .iter()
            .enumerate()
            .filter(|(_, info)| info.is_playable())
        {
            if *rate.get_or_insert(info.fed_rate()) == info.fed_rate() {
                self.streams[info.stream as usize].track = Some(self.playable.len() as i16);
                self.playable.push(i as i32);
            }
        }
    }

    /// The first sound that can be played, else the first.
    pub fn first_audio(&self) -> Option<&AudioInfo> {
        self.audio
            .get(self.playable.first().map_or(0, |&i| i as usize))
    }

    // ---- reading and seeking ----

    /// Fills `to`, which has the sample's size. False: not there, or too large to be true.
    pub fn read_sample(&self, i: usize, to: &mut [u8]) -> bool {
        let sample = self
            .samples
            .get(i)
            .filter(|s| s.size <= LARGEST_SAMPLE && s.size as usize == to.len());
        sample.is_some_and(|sample| self.bytes.read(sample.offset, to))
    }

    /// Whether a picture can be decoded by itself: its headers come first, or it is an I picture.
    fn starts_with_key(&self, sample: &Sample) -> bool {
        const LOOK: usize = 64;
        if !self.is_mpeg4() {
            return true;
        }
        let Some(head) = self
            .bytes
            .vector(sample.offset, LOOK.min(sample.size as usize))
        else {
            return false;
        };
        let codes = head.windows(5).filter(|w| w.starts_with(&[0, 0, 1]));
        for code in codes {
            match code[3] {
                0xb6 => return code[4] >> 6 == 0,
                ..=0x2f | 0xb0 | 0xb3 => return true,
                _ => {}
            }
        }
        false
    }

    /// The last piece of `track` from sample `from` on that begins by `time`, else the first one from there.
    pub fn audio_place(&self, track: i32, time: f64, from: i32) -> Option<usize> {
        let mut best = None;
        let from = usize::try_from(from).unwrap_or(0);
        for (i, sample) in self.samples.iter().enumerate().skip(from) {
            if i32::from(sample.track) != track {
                continue;
            }
            if best.is_some() && sample.time > time {
                break;
            }
            best = Some(i);
        }
        best
    }

    /// How the sound of `track` starts at `time`; its pieces before sample `from` are not looked at.
    pub fn sound_start(&self, track: i32, time: f64, from: i32) -> SoundStart {
        let mut start = SoundStart {
            first: -1,
            skip_frames: 0,
            silence: 0.0,
        };
        let Some(first) = self.audio_place(track, time, from) else {
            return start;
        };
        start.first = first as i32;
        let at = self.samples[first].time;
        if at < time {
            let rate = self.first_audio().map_or(48000, AudioInfo::fed_rate);
            start.skip_frames = ((time - at) * f64::from(rate)).round() as i64;
        } else {
            start.silence = at - time;
        }
        start
    }

    /// How long a piece of sound is: up to the next of its track. 0 for the last one.
    pub fn sound_seconds(&self, i: usize) -> f64 {
        let Some((sample, behind)) = self.samples.get(i..).and_then(|s| s.split_first()) else {
            return 0.0;
        };
        let next = behind.iter().find(|s| s.track == sample.track);
        next.map_or(0.0, |next| (next.time - sample.time).max(0.0))
    }

    /// Where playing from `time` starts. `stop` ends the look for a key picture early.
    pub fn seek_place(&mut self, time: f64, track: i32, stop: &AtomicBool) -> Place {
        let mut place = Place {
            video: -1,
            lead: 0,
            is_held: false,
            audio: -1,
        };
        // The last picture that comes too early, and the first that does not.
        let mut before = None;
        let mut picture = None;
        for (i, sample) in self
            .samples
            .iter()
            .enumerate()
            .filter(|(_, s)| s.is_picture())
        {
            if sample.time >= time - SHOWN_EARLY {
                picture = Some(i);
                break;
            }
            before = Some(i);
        }
        // In a still scene, and past the last picture, the one on screen is the one before.
        if before.is_some() && picture.is_none_or(|i| self.samples[i].time > time + STILL) {
            picture = before;
            place.is_held = true;
        }
        if let Some(picture) = picture {
            // From the picture itself where no key picture is found.
            let (key, lead) = self.key_before(picture, stop).unwrap_or((picture, 0));
            (place.video, place.lead) = (key as i32, lead);
        }
        if track >= 0 {
            place.audio = self.audio_place(track, time, 0).map_or(-1, |i| i as i32);
        }
        place
    }

    /// The key picture to decode a picture from, and how many come between.
    fn key_before(&mut self, picture: usize, stop: &AtomicBool) -> Option<(usize, i32)> {
        let (mut lead, mut reads) = (0, 0);
        for i in (0..=picture).rev() {
            let sample = self.samples[i];
            if !sample.is_picture() {
                continue;
            }
            let mut key = sample.key;
            if key == Key::Unknown {
                reads += 1;
                if reads > MOST_KEY_READS || stop.load(Ordering::Relaxed) {
                    return None;
                }
                key = if self.starts_with_key(&sample) {
                    Key::Yes
                } else {
                    Key::No
                };
                self.samples[i].key = key;
            }
            if key == Key::Yes {
                return Some((i, lead));
            }
            lead += 1;
        }
        None
    }

    // ---- the formats ----

    /// Whether the pictures are of the MPEG-4 ASP family, the one that there is a decoder for here. DivX 3 (MS-MPEG4) and
    /// H.264 in an AVI are not, and Motion-JPEG is left out: this SoC has no MJPEG video codec at run time, though the
    /// vendor's media_codecs.xml lists one.
    pub fn is_mpeg4(&self) -> bool {
        const MPEG4: [&[u8]; 17] = [
            b"xvid", b"divx", b"dx50", b"dx40", b"mp4v", b"fmp4", b"3iv2", b"m4s2", b"mp4s",
            b"blz0", b"xvix", b"div5", b"divf", b"rmp4", b"sedg", b"geox", b"mvxm",
        ];
        self.video
            .as_ref()
            .is_some_and(|video| MPEG4.contains(&&video.fourcc[..]))
    }

    /// The MPEG-4 headers for the decoder: from the stream's format, else what the first picture has before the picture
    /// itself (00 00 01 B6). None when there are none.
    pub fn video_csd(&self) -> Option<Vec<u8>> {
        let video = self.video.as_ref()?;
        // One with a code in front of its last byte.
        if video.csd.windows(4).any(|w| w.starts_with(&[0, 0, 1])) {
            return Some(video.csd.clone());
        }
        let first = self
            .samples
            .iter()
            .find(|s| s.is_picture())
            .filter(|s| s.size <= LARGEST_SAMPLE)?;
        let mut picture = self.bytes.vector(first.offset, first.size as usize)?;
        let end = picture
            .windows(4)
            .position(|w| w == [0, 0, 1, 0xb6])
            .filter(|&end| end > 0)?;
        picture.truncate(end);
        Some(picture)
    }
}

fn video_info(stream: i32, header: &[u8; 48], format: &[u8]) -> VideoInfo {
    let height = number32(format, 8) as i32;
    // Some writers leave the compression empty and name the codec in the stream header only.
    let name = if number32(format, 16) != 0 {
        &format[16..20]
    } else {
        &header[4..8]
    };
    VideoInfo {
        fourcc: name
            .iter()
            .take_while(|c| **c != 0)
            .map(u8::to_ascii_lowercase)
            .collect(),
        stream,
        width: number32(format, 4) as i32,
        // Below zero: stored from the top down.
        height: height.checked_abs().unwrap_or(height),
        fps: 0.0,
        csd: format[40..].to_vec(),
    }
}

fn audio_info(stream: i32, format: &[u8]) -> AudioInfo {
    let mut kind = number16(format, 0).into();
    if kind == EXTENSIBLE && format.len() >= 26 {
        kind = number16(format, 24).into();
    }
    AudioInfo {
        stream,
        format: kind,
        channels: number16(format, 2).into(),
        sample_rate: number32(format, 4) as i32,
        bits: number16(format, 14).into(),
        block_align: number16(format, 12).into(),
        bytes_a_second: number32(format, 8) as i32,
    }
}

/// PCM of 8, 16, 24 or 32 bits as 16-bit, into a buffer that has room for as many.
pub fn pcm_to_16(data: &[u8], bits: i32, to: &mut [u8]) {
    let to = to.as_chunks_mut::<2>().0.iter_mut();
    if bits == 8 {
        // The only one without a sign.
        to.zip(data).for_each(|(to, &from)| *to = [0, from ^ 0x80]);
        return;
    }
    let width = match bits {
        24 => 3,
        32 => 4,
        _ => 2,
    };
    // The upper two bytes.
    to.zip(data.chunks_exact(width))
        .for_each(|(to, from)| to.copy_from_slice(&from[width - 2..]));
}

/// The time a lead-in picture is given, `left` of them to come, this one included: just before `time`, a millisecond
/// apart, so that they pass as fast as they decode and a paused seek does not stop at one.
pub fn lead_time(time: f64, left: i32) -> f64 {
    (time - SHOWN_EARLY - 0.001 * (f64::from(left) + 1.0)).max(0.0)
}

#[cfg(test)]
mod tests;
