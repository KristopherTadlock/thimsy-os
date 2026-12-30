// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontQueue.h: what of the fonts is wanted and not here yet. The order it is read in, what is read together,
//! when a failed read is tried again, and what is let go of when the fonts take too much. No thread, no file and no
//! clock: the time is given in.

use std::collections::{BTreeMap, BTreeSet};
use std::ops::Bound::{Excluded, Unbounded};

/// What a thing to be read is (nanofont::Ask::Kind).
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    Open,
    Part,
    Bytes,
}
crate::wire_enum!(Kind {
    Open = 0,
    Part = 1,
    Bytes = 2
});

/// One thing to be read. In this order, the ranges of one file stand beside each other.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Ask {
    pub kind: Kind,
    pub file: i32,
    pub a: u32,
    pub b: u32,
}
crate::wire_struct!(Ask { kind, file, a, b });

impl Ask {
    /// The end of a range.
    fn end(&self) -> u64 {
        u64::from(self.a) + u64::from(self.b)
    }

    fn is_near(&self, other: &Self) -> bool {
        self.kind == Kind::Bytes && self.file == other.file
    }
}

/// What it is for, the most urgent first (nanofont::Want).
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Want {
    Screen,
    Language,
    Ahead,
}
crate::wire_enum!(Want {
    Screen = 0,
    Language = 1,
    Ahead = 2
});

/// What asking gives (nanofont::FontQueue::Answer).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Answer {
    Queued,
    Already,
    Later,
    Full,
    Gone,
}
crate::wire_enum!(Answer {
    Queued = 0,
    Already = 1,
    Later = 2,
    Full = 3,
    Gone = 4
});

/// How a read ended (nanofont::FontQueue::Outcome).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Ok,
    Failed,
    Gone,
}
crate::wire_enum!(Outcome {
    Ok = 0,
    Failed = 1,
    Gone = 2
});

/// The numbers of nanofont::FontQueue, which its header has.
#[derive(Clone, Debug)]
pub struct Rules {
    /// Ranges that wait at most.
    pub max_ranges: usize,
    /// Places nearer than this are read together.
    pub gap: u32,
    pub read_at_most: u32,
    /// How long after each failure in a row, the last one from then on. Not empty.
    pub retry_ms: Vec<i64>,
}
crate::wire_struct!(Rules {
    max_ranges,
    gap,
    read_at_most,
    retry_ms
});

struct Waiting {
    want: Want,
    order: u64,
}

#[derive(Default)]
struct Failure {
    tries: usize,
    again_ms: i64,
    /// By a text on the screen, or the menu's language, since it failed.
    wanted: bool,
}

pub struct Queue {
    rules: Rules,
    waiting: BTreeMap<Ask, Waiting>,
    running: BTreeMap<Ask, Want>,
    failed: BTreeMap<Ask, Failure>,
    /// Files and parts, so a handful.
    gone: BTreeSet<Ask>,
    next: u64,
    /// Of `waiting`, those of Kind::Bytes.
    ranges: usize,
    none_ahead: bool,
}

impl Queue {
    pub fn new(rules: Rules) -> Self {
        Self {
            rules,
            waiting: BTreeMap::new(),
            running: BTreeMap::new(),
            failed: BTreeMap::new(),
            gone: BTreeSet::new(),
            next: 0,
            ranges: 0,
            none_ahead: false,
        }
    }

    pub fn ask(&mut self, ask: Ask, want: Want, now_ms: i64) -> Answer {
        if let Some(running) = self.running.get_mut(&ask) {
            // Should it fail, it is tried again for whoever wants it now.
            *running = want.min(*running);
            return Answer::Already;
        }
        if self.gone.contains(&ask) {
            return Answer::Gone;
        }
        if let Some(waiting) = self.waiting.get_mut(&ask) {
            waiting.want = want.min(waiting.want);
            return Answer::Already;
        }
        if let Some(failure) = self.failed.get_mut(&ask)
            && now_ms < failure.again_ms
        {
            failure.wanted |= want != Want::Ahead;
            return Answer::Later;
        }
        if want == Want::Ahead && self.none_ahead {
            return Answer::Full;
        }
        if ask.kind == Kind::Bytes {
            let full = self.ranges >= self.rules.max_ranges;
            if full && (want == Want::Ahead || !self.drop_one_ahead()) {
                return Answer::Full;
            }
            self.ranges += 1;
        }
        let order = self.next;
        self.next += 1;
        self.waiting.insert(ask, Waiting { want, order });
        Answer::Queued
    }

    /// The range asked for last goes: what was asked for first is likely to be nearer to the selection.
    fn drop_one_ahead(&mut self) -> bool {
        let ahead = |(ask, w): &(&Ask, &Waiting)| ask.kind == Kind::Bytes && w.want == Want::Ahead;
        let last = self.waiting.iter().filter(ahead);
        let Some(last) = last.max_by_key(|(_, w)| w.order).map(|(ask, _)| *ask) else {
            return false;
        };
        self.waiting.remove(&last);
        self.ranges -= 1;
        true
    }

