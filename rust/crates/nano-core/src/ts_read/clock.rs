// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The player's time of each picture and piece of sound (nanots::TsClock), and whether the sound still is where that
//! says (nanots::TsSoundLine).

use super::packet::{PTS_WRAP, SECOND, apart, pts_diff};

/// 1/29.97 s.
const PICTURE: i64 = 3003;
/// Pictures come out of order, but by less than this.
const JUMP: i64 = SECOND * 3 / 2;
/// The picture is sent up to about a second ahead.
const TOGETHER: i64 = 2 * SECOND;
const FAR: i64 = 30 * SECOND;

/// The last time of one stream: as sent, and the player's. None before the first.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct Seen {
    pts: i64,
    time: i64,
}
crate::wire_struct!(Seen { pts, time });

/// In ticks from the first picture, whatever the broadcast's clock does. It starts anywhere, starts again every 26.5
/// hours, and jumps where a recording was cut, where the reception failed, and where a channel puts in an advertisement.
///
/// A jump is not played as waiting: the time goes on. Picture and sound jump one after the other, as the picture is sent
/// ahead of its sound; the second one follows the first, so they stay together. A stream that was only away for a while
/// comes back at the other one's time.
#[derive(Clone, Debug, PartialEq)]
pub struct Clock {
    picture: Option<Seen>,
    sound: Option<Seen>,
    /// The first picture's PTS, below 0 while it is not known: the first time asked for is 0 then.
    zero: i64,
    aim: i64,
}
crate::wire_struct!(Clock {
    picture,
    sound,
    zero,
    aim
});

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Stream {
    Picture,
    Sound,
}
crate::wire_enum!(Stream { Picture = 0, Sound = 1 });

impl Clock {
    pub fn new(zero: i64) -> Self {
        Self {
            picture: None,
            sound: None,
            zero,
            aim: 0,
        }
    }

    /// Reading goes on somewhere else, at about `ticks`.
    pub fn seek(&mut self, ticks: i64) {
        (self.picture, self.sound) = (None, None);
        self.aim = ticks;
    }

    fn of(&mut self, which: Stream) -> (&mut Option<Seen>, Option<Seen>) {
        match which {
            Stream::Picture => (&mut self.picture, self.sound),
            Stream::Sound => (&mut self.sound, self.picture),
        }
    }

    pub fn at(&mut self, which: Stream, pts: i64) -> i64 {
        let (me, other) = self.of(which);
        let me = *me;
        let time = match (me, other) {
            (Some(me), _) if apart(pts, me.pts) < JUMP => {
                me.time.wrapping_add(pts_diff(pts, me.pts))
            }
            (_, Some(other)) if apart(pts, other.pts) <= TOGETHER => {
                other.time.wrapping_add(pts_diff(pts, other.pts))
            }
            (Some(me), _) => me.time.wrapping_add(PICTURE),
            (None, Some(other)) => other.time,
            (None, None) => {
                if self.zero < 0 {
                    self.zero = pts;
                }
                let time = pts_diff(pts, self.zero);
                // Behind a jump the broadcast's time says nothing of the place in the file.
                if time.saturating_sub(self.aim).unsigned_abs() > FAR as u64 {
                    self.aim
                } else {
                    time
                }
            }
        };
        *self.of(which).0 = Some(Seen { pts, time });
        time
    }

    /// The time of a picture that came without one.
    pub fn next(&mut self, which: Stream) -> i64 {
        let aim = self.aim;
        let Some(me) = self.of(which).0 else {
            return aim;
        };
        me.time = me.time.wrapping_add(PICTURE);
        me.pts = me.pts.wrapping_add(PICTURE) & (PTS_WRAP - 1);
        me.time
    }
}

/// AC-3: 1536 samples at 48 kHz.
const FRAME: i64 = 2880;
const SLACK: i64 = SECOND / 10;
/// Less than the pictures that wait meanwhile.
const AWAY: i64 = 8 * SECOND;

/// Whether the sound still is where the clock says. The player's clock is the sound it has played, so sound that is
/// missing in the recording puts everything behind it out of step with the picture, for good.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct SoundLine {
    on: bool,
    from: i64,
    frames: i64,
    missing: i64,
    rate: i32,
}
crate::wire_struct!(SoundLine {
    on,
    from,
    frames,
    missing,
    rate
});

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Do {
    Play,
    /// It was heard already.
    Skip,
    /// [`SoundLine::silence`] is missing before it.
    Fill,
    /// The sound was away for long: the player's clock is set to this piece's time.
    Move,
}
crate::wire_enum!(Do { Play = 0, Skip = 1, Fill = 2, Move = 3 });

impl SoundLine {
    pub fn start_at(&mut self, time: i64) {
        self.on = true;
        self.from = time;
        self.frames = 0;
    }

    /// For the piece that starts at `time`. `held`: the end of the last piece's last frame is in it.
    pub fn next(&mut self, time: i64, held: bool) -> Do {
        if !self.on || self.rate == 0 {
            // Nothing was decoded yet.
            self.start_at(time);
        }
        let held = if held { FRAME } else { 0 };
        self.missing = time.wrapping_sub(self.end()).wrapping_sub(held);
        if self.missing < -SLACK {
            Do::Skip
        } else if self.missing <= SLACK {
            Do::Play
        } else if self.missing <= AWAY {
            Do::Fill
        } else {
            Do::Move
        }
    }

    /// In sample frames.
    pub fn silence(&self) -> i64 {
        self.missing.wrapping_mul(self.rate.into()) / SECOND
    }

    pub fn played(&mut self, frames: i64, rate: i32) {
        if rate > 0 && rate != self.rate {
            self.from = self.end();
            self.frames = 0;
            self.rate = rate;
        }
        self.frames = self.frames.wrapping_add(frames);
    }

    /// Counted from the start, as a frame at 44.1 kHz is no whole number of ticks.
    fn end(&self) -> i64 {
        match self.rate {
            ..=0 => self.from,
            rate => self
                .from
                .wrapping_add(self.frames.wrapping_mul(SECOND) / i64::from(rate)),
        }
    }
}
