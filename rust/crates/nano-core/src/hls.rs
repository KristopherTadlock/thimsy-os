// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A channel's or a station's stream, fetched into a file that the player reads meanwhile (nano/NanoHls.h). It handles
//! HLS master playlists (a variant is picked), media playlists (whole ones, and live ones that are asked again for new
//! segments), and an address that is the stream itself. The connections are the caller's ([`Http`]), and so is the thread
//! that [`fetch`] runs on.

mod ring;

use std::time::{Duration, Instant};

use crate::http_address::for_log;
use crate::media_fetch::{
    self as rules, ByteRange, MediaPlaylist, Segment, Text, is_playlist, resolve,
};

pub use ring::Ring;

/// curl's exit codes that are told apart: a clean end, an answer of 400 or more, the time limit reached.
const CODE_OK: i32 = 0;
const CODE_REFUSED: i32 = 22;
const CODE_TIMEOUT: i32 = 28;

/// One long connection.
const LONG: Duration = Duration::from_secs(6 * 60 * 60);
const SEGMENT: Duration = Duration::from_secs(20);

/// How a stream is asked for.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Request {
    pub url: Vec<u8>,
    pub range: ByteRange,
    pub limit: Duration,
    /// An Icecast or Shoutcast stream: an "ICY 200 OK" status line is read as body, and no titles are put between the
    /// sound.
    pub icy: bool,
    /// The connection is held while the reader is far behind.
    pub paced: bool,
}

/// How it ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Ended {
    /// curl's exit code, or -1 for an address that is not asked.
    pub code: i32,
    /// The network failed, so that asking again may help.
    pub is_lost: bool,
}

/// What it needs of its caller.
pub trait Http {
    fn stopped(&self) -> bool;
    /// An address as text. With `playlist_only` it ends as soon as its beginning shows that it is no playlist: an endless
    /// stream would be read for the whole time limit.
    fn text(&mut self, url: &[u8], playlist_only: bool) -> Text;
    /// Streams an address into the ring ([`Ring::write`]).
    fn stream(&mut self, request: &Request) -> Ended;
    fn warn(&mut self, line: &[u8]);
}

/// What plays the stream.
#[derive(Clone, Debug, Default)]
pub struct Wish {
    pub url: Vec<u8>,
    /// Internet Radio: a continuous stream, which is not asked for as text first.
    pub is_radio: bool,
    /// Only the sound is played.
    pub only_sound: bool,
    /// A station whose address gave an HLS list when it was asked, whatever it ends in.
    pub is_list: bool,
    pub times: RetryTimes,
}

/// How long a stream that played is asked for again while the network is away, and the first pause between two tries (it
/// grows to five of them). A live channel whose list comes while a segment does not looks for a later one after half the
/// time, before the channel itself would end ([`MOST_EMPTY_POLLS`], about 80 s).
#[derive(Clone, Copy, Debug, Default)]
pub struct RetryTimes {
    pub limit: Duration,
    pub pause: Duration,
}

/// About 2 min with nothing new.
const MOST_EMPTY_POLLS: u32 = 40;
/// Between two looks at a live list: short enough for live, light on the server.
const POLL: Duration = Duration::from_secs(2);
/// For a station that never sent anything, or that refuses.
const STATION_TRIES: u32 = 6;

/// Fetches until there is nothing more, or the caller stops it.
pub fn fetch(wish: &Wish, ring: &Ring, http: &mut impl Http) {
    let mut fetcher = Fetcher { wish, ring, http };
    fetcher.run();
    ring.end();
}

/// What came of one segment.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Fetched {
    /// All of it, or what came before the connection broke off (the reader may have that already, so it is never asked for
    /// again).
    Came,
    /// Refused, empty, or an address that cannot be asked.
    Nothing,
    /// No byte came because the network failed or the time was up, so another try may bring it.
    Lost,
}

/// A media playlist that is followed.
struct Followed {
    /// It is asked for again each time, not the address it was sent on to: that one may be good for a short time only.
    url: Vec<u8>,
    list: Text,
    came_at: Instant,
    /// The number of the last segment that was fetched or given up; below 0: none yet.
    last: i64,
    /// The #EXT-X-MAP that is in the file.
    map: Option<(Vec<u8>, i64)>,
    /// The segment whose connection was lost before a byte came, and since when.
    lost: Option<i64>,
    lost_at: Instant,
}

