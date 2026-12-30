// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! When the pictures and the sound are shown.

use super::{AudioInfo, AviFile, PCM, Stream};

/// A stream that starts later has a damaged header.
const LATEST_START: f64 = 3600.0;
/// A slide show can have a picture every 15 s; less is damage.
const SLOWEST: f64 = 1.0 / 3600.0;
const FASTEST: f64 = 1000.0;

/// How the pieces of one sound track count.
#[derive(Clone, Copy, Debug, Default)]
struct Timing {
    start: f64,
    unit: f64,
    /// Not 0: they count by their bytes, and by nothing else.
    by_byte: f64,
    bytes: f64,
}

impl Timing {
    /// Sound: as its stream header counts, which holds for a changing bit rate too. A header that is far from the
    /// pictures' length is wrong when the average bit rate fits it clearly better. Only a little better says nothing: a
    /// sound track may end early, and the rate is an average, minutes off in the middle of some films.
    ///
    /// Also the track's length.
    fn of(info: &AudioInfo, stream: &Stream, video_length: f64) -> (Self, f64) {
        let tick = if stream.rate > 0 {
            f64::from(stream.scale) / f64::from(stream.rate)
        } else {
            0.0
        };
        let start = f64::from(stream.start) * tick;
        let start = if start <= LATEST_START { start } else { 0.0 };
        let is_sized = stream.sample_size > 0;
        let unit = if is_sized {
            tick / f64::from(stream.sample_size)
        } else {
            tick
        };
        let by_header = (if is_sized { stream.bytes } else { stream.units }) as f64 * unit;
        let off = (by_header - video_length).abs();
        let mut second_a_byte = match stream.bytes_a_second {
            rate @ 1.. => 1.0 / f64::from(rate),
            _ => 0.0,
        };
        // Neither says anything: PCM's own rate, else the pieces are spread over the pictures' length. With one time for
        // all of them no place in the film could be found.
        if unit <= 0.0 && second_a_byte <= 0.0 {
            if info.format == PCM && info.sample_rate > 0 && info.block_align > 0 {
                second_a_byte = 1.0 / (f64::from(info.sample_rate) * f64::from(info.block_align));
            } else if stream.bytes > 0 {
                second_a_byte = video_length / stream.bytes as f64;
            }
        }
        let by_rate = stream.bytes as f64 * second_a_byte;
        let fits_better = video_length > 0.0
            && off > video_length * 0.05
            && (by_rate - video_length).abs() < off / 4.0;
        let by_byte = if second_a_byte > 0.0 && (unit <= 0.0 || fits_better) {
            second_a_byte
        } else {
            0.0
        };
        let length = start + if by_byte > 0.0 { by_rate } else { by_header };
        (
            Self {
                start,
                unit,
                by_byte,
                bytes: 0.0,
            },
            length,
        )
    }
}

impl AviFile {
    /// Makes seconds of what add_chunk() counted.
    pub(super) fn set_times(&mut self) {
        let (mut video_length, mut video_start, mut fps) = (0.0, 0.0, 1.0);
        let is_rate = |fps: &f64| (SLOWEST..=FASTEST).contains(fps);
        if let Some(video) = &mut self.video {
            let stream = &self.streams[video.stream as usize];
            let own = if stream.scale > 0 {
                f64::from(stream.rate) / f64::from(stream.scale)
            } else {
                0.0
            };
            fps = [own, self.header_fps]
                .into_iter()
                .find(is_rate)
                .unwrap_or(25.0);
            video.fps = fps;
            let start = f64::from(stream.start) / fps;
            video_start = if start > LATEST_START { 0.0 } else { start };
            if stream.units > 0 {
                video_length = video_start + stream.units as f64 / fps;
            }
        }
        let mut timings = vec![Timing::default(); self.playable.len()];
        let mut audio_length = 0.0;
        for info in &self.audio {
            let stream = &self.streams[info.stream as usize];
            let (timing, length) = Timing::of(info, stream, video_length);
            if audio_length <= 0.0 {
                audio_length = length;
            }
            if let Some(track) = stream.track {
                timings[track as usize] = timing;
            }
        }
        for sample in &mut self.samples {
            sample.time = match usize::try_from(sample.track) {
                Err(_) => video_start + sample.time / fps,
                Ok(track) => {
                    let timing = &mut timings[track];
                    let counted = if timing.by_byte > 0.0 {
                        timing.bytes * timing.by_byte
                    } else {
                        sample.time * timing.unit
                    };
                    timing.bytes += f64::from(sample.size);
                    timing.start + counted
                }
            };
        }
        self.duration = if video_length > 0.0 {
            video_length
        } else {
            audio_length
        };
    }
}
