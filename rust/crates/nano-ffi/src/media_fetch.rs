// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoMediaFetch.h's and nano/NanoHls.h's calls.

use std::sync::OnceLock;
use std::time::Duration;

use nano_core::hls::{self, Ended, Http, Request, RetryTimes, Ring, Wish};
use nano_core::media_fetch::{
    self as rules, Beginning, ByteRange, MediaPlaylist, Network, Station, Text, Variant,
};

use crate::bridge::Host;

/// How a station is asked, by C++: 1, an address as text; 2, a stream's first bytes, and whether they came without an
/// error.
impl Network for Host {
    fn text(&mut self, url: &[u8]) -> Text {
        self.ask(1, (url, false))
    }
    fn probe(&mut self, url: &[u8]) -> (Vec<u8>, bool) {
        self.ask(2, url)
    }
}

/// What NanoHls is over. The fetching thread and those that read are in it at once.
pub struct Hls {
    host: Host,
    wish: Wish,
    ring: OnceLock<Ring>,
}

/// The connections of a stream, by C++: 1, an address as text; 3, one streamed into the ring; 4, a line for the log.
struct Connections(Host);

impl Http for Connections {
    fn stopped(&self) -> bool {
        self.0.stopped()
    }
    fn text(&mut self, url: &[u8], playlist_only: bool) -> Text {
        self.0.ask(1, (url, playlist_only))
    }
    fn stream(&mut self, request: &Request) -> Ended {
        let limit = request.limit.as_secs();
        let (code, is_lost) = self.0.ask(
            3,
            (
                &request.url[..],
                request.range,
                limit,
                request.icy,
                request.paced,
            ),
        );
        Ended { code, is_lost }
    }
    fn warn(&mut self, line: &[u8]) {
        self.0.ask(4, line)
    }
}

impl Hls {
    fn ring<R>(&self, or: R, of: impl FnOnce(&Ring) -> R) -> R {
        self.ring.get().map_or(or, of)
    }
}

crate::ffi! {
    fn nano_ffi_fetch_resolve(list: &[u8], reference: &[u8]) -> Vec<u8> { rules::resolve(list, reference) }
    fn nano_ffi_fetch_ending(url: &[u8]) -> Vec<u8> { rules::ending(url) }
    fn nano_ffi_fetch_beginning(head: &[u8]) -> Beginning { rules::beginning(head) }
    fn nano_ffi_fetch_is_hls(text: &[u8]) -> bool { rules::is_hls(text) }
    fn nano_ffi_fetch_is_master(text: &[u8]) -> bool { rules::is_master(text) }
    fn nano_ffi_fetch_is_text(head: &[u8]) -> bool { rules::is_text(head) }
    fn nano_ffi_fetch_icy_refuses(head: &[u8]) -> bool { rules::icy_refuses(head) }
    fn nano_ffi_fetch_station_pointers(body: &[u8], list: &[u8]) -> Vec<Vec<u8>> { rules::station_pointers(body, list) }
    fn nano_ffi_fetch_attribute(line: &[u8], name: &[u8]) -> Vec<u8> { rules::attribute(line, name).to_vec() }
    fn nano_ffi_fetch_lowest_variant(text: &[u8], picture: bool) -> Variant { rules::lowest_variant(text, picture) }
    fn nano_ffi_fetch_audio_rendition(text: &[u8], group: &[u8]) -> Vec<u8> {
        rules::audio_rendition(text, group).to_vec()
    }
    fn nano_ffi_fetch_byte_range(text: &[u8], next: i64) -> ByteRange { rules::byte_range(text, next) }
    fn nano_ffi_fetch_media_playlist(text: &[u8]) -> MediaPlaylist { rules::media_playlist(text) }
    fn nano_ffi_fetch_first_segment(is_whole: bool, seconds: Vec<f64>) -> usize {
        rules::first_segment(is_whole, &seconds)
    }
    fn nano_ffi_fetch_resync(last: i64, sequence: i64, segments: usize) -> i64 {
        rules::resync(last, sequence, segments)
    }
    fn nano_ffi_fetch_takes_over(text: &[u8], is_whole: bool, last: i64) -> bool {
        rules::takes_over(text, is_whole, last)
    }
    fn nano_ffi_fetch_index_behind_film(head: &[u8]) -> i64 { rules::index_behind_film(head) }
    fn nano_ffi_fetch_sniff(head: &[u8]) -> rules::Sniff { rules::sniff(head) }
    fn nano_ffi_fetch_ask_station(host; url: &[u8], most: usize) -> Station {
        let mut host = host;
        rules::ask_station(url, most, &mut host)
    }
    fn nano_ffi_fetch_is_list_head(head: &[u8], bare_urls: bool) -> bool { rules::is_list_head(head, bare_urls) }
    fn nano_ffi_fetch_is_list_file(path: &[u8], more_than: i64, bare_urls: bool) -> bool {
        rules::is_list_file(path, more_than, bare_urls)
    }

    /// `limit` and `pause` in milliseconds: how long it is asked for again, and the first pause between two tries.
    new nano_ffi_hls_new(
        host; url: &[u8], is_radio: bool, only_sound: bool, is_list: bool, limit: u64, pause: u64,
    ) -> Hls {
        let times = RetryTimes { limit: Duration::from_millis(limit), pause: Duration::from_millis(pause) };
        Hls { host, wish: Wish { url: url.to_vec(), is_radio, only_sound, is_list, times }, ring: OnceLock::new() }
    }
    drop nano_ffi_hls_free(Hls);
    /// Makes the file, in this folder. The path of the one that cannot be made, else empty.
    on nano_ffi_hls_start(hls: Hls; folder: &[u8]) -> Vec<u8> {
        match Ring::new(folder, hls.wish.is_radio) {
            Ok(ring) => {
                let _ = hls.ring.set(ring);
                Vec::new()
            }
            Err(path) => path,
        }
    }

    // From here on several threads are in it: these have no buffer but the reader's.

    /// Fetches the stream until its end, on the thread that calls. C++ makes the connections.
    fill nano_ffi_hls_fetch(hls: Hls, _to;) -> i64 {
        hls.ring((), |ring| hls::fetch(&hls.wish, ring, &mut Connections(hls.host)));
        0
    }
    /// A piece of the stream, from a connection. 1: go on; 0: the stream ends here; -1: there is no room for it.
    fill nano_ffi_hls_write(hls: Hls, _to; piece: &[u8], paced: bool) -> i64 {
        hls.ring(0, |ring| {
            if paced {
                ring.wait_for_reader(None, || hls.host.stopped());
            }
            ring.write(piece).map_or(-1, i64::from)
        })
    }
    /// Like pread, but it waits for what is still to come. -1 at the end.
    fill nano_ffi_hls_read(hls: Hls, to; at: i64) -> i64 {
        hls.ring(-1, |ring| ring.read(at, to, || hls.host.stopped()))
    }
    /// Bytes that came so far.
    fill nano_ffi_hls_produced(hls: Hls, _to;) -> i64 { hls.ring(0, Ring::produced) }
    /// Whether nothing more will come (bit 0), and whether the channel went on without the reader (bit 1).
    fill nano_ffi_hls_state(hls: Hls, _to;) -> i64 {
        hls.ring(0, |ring| i64::from(ring.is_over()) | i64::from(ring.missed()) << 1)
    }
}