/// What a round over a playlist came to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Round {
    /// Whether anything came.
    Over(bool),
    Encrypted,
}

struct Fetcher<'a, H> {
    wish: &'a Wish,
    ring: &'a Ring,
    http: &'a mut H,
}

impl<H: Http> Fetcher<'_, H> {
    fn stopped(&self) -> bool {
        self.http.stopped()
    }

    /// The player went, or there is nowhere to put more.
    fn is_over(&self) -> bool {
        self.stopped() || self.ring.is_full()
    }

    fn playlist(&mut self, url: &[u8]) -> Text {
        self.http.text(url, true)
    }

    fn run(&mut self) {
        let mut url = self.wish.url.clone();
        if self.wish.is_radio && !self.wish.is_list {
            let mut ending = rules::ending(&url);
            if rules::is_pointer_ending(&ending) {
                let pointer = self.http.text(&url, false);
                if rules::is_hls(&pointer.body) {
                    ending = b"m3u8".to_vec();
                } else if let Some(first) = rules::station_pointers(&pointer.body, &pointer.url)
                    .into_iter()
                    .next()
                {
                    ending = rules::ending(&first);
                    url = first;
                }
            }
            if ending != b"m3u8" {
                return self.stream_station(&url);
            }
        }
        let list = self.playlist(&url);
        if list.body.is_empty() {
            return self
                .http
                .warn(&[b"empty fetch for ", &for_log(&url)[..]].concat());
        }
        if !is_playlist(&list.body) {
            return if self.wish.is_radio {
                self.stream_station(&url)
            } else {
                self.stream_film(&url, &list.body)
            };
        }
        if let Some((url, list)) = self.media_playlist(url, list) {
            self.follow(url, list);
        }
    }

    /// The playlist that has the segments: a master names it.
    fn media_playlist(&mut self, url: Vec<u8>, list: Text) -> Option<(Vec<u8>, Text)> {
        if !rules::is_master(&list.body) {
            return Some((url, list));
        }
        let variant = rules::lowest_variant(&list.body, !self.wish.is_radio);
        let sound: &[u8] = if self.wish.is_radio || self.wish.only_sound {
            rules::audio_rendition(&list.body, &variant.audio_group)
        } else {
            b""
        };
        let uri = if sound.is_empty() {
            &variant.uri
        } else {
            sound
        };
        if uri.is_empty() {
            self.http.warn(b"no variant in master");
            return None;
        }
        let url = resolve(&list.url, uri);
        let list = self.playlist(&url);
        is_playlist(&list.body).then_some((url, list))
    }

    /// An address that is the stream itself (a channel's .ts, a film's .mp4), on one connection. When it ends the player
    /// says so.
    fn stream_film(&mut self, url: &[u8], head: &[u8]) {
        if rules::index_behind_film(head) > ring::INDEX_FARTHEST {
            let what = b"the film's index is at its end, not playable as a stream: ";
            return self.http.warn(&[what, &for_log(url)[..]].concat());
        }
        let request = Request {
            url: url.to_vec(),
            range: ByteRange::default(),
            limit: LONG,
            icy: false,
            paced: true,
        };
        self.http.stream(&request);
    }

    /// A continuous stream (an Icecast or Shoutcast station): one long connection, asked for again after a drop, so that a
    /// blip does not end the music. A clean end or the time limit ends it; so does a station that keeps refusing, or a
    /// network that stays away.
    fn stream_station(&mut self, url: &[u8]) {
        /// So much shows that the station plays.
        const PLAYED: i64 = 64 * 1024;
        let request = Request {
            url: url.to_vec(),
            range: ByteRange::default(),
            limit: LONG,
            icy: true,
            paced: true,
        };
        // Tries that brought little or nothing, and those in a row that did not reach the station that played.
        let (mut fails, mut away) = (0, 0);
        // When the last connection that brought something ended.
        let mut lost_at = Instant::now();
        while !self.is_over() {
            let before = self.ring.produced();
            let asked_at = Instant::now();
            let ended = self.http.stream(&request);
            if self.is_over() {
                return;
            }
            let now = Instant::now();
            // A connection that never came about ends with the same code as the long one's limit, after minutes.
            let is_limit =
                ended.code == CODE_TIMEOUT && now - asked_at >= LONG - Duration::from_secs(60);
            // The station is gone (404) or full (503): the player is told now, not after six tries.
            let is_refused = ended.code == CODE_REFUSED && self.ring.produced() == 0;
            if ended.code == CODE_OK || is_limit || is_refused {
                return;
            }
            let got = self.ring.produced() - before;
            if got > 0 {
                (lost_at, away) = (now, 0);
            } else if self.ring.produced() > 0 && ended.is_lost {
                // Without a network every try fails at once (Android ends the connection too): by time, not by count.
                // Counted from the drop, which Linux notices only about two minutes after the last sound.
                if now - lost_at >= self.wish.times.limit {
                    return;
                }
                away += 1;
                self.pause(away);
                continue;
            }
            if got >= PLAYED {
                fails = 0;
            } else {
                fails += 1;
                if fails >= STATION_TRIES {
                    return;
                }
            }
            self.pause(1);
        }
    }

    /// The pause after so many failed tries in a row.
    fn pause(&self, failed: u32) {
        let until = Instant::now() + self.wish.times.pause * failed.clamp(1, 5);
        while !self.stopped() && Instant::now() < until {
            std::thread::sleep(ring::LOOK_AGAIN);
        }
    }

    /// The segments of a playlist, and of a live one those that come later.
    fn follow(&mut self, url: Vec<u8>, list: Text) {
        let now = Instant::now();
        let mut followed = Followed {
            url,
            list,
            came_at: now,
            last: -1,
            map: None,
            lost: None,
            lost_at: now,
        };
        let mut empty_polls = 0;
        while !self.stopped() {
            let list = rules::media_playlist(&followed.list.body);
            self.renumber(&mut followed, &list);
            let Round::Over(any) = self.round(&mut followed, &list) else {
                return self.http.warn(b"AES-encrypted stream unsupported");
            };
            if list.is_whole || self.is_over() {
                return;
            }
            empty_polls = if any { 0 } else { empty_polls + 1 };
            if empty_polls > MOST_EMPTY_POLLS {
                return;
            }
            self.poll(&mut followed);
        }
    }

    /// Where the segments go on when a live server has begun its numbers anew, or at the beginning.
    fn renumber(&mut self, followed: &mut Followed, list: &MediaPlaylist) {
        let last = followed.last;
        let resynced = rules::resync(last, list.sequence, list.segments.len());
        if resynced != last {
            let end = list.sequence + list.segments.len() as i64 - 1;
            self.http
                .warn(format!("media-sequence reset ({end} < {last}), re-syncing").as_bytes());
            followed.last = resynced;
            followed.lost = None;
        }
        if followed.last < 0 {
            let seconds: Vec<f64> = list.segments.iter().map(|s| s.seconds).collect();
            let first = rules::first_segment(list.is_whole, &seconds);
            followed.last = list.sequence + first as i64 - 1;
        }
    }

    /// Fetches the list's segments that were not fetched yet.
    fn round(&mut self, followed: &mut Followed, list: &MediaPlaylist) -> Round {
        /// A list that says more says nothing.
        const MOST_SECONDS: f64 = 1e6;
        let mut any = false;
        // Behind lost segments, for one that comes.
        let mut looking_on = false;
        // The list's seconds up to this segment's end: about as long as a server keeps it.
        let mut up_to = 0.0;
        for (number, segment) in (list.sequence..).zip(&list.segments) {
            up_to += segment.seconds;
            if number <= followed.last {
                continue;
            }
            if segment.encrypted {
                return Round::Encrypted;
            }
            let kept = Duration::from_secs(up_to.clamp(0.0, MOST_SECONDS) as u64);
            let gone_at = (!list.is_whole).then(|| followed.came_at + kept);
            self.ring.wait_for_reader(gone_at, || self.http.stopped());
            if self.stopped() {
                break;
            }
            let mut got = self.segment(followed, segment);
            if got == Fetched::Lost && !looking_on {
                if followed.lost != Some(number) {
                    followed.lost = Some(number);
                    followed.lost_at = Instant::now();
                }
                got = if list.is_whole {
                    match self.film_segment_again(followed, segment) {
                        Some(got) => got,
                        None => break,
                    }
                } else if followed.lost_at.elapsed() < self.wish.times.limit / 2 {
                    // A live channel's list is asked again first: it says whether the segment is still there.
                    break;
                } else {
                    got
                };
                // All that time the list came and this segment did not. Its neighbours may be as dead (an ad's pieces on
                // a blocked server), so they get no wait each.
                looking_on = got == Fetched::Lost;
            }
            if got == Fetched::Came {
                (any, looking_on) = (true, false);
            }
            // Lost ones are given up when one behind them comes. When none does, the next round begins at the first of them
            // again, and the empty polls end a channel that brings nothing at all.
            if !looking_on {
                followed.last = number;
            }
            if self.ring.is_full() {
                break;
            }
        }
        Round::Over(any)
    }

    /// A film's segments stay on the server: the same one again until it comes. None when the network stays away: the film
    /// ends here; it does not go on somewhere later in the story.
    fn film_segment_again(
        &mut self,
        followed: &mut Followed,
        segment: &Segment,
    ) -> Option<Fetched> {
        let mut tries = 1;
        while followed.lost_at.elapsed() < self.wish.times.limit {
            self.pause(tries);
            if self.stopped() {
                return None;
            }
            let got = self.segment(followed, segment);
            if got != Fetched::Lost {
                return Some(got);
            }
            tries += 1;
        }
        if self.stopped() {
            return None;
        }
        // The list says which it is: when it does not come either, the network is away.
        if !is_playlist(&self.playlist(&followed.url).body) {
            if !self.stopped() {
                self.http
                    .warn(b"the network stays away, the film ends here");
            }
            return None;
        }
        // The network may have come back just now.
        Some(self.segment(followed, segment))
    }

    /// One segment, behind the header it needs. A header that was lost with the connection holds the segment back: nothing
    /// could decode it.
    fn segment(&mut self, followed: &mut Followed, segment: &Segment) -> Fetched {
        if !segment.map_uri.is_empty() {
            let need = Some((segment.map_uri.clone(), segment.map_range.first));
            if need != followed.map {
                match self.part(
                    &resolve(&followed.list.url, &segment.map_uri),
                    segment.map_range,
                ) {
                    Fetched::Lost => return Fetched::Lost,
                    Fetched::Came => followed.map = need,
                    Fetched::Nothing => {}
                }
                if self.is_over() {
                    return Fetched::Nothing;
                }
            }
        }
        self.part(&resolve(&followed.list.url, &segment.uri), segment.range)
    }

    /// A file, or a part of one.
    fn part(&mut self, url: &[u8], range: ByteRange) -> Fetched {
        let before = self.ring.produced();
        // Not paced: its time limit goes on while it waits. The round waits between two.
        let request = Request {
            url: url.to_vec(),
            range,
            limit: SEGMENT,
            icy: false,
            paced: false,
        };
        let ended = self.http.stream(&request);
        if self.ring.produced() > before {
            Fetched::Came
        } else if ended.is_lost && !self.stopped() {
            Fetched::Lost
        } else {
            Fetched::Nothing
        }
    }

    /// Asks for a live list again, after a while.
    fn poll(&mut self, followed: &mut Followed) {
        const STEPS: u32 = 4;
        for _ in 0..STEPS {
            if !self.stopped() {
                std::thread::sleep(POLL / STEPS);
            }
        }
        let next = self.playlist(&followed.url);
        if rules::takes_over(&next.body, next.is_whole, followed.last) {
            followed.list = next;
            followed.came_at = Instant::now();
        } else if !is_playlist(&next.body) {
            // The list does not come either: that is not the segment's fault.
            followed.lost_at = Instant::now();
        }
    }
}

#[cfg(test)]
mod tests;
