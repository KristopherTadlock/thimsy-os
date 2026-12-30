// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoMediaFetch.h's calls.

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
}
