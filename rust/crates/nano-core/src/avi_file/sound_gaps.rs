// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! AC-3 sound that is damaged in the file: the bytes no frame was found in become silence of their length, or all sound
//! after them would run ahead of the picture. Counted in the bytes the decoder reports and not in the file's times,
//! which in some films are only an average. What the decoder itself made silent is in its PCM and is not counted again.
//!
//! Less than a frame before the next good one is no damage: a seek and a cut in the film land inside a frame.

/// What an AC-3 frame decodes to.
const FRAME: f64 = 1536.0;
/// In bytes.
const LONGEST_FRAME: i64 = 3840;

/// NanoAc3::Gap: so many bytes without a frame, before this sample.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Gap {
    pub at: usize,
    pub bytes: i32,
}
crate::wire_struct!(Gap { at, bytes });

/// What to play: `silence` frames, then the samples from..to of the PCM.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Part {
    pub silence: i64,
    pub from: usize,
    pub to: usize,
}
crate::wire_struct!(Part { silence, from, to });

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SoundGaps {
    /// Bytes of a gap that is not a frame long so far.
    waiting: i64,
    /// It was, and no frame has come since.
    in_gap: bool,
}
crate::wire_struct!(SoundGaps { waiting, in_gap });

impl SoundGaps {
    /// One decode(): its gaps, the samples it gave (two to a frame of sound) and the bytes of a frame after it, 0 while
    /// that is not known. `guess`: frames of sound to a byte by the file's times, for a gap before that.
    pub fn place(
        &mut self,
        gaps: &[Gap],
        samples: usize,
        frame_bytes: i32,
        guess: f64,
    ) -> Vec<Part> {
        let mut parts = Vec::new();
        let (mut done, mut silence) = (0, 0);
        let ends = gaps.iter().map(|gap| gap.at.min(samples)).chain([samples]);
        for (i, to) in ends.enumerate() {
            if to > done {
                parts.push(Part {
                    silence,
                    from: done,
                    to,
                });
                (done, silence) = (to, 0);
                *self = Self::default();
            }
            if let Some(gap) = gaps.get(i) {
                silence += self.silence_for(gap.bytes, frame_bytes, guess);
            }
        }
        if silence > 0 {
            parts.push(Part {
                silence,
                from: done,
                to: done,
            });
        }
        parts
    }

    fn silence_for(&mut self, bytes: i32, frame_bytes: i32, guess: f64) -> i64 {
        self.waiting += i64::from(bytes);
        let frame = if frame_bytes > 0 {
            frame_bytes.into()
        } else {
            LONGEST_FRAME
        };
        if !self.in_gap && self.waiting < frame {
            return 0;
        }
        let a_byte = if frame_bytes > 0 {
            FRAME / f64::from(frame_bytes)
        } else {
            guess
        };
        let frames = (self.waiting as f64 * a_byte).round() as i64;
        *self = Self {
            waiting: 0,
            in_gap: true,
        };
        frames
    }
}