    /// What to read next: one font to open, one part, or ranges of one file that lie near each other, in rising order.
    /// Empty: nothing is wanted. It is being read until done().
    pub fn take(&mut self) -> Vec<Ask> {
        let first = self.waiting.iter().min_by_key(|(_, w)| (w.want, w.order));
        let Some(best) = first.map(|(ask, _)| *ask) else {
            return Vec::new();
        };
        let taken = if best.kind == Kind::Bytes {
            self.together(best)
        } else {
            vec![best]
        };
        for ask in &taken {
            if let Some(waiting) = self.waiting.remove(ask) {
                self.running.insert(*ask, waiting.want);
            }
        }
        if best.kind == Kind::Bytes {
            self.ranges -= taken.len();
        }
        taken
    }

    /// The ranges that are read in one go with this one.
    fn together(&self, best: Ask) -> Vec<Ask> {
        let (gap, most) = (
            u64::from(self.rules.gap),
            u64::from(self.rules.read_at_most),
        );
        let (mut from, mut to) = (u64::from(best.a), best.end());
        // Forwards first: a file is read that way.
        let after = self.waiting.range((Excluded(best), Unbounded));
        let mut taken = vec![best];
        for (ask, _) in after.take_while(|(ask, _)| ask.is_near(&best)) {
            let end = to.max(ask.end());
            if u64::from(ask.a) > to + gap || end - from > most {
                break;
            }
            to = end;
            taken.push(*ask);
        }
        let mut before = Vec::new();
        for (ask, _) in self
            .waiting
            .range(..best)
            .rev()
            .take_while(|(ask, _)| ask.is_near(&best))
        {
            let start = u64::from(ask.a);
            if ask.end() + gap < from || to.saturating_sub(start) > most {
                break;
            }
            from = start;
            to = to.max(ask.end());
            before.push(*ask);
        }
        before.reverse();
        before.extend(taken);
        before
    }

    /// A read has ended.
    pub fn done(&mut self, ask: Ask, how: Outcome, now_ms: i64) {
        let want = self.running.remove(&ask).unwrap_or(Want::Ahead);
        if how != Outcome::Failed {
            self.failed.remove(&ask);
            if how == Outcome::Gone {
                self.gone.insert(ask);
            }
            return;
        }
        let most = self.rules.max_ranges;
        if self.failed.len() >= most && !self.failed.contains_key(&ask) {
            self.failed.retain(|_, failure| failure.again_ms > now_ms);
            if self.failed.len() >= most {
                self.failed.pop_first();
            }
        }
        let failure = self.failed.entry(ask).or_default();
        let last = self.rules.retry_ms.len().saturating_sub(1);
        let wait = self.rules.retry_ms.get(failure.tries.min(last));
        failure.again_ms = now_ms.saturating_add(wait.copied().unwrap_or_default());
        failure.tries = (failure.tries + 1).min(last);
        failure.wanted = want != Want::Ahead;
    }

    /// When a failed read may be tried again. What no text has asked for since is not tried again, and wakes nothing.
    /// i64::MAX: nothing.
    pub fn next_try(&self, now_ms: i64) -> i64 {
        let wanted = self.failed.values().filter(|f| f.wanted);
        let times = wanted.map(|f| f.again_ms).filter(|&t| t > now_ms);
        times.min().unwrap_or(i64::MAX)
    }

    /// Too much memory is held: nothing more is read ahead.
    pub fn refuse_ahead(&mut self, refuse: bool) {
        self.none_ahead = refuse;
    }

    pub fn waiting(&self) -> usize {
        self.waiting.len()
    }
}

/// Something of a font that is held (nanofont::FontBudget::Holding). `what`: its place in the order in which they go.
#[derive(Clone, Copy, Debug)]
pub struct Holding {
    pub what: u8,
    pub bytes: usize,
    pub used_ms: i64,
}
crate::wire_struct!(Holding {
    what,
    bytes,
    used_ms
});

/// The numbers of what is to go until no more than `limit` is held, in the order in which it goes. What was used in the
/// last `in_use_ms` stays.
pub fn to_let_go(held: &[Holding], now_ms: i64, limit: usize, in_use_ms: i64) -> Vec<usize> {
    let mut total: usize = held.iter().map(|h| h.bytes).sum();
    let idle = |h: &Holding| h.bytes > 0 && now_ms.saturating_sub(h.used_ms) >= in_use_ms;
    let mut order: Vec<usize> = (0..held.len()).filter(|&i| idle(&held[i])).collect();
    order.sort_by_key(|&i| (held[i].what, held[i].used_ms));
    let mut go = Vec::new();
    for i in order {
        if total <= limit {
            break;
        }
        total -= held[i].bytes;
        go.push(i);
    }
    go
}

#[cfg(test)]
mod tests;
