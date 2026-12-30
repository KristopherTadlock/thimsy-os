// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Where a time is in the file (nanots::TsMap): a recording's length and places, from the program clock at some points of
//! it. The amount of data in a second changes all the time, and where the clock jumps the time between two points is
//! worked out from it.

use super::packet::{PTS_WRAP, pts_diff};

#[derive(Clone, Debug, Default, PartialEq)]
struct Point {
    byte: i64,
    pcr: i64,
    /// Ticks from the first point.
    time: i64,
    /// The clock runs without a jump to the next point.
    runs_on: bool,
}
crate::wire_struct!(Point {
    byte,
    pcr,
    time,
    runs_on
});

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Map {
    points: Vec<Point>,
    /// Ticks a byte.
    rate: f64,
    size: i64,
    length: i64,
}
crate::wire_struct!(Map {
    points,
    rate,
    size,
    length
});

/// Where a time is: between `low` and `high`, probably at `guess`; there the clock says `pcr`, or -1 when it jumps
/// somewhere in between.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Place {
    pub low: i64,
    pub high: i64,
    pub guess: i64,
    pub pcr: i64,
}
crate::wire_struct!(Place {
    low,
    high,
    guess,
    pcr
});

impl Map {
    /// Points in the file's order.
    pub fn add(&mut self, byte: i64, pcr: i64) {
        if self.points.last().is_none_or(|last| byte > last.byte) {
            self.points.push(Point {
                byte,
                pcr,
                ..Point::default()
            });
        }
    }

    /// After the last point. Without two points that belong together there is no map.
    pub fn finish(&mut self, file_size: i64) {
        let bytes = |a: &Point, b: &Point| (b.byte - a.byte) as f64;
        let mut rates: Vec<f64> = self
            .points
            .windows(2)
            .filter_map(|two| {
                let ticks = pts_diff(two[1].pcr, two[0].pcr);
                (ticks > 0).then(|| ticks as f64 / bytes(&two[0], &two[1]))
            })
            .collect();
        if rates.is_empty() {
            *self = Self::default();
            return;
        }
        let middle = rates.len() / 2;
        self.rate = *rates.select_nth_unstable_by(middle, f64::total_cmp).1;
        for i in 1..self.points.len() {
            let [a, b] = &mut self.points[i - 1..=i] else {
                break;
            };
            let ticks = pts_diff(b.pcr, a.pcr);
            let bytes = bytes(a, b);
            let rate = ticks as f64 / bytes;
            a.runs_on = ticks > 0 && rate < self.rate * 3.0 && rate > self.rate / 3.0;
            b.time = a.time.saturating_add(if a.runs_on {
                ticks
            } else {
                (bytes * self.rate) as i64
            });
        }
        if let Some(last) = self.points.last_mut() {
            // As far as is known.
            last.runs_on = true;
            self.length = last
                .time
                .saturating_add(((file_size - last.byte) as f64 * self.rate) as i64);
        }
        self.size = file_size;
    }

    pub fn find(&self, time: i64) -> Place {
        let nowhere = Place {
            low: 0,
            high: 0,
            guess: 0,
            pcr: -1,
        };
        if self.points.len() < 2 {
            return nowhere;
        }
        let time = time.min(self.length).max(0);
        let i = self
            .points
            .iter()
            .rposition(|p| p.time <= time)
            .unwrap_or(0);
        let point = &self.points[i];
        let next = self.points.get(i + 1);
        let (high, end) = next.map_or((self.size, self.length), |next| (next.byte, next.time));
        let (span, into) = (end - point.time, time - point.time);
        let guess = if span > 0 {
            point.byte + ((high - point.byte) as f64 * into as f64 / span as f64) as i64
        } else {
            point.byte
        };
        let pcr = if point.runs_on {
            point.pcr.wrapping_add(into) & (PTS_WRAP - 1)
        } else {
            -1
        };
        Place {
            low: point.byte,
            high,
            guess,
            pcr,
        }
    }
}
